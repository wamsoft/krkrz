//---------------------------------------------------------------------------
// プラグインへ GPU (SDL_GPU) を渡す口
//
// GPU モード (KRKRZ_CANVAS_GPU のビルド) で、プラグインが本体と同じ SDL_GPU デバイスを使い、
// 本体の Canvas の描画の流れの途中に自分の描画を差し込むための関数。本体の抽象層
// (TVPGpu::Device) は出さず、SDL_GPU の生ハンドルを貸す。プラグインは SDL3 をリンクして
// SDL_GPU を直接呼ぶ。設計と決まりは doc/CanvasGPU.md «プラグインへ GPU を渡す口»。
//
// GPU モードでないビルドでも関数そのものはあり、TVPGpuGetDevice が nullptr を返す (= SDL_GPU を
// 直接使うプラグインは GL 版の経路を使う)。ただし OpenGL ES 版の本体は 2D メッシュの描画
// (TVPGpu*Mesh2D*) だけを GL で実装している (opengl/GpuPluginGL.cpp) ので、メッシュだけで描く
// プラグインは TVPGpuGetDevice ではなく TVPGpuGetHostApi の有無で «描けるか» を見る。
//---------------------------------------------------------------------------
#ifndef GpuPluginIntfH
#define GpuPluginIntfH

#include "tjsTypes.h"
#include "tjsVariant.h"

/*[*/
//---------------------------------------------------------------------------
// プラグインへ GPU を渡す口の存在判定マクロ
//   古い tp_stub には TVPGpu* の宣言が無いので、プラグインの GPU 版の経路は
//   #ifdef TVP_HAS_GPU_PLUGIN_API でガードする。
//---------------------------------------------------------------------------
#define TVP_HAS_GPU_PLUGIN_API 1

//! tTVPGpuTextureInfo::flags
#define TVP_GPU_TEXTURE_RENDER_TARGET 0x00000001   // 描画先 (色の書き込み先) にできる

//! GPU テクスチャの情報。呼ぶ側が size に sizeof(tTVPGpuTextureInfo) を入れて渡す
//! (本体はその大きさまで書く。後から項目を足しても古いプラグインが壊れない)
struct tTVPGpuTextureInfo
{
	tjs_uint32 size;
	void * texture;              // SDL_GPUTexture*
	tjs_uint32 format;           // SDL_GPUTextureFormat (B8G8R8A8 の無い機種では R8G8B8A8。色の意味は同じ)
	tjs_uint32 width, height;    // 描画に使う大きさ
	tjs_uint32 memoryWidth, memoryHeight;   // 実体の大きさ
	tjs_uint32 flags;            // TVP_GPU_TEXTURE_*
};

//---------------------------------------------------------------------------
// 2D メッシュの描画 (TVPGpuDrawMesh2D)
//   モーション系・Live2D のような «テクスチャ付き 2D メッシュ + 合成モード + ステンシルのマスク»
//   の描画を本体が代わりに行う。プラグインはシェーダーやパイプラインを持たなくてよい。
//   設計は doc/CanvasGPU.md «2D メッシュの描画»。
//---------------------------------------------------------------------------
#define TVP_HAS_GPU_MESH2D_API 1

//! tTVPGpuMesh2DItem::type
#define TVP_MESH2D_ITEM_DRAW            0   // メッシュを描く
#define TVP_MESH2D_ITEM_CLEAR_STENCIL   1   // ステンシルを stencilRef で塗りつぶす (マスクを作り始める)

//! tTVPGpuMesh2DItem::flags
#define TVP_MESH2D_FLAG_CLIP            0x00000001   // clip の矩形で切る
#define TVP_MESH2D_FLAG_ALPHA_MULADD    0x00000002   // マスクの形を書くとき α = α * alphaMul + alphaAdd
#define TVP_MESH2D_FLAG_TRIANGLE_STRIP  0x00000004   // インデックスを三角形の帯として読む (無ければ三角形の列)

//! tTVPGpuMesh2DItem::blend (色は «そのままの α» の画素。描画先は Canvas と同じ扱い)
#define TVP_MESH2D_BLEND_ALPHA          0   // 通常
#define TVP_MESH2D_BLEND_OPAQUE         1   // 合成しない (上書き)
#define TVP_MESH2D_BLEND_ADD_ALPHA      2   // 加算 (src * a + dst)
#define TVP_MESH2D_BLEND_ADD            3   // 加算 (src + dst)
#define TVP_MESH2D_BLEND_SUBTRACT       4   // 減算 (dst - src * a)
#define TVP_MESH2D_BLEND_MULTIPLY       5   // 乗算 (src * dst + dst * (1 - a))。post に MUL_ALPHA を組み合わせる
#define TVP_MESH2D_BLEND_SCREEN         6   // スクリーン (src + dst * (1 - src))。post に MUL_ALPHA を組み合わせる
#define TVP_MESH2D_BLEND_EMBED          7   // 描画先の不透明な部分の隙間へ流し込む
#define TVP_MESH2D_BLEND_PREMULTIPLIED  8   // α を掛け済みの画素の通常合成

//! tTVPGpuMesh2DItem::stencil (マスク)
#define TVP_MESH2D_STENCIL_NONE         0   // 使わない
#define TVP_MESH2D_STENCIL_WRITE        1   // 形を書く: ステンシルを stencilRef にする (色は書かない)
#define TVP_MESH2D_STENCIL_INCREMENT    2   // 形を書く: stencilRef と同じところを +1 (内側のマスク)
#define TVP_MESH2D_STENCIL_DECREMENT    3   // 形を書く: stencilRef と同じところを -1 (外側のマスク)
#define TVP_MESH2D_STENCIL_TEST         4   // stencilRef と同じところにだけ色を書く

//! tTVPGpuMesh2DItem::filter (色フィルタ。filterColor の a が強さ)
#define TVP_MESH2D_FILTER_NONE          0
#define TVP_MESH2D_FILTER_BLEND         1   // filterColor へ寄せる
#define TVP_MESH2D_FILTER_ADD           2
#define TVP_MESH2D_FILTER_SUBTRACT      3
#define TVP_MESH2D_FILTER_NEGATE        4   // 色を反転する
#define TVP_MESH2D_FILTER_GRAYSCALE     5   // 頂点色を掛ける前にグレースケールにする

//! tTVPGpuMesh2DItem::post (合成モードと組で使う後処理)
#define TVP_MESH2D_POST_NONE            0
#define TVP_MESH2D_POST_INVERT          1   // rgb = 1 - rgb (焼き込み (リニア) を減算で作る)
#define TVP_MESH2D_POST_MUL_ALPHA       2   // rgb *= a (乗算・スクリーン)
#define TVP_MESH2D_POST_ALPHA_CUTOFF    3   // a が 0 の画素を捨てる (EMBED)

//! TVPGpuCreateMesh2DTexture の flags
#define TVP_MESH2D_TEXTURE_MIPMAPS      0x00000001   // ミップマップを持つ (縮小して描くと滑らか。書き換えるたびに作り直す)

//! TVPGpuUpdateMesh2DTexture の画素の並び
#define TVP_MESH2D_PIXEL_BGRA           0   // B,G,R,A (吉里吉里の Bitmap と同じ)
#define TVP_MESH2D_PIXEL_RGBA           1   // R,G,B,A

//! 描画 1 回ぶん (呼ぶ側が tTVPGpuMesh2DBatch::itemSize に sizeof を入れる)
struct tTVPGpuMesh2DItem
{
	tjs_uint32 type;             // TVP_MESH2D_ITEM_*
	tjs_uint32 flags;            // TVP_MESH2D_FLAG_*
	void * texture;              // TVPGpuCreateMesh2DTexture の戻り値。nullptr なら白
	tjs_uint32 blend;            // TVP_MESH2D_BLEND_*
	tjs_uint32 stencil;          // TVP_MESH2D_STENCIL_*
	tjs_uint32 stencilRef;       // ステンシルの参照値 (CLEAR_STENCIL では塗りつぶす値)
	tjs_uint32 firstIndex;       // インデックス配列の開始位置
	tjs_uint32 indexCount;
	tjs_int32 baseVertex;        // インデックスに足す値
	tjs_uint32 filter;           // TVP_MESH2D_FILTER_*
	tjs_uint32 post;             // TVP_MESH2D_POST_*
	float colorScale;            // 頂点色の rgb の倍率 (頂点色 2 倍なら 2)
	float filterColor[4];        // 色フィルタの色 (0〜1)。a が強さ
	float screenColor[3];        // スクリーン色 (0〜1。rgb + s - rgb * s)。使わなければ 0
	float alphaMul, alphaAdd;    // TVP_MESH2D_FLAG_ALPHA_MULADD のとき
	float clip[4];               // left, top, right, bottom (メッシュの座標。TVP_MESH2D_FLAG_CLIP のとき)
};

//! メッシュの集まり。頂点は matrix で描画先の座標 (Canvas の行列を掛ける前) へ移す
struct tTVPGpuMesh2DBatch
{
	tjs_uint32 size;             // = sizeof(tTVPGpuMesh2DBatch)
	tjs_uint32 itemSize;         // = sizeof(tTVPGpuMesh2DItem)
	float matrix[6];             // x' = m0*x + m2*y + m4, y' = m1*x + m3*y + m5
	float opacity;               // 全体の不透明度 (0〜1)
	float maskThreshold;         // マスクの形に入れる α の下限 (この値以下は捨てる。0 なら 64/255)
	const float * positions;     // x, y を vertexCount 組
	const float * texCoords;     // u, v を vertexCount 組 (左上が 0,0)
	const tjs_uint32 * colors;   // 頂点色 (メモリ上 R,G,B,A)。nullptr なら白
	tjs_uint32 vertexCount;
	const tjs_uint32 * indices;
	tjs_uint32 indexCount;
	const tTVPGpuMesh2DItem * items;
	tjs_uint32 itemCount;
};
/*]*/

TJS_EXP_FUNC_DEF(void *, TVPGpuGetDevice, ());
	// 本体の SDL_GPUDevice*。GPU モードでなければ nullptr

TJS_EXP_FUNC_DEF(tjs_uint32, TVPGpuGetShaderFormats, ());
	// デバイスが受け付けるシェーダー形式 (SDL_GPUShaderFormat のビット和)。GPU モードでなければ 0

TJS_EXP_FUNC_DEF(bool, TVPGpuGetTextureInfo, (const tTJSVariant * obj, tTVPGpuTextureInfo * info));
	// TJS の Texture / Offscreen から GPU テクスチャを取り出す。違えば false。
	// ハンドルはフレームをまたいで持たないこと (Texture が invalidate されると消える)

TJS_EXP_FUNC_DEF(bool, TVPGpuGetCurrentTarget, (tTVPGpuTextureInfo * info));
	// いちばん内側で描画中の Canvas の描画先 (onDraw / GLCompositor.capture のコールバック中など)。
	// GL 版の «今 bind されている FBO» に当たる。描画中でなければ false

TJS_EXP_FUNC_DEF(void *, TVPGpuBeginExternal, ());
	// コマンドバッファ (SDL_GPUCommandBuffer*) を借りる。本体はそこまでに記録した Canvas の
	// 描画を積んでから返す。TVPGpuEndExternal までの間、本体の Canvas / Texture 系の描画・転送は
	// 例外になる。借りたコマンドバッファを送信 (Submit) してはいけない。GPU モードでなければ nullptr

TJS_EXP_FUNC_DEF(void, TVPGpuEndExternal, ());
	// 借りたコマンドバッファを返す。このあとの Canvas の描画は描画先を読み直して続ける

TJS_EXP_FUNC_DEF(void *, TVPGpuCreateMesh2DTexture, (tjs_uint width, tjs_uint height, tjs_uint32 flags));
	// TVPGpuDrawMesh2D で使うテクスチャを作る (中身は透明)。flags は TVP_MESH2D_TEXTURE_*。
	// GPU モードでなければ nullptr

TJS_EXP_FUNC_DEF(bool, TVPGpuUpdateMesh2DTexture, (void * texture, tjs_uint x, tjs_uint y, tjs_uint width, tjs_uint height, const void * pixels, tjs_int pitch, tjs_uint32 pixelFormat));
	// テクスチャの範囲を書き換える。pixels は 1 行目が上、pixelFormat は TVP_MESH2D_PIXEL_*。
	// 描画中 (TVPGpuBeginExternal の借用中を除く) にも呼べる

TJS_EXP_FUNC_DEF(void, TVPGpuReleaseMesh2DTexture, (void * texture));
	// テクスチャを手放す (描画に使った直後でもよい)

TJS_EXP_FUNC_DEF(bool, TVPGpuDrawMesh2D, (const tTVPGpuMesh2DBatch * batch));
	// いちばん内側で描画中の Canvas の描画先へ描く (Canvas の行列と矩形クリップが効く)。
	// 描画中でなければ、または GPU モードでなければ false

TJS_EXP_FUNC_DEF(const void *, TVPGpuGetHostApi, ());
	// 上の TVPGpu* と同じ機能の純 C 関数表 (kzgpu_host_api。kzgpu の kzgpu_host_api.h) を返す。
	// 吉里吉里Z 以外 (kzgpu を使うほかのエンジン) とも共通の形なので、エンジンに依らない
	// 描画部はこの表だけを相手にすれば両方で動く。表の size / version を確かめてから使うこと。
	// GPU モードでなければ nullptr。表はプロセスの終わりまで有効

#endif
