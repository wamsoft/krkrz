# generic (SDL) 版のプラグイン解決

status: **直した (2026-09-26)**
対象: `generic/base/StorageImpl.cpp` の `tTVPPluginHolder`

## 症状

SDL 版で `Plugins.link("KAGParserEx.dll")` が「プラグインを読み込めません」で失敗する。

- **自動検索パス (`Storages.addAutoPath`) に置いたプラグインが見つからない**
- **`file://` のフルパスを渡すと必ず失敗する**

実行ファイルの真隣に置いたときだけ成功していた。

## 原因

WINVER 版の `tTVPPluginHolder` は **まずストレージシステムに聞く**:

```cpp
ttstr place(TVPGetPlacedPath(aname));       // autopath / フルパスを解決
if(!place.IsEmpty()) LocalTempStorageHolder = new tTVPLocalTempStorageHolder(place);
else { /* exe の隣 / system/ / plugin/ を直接探す */ }
```

generic 版はこの**最初の一段が無く**、`AppPath() + name` と `PluginPath() + name` しか
見ていなかった。フルパスを渡すと `AppPath() + "file://..."` という文字列になって当然落ちる。

## 直し方

generic 側も WINVER と同じ順にした (storage → exe の隣 → プラグインフォルダ)。
アーカイブ内にあるプラグインもテンポラリへ取り出して使えるようになる。

## 名前の大小文字 (2026-11-20)

Windows はファイル名の大小文字を区別しないので、ゲーム側のスクリプトは
`Plugins.link("savestruct.dll")` のように実ファイル (`saveStruct.dll`) と違う大小文字で書いていても動いていた。
Linux では `libsavestruct.so` を探して `libsaveStruct.so` に当たらず、「読めない」扱いになっていた。
generic 版も Windows と同じ見え方にそろえた:

- **静的プラグイン**: `TVPFindStaticPlugin` の名前照合を大小文字無視にした (`savestruct.dll` → `saveStruct`)
- **共有ライブラリ**: `TVPResolvePluginSoName` の「`.dll` で終わるか」の判定を大小文字無視にした (`XXX.DLL` も `libXXX.so` へ)
- **`tTVPPluginHolder`** (Windows 以外): storage / exe の隣 / プラグインフォルダの完全一致で見つからなければ、
  最後に **exe の隣とプラグインフォルダを大小文字無視で探す** (`LocalFileSystem->GetListAt` で列挙)

`Plugins.canLink` も同じ経路を通るので、`canLink("savestruct.dll")` も真になる。

## 関連: 「generic = CS 機」という思い込み

ゲーム側のスクリプトで `kirikiriz_generic` を「CS 機だから DLL も xp3 も使えない」の意味で
使っていた。これは**本体が generic かどうか**でしかなく、デスクトップの SDL 版も generic になる。
判定は `System.platformTag` (windows/linux/macos/android…) で行うこと。

## ⚠⚠ generic では Win32 専用 API が「空関数」としてプラグインへ渡る (2026-09-27 判明)

`common/base/FuncStubs.cpp` (`common/base/gen_tpstub.py` が生成) は Win32 専用の本体 API を
**`#ifdef __WINVER__` で囲み、generic ビルドでは何もせず 0 を返すスタブに差し替えて**
エクスポートしている。

```cpp
#ifdef __WINVER__
static IStream * STDCALL TVP_Stub_9974...(const ttstr & name, tjs_uint32 flags)
{ return TVPCreateIStream(name, flags); }
#else
static void * STDCALL TVP_Stub_9974...(void *, void *){ return 0; }
#endif
```

**プラグイン側は戻り値の NULL を確かめること。** 確かめずに辿ると落ちる。現在 19 個の API がこの形:
`TVPGetApplicationWindowHandle` / `TVPCreateIStream` ほか。

実例: `PackinOne.dll` (旧プラグインの詰め合わせ) が SDL ビルドで
`Plugins.link("csvParser.dll")` の直後にアクセス違反で即死していた。
WINVER では同じ DLL が問題なく動く。

⚠ **Win32 専用 API に依存するプラグイン自体は generic では機能しない**。
PackinOne の場合、依存しているのはファイル選択ダイアログ (`FileSelector` / `selfile`)、
DPI アイコン (`DpiIconManager`)、PE 判定 (`pemachinetype`) — いずれも Win32 の UI / COM。
generic 版ではこれらを外してビルドする必要がある。

