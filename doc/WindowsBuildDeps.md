# ⚠ 日本語の Visual Studio で ninja を叩くとヘッダ依存が記録されない

status: **原因特定・対処済み (2026-09-26)。2026-10-27 に CMake 側で自動的に英語へ固定するよう改めた**
対象: Windows + Ninja (CMake Presets の `*-windows*` 全部)

## 症状

**ヘッダだけ直してビルドしても、そのヘッダを使っている .cpp が再コンパイルされない。**
オブジェクトが古いまま残り、翻訳単位ごとにクラスの定義が食い違う (ODR 違反) と、
**仮想関数呼び出しが別の関数へ飛ぶ**。

実際に踏んだ例 (SDL ビルドが起動しない):

```
InitAudioSystem → InitMiniAudio → TVPGetCommandLine
  → TVPInitProgramArgumentsAndDataPath → TVPGetEmbeddedOptions
  → std::u16string::append → _Xlen_string → 未処理の C++ 例外 → 0xC0000409
```

`TVPGetEmbeddedOptions` の中で

```cpp
const std::vector<tjs_string> &tags = Application->GetPlatformTags();
```

が **`Application` 自身のアドレス** (= vtable ポインタの位置) を返していた。
`tags.size()` は `576460752303405785` になり、その中身を連結しようとして
「文字列が長すぎる」で死んでいた。

`GetPlatformTags` を呼んだ翻訳単位と、`Application` の実体を作った翻訳単位とで
**クラスの仮想関数table の並びが違った**ために、別のスロットを呼んでいた。

## 原因

`CMakeFiles/rules.ninja` の

```
msvc_deps_prefix = Note: including file:
```

は**英語**だが、日本語の VS から `cl` を動かすと

```
注: インクルード ファイル:  ...
```

と**日本語で出る**ので、ninja が `/showIncludes` の出力を解釈できず
**ヘッダ依存を 1 つも記録しない**。

CMake は configure 時のコンパイラ検出で実際に cl を動かして接頭辞を測る。
このとき言語を固定しないので、**configure した環境の言語**で焼かれる。
configure とビルドで環境 (シェル・表示言語・`VSLANG`) が違うと食い違う。
英語で configure して日本語の環境でビルドしても、その逆でも起きる。

### 見分け方

```
ninja -f build-Release.ninja -t deps <obj への相対パス>
  → "#deps 0" なら記録されていない (正常なら数十〜数百)
```

ビルドログに `注: インクルード ファイル:` の行が**大量に出ていたら**それも印。
正常なら ninja が食べるので出てこない。

## 対処

**CMake 側で、configure もビルドも英語に固定している** (`cmake/MsvcEnglishOutput.cmake`、2026-10-27)。
利用者が環境変数を立てる必要は無い。

1. `project()` より前に `VSLANG=1033` を環境変数に立てる → configure 中の接頭辞の測定が英語になる
2. `project()` の後で、コンパイラを `cmake -E env VSLANG=1033 cl ...` の形で起動する
   (`CMAKE_C_COMPILER_LAUNCHER` / `CMAKE_CXX_COMPILER_LAUNCHER`) → `cmake --build` / `make` /
   `ninja` 直叩き / IDE のどの経路でも、ビルド時の出力が英語になる

umbrella の `CMakeLists.txt` と、単体ビルド用の `src/core/CMakeLists.txt` の両方で読む。
ExternalProject で別ビルドする標準ツール (`cmake/KrkrzTools.cmake`) にも同じ指定を渡している。
利用者が別の launcher (sccache など) を `CMAKE_<LANG>_COMPILER_LAUNCHER` で指定したときは上書きしない
(そのときはビルド環境で `VSLANG=1033` を立てる)。

以前ここに「`CMakePresets.json` の `windows` プリセットに `VSLANG` を入れた」と書いていたが、
実際には入っていなかった。また、プリセットの環境は `cmake --build <dir>` (Makefile が使う形) には
効かないので、入れても十分ではなかった。

configure 時に、焼かれている接頭辞が英語でなければ警告を出す (下の «接頭辞は build ディレクトリごとに
焼かれている» の直し方で直す)。

## ⚠ 接頭辞は build ディレクトリごとに焼かれている

検出結果は `build/<preset>/CMakeFiles/<CMake版>-msvc<n>/CMakeCXXCompiler.cmake` の
`CMAKE_CXX_CL_SHOWINCLUDES_PREFIX` に**焼き込まれていて、再 configure しても測り直さない**
(`cmake -U CMAKE_CL_SHOWINCLUDES_PREFIX .` でも消えない)。

実際、手元では 2 つの build ディレクトリで値が食い違っていた:

| build ディレクトリ | 焼かれていた接頭辞 |
|---|---|
| `x64-windows` (SDL) | `Note: including file: ` (英語) |
| `x64-windows-win` (WINVER) | `メモ: インクルード ファイル: ` (日本語) |

**英語に揃えるには、コンパイラ検出のキャッシュごと消してから configure する**:

```
rm -rf build/<preset>/CMakeFiles/*-msvc*
cmake --preset <preset>
findstr /C:"msvc_deps_prefix" build/<preset>/CMakeFiles/rules.ninja   ← 英語になったか確認
```

(2026-10-27 の対策より前は、ここで `set VSLANG=1033` してから configure する必要があった。今は CMake が自分で立てる。)

## ⚠ 一度壊れた build ディレクトリは掃除が要る

依存が記録されていなかった間に積み上がった古いオブジェクトは、
`VSLANG` を直しただけでは**そのまま**残る (ninja はタイムスタンプ上「最新」と見る)。

```
rm -rf build/<preset>/core/CMakeFiles/krkrz64.dir
```

を消してから全部ビルドし直す。2026-09-26 に `x64-windows` と `x64-windows-win` の
両方で実施した。

## 直ったことの確かめ方

```
ninja -t deps <obj>              → #deps が数十〜数百になる
touch src/core/common/visual/WindowIntf.h
ninja -f build-Release.ninja krkrz64   → 依存する 32 本が再コンパイルされる (実測)
```
