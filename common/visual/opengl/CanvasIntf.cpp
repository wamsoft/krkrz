
#include "tjsCommHead.h"

#include "CanvasIntf.h"
#include "Matrix32Intf.h"
#include "OffscreenIntf.h"
#include "TextureIntf.h"
#include "BitmapIntf.h"
#include "MsgIntf.h"	// TVPThrowExceptionMessage
#include "tjsArray.h"
#include "LayerIntf.h"
#include "RectItf.h"
#include "OpenGLHeader.h"
#include "Application.h"
#include "DebugIntf.h"
#include "tvpgl.h"
#include "CharacterSet.h"
#include "GLShaderUtil.h"
#include "ShaderProgramIntf.h"
#include "VertexBinderIntf.h"
#include "VertexBufferIntf.h"
#include "GLTexture.h"
#include "GLMesh2D.h"
#include <algorithm>
#include <cstring>
#include <vector>

// 描画中の Canvas (入れ子あり)。2D メッシュの描画 (GLMesh2D.cpp) の描画先に使う
static std::vector<tTJSNI_Canvas*> TVPDrawingGLCanvases;

#include <memory>

tTVPCanvasState::tTVPCanvasState( class tTJSNI_Matrix32* mat, class tTJSNI_Rect* clip, bool enableClip, bool enableCulling ) {
	if( mat ) {
		memcpy( Matrix, mat->GetMatrixArray(), sizeof( float ) * 6 );
	} else {
		Matrix[0] = Matrix[3] = 1.0f;
		Matrix[1] = Matrix[2] = Matrix[4] = Matrix[5] = 0.0f;
	}
	if( clip ) {
		memcpy( ClipRect, clip->Get().array, sizeof( tjs_int ) * 4 );
	} else {
		memset( ClipRect, 0, sizeof( tjs_int ) * 4 );
	}
	Flag = enableClip ? FLAG_CLIP_RECT : 0;
	Flag |= enableCulling ? FLAG_CULLING : 0;
}

//----------------------------------------------------------------------
const ttstr tTJSNI_Canvas::DefaultVertexShaderText(
TJS_W( "attribute vec2 a_pos;" )
TJS_W( "attribute vec2 a_texCoord;" )
TJS_W( "uniform mat4 a_modelMat4;" )
TJS_W( "uniform vec2 a_size;" )
TJS_W( "varying vec2 v_texCoord;" )
TJS_W( "void main()" )
TJS_W( "{" )
TJS_W( "  mat4 ortho = mat4(" )
TJS_W( "    vec4( 2.0 / a_size.x, 0.0, 0.0, 0.0 )," )
TJS_W( "    vec4( 0.0, -2.0 / a_size.y, 0.0, 0.0 )," )
TJS_W( "    vec4( 0.0, 0.0, -1.0, 0.0 )," )
TJS_W( "    vec4( -1.0, 1.0, 0.0, 1.0 ) );" )
TJS_W( "  gl_Position = ortho * a_modelMat4 * vec4( a_pos, 0.0, 1.0 );" )
TJS_W( "  v_texCoord = a_texCoord;" )
TJS_W( "}" )
	);
//----------------------------------------------------------------------
const ttstr tTJSNI_Canvas::DefaultFragmentShaderText(
TJS_W( "precision mediump float;" )
TJS_W( "varying vec2 v_texCoord;" )
TJS_W( "uniform sampler2D s_tex0;" )
TJS_W( "uniform float a_opacity;" )
TJS_W( "void main()" )
TJS_W( "{" )
TJS_W( "vec4 color = texture2D( s_tex0, v_texCoord );" )
TJS_W( "color.a *= a_opacity;" )
TJS_W( "gl_FragColor = color;" )
TJS_W( "}")
);
//----------------------------------------------------------------------
const ttstr tTJSNI_Canvas::DefaultFillVertexShaderText(
TJS_W( "attribute vec2 a_pos;" )
TJS_W( "attribute vec4 a_color;" )
TJS_W( "uniform mat4 a_modelMat4;" )
TJS_W( "uniform vec2 a_size;" )
TJS_W( "varying vec4 v_color;" )
TJS_W( "void main()" )
TJS_W( "{" )
TJS_W( "  mat4 ortho = mat4(" )
TJS_W( "    vec4( 2.0 / a_size.x, 0.0, 0.0, 0.0 )," )
TJS_W( "    vec4( 0.0, -2.0 / a_size.y, 0.0, 0.0 )," )
TJS_W( "    vec4( 0.0, 0.0, -1.0, 0.0 )," )
TJS_W( "    vec4( -1.0, 1.0, 0.0, 1.0 ) );" )
TJS_W( "  gl_Position = ortho * a_modelMat4 * vec4( a_pos, 0.0, 1.0 );" )
TJS_W( "  v_color = a_color;" )
TJS_W( "}" )
);
//----------------------------------------------------------------------
const ttstr tTJSNI_Canvas::DefaultFillFragmentShaderText(
	TJS_W( "precision mediump float;" )
	TJS_W( "varying vec4 v_color;" )
	TJS_W( "void main()" )
	TJS_W( "{" )
	TJS_W( "  gl_FragColor = v_color;" )
	TJS_W( "}" )
);
//----------------------------------------------------------------------
// 内蔵トランジションシェーダ (drawTransition)。 s_tex0 = 表 (from) /
// s_tex1 = 裏 (to)、 a_phase = 進行度 0-1。 straight-alpha 同士の混色式は
// 実績のある旧ゲームシステム実装 (crossfade.frag / universal.frag) を踏襲。
const ttstr tTJSNI_Canvas::TransitionCrossfadeFragmentShaderText(
TJS_W( "precision mediump float;" )
TJS_W( "varying vec2 v_texCoord;" )
TJS_W( "uniform sampler2D s_tex0;" )
TJS_W( "uniform sampler2D s_tex1;" )
TJS_W( "uniform float a_phase;" )
TJS_W( "uniform float a_opacity;" )
TJS_W( "void main()" )
TJS_W( "{" )
TJS_W( "  vec4 s1 = texture2D( s_tex0, v_texCoord );" )
TJS_W( "  vec4 s2 = texture2D( s_tex1, v_texCoord );" )
TJS_W( "  float opa = clamp( a_phase, 0.0, 1.0 );" )
TJS_W( "  float a1 = s1.a;" )
TJS_W( "  float a2 = s2.a;" )
TJS_W( "  float a = a1 * (1.0 - opa);" )
TJS_W( "  float alpha = 1.0;" )
TJS_W( "  if( a != 0.0 ) {" )
TJS_W( "    float b = a2 * opa;" )
TJS_W( "    alpha = b / a;" )
TJS_W( "    alpha = alpha / (1.0 - b + alpha);" )
TJS_W( "    alpha = clamp( alpha, 0.0, 1.0 );" )
TJS_W( "  }" )
TJS_W( "  float ar = a1 + (a2 - a1) * opa;" )
TJS_W( "  gl_FragColor = vec4( mix( s1.rgb, s2.rgb, alpha ), ar * a_opacity );" )
TJS_W( "}" )
);
//----------------------------------------------------------------------
// universal: s_tex2 = rule (tcfAlpha、 .a 参照)。 a_vague = ぼかし幅
// (rule 値スケールを 0-1 に正規化)。 閾値は a_phase * (1+vague) をスイープし、
// phase=0 で全画素 表 / phase=1 で全画素 裏 になる (CPU 版と同じ意味論)。
const ttstr tTJSNI_Canvas::TransitionUniversalFragmentShaderText(
TJS_W( "precision mediump float;" )
TJS_W( "varying vec2 v_texCoord;" )
TJS_W( "uniform sampler2D s_tex0;" )
TJS_W( "uniform sampler2D s_tex1;" )
TJS_W( "uniform sampler2D s_tex2;" )
TJS_W( "uniform float a_phase;" )
TJS_W( "uniform float a_vague;" )
TJS_W( "uniform float a_opacity;" )
TJS_W( "void main()" )
TJS_W( "{" )
TJS_W( "  vec4 s1 = texture2D( s_tex0, v_texCoord );" )
TJS_W( "  vec4 s2 = texture2D( s_tex1, v_texCoord );" )
TJS_W( "  float rule = texture2D( s_tex2, v_texCoord ).a;" )
TJS_W( "  float vague = max( a_vague, 1.0 / 255.0 );" )
TJS_W( "  float thres = clamp( a_phase, 0.0, 1.0 ) * (1.0 + vague);" )
TJS_W( "  float opa = clamp( (thres - rule) / vague, 0.0, 1.0 );" )
TJS_W( "  float a1 = s1.a;" )
TJS_W( "  float a2 = s2.a;" )
TJS_W( "  float a = a1 * (1.0 - opa);" )
TJS_W( "  float alpha = 1.0;" )
TJS_W( "  if( a != 0.0 ) {" )
TJS_W( "    float b = a2 * opa;" )
TJS_W( "    alpha = b / a;" )
TJS_W( "    alpha = alpha / (1.0 - b + alpha);" )
TJS_W( "    alpha = clamp( alpha, 0.0, 1.0 );" )
TJS_W( "  }" )
TJS_W( "  float ar = a1 + (a2 - a1) * opa;" )
TJS_W( "  gl_FragColor = vec4( mix( s1.rgb, s2.rgb, alpha ), ar * a_opacity );" )
TJS_W( "}" )
);
//----------------------------------------------------------------------
const float tTJSNI_Canvas::DefaultUVs[] = {
	0.0f,  1.0f,
	0.0f,  0.0f,
	1.0f,  1.0f,
	1.0f,  0.0f
};
//----------------------------------------------------------------------
tTJSNI_Canvas::tTJSNI_Canvas() 
: InDrawing(false)
, EnableClipRect(false)
, ClearColor(0xff000000)
, BlendMode(tTVPBlendMode::bmAlpha)
,CurrentScissorRect(-1,-1,-1,-1)
, RenderTargetInstance(nullptr)
, ClipRectInstance(nullptr)
, Matrix32Instance(nullptr)
, DefaultShaderInstance(nullptr)
, DefaultFillShaderInstance(nullptr) 
, CanvasWidth(0)
, CanvasHeight(0)
, SurfaceWidth(0)
, SurfaceHeight(0)
{
}
//----------------------------------------------------------------------
tTJSNI_Canvas::~tTJSNI_Canvas() {
}
//----------------------------------------------------------------------
tjs_error TJS_INTF_METHOD tTJSNI_Canvas::Construct(tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *tjs_obj) {
	// set default matrix
	CreateDefaultMatrix();
	// set default shader (after OpenGL init)
	CreateDefaultShader();
	TextureVertexBuffer.createStaticVertex( DefaultUVs, sizeof(DefaultUVs) );
	return TJS_S_OK;
}
//----------------------------------------------------------------------
void TJS_INTF_METHOD tTJSNI_Canvas::Invalidate() {
	// 描画中のまま消える (描画中の例外など) ときは描画中の一覧から外す
	TVPDrawingGLCanvases.erase( std::remove( TVPDrawingGLCanvases.begin(), TVPDrawingGLCanvases.end(), this ), TVPDrawingGLCanvases.end() );

	// release render target
	if( RenterTaretObject.Type() == tvtObject )
		RenterTaretObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, RenterTaretObject.AsObjectNoAddRef() );

	// release clip rect
	if( ClipRectObject.Type() == tvtObject )
		ClipRectObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, ClipRectObject.AsObjectNoAddRef() );

	// release matrix
	if( Matrix32Object.Type() == tvtObject )
		Matrix32Object.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, Matrix32Object.AsObjectNoAddRef() );

	// release shader
	// SetDefaultShader(void) は DefaultShaderObject を EmbeddedDefaultShaderObject に
	// 戻すため、Invalidate 対象は Embedded と同一オブジェクトになる。Invalidate 後は
	// Embedded 側の Variant 参照も明示的に Clear して、Canvas destruction を待たずに
	// underlying shader の ref count を 0 に落とす (GL 資源は Invalidate で既に解放済み)。
	SetDefaultShader( tTJSVariant() );
	if( DefaultShaderObject.Type() == tvtObject )
		DefaultShaderObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, DefaultShaderObject.AsObjectNoAddRef() );
	DefaultShaderObject.Clear();
	EmbeddedDefaultShaderObject.Clear();
	DefaultShaderInstance = nullptr;

	// release fill shader
	SetDefaultFillShader( tTJSVariant() );
	if( DefaultFillShaderObject.Type() == tvtObject )
		DefaultFillShaderObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, DefaultFillShaderObject.AsObjectNoAddRef() );
	DefaultFillShaderObject.Clear();
	EmbeddedDefaultFillShaderObject.Clear();
	DefaultFillShaderInstance = nullptr;

	// release transition shaders (内蔵、 遅延生成なので未使用なら void のまま)
	if( TransitionCrossfadeShaderObject.Type() == tvtObject )
		TransitionCrossfadeShaderObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, TransitionCrossfadeShaderObject.AsObjectNoAddRef() );
	TransitionCrossfadeShaderObject.Clear();
	TransitionCrossfadeShaderInstance = nullptr;
	if( TransitionUniversalShaderObject.Type() == tvtObject )
		TransitionUniversalShaderObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, TransitionUniversalShaderObject.AsObjectNoAddRef() );
	TransitionUniversalShaderObject.Clear();
	TransitionUniversalShaderInstance = nullptr;

	TextCache.reset();
}
//----------------------------------------------------------------------
void TJS_INTF_METHOD tTJSNI_Canvas::Destruct() {
	tTJSNativeInstance::Destruct();
}

//----------------------------------------------------------------------
void tTJSNI_Canvas::CreateDefaultMatrix() {
	{	// set default matrix
		iTJSDispatch2 * cls = NULL;
		iTJSDispatch2 * newobj = NULL;
		try
		{
			cls = new tTJSNC_Matrix32();
			if( TJS_FAILED( cls->CreateNew( 0, NULL, NULL, &newobj, 0, NULL, cls ) ) )
				TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_Matrix32::Construct" ) );
			SetMatrix32Object( tTJSVariant( newobj, newobj ) );
		} catch( ... ) {
			if( cls ) cls->Release();
			if( newobj ) newobj->Release();
			throw;
		}
		if( cls ) cls->Release();
		if( newobj ) newobj->Release();
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::CreateDefaultShader() {
	{	// set default shader
		iTJSDispatch2 * cls = NULL;
		iTJSDispatch2 * newobj = NULL;
		try
		{
			cls = new tTJSNC_ShaderProgram();
			tTJSVariant param[4] = { DefaultVertexShaderText, DefaultFragmentShaderText, 0, 0 };
			tTJSVariant *pparam[4] = { param, param + 1, param + 2, param + 3 };
			if( TJS_FAILED( cls->CreateNew( 0, NULL, NULL, &newobj, 4, pparam, cls ) ) )
				TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_ShaderProgram::Construct" ) );
			{
				// a_opacity の既定値は 1.0 にする。未設定のままだと GL の
				// uniform 初期値 0 (=完全透明) で描画され、drawTexture が
				// 何も表示しないため。
				tTJSVariant opacity(1.0);
				static ttstr opacity_name(TJS_W("a_opacity"));
				newobj->PropSet( TJS_MEMBERENSURE, opacity_name.c_str(),
					opacity_name.GetHint(), &opacity, newobj );
			}
			EmbeddedDefaultShaderObject = tTJSVariant( newobj, newobj );
			SetDefaultShader( EmbeddedDefaultShaderObject );
			if( newobj ) newobj->Release();

			param[0] = DefaultFillVertexShaderText;
			param[1] = DefaultFillFragmentShaderText;
			if( TJS_FAILED( cls->CreateNew( 0, NULL, NULL, &newobj, 4, pparam, cls ) ) )
				TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_ShaderProgram::Construct" ) );
			EmbeddedDefaultFillShaderObject = tTJSVariant( newobj, newobj );
			SetDefaultFillShader( EmbeddedDefaultFillShaderObject );
		} catch( ... ) {
			if( cls ) cls->Release();
			if( newobj ) newobj->Release();
			throw;
		}
		if( cls ) cls->Release();
		if( newobj ) newobj->Release();
	}
}

void tTJSNI_Canvas::SetSurfaceSize(int width, int height)
{
	SurfaceWidth = width;
	SurfaceHeight = height;
}

//----------------------------------------------------------------------
tTJSNI_Canvas* TVPGLGetDrawingCanvas()
{
	return TVPDrawingGLCanvases.empty() ? nullptr : TVPDrawingGLCanvases.back();
}
//----------------------------------------------------------------------
bool tTJSNI_Canvas::BuildMesh2DTarget( tTVPGLMesh2DTarget& tg )
{
	if( !InDrawing || CanvasWidth <= 0 || CanvasHeight <= 0 ) return false;
	tg.width = (uint32_t)CanvasWidth;
	tg.height = (uint32_t)CanvasHeight;
	if( Matrix32Instance ) memcpy( tg.matrix, Matrix32Instance->GetMatrixArray16(), sizeof(float) * 16 );
	if( EnableClipRect && ClipRectInstance ) {
		const tTVPRect r = ClipRectInstance->Get();
		tg.clip = true;
		tg.clipLeft = r.left; tg.clipTop = r.top; tg.clipRight = r.right; tg.clipBottom = r.bottom;
	}
	GLint stencilBits = 0;
	glGetIntegerv( GL_STENCIL_BITS, &stencilBits );
	tg.hasStencil = stencilBits > 0;
	tg.stencilClipActive = StencilClipEnabled;
	tg.restore = [this] { RestoreGLStateAfterExternal(); };
	return true;
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::RestoreGLStateAfterExternal()
{
	ApplyBlendMode();
	RestoreClipState();
	SetCulling( EnableCulling );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::BeginDrawing()
{
	glGetIntegerv( GL_FRAMEBUFFER_BINDING, &DefaultFrameBufferId );

	// 描画先の確定は clear より前に行う。 後回しにすると、 draw() を呼ぶ前から
	// renderTarget (Offscreen) が指定されていても、 既定のフレームバッファ
	// (= ウィンドウサーフェス) の方を clear してしまう。 CS 機ではアウトフォーカス中に
	// サーフェスのバックバッファを取得できないため、 この clear から戻らなくなる
	// (HOME メニュー表示中に画面キャプチャを行うと終了処理ごと固まる。 実機で確認)。
	if( RenderTargetInstance ) {
		RenderTargetInstance->BindFrameBuffer();
		CanvasWidth  = RenderTargetInstance->GetWidth();
		CanvasHeight = RenderTargetInstance->GetHeight();
	} else {
		glViewport( 0, 0, SurfaceWidth, SurfaceHeight );
		CanvasWidth = SurfaceWidth;
		CanvasHeight = SurfaceHeight;
	}

	tTVPARGB<tjs_uint32> c;
	c = ClearColor;
	glClearColor( c.r/255.0f, c.g/255.0f, c.b/255.0f, c.a/255.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );

#ifndef __EMSCRIPTEN__
	// sRGB補整の無効化。GL_FRAMEBUFFER_SRGB_EXT は GL_EXT_sRGB_write_control 拡張が
	// 無い GLES 環境 (例: ANGLE) では無効な enum で、glDisable が GL_INVALID_ENUM を
	// 立てる。このエラーは誰も消費しないため後段の ShaderProgram リンク前チェック
	// (CheckLinkStatusAndReturnProgram の glGetError) を誤発火させ、正常なシェーダが
	// "Shader compile error" になる (WINVER gpumode でタイトルの crossfade が落ちる原因)。
	// 対応を検出できた環境でのみ呼ぶ (SupportSRGBWriteControl は InitSupported で一度だけ判定)。
	if (GLTexture::SupportSRGBWriteControl()) {
		glDisable(GL_FRAMEBUFFER_SRGB_EXT);
	}
#endif

	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );

	ApplyBlendMode();
	if( EnableClipRect ) {
		ApplyClipRect();
	} else {
		DisableClipRect();
	}
	SetCulling( EnableCulling );
	InDrawing = true;
	StateStack.clear();
	TVPDrawingGLCanvases.push_back( this );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::EndDrawing()
{
	// beginEffect / beginMaskClip の取りこぼしがあれば破棄して描画先を戻す
	if( !EffectCaptureStack.empty() || !EffectTargetStack.empty() ) {
		TVPAddLog( TJS_W("Canvas: unbalanced beginEffect/beginMaskClip - discarded") );
		UnwindEffects();
		glBindFramebuffer( GL_FRAMEBUFFER, DefaultFrameBufferId );
		glViewport( 0, 0, SurfaceWidth, SurfaceHeight );
	}
	StencilClipEnabled = false;

	StateStack.clear();
	InDrawing = false;
	{
		auto it = std::find( TVPDrawingGLCanvases.rbegin(), TVPDrawingGLCanvases.rend(), this );
		if( it != TVPDrawingGLCanvases.rend() ) TVPDrawingGLCanvases.erase( std::next( it ).base() );
	}
	if (RenderTargetInstance) {
		glBindFramebuffer(GL_FRAMEBUFFER, DefaultFrameBufferId);
		glViewport( 0, 0, SurfaceWidth, SurfaceHeight );
	}
}
//----------------------------------------------------------------------
/**
 * https://www.khronos.org/registry/OpenGL-Refpages/es2.0/xhtml/glBlendEquation.xml
 * https://www.khronos.org/registry/OpenGL-Refpages/es2.0/xhtml/glBlendEquationSeparate.xml
 * https://www.khronos.org/registry/OpenGL-Refpages/es2.0/xhtml/glBlendFunc.xml
 * https://www.khronos.org/registry/OpenGL-Refpages/es2.0/xhtml/glBlendFuncSeparate.xml
 */
void tTJSNI_Canvas::ApplyBlendMode() {
	if( BlendMode == tTVPBlendMode::bmDisable ) {
		glDisable( GL_BLEND );
	} else {
		glEnable( GL_BLEND );
		switch( BlendMode ) {
		case tTVPBlendMode::bmOpaque:
			glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
			glBlendFuncSeparate( GL_ONE, GL_ZERO, GL_ONE, GL_ZERO );
			break;
		case tTVPBlendMode::bmAdd:
			glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
			glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
			break;
		case tTVPBlendMode::bmAddWithAlpha:
			glBlendEquation( GL_FUNC_ADD );
			glBlendFunc( GL_SRC_ALPHA, GL_ONE );
			break;
		case tTVPBlendMode::bmSubtract:
			glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
			glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
			break;
		case tTVPBlendMode::bmMultiply:
			glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
			glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
			break;
		case tTVPBlendMode::bmMin:
			glBlendEquation( GL_MIN );
			glBlendFunc( GL_ONE, GL_ONE );
			break;
		case tTVPBlendMode::bmMax:
			glBlendEquation( GL_MAX );
			glBlendFunc( GL_ONE, GL_ONE );
			break;
		case tTVPBlendMode::bmScreen:
			glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
			glBlendFuncSeparate(GL_ONE_MINUS_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE);
			break;
		case tTVPBlendMode::bmAlpha:
		default:
			glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
			glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			break;
		}
	}
}
//----------------------------------------------------------------------
tjs_int tTJSNI_Canvas::GetCanvasWidth() const {
	return CanvasWidth;
}
//----------------------------------------------------------------------
tjs_int tTJSNI_Canvas::GetCanvasHeight() const {
	return CanvasHeight;
}
//----------------------------------------------------------------------
// method
void tTJSNI_Canvas::Capture( class tTJSNI_Bitmap* bmp, int x, int y, int w, int h ) {
	tjs_int sw = CanvasWidth;
	tjs_int sh = CanvasHeight;

	if (w == 0) w = sw;
	if (h == 0) h = sh;
	if (x < 0 || y < 0 || x+w > sw || y+h > sh) {
		TVPThrowExceptionMessage(TVPCaptureAreaOver);
	}

	bmp->SetSize( w, h, false );
	Capture( bmp->GetBitmap(), x, y, w, h );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Capture( class tTVPBaseBitmap* b, int x, int y, int w, int h ) {
	tjs_int sw = CanvasWidth;
	tjs_int sh = CanvasHeight;

	if (w == 0) w = sw;
	if (h == 0) h = sh;
	if (x < 0 || y < 0 || x+w > sw || y+h > sh) {
		TVPThrowExceptionMessage(TVPCaptureAreaOver);
	}

	std::unique_ptr<char[]> buffer(new char[w*h*4]);
	tjs_uint32 *src = (tjs_uint32*)&buffer[0];

	// FBから取得。BGRA_EXT 対応 GPU では GL_BGRA_EXT で読み出して CPU swap を回避。
	// (texture swizzle は readback には効かないので _support_bgra のみ判定)
	const bool useBGRAReadback = GLTexture::SupportBGRAFormat();
	const GLenum readFormat = useBGRAReadback ? GL_BGRA_EXT : GL_RGBA;
	glReadPixels( x, y, w, h, readFormat, GL_UNSIGNED_BYTE, reinterpret_cast<tjs_uint8*>(src) );
	CheckGLErrorAndLog("glReadPixels");
	for( tjs_int i = 0; i < h; i++ ) {
		// Y方向は逆順に入れ換え
		tjs_uint32* dest = reinterpret_cast<tjs_uint32*>(b->GetScanLineForWrite(h-i-1));
		if( useBGRAReadback ) {
			// すでに BGRA で読み出されているので memcpy で済む
			memcpy(dest, src, w * sizeof(tjs_uint32));
		} else {
			TVPRedBlueSwapCopy(dest, src, w);
		}
		src += w;
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Capture( const class iTVPTextureInfoIntrface* texture, int x, int y, int w, int h ) {
	tjs_int sw = CanvasWidth;
	tjs_int sh = CanvasHeight;
	tjs_int tw = texture->GetWidth();
	tjs_int th = texture->GetHeight();
	if( tw < sw ) sw = tw;
	if( th < sh ) sh = th;

	if (w == 0) w = sw;
	if (h == 0) h = sh;
	if (x < 0 || y < 0 || x+w > sw || y+h > sh) {
		TVPThrowExceptionMessage(TVPCaptureAreaOver);
	}

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)texture->GetNativeHandle() );
	glCopyTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, x, y, w, h );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Clear( tjs_uint32 color ) {
	SetupEachDrawing();

	tTVPARGB<tjs_uint32> c;
	c = color;
	glClearColor( c.r/255.0f, c.g/255.0f, c.b/255.0f, c.a/255.0f );
	// renderTarget (Offscreen) は BeginDrawing のステンシルクリアを通らないため
	// ここでも合わせてクリアしておく
	glClear( GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Fill( tjs_int width, tjs_int height, tjs_uint32 colors[4], tTJSNI_ShaderProgram* shader ) {
	SetupEachDrawing();

	if( !shader ) shader = DefaultFillShaderInstance;

	const float w = (float)width;
	const float h = (float)height;
	const GLfloat vertices[] = {
		0.0f, 0.0f,	// 左上
		0.0f,    h,	// 左下
		w, 0.0f,	// 右上
		w,    h,	// 右下
	};
	GLfloat glcolors[16];
	for( tjs_int i = 0; i < 4; i++ ) {
		float a = ( ( colors[i] & 0xff000000 ) >> 24 ) / 255.0f;
		float r = ( ( colors[i] & 0x00ff0000 ) >> 16 ) / 255.0f;
		float g = ( ( colors[i] & 0x0000ff00 ) >> 8 ) / 255.0f;
		float b = ( ( colors[i] & 0x000000ff ) >> 0 ) / 255.0f;
		glcolors[i * 4 + 0] = r;
		glcolors[i * 4 + 1] = g;
		glcolors[i * 4 + 2] = b;
		glcolors[i * 4 + 3] = a;
	}

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;

	shader->SetupProgram();
	GLint posLoc = shader->FindLocation( std::string( "a_pos" ) );
	if( posLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_pos"));
	glVertexAttribPointer( posLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), vertices );
	GLint colorLoc = shader->FindLocation( std::string( "a_color" ) );
	if( colorLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_texCoord"));
	glVertexAttribPointer( colorLoc, 4, GL_FLOAT, GL_FALSE, 4 * sizeof( GLfloat ), glcolors );
	glEnableVertexAttribArray( posLoc );
	glEnableVertexAttribArray( colorLoc );

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	if( matLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_modelMat4"));
	glUniformMatrix4fv( matLoc, 1, GL_FALSE, Matrix32Instance->GetMatrixArray16() );

	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	if( vpLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_size"));
	glUniform2f( vpLoc, (float)ssize.x, (float)ssize.y );

	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetupTextureDrawing( tTJSNI_ShaderProgram* shader, const iTVPTextureInfoIntrface* tex, tTJSNI_Matrix32* mat, const tTVPPoint& vpSize ) {
#if 1
	GLint posLoc = shader->FindLocation( std::string( "a_pos" ) );
	if( posLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_pos"));
	GLint uvLoc = shader->FindLocation( std::string( "a_texCoord" ) );
	if( uvLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_texCoord"));
	GLuint vboid = (GLuint)tex->GetVBOHandle();
	if( vboid == 0 ) TVPThrowExceptionMessage(TVPThisMethodRequireVBO );
	glBindBuffer( GL_ARRAY_BUFFER, vboid );
	glVertexAttribPointer( posLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), 0 );
	TextureVertexBuffer.bindBuffer();
	glVertexAttribPointer( uvLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), 0 );
	TextureVertexBuffer.unbindBuffer();
	glEnableVertexAttribArray( posLoc );
	glEnableVertexAttribArray( uvLoc );

	GLint texLoc = shader->FindLocation( std::string( "s_tex0" ) );
	if( texLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("s_tex0"));
	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)tex->GetNativeHandle() );
	glUniform1i( texLoc, 0 );

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	if( matLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_modelMat4"));
	glUniformMatrix4fv( matLoc, 1, GL_FALSE, mat->GetMatrixArray16() );

	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	if( vpLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_size"));
	glUniform2f( vpLoc, (float)vpSize.x, (float)vpSize.y );
#else
	const float width = (float)tex->GetWidth();
	const float height = (float)tex->GetHeight();
	const GLfloat vertices[] = {
		0.0f,  0.0f,	// 左上
		0.0f,  height,  // 左下
		width, 0.0f,	// 右上
		width, height,	// 右下
	};
	const GLfloat uvs[] = {
		0.0f,  1.0f,
		0.0f,  0.0f,
		1.0f,  1.0f,
		1.0f,  0.0f,
	};
	GLint posLoc = shader->FindLocation( std::string( "a_pos" ) );
	GLint uvLoc = shader->FindLocation( std::string( "a_texCoord" ) );
	glVertexAttribPointer( posLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), vertices );
	glVertexAttribPointer( uvLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), uvs );
	glEnableVertexAttribArray( posLoc );
	glEnableVertexAttribArray( uvLoc );

	GLint texLoc = shader->FindLocation( std::string( "s_tex0" ) );
	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)tex->GetNativeHandle() );
	glUniform1i( texLoc, 0 );

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	glUniformMatrix4fv( matLoc, 1, GL_FALSE, mat->GetMatrixArray16() );

	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	glUniform2f( vpLoc, (float)vpSize.x, (float)vpSize.y );

	//glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
#endif
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawTexture( const iTVPTextureInfoIntrface* texture, tTJSNI_ShaderProgram* shader ) {
	SetupEachDrawing();

	if( !shader ) shader = DefaultShaderInstance;

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	shader->SetupProgram();
	SetupTextureDrawing( shader, texture, Matrix32Instance, ssize );
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawTexture( const iTVPTextureInfoIntrface* texture0, const iTVPTextureInfoIntrface* texture1, tTJSNI_ShaderProgram* shader ) {
	SetupEachDrawing();

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	shader->SetupProgram();
	SetupTextureDrawing( shader, texture0, Matrix32Instance, ssize );
	GLint texLoc = shader->FindLocation( std::string( "s_tex1" ) );
	if( texLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("s_tex1"));
	glActiveTexture( GL_TEXTURE1 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)texture1->GetNativeHandle() );
	glUniform1i( texLoc, 1 );
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glActiveTexture( GL_TEXTURE1 );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawTexture( const iTVPTextureInfoIntrface* texture0, const iTVPTextureInfoIntrface* texture1, const iTVPTextureInfoIntrface* texture2, tTJSNI_ShaderProgram* shader ) {
	SetupEachDrawing();

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	shader->SetupProgram();
	SetupTextureDrawing( shader, texture0, Matrix32Instance, ssize );
	GLint texLoc = shader->FindLocation( std::string( "s_tex1" ) );
	if( texLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("s_tex1"));
	glActiveTexture( GL_TEXTURE1 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)texture1->GetNativeHandle() );
	glUniform1i( texLoc, 1 );
	texLoc = shader->FindLocation( std::string( "s_tex2" ) );
	if( texLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("s_tex2"));
	glActiveTexture( GL_TEXTURE2 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)texture2->GetNativeHandle() );
	glUniform1i( texLoc, 2 );
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glActiveTexture( GL_TEXTURE1 );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glActiveTexture( GL_TEXTURE2 );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
tTJSNI_ShaderProgram* tTJSNI_Canvas::EnsureTransitionShader( bool universal ) {
	tTJSVariant& obj = universal ? TransitionUniversalShaderObject
	                             : TransitionCrossfadeShaderObject;
	tTJSNI_ShaderProgram*& inst = universal ? TransitionUniversalShaderInstance
	                                        : TransitionCrossfadeShaderInstance;
	if( inst ) return inst;

	iTJSDispatch2 * cls = NULL;
	iTJSDispatch2 * newobj = NULL;
	try
	{
		cls = new tTJSNC_ShaderProgram();
		tTJSVariant param[4] = { DefaultVertexShaderText,
			universal ? TransitionUniversalFragmentShaderText
			          : TransitionCrossfadeFragmentShaderText, 0, 0 };
		tTJSVariant *pparam[4] = { param, param + 1, param + 2, param + 3 };
		if( TJS_FAILED( cls->CreateNew( 0, NULL, NULL, &newobj, 4, pparam, cls ) ) )
			TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_ShaderProgram::Construct" ) );
		{
			// a_opacity 既定 1.0 (default shader と同じ理由: uniform 初期値 0 対策)
			tTJSVariant opacity(1.0);
			static ttstr opacity_name(TJS_W("a_opacity"));
			newobj->PropSet( TJS_MEMBERENSURE, opacity_name.c_str(),
				opacity_name.GetHint(), &opacity, newobj );
		}
		obj = tTJSVariant( newobj, newobj );
		if( TJS_FAILED( newobj->NativeInstanceSupport( TJS_NIS_GETINSTANCE,
			tTJSNC_ShaderProgram::ClassID, (iTJSNativeInstance**)&inst ) ) ) {
			inst = nullptr;
			TVPThrowExceptionMessage( TVPCannotRetriveInstance, TJS_W("shader") );
		}
	} catch( ... ) {
		if( cls ) cls->Release();
		if( newobj ) newobj->Release();
		throw;
	}
	if( cls ) cls->Release();
	if( newobj ) newobj->Release();
	return inst;
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawTransition( const iTVPTextureInfoIntrface* front,
	const iTVPTextureInfoIntrface* back, tjs_real phase,
	const iTVPTextureInfoIntrface* rule, tjs_int vague ) {
	const bool universal = ( rule != nullptr );
	tTJSNI_ShaderProgram* shader = EnsureTransitionShader( universal );

	// 進行度 / ぼかし幅は shader パラメータとして保存 → SetupProgram で適用される
	if( phase < 0.0 ) phase = 0.0;
	else if( phase > 1.0 ) phase = 1.0;
	{
		static ttstr phase_name( TJS_W("a_phase") );
		tTJSVariant pv( phase );
		shader->SetShaderParam( phase_name, &pv );
	}
	if( universal ) {
		if( vague < 1 ) vague = 1;
		else if( vague > 255 ) vague = 255;
		static ttstr vague_name( TJS_W("a_vague") );
		tTJSVariant vv( (tjs_real)vague / 255.0 );
		shader->SetShaderParam( vague_name, &vv );
		DrawTexture( front, back, rule, shader );
	} else {
		DrawTexture( front, back, shader );
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawTextureAtlas( const tTJSNI_Rect* rect, const iTVPTextureInfoIntrface* texture, tTJSNI_ShaderProgram* shader ) {
	SetupEachDrawing();

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	if( !shader ) shader = DefaultShaderInstance;

	shader->SetupProgram();

	GLint posLoc = shader->FindLocation( std::string( "a_pos" ) );
	if( posLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_pos"));
	GLint uvLoc = shader->FindLocation( std::string( "a_texCoord" ) );
	if( uvLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_texCoord"));

	const float tw = (float)texture->GetWidth();
	const float th = (float)texture->GetHeight();
	tTVPRect r = rect->Get();
	if( r.top < 0 ) r.top = 0;
	if( r.left < 0 ) r.left = 0;
	if( r.right > (tjs_int)tw ) r.right = (tjs_int)tw;
	if( r.bottom > (tjs_int)th ) r.bottom = (tjs_int)th;

	const float width = (float)r.get_width();
	const float height = (float)r.get_height();
	const GLfloat vertices[] = {
		0.0f,  0.0f,	// 左上
		0.0f,  height,  // 左下
		width, 0.0f,	// 右上
		width, height,	// 右下
	};
	// v の向きはテクスチャの種類で違う。Offscreen (FBO) はボトムアップ (v=1 が画像上端)、
	// Texture はトップダウン (v=0 が画像上端。LoadTexture が上の行から詰める)。
	// 以前は Offscreen 前提の式だけだったため、Texture を渡すと切り出し位置も絵も上下逆になっていた
	const bool bottomUp = dynamic_cast<const tTJSNI_Offscreen*>( texture ) != nullptr;
	const float vtop    = bottomUp ? ( th - r.top ) / th    : r.top / th;
	const float vbottom = bottomUp ? ( th - r.bottom ) / th : r.bottom / th;
	const GLfloat uvs[] = {
		r.left / tw,  vtop,
		r.left / tw,  vbottom,
		r.right / tw, vtop,
		r.right / tw, vbottom,
	};
	glBindBuffer( GL_ARRAY_BUFFER, 0 );
	glVertexAttribPointer( posLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), vertices );
	glVertexAttribPointer( uvLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), uvs );
	glEnableVertexAttribArray( posLoc );
	glEnableVertexAttribArray( uvLoc );

	GLint texLoc = shader->FindLocation( std::string( "s_tex0" ) );
	if( texLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("s_tex0"));
	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)texture->GetNativeHandle() );
	glUniform1i( texLoc, 0 );

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	if( matLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_modelMat4"));
	glUniformMatrix4fv( matLoc, 1, GL_FALSE, Matrix32Instance->GetMatrixArray16() );

	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	if( vpLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_size"));
	glUniform2f( vpLoc, (float)ssize.x, (float)ssize.y );

	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Draw9PatchTexture( class tTJSNI_Texture* tex, tjs_int width, tjs_int height, tTVPRect& margin, class tTJSNI_ShaderProgram* shader ) {
	SetupEachDrawing();

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	if( !shader ) shader = DefaultShaderInstance;
	shader->SetupProgram();

	GLint posLoc = shader->FindLocation( std::string( "a_pos" ) );
	if( posLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_pos"));
	GLint uvLoc = shader->FindLocation( std::string( "a_texCoord" ) );
	if( uvLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_texCoord"));

	const float tw = (float)tex->GetWidth();
	const float th = (float)tex->GetHeight();
	tTVPRect scale = tex->GetScale9Patch();
	margin = tex->GetMargin9Patch();

	const float tx_left = 0.0f;
	const float tx_left_right = (scale.left-1) / tw;
	const float tx_center_left = scale.left / tw;
	const float tx_center_right = (scale.right-1) / tw;
	const float tx_right_left = scale.right / tw;
	const float tx_right = 1.0f;
	// v はトップダウン (v=0 が画像上端)。Texture は LoadTexture が上の行から詰めるので、
	// 以前の Offscreen (FBO、ボトムアップ) 前提の式 (tx_top = 1.0) では上下逆に描かれていた。
	// GPU 版 (tTJSNI_GpuCanvas::Draw9Patch) と同じ寄せ方
	const float tx_top = 0.0f;
	const float tx_top_bottom = ( scale.top - 1 ) / th;
	const float tx_center_top = scale.top / th;
	const float tx_center_bottom = ( scale.bottom - 1 ) / th;
	const float tx_bottom_top = scale.bottom / th;
	const float tx_bottom = 1.0f;
	// 36頂点
	// 縦方向基準に並べる
	const GLfloat uvs[] = {
		tx_left, tx_top,
		tx_left, tx_top_bottom,
		tx_left, tx_center_top,
		tx_left, tx_center_bottom,
		tx_left, tx_bottom_top,
		tx_left, tx_bottom,

		tx_left_right, tx_top,
		tx_left_right, tx_top_bottom,
		tx_left_right, tx_center_top,
		tx_left_right, tx_center_bottom,
		tx_left_right, tx_bottom_top,
		tx_left_right, tx_bottom,

		tx_center_left, tx_top,
		tx_center_left, tx_top_bottom,
		tx_center_left, tx_center_top,
		tx_center_left, tx_center_bottom,
		tx_center_left, tx_bottom_top,
		tx_center_left, tx_bottom,

		tx_center_right, tx_top,
		tx_center_right, tx_top_bottom,
		tx_center_right, tx_center_top,
		tx_center_right, tx_center_bottom,
		tx_center_right, tx_bottom_top,
		tx_center_right, tx_bottom,

		tx_right_left, tx_top,
		tx_right_left, tx_top_bottom,
		tx_right_left, tx_center_top,
		tx_right_left, tx_center_bottom,
		tx_right_left, tx_bottom_top,
		tx_right_left, tx_bottom,

		tx_right, tx_top,
		tx_right, tx_top_bottom,
		tx_right, tx_center_top,
		tx_right, tx_center_bottom,
		tx_right, tx_bottom_top,
		tx_right, tx_bottom,
	};
	const float dst_left = 0.0f;
	const float dst_center_left = static_cast<const float>(scale.left);
	const float dst_center_right = width - (tw - scale.right);
	const float dst_right = static_cast<const float>(width);
	const float dst_top = 0.0f;
	const float dst_center_top = static_cast<const float>(scale.top);
	const float dst_center_bottom = height - ( th - scale.bottom );
	const float dst_bottom = static_cast<const float>(height);
	const GLfloat vertices[] = {
		dst_left, dst_top,
		dst_left, dst_center_top,
		dst_left, dst_center_top,
		dst_left, dst_center_bottom,
		dst_left, dst_center_bottom,
		dst_left, dst_bottom,
		dst_center_left, dst_top,
		dst_center_left, dst_center_top,
		dst_center_left, dst_center_top,
		dst_center_left, dst_center_bottom,
		dst_center_left, dst_center_bottom,
		dst_center_left, dst_bottom,
		dst_center_left, dst_top,
		dst_center_left, dst_center_top,
		dst_center_left, dst_center_top,
		dst_center_left, dst_center_bottom,
		dst_center_left, dst_center_bottom,
		dst_center_left, dst_bottom,
		dst_center_right, dst_top,
		dst_center_right, dst_center_top,
		dst_center_right, dst_center_top,
		dst_center_right, dst_center_bottom,
		dst_center_right, dst_center_bottom,
		dst_center_right, dst_bottom,
		dst_center_right, dst_top,
		dst_center_right, dst_center_top,
		dst_center_right, dst_center_top,
		dst_center_right, dst_center_bottom,
		dst_center_right, dst_center_bottom,
		dst_center_right, dst_bottom,
		dst_right, dst_top,
		dst_right, dst_center_top,
		dst_right, dst_center_top,
		dst_right, dst_center_bottom,
		dst_right, dst_center_bottom,
		dst_right, dst_bottom,
	};
	const GLubyte indexes[] = {
		0, 1, 6,
		1, 7, 6,
		2, 3, 8,
		3, 9, 8,
		4, 5, 10,
		5, 11, 10,

		0 + 12, 1 + 12, 6 + 12,
		1 + 12, 7 + 12, 6 + 12,
		2 + 12, 3 + 12, 8 + 12,
		3 + 12, 9 + 12, 8 + 12,
		4 + 12, 5 + 12, 10 + 12,
		5 + 12, 11 + 12, 10 + 12,

		0 + 24, 1 + 24, 6 + 24,
		1 + 24, 7 + 24, 6 + 24,
		2 + 24, 3 + 24, 8 + 24,
		3 + 24, 9 + 24, 8 + 24,
		4 + 24, 5 + 24, 10 + 24,
		5 + 24, 11 + 24, 10 + 24,
	};

	glBindBuffer( GL_ARRAY_BUFFER, 0 );
	glVertexAttribPointer( posLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), vertices );
	glVertexAttribPointer( uvLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof( GLfloat ), uvs );
	glEnableVertexAttribArray( posLoc );
	glEnableVertexAttribArray( uvLoc );

	GLint texLoc = shader->FindLocation( std::string( "s_tex0" ) );
	if( texLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("s_tex0"));
	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, (GLuint)tex->GetNativeHandle() );
	glUniform1i( texLoc, 0 );

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	if( matLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_modelMat4"));
	glUniformMatrix4fv( matLoc, 1, GL_FALSE, Matrix32Instance->GetMatrixArray16() );

	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	if( vpLoc < 0 ) TVPThrowExceptionMessage(TVPNotFoundInShader, TJS_W("a_size"));
	glUniform2f( vpLoc, (float)ssize.x, (float)ssize.y );

	const GLsizei count = sizeof( indexes ) / sizeof( GLubyte );
	glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
	glDrawElements( GL_TRIANGLES, count, GL_UNSIGNED_BYTE, indexes );

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
//----------------------------------------------------------------------
// 文字は本体のフォント描画で画像にして (CanvasText.cpp)、drawTexture と同じ規約で描く。
// (x, y) は Layer.drawText と同じく文字の枠の左上で、matrix はその後に掛かる。color は 0xAARRGGBB
void tTJSNI_Canvas::DrawText( class tTJSNI_Font* font, tjs_int x, tjs_int y, const ttstr& text, tjs_uint32 color ) {
	if( !font || text.IsEmpty() || ( color >> 24 ) == 0 ) return;
	const tTVPFont& f = font->GetFont();
	if( !TextCache ) TextCache.reset( new tTVPCanvasTextCache<tTJSNI_Texture>() );
	auto* e = TextCache->Find( f, text, color );
	if( !e ) {
		tTVPCanvasTextImage img;
		if( !TVPRenderCanvasText( f, text, color, img ) ) return;
		std::unique_ptr<tTJSNI_Texture> tex( new tTJSNI_Texture() );
		tex->LoadFromBitmap( img.Bitmap.get() );
		e = TextCache->Add( f, text, color, img.Left, img.Top, std::move( tex ) );
	}

	SetupEachDrawing();
	tTJSNI_ShaderProgram* shader = DefaultShaderInstance;
	// 文字の画像の左上へ動かしてから matrix を掛ける
	tTJSNI_Matrix32 mat;
	mat.Set( Matrix32Instance );
	mat.Translate( (tjs_real)( x + e->Left ), (tjs_real)( y + e->Top ) );
	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	shader->SetupProgram();
	SetupTextureDrawing( shader, e->Texture.get(), &mat, ssize );
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, 0 );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawMesh( tTJSNI_ShaderProgram* shader, tjs_int primitiveType, tjs_int offset, tjs_int count ) {
	if( count <= 0 ) return;

	SetupEachDrawing();

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	shader->SetupProgramFull();

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	if( matLoc >= 0 ) {
		glUniformMatrix4fv( matLoc, 1, GL_FALSE, Matrix32Instance->GetMatrixArray16() );
	}
	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	if( vpLoc >= 0 ) {
		glUniform2f( vpLoc, (float)ssize.x, (float)ssize.y );
	}
	glDrawArrays( primitiveType, offset, count );

	shader->UnbindParam();
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::DrawMesh( tTJSNI_ShaderProgram* shader, tjs_int primitiveType, const tTJSNI_VertexBinder* index, tjs_int count ) {
	if( count <= 0 ) return;
	GLenum type = (GLenum)index->GetVertexBuffer()->GetDataType();
	if( type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT ) {
		TVPThrowExceptionMessage(TVPIndexTypeIsInvalid );
		return;
	}

	SetupEachDrawing();

	tTVPPoint ssize;
	ssize.x = CanvasWidth;
	ssize.y = CanvasHeight;
	shader->SetupProgramFull();

	GLint matLoc = shader->FindLocation( std::string( "a_modelMat4" ) );
	if( matLoc >= 0 ) {
		glUniformMatrix4fv( matLoc, 1, GL_FALSE, Matrix32Instance->GetMatrixArray16() );
	}
	GLint vpLoc = shader->FindLocation( std::string( "a_size" ) );
	if( vpLoc >= 0 ) {
		glUniform2f( vpLoc, (float)ssize.x, (float)ssize.y );
	}
	glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, (GLuint)index->GetVertexBuffer()->GetNativeHandle() );
	glDrawElements( primitiveType, count, type, (const GLvoid *)index->GetOffset() );
	glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );

	shader->UnbindParam();
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Save() {
	StateStack.push_back(std::unique_ptr<tTVPCanvasState>( new tTVPCanvasState( Matrix32Instance, ClipRectInstance, EnableClipRect, EnableCulling ) ) );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::Restore() {
	if( StateStack.empty() == false ) {
		const std::unique_ptr<tTVPCanvasState>& state = StateStack.back();
		if( Matrix32Instance ) {
			Matrix32Instance->Set( state->Matrix );
		}
		if( ClipRectInstance ) {
			ClipRectInstance->Set( state->ClipRect );
		}
		EnableClipRect = ( state->Flag & tTVPCanvasState::FLAG_CLIP_RECT ) != 0;
		bool oldCulling = EnableCulling;
		EnableCulling = ( state->Flag & tTVPCanvasState::FLAG_CULLING) != 0;
		if( oldCulling != EnableCulling ) {
			SetCulling( EnableCulling );
		}

		StateStack.pop_back();
	}
}
//----------------------------------------------------------------------
// ポストエフェクト / 画像クリップ (gles プラグイン GLESAdaptor 由来)
//----------------------------------------------------------------------
const GLint* tTJSNI_Canvas::CurrentScissorBox() {
	if( !EnableClipRect || !ClipRectInstance ) return nullptr;
	const tTVPRect& rect = ClipRectInstance->Get();
	EffectScissorBox[0] = rect.left;
	EffectScissorBox[1] = GetCanvasHeight() - rect.bottom;
	EffectScissorBox[2] = rect.get_width();
	EffectScissorBox[3] = rect.get_height();
	return EffectScissorBox;
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::RestoreClipState() {
	if( EnableClipRect ) {
		ApplyClipRect();
	} else {
		DisableClipRect();
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::UnwindEffects() {
	for( GLFrameBufferObject* cap : EffectCaptureStack ) {
		EffectFboPool.release( cap );
	}
	EffectCaptureStack.clear();
	EffectTargetStack.clear();
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::BeginEffect() {
	tjs_int w = GetCanvasWidth(), h = GetCanvasHeight();
	if( w <= 0 || h <= 0 ) {
		TVPThrowExceptionMessage(TVPCanvasBeginEffectNoCanvasSizeCallWhileDrawing );
	}
	if( !EffectCtx.ready() ) EffectCtx.init();

	// 現在のレンダーターゲットを退避
	GLint fb = 0;
	glGetIntegerv( GL_FRAMEBUFFER_BINDING, &fb );
	EffectTargetStack.push_back( (GLuint)fb );

	// 中間 FBO を捕捉先にする
	GLFrameBufferObject* cap = EffectFboPool.acquire( w, h );
	EffectCaptureStack.push_back( cap );
	cap->bindFramebuffer();
	// scissor が有効なままだとクリアが欠けるので一時無効化して全面クリア
	// (矩形クリップは各描画 / 合成時に個別に適用される)
	glDisable( GL_SCISSOR_TEST );
	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
	// 捕捉先でも矩形クリップ状態は維持する
	RestoreClipState();
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::EndEffect( const tTJSVariant & commands, tjs_int opacity ) {
	if( EffectCaptureStack.empty() ) {
		TVPAddLog( TJS_W("Canvas.endEffect: unbalanced (no beginEffect).") );
		return;
	}
	GLFrameBufferObject* cap = EffectCaptureStack.back();
	EffectCaptureStack.pop_back();
	GLuint prevFb = EffectTargetStack.back();
	EffectTargetStack.pop_back();

	tjs_int w = GetCanvasWidth(), h = GetCanvasHeight();

	// コマンド配列をコンパイルして適用 (GPU 内で完結)
	EffectSeed += 1.0f;  // noise を毎回変化させる
	EffectCtx.setSeed( EffectSeed );
	GLEffectChain chain;
	chain.compile( commands );
	GLFrameBufferObject* produced = chain.apply( cap->textureId(), w, h, EffectFboPool, EffectCtx );
	GLuint resultTex = produced ? produced->textureId() : cap->textureId();

	// 直前のターゲットへ現在のブレンドモードで合成
	glBindFramebuffer( GL_FRAMEBUFFER, prevFb );
	glViewport( 0, 0, w, h );
	ApplyBlendMode();
	// 素通し描画 (矩形クリップが有効ならこの合成にも適用する)。opacity は合成時の α に掛ける
	if( opacity < 0 ) opacity = 0;
	if( opacity > 255 ) opacity = 255;
	EffectCtx.drawPointwise( resultTex, nullptr, nullptr, 0, w, h, CurrentScissorBox(), opacity / 255.0f );

	// 後始末
	if( produced ) EffectFboPool.release( produced );
	EffectFboPool.release( cap );
	RestoreClipState();
}
//----------------------------------------------------------------------
// マスククリップ捕捉開始。内容は BeginEffect と同じ (中間 FBO へリダイレクト)。
void tTJSNI_Canvas::BeginMaskClip() {
	BeginEffect();
}
//----------------------------------------------------------------------
// 捕捉内容へ αマスクを適用して直前ターゲットへ合成する。
//   mask : Texture / Offscreen。nullptr なら素通し合成
//          (矩形クリップだけを合成時に適用したい場合に使う)。
//   x, y : マスク配置位置 (キャンバス座標)
// マスク矩形の外側は α=0 (CPU 版 Layer.clipAlphaRect の第8引数 0 相当)。
void tTJSNI_Canvas::EndMaskClip( const iTVPTextureInfoIntrface* mask, float x, float y ) {
	if( EffectCaptureStack.empty() ) {
		TVPAddLog( TJS_W("Canvas.endMaskClip: unbalanced (no beginMaskClip).") );
		return;
	}
	GLFrameBufferObject* cap = EffectCaptureStack.back();
	EffectCaptureStack.pop_back();
	GLuint prevFb = EffectTargetStack.back();
	EffectTargetStack.pop_back();

	if( !ClipCtx.ready() ) ClipCtx.init();

	tjs_int w = GetCanvasWidth(), h = GetCanvasHeight();

	glBindFramebuffer( GL_FRAMEBUFFER, prevFb );
	glViewport( 0, 0, w, h );
	ApplyBlendMode();

	GLuint maskTex = mask ? (GLuint)mask->GetNativeHandle() : 0;
	float mw = mask ? (float)mask->GetWidth() : 0.0f;
	float mh = mask ? (float)mask->GetHeight() : 0.0f;
	ClipCtx.drawMaskComposite( cap->textureId(), maskTex, x, y, mw, mh,
		1.0f, 1.0f, w, h, CurrentScissorBox() );

	EffectFboPool.release( cap );
	RestoreClipState();
}
//----------------------------------------------------------------------
// マスク画像の α を現ターゲットのステンシルへ書き込み、
// 以降の描画をステンシルで切り抜く。
//   threshold : ステンシルを立てる α 閾値 (1～255)。0 以下は 1 扱い。
// 注意: 自前でステンシルを使う描画とは競合するため単純テクスチャ描画専用。
//       そのようなソースは mask 方式 (beginMaskClip) を使うこと。
void tTJSNI_Canvas::BeginStencilClip( const iTVPTextureInfoIntrface* mask, float x, float y, tjs_int threshold ) {
	tjs_int w = GetCanvasWidth(), h = GetCanvasHeight();
	if( w <= 0 || h <= 0 ) {
		TVPThrowExceptionMessage(TVPCanvasBeginStencilClipNoCanvasSizeCallWhileDrawing );
	}
	if( !mask ) return;
	if( !ClipCtx.ready() ) ClipCtx.init();

	// ステンシルは全面クリアしたいので scissor を一時解除
	glDisable( GL_SCISSOR_TEST );
	glStencilMask( 0xFF );
	glClearStencil( 0 );
	glClear( GL_STENCIL_BUFFER_BIT );

	if( threshold <= 0 ) threshold = 1;
	if( threshold > 255 ) threshold = 255;
	ClipCtx.drawStencilWrite( (GLuint)mask->GetNativeHandle(), x, y,
		(float)mask->GetWidth(), (float)mask->GetHeight(),
		1.0f, 1.0f, w, h, threshold / 255.0f );

	StencilClipEnabled = true;
	// drawStencilWrite が scissor を落とすので Canvas の状態へ復帰
	RestoreClipState();
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::EndStencilClip() {
	StencilClipEnabled = false;
	glDisable( GL_STENCIL_TEST );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::ApplyClipRect() {
	if( ClipRectInstance ) {
		CurrentScissorRect = ClipRectInstance->Get();
		const tTVPRect& rect = CurrentScissorRect;
		int sh = CanvasHeight;
		glScissor( rect.left, sh-rect.bottom, rect.get_width(), rect.get_height() );
		glEnable( GL_SCISSOR_TEST );
	}
}

//----------------------------------------------------------------------
void tTJSNI_Canvas::DisableClipRect() {
	glDisable( GL_SCISSOR_TEST );
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetCulling( bool b ) {
	if( b ) {
		glEnable( GL_CULL_FACE );
		glCullFace( GL_BACK );
	} else {
		glDisable( GL_CULL_FACE );
	}
}
//----------------------------------------------------------------------
// 各描画前に呼び出して、状態の変化に応じた設定を行う。
void tTJSNI_Canvas::SetupEachDrawing() {
	// WebGL は「有効化された頂点属性配列にバッファが無い」draw を拒否する
	// (INVALID_OPERATION: no buffer is bound to enabled attribute)。各描画メソッドは
	// 使う属性を有効化するが無効化しないため、DrawPolygon 等が a_color を有効化した
	// まま残すと、次の DrawTexture の drawArrays が失敗する (ネイティブ GLES は許容
	// するが WebGL は不可)。各描画の先頭で全頂点属性を無効化し、以降で必要な属性
	// だけを有効化してクリーンな状態から描くようにする。
	static GLint maxVertexAttribs = 0;
	if( maxVertexAttribs <= 0 ) {
		glGetIntegerv( GL_MAX_VERTEX_ATTRIBS, &maxVertexAttribs );
		if( maxVertexAttribs <= 0 ) maxVertexAttribs = 16;
	}
	for( GLint i = 0; i < maxVertexAttribs; i++ ) glDisableVertexAttribArray( i );

	if( EnableClipRect ) {
		if( !ClipRectInstance || CurrentScissorRect != ClipRectInstance->Get() ) {
			ApplyClipRect();
		}
	}
}
//----------------------------------------------------------------------
// prop
void tTJSNI_Canvas::SetRenderTargetObject( const tTJSVariant & val ) {
	// invalidate existing render terget
	// if( RenterTaretObject.Type() == tvtObject )
	// 	RenterTaretObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, RenterTaretObject.AsObjectNoAddRef() );

	// assign new rect
	RenterTaretObject = val;
	RenderTargetInstance = nullptr;

	// extract interface
	if( RenterTaretObject.Type() == tvtObject ) {
		tTJSVariantClosure clo = RenterTaretObject.AsObjectClosureNoAddRef();
		if( clo.Object ) {
			if( TJS_FAILED( clo.Object->NativeInstanceSupport( TJS_NIS_GETINSTANCE, tTJSNC_Offscreen::ClassID, (iTJSNativeInstance**)&RenderTargetInstance ) ) ) {
				RenderTargetInstance = nullptr;
				TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("rect"));
			}
		}
	}

	// 描画途中であれば、その場でターゲットに指定する
	if( InDrawing ) {
		glFlush();
		if( RenderTargetInstance ) {
			RenderTargetInstance->BindFrameBuffer();
			CanvasWidth  = RenderTargetInstance->GetWidth();
			CanvasHeight = RenderTargetInstance->GetHeight();
		} else {
			glBindFramebuffer(GL_FRAMEBUFFER, DefaultFrameBufferId);
			glViewport( 0, 0, SurfaceWidth, SurfaceHeight );
			CanvasWidth = SurfaceWidth;
			CanvasHeight = SurfaceHeight;
		}
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetClipRectObject( const tTJSVariant & val ) {
	// invalidate existing clip rect
	// if( ClipRectObject.Type() == tvtObject )
	// 	ClipRectObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, ClipRectObject.AsObjectNoAddRef() );

	// assign new rect
	ClipRectObject = val;
	ClipRectInstance = nullptr;

	// extract interface
	if( ClipRectObject.Type() == tvtObject ) {
		tTJSVariantClosure clo = ClipRectObject.AsObjectClosureNoAddRef();
		if( clo.Object ) {
			if( TJS_FAILED( clo.Object->NativeInstanceSupport( TJS_NIS_GETINSTANCE, tTJSNC_Rect::ClassID, (iTJSNativeInstance**)&ClipRectInstance ) ) ) {
				ClipRectInstance = nullptr;
				TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("rect"));
			}
		}
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetMatrix32Object( const tTJSVariant & val ) {
	// invalidate existing matrix
	// if( Matrix32Object.Type() == tvtObject )
	// 	Matrix32Object.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, Matrix32Object.AsObjectNoAddRef() );

	// assign new matrix
	Matrix32Object = val;
	Matrix32Instance = nullptr;

	// extract interface
	if( Matrix32Object.Type() == tvtObject ) {
		tTJSVariantClosure clo = Matrix32Object.AsObjectClosureNoAddRef();
		if( clo.Object ) {
			if( TJS_FAILED( clo.Object->NativeInstanceSupport( TJS_NIS_GETINSTANCE, tTJSNC_Matrix32::ClassID, (iTJSNativeInstance**)&Matrix32Instance ) ) ) {
				Matrix32Instance = nullptr;
				TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("matrix"));
			}
		}
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetDefaultShader( const tTJSVariant & val ) {
	// invalidate existing shader
	// if( DefaultShaderObject.Type() == tvtObject )
	// 	DefaultShaderObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, DefaultShaderObject.AsObjectNoAddRef() );

	// assign new shader
	DefaultShaderObject = val;
	DefaultShaderInstance = nullptr;

	if( val.Type() == tvtVoid ) {
		DefaultShaderObject = EmbeddedDefaultShaderObject;
	}

	// extract interface
	if( DefaultShaderObject.Type() == tvtObject ) {
		tTJSVariantClosure clo = DefaultShaderObject.AsObjectClosureNoAddRef();
		if( clo.Object ) {
			if( TJS_FAILED( clo.Object->NativeInstanceSupport( TJS_NIS_GETINSTANCE, tTJSNC_ShaderProgram::ClassID, (iTJSNativeInstance**)&DefaultShaderInstance ) ) ) {
				DefaultShaderInstance = nullptr;
				TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("shader"));
			}
		}
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetDefaultFillShader( const tTJSVariant & val ) {
	// invalidate existing shader
	// if( DefaultFillShaderObject.Type() == tvtObject )
	// 	DefaultFillShaderObject.AsObjectClosureNoAddRef().Invalidate( 0, NULL, NULL, DefaultFillShaderObject.AsObjectNoAddRef() );

	// assign new shader
	DefaultFillShaderObject = val;
	DefaultFillShaderInstance = nullptr;

	if( val.Type() == tvtVoid ) {
		DefaultFillShaderObject = EmbeddedDefaultFillShaderObject;
	}

	// extract interface
	if( DefaultFillShaderObject.Type() == tvtObject ) {
		tTJSVariantClosure clo = DefaultFillShaderObject.AsObjectClosureNoAddRef();
		if( clo.Object ) {
			if( TJS_FAILED( clo.Object->NativeInstanceSupport( TJS_NIS_GETINSTANCE, tTJSNC_ShaderProgram::ClassID, (iTJSNativeInstance**)&DefaultFillShaderInstance ) ) ) {
				DefaultFillShaderInstance = nullptr;
				TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("shader"));
			}
		}
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetBlendMode( tTVPBlendMode bm ) {
	BlendMode = bm;
	if( InDrawing ) {
		ApplyBlendMode();
	}
}
//----------------------------------------------------------------------
tjs_uint tTJSNI_Canvas::GetWidth() const {
	return SurfaceWidth;
}
//----------------------------------------------------------------------
tjs_uint tTJSNI_Canvas::GetHeight() const {
	return SurfaceHeight;
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetEnableClipRect( bool b ) {
	if( InDrawing ) {
		if( EnableClipRect != b ) {
			EnableClipRect = b;
			if( b ) {
				ApplyClipRect();
			} else {
				DisableClipRect();
			}
		}
	} else {
		EnableClipRect = b;
	}
}
//----------------------------------------------------------------------
void tTJSNI_Canvas::SetEnableCulling( bool b ) {
	if( InDrawing ) {
		if( EnableCulling != b ) {
			EnableCulling = b;
			SetCulling( b );
		}
	} else {
		EnableCulling = b;
	}
}
//----------------------------------------------------------------------
/**
 * テクスチャとして使用できるTJS2クラスインスタンス群から、テクスチャインターフェイスを取得する。
 * テクスチャとして使用できるクラスを問わず、テクスチャ描画するための関数
 */
const iTVPTextureInfoIntrface* TVPGetTextureInfo( const tTJSVariant *param ) {
	const tTJSNI_Texture* texture = (const tTJSNI_Texture*)TJSGetNativeInstance( tTJSNC_Texture::ClassID, param );
	if( texture ) return texture;

	const tTJSNI_Offscreen* offscreen = (const tTJSNI_Offscreen*)TJSGetNativeInstance( tTJSNC_Offscreen::ClassID, param );
	if( offscreen ) return offscreen;

	return nullptr;
}
//----------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTJSNC_Canvas : TJS Canvas class
//---------------------------------------------------------------------------
tjs_uint32 tTJSNC_Canvas::ClassID = -1;
tTJSNC_Canvas::tTJSNC_Canvas() : tTJSNativeClass(TJS_W("Canvas"))
{
	// registration of native members

	TJS_BEGIN_NATIVE_MEMBERS(Canvas) // constructor
	TJS_DECL_EMPTY_FINALIZE_METHOD
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_CONSTRUCTOR_DECL(/*var.name*/_this, /*var.type*/tTJSNI_Canvas, /*TJS class name*/Canvas)
{
	return TJS_S_OK;
}
TJS_END_NATIVE_CONSTRUCTOR_DECL(/*TJS class name*/Canvas)
//----------------------------------------------------------------------

//-- methods

//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/draw)
{
	// Canvasでの一連の描画処理を呼び出す
	// OGLDrawDevice.onDraw 以外からの呼び出し処理用
	// canvas.draw(target, action, *)

	// 以下の形で一連の描画処理を呼び出す
	// actionが空文字 target(canvas, *)
	// actionが文字列 target.action(canvas, *)
	
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	if(numparams < 1) return TJS_E_BADPARAMCOUNT;

	tTJSVariantClosure ActionOwner = param[0]->AsObjectClosure();
	ttstr ActionName;
	if(numparams >= 2 && param[1]->Type() != tvtVoid)
		ActionName = *param[1]; // action function to be called

	if(ActionOwner.Object)
	{
		// 第一引数:canvas
		tTJSVariant canvas(objthis, objthis);
		std::vector<tTJSVariant *> pparams;
		pparams.push_back(&canvas);
		// 残りの引数を追加
		for (int i=2;i<numparams;i++) {
			pparams.push_back(param[i]);
		}

		_this->BeginDrawing();
		ActionOwner.FuncCall(0, 
			ActionName.IsEmpty() ? NULL :ActionName.c_str(),
			ActionName.IsEmpty() ? NULL :ActionName.GetHint(),
			result, pparams.size(), &pparams[0], NULL);
		_this->EndDrawing();
	}
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/draw)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/clear)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	// パラメータ未指定時はproperty::clearColorが使われる
	tjs_uint32 color;
	if( numparams > 0 ) {
		color = static_cast<tjs_uint32>((tjs_int64)*param[0]);
	} else {
		color = _this->GetClearColor();
	}
	_this->Clear( color );

	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/clear)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/capture)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	if(numparams < 1) return TJS_E_BADPARAMCOUNT;

	int x = numparams > 1 ? (tjs_int)*param[1] : 0;
	int y = numparams > 2 ? (tjs_int)*param[2] : 0;
	int w = numparams > 3 ? (tjs_int)*param[3] : 0;
	int h = numparams > 4 ? (tjs_int)*param[4] : 0;

	const iTVPTextureInfoIntrface* texture = TVPGetTextureInfo( param[0] );
	if( texture ) {
		_this->Capture( texture, x, y, w, h );
	} else {
		tTJSNI_Bitmap* bmp = (tTJSNI_Bitmap*)TJSGetNativeInstance( tTJSNC_Bitmap::ClassID, param[0] );
		if( !bmp ) return TJS_E_INVALIDPARAM;
		_this->Capture( bmp, x, y, w, h );
	}

	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/capture)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/fill)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	if( numparams < 2 ) return TJS_E_BADPARAMCOUNT;

	tjs_int width = *param[0];
	tjs_int height = *param[1];

	tjs_uint32 color = 0xffffffff;

	tTJSNI_ShaderProgram* shader = nullptr;
	if( numparams >= 4 ) {
		shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[3] );
	}

	if( numparams >= 3 ) {
		tTJSVariantType vt = param[2]->Type();
		if( vt == tvtInteger ) {
			color = (tjs_uint32)(tjs_int64)*param[2];
		} else if( vt == tvtObject ) {
			tTJSVariantClosure clo = param[2]->AsObjectClosureNoAddRef();
			tjs_int count = TJSGetArrayElementCount( clo.Object );
			tjs_uint32 colors[4];
			if( count >= 4 ) {
				tTJSVariant tmp;
				for( tjs_int i = 0; i < 4; i++ ) {
					if( TJS_FAILED( clo.Object->PropGetByNum( TJS_MEMBERMUSTEXIST, i, &tmp, clo.ObjThis ) ) )
						TVPThrowExceptionMessage(TVPInsufficientNumberOfArrays );
					colors[i] = (tjs_uint32)(tjs_int64)tmp;
				}
				_this->Fill( width, height, colors, shader );
				return TJS_S_OK;
			}
		}
	}
	tjs_uint32 colors[4] = { color,color,color,color };
	_this->Fill( width, height, colors, shader );

	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/fill)
//----------------------------------------------------------------------
#if 0
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/drawMesh2D)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	if( numparams < 2 ) return TJS_E_BADPARAMCOUNT;

	tTJSNI_Texture* texture = nullptr;
	tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();
	if( clo.Object ) {
		if(TJS_FAILED(clo.Object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNI_Texture::ClassID, (iTJSNativeInstance**)&texture)))
			return TJS_E_INVALIDPARAM;
	}
	if(!texture) TVPThrowExceptionMessage(TVPParameterRequireClassInstance, TJS_W("Texture"));

	// Mesh にしてしまうと3Dやる時に被るよな……
	// TODO もうちょっと名前考える
	tTJSNI_Mesh* mesh = nullptr;
	tTJSVariantClosure clo = param[1]->AsObjectClosureNoAddRef();
	if( clo.Object ) {
		if(TJS_FAILED(clo.Object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNI_Mesh::ClassID, (iTJSNativeInstance**)&mesh)))
			return TJS_E_INVALIDPARAM;
	}
	if(!mesh) TVPThrowExceptionMessage(TVPParameterRequireClassInstance, TJS_W("Mesh"));

	_this->DrawMesh( texture, mesh );

	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/drawMesh2D)
#endif
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/drawTexture )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	if( numparams < 1 ) return TJS_E_BADPARAMCOUNT;

	if( numparams == 1 ) {
		const iTVPTextureInfoIntrface* texture = TVPGetTextureInfo( param[0] );
		if( !texture ) return TJS_E_INVALIDPARAM;
		_this->DrawTexture( texture );
	} else if( numparams == 2 ) {
		const iTVPTextureInfoIntrface* texture = TVPGetTextureInfo( param[0] );
		if( !texture ) return TJS_E_INVALIDPARAM;
		tTJSNI_ShaderProgram* shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[1] );
		if( !shader ) return TJS_E_INVALIDPARAM;
		_this->DrawTexture( texture, shader );
	} else if( numparams == 3 ) {
		const iTVPTextureInfoIntrface* texture0 = TVPGetTextureInfo( param[0] );
		if( !texture0 ) return TJS_E_INVALIDPARAM;
		const iTVPTextureInfoIntrface* texture1 = TVPGetTextureInfo( param[1] );
		if( !texture1 ) return TJS_E_INVALIDPARAM;
		tTJSNI_ShaderProgram* shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[2] );
		if( !shader ) return TJS_E_INVALIDPARAM;
		_this->DrawTexture( texture0, texture1, shader );
	} else if( numparams == 4 ) {
		const iTVPTextureInfoIntrface* texture0 = TVPGetTextureInfo( param[0] );
		if( !texture0 ) return TJS_E_INVALIDPARAM;
		const iTVPTextureInfoIntrface* texture1 = TVPGetTextureInfo( param[1] );
		if( !texture1 ) return TJS_E_INVALIDPARAM;
		const iTVPTextureInfoIntrface* texture2 = TVPGetTextureInfo( param[2] );
		if( !texture2 ) return TJS_E_INVALIDPARAM;
		tTJSNI_ShaderProgram* shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[3] );
		if( !shader ) return TJS_E_INVALIDPARAM;
		_this->DrawTexture( texture0, texture1, texture2, shader );
	} else {
		return TJS_E_BADPARAMCOUNT;
	}
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/drawTexture)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/drawTransition )
{
	// drawTransition(front, back, phase [, rule [, vague=64]])
	//   front/back : Texture / Offscreen (表 / 裏)
	//   phase      : 進行度 0.0-1.0 (0=表のみ → 1=裏のみ)
	//   rule       : ユニバーサルトランジションの rule 画像 (tcfAlpha テクスチャ)。
	//                省略 / null でクロスフェード。
	//   vague      : 境界ぼかし幅 (rule 値スケール 0-255、 既定 64)
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	if( numparams < 3 ) return TJS_E_BADPARAMCOUNT;

	const iTVPTextureInfoIntrface* front = TVPGetTextureInfo( param[0] );
	if( !front ) return TJS_E_INVALIDPARAM;
	const iTVPTextureInfoIntrface* back = TVPGetTextureInfo( param[1] );
	if( !back ) return TJS_E_INVALIDPARAM;
	tjs_real phase = (tjs_real)*param[2];

	const iTVPTextureInfoIntrface* rule = nullptr;
	if( numparams >= 4 && param[3]->Type() == tvtObject && param[3]->AsObjectNoAddRef() ) {
		rule = TVPGetTextureInfo( param[3] );
		if( !rule ) return TJS_E_INVALIDPARAM;
	}
	tjs_int vague = 64;
	if( numparams >= 5 && param[4]->Type() != tvtVoid ) vague = (tjs_int)*param[4];

	_this->DrawTransition( front, back, phase, rule, vague );
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/drawTransition)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/drawTextureAtlas )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	if( numparams < 2 ) return TJS_E_BADPARAMCOUNT;

	const tTJSNI_Rect* rect = (tTJSNI_Rect*)TJSGetNativeInstance( tTJSNC_Rect::ClassID, param[0] );
	if( !rect ) return TJS_E_INVALIDPARAM;
	const iTVPTextureInfoIntrface* texture = TVPGetTextureInfo( param[1] );
	if( !texture ) return TJS_E_INVALIDPARAM;
	tTJSNI_ShaderProgram* shader = nullptr;
	if( numparams >= 3 ) {
		// 旧コードでは内側で tTJSNI_ShaderProgram* shader を再宣言していて
		// 外側 shader が常に nullptr のままユーザ指定が無視されていた。
		shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[2] );
		if( !shader ) return TJS_E_INVALIDPARAM;
	}
	_this->DrawTextureAtlas( rect, texture, shader );

	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/drawTextureAtlas)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/drawText)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	if( numparams < 5 ) return TJS_E_BADPARAMCOUNT;

	tTJSNI_Font* font = nullptr;
	tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();
	if( clo.Object ) {
		if(TJS_FAILED(clo.Object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Font::ClassID, (iTJSNativeInstance**)&font)))
			return TJS_E_INVALIDPARAM;
	}
	if(!font) TVPThrowExceptionMessage(TVPParameterRequireClassInstance, TJS_W("Font"));

	tjs_int x = *param[1];
	tjs_int y = *param[2];
	ttstr text = *param[3];
	tjs_uint32 color = (tjs_uint32)(tjs_int64)*param[4];
	_this->DrawText( font, x, y, text, color );

	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/drawText)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/drawMesh)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	if( numparams < 2 ) return TJS_E_BADPARAMCOUNT;

	tTJSNI_ShaderProgram* shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[0] );
	if( !shader ) return TJS_E_INVALIDPARAM;

	if( param[1]->Type() == tvtObject ) {
		if( numparams < 3 ) return TJS_E_BADPARAMCOUNT;

		tTJSNI_VertexBinder* index = (tTJSNI_VertexBinder*)TJSGetNativeInstance( tTJSNC_VertexBinder::ClassID, param[1] );
		if( !index ) return TJS_E_INVALIDPARAM;

		tjs_int count = *param[2];
		tjs_int type = (tjs_int)GL_TRIANGLES;
		if( numparams >= 4 ) type = *param[3];
		_this->DrawMesh( shader, type, index, count );
	} else {
		tjs_int count = *param[1];
		tjs_int type = (tjs_int)GL_TRIANGLES;
		if( numparams >= 3 ) type = *param[2];
		tjs_int offset = 0;
		if( numparams >= 4 ) offset = *param[3];
		_this->DrawMesh( shader, type, offset, count );
	}
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/drawMesh)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/draw9Patch )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	if( numparams < 3 ) return TJS_E_BADPARAMCOUNT;

	tTJSNI_Texture* texture = (tTJSNI_Texture*)TJSGetNativeInstance( tTJSNC_Texture::ClassID, param[0] );
	if( !texture ) return TJS_E_INVALIDPARAM;

	tTJSNI_ShaderProgram* shader = nullptr;
	if( numparams >= 4 ) {
		shader = (tTJSNI_ShaderProgram*)TJSGetNativeInstance( tTJSNC_ShaderProgram::ClassID, param[3] );
		if( !shader ) return TJS_E_INVALIDPARAM;
	}
	tjs_int width = *param[1];
	tjs_int height = *param[2];
	tTVPRect margin;
	_this->Draw9PatchTexture( texture, width, height, margin, shader );
	if( result ) {
		iTJSDispatch2 *ret = TVPCreateRectObject( margin.left, margin.top, margin.right, margin.bottom );
		*result = tTJSVariant( ret, ret );
		ret->Release();
	}
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/draw9Patch )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/flush )
{
	// TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	// 実質staticメソッド
	glFlush();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/flush )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/save )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	_this->Save();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/save )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/restore )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	_this->Restore();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/restore )
//----------------------------------------------------------------------
// beginEffect()
//   以降の描画を中間バッファ (透明クリア済み) へ捕捉する。ネスト可。
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/beginEffect )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	_this->BeginEffect();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/beginEffect )
//----------------------------------------------------------------------
// endEffect(commands, opacity=255)
//   直前の beginEffect() 以降の描画内容へ commands (加工コマンド配列、
//   gles プラグイン互換) を適用し、現在の blendMode で合成する。
//   commands 省略時は素通し合成。opacity (0〜255) は合成時の不透明度 (gles プラグイン互換)。
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/endEffect )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	tTJSVariant commands;
	if( numparams >= 1 ) commands = *param[0];
	tjs_int opacity = ( numparams >= 2 && param[1]->Type() != tvtVoid ) ? (tjs_int)*param[1] : 255;
	_this->EndEffect( commands, opacity );
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/endEffect )
//----------------------------------------------------------------------
// beginMaskClip()
//   以降の描画を中間バッファへ捕捉する (beginEffect と同じ)。
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/beginMaskClip )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	_this->BeginMaskClip();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/beginMaskClip )
//----------------------------------------------------------------------
// endMaskClip(mask, x, y)
//   捕捉内容へ mask (Texture/Offscreen) の α を乗算して合成する。
//   mask に void を渡すと素通し合成。x, y はマスク配置位置 (既定 0)。
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/endMaskClip )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	const iTVPTextureInfoIntrface* mask = nullptr;
	if( numparams >= 1 && param[0]->Type() == tvtObject ) {
		mask = TVPGetTextureInfo( param[0] );
		if( !mask ) return TJS_E_INVALIDPARAM;
	}
	float x = ( numparams >= 2 ) ? (float)(tjs_real)*param[1] : 0.0f;
	float y = ( numparams >= 3 ) ? (float)(tjs_real)*param[2] : 0.0f;
	_this->EndMaskClip( mask, x, y );
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/endMaskClip )
//----------------------------------------------------------------------
// beginStencilClip(mask, x, y, threshold)
//   mask の α が threshold (1..255) 以上の領域をステンシルへ書き込み、
//   以降の描画をその領域内に切り抜く。endStencilClip() で解除。
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/beginStencilClip )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	if( numparams < 1 ) return TJS_E_BADPARAMCOUNT;
	const iTVPTextureInfoIntrface* mask = TVPGetTextureInfo( param[0] );
	if( !mask ) return TJS_E_INVALIDPARAM;
	float x = ( numparams >= 2 ) ? (float)(tjs_real)*param[1] : 0.0f;
	float y = ( numparams >= 3 ) ? (float)(tjs_real)*param[2] : 0.0f;
	tjs_int threshold = ( numparams >= 4 ) ? (tjs_int)*param[3] : 1;
	_this->BeginStencilClip( mask, x, y, threshold );
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/beginStencilClip )
//----------------------------------------------------------------------
// endStencilClip()
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/endStencilClip )
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	_this->EndStencilClip();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/endStencilClip )
//----------------------------------------------------------------------


//----------------------------------------------------------------------

//-- properties

//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(clearColor)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = (tjs_int64)_this->GetClearColor();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		_this->SetClearColor( static_cast<tjs_uint32>((tjs_int64)*param) );
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(clearColor)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL( renderTarget )
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = _this->GetRenderTargetObject();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		if( param->Type() == tvtObject  ) {
			_this->SetRenderTargetObject( *param );
		} else {
			_this->SetRenderTargetObject( tTJSVariant() );
		}
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL( renderTarget )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(clipRect)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = _this->GetClipRectObject();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		_this->SetClipRectObject( *param );
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(clipRect)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(blendMode)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = (tjs_int)_this->GetBlendMode();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		_this->SetBlendMode( (tTVPBlendMode)(tjs_int)*param );
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(blendMode)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(matrix)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = _this->GetMatrix32Object();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
	_this->SetMatrix32Object( *param );
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(matrix)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL( defaultShader )
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
		*result = _this->GetDefaultShader();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
		_this->SetDefaultShader( *param );
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL( defaultShader )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL( defaultFillShader )
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	*result = _this->GetDefaultFillShader();
	return TJS_S_OK;
	}
		TJS_END_NATIVE_PROP_GETTER

		TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
	_this->SetDefaultFillShader( *param );
	return TJS_S_OK;
	}
		TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL( defaultFillShader )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(width)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = (tjs_int64)_this->GetWidth();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(width)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(height)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas);
		*result = (tjs_int64)_this->GetHeight();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(height)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL( enableClipRect )
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
		*result = _this->GetEnableClipRect() ? (tjs_int)1 : (tjs_int)0;
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
		_this->SetEnableClipRect( ((tjs_int)*param) == 0 ? false : true );
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL( enableClipRect )
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL( enableCulling) {
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
		*result = _this->GetEnableCulling() ? (tjs_int)1 : (tjs_int)0;
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_BEGIN_NATIVE_PROP_SETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_Canvas );
		_this->SetEnableCulling( ( (tjs_int)*param ) == 0 ? false : true );
		return TJS_S_OK;
	}
		TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL( enableCulling )
//----------------------------------------------------------------------

	TJS_END_NATIVE_MEMBERS
}

//---------------------------------------------------------------------------
tTJSNativeClass * TVPCreateNativeClass_Canvas()
{
	tTJSNativeClass *cls = new tTJSNC_Canvas();
	return cls;
}
//---------------------------------------------------------------------------
