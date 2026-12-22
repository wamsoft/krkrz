//---------------------------------------------------------------------------
// プラグインへ «GPU を渡す口» の OpenGL ES 版 (KRKRZ_USE_OPENGL のビルド)
//
// SDL_GPU のデバイスは無いので TVPGpuGetDevice / BeginExternal などは «無い» を返すが、
// 2D メッシュの描画 (テクスチャの作成・更新・解放と DrawMesh2D) だけは GL で実装する
// (GLMesh2D.cpp)。描画先は «いちばん内側で描画中の Canvas»。
// kzgpu の関数表 (kzgpu_host_api) も同じ中身で渡すので、メッシュを出す描画部
// (モーション系・Live2D・PocketJS など) は GPU モードと同じ DLL のまま描ける。
// 描画部が «メッシュの描画が使えるか» を見るときは、TVPGpuGetDevice ではなく
// TVPGpuGetHostApi の表 (drawMesh2D など 4 つの関数があるか) を見る。
// GPU モードの実装は common/visual/gpu/GpuPluginIntf.cpp、どちらでもないビルドは GpuPluginStub.cpp。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "GpuPluginIntf.h"
#include "GLMesh2D.h"
#include "CanvasIntf.h"
#include "DebugIntf.h"
#include "kzgpu_host_api.h"
#include <cstddef>
#include <cstring>

// tp_stub の構造体と定数は kzgpu のものと同じ並び・値 (そのまま渡す)
static_assert( sizeof(tTVPGpuTextureInfo) == sizeof(kzgpu_texture_info), "tTVPGpuTextureInfo" );
static_assert( sizeof(tTVPGpuMesh2DItem) == sizeof(kzgpu_mesh2d_item), "tTVPGpuMesh2DItem" );
static_assert( sizeof(tTVPGpuMesh2DBatch) == sizeof(kzgpu_mesh2d_batch), "tTVPGpuMesh2DBatch" );
static_assert( offsetof( tTVPGpuMesh2DBatch, items ) == offsetof( kzgpu_mesh2d_batch, items ), "tTVPGpuMesh2DBatch" );

namespace {

void* ApiGetDevice() { return nullptr; }
uint32_t ApiGetShaderFormats() { return 0; }

int ApiGetCurrentTarget( kzgpu_texture_info* info )
{
	if( !info || info->size < offsetof( kzgpu_texture_info, format ) ) return 0;
	tTJSNI_Canvas* c = TVPGLGetDrawingCanvas();
	if( !c ) return 0;
	tTVPGLMesh2DTarget tg;
	if( !c->BuildMesh2DTarget( tg ) ) return 0;
	// GL 版は SDL_GPU のテクスチャを持たない (texture / format は 0)。大きさだけ返す
	kzgpu_texture_info out = {};
	out.size = sizeof(out);
	out.width = out.memoryWidth = tg.width;
	out.height = out.memoryHeight = tg.height;
	const uint32_t callerSize = info->size;
	memcpy( info, &out, callerSize < sizeof(out) ? callerSize : sizeof(out) );
	info->size = callerSize;
	return 1;
}

void* ApiBeginExternal() { return nullptr; }
void ApiEndExternal() {}

void* ApiCreateTexture( uint32_t w, uint32_t h, uint32_t flags )
{
	return tTVPGLMesh2DRenderer::Get().CreateTexture( w, h, flags );
}

int ApiUpdateTexture( void* tex, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void* pixels, int32_t pitch, uint32_t fmt )
{
	return tTVPGLMesh2DRenderer::Get().UpdateTexture( tex, x, y, w, h, pixels, pitch, fmt ) ? 1 : 0;
}

void ApiReleaseTexture( void* tex )
{
	tTVPGLMesh2DRenderer::Get().ReleaseTexture( tex );
}

int ApiDrawMesh2D( const kzgpu_mesh2d_batch* batch )
{
	if( !batch || batch->size < sizeof(kzgpu_mesh2d_batch) ) return 0;
	tTJSNI_Canvas* c = TVPGLGetDrawingCanvas();
	if( !c ) return 0;
	tTVPGLMesh2DTarget tg;
	if( !c->BuildMesh2DTarget( tg ) ) return 0;
	return tTVPGLMesh2DRenderer::Get().Draw( tg, *(const tTVPGpuMesh2DBatch*)batch ) ? 1 : 0;
}

void ApiLog( int level, const char* message )
{
	if( !message ) return;
	ttstr msg( message );   // UTF-8
	if( level >= KZGPU_LOG_WARN ) TVPAddImportantLog( msg );
	else TVPAddLog( msg );
}

const kzgpu_host_api* Api()
{
	static const kzgpu_host_api api = {
		sizeof(kzgpu_host_api), KZGPU_HOST_API_VERSION,
		ApiGetDevice, ApiGetShaderFormats, ApiGetCurrentTarget,
		ApiBeginExternal, ApiEndExternal,
		ApiCreateTexture, ApiUpdateTexture, ApiReleaseTexture, ApiDrawMesh2D,
		ApiLog,
	};
	return &api;
}

} // namespace

const void * TVPGpuGetHostApi() { return Api(); }
void * TVPGpuGetDevice() { return nullptr; }
tjs_uint32 TVPGpuGetShaderFormats() { return 0; }
bool TVPGpuGetTextureInfo( const tTJSVariant *, tTVPGpuTextureInfo * ) { return false; }
bool TVPGpuGetCurrentTarget( tTVPGpuTextureInfo * info ) { return ApiGetCurrentTarget( (kzgpu_texture_info*)info ) != 0; }
void * TVPGpuBeginExternal() { return nullptr; }
void TVPGpuEndExternal() {}

void * TVPGpuCreateMesh2DTexture( tjs_uint width, tjs_uint height, tjs_uint32 flags )
{
	return ApiCreateTexture( width, height, flags );
}

bool TVPGpuUpdateMesh2DTexture( void * texture, tjs_uint x, tjs_uint y, tjs_uint width, tjs_uint height,
	const void * pixels, tjs_int pitch, tjs_uint32 pixelFormat )
{
	return ApiUpdateTexture( texture, x, y, width, height, pixels, pitch, pixelFormat ) != 0;
}

void TVPGpuReleaseMesh2DTexture( void * texture ) { ApiReleaseTexture( texture ); }

bool TVPGpuDrawMesh2D( const tTVPGpuMesh2DBatch * batch )
{
	return ApiDrawMesh2D( (const kzgpu_mesh2d_batch*)batch ) != 0;
}
