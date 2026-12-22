# Elements ダイアログ機構 — 経緯の記録

[ElementsDialog.md](ElementsDialog.md) (今の仕組み) にあった、作り始めからの段階・性能の見直し・直した不具合の
記録。描画 (ThorVG から自前の描画へ) の経緯は [ElementsRenderingHistory.md](ElementsRenderingHistory.md)。
«今» と書いてあるのは書いた時点のこと。

## 1. 作り始めからの段階

| Phase | 内容 | 状態 |
|---|---|---|
| 1 | submodule で `external/elements` 追加 | 完了 |
| 1.5 | Elements スタンドアロンビルド確認 | 完了 |
| 2 | DialogManager 骨組み + DrawDevice インターセプト + Show() フック | 完了 |
| 3 | SDL3 アダプタで MVP | 完了 |
| 4 | OGL アダプタ追加 | 完了 |
| 5 | WINVER `BasicDrawDevice` アダプタ (`tTVPD3D11DialogRenderer` + `iTVPD3D11DialogHost`) + WM_CHAR テキスト入力 + overlay-modal (nested Win32 pump) + フォント埋込 (resources.rc の `BINARY` 型を `register_font_buffer`) | 完了 |
| 5b | 描画アダプタ提供口の汎用化 (`iTVPDialogRendererHost` + `dialogRendererHost` TJS プロパティ + tp_stub 公開)。 プラグイン / 差し替え DrawDevice 対応 | 完了 |
| 6a | JSON レイアウト構築層 (krkrz JsonLayout) | 完了 |
| 6b | TJS バインディング (`ElementsDialog.showJson` / `showFile` / `close` / `onAction`) | 完了 |
| 6c | TJS `showModalJson` / `showModalFile` (独立 window + overlay 両モード) | 完了 |
| 6d | `ElementsDialog.onAction` を showModal* でも発火 + `close_on_click` で閉じる ボタン明示 | 完了 |
| 7  | UserConfig を Elements で実装 (SDL3 ビルド) | 完了 → 2026-10-12 にブラウザ UI へ置き換えて削除、2026-12-22 に本体の窓 (PocketJS) へ置き換え ([UserConfig.md](UserConfig.md)) |
| 7d | JsonLayout 要素拡張 / VT_String 編集 UI / plugin sidecar JSON 等 | UserConfig 分はブラウザ UI 側で対応済み。JsonLayout 要素拡張は未着手 |
| 8  | navigator 複数画面フロー (`showFlow` / `showFlowScreens` + `onScreen` / `onScreenLeave`、 manifest/inline 両対応、 Storages 資材解決) | 完了 |
| 8t | **画面切替エフェクト** (`effect: fade / universal` + `rule` / `vague`、 CPU 合成で全 DrawDevice 対応) + `ElementsDialog.close()` の exit 演出協調 | 完了 (SDL / WINVER 実機検証済) |
| R6 | **複数インスタンス同時表示** (z-order インスタンスリスト + layer 単位テクスチャ + `modal` フラグ + ヒットテスト入力ルーティング + 素通し)。 非モーダル常駐 UI の並存 / modal の重ね出しが可能に | 完了 (描画・ロジック実装済、 GUI 実機での重ね操作検証は未) |


## 2. テクスチャ転送経路の見直し (2026-08-13)

overlay のアップロードが 1 回 13〜14ms かかり、CPU も 1 コア分を食っていた。
DrawDevice ごとに経路が違うので、まず**どの経路が動いているか**を確認する
(SDL ビルドの既定は `-drawdevice=sdlogl` = OpenGL 直接)。

| DrawDevice | レンダラ | 転送 |
|---|---|---|
| `sdlogl` / `ogl` (SDL 既定) | `OGLDialogRenderer` | `glTexSubImage2D` |
| `sdl` | `SDLDialogRenderer` | `SDL_UpdateTexture` |
| WINVER (`BasicDrawDevice`) | `D3D11DialogRenderer` | `UpdateSubresource` |

**① OpenGL 経路の PBO をやめた**。 `GLTexture::UpdateTexture` は PBO を
map して書き、`glTexSubImage2D` で吸い上げる形だが、**ANGLE (GLES→D3D11) では
PBO からの転送で内部的にバッファを読み戻すため、毎フレーム書き換える overlay
では同期待ちになる** (しかもビジーウェイト)。 overlay の元データは既に CPU 側の
staging にあり PBO に書き写す意味も無いので、`GLTexture::UpdateTextureDirect`
(部分矩形は `GL_UNPACK_ROW_LENGTH` で読み飛ばす = コピー 0 回) を新設して
直接転送に切り替えた。 環境変数 `KRKRZ_DLGTEX=pbo` で旧経路に戻せる。

| 計測 (5 秒、counter / anim 広域) | PBO (旧) | 直接 (新) |
|---|---|---|
| upload 1 回 | 13.7〜14.5ms | **9〜56us** |
| プロセス CPU 時間 | 5.7〜6.3 秒 | **1.1〜1.8 秒** |

CPU **-70〜83%**。 fps は元々フレーム上限に張り付いていて変わらないが、
1 コア分を無駄に焼いていたのが無くなる。

**② WINVER (D3D11) をアップロードと present に分けた**。 旧実装は
`ReleaseBuffer` が no-op で、`PresentOverlay` が毎回 DYNAMIC テクスチャへ
`Map(WRITE_DISCARD)` + 全面 memcpy していた。 **renderCache でラスタを省略
した「変化なし」フレームでも全面転送が走っていた**ことになる。
`D3D11_USAGE_DEFAULT` + `UpdateSubresource(box)` に変え、`ReleaseBuffer` /
`ReleaseBufferRect` で転送、present は `RenderSRV` で描くだけにした。

| 計測 (静止パネル / renderCache ヒット中) | 旧 | 新 |
|---|---|---|
| 420x360: present / 1 フレーム総計 | 75us / 113us | **5us / 39us** |
| 1240x680: present / 1 フレーム総計 | 323us / 365us | **5us / 39us** |

静止 UI の常時コストが **-65〜89%**、かつ**パネルサイズ非依存**になった。
`Map(WRITE_DISCARD)` はリソース全体を捨てる契約なので部分更新ができない
(だから DEFAULT + `UpdateSubresource` にした) 一方、全面転送だけは
`WRITE_DISCARD` の方が速いため、**大パネルを毎フレーム全面ラスタする**
ケースのみ 267us → 401us と僅かに不利になる。 部分再描画が効く通常の
使い方では圧倒的に新実装が有利。

`-drawdevice=sdl` の `SDL_UpdateTexture` 経路は元から 65〜214us で問題なし。

**③ ゲーム本画面は転送サイズで経路を選ぶようにした** (2026-08-13)。

一度 「本画面は PBO と直接転送で実測差が無い」 と結論したが **それは誤り**で、
**フレーム上限を外した状態 (137fps) で測っていたため待ちがフレーム全体に
分散して経路差が消えていた**。 通常どおりフレーム上限のある状態で測り直すと
はっきり差が出る。

家庭用機の実機での実測 (`data/upload_bench`、 60fps 上限下、 転送が実時間に占める割合):

| 更新の形 | PBO | 直接転送 | **既定 (自動判定)** |
|---|---|---|---|
| dense (全画面 1 矩形 = 3.5MB) | 11.9% | 16.9% | **9.2%** |
| sparse (小矩形 40 個 = 各 9KB) | **29.7%** | 5.9% | **5.8%** |

**形によって速い経路が逆転する**。 固定コストを逆算すると
**PBO = 121us/回 + 2.5GB/s、 直接転送 = 16us/回 + 1.25GB/s** で、
交差点は約 **256KB**。 そこで `GLTexture::UsePBOForUpload(bytes)` が
**転送バイト数で選ぶ**ようにした (256KB 未満は直接、 以上は PBO)。

sparse = **立ち絵 + UI が散在して個別更新される実案件の形**。 ここが
旧既定 (常に PBO) では 29.7% を食っていたのが 5.8% になる (**-80%**)。
dense も 11.9% → 9.2% で悪化しない。

**ただし ANGLE (Windows の GLES→D3D11) はサイズに関係なく PBO が致命的に
遅い**ため (全画面 1 枚で 10〜13ms、 実時間の 60〜80%)、 `glGetString(GL_RENDERER)`
に "ANGLE" を含む場合は常に直接転送にしている。

overlay 側も同じ判定に統一した (部分再描画の矩形は小さいのでほぼ直接転送)。
家庭用機の `elements_bench` で回帰が無いことを確認済み (全シナリオ 60fps 維持)。

参考: 同じ 3.5MB の全面転送で **OpenGL (ANGLE) 1.1ms 対 D3D11
`UpdateSubresource` 0.29ms 対 `SDL_UpdateTexture` 0.32ms**。 ANGLE の GLES
テクスチャ転送はネイティブ D3D11 の 3〜4 倍遅い。

⚠ **Windows の計測値は試行ごとに数倍振れる** (デスクトップコンポジタ等との
競合と思われる)。 経路の判断は **家庭用機の実機の値で行うこと** (誤差 1% 以内で
再現する)。


## 3. 直した不具合・変えた仕様

- **WINVER のホイールの位置** (2026-10-08): `WM_MOUSEWHEEL` の lParam はスクリーン座標なのに、そのまま
  `OnMouseWheel` へ渡していたため、ウィンドウが画面の左上に無いとホイールの位置がずれ、カーソルの下の一覧に
  ホイールが届かなかった (`a68b3bf9` で `ScreenToClient` してから渡すよう修正)
- **`focusRing` の初期値** : 初期化の前に読むと elements のテーマの既定 `true` が返り、書き戻すと枠が残った。
  今は初期化の前でも実際に効く値 (`false`) を返す
- **プログラム的 focus と input_box**: `focus_by_id` (`Agent.dialogFocus` / `ElementsDialog.focus`) だけでは
  input_box が編集状態にならず実クリックが要った。elements 側の `descend_focus_first` の修正で解消
- **`Layer.imeMode` の `imDisable`** (2026-09-28): それまでは `ModeClose` に潰していて `imClose` と区別が無く、
  windowEx プラグインの `Window.resetImeContext(false)` が入力コンテキストの切り離しを担っていた。今は本体が
  切り離す
- **overlay の Esc**: 以前は `overlay_session` に作り付けだった。今は escape→cancel の組込バインド
- **テキスト入力フォールバック** (2026-08-10): `grabFocus=false` のパネルで «クリックでキャレットが出るのに
  文字が届かない» ことがあったのを、テキスト欄に focus がある間はそのインスタンスへキーを届けるようにした
- **複数インスタンス (R6)**: それまでは単一インスタンスの制約で、常駐メニューの上に modal を重ねるには
  `close()` → `dlg.active` 待ち → 遅延起動が要った

## 4. 片付いた課題

- ~~WINVER: DPI スケーリングの異なるモニター間へ window を移動すると DestRect がオフセット~~
  → **修正済** (`SetDrawDeviceDestRect` の windowed 分岐で layer×zoom を実クライアントへ letterbox
  フィット。 `doc/D3D11Migration.md` 参照)。
- ~~WINVER: 独立 OS ウィンドウ modal の本実装~~ → **実装済** (`TVPRunElementsModalWindow`、 上記参照)。
- ~~WINVER: Agent 駆動 API~~ → **対応済** (`common/environ/AgentControlIntf.cpp` + `AgentInput` seam)。
- ~~起動時 UserConfig UI (`-userconf`) の WINVER / SDL の統一~~ → 2026-10-12 に両方ともブラウザ UI
  (appserve) へ置き換え、Win32 版 (`ConfigFormUnit.cpp`) と Elements 版 (`SDLElementsUserConfig.cpp`) は
  削除。2026-12-22 にブラウザ UI も本体の窓 (PocketJS) へ置き換えて appserve ごと外した ([UserConfig.md](UserConfig.md))。
