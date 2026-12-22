
#define NOMINMAX
#include "tjsCommHead.h"
#include "DrawDevice.h"
#include "OGLDrawDevice.h"
#include "LayerIntf.h"
#include "MsgImpl.h"
#include "SysInitIntf.h"
#include "WindowIntf.h"
#include "LogIntf.h"
#include "ThreadIntf.h"
#include "ComplexRect.h"
#include "OGLSurfaceRect.h"
#include "GLFrameBufferObject.h"
#include "EventIntf.h"
#include "DebugIntf.h"   // TVPAddImportantLog
#include "ScriptMgnIntf.h"   // TVPScriptExceptionShownCount
#include "WindowImpl.h"

// フォーム参照用
#ifdef __WINVER__
#include "WindowFormUnit.h"
#else
#include "WindowForm.h"
#endif


#include "BitmapInfomation.h"

#include "TextureIntf.h"
#include "Matrix32Intf.h"
#include "CanvasIntf.h"
#include <algorithm>

#include "Application.h"
#include "OpenGLContext.h"
#include "MemoryOverlayGL.h"
#include "PadOverlayGL.h"

#ifdef KRKRZ_HAS_ELEMENTS
#include "elements/ElementsDialogManager.h"
#include "OGLDialogRenderer.h"
#include <memory>
#endif
#ifdef KRKRZ_USE_REPL
#include "ScreenCapture.h"
#include <vector>
#endif

//---------------------------------------------------------------------------
tTVPOGLDrawDevice::tTVPOGLDrawDevice(iTJSDispatch2 *self)
 : SurfaceWidth(0)
 , SurfaceHeight(0)
 , CanvasInstance(nullptr)
 , Owner(nullptr)
 , Self(self)
 , TextureInstance(nullptr)
 , MatrixInstance(nullptr)
 , GLContext(nullptr)
 , InitGLESContext(nullptr)
 , DoCreateCanvas(false)
#ifndef __WINVER__
 , VideoPresenter(nullptr)
#endif

 {
	if (Self) Self->AddRef();

#ifdef __GENERIC__
	// overlay 動画 presenter factory を登録 (VideoOverlay が pull 経路で使う)。冪等。
	// WINVER-OGL は GL 動画 presenter 非対応 (D3D11/子ウィンドウ fallback)。
	TVPRegisterGLVideoOverlayPresenterFactory();
#endif

    // 描画位置指定・いったん全画面
    _position[0] = -1.0f; // left top
    _position[1] =  1.0f;
    _position[2] = -1.0f; // left bottom
    _position[3] = -1.0f;
    _position[4] =  1.0f; // right top
    _position[5] =  1.0f;
    _position[6] =  1.0f; // right bottom
    _position[7] = -1.0f;

	// TextureClass
	TextureClass = TVPCreateNativeClass_Texture();

	// Matrix
	{
		tTJSNativeClass *MatrixClass = TVPCreateNativeClass_Matrix32();
		iTJSDispatch2 * newobj = NULL;
		try
		{
			if( TJS_FAILED( MatrixClass->CreateNew( 0, nullptr, nullptr, &newobj, 0, nullptr, MatrixClass ) ) )
				TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_Matrix32::Construct" ) );
			MatrixObject = tTJSVariant( newobj, newobj );
		} catch( ... )
		{
			if( newobj ) newobj->Release();
			throw;
		}
		if( newobj ) newobj->Release();

		// extract interface
		if (MatrixObject.Type() == tvtObject) {
			tTJSVariantClosure clo = MatrixObject.AsObjectClosureNoAddRef();
			if( clo.Object ) {
				if(TJS_FAILED(clo.Object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Matrix32::ClassID, (iTJSNativeInstance**)&MatrixInstance)))
				{
					MatrixInstance = nullptr;
					TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("matrix"));
				}
			}
		}
		MatrixClass->Release();
	}
	// 動画の配置矩形は presenter (GLVideoPresenter.cpp) が毎フレーム算出するので
	// device 側の _video_position は廃止。
}

//---------------------------------------------------------------------------
tTVPOGLDrawDevice::~tTVPOGLDrawDevice()
{
}

//---------------------------------------------------------------------------
void tTVPOGLDrawDevice::CreateCanvas()
{
	// Canvas 描画システムで初期化する
	iTJSDispatch2 * cls = NULL;
	iTJSDispatch2 * newobj = NULL;
	try
	{
		cls = new tTJSNC_Canvas();
		// Windowクラスをパラメータに渡す(保持はせずWindowハンドルを得るだけ、AndroidではSurfaceハンドル)
		tTJSVariant param[1] = { Owner };
		tTJSVariant *pparam[1] = { param };
		if( TJS_FAILED( cls->CreateNew( 0, nullptr, nullptr, &newobj, 1, pparam, cls ) ) )
			TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_Canvas::Construct" ) );
		SetCanvasObject( tTJSVariant( newobj, newobj ) );
	} catch( ... )
	{
		if( cls ) cls->Release();
		if( newobj ) newobj->Release();
		throw;
	}
	if( cls ) cls->Release();
	if( newobj ) newobj->Release();

	Window->RequestUpdate();
}

void tTVPOGLDrawDevice::DestroyCanvas()
{
	SetCanvasObject(tTJSVariant());
}

void tTVPOGLDrawDevice::RequestCreateCanvas()
{
	if (!GLContext) {
		DoCreateCanvas = true;
		return;
	}
	if (!CanvasInstance) {
		CreateCanvas();
	}
}

//---------------------------------------------------------------------------
void tTVPOGLDrawDevice::SetCanvasObject(const tTJSVariant & val)
{
	if( CanvasObject.Type() == tvtObject )
		CanvasObject.AsObjectClosureNoAddRef().Invalidate(0, nullptr, nullptr, CanvasObject.AsObjectNoAddRef());

	CanvasObject = val;
	CanvasInstance = nullptr;

	// extract interface
	if(CanvasObject.Type() == tvtObject)
	{
		tTJSVariantClosure clo = CanvasObject.AsObjectClosureNoAddRef();
		if( clo.Object ) {
			if(TJS_FAILED(clo.Object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Canvas::ClassID, (iTJSNativeInstance**)&CanvasInstance)))
			{
				CanvasInstance = nullptr;
				TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("canvas"));
			}
		}
	}
}


//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::Show()
{
	if (!GLContext) return;

	GLContext->MakeCurrent();

	InitPosition();

#ifndef __WINVER__
	if (ShowVideo()) {
	} else
#endif

	if (!CanvasInstance) {

        // ビューポート余白の背景色でクリア。
        tjs_uint32 bg = GetViewportBgColor();
        glClearColor(((bg >> 16) & 0xff) / 255.0f, ((bg >> 8) & 0xff) / 255.0f,
                     (bg & 0xff) / 255.0f, ((bg >> 24) & 0xff) / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        // 壁紙があれば余白として描画 (ゲーム描画より前)。
        TVPDrawGLViewportWallpaper(TextureDrawer, mWallpaperCache, *this,
            SurfaceWidth, SurfaceHeight);

		if (TextureInstance) {
			TextureDrawer.DrawTexture(TextureInstance->GetTexture(), SurfaceWidth, SurfaceHeight, _position,
				TextureInstance->GetWidth(),
				TextureInstance->GetHeight());
		}

	} else if (CanvasInstance) {
		// Canvas の座標系は論理サーフェス (inner)。 実フレームバッファと大きさが違えば
		// inner の大きさの FBO に描かせ、 最後に実フレームバッファへ拡大して貼る。
		int logW = NIWindow ? (int)NIWindow->GetInnerWidth() : SurfaceWidth;
		int logH = NIWindow ? (int)NIWindow->GetInnerHeight() : SurfaceHeight;
		const bool scaled = logW > 0 && logH > 0 && (logW != SurfaceWidth || logH != SurfaceHeight);
		GLint screenFbo = 0;
		if (scaled) {
			glGetIntegerv(GL_FRAMEBUFFER_BINDING, &screenFbo);
			if (!CanvasScaleFBO || (int)CanvasScaleFBO->width() != logW || (int)CanvasScaleFBO->height() != logH) {
				CanvasScaleFBO.reset(new GLFrameBufferObject());
				if (!CanvasScaleFBO->create(logW, logH, false)) CanvasScaleFBO.reset();
			}
		} else if (CanvasScaleFBO) {
			CanvasScaleFBO.reset();
		}
		const bool useFbo = scaled && CanvasScaleFBO;
		if (useFbo) {
			CanvasScaleFBO->bindFramebuffer();   // Canvas はこれを «画面» として扱う
			CanvasInstance->SetSurfaceSize(logW, logH);
		} else {
			CanvasInstance->SetSurfaceSize(SurfaceWidth, SurfaceHeight);
		}
		CanvasInstance->BeginDrawing();
		try {
			// onDraw ハンドラが毎フレーム例外を投げ続けるのを防ぐガード。
			// TVPPostEvent(IMMEDIATE) は例外を内部で表示して飲み込むため、
			// TVPScriptExceptionShownCount の前後差分でハンドラの失敗を検知
			// する。連続例外が上限 (-eventexceptionlimit) に達したら発火を
			// 停止する (画面クリア等の描画サイクル自体は継続、
			// drawDevice.resumeOnDraw() で再開)。
			if( Self && !OnDrawDisabled )
			{
				static ttstr eventname( TJS_W( "onDraw" ) );
				tjs_uint64 shown = TVPScriptExceptionShownCount;
				TVPPostEvent( Self, Self, eventname, 0, TVP_EPT_IMMEDIATE, 0, nullptr );
				if( TVPScriptExceptionShownCount != shown ) {
					if( OnDrawExceptionGuard.OnException() ) {
						OnDrawDisabled = true;
						TVPAddImportantLog( TJS_W("OGLDrawDevice: onDraw suspended after repeated exceptions. Call drawDevice.resumeOnDraw() to resume.") );
					}
				} else {
					OnDrawExceptionGuard.OnSuccess();
				}
			}
		} catch( ... ) {
			CanvasInstance->EndDrawing();
			if (useFbo) PresentCanvasScaled(screenFbo, logW, logH);
			GLContext->Swap();
			throw;
		}
		CanvasInstance->EndDrawing();
		if (useFbo) PresentCanvasScaled(screenFbo, logW, logH);
	}

#ifndef __WINVER__
	// 再生矩形が指定された動画はゲーム画面 (レイヤ / Canvas) の上へ重ねる
	// (画面を覆う動画は ShowVideo 側)
	RenderPartialVideo();
#endif

	// Layer 合成完了直後・Swap 直前に Elements ダイアログをオーバーレイ
	PresentDialogOverlay();

	// 静止画のスクリーンカバーを撮る描画 (CaptureScreenCoverSnapshot) はここまで。
	// 覆いもデバッグ用の表示も描かず、Swap もしない
	if (SnapshotPass) {
		SnapshotOK = ScreenCoverGL.CaptureSnapshot(SurfaceWidth, SurfaceHeight);
		return;
	}

	// スクリーンカバー (Window.screenCover)。Elements の overlay より手前、
	// デバッグ用の表示より奥 (common/visual/ScreenCover.h)
	ScreenCoverGL.Render(Window, SurfaceWidth, SurfaceHeight);

	// memoverlay 描画 (OFF 時は即 return、SDL_Renderer 不要)。SDLOGLDrawDevice
	// と共通の OGL 直接版 (common/visual/opengl/MemoryOverlayGL.h)。
	TVPRenderMemoryOverlayGL();
	TVPRenderPadOverlayGL();

#ifdef KRKRZ_USE_REPL
	// エージェント駆動: 保留中の画面キャプチャを Swap 直前に読み戻して保存。
	// (ScreenCapture は KRKRZ_REPL=ON の SDL ビルドのみリンクされる)
	if (TVPHasPendingScreenCapture()) {
		tTVPScreenCaptureReq req;
		if (TVPTakeScreenCaptureRequest(req)) {
			int fw = SurfaceWidth, fh = SurfaceHeight;
			if (fw > 0 && fh > 0) {
				std::vector<unsigned char> buf((size_t)fw * fh * 4);
				glReadPixels(0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
				TVPSaveGLReadback(req, buf.data(), fw, fh);
			} else {
				TVPSetScreenCaptureResult(req.path, 0, 0, false);
			}
		}
	}
#endif

	GLContext->Swap();
}

//---------------------------------------------------------------------------
// 静止画のスクリーンカバー: Show() を「覆いの手前まで」描かせ、フレームバッファを写す
bool tTVPOGLDrawDevice::CaptureScreenCoverSnapshot()
{
	if (!GLContext) return false;
	SnapshotPass = true;
	SnapshotOK = false;
	try {
		Show();
	} catch (...) {
		SnapshotPass = false;
		throw;
	}
	SnapshotPass = false;
	return SnapshotOK;
}
//---------------------------------------------------------------------------
void tTVPOGLDrawDevice::DestroyTexture() 
{
	// invalidate Texture object
	if (TextureObject.Type() == tvtObject) {
		TextureObject.AsObjectClosureNoAddRef().Invalidate(0, nullptr, nullptr, TextureObject.AsObjectNoAddRef());
	}
	TextureObject.Clear();
	TextureInstance = nullptr;
}

//------------------------------------------------------g---------------------
void tTVPOGLDrawDevice::CreateTexture() {

	if (!TextureInstance && TextureClass) {
		tjs_int w, h;
		GetSrcSize( w, h );
		if (w > 0 && h > 0) {

			iTJSDispatch2 * newobj = NULL;
			try
			{
				tTJSVariant param_w = w;
				tTJSVariant param_h = h;
				tTJSVariant *pparam[2] = { &param_w,  &param_h };
				if( TJS_FAILED( TextureClass->CreateNew( 0, nullptr, nullptr, &newobj, 2, pparam, TextureClass ) ) )
					TVPThrowExceptionMessage( TVPInternalError, TJS_W( "tTJSNI_Texture::Construct" ) );
				TextureObject = tTJSVariant( newobj, newobj );
			} catch( ... )
			{
				if( newobj ) newobj->Release();
				throw;
			}
			if( newobj ) newobj->Release();

			// extract interface
			if (TextureObject.Type() == tvtObject) {
				tTJSVariantClosure clo = TextureObject.AsObjectClosureNoAddRef();
				if( clo.Object ) {
					if(TJS_FAILED(clo.Object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Texture::ClassID, (iTJSNativeInstance**)&TextureInstance)))
					{
						TextureInstance = nullptr;
						TVPThrowExceptionMessage(TVPCannotRetriveInstance, TJS_W("texture"));
					}
				}
			}

			mTextureUpdateRect.Resize(w, h);
			RequestInvalidation(tTVPRect(0, 0, DestRect.get_width(), DestRect.get_height()));
		}
	}
}

void 
tTVPOGLDrawDevice::UpdateTexture(int x, int y, int w, int h, std::function<void(char *dest, int pitch)> updator)
{
	if (TextureInstance) {
		TextureInstance->UpdateTexture(x, y, w, h, updator);
	}
}

//---------------------------------------------------------------------------
//---------------------------------------------------------------------------
// DestRect はウィンドウの inner サイズ (論理サーフェス) 座標で来るが、 GL 側は
// 実フレームバッファ基準で描く。 食い違う環境 (一部の家庭用機等) では実サイズへ換算する。
//---------------------------------------------------------------------------
// Canvas を描いた FBO (論理サーフェスの大きさ) を、 実フレームバッファへ縦横同率・
// 中央寄せで拡大して貼る (余白はビューポート背景色)。
void tTVPOGLDrawDevice::PresentCanvasScaled(GLint screenFbo, int logW, int logH)
{
	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)screenFbo);
	glViewport(0, 0, SurfaceWidth, SurfaceHeight);
	tjs_uint32 bg = GetViewportBgColor();
	glClearColor(((bg >> 16) & 0xff) / 255.0f, ((bg >> 8) & 0xff) / 255.0f,
	             (bg & 0xff) / 255.0f, ((bg >> 24) & 0xff) / 255.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	tTVPRect dr = TVPScaleRectToSurface(tTVPRect(0, 0, logW, logH), logW, logH,
	                                    SurfaceWidth, SurfaceHeight);
	const float w2 = SurfaceWidth / 2.0f, h2 = SurfaceHeight / 2.0f;
	const float left = (dr.left - w2) / w2, right = (dr.right - w2) / w2;
	const float top = (dr.top - h2) / h2, bottom = (dr.bottom - h2) / h2;
	float pos[8] = { left, -bottom, left, -top, right, -bottom, right, -top };
	TextureDrawer.DrawTextureId(CanvasScaleFBO->textureId(), SurfaceWidth, SurfaceHeight, pos, true);
}

//---------------------------------------------------------------------------
tTVPRect tTVPOGLDrawDevice::ToPhysicalRect(const tTVPRect &r, int physW, int physH) const
{
	if (!NIWindow) return r;
#ifdef __WINVER__
	// WINVER の DestRect はクライアントの実ピクセル座標 (-dpiscaling=yes でスクリプト向けの
	// inner が仮想ピクセルになっても変わらない)
	return TVPScaleRectToSurface(r, NIWindow->GetClientPixelWidth(),
	                             NIWindow->GetClientPixelHeight(), physW, physH);
#else
	return TVPScaleRectToSurface(r, NIWindow->GetInnerWidth(),
	                             NIWindow->GetInnerHeight(), physW, physH);
#endif
}

//---------------------------------------------------------------------------
void tTVPOGLDrawDevice::InitPosition() 
{
	int w, h;
	GLContext->GetSurfaceSize(&w, &h);

	if (SurfaceWidth != w || SurfaceHeight != h) {

		// 描画位置指定 destRect の領域 (実フレームバッファ座標へ換算して NDC 化)
		tTVPRect dr = ToPhysicalRect(DestRect, w, h);
		int w2 = w/2;
		int h2 = h/2;
		float left    = (float)(dr.left   - w2) / w2;
		float bottom  = (float)(dr.bottom - h2) / h2;
		float right   = (float)(dr.right  - w2) / w2;
		float top     = (float)(dr.top    - h2) / h2;

		TVPLOG_VERBOSE("drawdevice destrect: {},{},{},{}", DestRect.left, DestRect.top, DestRect.right, DestRect.bottom);
		TVPLOG_VERBOSE("drawdevice dest: {},{},{},{}", left, top, right, bottom);

		_position[0] = left; // left top
		_position[1] = -bottom;
		_position[2] = left; // left bottom
		_position[3] = -top;
		_position[4] = right; // right top
		_position[5] = -bottom;
		_position[6] = right; // right bottom
		_position[7] = -top;

		SurfaceWidth = w;
		SurfaceHeight = h;

		InitMatrix();
	}
}

void tTVPOGLDrawDevice::InitMatrix()
{
	if (MatrixInstance && TextureInstance) {
		// Canvas の座標系も実フレームバッファ基準なので換算して使う
		tTVPRect dr = ToPhysicalRect(DestRect, SurfaceWidth, SurfaceHeight);
		tjs_real sx = (tjs_real)dr.get_width() / TextureInstance->GetWidth();
		tjs_real sy = (tjs_real)dr.get_height() / TextureInstance->GetHeight();
		MatrixInstance->SetIdentity();
		MatrixInstance->SetTranslate(dr.left, dr.top);
		MatrixInstance->SetScale(sx, sy);
	}
}

void tTVPOGLDrawDevice::InitUV() 
{
	if (TextureInstance) {
		InitMatrix();
	}
}

void tTVPOGLDrawDevice::InitContext(void *nativeWindow)
{
	GLContext = iTVPGLContext::GetContext(nativeWindow);

	if (DoCreateCanvas) {
		CreateCanvas();
	}
	CreateTexture();
	InitUV();
	TextureDrawer.Init();

#ifdef KRKRZ_HAS_ELEMENTS
	// GL context 生存中だけ存在する dialog renderer を DrawDevice 自身が所有し、
	// iTVPDialogRendererHost (this) として manager に登録 (DoneContext で解除)。
	DialogRenderer = std::make_unique<tTVPOGLDialogRenderer>(this);
	tTVPElementsDialogManager::Instance().RegisterDialogHost(this, this);
#endif

	// Context コンテキスト作成時コールバック
	if( Self ) {
		static ttstr eventname( TJS_W( "onInit" ) );
		TVPPostEvent( Self, Self, eventname, 0, TVP_EPT_IMMEDIATE, 0, nullptr );
	}
}

void tTVPOGLDrawDevice::DoneContext()
{
	// Context コンテキスト作成時コールバック
	if (!GLContext) return;

	GLContext->MakeCurrent();

	// Context コンテキスト破棄前コールバック
	if ( Self ) {
		static ttstr eventname( TJS_W( "onDone" ) );
		TVPPostEvent( Self, Self, eventname, 0, TVP_EPT_IMMEDIATE, 0, nullptr );
	}

#ifdef KRKRZ_HAS_ELEMENTS
	// GL リソース付き dialog renderer を context 解放前に破棄する。host 登録解除
	// (この device のダイアログ teardown) を renderer 破棄前に行う。
	tTVPElementsDialogManager::Instance().UnregisterDialogHost(this);
	DialogRenderer.reset();
#endif
	ScreenCoverGL.Release();

	DestroyTexture();
	DestroyCanvas();
	CanvasScaleFBO.reset();
	TextureDrawer.Done();

#ifdef __GENERIC__
	// 動画用 GLTexture / バッファは presenter 側 (VideoOverlay 所有) が持つので device 破棄時の
	// 解放は不要 (通常は動画 Close で presenter が解放される)。ここでは pull を止めるだけ。
	VideoPresenter = nullptr;
#endif
	// ビューポート壁紙テクスチャも context 解放前に破棄。
	mWallpaperCache.Release();

	if (GLContext) {
		GLContext->Release();
		GLContext = nullptr;
	}
}

//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::Destruct()
{
	DoneContext();
	if (InitGLESContext) {
		InitGLESContext->Release();
		InitGLESContext = nullptr;
	}
	WindowObject.Clear();
	if (Owner) Owner->Release(); Owner = nullptr;
	if (Self) Self->Release(); Self = nullptr;
	if (TextureClass) TextureClass->Release(); TextureClass = nullptr;
	inherited::Destruct();
}


//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::SetWindowInterface(iTVPWindow * window)
{
	inherited::SetWindowInterface(window);
	if (Owner) Owner->Release();
	Owner = Window->GetWindowDispatch();
	WindowObject = tTJSVariant(Owner, Owner);

	// GLES 初期化用処理
	// OGLApplication とは限らないので初回接続時に初期化
	if (TJS_FAILED(Owner->NativeInstanceSupport(TJS_NIS_GETINSTANCE,
			tTJSNC_Window::ClassID, (iTJSNativeInstance**)&NIWindow))) {
		TVPThrowExceptionMessage(TVPSpecifyWindow);
	}

#ifdef __WINVER__
	void *nativeWindow = NIWindow->GetForm()->GetHandle();
#else
	void *nativeWindow = NIWindow->GetForm()->NativeWindowHandle();
#endif
	iTVPGLContext *context = iTVPGLContext::GetContext(nativeWindow);
	if (context) {
		context->MakeCurrent();
		InitGLES();
		// ここで Release すると (他に参照が無い場合) context が即破棄され
		// カレントコンテキストが消えるため、デバイス寿命まで保持する
		if (InitGLESContext) InitGLESContext->Release();
		InitGLESContext = context;
	}
}

//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::AddLayerManager(iTVPLayerManager * manager)
{
	if(inherited::Managers.size() > 0)
	{
		// "Basic" デバイスでは２つ以上のLayer Managerを登録できない
		TVPThrowExceptionMessage(TVPBasicDrawDeviceDoesNotSupporteLayerManagerMoreThanOne);
	}
	inherited::AddLayerManager(manager);

	manager->SetDesiredLayerType(ltOpaque); // ltOpaque な出力を受け取りたい
}

void TJS_INTF_METHOD tTVPOGLDrawDevice::SetTargetWindow(HWND wnd, bool is_main)
{
	if (!GLContext || (void*)wnd != GLContext->NativeWindow()) {
		DoneContext();
		if (wnd) {
			InitContext((void*)wnd);
		}
	}
}

void TJS_INTF_METHOD tTVPOGLDrawDevice::SetDestRectangle(const tTVPRect & rect)
{
	inherited::SetDestRectangle(rect);
	SurfaceWidth = 0;
	SurfaceHeight = 0;
}

bool TJS_INTF_METHOD tTVPOGLDrawDevice::SwitchToFullScreen( HWND window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color, bool changeresolution )
{
	// BasicDrawDevice と同じくボーダレスウィンドウ全画面のみ (排他モード変更なし)。
	// EGL surface はクライアントサイズ追従 (swap 時に ANGLE がリサイズする)。
	return true;
}

void TJS_INTF_METHOD tTVPOGLDrawDevice::RevertFromFullScreen( HWND window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color )
{
}

//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::NotifyLayerResize(iTVPLayerManager * manager)
{
	inherited::NotifyLayerResize(manager);
	if (!GLContext) return;

	GLContext->MakeCurrent();
	if (TextureInstance) {
		tjs_int w, h;
		GetSrcSize( w, h );
		if (TextureInstance->Resize(w, h)) {
			mTextureUpdateRect.Resize(w, h);
		} else {
			DestroyTexture();
			CreateTexture();
		}
	} else {
		CreateTexture();
	}
	InitUV();
}

void TJS_INTF_METHOD tTVPOGLDrawDevice::StartBitmapCompletion(iTVPLayerManager * manager)
{
	mTextureUpdateRect.Clear();
}
//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::NotifyBitmapCompleted(iTVPLayerManager * manager,
	tjs_int x, tjs_int y, const void * bits, const BITMAPINFO * bmpinfo,
	const tTVPRect &cliprect, tTVPLayerType type, tjs_int opacity)
{
	if (!TextureInstance) return;

	int _width  = bmpinfo->bmiHeader.biWidth;
	int _height = bmpinfo->bmiHeader.biHeight;
	int _pitch  = bmpinfo->bmiHeader.biSizeImage / _height;

	int src_w = cliprect.get_width();
	int src_h = cliprect.get_height();

	// bits, bitmapinfo で表されるビットマップの cliprect の領域を、x, y に描画
	// する。
	// opacity と type は無視するしかないので無視する
	tjs_int w, h;
	GetSrcSize( w, h );
	if (!(x < 0 || y < 0 ||
			x + src_w > w ||
			y + src_h > h) &&
		!(cliprect.left < 0 || cliprect.top < 0 ||
			cliprect.right > _width ||
			cliprect.bottom > _height))
	{
		// bitmapinfo で表された cliprect の領域を x,y にコピーする
		long src_y       = cliprect.top;
		long src_y_limit = cliprect.bottom;
		long src_x       = cliprect.left;
		long width_bytes   = cliprect.get_width() * 4; // 32bit
		const tjs_uint8 * src_p = (const tjs_uint8 *)bits;
		long src_pitch;

		if(_height < 0)
		{
			// bottom-down
			src_pitch = _pitch;
		}
		else
		{
			// bottom-up
			src_pitch = - _pitch;
			src_p += _pitch * (_height - 1);
		}

		mTextureUpdateRect.Update(TextureInstance, x, y, src_w, src_h, src_p, src_pitch, src_x, src_y);
	}
}
//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTVPOGLDrawDevice::EndBitmapCompletion(iTVPLayerManager * manager)
{
	if (TextureInstance) {
		mTextureUpdateRect.RenderToTexture(TextureInstance);
	}
}

#ifdef __GENERIC__	

//---------------------------------------------------------------------------
//  VideoOverlay Support
//---------------------------------------------------------------------------

// overlay 動画 presenter host (pull 型)。単一スロットで最後に登録した 1 つを保持する
// (WINVER BasicDrawDevice / SDLDrawDevice と同じ規約)。
void TJS_INTF_METHOD tTVPOGLDrawDevice::AddVideoPresenter( iTVPGLVideoPresenter * presenter )
{
	if( !presenter ) return;
	VideoPresenter = presenter;
}
void TJS_INTF_METHOD tTVPOGLDrawDevice::RemoveVideoPresenter( iTVPGLVideoPresenter * presenter )
{
	if( VideoPresenter == presenter ) VideoPresenter = nullptr;
}

bool
tTVPOGLDrawDevice::ShowVideo()
{
	// presenter 稼働中は動画のみを描く (動画が画面を覆う前提)。フレームの保持と GLTexture 管理は
	// presenter 側 (GLVideoPresenter.cpp) が行い、ここでは描画スレッド (GL context current) から
	// pull するだけ。
	// overlay の Visible=false (WINVER 仕様: 既定 false) の間は画面を占有せず、false を返して
	// 通常のゲーム描画へ戻す。WINVER が RenderVideoFrame 内で Visible を判定するのと等価。
	// 再生矩形が指定されている (画面を覆わない) ときも false を返し、Show() がゲーム画面を
	// 描いてから RenderPartialVideo() で動画を重ねる。
	if( !VideoPresenter || !VideoPresenter->IsVisible() || !VideoPresenter->CoversScreen() ) return false;
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	VideoPresenter->RenderVideoFrame(MakeVideoContext());
	return true;
}

tTVPGLVideoPresenterContext tTVPOGLDrawDevice::MakeVideoContext()
{
	tTVPGLVideoPresenterContext ctx;
	ctx.TextureDrawer = &TextureDrawer;
	ctx.TargetWidth   = SurfaceWidth;
	ctx.TargetHeight  = SurfaceHeight;
	ctx.DestRect      = ToPhysicalRect(DestRect, SurfaceWidth, SurfaceHeight);
	{	tjs_int sw = 0, sh = 0; GetSrcSize( sw, sh ); ctx.SrcWidth = sw; ctx.SrcHeight = sh; }
	return ctx;
}

void tTVPOGLDrawDevice::RenderPartialVideo()
{
	if( !VideoPresenter || !VideoPresenter->IsVisible() || VideoPresenter->CoversScreen() ) return;
	VideoPresenter->RenderVideoFrame(MakeVideoContext());
}

void
tTVPOGLDrawDevice::SetWaitVSync(bool enable)
{
    if (GLContext) {
        GLContext->SetWaitVSync(enable);
    }
}

#endif








//---------------------------------------------------------------------------
// tTJSNI_OGLDrawDevice : OGLDrawDevice TJS native class
//---------------------------------------------------------------------------
tjs_uint32 tTJSNC_OGLDrawDevice::ClassID = (tjs_uint32)-1;
tTJSNC_OGLDrawDevice::tTJSNC_OGLDrawDevice() :
	tTJSNativeClass(TJS_W("OGLDrawDevice"))
{
	// register native methods/properties
	TJS_BEGIN_NATIVE_MEMBERS(OGLDrawDevice)
	TJS_DECL_EMPTY_FINALIZE_METHOD
//----------------------------------------------------------------------
// constructor/methods
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_CONSTRUCTOR_DECL(/*var.name*/_this, /*var.type*/tTJSNI_OGLDrawDevice,
	/*TJS class name*/OGLDrawDevice)
{
	return TJS_S_OK;
}
TJS_END_NATIVE_CONSTRUCTOR_DECL(/*TJS class name*/OGLDrawDevice)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/recreate)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
	// Surfaceつくりなおし対応？ XXX
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/recreate)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/createCanvas)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
	_this->GetDevice()->RequestCreateCanvas();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/createCanvas)
//----------------------------------------------------------------------
// resumeOnDraw()
//   連続例外で自動停止した onDraw の発火を再開する。
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/resumeOnDraw)
{
	TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
	_this->GetDevice()->ResumeOnDraw();
	return TJS_S_OK;
}
TJS_END_NATIVE_METHOD_DECL(/*func. name*/resumeOnDraw)

//----------------------------------------------------------------------


//---------------------------------------------------------------------------
//----------------------------------------------------------------------
// properties
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(interface)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		*result = reinterpret_cast<tjs_int64>(_this->GetDevice());
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(interface)
//---------------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(window)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		*result = _this->GetDevice()->GetWindowObject();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(window)
//---------------------------------------------------------------------------
#ifdef __GENERIC__
// overlay 動画 presenter の登録口 (iTVPGLVideoPresenterHost) をポインタ値として公開する
// (WINVER の videoPresenterHost / SDL の sdlVideoPresenterHost と同じ規約)。VideoOverlay は
// このプロパティを Window の DrawDevice TJS オブジェクトから読み、非 0 なら presenter を登録する。
// WINVER-OGL は GL 動画 presenter を持たない (D3D11/子ウィンドウ fallback) ので __GENERIC__ 限定。
TJS_BEGIN_NATIVE_PROP_DECL(glVideoPresenterHost)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		iTVPGLVideoPresenterHost * host = static_cast<iTVPGLVideoPresenterHost*>(_this->GetDevice());
		*result = reinterpret_cast<tjs_int64>(host);
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(glVideoPresenterHost)
#endif
//---------------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(canvas)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		*result = _this->GetDevice()->GetCanvasObject();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(canvas)
//---------------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(texture)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		*result = _this->GetDevice()->GetTextureObject();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(texture)
//---------------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(matrix)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		*result = _this->GetDevice()->GetMatrixObject();
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(matrix)
//----------------------------------------------------------------------
// ビューポート余白 (背景色 + 壁紙) の登録口 (iTVPViewportBackgroundHost) を
// ポインタ値として公開する (videoPresenterHost と同じ規約)。 Window はこの
// プロパティを読み、非 0 のときだけ余白設定を push する。
TJS_BEGIN_NATIVE_PROP_DECL(viewportBackgroundHost)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		iTVPViewportBackgroundHost * host =
			static_cast<iTVPViewportBackgroundHost*>(_this->GetDevice());
		*result = reinterpret_cast<tjs_int64>(host);
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(viewportBackgroundHost)
//----------------------------------------------------------------------
#ifdef KRKRZ_HAS_ELEMENTS
// Elements ダイアログ overlay の描画アダプタ提供口 (iTVPDialogRendererHost) を
// ポインタ値として公開する (videoPresenterHost と同じ規約)。GL context 未生成時は
// GetDialogRenderer() が nullptr を返す (host ポインタ自体は非 0)。
TJS_BEGIN_NATIVE_PROP_DECL(dialogRendererHost)
{
	TJS_BEGIN_NATIVE_PROP_GETTER
	{
		TJS_GET_NATIVE_INSTANCE(/*var. name*/_this, /*var. type*/tTJSNI_OGLDrawDevice);
		iTVPDialogRendererHost * host = static_cast<iTVPDialogRendererHost*>(_this->GetDevice());
		*result = reinterpret_cast<tjs_int64>(host);
		return TJS_S_OK;
	}
	TJS_END_NATIVE_PROP_GETTER

	TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(dialogRendererHost)
#endif
//----------------------------------------------------------------------
	TJS_END_NATIVE_MEMBERS
}
//---------------------------------------------------------------------------
iTJSNativeInstance *tTJSNC_OGLDrawDevice::CreateNativeInstance()
{
	return new tTJSNI_OGLDrawDevice();
}
//---------------------------------------------------------------------------
tTJSNI_OGLDrawDevice::tTJSNI_OGLDrawDevice()
{
	Device = nullptr;
}
//---------------------------------------------------------------------------
tTJSNI_OGLDrawDevice::~tTJSNI_OGLDrawDevice()
{
	if(Device) Device->Destruct(), Device = NULL;
}
//---------------------------------------------------------------------------
tjs_error TJS_INTF_METHOD
	tTJSNI_OGLDrawDevice::Construct(tjs_int numparams, tTJSVariant **param,
		iTJSDispatch2 *tjs_obj)
{
	Device = new tTVPOGLDrawDevice(tjs_obj);
	return TJS_S_OK;
}
//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTJSNI_OGLDrawDevice::Invalidate()
{
	if(Device) Device->Destruct(), Device = NULL;
}
//---------------------------------------------------------------------------

