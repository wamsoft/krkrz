# エンジン設定 (-userconf)

本体を `-userconf` 付きで起動すると、ゲームを起動する代わりに設定画面を出し、エンドユーザーが変えた設定を
`<exe名>.cfu` (データ保存場所) に保存して終了する。WINVER / SDL3 共通。量産ビルド (`MASTER`) でも入る。

画面は本体の窓に出す (PocketJS)。ブラウザも Elements も OpenGL も使わない。CMake の `KRKRZ_USERCONF` (既定はデスクトップで ON) で入る。

`KRKRZ_USERCONF=OFF` か、`external/kzpocket` が無いとき (configure で警告が出る) は画面の無いビルドになる:

| | 画面の無いビルドでの動き |
|---|---|
| `-userconf` | 設定画面が無いことを標準エラー出力へ出して終了する。ゲームは始めない |
| `-about` | WINVER は Win32 のダイアログ、ほかは標準エラー出力 ([LicenseSystem.md](LicenseSystem.md)) |

## 構成

| 部品 | 場所 |
|---|---|
| 入口 `TVPExecuteUserConfig()` | `common/base/UserConfig.h` / `UserConfig.cpp`。WINVER は `win32/environ/Application.cpp`、SDL は `generic/environ/Application.cpp` から呼ぶ |
| .cfu の場所 `TVPGetUserConfigFilePath()` | 各 `SysInitImpl.cpp` (起動時に .cfu を読む場所と同じ。`-datapath` を反映) |
| 中身 (画面を知らない部分) | `common/base/UserConfigModel.h` / `.cpp` の `tTVPUserConfigModel`。項目の一覧・今の値・検査・.cfu の読み書き。文字列は UTF-8 |
| 項目一覧 | `TVPGetEngineCommandDesc()` (本体の optiondesc。OS 言語 / `-language` で選ぶ) + `TVPMergeAllPluginCommandDesc()` |
| プラグインの項目 | WINVER: exe と同じフォルダ・`plugin64\` (`plugin\`) の .dll / .tpm のリソース。SDL3: exe と同じフォルダ・プラグインフォルダの `<basename>.options.json` |

## 画面

```
UserConfigScreen   配置・焦点・スクロール・操作。箱と文字の並びを作る。窓も PocketJS も知らない
PocketScreen       並びを PocketJS (external/kzpocket) へ渡し、CPU で RGBA の画素にする。文字は本体のフォント機構
PocketScreenParts  色・ボタンなど、画面どうしで共通の見た目
AboutScreen        バージョン情報 (-about / System.showVersion) の画面。LicenseSystem.md
PocketScreenWindow 窓に出し、入力を届ける。sdl3/base = SDL の窓 / win32/base = Win32 の窓と GDI
userconf_ui/       届いた箱と文字を描くだけの TSX (ui/main.tsx) と、組んだもの (data/userconf.pkb、host/export/pocket_profile.h)
```

- 座標は物理 px。文字は表示倍率を掛けた大きさで作るので、150% や 200% でもぼけない
- 書体は OS の UI 用 (言語ごとの候補 → 本体の既定 → 埋め込み)。`-userconf` はプロジェクトフォルダを決める前に動くので、
  `data/fonts.json` の書体は使えない。日本語の書体が 1 つも無い Linux では日本語が U+FFFD になる (`-about` は決めた後なので使える)
- 明るい / 暗い配色は OS の設定に合わせる
- 動くのは変化があったときだけ。SDL 版はイベント待ち、WINVER は XInput を読むために 15ms ごとに起きる

### 操作

| | マウス・タッチ | キー | パッド |
|---|---|---|---|
| 項目を選ぶ | 一覧を押す | ↑ ↓、Home / End | 十字キー / 左スティック |
| 分類ごとに送る | | PageUp / PageDown | L / R |
| 選択肢へ・決定 | 押す | → / Enter / Space | → / 決定 |
| 一覧へ戻る | 押す | ← / Esc | ← / 取消 |
| 一覧 → 選択肢 → ボタンを巡る | | Tab / Shift+Tab | START |
| 閉じる (変更があれば確かめる) | 窓の × | 一覧で Esc | 一覧で取消 |

決定 / 取消は刻印に従う (A / × が決定、B / ○ が取消)。WINVER のパッドは XInput のみ。

### 画面を直すとき

`common/base/userconf_ui/` で TSX を直したら組み直し、`data/userconf.pkb` と `host/export/pocket_profile.h` をコミットする
(bun が要る。`<pocketjs>` は kzpocket が使う版の PocketJS)。配置や文言は C++ なので組み直しは要らない。

```bash
sh external/kzpocket/tools/build_ui.sh common/base/userconf_ui <pocketjs>
```

### PocketJS の SDK

kzpocket が用意する (変数 `KZPOCKET_SDK_*`。kzpocket の README)。既定では configure 時に、bun と cargo があれば作り、
無ければ作成済みを GitHub のリリースから取る。どちらも `~/.cache/kzpocket/sdk` に置いて使い回す。`-DKZPOCKET_SDK_SOURCE=BUILD` / `PREBUILT` で
どちらかに決められる。

### 確認用のオプション

窓を出さずに操作を流し、画像 (BMP) を書く (`-about` にも使える)。保存の操作をすれば .cfu も書く。

| オプション | 内容 |
|---|---|
| `-userconfsnapshot=<フォルダ>` | これを付けると窓を出さない。最後の画面を `last.bmp` に書く |
| `-userconfsize=<幅>x<高さ>[@倍率%][d]` | 既定 `960x640@100`。`d` で暗い配色 |
| `-userconfkeys=<操作>,...` | `up` `down` `left` `right` `ok` `back` `next` `prev` `pageup` `pagedown` `home` `end` `erase` `close`、`click:x:y`、`wheel:x:y:dy`、`text:文字`、`shot:名前` (その時点の画像) |

## .cfu の書き方

書式は旧ダイアログと同じ (先頭に注意書き、`name="\xNN..."` で UTF-16 のコード単位を 16 進)。

書き出しは `tTVPUserConfigModel::Save()`。書くのは **この画面で変えた項目** と **もともと .cfu にあった項目** だけ。変えていない項目は書かない。
ゲーム側の .cf や埋め込みの設定で決まっている値をそのまま .cfu へ写すと、後で制作側が .cf を
変えても利用者の .cfu が上書きして効かなくなるため。画面で扱わない行 (手で足した行など) は残す。

## 起動オプション

| オプション | 内容 |
|---|---|
| `-userconf` | 設定画面を開く |
| `-language=` | 画面と項目の説明の言語 (ja / en / chs / cht) |
| `-datapath=` | .cfu の保存先 (データ保存場所) |
| `-display=` | 画面を出すディスプレイ |

## 確認 (2026-12-22)

- 保存: SDL3 / WINVER の x64 と x86 で、キー操作だけで 4 項目を変えて保存した .cfu が、同じ操作の基準とバイト単位で同じ
  (日英繁の表示、既存の .cfu あり / なし)。保存せずに閉じると .cfu は変わらない
- 実際の窓: Windows の SDL3 はマウスだけ・仮想パッドだけ、WINVER はマウスだけ・キーだけで変更して保存できた。
  Linux は Steam Deck のゲームモードで、本体のパッドだけで変更して保存できた
- macOS (x64) は窓・4 言語の表示・マウスとキーでの保存・ゲーム中の `System.showVersion()` を確認。arm64 はビルドまで
- 表示: 4 言語、100 / 150 / 200%、明暗

## 残り

- Windows ARM64、macOS arm64 の実機、タッチ、文字の入力欄、WINVER の実際のパッドは未確認 (文字を打つ項目は本体の一覧には無い)
