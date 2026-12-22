//---------------------------------------------------------------------------
// プラグインへ GPU (SDL_GPU) を渡す口: GPU モードの実装
// (GPU モードでないビルドは common/visual/GpuPluginStub.cpp)
//
// 中身は kzgpu の純 C 関数表 (kzgpu_host_api。ほかの SDL_GPU 系エンジンと共通)。
// tp_stub の TVPGpu* はその表を呼ぶ薄い包みで、表そのものも TVPGpuGetHostApi で渡す
// (エンジンに依らない描画部は表だけを相手にする)。描画先は «いちばん内側で描画中の Canvas»
// で、kzgpu には描画のたびに問い合わせる形 (SetCurrentTargetProvider) で知らせる。
// TJS の Texture / Offscreen から GPU テクスチャを取り出す TVPGpuGetTextureInfo だけは吉里吉里Z 固有。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "GpuPluginIntf.h"
#include "GpuCanvasIntf.h"
#include "GpuHostApi.h"
#include "kzgpu_host_api.h"
#include <algorithm>
#include <cstring>
#include <cstddef>
#include <type_traits>

using namespace TVPGpu;

// tp_stub の構造体と定数は kzgpu のものと同じ並び・値 (そのまま渡す)
#define TVP_GPU_SAME_LAYOUT( a, b ) \
	static_assert( sizeof(a) == sizeof(b), #a " and " #b " differ in size" )
TVP_GPU_SAME_LAYOUT( tTVPGpuTextureInfo, kzgpu_texture_info );
TVP_GPU_SAME_LAYOUT( tTVPGpuMesh2DItem, kzgpu_mesh2d_item );
TVP_GPU_SAME_LAYOUT( tTVPGpuMesh2DBatch, kzgpu_mesh2d_batch );
static_assert( offsetof( tTVPGpuTextureInfo, flags ) == offsetof( kzgpu_texture_info, flags ), "tTVPGpuTextureInfo" );
static_assert( offsetof( tTVPGpuMesh2DItem, clip ) == offsetof( kzgpu_mesh2d_item, clip ), "tTVPGpuMesh2DItem" );
static_assert( offsetof( tTVPGpuMesh2DItem, filterColor ) == offsetof( kzgpu_mesh2d_item, filterColor ), "tTVPGpuMesh2DItem" );
static_assert( offsetof( tTVPGpuMesh2DBatch, items ) == offsetof( kzgpu_mesh2d_batch, items ), "tTVPGpuMesh2DBatch" );
static_assert( offsetof( tTVPGpuMesh2DBatch, itemCount ) == offsetof( kzgpu_mesh2d_batch, itemCount ), "tTVPGpuMesh2DBatch" );
static_assert( TVP_GPU_TEXTURE_RENDER_TARGET == KZGPU_TEXTURE_RENDER_TARGET, "flags" );
static_assert( TVP_MESH2D_ITEM_CLEAR_STENCIL == KZGPU_MESH2D_ITEM_CLEAR_STENCIL, "item type" );
static_assert( TVP_MESH2D_FLAG_TRIANGLE_STRIP == KZGPU_MESH2D_FLAG_TRIANGLE_STRIP, "item flags" );
static_assert( TVP_MESH2D_BLEND_PREMULTIPLIED == KZGPU_MESH2D_BLEND_PREMULTIPLIED, "blend" );
static_assert( TVP_MESH2D_STENCIL_TEST == KZGPU_MESH2D_STENCIL_TEST, "stencil" );
static_assert( TVP_MESH2D_FILTER_GRAYSCALE == KZGPU_MESH2D_FILTER_GRAYSCALE, "filter" );
static_assert( TVP_MESH2D_POST_ALPHA_CUTOFF == KZGPU_MESH2D_POST_ALPHA_CUTOFF, "post" );
static_assert( TVP_MESH2D_TEXTURE_MIPMAPS == KZGPU_MESH2D_TEXTURE_MIPMAPS, "texture flags" );
static_assert( TVP_MESH2D_PIXEL_RGBA == KZGPU_MESH2D_PIXEL_RGBA, "pixel format" );

namespace {

//! 関数表 (初めて使うときに描画先の問い合わせ先を登録する)
const kzgpu_host_api* Api()
{
	static bool registered = false;
	if( !registered ) {
		registered = true;
		SetCurrentTargetProvider( []( DrawTarget& t ) {
			tTJSNI_GpuCanvas* c = TVPGpuGetDrawingCanvas();
			return c && c->BuildMesh2DTarget( t );
		} );
	}
	return GetHostApi();
}

bool CheckInfo( const tTVPGpuTextureInfo* info )
{
	// size の次の項目 (texture) まで入らない大きさは受け付けない
	return info && info->size >= offsetof( tTVPGpuTextureInfo, format );
}

} // namespace

const void * TVPGpuGetHostApi()
{
	return Api();
}

void * TVPGpuGetDevice()
{
	return Api()->getDevice();
}

tjs_uint32 TVPGpuGetShaderFormats()
{
	return Api()->getShaderFormats();
}

bool TVPGpuGetTextureInfo( const tTJSVariant * obj, tTVPGpuTextureInfo * info )
{
	if( !obj || !CheckInfo( info ) ) return false;
	iTVPGpuDrawable* d = TVPGetGpuDrawable( obj );
	if( !d ) return false;
	Texture* tex = d->GetGpuTexture();
	if( !tex ) return false;
	tTVPGpuTextureInfo out = {};
	out.size = sizeof(out);
	out.texture = tex->NativeHandle();
	out.format = tex->NativeFormat();
	out.width = d->GetWidth();
	out.height = d->GetHeight();
	out.memoryWidth = tex->Width();
	out.memoryHeight = tex->Height();
	out.flags = tex->GetDesc().renderTarget ? TVP_GPU_TEXTURE_RENDER_TARGET : 0;
	// 呼ぶ側の構造体の大きさまでだけ書く (size は呼ぶ側の値のまま)
	const tjs_uint32 callerSize = info->size;
	memcpy( info, &out, std::min<tjs_uint32>( callerSize, (tjs_uint32)sizeof(out) ) );
	info->size = callerSize;
	return true;
}

bool TVPGpuGetCurrentTarget( tTVPGpuTextureInfo * info )
{
	if( !CheckInfo( info ) ) return false;
	return Api()->getCurrentTarget( (kzgpu_texture_info*)info ) != 0;
}

void * TVPGpuBeginExternal()
{
	return Api()->beginExternal();
}

void TVPGpuEndExternal()
{
	Api()->endExternal();
}

void * TVPGpuCreateMesh2DTexture( tjs_uint width, tjs_uint height, tjs_uint32 flags )
{
	return Api()->createMesh2DTexture( width, height, flags );
}

bool TVPGpuUpdateMesh2DTexture( void * texture, tjs_uint x, tjs_uint y, tjs_uint width, tjs_uint height,
	const void * pixels, tjs_int pitch, tjs_uint32 pixelFormat )
{
	return Api()->updateMesh2DTexture( texture, x, y, width, height, pixels, pitch, pixelFormat ) != 0;
}

void TVPGpuReleaseMesh2DTexture( void * texture )
{
	Api()->releaseMesh2DTexture( texture );
}

bool TVPGpuDrawMesh2D( const tTVPGpuMesh2DBatch * batch )
{
	if( !batch || batch->size < sizeof(tTVPGpuMesh2DBatch) ) return false;
	return Api()->drawMesh2D( (const kzgpu_mesh2d_batch*)batch ) != 0;
}
