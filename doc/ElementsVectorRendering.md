# Elements の描画 (CPU / GPU)

本体に組み込んだ Elements (`external/elements` と `external/elements_modal`、本体側の `common/visual/elements/`)
が部品をどう描いているかの SSOT。ダイアログ機構全体 (DrawDevice への接続・入力・部分再描画・計測) は
[ElementsDialog.md](ElementsDialog.md)、ここに至った検討と計測は [ElementsRenderingHistory.md](ElementsRenderingHistory.md)。

## 1. 描く仕組み

| 描くもの | 描き方 | 実装 |
|---|---|---|
| 図形 (角丸矩形・円・線・パス) と画像 | elements の CPU ラスタ (soft raster) | `external/elements/lib/src/support/soft_raster*` |
| 文字 | 本体の glyphware でグリフ画像にして貼る | `common/visual/elements/GlyphwareTextBackend.cpp` |
| フォントの登録・寸法・文字の配置 | glyphware | `common/visual/elements/GlyphwareElementsFonts.cpp` |
| 矩形の文章 (`text_area`) の改行位置 | glyphware の矩形レイアウト | `common/visual/elements/BlockTextBackend.cpp` |
| SVG (`pad_icon` の SVG 版、JSON の画像) | 描けるプラグインが登録した描き手 (§5) | `TVPRegisterVectorImageRasterizer` |

描いた結果は前乗算アルファの ARGB8888 (吉里吉里のレイヤと同じ並び)。DrawDevice への出し方は 2 通りある (§2)。

- **CPU 版**: 画素のバッファへ描き、DrawDevice ごとのテクスチャへ転送する (§3)
- **GPU 版**: canvas の描画命令を画素にせず受け口 (`render_sink`) へ渡し、ダイアログごとのテクスチャへ
  2D メッシュとして描く (§4)

## 2. 描画デバイスごとの経路

| 描画デバイス | ダイアログの描き方 |
|---|---|
| GPU モード (`GPUDrawDevice`、SDL_GPU) | GPU 版: kzgpu の `Mesh2DRenderer` (`sdl3/visual/SDLGpuDialogRenderer.cpp`) |
| OpenGL ES (`SDLOGLDrawDevice` / `OGLDrawDevice`) | GPU 版: `GLMesh2D` で FBO へ (`common/visual/opengl/OGLDialogRenderer.cpp`)。kzgpu の無いビルドは CPU 版 |
| D3D11 (`BasicDrawDevice`、WINVER の既定) | CPU 版 (変わった矩形だけ転送) |
| `SDLDrawDevice` (SDL_Renderer) | CPU 版 |

- 起動オプション `-elementsgpu=no` で、GPU 版の描画デバイスでも CPU 版で描く (既定 `yes`)。ログに
  `Elements: drawing dialogs with OpenGL ES (-elementsgpu=no to disable)` (OpenGL ES の GPU 版) /
  `Elements: GPU drawing disabled (-elementsgpu=no)` が出る
- GPU 版の描画デバイスでも、画面切替のエフェクト中とフロー (navigator) の画面は CPU 版で描く (画素が要るため)
- GPU 版と CPU 版の差は図形の縁 (被覆率の求め方の違い) だけで、最大 18/255 程度

## 3. CPU 版

- **図形**: soft raster がパスを塗る (非ゼロ / 偶奇規則、縁は被覆率)。単色・線形 / 放射グラデーション・線幅・
  アフィン変換・全体の不透明度・軸に沿った矩形の切り抜き
- **画像**: stb でデコードした画素を soft raster が貼る (拡大縮小・回転・反転を含む)。読み込みは
  `TVPReadStream` 経由 (Storages)
- **文字**: glyphware のグリフ画像をキャッシュ (16MB まで) し、文字列ごとに合成した画像もキャッシュして
  貼る。ベースラインは整数画素に揃える。カラー絵文字は BGRA のグリフ画像。グラデーションの文字は白で
  作った画像に色を掛ける
- **部分再描画**: ホストが渡したダーティ矩形を `canvas::viewport` に入れ、その範囲だけ塗る。矩形外の要素は
  `view::draw_bounds` で描画ごと省く ([ElementsDialog.md](ElementsDialog.md) «部分再描画»)

## 4. GPU 版

### 4.1 elements 側: 描画命令の受け口

`external/elements/lib/include/elements/support/render_sink.hpp`。描画の仕組みに依らない口で、ホストが
`overlay_session::set_render_sink` で差し込む。

- 命令: `fill` (パス + 単色 / 線形 / 放射 + 塗りの規則)、`stroke` (パス + 線幅・端・角)、`draw_bitmap`
  (CPU の画素 + 変換)、`draw_image` (id 付きの画像。文字列の画像に使う。`canvas::draw_cached_image`)、
  `clear`。どれも切り抜き矩形と変換を伴う
- **受け口が描けない命令は断れる**。断られた命令は canvas が CPU でその範囲だけ画像にして、`draw_bitmap` で
  渡し直す。描けない形があっても絵は常に正しい
- 環境変数 `ELEMENTS_RENDER_SINK=soft` / `=bitmap` で CPU の参照実装を受け口として挟める (受け口を通しても
  画素が変わらないことの確認用)

### 4.2 吉里吉里側: 受け口の実装

共通部は `common/visual/elements/ElementsMeshSink.h` (`tTVPElementsMeshSink`)。1 フレームの命令を頂点と描画
項目の列にためて、1 回の 2D メッシュ描画にまとめる (`tTVPGpuMesh2DItem` / `TVP_MESH2D_*`、
`GpuPluginIntf.h`。kzgpu の `kzgpu_mesh2d_*` と同じ並び)。描画の仕組みに依るのは、テクスチャの作成・転送
(`iTVPElementsMeshTextures`) と積んだメッシュを描くところだけ。

- **画像** (CPU で描いた分): 毎フレームのアトラス (2048² のページ、左上 4x4 は白) へ詰めて四角形で貼る
- **まとめ方**: 白はどのアトラスでも左上の同じ位置にあるので、単色の塗りは前後の画像と同じテクスチャの項目に
  まとまる。部分再描画の最初のクリアは、OpenGL ES では四角形ではなく範囲を限った `glClear` で行う (`ClearRect`)
- **文字列の画像**: id ごとにフレームをまたぐアトラス (2048²、2 ページまで) に置き、初めての画像だけ転送する
- **塗りと線**: 凸な輪郭 1 つなら、縁に 1 画素の被覆率の帯を付けた三角形にする
  (`common/visual/elements/ElementsShapeMesh.cpp`。曲線の分け方は CPU 版と同じ)。単色は頂点色、線形
  グラデーションは CPU 版と同じ 256 段の色表をアトラスの 1 行に置いて引く
- **断る命令**: 凹んだ形・穴の開いた形・細い形・折れ線の線・放射グラデーション (CPU の画像になる)
- **切り抜き**: 描画項目ごとの矩形
- 描画先: GPU モードはダイアログごとの SDL_GPU テクスチャ (`tTVPGpuElementsSink` が pass・clear・描画・
  submit を受け持つ)。OpenGL ES はダイアログごとの `GLTexture` + FBO で、描いた後に FBO・viewport・scissor・
  blend・program・clear 色を元へ戻す。FBO の中身は下から上の並びなので、提示のときに上下を入れ替える
- ビルド: `ElementsShapeMesh` / `ElementsMeshSink` は全変種でビルドする。OpenGL ES の GPU 版は GLMesh2D
  (kzgpu の C ヘッダーが要る) があるビルドだけで、`sources.cmake` が `KRKRZ_HAS_GLMESH2D` を定義する

## 5. SVG

- 本体の口: `GraphicsLoaderIntf.h` の `TVPRegisterVectorImageRasterizer` / `TVPUnregisterVectorImageRasterizer`
  (tp_stub)。描き手 `tTVPVectorImageRasterizer` はバイト列・拡張子・倍率を受け、`alloc` で得た置き場へ前乗算
  ARGB を書いて本来の大きさを返す。後から登録したものを先に試す。`TVP_HAS_VECTOR_IMAGE_API` で口の有無を
  判定できる。本体内からは `TVPRasterizeVectorImage` / `TVPHasVectorImageRasterizer`
- 登録するプラグイン: layerExVector (V2Link で登録、V2Unlink で外す)
- elements 側: 本体が Elements の初期化で `vector_image_rasterizer` (`pixmap.hpp`) を差し込む。SVG は読み込み時に
  1 回その描き手で画素にし、以後は普通の画像。解像度は本来の大きさの `vector_image_oversample()` 倍 (既定 2)
- 描き手が無いとき: `pad_icon` は `use_font` を省略していればフォントのアイコンで出す (大きさは `height`)。
  JSON の `image` に指定した SVG は描かず、ログに 1 回出す

## 6. ビルドと起動オプション

| 指定 | 既定 | 意味 |
|---|---|---|
| CMake `KRKRZ_ELEMENTS_THORVG` | OFF | ON で ThorVG をリンクする (exe が約 0.9MB 大きくなり、内蔵ライセンス一覧に ThorVG が載る)。ON でも描き方は既定と同じ |
| 起動 `-elementsgpu` | `yes` | `no` で GPU 版の描画デバイスでも CPU 版 |
| 起動 `-elementsraster=thorvg` / `-elementstext=thorvg` | — | `KRKRZ_ELEMENTS_THORVG=ON` のビルドだけ。図形 / 文字を ThorVG で描く (環境変数 `ELEMENTS_RASTER` / `KRKRZ_ELEMENTS_TEXT` でも同じ) |

elements ライブラリの CMake `ELEMENTS_USE_THORVG` (ライブラリ単体の既定は ON) は本体の `KRKRZ_ELEMENTS_THORVG`
に連動する。OFF では文字の描き手・字形の配置・フォントをホストが差し込み (`set_text_backend` /
`set_glyph_layout_backend` / `set_font_backend`)、`ELEMENTS_HOST_FONT_KEYS` で `register_font` の名前をホストの
フォントのキーとして渡す。公開 API の型 (`vg::matrix` / `vg::point` / `vg::path_command` / `vg::fill_rule`、
`vector_types.hpp`) は ThorVG の有無に依らない。

## 7. 確認状況と計測

- CPU 版: Windows x64 (SDL / WINVER)・Linux (Steam Deck)・macOS・iOS・Android・Web・ARM64 の家庭用機で
  ビルドと表示を確認。Windows ARM64 は未確認
- GPU 版: Windows の GPU モード (Vulkan)、SDL のネイティブ GL ES 3.2、WINVER の `-drawdevice=ogl` (ANGLE の
  ES 3.0)、macOS (ANGLE の Metal、ES 3.0)、iOS (シミュレータ)、Web (WebGL2)、Linux (Steam Deck のネイティブ GL ES 3.2) で表示を
  確認、Android は実機 (arm64) とエミュレータ (x86_64) で確認。どれも CPU 版との差は図形の縁だけ
  (ギャラリーで最大 18/255、選択ページの ◀▶ だけ 39)。家庭用機 3 機種 (GPU モード 3 構成と OpenGL ES 1 構成) でも
  表示を確認し、CPU 版との差は同じく縁だけ (最大 22/255)
- BGRA のテクスチャを持たない GL (Android のエミュレータ、WebGL2) でも色が正しく出る: CPU 版は送る前に
  赤と青を入れ替え、GPU 版は描き込み先の入れ替え (swizzle) を外す。Windows では環境変数
  `KRKRZ_GLTEXFMT=rgba` (BGRA 無し) / `=rgba-noswizzle` (入れ替えも無し) で同じ条件を作って確かめられる。
  Android のエミュレータの GPU 版と Web の CPU 版で、色が GPU 版・CPU 版とも一致することを確認済み
- 1 フレームの時間 (`data/elements_bench`、Windows SDL): GPU 版は CPU 版より 3〜5 割短い。OpenGL ES では CPU 版で
  出る 16ms の転送待ちも出ない。小さい部分だけの描き直し (HUD のカウンタなど) は、OpenGL ES 版の 1 回ごとの
  固定の手間で CPU 版より遅いことがある
- 家庭用機 (`elements_bench`、CPU 版からの増減。どちらも 60fps を保つ): GPU モードでは全面を描き直す場面が
  38〜84% 短い。`renderCache` が効く普段の描き直しでも 15〜50% 短く、例外は 1 機種のカウンタ (+16%、0.03ms)。
  OpenGL ES の機種は広い範囲が動く場面で最大 40% 短いが、小さい部分の描き直しは 43〜59% (0.3ms 前後) 長い。
  描画先 (FBO) の切り替えに、描く量によらず 1 回 0.24ms ほどかかるため。表は
  [ElementsRenderingHistory.md](ElementsRenderingHistory.md) «家庭用機での GPU 版の計測»
- Steam Deck と Android 実機 (OpenGL ES): 転送の時間が大半で、CPU 版と GPU 版の差は小さい。表は同
  «他機種での確認»

## 8. 残り

- OpenGL ES の家庭用機で、小さい部分の描き直しが CPU 版より遅い (0.3ms 前後)。描画先の切り替えの費用なので、
  詰めるなら小さい範囲だけ CPU で描いて転送する形になる (ほかの環境では転送待ちが出うるので機種を限る)
- WINVER の D3D11 での GPU 版 (保留)
- 輪郭を GPU に載せて曲線ごと塗る方式 (検討のみ。[ElementsRenderingHistory.md](ElementsRenderingHistory.md) 末尾のメモ)

## 関連

- [ElementsDialog.md](ElementsDialog.md) — ダイアログ機構 (部分再描画・転送経路・`renderStats`)
- [ElementsRenderingHistory.md](ElementsRenderingHistory.md) — 検討・試作・計測の記録
- [CanvasGPU.md](CanvasGPU.md) «2D メッシュ» — GPU 版が使う描画口
- [FontEngine.md](FontEngine.md) — glyphware
