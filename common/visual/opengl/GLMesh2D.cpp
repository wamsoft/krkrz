//---------------------------------------------------------------------------
// 2D メッシュの描画 (TVPGpuDrawMesh2D) の OpenGL ES 版。説明は GLMesh2D.h
// 描き方は kzgpu の GpuMesh2D.cpp (Mesh2DRenderer::Draw) と同じ順・同じ意味にそろえる。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "GLMesh2D.h"
#include "CanvasIntf.h"
#include "OpenGLContext.h"
#include "DebugIntf.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

extern int TVPGetOpenGLESVersion();

namespace {

// kzgpu の shaders/mesh2d.vert と同じ
const char* Mesh2DVertexShader =
	"attribute vec2 a_pos;\n"
	"attribute vec2 a_texCoord;\n"
	"attribute vec4 a_color;\n"
	"uniform mat4 a_modelMat4;\n"
	"uniform vec2 a_size;\n"
	"varying vec2 v_texCoord;\n"
	"varying vec4 v_color;\n"
	"void main()\n"
	"{\n"
	"  mat4 ortho = mat4(\n"
	"    vec4( 2.0 / a_size.x, 0.0, 0.0, 0.0 ),\n"
	"    vec4( 0.0, -2.0 / a_size.y, 0.0, 0.0 ),\n"
	"    vec4( 0.0, 0.0, -1.0, 0.0 ),\n"
	"    vec4( -1.0, 1.0, 0.0, 1.0 ) );\n"
	"  gl_Position = ortho * a_modelMat4 * vec4( a_pos, 0.0, 1.0 );\n"
	"  v_texCoord = a_texCoord;\n"
	"  v_color = a_color;\n"
	"}\n";

// kzgpu の shaders/mesh2d.frag と同じ
const char* Mesh2DFragmentShader =
	"precision mediump float;\n"
	"varying vec2 v_texCoord;\n"
	"varying vec4 v_color;\n"
	"uniform sampler2D s_tex0;\n"
	"uniform float a_opacity;\n"
	"uniform vec4 a_filterColor;\n"
	"uniform vec4 a_modes;\n"
	"uniform vec4 a_screenColor;\n"
	"void main()\n"
	"{\n"
	"  vec4 c = texture2D( s_tex0, v_texCoord );\n"
	"  int filterMode = int( a_modes.x + 0.5 );\n"
	"  if( filterMode == 5 ) {\n"
	"    float v = 0.298912 * c.r + 0.586611 * c.g + 0.114478 * c.b;\n"
	"    c.rgb = mix( c.rgb, vec3( v ), a_filterColor.a );\n"
	"  }\n"
	"  c *= v_color;\n"
	"  c.rgb *= a_modes.z;\n"
	"  c.rgb = c.rgb + a_screenColor.rgb - c.rgb * a_screenColor.rgb;\n"
	"  c.a *= a_opacity;\n"
	"  if( filterMode == 1 ) {\n"
	"    c.rgb = mix( c.rgb, a_filterColor.rgb, a_filterColor.a );\n"
	"  } else if( filterMode == 2 ) {\n"
	"    c.rgb += a_filterColor.rgb * a_filterColor.a;\n"
	"  } else if( filterMode == 3 ) {\n"
	"    c.rgb -= a_filterColor.rgb * a_filterColor.a;\n"
	"  } else if( filterMode == 4 ) {\n"
	"    c.rgb = mix( c.rgb, vec3( 1.0 ) - c.rgb, a_filterColor.a );\n"
	"  }\n"
	"  int post = int( a_modes.y + 0.5 );\n"
	"  if( post == 1 ) {\n"
	"    c.rgb = vec3( 1.0 ) - c.rgb;\n"
	"  } else if( post == 2 ) {\n"
	"    c.rgb *= c.a;\n"
	"  } else if( post == 3 && c.a < 0.0000001 ) {\n"
	"    discard;\n"
	"  }\n"
	"  gl_FragColor = c;\n"
	"}\n";

// kzgpu の shaders/mesh2d_mask.frag と同じ
const char* Mesh2DMaskFragmentShader =
	"precision mediump float;\n"
	"varying vec2 v_texCoord;\n"
	"varying vec4 v_color;\n"
	"uniform sampler2D s_tex0;\n"
	"uniform vec4 a_alphaMulAdd;\n"
	"uniform float a_threshold;\n"
	"void main()\n"
	"{\n"
	"  vec4 c = texture2D( s_tex0, v_texCoord ) * v_color;\n"
	"  if( a_alphaMulAdd.z > 0.5 ) {\n"
	"    c.a = clamp( c.a * a_alphaMulAdd.x + a_alphaMulAdd.y, 0.0, 1.0 );\n"
	"  }\n"
	"  if( c.a <= a_threshold ) discard;\n"
	"  gl_FragColor = vec4( 0.0 );\n"
	"}\n";

//! テクスチャ。GL の実体は描画のときに作る (それまでの画素は Pixels に持つ。R,G,B,A)
struct GLMesh2DTexture {
	GLuint Tex = 0;
	unsigned int Group = 0;        // Tex を作ったコンテキストの番号 (TVPGLGetShareGroup)
	uint32_t Width = 0, Height = 0;
	bool Mipmaps = false;
	std::vector<uint8_t> Pixels;   // 実体を作る前に書かれた画素 (全面)。空なら透明な黒
	struct Region { uint32_t x, y, w, h; std::vector<uint8_t> data; };
	std::vector<Region> Pending;   // 実体を作ったあと、描画中でないときに書かれた範囲 (描画のときに送る)
};

//! 列ごと (col-major) の 4x4 の積 r = a * b
void MulMat4( float r[16], const float a[16], const float b[16] )
{
	for( int c = 0; c < 4; c++ )
		for( int i = 0; i < 4; i++ ) {
			float v = 0;
			for( int k = 0; k < 4; k++ ) v += a[k * 4 + i] * b[c * 4 + k];
			r[c * 4 + i] = v;
		}
}

void ApplyBlend( uint32_t mode )
{
	auto set = []( GLenum cop, GLenum sc, GLenum dc, GLenum aop, GLenum sa, GLenum da ) {
		glEnable( GL_BLEND );
		glBlendEquationSeparate( cop, aop );
		glBlendFuncSeparate( sc, dc, sa, da );
	};
	switch( mode ) {
	case TVP_MESH2D_BLEND_OPAQUE:
		glDisable( GL_BLEND ); break;
	case TVP_MESH2D_BLEND_ADD_ALPHA:
		set( GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE, GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE ); break;
	case TVP_MESH2D_BLEND_ADD:
		set( GL_FUNC_ADD, GL_ONE, GL_ONE, GL_FUNC_ADD, GL_ONE, GL_ONE ); break;
	case TVP_MESH2D_BLEND_SUBTRACT:
		set( GL_FUNC_REVERSE_SUBTRACT, GL_SRC_ALPHA, GL_ONE, GL_FUNC_ADD, GL_ZERO, GL_ONE ); break;
	case TVP_MESH2D_BLEND_MULTIPLY:
		set( GL_FUNC_ADD, GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_FUNC_ADD, GL_ZERO, GL_ONE ); break;
	case TVP_MESH2D_BLEND_SCREEN:
		set( GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA ); break;
	case TVP_MESH2D_BLEND_EMBED:
		set( GL_FUNC_ADD, GL_ONE_MINUS_DST_ALPHA, GL_DST_ALPHA, GL_FUNC_ADD, GL_ZERO, GL_ONE ); break;
	case TVP_MESH2D_BLEND_PREMULTIPLIED:
		set( GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA ); break;
	case TVP_MESH2D_BLEND_ALPHA:
	default:
		set( GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA ); break;
	}
}

bool IsMaskShape( uint32_t stencil )
{
	return stencil == TVP_MESH2D_STENCIL_WRITE || stencil == TVP_MESH2D_STENCIL_INCREMENT
		|| stencil == TVP_MESH2D_STENCIL_DECREMENT;
}

GLuint CompileShader( GLenum type, const char* src )
{
	GLuint s = glCreateShader( type );
	if( !s ) return 0;
	glShaderSource( s, 1, &src, nullptr );
	glCompileShader( s );
	GLint ok = 0;
	glGetShaderiv( s, GL_COMPILE_STATUS, &ok );
	if( !ok ) {
		char log[1024] = {};
		glGetShaderInfoLog( s, sizeof(log) - 1, nullptr, log );
		TVPAddImportantLog( ttstr( TJS_W("GLMesh2D: shader compile error: ") ) + ttstr( log ) );
		glDeleteShader( s );
		return 0;
	}
	return s;
}

//! テクスチャの実体を用意して、手元の画素があれば送る。結び付けを変えたら true
bool Realize( GLMesh2DTexture* t )
{
	// 別のコンテキストで作った実体は使えない (画素は手元に残していないので透明から作り直す)
	if( t->Tex && t->Group != TVPGLGetShareGroup() ) t->Tex = 0;
	const bool work = !t->Tex || !t->Pending.empty();
	if( !t->Tex ) {
		glGenTextures( 1, &t->Tex );
		t->Group = TVPGLGetShareGroup();
		glBindTexture( GL_TEXTURE_2D, t->Tex );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, t->Mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
		if( t->Pixels.empty() ) {
			// 中身は透明な黒
			std::vector<uint8_t> zero( (size_t)t->Width * t->Height * 4, 0 );
			glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, t->Width, t->Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero.data() );
		} else {
			glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, t->Width, t->Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, t->Pixels.data() );
		}
		if( t->Mipmaps ) glGenerateMipmap( GL_TEXTURE_2D );
		std::vector<uint8_t>().swap( t->Pixels );
	}
	if( !t->Pending.empty() ) {
		glBindTexture( GL_TEXTURE_2D, t->Tex );
		glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
		for( const auto& r : t->Pending )
			glTexSubImage2D( GL_TEXTURE_2D, 0, r.x, r.y, r.w, r.h, GL_RGBA, GL_UNSIGNED_BYTE, r.data.data() );
		if( t->Mipmaps ) glGenerateMipmap( GL_TEXTURE_2D );
		t->Pending.clear();
	}
	return work;
}

} // namespace

//---------------------------------------------------------------------------
tTVPGLMesh2DRenderer& tTVPGLMesh2DRenderer::Get()
{
	static tTVPGLMesh2DRenderer r;
	return r;
}

bool tTVPGLMesh2DRenderer::BuildProgram( Program& p, const char* vs, const char* fs, bool mask )
{
	GLuint v = CompileShader( GL_VERTEX_SHADER, vs );
	GLuint f = v ? CompileShader( GL_FRAGMENT_SHADER, fs ) : 0;
	if( !v || !f ) {
		if( v ) glDeleteShader( v );
		return false;
	}
	GLuint prog = glCreateProgram();
	glAttachShader( prog, v );
	glAttachShader( prog, f );
	glLinkProgram( prog );
	glDeleteShader( v );
	glDeleteShader( f );
	GLint ok = 0;
	glGetProgramiv( prog, GL_LINK_STATUS, &ok );
	if( !ok ) {
		char log[1024] = {};
		glGetProgramInfoLog( prog, sizeof(log) - 1, nullptr, log );
		TVPAddImportantLog( ttstr( TJS_W("GLMesh2D: shader link error: ") ) + ttstr( log ) );
		glDeleteProgram( prog );
		return false;
	}
	p.program = prog;
	p.aPos = glGetAttribLocation( prog, "a_pos" );
	p.aTexCoord = glGetAttribLocation( prog, "a_texCoord" );
	p.aColor = glGetAttribLocation( prog, "a_color" );
	p.uModel = glGetUniformLocation( prog, "a_modelMat4" );
	p.uSize = glGetUniformLocation( prog, "a_size" );
	p.uTex = glGetUniformLocation( prog, "s_tex0" );
	if( mask ) {
		p.uAlphaMulAdd = glGetUniformLocation( prog, "a_alphaMulAdd" );
		p.uThreshold = glGetUniformLocation( prog, "a_threshold" );
	} else {
		p.uOpacity = glGetUniformLocation( prog, "a_opacity" );
		p.uFilterColor = glGetUniformLocation( prog, "a_filterColor" );
		p.uModes = glGetUniformLocation( prog, "a_modes" );
		p.uScreenColor = glGetUniformLocation( prog, "a_screenColor" );
	}
	return true;
}

bool tTVPGLMesh2DRenderer::EnsureResources()
{
	R = &ByGroup[TVPGLGetShareGroup()];
	if( R->Ready ) return true;
	if( !R->Programs[0].program && !BuildProgram( R->Programs[0], Mesh2DVertexShader, Mesh2DFragmentShader, false ) ) return false;
	if( !R->Programs[1].program && !BuildProgram( R->Programs[1], Mesh2DVertexShader, Mesh2DMaskFragmentShader, true ) ) return false;
	if( !R->White ) {
		const uint32_t white = 0xffffffffu;
		glGenTextures( 1, &R->White );
		glBindTexture( GL_TEXTURE_2D, R->White );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white );
	}
	if( !R->Vertices.buffer ) glGenBuffers( 1, &R->Vertices.buffer );
	if( !R->Indices.buffer ) glGenBuffers( 1, &R->Indices.buffer );
	if( !R->Index16Buffer ) glGenBuffers( 1, &R->Index16Buffer );
#ifndef __EMSCRIPTEN__
	// 追記の書き込みは、バッファの確保が重いネイティブの GLES 3 で効く。ANGLE は内部に持つ
	// 写しの分だけかえって遅い (1 回 0.2ms ほど) ので使わない
	if( TVPGetOpenGLESVersion() >= 300 && glMapBufferRange && glUnmapBuffer ) {
		const char* renderer = (const char*)glGetString( GL_RENDERER );
		R->AppendStream = renderer && !strstr( renderer, "ANGLE" );
	}
#endif
	R->Ready = true;
	return true;
}

//! s へ bytes を書き、書いた位置を返す (target へ結び付けたままにする)。
//! バッファを毎回取り直すと、その確保だけで描画と同じくらいかかる機種がある
size_t tTVPGLMesh2DRenderer::Append( Stream& s, GLenum target, size_t bytes, size_t minSize,
	const std::function<void(uint8_t*)>& fill )
{
	glBindBuffer( target, s.buffer );
	if( !R->AppendStream ) {
		AppendBuf.resize( bytes );
		fill( AppendBuf.data() );
		glBufferData( target, (GLsizeiptr)bytes, AppendBuf.data(), GL_STREAM_DRAW );
		return 0;
	}
	size_t at = ( s.pos + 15 ) & ~(size_t)15;
	if( at + bytes > s.size ) {
		s.size = std::max( { s.size, minSize, bytes * 2 } );
		glBufferData( target, (GLsizeiptr)s.size, nullptr, GL_STREAM_DRAW );
		at = 0;
	}
	s.pos = at + bytes;
	void* p = glMapBufferRange( target, (GLintptr)at, (GLsizeiptr)bytes,
		GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT );
	if( p ) {
		fill( (uint8_t*)p );
		if( glUnmapBuffer( target ) ) return at;
	}
	AppendBuf.resize( bytes );
	fill( AppendBuf.data() );
	glBufferSubData( target, (GLintptr)at, (GLsizeiptr)bytes, AppendBuf.data() );
	return at;
}

void tTVPGLMesh2DRenderer::FlushPendingDelete()
{
	if( R->PendingDelete.empty() ) return;
	glDeleteTextures( (GLsizei)R->PendingDelete.size(), R->PendingDelete.data() );
	R->PendingDelete.clear();
}

//---------------------------------------------------------------------------
void* tTVPGLMesh2DRenderer::CreateTexture( uint32_t width, uint32_t height, uint32_t flags )
{
	if( !width || !height ) return nullptr;
	GLMesh2DTexture* t = new GLMesh2DTexture();
	t->Width = width;
	t->Height = height;
	t->Mipmaps = ( flags & TVP_MESH2D_TEXTURE_MIPMAPS ) != 0;
	return t;
}

bool tTVPGLMesh2DRenderer::UpdateTexture( void* texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
	const void* pixels, int32_t pitch, uint32_t pixelFormat )
{
	GLMesh2DTexture* t = (GLMesh2DTexture*)texture;
	if( !t || !pixels || !width || !height ) return false;
	if( (uint64_t)x + width > t->Width || (uint64_t)y + height > t->Height ) return false;
	const bool srcRGBA = pixelFormat == TVP_MESH2D_PIXEL_RGBA;
	auto copyRow = [srcRGBA]( uint8_t* d, const uint8_t* s, uint32_t n ) {
		if( srcRGBA ) { memcpy( d, s, (size_t)n * 4 ); return; }
		for( uint32_t i = 0; i < n; i++, s += 4, d += 4 ) { d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = s[3]; }
	};
	if( !t->Tex ) {
		// 実体はまだ無い: 手元の全面の画素へ書いておき、描画のときに作って送る
		if( t->Pixels.empty() ) t->Pixels.assign( (size_t)t->Width * t->Height * 4, 0 );
		for( uint32_t row = 0; row < height; row++ )
			copyRow( t->Pixels.data() + ( (size_t)( y + row ) * t->Width + x ) * 4,
				(const uint8_t*)pixels + (ptrdiff_t)row * pitch, width );
		return true;
	}
	std::vector<uint8_t> buf( (size_t)width * height * 4 );
	for( uint32_t row = 0; row < height; row++ )
		copyRow( buf.data() + (size_t)row * width * 4, (const uint8_t*)pixels + (ptrdiff_t)row * pitch, width );
	if( !t->Pending.empty() || !TVPGLCanvasIsDrawing() || t->Group != TVPGLGetShareGroup() ) {
		// GL のコンテキストが有効と言えない (描画中でない): 範囲を持っておき、描画のときに順に送る
		t->Pending.push_back( { x, y, width, height, std::move( buf ) } );
		return true;
	}
	glBindTexture( GL_TEXTURE_2D, t->Tex );
	glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
	glTexSubImage2D( GL_TEXTURE_2D, 0, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, buf.data() );
	if( t->Mipmaps ) glGenerateMipmap( GL_TEXTURE_2D );
	glBindTexture( GL_TEXTURE_2D, 0 );
	return true;
}

void tTVPGLMesh2DRenderer::ReleaseTexture( void* texture )
{
	GLMesh2DTexture* t = (GLMesh2DTexture*)texture;
	if( !t ) return;
	if( t->Tex ) {
		if( TVPGLCanvasIsDrawing() && t->Group == TVPGLGetShareGroup() ) glDeleteTextures( 1, &t->Tex );
		else ByGroup[t->Group].PendingDelete.push_back( t->Tex );
	}
	delete t;
}

//---------------------------------------------------------------------------
bool tTVPGLMesh2DRenderer::Draw( const tTVPGLMesh2DTarget& tg, const tTVPGpuMesh2DBatch& b )
{
	if( !tg.width || !tg.height || !b.itemCount || !b.items ) return false;
	if( b.size < sizeof(tTVPGpuMesh2DBatch) ) return false;
	if( b.itemSize < offsetof( tTVPGpuMesh2DItem, clip ) + sizeof(float) * 4 ) return false;
	if( b.vertexCount && ( !b.positions || !b.texCoords ) ) return false;
	if( !EnsureResources() ) return false;
	FlushPendingDelete();

	auto itemAt = [&b]( uint32_t i ) {
		return (const tTVPGpuMesh2DItem*)( (const uint8_t*)b.items + (size_t)i * b.itemSize );
	};

	bool useStencil = false;
	for( uint32_t i = 0; i < b.itemCount; i++ ) {
		const tTVPGpuMesh2DItem* it = itemAt( i );
		if( it->type == TVP_MESH2D_ITEM_CLEAR_STENCIL || it->stencil != TVP_MESH2D_STENCIL_NONE ) { useStencil = true; break; }
	}
	if( useStencil && !tg.hasStencil ) {
		if( !WarnedNoStencil ) {
			TVPAddImportantLog( TJS_W("GLMesh2D: batch uses stencil but the target has no stencil buffer; stencil items are skipped") );
			WarnedNoStencil = true;
		}
		useStencil = false;
	}

	// 頂点・インデックスを送る
	const bool hasGeometry = b.vertexCount && b.indexCount && b.indices;
	size_t posAt = 0, uvAt = 0, colAt = 0, idxAt = 0;
	if( hasGeometry ) {
		const size_t nv = b.vertexCount;
		posAt = Append( R->Vertices, GL_ARRAY_BUFFER, nv * 20, 1u << 20, [&b, nv]( uint8_t* d ) {
			memcpy( d, b.positions, nv * 8 );
			memcpy( d + nv * 8, b.texCoords, nv * 8 );
			if( b.colors ) memcpy( d + nv * 16, b.colors, nv * 4 );
			else memset( d + nv * 16, 0xff, nv * 4 );
		} );
		uvAt = posAt + nv * 8;
		colAt = posAt + nv * 16;
	}
	// 32bit のインデックスを描けるか (GLES 3 / WebGL 2、または拡張)
	const bool index32 = TVPGetOpenGLESVersion() >= 300 || GLAD_GL_OES_element_index_uint;
	if( hasGeometry && index32 ) {
		idxAt = Append( R->Indices, GL_ELEMENT_ARRAY_BUFFER, (size_t)b.indexCount * 4, 1u << 19,
			[&b]( uint8_t* d ) { memcpy( d, b.indices, (size_t)b.indexCount * 4 ); } );
	}

	// 行列: Canvas の行列 * メッシュの行列
	const float bm[16] = {
		b.matrix[0], b.matrix[1], 0, 0,
		b.matrix[2], b.matrix[3], 0, 0,
		0, 0, 1, 0,
		b.matrix[4], b.matrix[5], 0, 1 };
	float model[16];
	MulMat4( model, tg.matrix, bm );
	const float threshold = b.maskThreshold > 0 ? b.maskThreshold : 64.0f / 255.0f;

	// Canvas の矩形クリップ (描画先の座標、左上原点)
	int32_t cl = 0, ct = 0, cr = (int32_t)tg.width, cb = (int32_t)tg.height;
	if( tg.clip ) {
		cl = std::max( cl, tg.clipLeft ); ct = std::max( ct, tg.clipTop );
		cr = std::min( cr, tg.clipRight ); cb = std::min( cb, tg.clipBottom );
	}

	glDisable( GL_DEPTH_TEST );
	glDisable( GL_CULL_FACE );
	glActiveTexture( GL_TEXTURE0 );
	GLint maxAttribs = 16;
	glGetIntegerv( GL_MAX_VERTEX_ATTRIBS, &maxAttribs );
	for( GLint a = 0; a < maxAttribs; a++ ) glDisableVertexAttribArray( a );

	// 直前の項目と同じ設定は送り直さない (1 回の描画の中だけで覚える)
	const Program* curProgram = nullptr;
	const tTVPGpuMesh2DItem* prevItem = nullptr;   // 直前に mesh2d で描いた項目
	bool uniformsReady[2] = {};
	int64_t curStencil = -1;
	int32_t curScissor[4] = { 0, 0, -1, -1 };
	GLuint curTex = 0;
	bool texKnown = false;
	const Program* attribProgram = nullptr;
	size_t attribShift = 0;
	GLuint curIndexBuffer = hasGeometry && index32 ? R->Indices.buffer : 0;
	glEnable( GL_SCISSOR_TEST );

	for( uint32_t i = 0; i < b.itemCount; i++ ) {
		const tTVPGpuMesh2DItem& it = *itemAt( i );
		if( it.type == TVP_MESH2D_ITEM_CLEAR_STENCIL ) {
			if( !useStencil ) continue;
			glDisable( GL_SCISSOR_TEST );
			glStencilMask( 0xFF );
			glClearStencil( (GLint)it.stencilRef );
			glClear( GL_STENCIL_BUFFER_BIT );
			glEnable( GL_SCISSOR_TEST );
			curStencil = -1;
			continue;
		}
		if( it.type != TVP_MESH2D_ITEM_DRAW || !it.indexCount || !hasGeometry ) continue;
		if( (uint64_t)it.firstIndex + it.indexCount > b.indexCount ) continue;
		if( it.stencil != TVP_MESH2D_STENCIL_NONE && !useStencil ) continue;

		// 切り抜き (メッシュの座標の矩形を描画先へ移した外接矩形と、Canvas の矩形クリップの重なり)
		int32_t sl = cl, st = ct, sr = cr, sb = cb;
		if( it.flags & TVP_MESH2D_FLAG_CLIP ) {
			const float xs[2] = { it.clip[0], it.clip[2] }, ys[2] = { it.clip[1], it.clip[3] };
			float l = 1e30f, t = 1e30f, r = -1e30f, bt = -1e30f;
			for( int yi = 0; yi < 2; yi++ )
				for( int xi = 0; xi < 2; xi++ ) {
					const float x = model[0] * xs[xi] + model[4] * ys[yi] + model[12];
					const float y = model[1] * xs[xi] + model[5] * ys[yi] + model[13];
					l = std::min( l, x ); t = std::min( t, y ); r = std::max( r, x ); bt = std::max( bt, y );
				}
			sl = std::max( sl, (int32_t)std::floor( l ) ); st = std::max( st, (int32_t)std::floor( t ) );
			sr = std::min( sr, (int32_t)std::ceil( r ) ); sb = std::min( sb, (int32_t)std::ceil( bt ) );
		}
		if( sr <= sl || sb <= st ) continue;
		if( curScissor[0] != sl || curScissor[1] != st || curScissor[2] != sr || curScissor[3] != sb ) {
			glScissor( sl, (GLint)tg.height - sb, sr - sl, sb - st );   // GL は左下原点 (Canvas の ApplyClipRect と同じ)
			curScissor[0] = sl; curScissor[1] = st; curScissor[2] = sr; curScissor[3] = sb;
		}

		const bool mask = IsMaskShape( it.stencil );
		const Program& p = R->Programs[mask ? 1 : 0];
		const bool programChanged = curProgram != &p;
		if( programChanged ) { glUseProgram( p.program ); curProgram = &p; }
		if( !uniformsReady[mask ? 1 : 0] ) {
			glUniformMatrix4fv( p.uModel, 1, GL_FALSE, model );
			glUniform2f( p.uSize, (float)tg.width, (float)tg.height );
			glUniform1i( p.uTex, 0 );
			if( mask ) glUniform1f( p.uThreshold, threshold );
			else glUniform1f( p.uOpacity, b.opacity );
			uniformsReady[mask ? 1 : 0] = true;
		}
		if( mask ) {
			const bool muladd = ( it.flags & TVP_MESH2D_FLAG_ALPHA_MULADD ) != 0;
			glUniform4f( p.uAlphaMulAdd, it.alphaMul, it.alphaAdd, muladd ? 1.0f : 0.0f, 0.0f );
			glDisable( GL_BLEND );
			glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
		} else {
			const tTVPGpuMesh2DItem* q = prevItem;
			if( !q || memcmp( q->filterColor, it.filterColor, sizeof(it.filterColor) ) != 0 )
				glUniform4fv( p.uFilterColor, 1, it.filterColor );
			if( !q || q->filter != it.filter || q->post != it.post || q->colorScale != it.colorScale )
				glUniform4f( p.uModes, (float)it.filter, (float)it.post, it.colorScale, 0.0f );
			if( !q || memcmp( q->screenColor, it.screenColor, sizeof(float) * 3 ) != 0 )
				glUniform4f( p.uScreenColor, it.screenColor[0], it.screenColor[1], it.screenColor[2], 0.0f );
			// マスクの項目が間に入ると合成と書き込みマスクが変わっている
			if( !q || q->blend != it.blend || programChanged ) ApplyBlend( it.blend );
			if( !q || programChanged ) glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
			prevItem = &it;
		}

		const int64_t stencilKey = ( (int64_t)it.stencil << 32 ) | (uint32_t)it.stencilRef;
		if( curStencil != stencilKey ) switch( it.stencil ) {
		case TVP_MESH2D_STENCIL_WRITE:
			glEnable( GL_STENCIL_TEST );
			glStencilFunc( GL_ALWAYS, (GLint)it.stencilRef, 0xFF );
			glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
			glStencilMask( 0xFF );
			break;
		case TVP_MESH2D_STENCIL_INCREMENT:
			glEnable( GL_STENCIL_TEST );
			glStencilFunc( GL_EQUAL, (GLint)it.stencilRef, 0xFF );
			glStencilOp( GL_KEEP, GL_KEEP, GL_INCR );
			glStencilMask( 0xFF );
			break;
		case TVP_MESH2D_STENCIL_DECREMENT:
			glEnable( GL_STENCIL_TEST );
			glStencilFunc( GL_EQUAL, (GLint)it.stencilRef, 0xFF );
			glStencilOp( GL_KEEP, GL_KEEP, GL_DECR );
			glStencilMask( 0xFF );
			break;
		case TVP_MESH2D_STENCIL_TEST:
			glEnable( GL_STENCIL_TEST );
			glStencilFunc( GL_EQUAL, (GLint)it.stencilRef, 0xFF );
			glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
			glStencilMask( 0 );
			break;
		default:
			// マスクを使わない描画: Canvas のステンシルクリップ中ならその判定のまま
			if( tg.stencilClipActive ) {
				glEnable( GL_STENCIL_TEST );
				glStencilFunc( GL_EQUAL, 1, 0xFF );
				glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
				glStencilMask( 0 );
			} else {
				glDisable( GL_STENCIL_TEST );
			}
			break;
		}
		curStencil = stencilKey;

		GLMesh2DTexture* tex = (GLMesh2DTexture*)it.texture;
		if( tex && Realize( tex ) ) texKnown = false;
		const GLuint wantTex = tex ? tex->Tex : R->White;
		if( !texKnown || curTex != wantTex ) {
			glBindTexture( GL_TEXTURE_2D, wantTex );
			curTex = wantTex; texKnown = true;
		}

		// インデックス: 32bit で描けて baseVertex が負でなければ、頂点の読み始めをずらして描く。
		// そうでなければ baseVertex を足した 16bit のインデックスを作る
		const GLenum prim = ( it.flags & TVP_MESH2D_FLAG_TRIANGLE_STRIP ) ? GL_TRIANGLE_STRIP : GL_TRIANGLES;
		size_t vtxShift = 0;
		bool use32 = index32 && it.baseVertex >= 0;
		if( use32 ) {
			vtxShift = (size_t)it.baseVertex;
		} else {
			Index16.resize( it.indexCount );
			bool ok = true;
			for( uint32_t k = 0; k < it.indexCount; k++ ) {
				const int64_t v = (int64_t)b.indices[it.firstIndex + k] + it.baseVertex;
				if( v < 0 || v > 0xffff || v >= (int64_t)b.vertexCount ) { ok = false; break; }
				Index16[k] = (uint16_t)v;
			}
			if( !ok ) continue;
		}
		if( attribProgram != &p || attribShift != vtxShift ) {
			// 頂点は 1 本のバッファに 位置・テクスチャ座標・色 の順で並べてある (結び付けは Append のまま)
			if( p.aPos >= 0 ) {
				glVertexAttribPointer( p.aPos, 2, GL_FLOAT, GL_FALSE, 8, (const void*)( posAt + vtxShift * 8 ) );
				glEnableVertexAttribArray( p.aPos );
			}
			if( p.aTexCoord >= 0 ) {
				glVertexAttribPointer( p.aTexCoord, 2, GL_FLOAT, GL_FALSE, 8, (const void*)( uvAt + vtxShift * 8 ) );
				glEnableVertexAttribArray( p.aTexCoord );
			}
			if( p.aColor >= 0 ) {
				glVertexAttribPointer( p.aColor, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, (const void*)( colAt + vtxShift * 4 ) );
				glEnableVertexAttribArray( p.aColor );
			}
			attribProgram = &p; attribShift = vtxShift;
		}
		const GLuint wantIndex = use32 ? R->Indices.buffer : R->Index16Buffer;
		if( curIndexBuffer != wantIndex ) {
			glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, wantIndex );
			curIndexBuffer = wantIndex;
		}
		if( use32 ) {
			glDrawElements( prim, (GLsizei)it.indexCount, GL_UNSIGNED_INT, (const void*)( idxAt + (size_t)it.firstIndex * 4 ) );
		} else {
			// WebGL は描画元のメモリからのインデックスを受け付けないので、バッファへ入れて描く
			glBufferData( GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)it.indexCount * 2, Index16.data(), GL_STREAM_DRAW );
			glDrawElements( prim, (GLsizei)it.indexCount, GL_UNSIGNED_SHORT, nullptr );
		}
	}

	// Canvas の状態へ戻す
	for( GLint a = 0; a < maxAttribs; a++ ) glDisableVertexAttribArray( a );
	glBindBuffer( GL_ARRAY_BUFFER, 0 );
	glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glStencilMask( 0xFF );
	glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	if( tg.stencilClipActive ) {
		glEnable( GL_STENCIL_TEST );
		glStencilFunc( GL_EQUAL, 1, 0xFF );
	} else {
		glDisable( GL_STENCIL_TEST );
	}
	if( tg.restore ) tg.restore();
	return true;
}
