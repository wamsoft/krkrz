# Canvas の描画バックエンド抽象化 (SDL_GPU / GLES) 設計メモ

> 状態: 基本部分は実装済み・master に統合済み (2026-10-08 起票、2026-10-09 統合)。
> 実装状況は «実装状況»、今後の進め方 (GPU モードの確立とプラグインの GPU 版) は «今後の方向» を参照。

> **2026-12-10: 共通部を kzgpu へ移した。** デバイス抽象・SDL_GPU バックエンド・シェーダーパック・組み込みシェーダー・
> gpushaderc.py・2D メッシュの実行部は、ほかの SDL_GPU 系エンジンと共有するライブラリ **kzgpu**
> (submodule `external/kzgpu` = wamsoft/kzgpu。場所は `KRKRZ_KZGPU_DIR` で変えられる) のものを本体に直接組み込む。この文書の古いファイル名は次のとおり読み替える:
>
> | 旧 (本体) | 新 (kzgpu) |
> |---|---|
> | `common/visual/gpu/GpuDevice.{h,cpp}` | `include/kzgpu/GpuDevice.h` / `src/GpuDevice.cpp` |
> | `sdl3/visual/GpuDeviceSDL.{h,cpp}` | `include/kzgpu/GpuDeviceSDL.h` / `src/GpuDeviceSDL.cpp` |
> | `common/visual/gpu/GpuShaderLibrary.{h,cpp}` / `GpuShaderPack.h` | `include/kzgpu/` / `src/` の同名ファイル |
> | `common/visual/gpu/GpuBuiltinShaders*.inc` / `shaders/` | `src/GpuBuiltinShaders*.inc` / `shaders/` |
> | `common/visual/gpu/gpushaderc.py` | `tools/gpushaderc.py` |
> | `common/visual/gpu/GpuMesh2D.cpp` (`tTJSNI_GpuCanvas::DrawMesh2D`) | `src/GpuMesh2D.cpp` (`Mesh2DRenderer`)。本体側は描画先を作る `GpuCanvasMesh2D.cpp` (`BuildMesh2DTarget`) だけ |
> | ShaderProgram の中身 (プログラム + uniform ブロック) | `ShaderProgram` (`GpuShaderProgram.h`)。TJS の値の書き込み・テクスチャ・頂点属性は本体の `GpuShaderProgramIntf.cpp` |
>
> - kzgpu は吉里吉里の機構を直接呼ばず、ホストのフック (`GpuHost.h`) を通す。本体の登録は
>   `common/visual/gpu/GpuHostKrkrz.cpp` (ログ = TVPLOG_*、続行できないエラー = TVPThrowExceptionMessage、
>   ファイル = ストレージ、`-gpudriver` / `-gpushaderpack` / `-gpushadercollect`)。起動オプションは AtStart の時点では
>   まだ読めないので、オプションを見るフックはどれも呼ばれたときに読む (`-gpudriver` は `configureDevice`)
> - プラグインへ GPU を渡す口 (tp_stub の `TVPGpu*`) は kzgpu の純 C 関数表 `kzgpu_host_api` を呼ぶ薄い包み
>   (`GpuPluginIntf.cpp`)。表そのものも `TVPGpuGetHostApi()` で渡す (tp_stub に追加)。表だけを相手にする描画部は
>   吉里吉里Z でもほかのエンジンでも動く。描画先は «いちばん内側で描画中の Canvas» で、kzgpu には描画のたびに
>   問い合わせる形 (`SetCurrentTargetProvider`) で知らせる。`TVPGpuGetTextureInfo` (TJS の Texture / Offscreen から
>   取り出す) だけは吉里吉里Z 固有
> - 確認: gputest (`tests/gpuplugin`) 全項目と、コアデモ `-demotest` 全 24 シーン (スクリプトのシェーダーは
>   `-gpushadercollect` → `gpushaderc.py pack` → `-gpushaderpack`) を Windows の Vulkan・D3D12 で

## 目的

Canvas 系クラス (Canvas / Texture / Offscreen / ShaderProgram / VertexBuffer / VertexBinder) を
OpenGL ES 以外でも動かす。最初の対象は SDL3 の GPU API (SDL_gpu.h)。

- OpenGL が無く、シェーダーを実行時にコンパイルできない機種でも Canvas を使えるようにする
- 将来は既存の GLES 実装も同じ抽象層の下へ移し、Canvas の実装を 1 本にする

## 方針

1. **抽象層は SDL_GPU 側の作り方に合わせる。** パイプライン状態を前もってまとめる、描画はレンダーパスの中、
   uniform はブロックで渡す、シェーダーは事前変換したもの、という制約の強い側に合わせる。
   GLES はこれを内部で真似できるが、逆 (GL 流の逐次ステート API を SDL_GPU で実装) は難しく遅い。
2. **汎用 RHI にはしない。** Canvas が使う範囲 (テクスチャ・描画先・頂点/インデックス・シェーダー・
   状態の組み合わせ・描画・読み戻し) に絞る。
3. **既存の GL 実装はしばらくそのまま残す。** 新実装は `KRKRZ_CANVAS_BACKEND` で選ぶ。
   GLES バックエンドへの移し替えは新実装が安定してから。
4. **開発は Windows で行う。** SDL_GPU は Windows でも動く (まず Vulkan ドライバ。SPIR-V をそのまま渡せる)。

## 構成

```
TJS クラス (Canvas / Texture / Offscreen / ShaderProgram / VertexBuffer / VertexBinder / Matrix32 / Matrix44)
   │  TJS API は今の GL 版と同じ。GL 固有の値 (nativeHandle, dt*/pt* 定数) の扱いは下記
   ▼
Canvas コア (バックエンド非依存)
   - 状態スタック (save/restore)、行列、clipRect、blendMode → BlendState 変換
   - 組み込み描画 (fill / drawTexture / transition / atlas / 9patch / drawMesh) の頂点生成
   - プリミティブ変換 (LINE_LOOP / TRIANGLE_FAN → インデックス展開、8bit インデックス → 16bit)
   - uniform の影バッファ (名前 → オフセットはリフレクションから)
   ▼
描画デバイス抽象 (tvp::gfx::IDevice ほか)
   ├─ SDL_GPU バックエンド  ← 最初に作る
   └─ GLES バックエンド      ← 後で既存実装から移す
```

### 抽象層のインターフェース (案)

```cpp
namespace tvp::gfx {

enum class TextureFormat { RGBA8, BGRA8, R8, D32F_S8 };  // D24S8 は持たない機種があるので使わない
enum class PrimitiveType { PointList, LineList, LineStrip, TriangleList, TriangleStrip };
enum class IndexType { U16, U32 };
enum class VertexFormat { Float1, Float2, Float3, Float4, UByte4Norm, Short2, Short4, ... };
enum class ShaderStage { Vertex, Fragment };

struct BlendState   { bool enable; BlendFactor srcColor, dstColor, srcAlpha, dstAlpha;
                      BlendOp colorOp, alphaOp; uint8_t writeMask; };
struct StencilState { bool enable; CompareOp compare; StencilOp pass, fail, depthFail;
                      uint8_t readMask, writeMask; };
struct RasterState  { CullMode cull; };

struct VertexAttribute { uint32_t location; VertexFormat format; uint32_t offset; uint32_t bufferSlot; };
struct VertexLayout    { std::vector<VertexAttribute> attributes; std::vector<uint32_t> strides; };

// シェーダーとリフレクション情報。バイトコードは機種ごとの形式 (SPIR-V / 機種専用) を持つ。
struct ShaderReflection {
    struct Uniform   { std::string name; ShaderStage stage; uint32_t offset, size, arrayCount; UniformType type; };
    struct Sampler   { std::string name; ShaderStage stage; uint32_t slot; };
    struct Attribute { std::string name; uint32_t location; VertexFormat format; };
    std::vector<Uniform> uniforms; std::vector<Sampler> samplers; std::vector<Attribute> attributes;
    uint32_t uniformBlockSize[2];   // stage ごとの uniform ブロックの大きさ (std140)
};

class ITexture  { /* width, height, format, isRenderTarget, nativeHandle */ };
class IBuffer   { /* size, usage (vertex / index), Update(offset, data, size) */ };
class IProgram  { /* const ShaderReflection& reflection() */ };

struct PipelineDesc {   // バックエンド側でハッシュしてキャッシュする
    IProgram* program; VertexLayout layout; PrimitiveType primitive;
    BlendState blend; StencilState stencil; RasterState raster;
    TextureFormat colorFormat; bool hasDepthStencil;
};

class IRenderPass {
public:
    virtual void SetViewport(...) = 0;
    virtual void SetScissor(const Rect* r) = 0;        // nullptr で無効
    virtual void SetPipeline(const PipelineDesc&) = 0;
    virtual void SetStencilReference(uint8_t) = 0;
    virtual void SetVertexBuffer(uint32_t slot, IBuffer*, uint32_t offset) = 0;
    virtual void SetIndexBuffer(IBuffer*, IndexType, uint32_t offset) = 0;
    virtual void SetTexture(uint32_t slot, ITexture*, const SamplerDesc&) = 0;
    virtual void PushUniforms(ShaderStage, const void* data, uint32_t size) = 0;
    virtual void Draw(uint32_t vertexCount, uint32_t firstVertex) = 0;
    virtual void DrawIndexed(uint32_t indexCount, uint32_t firstIndex, int32_t vertexOffset) = 0;
};

class IDevice {
public:
    virtual ITexture* CreateTexture(const TextureDesc&) = 0;
    virtual void      UploadTexture(ITexture*, const Rect&, const void* pixels, uint32_t pitch) = 0;
    virtual void      CopyTexture(ITexture* src, const Rect&, ITexture* dst, int x, int y) = 0;
    virtual void      GenerateMipmaps(ITexture*) = 0;
    virtual IBuffer*  CreateBuffer(BufferUsage, uint32_t size) = 0;
    virtual IBuffer*  AllocTransient(BufferUsage, const void* data, uint32_t size, uint32_t* offset) = 0; // クライアント配列の代わり
    virtual IProgram* CreateProgram(const ShaderSource& vs, const ShaderSource& fs) = 0;
    virtual IRenderPass* BeginPass(ITexture* target, const LoadOp& color, const LoadOp& stencil) = 0;
    virtual void      EndPass(IRenderPass*) = 0;
    virtual bool      ReadPixels(ITexture*, const Rect&, void* dst, uint32_t pitch) = 0;  // 同期 (遅い)
    virtual void      Submit() = 0;   // フレームの最後
};

}
```

- テクスチャ更新・コピーはレンダーパスの外でしかできない (SDL_GPU)。デバイス側でパス外に貯めて、
  次の BeginPass の前にまとめて流す。パスの途中で必要になったらパスを切って流し、続きを load で再開する。
- 原点は左上 (SDL_GPU / D3D 流)。GL 版にある FBO の上下反転とシザーの Y 反転はコア側から無くし、
  GLES バックエンドが自分で吸収する。

## シェーダー

### 方式

実行時の GLSL コンパイルを前提にしない。TJS が渡す GLSL (文字列 / ファイル) をビルド時に集めて変換し、
実行時はソースのハッシュで変換済みのものを引く。

```
GLSL ES 1.00 / 3.00 (TJS が渡すのと同じ文字列・ファイル)
  │ ① 正規化 (自前の書き換え)
  │    - attribute/varying/gl_FragColor/texture2D → in/out/出力変数/texture
  │    - ばらの uniform → stage ごとの uniform ブロック
  │        頂点: layout(set=1, binding=0, std140)  フラグメント: layout(set=3, binding=0, std140)
  │    - sampler2D → 頂点 set=0 / フラグメント set=2 の binding を順に
  │    - attribute → layout(location=N)
  │    - precision 指定は落とす
  ▼
#version 450 の GLSL → glslang → SPIR-V
  │ ② リフレクション (spirv-cross): uniform 名 → オフセット・型、sampler 名 → スロット、attribute 名 → location
  ▼
SPIR-V + リフレクション (JSON) → マニフェスト (ソースのハッシュ → エントリ)
  └─ 機種によってはさらに機種専用形式へ変換 (機種側のツールで)
```

- set / binding の割り当ては SDL_GPU の SPIR-V の規約に合わせる
  (頂点: set 0 = テクスチャ, set 1 = uniform / フラグメント: set 2 = テクスチャ, set 3 = uniform)。
- GL ではプログラム単位で共有される uniform が、SDL_GPU では stage ごとのブロックになる。
  両方の stage で使われる uniform は両方のブロックに入れ、代入時に両方へ書く。
- 正規化と SPIR-V 化は C++ の小さなツール (`krkrz_shaderc`、glslang / spirv-cross は vcpkg) にまとめる。
  同じコードを Windows の開発ビルドにも組み込み、**開発中は実行時に変換できる**ようにする
  (マニフェストに無いシェーダーを書き出す収集モードも兼ねる)。
- 収集方法: (a) 開発ビルドで実行時に出会ったソースを書き出す、(b) スクリプト・シェーダーファイルを静的に走査する。
- 組み込みシェーダー (Canvas の default / fill / transition、クリップ、エフェクト) は同じ流れで事前変換して本体に埋め込む。

### TJS API との互換で決めること

| 項目 | 方針 (案) |
|---|---|
| `ShaderProgram(vs, fs, vsIsFile, fsIsFile)` | そのまま。中でハッシュを引く。無ければ例外 (開発ビルドは実行時変換) |
| uniform / attribute の代入 (`shader.u_time = 1.0`) | そのまま。リフレクションで影バッファに書く |
| `nativeHandle` | バックエンドのハンドル (SDL_GPU なら `SDL_GPUTexture*`)。GL の id ではなくなる |
| `VertexBuffer.dt*` / `pt*` 定数 | 値は GL の enum のまま残し、コアで変換する (互換優先) |
| `ptLineLoop` / `ptTriangleFan` | コアでインデックス展開 |
| `VertexBuffer.lock()` | CPU 側の影バッファを返し、`unlock()` で転送を積む |
| `Canvas.capture` | 同期読み戻し (遅い。用途はスクリーンショット程度) |
| `System.openGLESVersion` など GL 専用 | GPU バックエンドでは 0 / 未対応 |

## 画面への出し方 (SDL ビルド)

SDLDrawDevice (SDL_Renderer) と GPU デバイスを共有する (SDL 3.4.0 以降の API で足りる)。

- SDLDrawDevice が `SDL_CreateGPUDevice` で作ったデバイスを `SDL_CreateGPURenderer(device, window)` に渡す
- Canvas は画面サイズの GPU テクスチャに描き、`SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER` で
  SDL_Texture として包んで `SDL_RenderTexture` で合成する (前後関係は `SDL_FlushRenderer` で揃える)
- OGLDrawDevice と同じく `onDraw` / `canvas` / `texture` (プライマリレイヤーのテクスチャ) を出す
- Elements ダイアログ・オーバーレイは今の SDL_Renderer 経路のまま

## 段階

0. 画面出力を GPU 経路にする (SDL_Renderer の GPU バックエンドが動くことを各機種で確認)
1. `krkrz_shaderc` (正規化 → SPIR-V → リフレクション → マニフェスト) と組み込みシェーダーの変換
2. 抽象層 + SDL_GPU バックエンド、Texture / Offscreen / VertexBuffer / VertexBinder / ShaderProgram
3. Canvas コア (draw / clear / fill / drawTexture / drawTransition / atlas / 9patch / drawMesh /
   blendMode / clipRect / matrix / save・restore / capture)
4. SDLDrawDevice への組み込み。Windows で GL 版と同じスクリプト (data/gl_canvas など) を見比べる
5. 後回し: ステンシル・マスククリップ、beginEffect/endEffect、GLCompositor、TextureLayerTreeOwner、動画テクスチャ
6. GLES バックエンドへの移し替え (既存 GL 実装の置き換え)

### 記録した描画とリソースの寿命

SDL_GPU のバックエンドは描画を記録しておき、描画先が変わるときや送信のときにまとめて積む。
記録した描画が使うテクスチャ・バッファ・シェーダーを先に手放すと積むときに解放済みを触るので、
これらを手放す前に記録分を積む (`GpuDeviceSDL.cpp` の `FlushBeforeRelease`。SDL 側は積んだ
コマンドが終わるまで実体の解放を待つ)。スクリプトが描画の途中で Texture を invalidate しても安全。

Canvas の描画区間は入れ子にできる (onDraw の中で GLCompositor.capture など)。内側の Canvas が
描画を終えると、外側の Canvas の描画先を付け直す。

## 実装状況 (2026-10-13)

| 段階 | 状況 |
|---|---|
| 1. シェーダー変換 (`common/visual/gpu/gpushaderc.py`) | 済。SPIR-V / 機種専用形式 (PRIVATE) / DXIL (D3D12) / MSL (Metal、2026-12-03) のパックを作れる |
| 2. 抽象層 + SDL_GPU バックエンド | 済 (`GpuDevice.h` / `sdl3/visual/GpuDeviceSDL.cpp`) |
| 3. Canvas コア | 済: draw / clear / fill / drawTexture (1〜3 枚) / drawTransition / drawTextureAtlas / draw9Patch / drawMesh / capture / save・restore / blendMode / clipRect / matrix / drawText (2026-12-02。下の «drawText») |
| 4. 描画デバイス | 済: `Window.GPUDrawDevice` (`sdl3/visual/SDLGpuDrawDevice.cpp`、SDLDrawDevice の派生)。GL 版の無いビルドでは `Window.OGLDrawDevice` としても登録 |
| 5. 後回しにしたもの | 済: マスク・ステンシルクリップ (2026-10-13。shaders/clip_*.frag、ステンシルは描画先ごとの D32F_S8、捕捉先は描画先と同じ大きさの中間テクスチャを使い回す)、beginEffect/endEffect (2026-10-13。shaders/effect_*.frag、コマンド配列の解釈は GL 版と共通の EffectCommand.cpp)、TextureLayerTreeOwner (2026-10-13。GL 版と同じファイルで、テクスチャを GPU 版にして合成された矩形ごとに転送)、GLCompositor (2026-10-13。`gpu/GpuCompositorIntf.cpp`、TJS のクラス名は同じ。makeCurrent は何もせず GLGetProcAddress は 0)。動画テクスチャ (GL 版の GLVideoPresenter) は不要: GPUDrawDevice は SDLDrawDevice の SDL presenter (`sdlVideoPresenterHost`) をそのまま使い、SDL_Renderer (同じ GPU デバイス) が YUV のまま GPU で変換して Canvas の上に出す。2026-10-13 に再確認 (webm / mpg、全面・矩形・vomMixer・Canvas の上) |
| 6. GLES バックエンドへの移し替え | 未 |
| Windows での確認 | data/gl_canvas の drawTexture・カスタムシェーダー・Offscreen を目視確認 (Vulkan)。クリップは GL 版と同じスクリプト (マスク / mask 無し+矩形クリップ / ステンシル / ステンシル+矩形クリップ / Offscreen 上のステンシル / 入れ子 / begin の閉じ忘れ) の画面を画素比較し、Vulkan・D3D12 ともマスク境界の数画素以外一致。エフェクトも全コマンド (gamma / light / lut / grayscale / colorize / modulate / overcolor / boxBlur / gaussianBlur、連結・矩形クリップ・入れ子) で差 3 以内 (modulate の色相境界の数十画素のみ大きい。noise は乱数なので対象外) (2026-10-13) |
| 家庭用機 A | 実機で確認済み: 回転描画 (drawTexture + Matrix32)・カスタムシェーダー・GPU パーティクル (点スプライト)。全画面表示と点スプライトの修正を含む。2026-10-13 に足した組み込みシェーダー (clip_stencil / clip_mask / effect_pointwise / effect_lut / effect_blur) は機種専用形式のパックの作り直しが要る (機種側のビルドで自動再生成)。2026-10-13 に実機確認: クリップ・エフェクト・TextureLayerTreeOwner・GLCompositor (onDraw 内 / タイマーからの capture) の全 22 テストが完走し、GL 版の基準画像と一致 (差は縮小による輪郭と既定フォントの違いのみ。uniform 配列も問題なし) |
| Xbox (D3D12, GDK) | 実機で確認済み: GPU パーティクル (点スプライトを四角形のインスタンス描画で代用)・カスタムシェーダー。組み込み・スクリプトのシェーダーとも機種向けの dxc で事前コンパイルして実行時の再コンパイル無し。Xbox One 版は Series の互換動作で確認 |
| Windows (D3D12) | `-gpudriver=direct3d12` で DXIL を使う。2026-10-11 に確認: drawTexture + Matrix32・Offscreen が Vulkan と同じ絵、カスタムシェーダー・GPU パーティクル (点スプライトの四角形化) も動作 (スクリプトのシェーダーは `-gpushadercollect` で集めて `--target dxil` でパックにし exe の隣に置く。汎用 dxc の DXIL)。SDL_Renderer 側の線描画・Elements も表示 |
| 家庭用機 B (Vulkan) | コンソール側のビルドで OpenGL の代わりに Vulkan を選んだとき組み込む。実機で確認済み (2026-12-22) |
| macOS (Metal) | 2026-12-03 に対応 (下の «macOS (Metal) の MSL»)。組み込みシェーダーは `GpuBuiltinShadersMSL.inc`、スクリプトのシェーダーは `--target msl` のパック。Intel Mac (macOS 15) で GL 版の本体 (ANGLE の Metal) と同じ見比べスクリプトの画素を比べ、Canvas の各機能で差 1 以内。Apple Silicon は未確認 |

実機で分かったこと:

- 描画デバイスの Canvas の画面は **プライマリレイヤーと同じ大きさ** で作り、レイヤー画像と同じ矩形へ出す。
  ウィンドウの内側の大きさで作って等倍で出すと、内側とレイヤーの大きさが違う機種 (内側 1920x1080 固定・
  レイヤー 1280x720 など) で画面の一部にしか出ない
- HLSL には点の大きさの出力も点の中の座標も無く、spirv-cross は `gl_PointSize` を捨て、`gl_PointCoord` を
  定数にしてしまう。gpushaderc.py は機種専用形式を作るとき、`gl_PointSize` を書くシェーダーには `PSIZE` の
  出力を、`gl_PointCoord` を読むシェーダーには `POINTCOORD` の入力を足す (機種側のヘッダーが機種の
  セマンティクスへ読み替える)
- D3D12 (DXIL) は点の大きさそのものが無い。gpushaderc.py は `--target dxil` のとき、`gl_PointSize` を書く
  頂点シェーダーを «点を四角形に広げる» 形へ書き換える (元の `main` を `_kz_main` に改名し、角の属性
  `_kz_corner` (-1..1) と描画先の大きさ `_kz_viewport` を足して、位置を角の方向へ `gl_PointSize` の半分だけ
  ずらす。`gl_PointCoord` は角から求めた `_kz_pc` に置き換える)。エンジン側 (`GpuCanvas::DrawMesh`) は
  `_kz_corner` を持つシェーダーで点のリストを描くとき、4 頂点の三角形ストリップを点の数だけインスタンス
  描画し、スクリプトの頂点属性はインスタンスごとに進める (`PipelineState.instanceRate` / `DrawCall.instanceCount`)。
  ⚠ インデックス付きの点の描画はまだ四角形化していない (点のまま = 1 ピクセル)
- DXIL を機種向けの dxc で事前コンパイルするには、シェーダーにルートシグネチャが
  要る。gpushaderc.py は SDL_GPU の D3D12 バックエンドがパイプラインごとに作るものと同じルートシグネチャ
  (頂点 b=space1 / フラグメント t,s=space2・b=space3、組の両方の使用数から決まる) を `KZ_RS` として埋め込む。
  一致しないと実行時にパイプライン生成が失敗するので、SDL 側の作り方が変わったら合わせること

### drawText (2026-12-02)

OpenGL 版も中身が空 (TODO) だったので、両方を同じ形で実装した。文字は本体のフォント描画で画像にし
(`common/visual/CanvasText.{h,cpp}` の `TVPRenderCanvasText`。Layer.drawText と同じラスタライザ・同じ配置で、
余白を取って描いてから文字の無い部分を切り詰める。straight α)、各 Canvas がテクスチャにして drawTexture と
同じ規約 (matrix / blendMode / クリップ) で描く。

- 引数は `drawText(font, x, y, text, color)`。(x, y) は Layer.drawText と同じく文字の枠の左上で、matrix はその
  後に掛かる。色は Canvas のほかの色と同じ `0xAARRGGBB` (Layer.drawText の `0xRRGGBB` + 不透明度とは違う)
- 同じ (フォント・文字列・色) のテクスチャは Canvas ごとに 64 個まで使い回す (`tTVPCanvasTextCache`)。
  GL 版は `tTJSNI_Texture::LoadFromBitmap`、GPU 版は `tTJSNI_GpuTexture::CreateEmpty` + `UpdateDirect` で作る
- 確認 (Windows): 白・色・半透明 (α 0x80)・16px の 4 通りを GLCompositor.capture で読み戻し、Layer.drawText で
  描いた基準と比べて画素差 1 以内 (OpenGL 版 / GPU 版の Vulkan / D3D12)。回転・拡大 (matrix) は OpenGL 版と
  GPU 版で差 1 以内。2 回目の描画はキャッシュしたテクスチャを使う

### ビルド

- CMake: `-DKRKRZ_USE_OPENGL=OFF -DKRKRZ_CANVAS_GPU=ON` (OpenGL 版とは排他。SDL ビルドのみ)
- 既定の描画デバイス: GPU 版を入れたビルドは最初から GPUDrawDevice を使う (途中で SDLDrawDevice から差し替えると、
  ドライバによっては画面の取り合いになるため)。`-drawdevice=sdl` で従来の SDLDrawDevice に戻せる
- `-gpudriver=vulkan` などで SDL_GPU のドライバを指定
- Windows は SPIR-V を受け付けるドライバ (Vulkan) が選ばれる。`-gpudriver=direct3d12` を付けたときだけ DXIL を
  要求して D3D12 で動く (組み込みシェーダーは `GpuBuiltinShadersDXIL.inc` を使う)
- Xbox (GDK) は常に D3D12 (DXIL)
- Apple は MSL も要求して Metal で動く (SDL は Metal を先に試す。SPIR-V だけを要求すると Metal が選ばれず、MoltenVK が
  無ければデバイスを作れない)。組み込みシェーダーは `GpuBuiltinShadersMSL.inc` を使う
- SDL_GPU のデバッグモードは Debug ビルドだけで有効にする (2026-12-03 修正)。SDL の既定は有効なので、
  指定を省くと Release でも有効になり、Vulkan SDK の入った PC では検証レイヤーまで読み込まれて描画の記録が
  数倍遅くなっていた (VRM 1 体 31 回の描画で、描画プラグインの CPU 時間が 0.85 ms → 0.19 ms)

### シェーダーの流れ

```
組み込み: shaders/builtin.json → gpushaderc.py builtin → GpuBuiltinShaders.inc (SPIR-V、ソースごと埋め込み)
スクリプト: 実行時に -gpushadercollect=<フォルダ> で見つからなかったソースを書き出す
          → gpushaderc.py pack -o canvas_shaders.kzgs <フォルダ>
          → データに canvas_shaders.kzgs を置く (または -gpushaderpack=<storage>[;<storage>...])
          データに無ければ exe と同じフォルダの canvas_shaders.kzgs を読む (ビルドが exe の隣に置く構成向け)
機種専用形式: gpushaderc.py (pack|builtin) --target private --hlsl-compile-vs "CMD" --hlsl-compile-fs "CMD"
          SPIR-V → spirv-cross で HLSL (SM5.0) → CMD (機種のコンパイラ)。コンパイラと引数は機種側のビルドが与える
Metal:      gpushaderc.py (pack|builtin) --target msl [--msl-check]
          SPIR-V → spirv-cross で MSL ソース (2.1)。SDL_GPU は MSL をソースのまま受け取り Metal が実行時にコンパイルする
          組み込み: builtin --target msl --symbol TVPGpuBuiltinShaderPackMSL → GpuBuiltinShadersMSL.inc
D3D12:      gpushaderc.py (pack|builtin) --target dxil [--dxc <dxc.exe>]
          SPIR-V → spirv-cross で HLSL (SM6.0, --hlsl-enable-compat) → dxc で DXIL (ルートシグネチャ埋め込み)
          組み込み: builtin --target dxil --symbol TVPGpuBuiltinShaderPackDXIL → GpuBuiltinShadersDXIL.inc
          (汎用の dxc で作った DXIL。機種は読み込み時に再コンパイルする)
          機種向け: 外枠のステージ処理が --dxc に機種の dxc を渡してパックを作り直し、データ側に置く
```

ツールの実行には Python 3 と glslangValidator / spirv-cross (Vulkan SDK) が要る。DXIL には dxc も要る
(Vulkan SDK の Bin にあるもの、または `--dxc` で指定)。MSL は spirv-cross だけで作れる (macOS なら Homebrew の
`glslang` / `spirv-cross` でもよい)。`--msl-check` は `xcrun metal` (Xcode の Metal ツールチェーン) で一度コンパイルして確かめる。

### macOS (Metal) の MSL (2026-12-03)

SDL_GPU の Metal 版は MSL (ソース) か metallib しか受け付けない。gpushaderc.py の `--target msl` は SPIR-V を
spirv-cross で MSL 2.1 にする (`--msl-decoration-binding`)。Metal には set / binding が無く、SDL_GPU の Metal 版は
次の番号で結ぶ (SDL_gpu.h の SDL_CreateGPUShader の説明、`SDL_gpu_metal.m`):

- `[[texture(n)]]` / `[[sampler(n)]]`: サンプラー付きテクスチャ、続いてストレージテクスチャ → SPIR-V の binding のまま
- `[[buffer(n)]]`: uniform ブロック、続いてストレージバッファ → ストレージバッファだけ振り直す
  (SPIR-V ではサンプラー・ストレージテクスチャの後ろの binding。gpushaderc.py が SPIR-V の Binding の飾りを
  «uniform ブロックの数 + 順番» に書き換えてから変換する。krkrthreepp の骨・モーフの読み出しで使う)
- 頂点バッファは `[[buffer(14)]]` 以降を SDL が使う (`[[stage_in]]` なのでシェーダー側は意識しない)
- エントリポイントは spirv-cross が付ける `main0` (`SDL_CreateGPUShader` の entrypoint に渡す)
- 点の大きさ (`gl_PointSize` → `[[point_size]]`)・点の中の座標 (`gl_PointCoord` → `[[point_coord]]`) は Metal に
  あるので、DXIL のような四角形への書き換えはしない

パックの形式番号は 4 (`ShaderFormat::Msl` / `tvpgpu::ShaderPack::Msl`)。`TVPGpuGetShaderFormats` は MSL を
`SDL_GPU_SHADERFORMAT_MSL` (1<<4) で返す。

確認 (2026-12-03、Intel Mac / macOS 15、Metal):

- コアデモ `-demotest` 全 24 シーン ok (スクリプトのシェーダーは `-gpushadercollect` で集めて `--target msl` のパックを渡す)
- 試験用プラグイン tests/gpuplugin の 26 項目 OK (2D メッシュ・マスク・クリップを含む)
- 同じ Mac の GL 版の本体 (osx プリセット。GLES は ANGLE の Metal) と、GLCompositor.capture で描いて保存する見比べ
  スクリプトで画素を比べた: 回転の drawTexture・頂点色の fill + bmAdd・カスタムシェーダー (float / vec4 の uniform)・
  クロスフェード・ユニバーサルトランジション・マスククリップ・ステンシル + 矩形クリップ・エフェクト 8 種 (grayscale /
  gamma / light / colorize / modulate / sepia / boxBlur / gaussianBlur)・点スプライト・インデックス付きメッシュ・drawText
  で差 1 以内。Offscreen へ描いてから描く試験だけ、GL 版では capture の中で `renderTarget` を void に戻すと捕捉先が
  クリア色を失って透明になり、GPU 版はクリア色が残る (Offscreen を描いた部分は一致。GL 版の既存の挙動で Metal とは無関係)

## 今後の方向: GPU モードの確立とプラグインの GPU 版 (進行中)

下の順で進めている。済んだものは各項に記す。

### 1. 本体の内蔵機能を GPU モードで揃える

SDL ビルドの GPU 描画を SDL_GPU に寄せたもの (KRKRZ_CANVAS_GPU のビルドで GPUDrawDevice を使う状態) を
«GPU モード» と呼ぶ。まず本体の内蔵機能を GPU モードで一通り動かし、**家庭用機まで含めて**
動作を確立させる。

- Canvas の後回し分: ~~ステンシル・マスククリップ~~ (済)、~~beginEffect/endEffect~~ (済)、~~drawText~~ (2026-12-02 済)
- ~~endEffect の opacity 引数~~ (済): 2026-10-15 に OpenGL 版 Canvas へ `endEffect(commands, opacity)` を
  追加し (gles プラグイン互換。合成時に捕捉内容の α へ掛ける。src/core `e5e0d390`)、同日 GPU 版も対応した。
  最後の合成 (`CompositeCapture` が使う組み込みシェーダ `clip_mask`) に `a_opacity` を足し、`EndEffect` から
  渡す (マスククリップの合成は 1.0 のまま)。組み込みのパック (SPIR-V / DXIL) は作り直し済み。
  GLCompositor で読み戻して OpenGL 版と同じ画素になることを Vulkan・D3D12 で確認 (省略 / 255 / 128 / 0 /
  範囲外の丸め / エフェクト内のマスククリップ)。**機種専用形式 (家庭用機) のパックは機種側のビルドで作り直しが要る**。2026-12-22 に家庭用機 2 機種 (機種専用形式と SPIR-V) の実機で、同じテストの値が OpenGL 版と一致することを確認
- GL 版にあって GPU 版に無いもの: ~~GLCompositor~~ (済)、~~TextureLayerTreeOwner~~ (済)、~~動画テクスチャ (GLVideoPresenter 相当)~~ (SDL presenter の経路で足りる)
- GPU の renderer 上で、レイヤー合成・動画・Elements のオーバーレイがこれまでどおり出ること
- 機種: Windows (Vulkan) → 家庭用機 A → 家庭用機 B (Vulkan)。Linux / Steam Deck (Vulkan) も同じ SPIR-V で動く (2026-12-03 に Steam Deck の実機で VRM 表示を確認)。
  macOS (Metal) は SPIR-V を受け付けないので、gpushaderc.py に MSL の出力を足した (2026-12-03。«macOS (Metal) の MSL»・«4. 機種展開の方針»)
- 最終的には GLES 版も同じ抽象層の下へ移し (段階 6)、Canvas の実装を 1 本にする

### 2. GLES ベースのプラグインに GPU 版を足す

今 GLES で作っている描画系プラグインは、**可能なものから SDL_GPU 版を合わせて整備する**。
GL 版は残し、本体のビルド (KRKRZ_USE_OPENGL / KRKRZ_CANVAS_GPU) に合わせてどちらかを組み込む。

| プラグイン | 内容 | 見込み |
|---|---|---|
| krkrlive2d | Live2D Cubism | SDK の描画部 (Rendering) を SDL_GPU 向けに用意する。モデルの読み込み・更新は共通 |
| krkreffekseer | Effekseer | 済 (2026-12-03): Effekseer に SDL_GPU 版の描画部を足した (下の «Effekseer の GPU 版») |
| krkrmotion / krkremote | M2 モーション / E-mote | GLES 版の描画部を SDL_GPU へ移す |
| krkrgles | GLES の API をそのまま TJS に出すもの | GL 前提なので対象外 (GPU モードでは使えない) |
| krkrthreepp | threepp (3D) + VRM | **GPU モードでも VRM を表示する** (2026-11-27 決定)。threepp の GL 描画は移さず、VRM / glTF 表示に絞った描画部を SDL_GPU で別に書く。詳細は下の «krkrthreepp (VRM) の GPU 版» |

プラグインへ出す口: 下の «プラグインへ GPU を渡す口» を参照。

#### プラグインへ GPU を渡す口 (2026-11-27 実装、Windows の Vulkan・D3D12 で確認)

宣言は `common/visual/GpuPluginIntf.h` (tp_stub に収録。存在判定は `#ifdef TVP_HAS_GPU_PLUGIN_API`)、
GPU モードの実装は `common/visual/gpu/GpuPluginIntf.cpp`、OpenGL ES 版の本体は 2D メッシュの描画だけを GL で
実装した `common/visual/opengl/GpuPluginGL.cpp` (下の «OpenGL ES 版の本体での 2D メッシュの描画»)、どちらでもない
ビルドは «GPU 無し» を返す `common/visual/GpuPluginStub.cpp`。見本を兼ねた試験用プラグインは `tests/gpuplugin/` (下の «確認»)。

今の GLES プラグインは、本体の GL コンテキストに `TVPGLGetProcAddress` で入り、`GLCompositor.capture`
のコールバックの中で «今 bind されている FBO» へ描いている。GPU 版でも同じ使い勝手 (本体が用意した
描画先へ、本体の描画の流れの途中で描く) を、SDL_GPU の上で作る。

##### 基本の考え方: SDL_GPU の生ハンドルを貸す

- **本体の抽象層 (`TVPGpu::Device`) はプラグインに出さない。** 渡すのは SDL_GPU の生ハンドル
  (`SDL_GPUDevice*` / `SDL_GPUCommandBuffer*` / `SDL_GPUTexture*`) で、プラグインは SDL_GPU を
  直接呼ぶ。理由:
  - 3D 描画は抽象層に無いもの (深度テスト・MSAA・浮動小数点テクスチャ・ストレージバッファ・
    コンピュート) を使う。抽象層を広げるより、SDL_GPU そのものを抽象として使う方が早く確実
  - 抽象層は `std::unique_ptr` / `std::vector` / `std::string` を引数に持つ C++ の仮想関数で、
    CRT が別のプラグイン (静的ランタイムでビルドするもの) と DLL 境界を越えて共有できない
  - 別途開発中の SDL_GPU ベースのエンジンとも、描画部を同じコードで共有できる
- デスクトップの SDL3 は共有ライブラリ (`SDL3.dll` 等) なので、プラグインも SDL3 をリンクすれば
  本体と同じ SDL_GPU の実体を呼べる (SDL3 は 3.x の間 ABI 互換。本体と同じかそれより古い版のヘッダーで
  ビルドする)。家庭用ゲーム機はプラグインも本体へ静的リンクなので、そもそも同じ実体
- tp_stub に出すのは **C の関数と POD の構造体だけ** (`TJS_EXP_FUNC_DEF`)。構造体には先頭に大きさ
  (`size`) を持たせ、後から項目を足せるようにする

##### 出す関数

```cpp
// GPU モードでなければ nullptr (= GL 版の経路を使う)
void* TVPGpuGetDevice();                       // SDL_GPUDevice*
uint32_t TVPGpuGetShaderFormats();             // SDL_GPUShaderFormat (SDL_GetGPUShaderFormats と同じ)

// TJS の Texture / Offscreen から GPU テクスチャを取り出す。違えば false
struct tTVPGpuTextureInfo {
    uint32_t size;                 // = sizeof(tTVPGpuTextureInfo)
    void*    texture;              // SDL_GPUTexture*
    uint32_t format;               // SDL_GPUTextureFormat (B8G8R8A8 が無い機種では R8G8B8A8)
    uint32_t width, height;        // 描画に使う大きさ
    uint32_t memoryWidth, memoryHeight;  // 実体の大きさ
    uint32_t flags;                // TVP_GPU_TEXTURE_RENDER_TARGET = 描画先にできる
};
bool TVPGpuGetTextureInfo(const tTJSVariant* obj, tTVPGpuTextureInfo* info);

// 今の Canvas の描画先 (onDraw / GLCompositor.capture のコールバック中など)。無ければ false。
// GL 版の «今 bind されている FBO» に当たる
bool TVPGpuGetCurrentTarget(tTVPGpuTextureInfo* info);

// コマンドバッファを借りる。本体はそこまでに記録した Canvas の描画を積んでから返す。
// End まで本体の Canvas / Texture 系 API を呼んではいけない (呼ぶと例外)
void* TVPGpuBeginExternal();                   // SDL_GPUCommandBuffer*
void  TVPGpuEndExternal();
```

##### 描画の流れと決まり

1. プラグインは TJS から呼ばれた中 (Canvas の `onDraw`、`GLCompositor.capture` のコールバック、
   プラグイン自身のメソッドなど) で `TVPGpuBeginExternal()` を呼び、借りたコマンドバッファに
   自分のレンダーパス・コピー・コンピュートを記録して `TVPGpuEndExternal()` で返す
2. 本体側の実装: Begin で `CloseSegment()` を呼んで記録中の描画を積み、借用中の印を立てる。
   End のあとの Canvas の描画は新しい区間として始まり、描画先を LOAD で読み直す (今の区間の
   切り方と同じなので、追加の仕組みは借用中の印と API の拒否くらい)
3. **GPU への送信 (Submit) は本体だけが行う。** プラグインは借りたコマンドバッファを送信しない。
   読み戻しなどで完了を待つ必要があるときは、別の口 (`TVPGpuSubmitAndWait()` など) を後で足す
4. 描画先: 本体のテクスチャへ直接描いてよいのは `flags` で «描画先にできる» ものだけ。深度・MSAA の
   バッファはプラグインが自分で持ち、最後に本体の描画先へ resolve / コピー / 描画する
5. 色: 本体の描画先は premultiplied α (Canvas の合成の前提)。プラグインは premultiplied で書き込む
6. 寿命: 本体のテクスチャのハンドルはフレームをまたいで持たない (毎回 `TVPGpuGetTextureInfo` で
   取り直す。TJS の Texture が invalidate されると消える)。プラグインが自分のリソースを手放すのは
   いつでもよい (SDL_GPU は使用中のリソースの解放を、コマンドの完了まで待つ)
7. スレッド: すべてメインスレッドから呼ぶ
8. 3D を «レイヤー 1 枚» として出す方法は 2 つ:
   - `GLCompositor.capture(layer, callback)` のコールバック中に描く (GL 版と同じスクリプトで動く。
     ただし結果をレイヤーへ読み戻すので遅い。静止画や小さい表示向け)
   - Offscreen に描いて Canvas の `drawTexture` で出す (読み戻し無し。毎フレーム動かす表示向け)

##### シェーダー

- プラグインのシェーダーは **プラグインが自分で持つ** (本体のパックには混ぜない)。gpushaderc.py の
  `builtin` と同じ形の生成ソース (SPIR-V と DXIL を埋め込んだ `.inc`) をプラグインのビルドで作り、
  読み込み時に `TVPGpuGetShaderFormats()` で形式を選ぶ
- 機種専用形式は、本体の組み込みシェーダーと同じく機種側のビルドで作り直す
  (`--target private --hlsl-compile-vs/-fs`)
- gpushaderc.py の «GLSL ES → 450 への正規化» は Canvas のスクリプト向けなので、プラグインの
  シェーダーは最初から `#version 450` + SDL_GPU の set / binding 規約で書き、`--raw` でパックにする
  (正規化を飛ばす。uniform ブロック・ストレージテクスチャ・ストレージバッファを複数持ってよい)。
  `--raw` のパックのリフレクションには stage ごとの数の行 (`C <v|f> <samplers> <storage_textures>
  <storage_buffers> <uniform_buffers>`) が入り、これを `SDL_CreateGPUShader` の `num_*` に渡す。
  本体の Canvas はこの行を読まないので、`--raw` のパックは ShaderProgram には使えない
- `builtin --prefix P` で生成する配列の名前を変えられる (`P` + `VS_<name>` / `FS_<name>` / `ShaderPack`)
  ```
  gpushaderc.py builtin --raw --prefix MyPlugin -o MyShaders.inc shaders.json
  gpushaderc.py builtin --raw --target dxil --symbol MyPluginShaderPackDXIL -o MyShadersDXIL.inc shaders.json
  ```
- DXIL に埋め込むルートシグネチャは、SDL_GPU の D3D12 がパイプラインごとに作るものと同じ並び
  (サンプラー → ストレージテクスチャ → ストレージバッファ → uniform ブロックの数だけ CBV) に一般化した。
  Canvas の組み込みシェーダーのパックは変更前とバイト一致
- パックの読み方はヘッダーだけの `common/visual/gpu/GpuShaderPack.h` (本体の型に依存しない。
  プラグインへ写して使ってよい)。`tvpgpu::ProgramKey(vs, fs)` でキーを作り `ShaderPack::Find` で引く

##### GL 版との両立

- デスクトップでは、1 つのプラグインに GL 版と GPU 版の描画部を両方入れ、`TVPGpuGetDevice()` が
  nullptr かどうかで実行時に選ぶ (GL 版の本体でも GPU 版の本体でも同じ DLL が動く)
- 2D メッシュの描画口だけで描く描画部は、OpenGL ES 版の本体でもその口が使える (2026-12-10) ので、1 本の描画部で両方の本体に
  対応できる (krkrpocket はそうしている)。ただし Live2D・モーション系は GL 版との機能差があるので、OpenGL ES 版の本体では
  今の GL 版を既定のまま維持する (下の «2D メッシュ版と GL 版の機能差»)
- 家庭用ゲーム機は本体のビルドに合わせて片方だけを静的リンクする

##### 本体側の実装

- `TVPGpu::Device` に `BeginExternal` / `EndExternal` / `InExternal` を足した (SDL 版は
  `GpuDeviceSDL.cpp`)。Begin は記録中の区間を閉じてからコマンドバッファを返し、借用中は描画・転送系
  (`BeginPass` / `Draw` / `ClearColor` / `ClearStencil` / `UploadTexture` / `CopyTexture` /
  `GenerateMipmaps` / `ReadPixels` / `UpdateBuffer`) を例外にする。`EndPass` と、リソース解放時の
  `FlushBeforeRelease` は借用中でも通る (積む描画が無いので何もしない)
- 返し忘れたまま `Submit` に来たら、エラーをログに出して借用を解いてから送る (フレームを止めない)
- `TVPGpu::Texture::NativeFormat()` (SDL 版は `SDL_GPUTextureFormat`) を足した
- 今の描画先は、描画中の Canvas の入れ子のいちばん内側の `CurrentTarget`
  (`TVPGpuGetDrawingCanvasTarget`。beginEffect などの捕捉中はその中間テクスチャ)

##### 確認 (試験用プラグイン tests/gpuplugin)

`-DKRKRZ_BUILD_GPU_PLUGIN_TEST=ON` を付けた GPU モードのビルドで `gputest.dll` が `plugin64/` に出る
(既定では作らない)。プラグインが SDL_GPU を直接使う最小の見本も兼ねる。

```
krkrz64.exe src/core/tests/gpuplugin/data [-gpudriver=direct3d12]
```

緑 (手前 z=0.3) → 赤 (奥 z=0.6) の順に深度付きの三角形を描き、レイヤーへ読み戻して画素を見る。
2026-11-27 に Vulkan・D3D12 とも全 11 項目 OK:

- `GLCompositor.capture` の中で `TVPGpuGetCurrentTarget` の描画先へ描く (重なりは手前の緑 = 深度テスト有効)
- Offscreen (`TVPGpuGetTextureInfo`) へ描き、返したあとに本体の Canvas で `drawTexture` する
  (返したあとの Canvas の描画が描画先を読み直して続く)
- 借りている間に本体の Canvas を呼ぶと例外になり、返したあとは普通に使える

2026-12-03 に macOS (Metal) でも全項目 OK (2D メッシュの項目を含む 26 項目)。macOS ではプラグインを本体のプラグインと同じく
バンドルの `Contents/MacOS` に出す。

分かったこと:

- 向き: NDC の +y が描画先の上 (1 行目の側)。SDL_GPU の規約どおりで、本体の «左上原点» と合う
- 深度は `D32_FLOAT` を使い、無ければ `D16_UNORM` (プラグインが自前で持つ)

##### この先

- krkrthreepp の GPU 版描画部はこの口の上で作った (2026-12-01 試作。下の «krkrthreepp (VRM) の GPU 版»)
- 家庭用ゲーム機での確認: 家庭用機 A へ krkrthreepp を静的プラグインとして組み込み、機種専用形式のシェーダー込みで実機表示を確認 (2026-12-02。Windows と同じ画)。家庭用機 B (Vulkan) も組み込み、SPIR-V のパックのまま実機表示を確認 (2026-12-03。Windows と同じ画)
- Linux / Steam Deck: GPU モードの本体を sniper の Docker 環境でビルドし、Steam Deck の実機で VRM が Windows と同じ画になることを確認 (2026-12-03)

##### 決めていないこと

- 深度・MSAA・浮動小数点の描画先を本体の Offscreen 側にも持たせるか (当面はプラグインが自前で持つ)
- ~~macOS (Metal) の MSL をプラグインのパックにも入れるか~~ → 入れる (2026-12-03。`--raw --target msl`。tests/gpuplugin・
  krkrthreepp は MSL のパックを同梱し、デバイスが MSL のときに使う。エントリポイントは `main0`)
- 本体の SDL3 のバージョンとプラグインのビルドに使う SDL3 ヘッダーの組み合わせを、配布物でどう保証するか

#### krkrthreepp (VRM) の GPU 版 (2026-11-27 方針決定、2026-12-01 試作)

GPU モード (家庭用ゲーム機を含む) でも VRM を表示する。GPU 版は実装済み (上記)。

krkrthreepp の層と GL への依存:

| 層 | 中身 | GL 依存 |
|---|---|---|
| threepp の中核 | シーン構造・数学・glTF 読み込み・アニメーション | 無し |
| VRM ランタイム (`src/vrm/VRM.cpp`) | humanoid・表情・視線・VRMA・揺れ物・制約 | ほぼ無し。MToon だけ GLSL の ShaderMaterial |
| 描画 | threepp の `GLRenderer` (GLES 化した fork) + `GLCompositor` で捕捉してレイヤーへ合成 | 全面 |

方針:

- **threepp の中核と VRM ランタイムは GL 版・GPU 版で共通に使い、描画部だけを 2 本にする。**
  GPU 版の描画部は VRM / glTF 表示に必要なマテリアルに絞る (MToon・unlit・簡易 PBR・スキニング・
  モーフテクスチャ・輪郭線、必要なら影)。シェーダーの種類が固定になるので、本体と同じ事前変換
  (gpushaderc.py → SPIR-V / DXIL / 機種専用形式) でパックにできる
- threepp の `GLRenderer` を丸ごと SDL_GPU へ移すことはしない。マテリアルの組み合わせごとに
  実行時にシェーダーを組み立てる作りで、組み合わせを事前変換で抑えきれない
- threepp 本体に入った `VulkanRenderer` / `WgpuRenderer` は使わない。Vulkan 版はパストレーシング
  寄りで Vulkan デバイスを自前で作り (本体の SDL_GPU デバイスと共有できない)、汎用の ShaderMaterial
  経路が無いので MToon が描けない。WebGPU 版は wgpu-native 依存で WGSL。どちらも家庭用ゲーム機に
  持っていけない
- 描画先は GL 版と同じ «3D を 1 枚のレイヤーとして扱う» 形 (GL 版の `GLCompositor.capture` 相当を、
  GPU 版では Canvas / Offscreen のテクスチャへ描く形で引き継ぐ)
- 別途開発中の SDL_GPU ベースのエンジンでも同じ描画部を使えるよう、吉里吉里に依存しない形で書く

GL 版の開発で今から守ること (GPU 版へ移すときの手戻りを減らす):

- VRM ランタイムから GL を直接呼ばない (GL の呼び出しは描画部とバインド層に閉じる)
- MToon は «マテリアルの定義 (パラメーター)» と «GLSL の実装» を分けておく。定義は GPU 版でもそのまま使う
  (2026-11-28 に分離済み: krkrthreepp の `src/vrm/MToon.hpp` が定義、`src/vrm/MToonGL.cpp` が GL 版。
  GPU 版の描画部は `MToonMaterial` の `params` / `state` を読んで自分のシェーダーへ渡す)

GL 抜きのビルド確認 (2026-11-30):

- threepp (fork) に `THREEPP_WITH_GL` (既定 ON) を足した。OFF で GLRenderer・`renderers/gl`・canvas・
  glad と、GL の描画結果を前提にする部品 (CubeCamera・LidarSensor・Reflector・RendererFactory) を外し、
  `THREEPP_NO_GL` を公開定義する
- krkrthreepp の `test/nogl/` (単独の CMake プロジェクト) で、GL 抜き threepp + VRM ランタイム + GL を
  使わない仮の MToon 描画部をリンクして実行する。Windows (MSVC) では VRM 0.x / 1.0 を読み込んで
  120 フレーム動かせ、表情の UV 移動が描画部の `sync()` まで届く
- 家庭用ゲーム機 2 機種のツールチェーンでもビルドが通る (1 機種は実行ファイルまでリンク、もう 1 機種は
  アプリ側が用意するメモリ確保とエントリポイント以外は解決)。そのために要ったもの:
  - **RTTI**: threepp は `dynamic_cast` / `std::any` を使う。家庭用ゲーム機のツールチェーンは
    `-fno-rtti` が既定のことがあるので、本体側で全体に `-frtti` を付けていない機種では、GPU 版の
    krkrthreepp をビルドするときに少なくとも threepp と VRM の翻訳単位へ `-frtti` を付ける
  - **std::filesystem の操作関数**: 標準ライブラリが `path` だけを持ち `exists` / `absolute` /
    `create_directories` を持たない機種がある。threepp の CMake がコンパイル試験で判定し、無ければ
    `src/threepp/utils/FileSystemCompat.hpp` の代用 (`ifstream` で存在確認) に切り替える。VRM は
    メモリから読むのでこの代用の影響を受けない

試作 (2026-12-01):

- krkrthreepp の `src/gpu/VRMGpuRenderer.{hpp,cpp}` (`krkrvrm::GpuRenderer`) が描画部。吉里吉里に依存せず、
  SDL_GPU のデバイス・コマンドバッファ・描画先テクスチャを受け取って記録だけする (送信しない)。TJS へは
  `Threepp.GPURenderer` として出し、この口 (`TVPGpuGetCurrentTarget` / `TVPGpuGetTextureInfo` /
  `TVPGpuBeginExternal`) で借りて渡す。呼び方は `GLRenderer` と同じ (`GLCompositor.capture` の中で
  `render(scene, camera)`)。GL 版と同じ DLL に両方が入り、`TVPGpuGetDevice()` が nullptr なら作れない
- 描くもの: MToon (VRM ランタイムが読み込み時に登録した対応表から、メッシュのマテリアルで
  `MToonMaterial` を引いて `params` / `state` を読む) と輪郭線、スキニング (骨の行列をストレージ
  バッファで渡す)、モーフ (差分を初回だけ転送し、頂点シェーダーで重みの大きい順に最大 32 個を足す)、不透明 → 半透明の順、
  MSAA。MToon 以外のマテリアルは色・map・emissive だけの固定ライトの簡易表示
- シェーダーは `#version 450` の 2 組 (MToon / 輪郭線) を `gpushaderc.py builtin --raw` で SPIR-V / DXIL の
  パックにしてプラグインに埋め込む。深度は自前 (`D32_FLOAT`、無ければ `D16_UNORM`)、MSAA は自前の
  マルチサンプルテクスチャへ描いて本体の描画先へ resolve する。機種専用形式 (PRIVATE) のパックは、本体の
  組み込みシェーダーと同じく機種側のビルドが作る (CMake の `KRKRTHREEPP_GPU_PRIVATE_VS_CMD` / `_FS_CMD` に
  `--hlsl-compile-vs` / `-fs` と同じコマンドを渡すとビルド時に変換して組み込む。2026-12-02 に家庭用機 A の
  コンパイラで変換できることを確認。骨の行列は機種のコンパイラが行列の `asfloat` を受け付けないので
  ストレージバッファを `vec4` の配列として読む)
- 射影行列は threepp (GL の規約で深度 -1..1) のものを 0..1 に直して使う。上下は反転しない
  (NDC の +y が描画先の上という «確認» の結果どおり、GL 版と同じ向きの画になる)
- 確認 (Windows): GL 版の見比べに使った 9 通りで、MToon の部分は GL 版と同じ見た目。表情の UV 移動・
  VRMA のアニメーション付きのビューアも動く。Vulkan と D3D12 で画素差 1 以内
- 2026-12-02 確認: Offscreen へ直接描く `renderTo` も同じ画。速度は Windows Vulkan・800x800・MSAA 4 で
  GPUDrawDevice の `onDraw` で直接 ≈ 700 fps / Offscreen ≈ 650 fps / `GLCompositor.capture` ≈ 220 fps
  (GL 版 ≈ 900 / 960 / 440)。毎フレームの転送は骨の行列だけ。家庭用ゲーム機 2 機種のツールチェーンで
  描画部のコンパイルが通る
- 2026-12-02: GL の無い本体向けに、プラグインを GL 抜きでビルドできるようにした (CMake の `KRKRTHREEPP_GL`。
  本体が `KRKRZ_USE_OPENGL=OFF` なら既定 OFF。`GLRenderer` を出さず、MToon の実体は GL を使わない版)。
  Windows の GPU モード専用ビルドで GL 込みと同じ画 (バイト一致)。家庭用機 A の本体へ静的プラグインとして組み込み
  (シェーダーは機種専用形式のパックをビルド時に作る)、実機で VRM 0.x / 1.0・表情・輪郭線の 3 通りが Windows と
  同じ画になることを確認 (読み戻して比較、差は縁の数画素)
- 2026-12-03: 速度を見直した。描画の記録の重さの大半は本体が SDL_GPU を Release でもデバッグモードで作っていた
  ためで (上の «ビルド»)、直したあと Windows Vulkan で直接 ≈ 2200 fps (render の CPU 時間 ≈ 0.15 ms)。描画部でも
  不透明の描画をパイプラインごとにまとめた (画はバイト一致)。家庭用機 A (1920x1080) ≈ 0.18 ms・Steam Deck ≈ 0.40 ms
  (どちらも vsync で 60 fps)。Linux の GPU モードの本体で Steam Deck の実機表示も確認 (Windows と同じ画)。
  家庭用機 B (Vulkan) の本体へも組み込み、実機で Windows と同じ画になることを確認 (render の CPU 時間 ≈ 0.9 ms)
- 2026-12-03: macOS (Metal) に対応。`VRMGpuShadersMSL.inc` を足し (骨・モーフのストレージバッファは `[[buffer(1)]]` /
  `[[buffer(2)]]`)、CMake の APPLE 除外を外した。Intel Mac の GPU モードの本体で VRM の試験データ (VRM 1.0 / 0.x) を表示し、
  形・スキニングが GL 版と同じことを確認。試験データは MToon ではないので固定ライトの簡易表示 (GL 版とは陰影が違う。仕様どおり)。
  MToon のモデルでの見比べは未確認
- 残り: シーンのライトや PBR を使う一般の glTF

#### モーション系・Live2D・Effekseer の GPU 版 (2026-12-03 方針決定)

3 つの描画部を読んで、次のように分けることにした。

- **モーション系 (M2 モーション / E-mote)**: ライブラリに、GLES で描く版のほかに **描画コマンドの列を書き出すだけの版**
  (コマンドバッファ版) がある。命令は 2D メッシュ (頂点・UV・頂点色・インデックス)・合成モード・テクスチャの切り替え・
  ステンシルのマスク (内側 / 外側を参照値で指定)・クリップ矩形・色フィルタ・グラデーションワイプ・バッファ合成
  (描画先の一部を取り込んで Photoshop 系の合成やモザイク・ぼかしを掛ける) の 32bit 値の列で、テクスチャは
  展開済み (ABGR) か圧縮のままで受け取れる。手元のデータ (モーションのサンプル一式と E-mote のサンプル 4 本) の命令を
  数えると、使われていたのは通常合成・加算・頂点色 2 倍・ステンシルのマスク・クリップだけで、バッファ合成が出たのは
  それを試すためのデータだけだった
- **Live2D**: 描画データはパーツごとの «メッシュ・テクスチャ・合成モード・マスク» で、モーション系の命令とほぼ同じ種類。
  足りないのはスクリーン色と、R5 のオフスクリーン描画 (パーツを別の面に描いてから合成する) とそれを使う拡張の合成モード。
  独自に足したモザイクはバッファ合成のモザイクと同じ考え方。モデルの読み込み・モーション・物理は Framework のまま使い、
  描画だけを差し替える (Framework の Vulkan 版などの描画部はモザイクを持たないので使わない)
- **Effekseer**: 3D・深度・背景の歪み・ソフトパーティクル・ノードで組むマテリアル・GPU パーティクルがあり、2D の命令には
  載らない。描画部は Effekseer 自身の描画抽象 + 共通部の上にあり (Vulkan 版・WebGPU 版は薄い層)、**SDL_GPU 版の描画部を
  別に書く**。吉里吉里に依存しない形 (SDL3 と Effekseer だけ) にして、そのまま本家へ出せるようにしておく

共通にするもの:

- **2D メッシュの実行部**: 合成モードごとのパイプライン・ステンシルのマスク・クリップ (シザー)・バッファ合成用の描画先の
  取り込みを持ち、決まった形の描画の列 (メッシュとそのときの状態) を描く。本体の Canvas の機能として置き (本体の抽象層
  `TVPGpu::Device` の上なので、後で GL 版も作れる)、プラグインには tp_stub の関数として出す (シェーダーのパックを本体のビルドが作るので、機種専用形式もプラグイン側で用意せずに済む)。
  形式はモーション系の命令を土台にした吉里吉里独自のもの (ライブラリの命令列そのものは本体に入れない) で、
  スクリーン色とオフスクリーンの出し入れを足す
- モーション系のプラグインはコマンドバッファ版のライブラリにつなぎ替え、命令列をこの形式に直して渡す。Live2D は
  描画データから直接この形式を作る。Effekseer とは、プラグインへ GPU を渡す口・シェーダーのパック・テクスチャの転送・
  描画先の取り込みを共通に使う

#### 2D メッシュの描画 (TVPGpuDrawMesh2D) (2026-12-03 実装、Windows の Vulkan・D3D12 で確認)

上の «共通にするもの» の 2D メッシュの実行部。宣言は `common/visual/GpuPluginIntf.h` (tp_stub に収録。存在判定は
`#ifdef TVP_HAS_GPU_MESH2D_API`)、実装は kzgpu の `Mesh2DRenderer` (2026-12-10 に本体の `GpuMesh2D.cpp` から移した。本体は描画先を作る `GpuCanvasMesh2D.cpp`)、
シェーダーは組み込みの `mesh2d` (`shaders/mesh2d.vert` / `mesh2d.frag`) と `mesh2d_mask` (`mesh2d_mask.frag`)。
OpenGL ES 版の本体は GL で同じ意味に描く (下の «OpenGL ES 版の本体での 2D メッシュの描画»)。どちらでもないビルドは
`GpuPluginStub.cpp` が nullptr / false を返す。

プラグインはシェーダーもパイプラインも持たず、SDL3 もリンクしなくてよい (コマンドバッファを借りる
`TVPGpuBeginExternal` も使わない)。本体の Canvas の描画として記録されるので、Canvas の描画と順序どおりに混ぜられる。

関数:

| 関数 | 中身 |
|---|---|
| `TVPGpuCreateMesh2DTexture(w, h, flags)` | テクスチャを作る (中身は透明)。戻り値は不透明なハンドル。`TVP_MESH2D_TEXTURE_MIPMAPS` でミップマップを持つ (書き換えるたびに作り直す。縮小して描くとき滑らか) |
| `TVPGpuUpdateMesh2DTexture(tex, x, y, w, h, pixels, pitch, format)` | 範囲を書き換える。`TVP_MESH2D_PIXEL_BGRA` / `_RGBA` (RGBA は本体で並べ替える)。描画中にも呼べる |
| `TVPGpuReleaseMesh2DTexture(tex)` | 手放す (描画に使った直後でもよい) |
| `TVPGpuDrawMesh2D(batch)` | いちばん内側で描画中の Canvas の描画先へ描く。Canvas の行列と矩形クリップが効く。描画中でなければ false |

描く単位 `tTVPGpuMesh2DBatch`: 頂点 (位置・UV・頂点色 RGBA8) とインデックス (32bit) をまとめて渡し、
描画項目 `tTVPGpuMesh2DItem` の列でその一部ずつを描く (`firstIndex` / `indexCount` / `baseVertex`)。
頂点はまず `matrix` (2x3) で、次に Canvas の行列で描画先へ移す。`size` / `itemSize` に sizeof を入れて
渡すので、後から項目を足しても古いプラグインが壊れない。

描画項目が持つ状態:

- 合成モード: 通常・上書き・加算 (α あり / なし)・減算・乗算・スクリーン・流し込み (EMBED)・α 掛け済みの通常。
  乗算・スクリーンは `post` の `MUL_ALPHA`、焼き込み (リニア) は減算 + `INVERT`、流し込みは `ALPHA_CUTOFF` と組で使う
- 色の処理 (フラグメントシェーダーの順): グレースケール (filter=5 のとき頂点色の前) → 頂点色を掛ける →
  rgb に `colorScale` (頂点色 2 倍) → スクリーン色 → 全体の不透明度 → 色フィルタ (寄せる・加算・減算・反転) → `post`
- マスク: `CLEAR_STENCIL` で塗りつぶし、形を `WRITE` (置き換え) / `INCREMENT` (参照値と同じところを +1 = 内側) /
  `DECREMENT` (-1 = 外側) で書き (色は書かない。α が `maskThreshold` 以下の画素は形に入れない。`ALPHA_MULADD` で
  α を変えられる)、`TEST` で参照値と同じところにだけ色を書く。モーション系のマスクの命令はそのままこの 4 つに対応する
- クリップ: メッシュの座標の矩形。描画先へ移した外接矩形を Canvas の矩形クリップと重ねてシザーにする
  (回転していると外接矩形になる)

試験 (`tests/gpuplugin`、上の «確認» と同じ手順): テクスチャ + 行列、内側のマスク、外側のマスク、クリップ、
加算 + 頂点色 2 倍、色フィルタの 5 通りを描いて画素を見る。2026-12-03 に Vulkan・D3D12 とも全 26 項目 OK。

モーション系のプラグインの GPU 版 (2026-12-03): コマンドバッファ版のライブラリにつなぎ替え、命令列をこの形式に
直して渡す版をビルドで選べるようにした (ライブラリの版はビルド単位で 1 つなので、GL 版と同じ DLL には同居しない。
本体が `KRKRZ_CANVAS_GPU` のとき既定で GPU 版)。TJS の使い方は GL 版と同じ (`GLCompositor.capture` の中で
`onBeginScene` → `render` → `onEndScene`)。同じスクリプトを GL 版の本体と GPU 版の本体で動かして見比べ、
モーション (加算・頂点色 2 倍・クリップ・回転入りの行列) と E-mote (ステンシルのマスク) の絵が GL 版と同じ
(色の差 12 以内。パーティクルは乱数で毎回変わるので除く)、Vulkan と D3D12 はバイト一致。
GPU 版に無いもの: GL コンテキストの復帰 (`onPause` / `setResumeMode` は何もしない)、ソースキャッシュ、圧縮テクスチャのまま載せること。

Live2D のプラグインの GPU 版 (2026-12-03): Cubism Framework に «グラフィックス API を使わず、メッシュ・テクスチャ番号・
合成モード・マスクの描画列を作るだけ» のレンダラ (`Rendering/Mesh`) を足し、ドライバをその版 (`USE_MESH`、`LIVE2D_MESH`)
でビルドして、描画列をこの形式に直して渡す (本体が `KRKRZ_CANVAS_GPU` のとき既定で GPU 版)。テクスチャは
ドライバが png / ktx を展開して本体に作らせる (ミップマップ付き)。マスクはステンシルの 2 値 (`maskThreshold` 0.5)。
TJS の使い方は GL 版と同じ。手元のサンプル 5 体 (マスク・反転マスク・乗算/加算・5.3 の合成モードを含む) と
回転・拡大入りの行列で、GL 版との差は色 50 以内 (縁のぼけ方の違い)、Vulkan と D3D12 は同じ絵。
GL 版と違うところ: マスクの縁が硬い (2 値)、5.3 以降のオフスクリーンを使わない (オフスクリーンの不透明度は子へ掛け、
合成モードは子へ移す。Atop / Out など α の合成で切り抜くものは描かない。描画先を読む色の合成は通常・加算で近似、
オフスクリーンに付いたマスクは使わない)、モザイク (独自拡張) は描かない、裏面の省略はしない。

#### OpenGL ES 版の本体での 2D メッシュの描画 (2026-12-10 実装、Windows の SDL / WINVER で確認)

2D メッシュの描画口は SDL_GPU を使わない (プラグインはテクスチャの作成・更新・解放と `TVPGpuDrawMesh2D` だけを呼ぶ)
ので、OpenGL ES 版の本体 (`KRKRZ_USE_OPENGL`) でも同じ口を GL で実装した。これでメッシュを出す描画部
(モーション系・Live2D・PocketJS) は、**GPU モードと OpenGL ES 版の両方の本体で同じ DLL のまま描ける**
(GL 版と GPU 版の 2 本を持たなくてよい)。SDL_GPU を直接使う描画部 (Effekseer・VRM・試験用プラグイン) は対象外。

- GL の資源はコンテキストの共有範囲 (`TVPGLGetShareGroup()`) ごとに持つ。描画デバイスの切り替えでコンテキストが
  作り直される変種 (WINVER) では、プラグインが作ったテクスチャの中身は失われる (透明になる) ので送り直すこと
- 実装: `common/visual/opengl/GLMesh2D.{h,cpp}` (描く部分。kzgpu の `Mesh2DRenderer::Draw` と同じ順・同じ意味。
  シェーダーは kzgpu の `mesh2d` / `mesh2d_mask` と同じ中身を GLSL ES 1.00 で持つ) と `GpuPluginGL.cpp`
  (tp_stub の `TVPGpu*` と kzgpu の関数表)。関数表の型に kzgpu の純 C ヘッダーを使うので、kzgpu (submodule
  `external/kzgpu`) が無ければ従来どおり `GpuPluginStub.cpp` になる (configure に一行出る)
- 描画先: いちばん内側で描画中の GL Canvas (`TVPGLGetDrawingCanvas`。`BeginDrawing` / `EndDrawing` で積む)。
  Canvas の行列・矩形クリップ・ステンシルクリップが効く。描き終えたら Canvas の GL の状態 (合成・シザー・カリング・
  ステンシル) を戻す (`tTJSNI_Canvas::RestoreGLStateAfterExternal`)
- `TVPGpuGetDevice` / `TVPGpuBeginExternal` / `TVPGpuGetTextureInfo` は «無い» を返し、`TVPGpuGetCurrentTarget` は
  大きさだけを返す (texture / format は 0)。**描画部が «メッシュの描画が使えるか» を見るときは `TVPGpuGetDevice` ではなく
  `TVPGpuGetHostApi` (関数表) の有無で見る** (モーション系・Live2D・krkrpocket はそう直した)
- テクスチャ: GL のコンテキストが有効と言えるのは Canvas の描画中だけなので、描画中でないときの作成・書き換え・解放は
  描画のときまで遅らせる (作る前の書き込みは手元の全面の画素、作ったあとの書き込みは範囲ごとに持つ。解放は描画のときに消す)。
  実体は常に RGBA (BGRA で書かれたら並べ替える)
- インデックス: GLES 3 (または `OES_element_index_uint`) なら 32bit のまま描き、`baseVertex` は頂点の読み始めをずらして
  表す。それ以外 (GLES 2 / WebGL 1) や `baseVertex` が負のときは 16bit に直して描く。頂点・インデックスはバッファに入れて描く (WebGL 向け)
- ステンシル: 描画先のステンシルの有無を `GL_STENCIL_BITS` で見る (Offscreen は D24S8 を持つ)。無ければステンシルを使う項目は描かない
- 確認 (2026-12-10、Windows x64): モーション系・Live2D・krkrpocket の GPU 版の DLL (同じもの) を GL 版の本体
  (SDL / WINVER) で動かし、GPU 版の本体と見比べた。Live2D のサンプル 5 体 + 行列つきと E-mote は差 2 以内、モーションは
  差 12 以内 (パーティクルは乱数で毎回変わるので除く)、krkrpocket は CPU 版と画素単位で一致
- 未対応: GL のコンテキストを作り直したとき (Android の復帰など) の作り直し。家庭用ゲーム機・wasm・Android・iOS の本体での確認

#### 2D メッシュ版と GL 版の機能差 (すり合わせ課題、2026-12-10 記録)

**現状と方針 (2026-12-10 決定)**: OpenGL ES 版の本体では、Live2D・モーション系は **今の GL 版 (GL で直接描く版) を
既定のまま維持する**。2D メッシュ版 (`KRKRLIVE2D_GPU` / `KRKRMOTION_GPU`。GPU モードの本体では既定) は OpenGL ES 版の
本体でも動くようになったが、下の機能差があるので、GL 版から置き換えるのは機能差を詰めてからにする。
どちらを組むかはビルド時のオプションで選ぶ (描画ライブラリの版がビルド単位で 1 つなので、1 つの DLL に両方は入らない)。
krkrpocket は 1 本の DLL で CPU 版と 2D メッシュ版を実行時に切り替える (機能差は無い)。

2D メッシュ版に無いもの (GL 版との差):

| プラグイン | 機能 | 今の 2D メッシュ版 | 詰めるときの候補 |
|---|---|---|---|
| Live2D | モザイク (独自拡張) | 描かない | 描画項目に «描画先の矩形をモザイクにする» 種類を足す (描画先を中間テクスチャへ写して粗く描き戻す)。本体の beginEffect の仕組みが近い |
| Live2D | Cubism 5.3 以降のオフスクリーン合成 | オフスクリーンを使わない近似 (不透明度は子へ掛け、合成モードは子へ移す。Atop / Out など α で切り抜く合成は描かない。描画先を読む色の合成 (Darken・Overlay 等) は通常 / 加算で近似。オフスクリーンに付いたマスクは使わない) | 描画項目に «中間の描画先を開く / 閉じて合成する» 種類を足す (入れ子あり)。描画先を読む合成は、閉じるときに描画先の写しと一緒にシェーダーで合成する |
| Live2D | マスクの縁 | ステンシルの 2 値 (縁が硬い) | マスク用の中間テクスチャ (α) を使う描き方を足す |
| モーション系 | バッファ合成 (0x100 系の合成モード) | 通常合成で描いてログに出す | 上の «描画先を読む合成» と同じ仕組みで足す |
| モーション系 | ソースキャッシュ・圧縮テクスチャのまま載せること | 無効 / RGBA8 へ展開 | テクスチャの作成に圧縮形式を足す (機種ごとの対応形式の確認が要る) |
| 両方 | GL コンテキストの復帰 (`onPause` / `setResumeMode` 等) | 何もしない | 本体側でテクスチャを作り直す口 (OpenGL ES 版の本体の未対応と同じ) |

特に **モザイクとオフスクリーン合成** は 2D メッシュの描画口の形 (描画項目の種類) を広げる話で、GPU モード (kzgpu の
`Mesh2DRenderer`) と OpenGL ES 版 (`GLMesh2D.cpp`) の両方、ほかの SDL_GPU 系エンジンと共有する kzgpu の関数表にも
かかるので、着手前にすり合わせる。

Effekseer のプラグインの GPU 版 (2026-12-03): Effekseer の描画部を SDL_GPU で書いた (`EffekseerRendererSDLGPU`)。
SDL3 と Effekseer だけに依存し、本家へ出せる形にしてある (fork で作業中。krkreffekseer はその取得元のツリーにあれば組み込む)。
2D メッシュの描画口は使わず、プラグインへ GPU を渡す口で本体のコマンドバッファと描画先を借りて直接描く。
- SDL_GPU はレンダーパスの中でコピーできないが、Effekseer は描画の合間に頂点バッファを書き換える。描画部はフレームの描画を
  記録しておき、`EndRendering` (と歪みの背景を取り込む前) にまとめて «転送のコピーパス 1 つ + レンダーパス 1 つ» で出す
- シェーダーは DX11 版の HLSL を dxc で SPIR-V / DXIL にしたもの (生成ヘッダーを同梱。`compile.py`)。ブレンド・カリング・
  サンプラーは DX11 版 / LLGI 版と同じ。投影は D3D 流 (z 0..1)、深度バッファはプラグインが持つ、書き込みは常に premultiplied
- 確認: Effekseer 同梱のサンプル・試験用データと手元のサンプル (スプライト・リボン・リング・軌跡・モデル (ライティング・
  カリング・深度)・歪み (背景の取り込み無し)・透視投影) 計 25 本で、GL 版との差は色 34 以内 (大半は 10 以内。モデルの縁 1 か所だけ 114)、
  描画回数も同じ。Vulkan と D3D12 は同じ絵
- 無いもの: カスタムマテリアル (`.efkmat`)、GPU パーティクル (GL 版の描画部も描かない)、家庭用ゲーム機の専用形式の
  シェーダー (描画部は SPIR-V / DXIL / MSL を持つ。機種向けには外からシェーダーを差し替える口が要る)
- macOS (Metal、2026-12-03): fork の描画部に MSL を足した (`compile.py` が SPIR-V から spirv-cross で MSL を作る。dxc の無い
  macOS では `--msl-only` で既存のヘッダーの SPIR-V から MSL だけを作り直す。`GraphicsDevice.cpp` は MSL のときエントリポイント
  `main0`)。Intel Mac で GL 版と GPU 版の本体の画を比べ、手元のサンプル (efkzip) と同梱の Laser01 で差 1 以内。
  同時に、GL 版が macOS で頂点バッファの更新時に落ちるのを直した (Effekseer の GLExtension.cpp は `__APPLE__` で
  `GL_ARB_map_buffer_range` が無いと glMapBufferRange が nullptr を返す。krkreffekseer の `compat/OpenGLES/ES3/gl.h` で定義)

SDL3 の Vulkan 版の注意 (2026-12-03): SDL はテクスチャを作るたびに初期化用のコマンドバッファを別に送り、その送信で
メモリの詰め直し (defrag) が走ることがある。詰め直しは記録中のコマンドバッファが使っているテクスチャも新しい実体へ移すので、
描画中にテクスチャを作ると記録済みの処理だけが古い実体へ行く (先に積んだ描画先のクリアが消えて前の絵が残る)。
`GpuDeviceSDL.cpp` の `CreateTexture` は、Vulkan で記録中のコマンドバッファがあれば先に送ってから作る。

制限と、まだ無いもの:

- マスクを使うと、描画先のステンシルを上書きする。Canvas の `beginStencilClip` の中で使うと、そのステンシルクリップの
  中身は壊れる (マスクを使わない描画項目は、Canvas のステンシルクリップの判定をそのまま受ける)
- バッファ合成 (モーション系の 0x100 系の合成モード。描画先の一部を取り込んで Photoshop 系の合成・モザイク・ぼかし) は未対応。
  手元のデータでは試験用のデータにしか出ない
- オフスクリーン (Live2D 5.3 の、パーツを別の面に描いてから合成する描画) と、それを使う拡張の合成モードは未対応 (Live2D の GPU 版は近似で描く。上記)
- テクスチャは展開済みの 8bit RGBA / BGRA だけ (圧縮のままの転送は未対応)

### 3. 別途開発中の SDL_GPU ベースのエンジンと合わせる

別途、SDL_GPU を土台にした新しいエンジンを開発中で、描画はそちらと同じ方向 (SDL_GPU) にそろえる。
抽象層・シェーダー変換・プラグインの描画部 (Live2D / Effekseer / モーション系) は、**両方のコードを
参照しあいながら** 進め、共通にできるものは共通にする。

2026-12-03 に見比べた結果:

- あちらにはモーション系のコマンドバッファ版の命令列を SDL_GPU の描画へ直す部分がすでにあり、バッファ合成以外を
  扱っている (ステンシルのマスクの意味づけ・色フィルタ・頂点色 2 倍の扱いは、上の 2D メッシュの実行部の手本にする)
- あちらの Canvas 層 (SDL_GPU の薄い包み + Canvas、約 7700 行) は GLSL を実行時に SPIR-V へ変換する作りで、
  D3D12 や家庭用ゲーム機の機種専用形式を持たない。吉里吉里の Canvas は変換済みのパック (SPIR-V / DXIL / 機種専用形式) を
  使うので、**Canvas 層をまるごと共有するのは今は見送る**。先に 2D メッシュの実行部を吉里吉里に依存しない形で作り、
  両方から使えるようにする。Canvas 層をそろえるなら、シェーダーを変換済みのパックで扱う側 (こちらの形) に寄せる

### 4. 機種展開の方針 (2026-12-03 整理)

- **描画の構造は SDL_GPU (Vulkan / D3D12 / Metal / 家庭用ゲーム機の機種専用) にそろえる。** GL の無い家庭用ゲーム機と
  同じ経路で全機種を描けることが一番の利点。当面は GL 版と GPU 版を併存させ、GPU 版を主にしていく
- GL 版を残す理由: ブラウザ版 (WebGL)、krkrgles や GL を直接呼ぶスクリプト・プラグイン、Vulkan ドライバの出来がばらつく
  古い Android 端末、GPU 版に無い機能 (Live2D のオフスクリーン、Effekseer のカスタムマテリアルなど) が要る作品
- 軽さの見通し: 描画の CPU 負担 (描画回数・ANGLE の変換層) は軽くなり、GPU 側の負担はほぼ同じ、読み戻しは遅くなる。
  CPU のレイヤー合成と転送が主の一般的な画面では大差がなく、効くのは Canvas を多用する画面や VRM / Effekseer / Live2D。
  実測 (Windows、VRM、800x800 MSAA4): 直接描画 GL 版 ≈900 fps → GPU 版 (Vulkan) ≈2200 fps、capture (読み戻し) は
  GL 版 ≈440 fps / GPU 版 ≈220 fps
- **3D をどこまで使うかは未定。** 決まるまでは «全機種で同じ経路 + プラグインの GPU 版は GL 版と同等まで» にとどめる。
  本格的な 3D (シーン・ライト・PBR・影) に進むなら、VRM の描画部を一般の glTF へ広げるか設計し直すかを、上の 3. の
  エンジンと何を共有するかと合わせて決める

機種ごと:

| 機種 | GL 版 | GPU 版 | すること |
|---|---|---|---|
| Windows / Linux | ANGLE または OS の GLES | Vulkan / D3D12 (SPIR-V / DXIL) | 済 |
| 家庭用ゲーム機 | 無し | 機種専用形式 | 本体と VRM は実機確認済み。モーション系・Live2D (2D メッシュ描画口の機種パック) と Effekseer (シェーダーを外から差し替える口) が残り |
| macOS | ANGLE (Metal バックエンド) | Metal (MSL) | 済 (2026-12-03): gpushaderc.py の `--target msl`・本体の組み込みパック・VRM のパック・Effekseer の描画部の compile.py に MSL を足した。Intel Mac で同じ Mac の GL 版と見比べ、Canvas の各機能・Effekseer とも差 1 以内、VRM の表示も確認 («macOS (Metal) の MSL»)。Apple Silicon・MToon のモデル・Live2D は未確認 |
| iOS | ANGLE | Metal (MSL) | macOS の MSL を流用。外枠 (krkrz_ios) の描画方式に GPU 版を足す (全プラグイン静的リンクなので組み込みは外枠側) |
| Android | OS の GLES | Vulkan (SPIR-V) | シェーダーは今のパックで足りる見込み。端末差が大きいので GLES 版を残して切り替える形。各プラグインの CMake の ANDROID 除外を外す |
| ブラウザ | WebGL | 無し | 下記。2D メッシュの描画口は OpenGL ES 版の本体にもある (2026-12-10) ので、メッシュだけで描く描画部 (krkrpocket など) は WebGL の本体でも動く見込み (未確認) |

ブラウザ版 (WebGPU): SDL3 本家の SDL_GPU には WebGPU のバックエンドが無い (2026-12 時点。本家は WebGPU のネイティブ API
が固まるのを待つ方針で、以前の PR は止まっており、Emscripten の WebGPU バインディングも Dawn ベース (emdawnwebgpu) へ
移っている途中)。**ブラウザ版は WebGL (GL 版) のまま本家の対応を待つ。** 自前でバックエンドを作るのは保守が重いのでしない。
プラグインは SDL_GPU の生ハンドルを使うので、対応するなら本体の抽象層だけでなく SDL_GPU の層で要る。本家が対応したら、
SPIR-V から WGSL への変換 (Tint / naga) を gpushaderc.py と Effekseer の描画部の compile.py に足す
