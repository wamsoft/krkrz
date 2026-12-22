//---------------------------------------------------------------------------
// プラグインへ GPU を渡す口 (common/visual/GpuPluginIntf.h) の試験用プラグイン
//
// GPU モードの本体で、本体と同じ SDL_GPU デバイスに深度付きの三角形を 2 枚描く。
// 緑 (手前 z=0.3) を先に、赤 (奥 z=0.6) を後に描くので、深度テストが効いていれば
// 重なった中央は緑のまま残る。プラグインが SDL_GPU を直接使う最小の見本も兼ねる。
// 試験スクリプトは tests/gpuplugin/data/startup.tjs。
//
// TJS (グローバル GpuPluginTest):
//   info()            "device=<0|1> formats=0x.. hostapi=<0|1>" を返す (hostapi: TVPGpuGetHostApi の表が使える)
//   drawTo(obj)       Texture / Offscreen (描画先にできるもの) へ描く。描けたら true
//   drawCurrent()     いま描画中の Canvas の描画先へ描く (GLCompositor.capture の中など)
//   misuse(func)      コマンドバッファを借りたまま func を呼ぶ。func の中で例外が出たら true
//   mesh2d(kind)      いま描画中の Canvas へ TVPGpuDrawMesh2D で描く (kind ごとの絵は Mesh2D() の中)
//---------------------------------------------------------------------------
#include "tp_stub.h"
#include "GpuShaderPack.h"
#include "kzgpu_host_api.h"
#include "GpuTestShaders.inc"
#include "GpuTestShadersDXIL.inc"
#include "GpuTestShadersMSL.inc"

#include <SDL3/SDL.h>
#include <string>
#include <vector>

namespace {

SDL_GPUDevice* Dev = nullptr;
SDL_GPUGraphicsPipeline* Pipeline = nullptr;
SDL_GPUTextureFormat PipelineColor = SDL_GPU_TEXTUREFORMAT_INVALID;
SDL_GPUTexture* Depth = nullptr;
Uint32 DepthW = 0, DepthH = 0;
SDL_GPUTextureFormat DepthFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
SDL_GPUBuffer* VB = nullptr;
bool VBUploaded = false;

struct Vertex { float x, y, z; float r, g, b, a; };
const Vertex Vertices[6] = {
	// 緑: 手前 (z = 0.3)、小さい
	{ -0.5f, -0.5f, 0.3f, 0, 1, 0, 1 }, { 0.5f, -0.5f, 0.3f, 0, 1, 0, 1 }, { 0.0f, 0.5f, 0.3f, 0, 1, 0, 1 },
	// 赤: 奥 (z = 0.6)、大きい
	{ -0.9f, -0.9f, 0.6f, 1, 0, 0, 1 }, { 0.9f, -0.9f, 0.6f, 1, 0, 0, 1 }, { 0.0f, 0.9f, 0.6f, 1, 0, 0, 1 },
};

void* MeshTex = nullptr;   // 左半分 赤・右半分 青 (α 0.5) の 16x16

void Release()
{
	if( MeshTex ) TVPGpuReleaseMesh2DTexture( MeshTex );
	MeshTex = nullptr;
	if( !Dev ) return;
	if( Pipeline ) SDL_ReleaseGPUGraphicsPipeline( Dev, Pipeline );
	if( Depth ) SDL_ReleaseGPUTexture( Dev, Depth );
	if( VB ) SDL_ReleaseGPUBuffer( Dev, VB );
	Pipeline = nullptr; Depth = nullptr; VB = nullptr;
	VBUploaded = false;
	Dev = nullptr;
}

bool EnsureDevice()
{
	SDL_GPUDevice* d = (SDL_GPUDevice*)TVPGpuGetDevice();
	if( !d ) return false;
	if( d != Dev ) { Release(); Dev = d; }
	return true;
}

SDL_GPUShader* CreateShader( const tvpgpu::ShaderPack::Entry& e, bool vertex, SDL_GPUShaderFormat fmt )
{
	SDL_GPUShaderCreateInfo ci = {};
	ci.code = vertex ? e.vs : e.fs;
	ci.code_size = vertex ? e.vsSize : e.fsSize;
	// spirv-cross は MSL のエントリポイントを main0 に改名する
	ci.entrypoint = fmt == SDL_GPU_SHADERFORMAT_MSL ? "main0" : "main";
	ci.format = fmt;
	ci.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
	const tvpgpu::ShaderPack::Counts& c = vertex ? e.vsCounts : e.fsCounts;
	ci.num_samplers = c.samplers;
	ci.num_storage_textures = c.storageTextures;
	ci.num_storage_buffers = c.storageBuffers;
	ci.num_uniform_buffers = c.uniformBuffers;
	return SDL_CreateGPUShader( Dev, &ci );
}

bool EnsurePipeline( SDL_GPUTextureFormat color )
{
	if( Pipeline && PipelineColor == color ) return true;
	if( Pipeline ) { SDL_ReleaseGPUGraphicsPipeline( Dev, Pipeline ); Pipeline = nullptr; }

	if( DepthFormat == SDL_GPU_TEXTUREFORMAT_INVALID ) {
		DepthFormat = SDL_GPUTextureSupportsFormat( Dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
			SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET ) ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT : SDL_GPU_TEXTUREFORMAT_D16_UNORM;
	}

	// 形式に合うパックを選ぶ
	const Uint32 formats = TVPGpuGetShaderFormats();
	tvpgpu::ShaderPack pack;
	SDL_GPUShaderFormat fmt;
	if( formats & SDL_GPU_SHADERFORMAT_SPIRV ) {
		pack.Open( GpuTestShaderPack, GpuTestShaderPackSize );
		fmt = SDL_GPU_SHADERFORMAT_SPIRV;
	} else if( formats & SDL_GPU_SHADERFORMAT_DXIL ) {
		pack.Open( GpuTestShaderPackDXIL, GpuTestShaderPackDXILSize );
		fmt = SDL_GPU_SHADERFORMAT_DXIL;
	} else if( formats & SDL_GPU_SHADERFORMAT_MSL ) {
		pack.Open( GpuTestShaderPackMSL, GpuTestShaderPackMSLSize );
		fmt = SDL_GPU_SHADERFORMAT_MSL;
	} else {
		TVPAddLog( TJS_W("gputest: no usable shader format") );
		return false;
	}
	const tvpgpu::ShaderPack::Entry* e = pack.Find( tvpgpu::ProgramKey( GpuTestVS_tri, GpuTestFS_tri ) );
	if( !e ) { TVPAddLog( TJS_W("gputest: shader not found in pack") ); return false; }
	SDL_GPUShader* vs = CreateShader( *e, true, fmt );
	SDL_GPUShader* fs = CreateShader( *e, false, fmt );
	if( !vs || !fs ) {
		TVPAddLog( ttstr( TJS_W("gputest: cannot create shader: ") ) + ttstr( SDL_GetError() ) );
		if( vs ) SDL_ReleaseGPUShader( Dev, vs );
		if( fs ) SDL_ReleaseGPUShader( Dev, fs );
		return false;
	}

	SDL_GPUVertexBufferDescription vbd = {};
	vbd.slot = 0;
	vbd.pitch = sizeof(Vertex);
	vbd.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
	SDL_GPUVertexAttribute attrs[2] = {};
	attrs[0].location = 0; attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attrs[0].offset = 0;
	attrs[1].location = 1; attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4; attrs[1].offset = sizeof(float) * 3;

	SDL_GPUColorTargetDescription ctd = {};
	ctd.format = color;

	SDL_GPUGraphicsPipelineCreateInfo pci = {};
	pci.vertex_shader = vs;
	pci.fragment_shader = fs;
	pci.vertex_input_state.vertex_buffer_descriptions = &vbd;
	pci.vertex_input_state.num_vertex_buffers = 1;
	pci.vertex_input_state.vertex_attributes = attrs;
	pci.vertex_input_state.num_vertex_attributes = 2;
	pci.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
	pci.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
	pci.depth_stencil_state.enable_depth_test = true;
	pci.depth_stencil_state.enable_depth_write = true;
	pci.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
	pci.target_info.color_target_descriptions = &ctd;
	pci.target_info.num_color_targets = 1;
	pci.target_info.has_depth_stencil_target = true;
	pci.target_info.depth_stencil_format = DepthFormat;
	Pipeline = SDL_CreateGPUGraphicsPipeline( Dev, &pci );
	SDL_ReleaseGPUShader( Dev, vs );
	SDL_ReleaseGPUShader( Dev, fs );
	if( !Pipeline ) {
		TVPAddLog( ttstr( TJS_W("gputest: cannot create pipeline: ") ) + ttstr( SDL_GetError() ) );
		return false;
	}
	PipelineColor = color;
	return true;
}

bool EnsureDepth( Uint32 w, Uint32 h )
{
	if( Depth && DepthW == w && DepthH == h ) return true;
	if( Depth ) SDL_ReleaseGPUTexture( Dev, Depth );
	SDL_GPUTextureCreateInfo ci = {};
	ci.type = SDL_GPU_TEXTURETYPE_2D;
	ci.format = DepthFormat;
	ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
	ci.width = w; ci.height = h;
	ci.layer_count_or_depth = 1;
	ci.num_levels = 1;
	Depth = SDL_CreateGPUTexture( Dev, &ci );
	DepthW = w; DepthH = h;
	return Depth != nullptr;
}

bool EnsureVertexBuffer( SDL_GPUCommandBuffer* cmd )
{
	if( !VB ) {
		SDL_GPUBufferCreateInfo bci = {};
		bci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
		bci.size = sizeof(Vertices);
		VB = SDL_CreateGPUBuffer( Dev, &bci );
		if( !VB ) return false;
		VBUploaded = false;
	}
	if( VBUploaded ) return true;
	// 借りたコマンドバッファの中でコピーパスを組んで上げる
	SDL_GPUTransferBufferCreateInfo tci = {};
	tci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	tci.size = sizeof(Vertices);
	SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer( Dev, &tci );
	if( !tb ) return false;
	void* p = SDL_MapGPUTransferBuffer( Dev, tb, false );
	memcpy( p, Vertices, sizeof(Vertices) );
	SDL_UnmapGPUTransferBuffer( Dev, tb );
	SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass( cmd );
	SDL_GPUTransferBufferLocation src = { tb, 0 };
	SDL_GPUBufferRegion dst = { VB, 0, sizeof(Vertices) };
	SDL_UploadToGPUBuffer( cp, &src, &dst, false );
	SDL_EndGPUCopyPass( cp );
	SDL_ReleaseGPUTransferBuffer( Dev, tb );   // コマンドの完了まで実体は残る
	VBUploaded = true;
	return true;
}

//! info の描画先へ描く。本体からコマンドバッファを借りて返す
bool DrawToTarget( const tTVPGpuTextureInfo& info )
{
	if( !( info.flags & TVP_GPU_TEXTURE_RENDER_TARGET ) ) {
		TVPAddLog( TJS_W("gputest: target is not a render target") );
		return false;
	}
	if( !EnsurePipeline( (SDL_GPUTextureFormat)info.format ) ) return false;
	if( !EnsureDepth( info.memoryWidth, info.memoryHeight ) ) return false;

	SDL_GPUCommandBuffer* cmd = (SDL_GPUCommandBuffer*)TVPGpuBeginExternal();
	if( !cmd ) return false;
	bool ok = false;
	if( EnsureVertexBuffer( cmd ) ) {
		SDL_GPUColorTargetInfo ct = {};
		ct.texture = (SDL_GPUTexture*)info.texture;
		ct.load_op = SDL_GPU_LOADOP_LOAD;      // 本体がそれまでに描いた内容の上に描く
		ct.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPUDepthStencilTargetInfo dt = {};
		dt.texture = Depth;
		dt.clear_depth = 1.0f;
		dt.load_op = SDL_GPU_LOADOP_CLEAR;
		dt.store_op = SDL_GPU_STOREOP_DONT_CARE;
		dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass* rp = SDL_BeginGPURenderPass( cmd, &ct, 1, &dt );
		if( rp ) {
			SDL_GPUViewport vp = { 0, 0, (float)info.width, (float)info.height, 0, 1 };
			SDL_SetGPUViewport( rp, &vp );
			SDL_BindGPUGraphicsPipeline( rp, Pipeline );
			SDL_GPUBufferBinding vb = { VB, 0 };
			SDL_BindGPUVertexBuffers( rp, 0, &vb, 1 );
			const float offset[4] = { 0, 0, 0, 0 };
			SDL_PushGPUVertexUniformData( cmd, 0, offset, sizeof(offset) );
			SDL_DrawGPUPrimitives( rp, 3, 1, 0, 0 );   // 緑 (手前) を先に
			SDL_DrawGPUPrimitives( rp, 3, 1, 3, 0 );   // 赤 (奥) を後に
			SDL_EndGPURenderPass( rp );
			ok = true;
		} else {
			TVPAddLog( ttstr( TJS_W("gputest: cannot begin render pass: ") ) + ttstr( SDL_GetError() ) );
		}
	}
	TVPGpuEndExternal();
	return ok;
}

tTVPGpuTextureInfo NewInfo()
{
	tTVPGpuTextureInfo info = {};
	info.size = sizeof(info);
	return info;
}

//---------------------------------------------------------------------------
// TJS
//---------------------------------------------------------------------------
tjs_error TJS_INTF_METHOD Info( tTJSVariant* result, tjs_int, tTJSVariant**, iTJSDispatch2* )
{
	char buf[64];
	// 純 C の関数表 (kzgpu_host_api) が tp_stub の関数と同じものを返すこと
	const kzgpu_host_api* api = (const kzgpu_host_api*)TVPGpuGetHostApi();
	const int hostapi = api && api->size >= sizeof(kzgpu_host_api) && api->version >= KZGPU_HOST_API_VERSION &&
		api->getDevice() == TVPGpuGetDevice() && api->getShaderFormats() == TVPGpuGetShaderFormats() ? 1 : 0;
	SDL_snprintf( buf, sizeof(buf), "device=%d formats=0x%x hostapi=%d", TVPGpuGetDevice() ? 1 : 0, (unsigned)TVPGpuGetShaderFormats(), hostapi );
	if( result ) *result = ttstr( buf );
	return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD DrawTo( tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* )
{
	if( numparams < 1 ) return TJS_E_BADPARAMCOUNT;
	bool ok = false;
	tTVPGpuTextureInfo info = NewInfo();
	if( EnsureDevice() && TVPGpuGetTextureInfo( param[0], &info ) ) ok = DrawToTarget( info );
	if( result ) *result = ok;
	return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD DrawCurrent( tTJSVariant* result, tjs_int, tTJSVariant**, iTJSDispatch2* )
{
	bool ok = false;
	tTVPGpuTextureInfo info = NewInfo();
	if( EnsureDevice() && TVPGpuGetCurrentTarget( &info ) ) ok = DrawToTarget( info );
	if( result ) *result = ok;
	return TJS_S_OK;
}

//---------------------------------------------------------------------------
// TVPGpuDrawMesh2D の試験 (描画先は 256x256 の想定)
//---------------------------------------------------------------------------
struct MeshBuilder {
	std::vector<float> pos, uv;
	std::vector<tjs_uint32> col, idx;
	std::vector<tTVPGpuMesh2DItem> items;
	//! (l,t)-(r,b) の四角形を 1 つ足して描画項目を返す
	tTVPGpuMesh2DItem& Quad( float l, float t, float r, float b, tjs_uint32 color, void* tex ) {
		const tjs_uint32 base = (tjs_uint32)( pos.size() / 2 );
		const float p[8] = { l, t, r, t, l, b, r, b };
		const float u[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
		pos.insert( pos.end(), p, p + 8 );
		uv.insert( uv.end(), u, u + 8 );
		for( int i = 0; i < 4; i++ ) col.push_back( color );
		const tjs_uint32 first = (tjs_uint32)idx.size();
		const tjs_uint32 ix[6] = { 0, 1, 2, 2, 1, 3 };
		for( int i = 0; i < 6; i++ ) idx.push_back( ix[i] );
		tTVPGpuMesh2DItem it = {};
		it.type = TVP_MESH2D_ITEM_DRAW;
		it.texture = tex;
		it.firstIndex = first;
		it.indexCount = 6;
		it.baseVertex = (tjs_int32)base;
		it.colorScale = 1.0f;
		items.push_back( it );
		return items.back();
	}
	void ClearStencil( tjs_uint32 v ) {
		tTVPGpuMesh2DItem it = {};
		it.type = TVP_MESH2D_ITEM_CLEAR_STENCIL;
		it.stencilRef = v;
		items.push_back( it );
	}
	bool Draw( const float m[6] ) {
		tTVPGpuMesh2DBatch b = {};
		b.size = sizeof(b);
		b.itemSize = sizeof(tTVPGpuMesh2DItem);
		for( int i = 0; i < 6; i++ ) b.matrix[i] = m[i];
		b.opacity = 1.0f;
		b.positions = pos.data(); b.texCoords = uv.data(); b.colors = col.data();
		b.vertexCount = (tjs_uint32)( pos.size() / 2 );
		b.indices = idx.data(); b.indexCount = (tjs_uint32)idx.size();
		b.items = items.data(); b.itemCount = (tjs_uint32)items.size();
		return TVPGpuDrawMesh2D( &b );
	}
};

// 頂点色 (メモリ上 R,G,B,A)
tjs_uint32 RGBA( int r, int g, int b, int a ) { return (tjs_uint32)r | ( (tjs_uint32)g << 8 ) | ( (tjs_uint32)b << 16 ) | ( (tjs_uint32)a << 24 ); }

bool Mesh2D( int kind )
{
	if( !MeshTex ) {
		MeshTex = TVPGpuCreateMesh2DTexture( 16, 16, 0 );
		if( !MeshTex ) return false;
		tjs_uint32 px[16 * 16];
		for( int y = 0; y < 16; y++ )
			for( int x = 0; x < 16; x++ ) px[y * 16 + x] = x < 8 ? RGBA( 255, 0, 0, 255 ) : RGBA( 0, 0, 255, 128 );
		if( !TVPGpuUpdateMesh2DTexture( MeshTex, 0, 0, 16, 16, px, 16 * 4, TVP_MESH2D_PIXEL_RGBA ) ) return false;
	}
	const float identity[6] = { 1, 0, 0, 1, 0, 0 };
	const tjs_uint32 white = RGBA( 255, 255, 255, 255 );
	MeshBuilder mb;
	switch( kind ) {
	case 0: {
		// テクスチャ + 行列: メッシュの (0,0)-(128,128) を 2 倍して全面へ。左 赤・右 青 (α 0.5 で黒の上)
		const float m[6] = { 2, 0, 0, 2, 0, 0 };
		mb.Quad( 0, 0, 128, 128, white, MeshTex );
		return mb.Draw( m );
	}
	case 1:
		// 内側のマスク: ステンシル 0 → 中央の四角 (64..192) を +1 → 1 のところへ緑を描く
		mb.Quad( 0, 0, 256, 256, RGBA( 255, 0, 0, 255 ), nullptr );   // 赤の下地
		mb.ClearStencil( 0 );
		{ tTVPGpuMesh2DItem& it = mb.Quad( 64, 64, 192, 192, white, nullptr ); it.stencil = TVP_MESH2D_STENCIL_INCREMENT; it.stencilRef = 0; }
		{ tTVPGpuMesh2DItem& it = mb.Quad( 0, 0, 256, 256, RGBA( 0, 255, 0, 255 ), nullptr ); it.stencil = TVP_MESH2D_STENCIL_TEST; it.stencilRef = 1; }
		return mb.Draw( identity );
	case 2:
		// 外側のマスク: ステンシル 1 → 中央の四角を -1 → 1 のまま (四角の外) へ緑を描く
		mb.Quad( 0, 0, 256, 256, RGBA( 255, 0, 0, 255 ), nullptr );
		mb.ClearStencil( 1 );
		{ tTVPGpuMesh2DItem& it = mb.Quad( 64, 64, 192, 192, white, nullptr ); it.stencil = TVP_MESH2D_STENCIL_DECREMENT; it.stencilRef = 1; }
		{ tTVPGpuMesh2DItem& it = mb.Quad( 0, 0, 256, 256, RGBA( 0, 255, 0, 255 ), nullptr ); it.stencil = TVP_MESH2D_STENCIL_TEST; it.stencilRef = 1; }
		return mb.Draw( identity );
	case 3: {
		// クリップ: メッシュの座標で (0,0)-(64,64)。行列で 2 倍なので描画先の (0,0)-(128,128) だけ緑
		const float m[6] = { 2, 0, 0, 2, 0, 0 };
		tTVPGpuMesh2DItem& it = mb.Quad( 0, 0, 128, 128, RGBA( 0, 255, 0, 255 ), nullptr );
		it.flags |= TVP_MESH2D_FLAG_CLIP;
		it.clip[0] = 0; it.clip[1] = 0; it.clip[2] = 64; it.clip[3] = 64;
		return mb.Draw( m );
	}
	case 4: {
		// 加算 + 頂点色 2 倍 + 色フィルタ: 青の下地に (64,0,0) の 2 倍 = 128 の赤を加算。
		// 右半分は色フィルタ (白へ強さ 1) を掛けた白を描く
		mb.Quad( 0, 0, 256, 256, RGBA( 0, 0, 255, 255 ), nullptr );
		{ tTVPGpuMesh2DItem& it = mb.Quad( 0, 0, 128, 256, RGBA( 64, 0, 0, 255 ), nullptr ); it.blend = TVP_MESH2D_BLEND_ADD_ALPHA; it.colorScale = 2.0f; }
		{ tTVPGpuMesh2DItem& it = mb.Quad( 128, 0, 256, 256, RGBA( 0, 0, 0, 255 ), nullptr ); it.filter = TVP_MESH2D_FILTER_BLEND; it.filterColor[0] = it.filterColor[1] = it.filterColor[2] = it.filterColor[3] = 1.0f; }
		return mb.Draw( identity );
	}
	}
	return false;
}

tjs_error TJS_INTF_METHOD Mesh2DMethod( tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* )
{
	if( numparams < 1 ) return TJS_E_BADPARAMCOUNT;
	const bool ok = Mesh2D( (tjs_int)*param[0] );
	if( result ) *result = ok;
	return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD Misuse( tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* )
{
	if( numparams < 1 || param[0]->Type() != tvtObject ) return TJS_E_BADPARAMCOUNT;
	bool thrown = false;
	if( EnsureDevice() && TVPGpuBeginExternal() ) {
		try {
			tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();
			clo.FuncCall( 0, nullptr, nullptr, nullptr, 0, nullptr, nullptr );
		} catch( ... ) {
			thrown = true;
		}
		TVPGpuEndExternal();
	}
	if( result ) *result = thrown;
	return TJS_S_OK;
}

void AddMethod( iTJSDispatch2* obj, const tjs_char* name, tTJSNativeClassMethodCallback cb )
{
	iTJSDispatch2* m = TJSCreateNativeClassMethod( cb );
	tTJSVariant v( m, nullptr );
	m->Release();
	obj->PropSet( TJS_MEMBERENSURE, name, nullptr, &v, obj );
}

} // namespace

//---------------------------------------------------------------------------
#ifdef _WIN32
#define GPUTEST_EXPORT(type) extern "C" __declspec(dllexport) type __stdcall
#ifdef _MSC_VER
# if defined(_M_AMD64) || defined(_M_X64) || defined(_M_ARM64)
#  pragma comment(linker, "/EXPORT:V2Link")
#  pragma comment(linker, "/EXPORT:V2Unlink")
# else
#  pragma comment(linker, "/EXPORT:V2Link=_V2Link@4")
#  pragma comment(linker, "/EXPORT:V2Unlink=_V2Unlink@0")
# endif
#endif
#else
#define GPUTEST_EXPORT(type) extern "C" __attribute__((visibility("default"))) type
#endif

static tjs_int GlobalRefCountAtInit = 0;

GPUTEST_EXPORT(tjs_error) V2Link( iTVPFunctionExporter* exporter )
{
	TVPInitImportStub( exporter );
	iTJSDispatch2* global = TVPGetScriptDispatch();
	iTJSDispatch2* obj = TJSCreateDictionaryObject();
	AddMethod( obj, TJS_W("info"), Info );
	AddMethod( obj, TJS_W("drawTo"), DrawTo );
	AddMethod( obj, TJS_W("drawCurrent"), DrawCurrent );
	AddMethod( obj, TJS_W("misuse"), Misuse );
	AddMethod( obj, TJS_W("mesh2d"), Mesh2DMethod );
	tTJSVariant v( obj, obj );
	obj->Release();
	global->PropSet( TJS_MEMBERENSURE, TJS_W("GpuPluginTest"), nullptr, &v, global );
	global->Release();
	GlobalRefCountAtInit = TVPPluginGlobalRefCount;
	return TJS_S_OK;
}

GPUTEST_EXPORT(tjs_error) V2Unlink()
{
	if( TVPPluginGlobalRefCount > GlobalRefCountAtInit ) return TJS_E_FAIL;
	Release();
	iTJSDispatch2* global = TVPGetScriptDispatch();
	if( global ) {
		global->DeleteMember( 0, TJS_W("GpuPluginTest"), nullptr, global );
		global->Release();
	}
	TVPUninitImportStub();
	return TJS_S_OK;
}
