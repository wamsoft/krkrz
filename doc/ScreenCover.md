# スクリーンカバー (Window.screenCover) の作り

ウィンドウ全体に単色または静止画を重ねる機構の内部仕様。使い方は umbrella の
`doc/topics/core/screen_cover.md` (公開サイト「画面全体の暗転・クロスフェード」)、API は
`doc/manual/Window.manual.tjs` (`screenCover` / `fadeScreenCover` / `snapshotScreenCover` / `onScreenCoverDone`)。

## 目的

Elements の overlay で作った画面 (セーブ / ロード / 環境設定など) を含めて、画面の開閉に暗転・白への転換・
クロスフェードをかけたい。レイヤの覆いは overlay の奥になり、windowEx の `setOverlayBitmap` は拡張イベント必須で
マウスを全部止めるので向かない。そこで «Elements の overlay より手前・デバッグ用の表示より奥» に DrawDevice が
描く覆いを足した。

## 構成

| ファイル | 役割 |
|---|---|
| `common/visual/ScreenCover.{h,cpp}` | ウィンドウごとの状態 (色 / 不透明度 / フェード / blockInput / 静止画か)。キー = `iTVPWindow*`。フェードの計算と完了イベント |
| `common/visual/WindowIntf.cpp` | TJS (`screenCover` / `fadeScreenCover` / `snapshotScreenCover` / `onScreenCoverDone`)、入力を止める判定、ウィンドウ破棄時の後始末 |
| `common/visual/opengl/ScreenCoverGL.{h,cpp}` | GL の描画 (OGLDrawDevice / SDLOGLDrawDevice がメンバとして持つ) |
| `win32/visual/BasicDrawDevice.cpp` | D3D11 の描画 (`DrawScreenCover` / `DrawScreenCoverSnapshot` / `CaptureScreenCoverSnapshot`) |
| `sdl3/visual/SDLDrawDevice.cpp` | SDL_Renderer の描画 (`RenderScreenCover` / `CaptureCoverSnapshot`) |

## 時計と完了イベント

- 不透明度は `TVPGetTickCount()` を基準に «開始時刻・長さ・始点・終点» から描画のたびに計算する
  (`TVPGetScreenCoverPaint`)。スクリプトが重くてもその時点の値で描かれる
- continuous event hook (`TVPAddContinuousEventHook`) を 1 つ持ち、フェード中のウィンドウには毎回
  `RequestUpdate()` する。SDL 版は更新要求が無いと Show が呼ばれないため
- フェードの終わりを hook が見つけたら `onScreenCoverDone(opacity)` を `TVP_EPT_POST` で投げる。
  打ち切られたフェード (呼び直し / `screenCover` で不透明度を書く) では投げない
- 描画デバイスに依存しないので、NullDrawDevice でも状態・イベント・入力の判定は同じに動く

## 描く位置 (各 DrawDevice)

どれも `PresentDialogOverlay()` (Elements の overlay) の直後、メモリ / パッドのオーバーレイの前。

| DrawDevice | 単色 | 静止画 |
|---|---|---|
| BasicDrawDevice (D3D11) | 1x1 の色テクスチャを SRC_ALPHA 合成 | 写したバックバッファを BLEND_FACTOR (= 不透明度) で合成 |
| SDLDrawDevice (SDL_Renderer) | `SDL_RenderFillRect` (BLEND) | 読み戻したテクスチャを alpha mod で描く |
| OGLDrawDevice / SDLOGLDrawDevice | 1 色の全面クアッド (α uniform) | `glCopyTexImage2D` で写したテクスチャ (ボトムアップ) |

- WINVER (BasicDrawDevice) は Show が «変化が無ければ描かない» ので、`TVPIsScreenCoverActive` (見えている /
  フェード中) をダイアログ表示中と同じ扱いにして毎フレーム描き直す。キャプチャ (`FulfillScreenCaptureFromBackBuffer` /
  `CaptureWithOverlay`) もカバー込み
- 画面を覆う動画の再生中も上に重ねる (SDL の `ShowVideo`、GL の共通の後半、D3D11 の `PresentDialogOverlay` の後)
- GL の `ScreenCoverGL` は GL コンテキストに属するので DrawDevice ごとに持ち、`DoneContext` で `Release()` する

## 静止画 (snapshotScreenCover)

- 呼んだ**その場で**撮る。前のフレームを使うと、同じ処理の中で続けて画面を変えたときに新しい画面が写ってしまうため
- `iTVPScreenCoverDevice::CaptureScreenCoverSnapshot()` を DrawDevice が実装し、Window から `dynamic_cast` で探す
  (`iTVPDrawDevice` の vtable は変えない。プラグインの DrawDevice は実装しないので false になる)
- SDL / GL の DrawDevice は `SnapshotPass` を立てて `Show()` を呼び、`PresentDialogOverlay()` の直後で写して戻る
  (覆いもデバッグ用の表示も描かず、present / Swap もしない)。D3D11 は `DrawCompositedFrame()` +
  `PresentDialogOverlay()` のあとバックバッファを `CopyResource`
- 静止画は «不透明度が 0 になる / 色を書く / `fadeScreenCover` に色を渡す» で不要になる
  (`TVPScreenCoverWantsSnapshot` が false)。次の描画で DrawDevice が解放する

## 入力

`blockInput` が立っていて覆いが見えている / フェード中なら、`tTJSNI_BaseWindow` の押す・動かす系のハンドラ
(Click / DoubleClick / MouseDown / MouseMove / MouseWheel / KeyDown / KeyPress / TextInput / Touch・Pointer の
Down・Move / TouchScaling / TouchRotate / MultiTouch) の入口で返す (Elements への転送 `TVP_DIALOG_INTERCEPT` より前)。
離す系 (MouseUp / KeyUp / TouchUp / PointerUp) は、覆う前に押されていたものが押されたままにならないよう通す。

## DrawDevice を新しく足すとき

1. `PresentDialogOverlay()` の直後でスクリーンカバーを描く (`TVPGetScreenCoverPaint(Window, paint)`。
   `paint.Snapshot` なら自分の静止画を、そうでなければ単色を `paint.Alpha` で全面に)
2. 静止画に対応するなら `iTVPScreenCoverDevice` を継承し、`CaptureScreenCoverSnapshot()` で «覆いの手前まで» 描いて写す。
   描くたびに `TVPScreenCoverWantsSnapshot(Window)` が false なら静止画を解放する
3. «変化が無ければ描かない» デバイスなら、`TVPIsScreenCoverActive(Window)` の間は毎フレーム描き直す

## 確認 (2026-10-20〜21)

WINVER (basic / ogl) と SDL3 (sdl / sdlogl / ogl) の 5 通りで同じ結果:

- 緑のレイヤ + Elements のパネルに赤 50% を重ねたキャプチャが (128, 127, 0)、パネルの文字も覆われる。黒 255 で全面 0
- 400 ms のフェードの完了イベントが 404〜432 ms 後。blockInput で mouseDown / keyDown が届かず、解除で届く
- 静止画: 撮った直後に下を青に変えてパネルを閉じても前の画面のまま見え、フェードの途中で混ざり、終わると青
  (パネル無し) になって静止画が捨てられる。色を書くと単色に戻る

未確認: NullDrawDevice (デスクトップ版のスクリプトからは作れない)、SDL_GPU 版 (`KRKRZ_CANVAS_GPU` ビルド。
SDLDrawDevice の派生なので同じ経路のはず)、macOS / Linux / 家庭用ゲーム機。
