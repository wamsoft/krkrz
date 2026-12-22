#include "tjsCommHead.h"
#include "StorageIntf.h"
#include "CharacterSet.h"
#include "MsgIntf.h"
#include "LogIntf.h"
#include "DebugIntf.h"
#include "VideoOvlIntf.h"

#if !defined(_WIN32)
#include "VirtualKey.h"
#endif

#include "app.h"
#include "../base/PocketScreenWindow.h"   // ゲーム中に開く本体の画面
#include "BootError.h"   // 起動失敗の報告 / -boottest
#include "OpenGLContext.h"
#include "MsgImpl.h"       // TVPCannotShowModal* (generic)
#include "WindowIntf.h"    // TVPGetWindowCount
#include "SysInitIntf.h"   // TVPGetCommandLine (-maximizebox, -fullscreen)
#ifdef KRKRZ_USE_REPL
#include "REPL.h"          // TVPDrainREPL: modal 中も REPL/agent を回す
#endif

#ifdef KRKRZ_HAS_ELEMENTS
#include "elements/ElementsDialogManager.h"
#endif

#include <SDL3/SDL_platform_defines.h>  // SDL_PLATFORM_IOS
#include <stdio.h>
#include <string>
#include <unordered_map>

// ----------------------------------------------------
// glad 初期化用
// ----------------------------------------------------



// ----------------------------------------------------
// SDL3WindowForm 実装
// ----------------------------------------------------

// ホスト (ゲーム本体) 向けテキスト入力のベースライン有効化を現在の状況に合わせる。
//
// デスクトップは常時有効でよい。 オンスクリーンキーボードを持つ環境 (家庭用機 /
// Android) は SDL_StartTextInput がキーボード UI を出してしまう (家庭用機では
// ブロッキングする文字入力の画面)。 かといって一切呼ばないと、 物理 (USB) キーボードを繋いだときに SDL_SendKeyboardText() が
// SDL_TextInputActive() のゲートで捨てられ、 ESC や矢印などのキーイベントだけ届いて
// 文字が一切入力できない (家庭用機実機で確認)。
//
// 物理キーボードがある場合は SDL 側の自動判定 (AutoShowingScreenKeyboard) が
// キーボード UI の表示を抑止するので、 有効化してよい。 キーボードは実行中に
// 抜き差しされるので SDL_EVENT_KEYBOARD_ADDED / REMOVED で追従する。
//
// ただし Steam Deck (gamescope) はこの前提が両方崩れる (実機確認 2026-08-24):
//  - Xwayland が常にコアキーボードを提供するため SDL_HasKeyboard() は物理
//    キーボード無しでも true を返し、 接続判定に使えない。
//  - SDL の AutoShowingScreenKeyboard() は SteamDeck=1 (Steam が設定する
//    環境変数) のとき物理キーボードの有無に関係なく無条件 true で、
//    SDL_StartTextInput が即 steam://open/keyboard deeplink で OSK を出す。
// そのため Deck は「スクリーンキーボード環境・物理キーボード無し」として扱い、
// ベースラインは止めて Elements のフォーカス駆動側に載せる。

// Steam Deck (gamescope) 検出。 Steam が Deck 上で環境変数 SteamDeck=1 を
// 設定し、 SDL 自身も同じ値で X11 の screen keyboard 対応 (is_steam_deck) を
// 判定している (hint は未設定なら環境変数へフォールバックする)。
static bool TVPIsSteamDeck()
{
	return SDL_GetHintBoolean("SteamDeck", false);
}

// iOS も Steam Deck と同じ扱いにする。 UIKit のキーボードは浮動オーバレイで、
// SDL_HasKeyboard() は GameController の GCKeyboard の有無しか見ないため
// 「UIKit が仮想キーボードを出すか」と一致しない (シミュレータは Mac の
// キーボードが常に GCKeyboard に見え、 Connect Hardware Keyboard を切っていても
// true)。 ベースラインで StartTextInput すると入力欄が無くても仮想キーボードが出る。
static bool TVPIsFloatingScreenKeyboardPlatform()
{
#if defined(SDL_PLATFORM_IOS)
	return true;
#else
	return TVPIsSteamDeck();
#endif
}

// ベースライン (常時有効) にしてよい環境か。 デスクトップ = true。
// スクリーンキーボード環境は物理キーボードがあるときだけ true。
// Steam Deck は上記の通り SDL_HasKeyboard() が当てにならないので常に false。
static bool TVPBaselineTextInputWanted()
{
	if (!SDL_HasScreenKeyboardSupport()) return true;
	return SDL_HasKeyboard() && !TVPIsFloatingScreenKeyboardPlatform();
}

// OS のスクリーンキーボードが「非ブロッキングの浮動オーバレイ」か。
// Steam Deck の OSK (steam://open/keyboard) がこれで、 StartTextInput で出して
// StopTextInput で閉じられる。 家庭用機の文字入力の画面はブロッキング
// するので false (focus 程度で勝手に開いてはいけない)。
// Elements 側の HostScreenKeyboardIsFloating (ElementsDialogManager.cpp) と
// 対になる判定。
static bool TVPScreenKeyboardIsFloating()
{
	return TVPIsFloatingScreenKeyboardPlatform();
}

// imeMode = focus レイヤの imeMode (focus 無し・起動直後は imDisable)。
// 浮動スクリーンキーボード環境 (Deck) では、 ベースライン無効でも
// テキストを受けたいレイヤ (imeMode != imDisable) に focus がある間は
// StartTextInput する。 このタイミングで Steam OSK が出て、 focus が外れる
// (imDisable に戻る) と閉じる。 ブロッキングアプレットの環境 (家庭用機) では
// 従来どおり開始しない (入力手段はゲーム側ソフトキーボード / Elements の VK)。
// Elements ダイアログのテキスト欄は別経路
// (ElementsDialogManager::UpdateFocusDrivenTextInput) が同じ考え方で制御する。
static void TVPUpdateBaselineTextInput(SDL_Window* window, tTVPImeMode imeMode)
{
	if (!window) return;
	const bool want = TVPBaselineTextInputWanted() ||
	                  (imeMode != ::imDisable && TVPScreenKeyboardIsFloating());
	TVPLOG_INFO("BaselineTextInput: driver={} screenKB={} hasKB={} steamdeck={} imeMode={} -> {}",
		SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "(null)",
		SDL_HasScreenKeyboardSupport(), SDL_HasKeyboard(), TVPIsSteamDeck(),
		(int)imeMode, want ? "start" : "stop");
	if (want) {
		SDL_StartTextInput(window);
	} else {
		// テキストを受けたいレイヤも無し。 有効のままにすると OS のキーボード
		// UI が出るので止める。 入力手段はゲーム側のソフトキーボードか、
		// Elements のフォーカス駆動が担当する。
		SDL_StopTextInput(window);
	}
}
#if defined(TVP_USE_OPENGL)
//---------------------------------------------------------------------------
// ゲームの窓に SDL_WINDOW_OPENGL が要るか。
//   -drawdevice=sdl        … SDL_Renderer 経路。 GL は要らない
//   -drawdevice=sdlogl/ogl … GL を直接使う。 要る
//   未指定                 … 既定が SDLOGLDrawDevice なので要る
// ただし -drawdevice=sdl でも -renderer=opengl* を明示されているときは、
// SDL の GL renderer が窓側のフラグを要求するので付ける。
//---------------------------------------------------------------------------
static bool TVPNeedsOpenGLWindow()
{
	tTJSVariant val;
	bool needs = true;
	if (TVPGetCommandLine(TJS_W("-drawdevice"), &val)) {
		if (ttstr(val) == TJS_W("sdl")) needs = false;
	}
	if (!needs && TVPGetCommandLine(TJS_W("-renderer"), &val)) {
		ttstr r(val);
		if (r == TJS_W("opengl") || r == TJS_W("opengles") || r == TJS_W("opengles2"))
			needs = true;
	}
	return needs;
}
#endif
//---------------------------------------------------------------------------

SDL3WindowForm::SDL3WindowForm(class tTJSNI_Window* win)
 : TTVPWindowForm(win)
 , mWindow(nullptr)
 , mVisible(false)
 , mImeMode(::imDisable)
 , mBorderStyle(bsSizeable)
 , mMinWidth(0), mMinHeight(0), mMaxWidth(0), mMaxHeight(0)
 , mAspectApplied(false)
 , mStartupDisplayApplied(false)
 , mFixedSurfaceWidth(0), mFixedSurfaceHeight(0)
 , mWheelAccum(0.0f)
 , mExEventEnabled(false), mDeviceChangeEnabled(false)
 , mMoveDisabled(false), mResizeDisabled(false)
 , mHasNormalRect(false)
 , mNormalLeft(0), mNormalTop(0), mNormalWidth(0), mNormalHeight(0)
{
	SDL_WindowFlags flags = SDL_WINDOW_HIDDEN;
#if defined(TVP_USE_OPENGL)
	// SDL_WINDOW_OPENGL を付けるかどうかは、 実際に使う DrawDevice / renderer で
	// 決める。 このフラグ付きの SDL_CreateWindow は**その場で GL/GLES の
	// ライブラリを読みに行く**ので、 GL を使わない構成にまで付けると、
	// GL を初期化できない環境で窓すら作れなくなる
	// (実例: Steam オーバーレイ注入下の
	//  "Could not initialize OpenGL / GLES library" で画面が出ない)。
	if (TVPNeedsOpenGLWindow()) {
		flags |= SDL_WINDOW_OPENGL;
	} else {
		TVPLOG_INFO("SDL3WindowForm: creating the window without SDL_WINDOW_OPENGL "
			"(the selected draw device does not use OpenGL)");
	}
#endif
#if defined(__ANDROID__) || defined(SDL_PLATFORM_IOS) || defined(__ORBIS__) || defined (__PROSPERO__) || \
    defined(SDL_PLATFORM_XBOXONE) || defined(SDL_PLATFORM_XBOXSERIES)
	flags |= SDL_WINDOW_FULLSCREEN;
#if defined(SDL_PLATFORM_IOS)
	// Retina の実ピクセルで描く。 指定しないと UIKit は描画バッファを論理ポイント
	// (iPhone 11 なら 896x414) で作り、 画面へ 2 倍に引き伸ばすので文字が粗くなる。
	// 描画バッファの実サイズは GetSurfaceSize (SDL_GetWindowSizeInPixels) で取る。
	flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
	int width  = 1920;
	int height = 1080; 
	// 常にフルスクリーンの環境では、 SDL が返すウィンドウサイズは実
	// フレームバッファ (一部の家庭用機なら 3840x2160) になる。 描画の基準面まで
	// それに合わせると、 1920x1080 で作った UI が実画面の中央に原寸で
	// 出てしまう (Elements の overlay は縮小はしても拡大しないため)。
	// 基準面はここで要求した論理サイズに固定し、 実サイズへの引き伸ばしは
	// SDL_SetRenderLogicalPresentation に任せる。
	mFixedSurfaceWidth  = width;
	mFixedSurfaceHeight = height;
#else
	flags |= SDL_WINDOW_RESIZABLE;
#if defined(SDL_PLATFORM_MACOS) || (defined(SDL_PLATFORM_LINUX) && !defined(SDL_PLATFORM_ANDROID))
	// 高解像度ディスプレイの実ピクセルで描く (iOS と同じ)。 指定しないと描画バッファが
	// 論理ポイントで作られ、 OS が拡大率ぶん引き伸ばす (macOS の Retina、 Linux の Wayland
	// の拡大率 1.25 等。 X11 はウィンドウ座標が元から実ピクセルなので変わらない)。
	// 吉里吉里から見えるサイズは PointScale() で実ピクセル (または -dpiscaling の仮想
	// ピクセル) へ換算する。 描画バッファの実サイズは GetSurfaceSize (SDL_GetWindowSizeInPixels)。
	flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
	int width = 32;
	int height = 32;
#endif
	// ウィンドウ作成
	mWindow = SDL_CreateWindow("", width, height, flags);
#if defined(TVP_USE_OPENGL)
	if (mWindow && (flags & SDL_WINDOW_OPENGL) && TVPIsBootTestStage("windowgl")) {
		// GL 付きの生成だけ人工的に失敗させて、 下の「GL 無しで作り直し」を確かめる
		SDL_DestroyWindow(mWindow);
		mWindow = nullptr;
		SDL_SetError("forced by -boottest=windowgl");
	}
	if (!mWindow && (flags & SDL_WINDOW_OPENGL)) {
		// SDL_WINDOW_OPENGL を付けた SDL_CreateWindow は、 その場で GL/GLES の
		// ライブラリを読みに行く。 そのため **GL をまったく使わない構成
		// (drawdevice="sdl" = SDL_Renderer 経路) でも**、 GL を初期化できない
		// 環境では窓すら作れずに起動できなくなる。
		//   実例: Steam のオーバーレイ (gameoverlayrenderer64.dll) が注入されて
		//   いる環境で "Could not initialize OpenGL / GLES library" となり、
		//   「Steam から起動すると画面が出ない / 直接起動すると出る」になった。
		// GL 無しでもう一度作る。 GL を使う DrawDevice はこの窓では使えなく
		// なるが、 どのみち GL が初期化できないので失うものは無い。
		const char *glErr = SDL_GetError();
		TVPLOG_WARNING("SDL3WindowForm: CreateWindow with SDL_WINDOW_OPENGL failed ({}); "
			"retrying without OpenGL", glErr ? glErr : "(no error)");
		mWindow = SDL_CreateWindow("", width, height, flags & ~SDL_WINDOW_OPENGL);
		if (mWindow) {
			TVPLOG_WARNING("SDL3WindowForm: created without SDL_WINDOW_OPENGL "
				"(GL-based draw devices are unavailable on this window)");
		}
	}
#endif
	if (mWindow && TVPIsBootTestStage("window")) {
		// 人工的に失敗させて、 エラー表示の出かたを確かめる
		SDL_DestroyWindow(mWindow);
		mWindow = nullptr;
		SDL_SetError("forced by -boottest=window");
	}
	ApplyAspectLock();   // 比率固定が先に設定されていれば反映
	ApplyMaximizeBoxOption();
	if (mWindow) {
		// ウィンドウのユーザーデータとして自身を設定
		//SDL_SetWindowFullscreen(mWindow, true);
		SDL_SetPointerProperty(SDL_GetWindowProperties(mWindow), "form", this);
		// -display= 指定があれば、まだ非表示のうちに目的のディスプレイへ移して
		// おく (スクリプトが位置を指定した場合は初回表示時に再度寄せ直す)
		TVPMoveWindowToStartupDisplay(mWindow);
		// テキスト入力を有効化 (SDL_EVENT_TEXT_INPUT を発生させ、KAG の Edit
		// レイヤ等へ文字入力を配送できるようにする。未呼出だと TEXT_INPUT が
		// 一切発生せず、ゲーム側 (タイトル画面の名前入力等) のタイプ入力が
		// 通らない)。
		// ただしオンスクリーンキーボードを持つ環境では SDL_StartTextInput が
		// キーボード UI を即座に出してしまう (家庭用機ではブロッキングする
		// 文字入力の画面、Android ではソフトキーボード表示) ため、
		// 起動時のベースライン有効化は物理キーボード環境限定とする。
		// これらの環境で物理キーボードが無い場合は Elements 側のフォーカス駆動
		// (ElementsDialogManager::UpdateFocusDrivenTextInput) が
		// テキスト欄に focus が入ったときにのみ開始する。
		// なお家庭用機では起動直後 (キーボードのポーリング前) はまだ
		// SDL_HasKeyboard() が false なので、 実際の有効化は後述の
		// SDL_EVENT_KEYBOARD_ADDED 受信時に行われる。
		TVPUpdateBaselineTextInput(mWindow, mImeMode);
	} else {
		const char *error = SDL_GetError();
		TVPLOG_ERROR("SDL3WindowForm: Failed to create SDL Window: {}", error);

		// ゲームの窓が 1 枚も作れないなら、 この先は何も表示できないし
		// ゲームも成立しない。 利用者からは「起動しても何も出ない」としか
		// 見えないので、 原因を画面に出してから終わる。
		// (2 枚目以降の失敗はゲーム側で扱える余地があるのでここでは落とさない)
		//   TTVPWindowForm の基底コンストラクタが自分を windows_ へ登録済みな
		//   ので、 MainWindowForm() == this なら自分が 1 枚目 = ゲームの窓。
		if (!Application || Application->MainWindowForm() == this) {
			std::string detail;
			detail += "SDL error: ";
			detail += (error ? error : "(none)");
			detail += "\n";
			detail += "video: " + TVPDescribeVideoDrivers() + "\n";
			detail += "overlays: " + TVPGetLoadedOverlayModules();
			TVPAbortBoot("E-WINDOW-01", "SDL_CreateWindow failed", detail,
				tTVPBootHint::Window);
		}
	}
	mEnableTouch = checkTouchDevice();
}

// focus レイヤの imeMode 変更 (フォーカス変更ごとに LayerManager から届く)。
// スクリーンキーボード環境では「テキストを受けたいレイヤに focus がある」の
// 意思表示としてテキスト入力の開始/停止に使う (詳細は
// TVPUpdateBaselineTextInput のコメント参照)。
void SDL3WindowForm::SetImeMode(tTVPImeMode mode)
{
	if (mImeMode == mode) return;
	mImeMode = mode;
	TVPUpdateBaselineTextInput(mWindow, mImeMode);
}

void SDL3WindowForm::ResetImeMode()
{
	SetImeMode(::imDisable);
}

bool 
SDL3WindowForm::checkTouchDevice()
{
	int count = 0;
	SDL_TouchID * touchIDS = SDL_GetTouchDevices(&count);
	if (touchIDS) {
		for (int i = 0; i < count; ++i) {
			SDL_TouchID touchID = touchIDS[i];
			const char *name = SDL_GetTouchDeviceName(touchID);
			TVPLOG_DEBUG("Touch Device ID: {}, Name: {}", touchID, name);
		}
		SDL_free(touchIDS);
	}
	return count > 0;
}


SDL3WindowForm::~SDL3WindowForm()
{
	DestroyNativeWindow();
}

#if defined(TVP_USE_OPENGL)
// ウィンドウ毎の「主コンテキスト」(画面描画デバイス用) を一度だけ確定してキャッシュする。
//
// ★なぜ必要か: separateShared=false は本来「ウィンドウの主コンテキストを返す」意味だが、
//   SDL 実装が SDL_GL_GetCurrentContext() (=主ではなく "現在" のコンテキスト) を返して
//   いたため、画面デバイスがコンテキストを確定する初回ペイント時点で、先に生成された
//   GLCompositor の分離コンテキストが makeCurrent されていると、それを主コンテキストと
//   誤って採用してしまう。結果、画面デバイスと compositor が同一 GL コンテキストに縮退し、
//   capture の FBO/ステートが画面提示 (FBO0 present) を壊して画面が黒くなる。
//   → 主コンテキストをウィンドウ毎に一度だけ確定してキャッシュし、以降はカレントに依らず
//     同じものを返す。初回確定は compositor 生成前 (SetWindowInterface / InitGLES 時) に
//     行われるため、真の主コンテキストが捕捉される。主コンテキストはウィンドウ生存中は
//     破棄しない (従来の false 分岐と同じ寿命)。
static std::unordered_map<SDL_Window*, SDL_GLContext> sMainGLContexts;

// GLES コンテキストを生成する。要求バージョン (main.cpp で設定する既定 3.2) で
// 作れない場合は 3.1 → 3.0 → 2.0 と下げて再試行する。
// 例: ANGLE の D3D11 バックエンド (EGL フォールバック時 / -forceegl=yes 時) は
// ES 3.1 までしか作れず、3.2 要求は EGL_BAD_ATTRIBUTE で失敗する。
// 成功した属性はそのまま残るので、以降のコンテキスト生成 (compositor の分離
// コンテキスト等) も同じバージョンで作られる。
// 実際に得られたバージョンは後段の InitGLES が "Loaded GLES x.y" でログに出す。
SDL_GLContext TVPCreateGLContextWithFallback(SDL_Window *window)
{
	// SDL_Renderer (SDLDrawDevice) を作ると、環境によっては SDL がウィンドウを
	// 作り直して SDL_WINDOW_OPENGL を外す (macOS の metal / software で確認。
	// Windows の direct3d11 は作り直さないので残る)。 その後は GL コンテキストを
	// 作れず SDL が "isn't an OpenGL window" で拒否するので、 原因の分かる例外にする
	// (-drawdevice=sdl で起動してから OpenGL 系の DrawDevice へは切り替えられない)。
	if (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_OPENGL)) {
		TVPLOG_ERROR("SDL_GL_CreateContext: the window is not an OpenGL window "
		             "(recreated for SDL_Renderer). Start with -drawdevice=sdlogl or ogl to use GL.");
		TVPThrowExceptionMessage(TVPWindowNotOpenGL);
	}
	SDL_GLContext ctx = SDL_GL_CreateContext(window);
	if (ctx) return ctx;
	static const int candidates[][2] = { {3,1}, {3,0}, {2,0} };
	for (const auto &v : candidates) {
		TVPLOG_WARNING("SDL_GL_CreateContext failed ({}); retrying with GLES {}.{}",
		               SDL_GetError(), v[0], v[1]);
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, v[0]);
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, v[1]);
		ctx = SDL_GL_CreateContext(window);
		if (ctx) return ctx;
	}
	// ここで失敗すると後段の gladLoadGLES2 も必ず失敗する。原因究明の
	// 手がかり (SDL のエラーと環境要件) をこの時点でログに残す。
	TVPLOG_ERROR("SDL_GL_CreateContext failed: {}", SDL_GetError());
	TVPLOG_ERROR("GLES context is unavailable. On Windows this needs either");
	TVPLOG_ERROR("  - an OpenGL driver with ES profile support");
	TVPLOG_ERROR("    (WGL_EXT_create_context_es2_profile), or");
	TVPLOG_ERROR("  - ANGLE's libEGL.dll / libGLESv2.dll next to the executable");
	TVPLOG_ERROR("    (required when -forceegl=yes).");
	return nullptr;
}

static SDL_GLContext TVPGetOrCreateMainGLContext(SDL_Window *window)
{
	auto it = sMainGLContexts.find(window);
	if (it != sMainGLContexts.end() && it->second) return it->second;
	// 初回のみ: 現行の主コンテキストを採用 (無ければ生成) してキャッシュ。
	// 複数ウィンドウ (Window を 2 枚目以降作った場合) では、2 枚目以降も
	// 1 枚目のコンテキストを共有する (SDL は同じピクセルフォーマットなら
	// MakeCurrent 先のウィンドウを差し替えられる)。 ウィンドウ毎に別コンテキスト
	// にすると、レイヤ更新時のテクスチャアップロードが「そのときカレントの」
	// コンテキストへ行ってしまい、他方のウィンドウの画面が更新されなくなる。
	// 共有ぶんの破棄は DestroyNativeWindow が参照数を見て最後の 1 つで行う。
	SDL_GLContext ctx = SDL_GL_GetCurrentContext();
	if (!ctx) ctx = TVPCreateGLContextWithFallback(window);
	sMainGLContexts[window] = ctx;
	return ctx;
}
#endif // TVP_USE_OPENGL

void
SDL3WindowForm::DestroyNativeWindow()
{
	if (mWindow) {
#if defined(TVP_USE_OPENGL)
		// OpenGLコンテキストを破棄。
		// このウィンドウの主コンテキスト (キャッシュ) があればそれを確定的に破棄し、
		// エントリを消す。compositor の分離コンテキストは所有元 (SDL3GLContext,
		// mOwned=true) の Release で破棄されるためここでは触らない (カレントを無条件
		// 破棄すると、既に破棄済みの compositor コンテキストを二重破棄する恐れがある)。
		// ★キャッシュに無い = このウィンドウは GL コンテキストを一度も作って
		//   いない。ここで「カレントを破棄」してはならない: 複数ウィンドウ時、
		//   カレントは他ウィンドウ (通常はメインウィンドウ) の主コンテキストで
		//   あり、サブウィンドウを閉じただけでメイン画面の描画が死ぬ。
		//   また主コンテキストは複数ウィンドウで共有されうるので、他のウィンドウが
		//   まだ参照している間は破棄しない (最後の 1 つを閉じたときだけ破棄)。
		SDL_GLContext shared_ctx = nullptr;   // 生存側へ張り直すコンテキスト
		SDL_Window *survivor = nullptr;
		auto it = sMainGLContexts.find(mWindow);
		if (it != sMainGLContexts.end()) {
			SDL_GLContext ctx = it->second;
			sMainGLContexts.erase(it);
			for (const auto &kv : sMainGLContexts) {
				if (kv.second == ctx) { survivor = kv.first; break; }
			}
			if (ctx && !survivor) {
				SDL_GL_DestroyContext(ctx);
				TVPGLSetShareGroup(TVPGLNewShareGroup());
			} else {
				shared_ctx = ctx;
			}
		}
#endif
		// ウィンドウを破棄
		SDL_DestroyWindow(mWindow);
		mWindow = nullptr;
#if defined(TVP_USE_OPENGL)
		// 共有コンテキストが残っているなら、カレントを生存ウィンドウへ張り直す。
		// SDL_DestroyWindow は破棄対象がカレントだった場合にコンテキストの
		// カレントを外すため、張り直さないと直後のテクスチャ更新が
		// 「カレント無し」で黙って捨てられ、残ったウィンドウの画面が古いまま
		// 止まる (サブウィンドウを閉じるとメイン画面が更新されなくなる)。
		if (shared_ctx && survivor) SDL_GL_MakeCurrent(survivor, shared_ctx);
#endif
	}
}

void 
SDL3WindowForm::OnCloseCancel()
{
	// SDLではCloseイベントを直接キャンセルする必要無し
	// 単にCloseイベントを無視する。CLose 時はオブジェクト側から破棄処理が走る
}

void
SDL3WindowForm::GetSurfaceSize(int &w, int &h) const
{
	if (mFixedSurfaceWidth > 0 && mFixedSurfaceHeight > 0) {
		w = mFixedSurfaceWidth;
		h = mFixedSurfaceHeight;
	} else if (mWindow) {
		SDL_GetWindowSize(mWindow, &w, &h);
		w = ToPixel(w);
		h = ToPixel(h);
	} else {
		w = 0;
		h = 0;
	}
}

//---------------------------------------------------------------------------
// SDL のウィンドウ座標 ⇔ 吉里吉里のピクセル
//
// 既定の DPI ポリシーは「inner の物理ピクセルサイズを維持」(doc/WindowGeometry.md)。
// Windows / Linux の SDL はウィンドウ座標がそのまま物理ピクセルなので換算不要。
// macOS は SDL_WINDOW_HIGH_PIXEL_DENSITY を付けてもウィンドウ座標が論理ポイントの
// ままなので、 吉里吉里へ見せるサイズ・座標は実ピクセルへ直し、 SDL へ渡すときに
// ポイントへ戻す (Retina では setInnerSize(1280,720) が実 1280x720 = 見かけ半分)。
//
// -dpiscaling=yes では、 吉里吉里のピクセルを OS の拡大率で割った仮想ピクセルにする
// (拡大率 200% なら 1280x720 のウィンドウが実 2560x1440 になり、 見かけは 100% の
// 画面と同じ)。 描画は各 DrawDevice が inner (仮想) → 実フレームバッファへ拡大する
// (SDL_SetRenderLogicalPresentation / TVPScaleRectToSurface)。
//---------------------------------------------------------------------------
static bool TVPSDLDpiScalingEnabled()
{
	static tjs_int gen = -1;
	static bool enabled = false;
	if (gen != TVPGetCommandLineArgumentGeneration()) {
		gen = TVPGetCommandLineArgumentGeneration();
		tTJSVariant val;
		enabled = TVPGetCommandLine(TJS_W("-dpiscaling"), &val) && ttstr(val) == TJS_W("yes");
	}
	return enabled;
}

float
SDL3WindowForm::PointScale() const
{
	if (!mWindow) return 1.0f;
	float density = 1.0f;
#if defined(SDL_PLATFORM_MACOS) || (defined(SDL_PLATFORM_LINUX) && !defined(SDL_PLATFORM_ANDROID))
	// SDL のウィンドウ座標 1 ポイントあたりの実ピクセル数 (Retina なら 2、 Wayland の
	// 拡大率 1.25 なら 1.25、 X11 は 1)。 Windows は SDL のウィンドウ座標が実ピクセル
	{
		float d = SDL_GetWindowPixelDensity(mWindow);
		if (d > 0.0f) density = d;
	}
#endif
	if (TVPSDLDpiScalingEnabled()) {
		// OS の拡大率 (Windows の「拡大/縮小」、 macOS の Retina) で割る
		float ds = SDL_GetWindowDisplayScale(mWindow);
		if (ds > 0.0f) return density / ds;
	}
	return density;
}

int SDL3WindowForm::ToPoint(int px) const
{
	float s = PointScale();
	return s == 1.0f ? px : (int)(px / s + 0.5f);
}

int SDL3WindowForm::ToPixel(int pt) const
{
	float s = PointScale();
	return s == 1.0f ? pt : (int)(pt * s + 0.5f);
}

//---------------------------------------------------------------------------
// タッチ専用環境の自前タッチ→マウス変換 (2 本指タップ = 戻る)
//---------------------------------------------------------------------------
#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_ANDROID)
#define TVP_OWN_TOUCH_MOUSE 1
#endif

#ifdef TVP_OWN_TOUCH_MOUSE
namespace {
// 1 本目のマウスダウンを保留する時間。 この間に 2 本目が触れたら 2 本指ジェスチャ
const Uint32 kTouchHoldMs      = 100;
// 2 本指タップと見なす最大時間 / 1 本目の移動許容量 (ウィンドウ座標)
const Uint64 kTwoFingerTapNs   = 500ull * 1000 * 1000;
const float  kTouchSlop        = 12.0f;
// 2 本指スワイプでホイール 1 ノッチ (WHEEL_DELTA=120) とする移動量 (ウィンドウ座標)
const float  kSwipePerNotch    = 30.0f;
// 自前変換の有効/無効 (Window.enableTouchMouse)。 SDL 標準の変換は main.cpp で止める
bool         sOwnTouchMouse    = true;
Uint32       sTouchTimerEvent  = 0;

Uint32 TouchHoldTimer(void* userdata, SDL_TimerID, Uint32)
{
	// タイマースレッドからはイベントを積むだけ (処理はメインスレッドの AppEvent)
	SDL_Event e;
	SDL_zero(e);
	e.type = sTouchTimerEvent;
	e.user.windowID = (SDL_WindowID)(uintptr_t)userdata;
	SDL_PushEvent(&e);
	return 0;
}
} // namespace

void SDL3WindowForm::TouchMouseReset()
{
	mTouchMouse.active = mTouchMouse.pending = mTouchMouse.mouseDown = mTouchMouse.twoFinger = false;
	mTouchMouse.twoFingerScroll = false;
	mTouchMouse.scrollAccum = 0;
	mTouchMouse.fingers = 0;
	++mTouchMouse.generation;
}

// 保留していた左ボタン押下を送る (以後は通常のドラッグ / クリック)
void SDL3WindowForm::TouchMouseFlushPending()
{
	if (!mTouchMouse.pending) return;
	mTouchMouse.pending = false;
	mTouchMouse.mouseDown = true;
	// 押下の前にカーソルを指の位置へ動かす。 タッチはカーソルが飛び飛びに動くので、
	// 移動を送らないと onMouseMove を見て出すもの (画面端に寄せると出るメニュー等) が
	// タップでは反応しない。 SDL 標準の変換も押下前に移動を送っている
	SendMouseMessage(AM_MOUSE_MOVE, 0, 0, (int)mTouchMouse.sx, (int)mTouchMouse.sy);
	SendMouseMessage(AM_MOUSE_DOWN, mbLeft, 0, (int)mTouchMouse.sx, (int)mTouchMouse.sy);
}

void SDL3WindowForm::TouchMouseFinger(const SDL_Event& event)
{
	if (!sOwnTouchMouse || !mWindow) return;
	int ww = 0, wh = 0;
	SDL_GetWindowSize(mWindow, &ww, &wh);
	ww = ToPixel(ww); wh = ToPixel(wh);
	float wx = event.tfinger.x * ww, wy = event.tfinger.y * wh;   // ウィンドウ座標 (ピクセル)
	// サーフェス座標。 SDL_RenderCoordinatesFromWindow はレンダラの «現在の»
	// ビューポート / スケール (描画途中の状態) に依存してずれるので使わず、
	// 論理サーフェスのレターボックス (縦横同倍率・中央寄せ) を直接逆算する。
	float sx = wx, sy = wy;
	if (mFixedSurfaceWidth > 0 && mFixedSurfaceHeight > 0 && ww > 0 && wh > 0) {
		float scx = (float)ww / mFixedSurfaceWidth, scy = (float)wh / mFixedSurfaceHeight;
		float sc  = scx < scy ? scx : scy;
		sx = (wx - (ww - mFixedSurfaceWidth  * sc) * 0.5f) / sc;
		sy = (wy - (wh - mFixedSurfaceHeight * sc) * 0.5f) / sc;
	}
	if (event.type == SDL_EVENT_FINGER_DOWN)
		TVPLOG_DEBUG("touch down: norm=({:.3f},{:.3f}) win=({:.0f},{:.0f})/{}x{} surface=({:.0f},{:.0f})",
			event.tfinger.x, event.tfinger.y, wx, wy, ww, wh, sx, sy);

	switch (event.type) {
	case SDL_EVENT_FINGER_DOWN:
		++mTouchMouse.fingers;
		if (!mTouchMouse.active) {
			mTouchMouse.active = true;
			mTouchMouse.primary = event.tfinger.fingerID;
			mTouchMouse.pending = true;
			mTouchMouse.twoFinger = false;
			mTouchMouse.sx = sx; mTouchMouse.sy = sy;
			mTouchMouse.wx = wx; mTouchMouse.wy = wy;
			mTouchMouse.downNs = event.tfinger.timestamp;
			++mTouchMouse.generation;
			SendMouseMessage(AM_MOUSE_MOVE, 0, 0, (int)sx, (int)sy);   // ホバー位置合わせ
			if (!sTouchTimerEvent) sTouchTimerEvent = SDL_RegisterEvents(1);
			SDL_AddTimer(kTouchHoldMs, TouchHoldTimer,
				(void*)(uintptr_t)SDL_GetWindowID(mWindow));
		} else if (mTouchMouse.pending && !mTouchMouse.twoFinger) {
			// 保留中に 2 本目 → 左クリックは出さず 2 本指ジェスチャにする
			mTouchMouse.pending = false;
			mTouchMouse.twoFinger = true;
			mTouchMouse.twoFingerScroll = false;
			mTouchMouse.scrollAccum = 0;
		}
		break;

	case SDL_EVENT_FINGER_MOTION:
		if (event.tfinger.fingerID != mTouchMouse.primary) break;
		if (mTouchMouse.twoFinger) {
			// 2 本指で上下に動かしたらホイール (指を上へ = 下へスクロール = delta 負)。
			// スワイプになったら離したときの «戻る» は出さない。
			mTouchMouse.scrollAccum += event.tfinger.dy * wh;
			if (!mTouchMouse.twoFingerScroll) {
				if (mTouchMouse.scrollAccum * mTouchMouse.scrollAccum < kTouchSlop * kTouchSlop) break;
				mTouchMouse.twoFingerScroll = true;
				mTouchMouse.scrollAccum = 0;
			}
			int notches = (int)(mTouchMouse.scrollAccum / kSwipePerNotch);
			if (notches != 0) {
				mTouchMouse.scrollAccum -= notches * kSwipePerNotch;
				SendMouseMessage(AM_MOUSE_WHEEL, notches * 120, 0, (int)sx, (int)sy);
			}
			break;
		}
		if (mTouchMouse.pending) {
			float dx = wx - mTouchMouse.wx, dy = wy - mTouchMouse.wy;
			if (dx * dx + dy * dy < kTouchSlop * kTouchSlop) break;
			TouchMouseFlushPending();     // 動き出したら押下を確定してドラッグへ
		}
		if (mTouchMouse.mouseDown)
			SendMouseMessage(AM_MOUSE_MOVE, 0, 0, (int)sx, (int)sy);
		break;

	case SDL_EVENT_FINGER_UP:
	case SDL_EVENT_FINGER_CANCELED:
		if (mTouchMouse.fingers > 0) --mTouchMouse.fingers;
		if (mTouchMouse.twoFinger) {
			if (mTouchMouse.fingers == 0) {
				const bool tap = event.type == SDL_EVENT_FINGER_UP && !mTouchMouse.twoFingerScroll &&
					event.tfinger.timestamp - mTouchMouse.downNs <= kTwoFingerTapNs;
				TouchMouseReset();
				if (tap) {
					// 2 本指タップ = 戻る。 ESC キーとして SDL のイベントキューへ積む
					// (System.registerHotKey 等の通常のキー経路をそのまま通すため)
					TVPLOG_INFO("two-finger tap -> ESC");
					SDL_Event k;
					SDL_zero(k);
					k.key.windowID = SDL_GetWindowID(mWindow);
					k.key.key = SDLK_ESCAPE;
					k.key.scancode = SDL_SCANCODE_ESCAPE;
					k.type = SDL_EVENT_KEY_DOWN; k.key.down = true;
					SDL_PushEvent(&k);
					k.type = SDL_EVENT_KEY_UP;   k.key.down = false;
					SDL_PushEvent(&k);
				}
			}
			break;
		}
		if (event.tfinger.fingerID != mTouchMouse.primary) break;
		if (event.type == SDL_EVENT_FINGER_UP) {
			TouchMouseFlushPending();     // 保留中のタップは押下→解放を一度に送る
			if (mTouchMouse.mouseDown)
				SendMouseMessage(AM_MOUSE_UP, mbLeft, 0, (int)sx, (int)sy);
		} else if (mTouchMouse.mouseDown) {
			SendMouseMessage(AM_MOUSE_UP, mbLeft, 0, (int)mTouchMouse.sx, (int)mTouchMouse.sy);
		}
		TouchMouseReset();
		break;
	}
}
#else
void SDL3WindowForm::TouchMouseFinger(const SDL_Event&) {}
void SDL3WindowForm::TouchMouseFlushPending() {}
void SDL3WindowForm::TouchMouseReset() {}
#endif

void
SDL3WindowForm::WindowToSurface(float &x, float &y, bool fromEvent) const
{
	// SDL_Renderer 経路 (sdl DrawDevice) は SDL_SetRenderLogicalPresentation により
	// マウスイベントが SDL 側で論理座標へ換算済み。 GL 経路 (ogl / sdlogl) は
	// ウィンドウ座標のまま来るので、 描画 (TVPScaleRectToSurface) と同じ
	// レターボックス (縦横同倍率・中央寄せ) で逆変換する。
	if (!mWindow) return;
	if (mFixedSurfaceWidth <= 0 || mFixedSurfaceHeight <= 0) {
		// 論理サーフェスを固定しない (デスクトップ) 環境: サーフェス = inner のピクセル。
		// ウィンドウ座標 (ポイント) をピクセルへ直す (macOS の Retina 以外は倍率 1 で
		// 素通し)。 SDL_Renderer 経路でもイベント座標はポイントのまま届く (macOS で確認)。
		// 論理サイズは inner (ピクセル) と同じでレターボックスも無いので、 換算は
		// 倍率を掛けるだけで足りる。
		float s = PointScale();
		x *= s; y *= s;
		return;
	}
	if (SDL_Renderer *renderer = SDL_GetRenderer(mWindow)) {
		if (!fromEvent) SDL_RenderCoordinatesFromWindow(renderer, x, y, &x, &y);
		return;
	}
	int ww = 0, wh = 0;
	SDL_GetWindowSize(mWindow, &ww, &wh);
	if (ww <= 0 || wh <= 0) return;
	float sx = (float)ww / mFixedSurfaceWidth;
	float sy = (float)wh / mFixedSurfaceHeight;
	float s  = sx < sy ? sx : sy;
	x = (x - (ww - mFixedSurfaceWidth  * s) * 0.5f) / s;
	y = (y - (wh - mFixedSurfaceHeight * s) * 0.5f) / s;
}

void
SDL3WindowForm::ResizeWindow(int w, int h)
{
	if (mWindow) {
		SDL_SetWindowSize(mWindow, ToPoint(w), ToPoint(h));
		// min/max でクランプされることがあるので、要求値ではなく実サイズを
		// 基底の surface サイズ (ビューポート計算の外側サイズ) へ反映する。
		// 論理サーフェスを固定する環境 (常にフルスクリーン) ではその値を使う
		// (実サイズを流し込むと DestRect が実フレームバッファ基準になり、
		//  論理サイズで提示している分だけ拡大されてしまう)。
		int aw = w, ah = h;
		GetSurfaceSize(aw, ah);
		TTVPWindowForm::ResizeWindow(aw, ah);
	} else {
		TTVPWindowForm::ResizeWindow(w, h);
	}
}

void
SDL3WindowForm::SetCaption(const tjs_string& caption)
{
	if (mWindow) {
		std::string ncaption;
		TVPUtf16ToUtf8(ncaption, caption);
		SDL_SetWindowTitle(mWindow, ncaption.c_str());
	}
}

// 表示制御
bool 
SDL3WindowForm::GetVisible() const
{
	return mVisible;
}

void 
SDL3WindowForm::SetVisible(bool b)
{
	if (mVisible != b) {
		mVisible = b;
		if (mWindow) {
			if (mVisible) {
				// -display= 指定時、初回表示の直前に目的のディスプレイへ寄せる
				// (スクリプトが setPos した後でも拾えるようにするため。以降は
				//  ユーザがウィンドウを動かせるよう一度きりの適用とする)
				if (!mStartupDisplayApplied) {
					mStartupDisplayApplied = true;
					TVPMoveWindowToStartupDisplay(mWindow);
					// -fullscreen=yes: 最初に表示するウィンドウを全画面で出す
					// (画面が固定の機器 / キオスク用コンポジタの下で動かす場合。
					//  ゲーム側に全画面の設定が無くても画面いっぱいに出す)。
					// 2 枚目以降のウィンドウには適用しない
					static bool sStartupFullScreenApplied = false;
					if (!sStartupFullScreenApplied) {
						sStartupFullScreenApplied = true;
						tTJSVariant val;
						if (TVPGetCommandLine(TJS_W("-fullscreen"), &val) && ttstr(val) == TJS_W("yes")) {
							SetFullScreenMode(true);
						}
					}
				}
				SDL_ShowWindow(mWindow);
			} else {
				SDL_HideWindow(mWindow);
			}
		}
	}
}

//---------------------------------------------------------------------------
// モーダル表示 (Window.showModal)
//
//   SDL3 のイベントループ (SDL_AppEvent/SDL_AppIterate コールバック) は
//   ネストできないので、ここでは既存の SDL_PollEvent + Application の
//   AppEvent/AppIterate/Dispatch を自前で回すネストループを組む
//   (Elements の SDLElementsModalRunner::PumpModalLoop と同じ方式)。
//
//   他ウィンドウの入力抑止は二段構え:
//     1. SDL_SetWindowParent + SDL_SetWindowModal で OS レベルのモーダル化を
//        試みる (Windows / X11 / Wayland で有効)。
//     2. 効かない環境でも、 SDL3Application::AppEvent が
//        TTVPWindowForm::GetModalWindowForm() を見てモーダル以外の
//        ウィンドウ宛ユーザ入力を捨てるので、エンジン内での排他は保証される。
//
//   ウィンドウを複数作れない環境 (モバイル/コンソール等) では、そもそも
//   2 枚目の SDL_CreateWindow が失敗して mWindow が null になるため、
//   ここで「モーダル非対応」例外にする (呼び出し側で出さない設計にする前提)。
//---------------------------------------------------------------------------
#ifdef __EMSCRIPTEN__
// wasm メインループ (sdl3/environ/main.cpp) が定義する JSPI import。
// requestAnimationFrame を await して次フレームまでメインスタックを suspend する。
extern "C" void krkrz_jspi_wait_frame();
#endif

void
SDL3WindowForm::ShowWindowAsModal()
{
	if( !mWindow ) {
		// ウィンドウ自体が作れていない (複数ウィンドウ非対応環境など)
		TVPThrowExceptionMessage(TVPModalWindowIsNotSupported);
	}
	if( GetVisible() || in_mode_ ) {
		TVPThrowExceptionMessage(TVPCannotShowModalAreadyShowed);
	}
	if( TVPGetWindowCount() <= 1 ) {
		// 1 個しか Window が無い時はモーダル化する意味が無いのと、不具合の元
		TVPThrowExceptionMessage(TVPCannotShowModalSingleWindow);
	}

	SDL3Application *app = GetSDL3Application();
	if( !app ) TVPThrowExceptionMessage(TVPModalWindowIsNotSupported);

	// 親ウィンドウ (メインウィンドウ) を得て OS レベルのモーダル化を試みる
	SDL_Window *parent = nullptr;
	if( TTVPWindowForm *mainform = Application->MainWindowForm() ) {
		if( mainform != this ) parent = (SDL_Window*)mainform->NativeWindowHandle();
	}
	// SDL は「閉じる要求が来たウィンドウが最後のトップレベル可視ウィンドウなら
	// SDL_EVENT_QUIT を投げる」(SDL_windowevents.c)。 親付き (= 子) ウィンドウは
	// この数に入らないため、 モーダルの × を押すと「本体 1 枚しか残っていない」と
	// 判定されてアプリごと終了してしまう。 モーダル中だけ自動終了を止める。
	const char *prev_quit_hint = SDL_GetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE);
	std::string saved_quit_hint = prev_quit_hint ? prev_quit_hint : "";
	SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");

	bool os_modal = false;
	if( parent ) {
		if( SDL_SetWindowParent(mWindow, parent) ) {
			os_modal = SDL_SetWindowModal(mWindow, true);
		}
		if( !os_modal ) {
			// 環境が未対応でもエンジン内の入力抑止だけで動くので致命ではない
			TVPAddLog( ttstr(TJS_W("(info) showModal: OS-level modal is unavailable ("))
				+ ttstr(SDL_GetError()) + TJS_W("); using engine-side input blocking only.") );
		}
	}

	in_mode_ = true;
	modal_result_ = TVP_MODAL_NONE;
	PushModalWindowForm(this);

	try {
		SetVisible(true);
		SDL_RaiseWindow(mWindow);

		while( modal_result_ == TVP_MODAL_NONE ) {
			SDL_PumpEvents();
			SDL_Event ev;
			while( SDL_PollEvent(&ev) ) {
				if( ev.type == SDL_EVENT_QUIT ) {
					// 終了要求はモーダルを畳んでから外側へ回す
					modal_result_ = TVP_MODAL_CANCEL;
					SDL_PushEvent(&ev);
					break;
				}
				app->AppEvent(ev);
				if( modal_result_ != TVP_MODAL_NONE ) break;
			}
			if( modal_result_ != TVP_MODAL_NONE ) break;

			app->AppIterate();
			TVPPocketScreenIterate();
			app->SendPadEvent();
			if( !app->IsInBackground() ) app->RequestUpdate();
			app->Dispatch();
#ifdef KRKRZ_USE_REPL
			TVPDrainREPL();   // modal 中も REPL / Agent を処理する
#endif
			if( app->IsTerminated() ) modal_result_ = TVP_MODAL_CANCEL;

#ifdef __EMSCRIPTEN__
			// wasm: SDL_Delay でメインスレッドを止めるとブラウザのイベント
			// ループごと凍るので、 JSPI で次フレームまで suspend する。
			krkrz_jspi_wait_frame();
#else
			SDL_Delay(8);
#endif
		}
	} catch(...) {
		PopModalWindowForm(this);
		in_mode_ = false;
		if( os_modal ) SDL_SetWindowModal(mWindow, false);
		if( parent ) SDL_SetWindowParent(mWindow, nullptr);
		SetVisible(false);
		SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE,
			saved_quit_hint.empty() ? nullptr : saved_quit_hint.c_str());
		throw;
	}

	PopModalWindowForm(this);
	in_mode_ = false;
	if( os_modal ) SDL_SetWindowModal(mWindow, false);
	if( parent ) SDL_SetWindowParent(mWindow, nullptr);
	SetVisible(false);
	SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE,
		saved_quit_hint.empty() ? nullptr : saved_quit_hint.c_str());
}

//---------------------------------------------------------------------------
// ウィンドウの位置 / サイズ / 装飾
//
//   generic の既定はすべて空実装 (位置もサイズも 0、枠なし、常に全画面) で、
//   モバイル/コンソールのように「1 枚の全画面ウィンドウしか無い」環境を想定
//   している。 デスクトップの SDL3 では実際の SDL_Window を操作する。
//
//   SDL の window size はクライアント (描画) 領域。 吉里吉里の Window.width /
//   height は装飾込みの外側サイズなので、SDL_GetWindowBordersSize で得た枠幅を
//   足し引きして変換する (取得できない環境では枠 0 として扱う)。
//---------------------------------------------------------------------------
#if defined(SDL_PLATFORM_MACOS)
// sdl3/environ/macwindow.mm
extern bool TVPCocoaGetWindowBordersSize(SDL_Window *window, int *top, int *left, int *bottom, int *right);
#endif
// 装飾の厚み (SDL のウィンドウ座標)。 SDL3 の Cocoa バックエンドは
// SDL_GetWindowBordersSize を実装していないので、 macOS は NSWindow から求める
bool TVPGetWindowBordersSize(SDL_Window *w, int *top, int *left, int *bottom, int *right)
{
	*top = *left = *bottom = *right = 0;
	if (!w) return false;
#if defined(SDL_PLATFORM_MACOS)
	return TVPCocoaGetWindowBordersSize(w, top, left, bottom, right);
#else
	return SDL_GetWindowBordersSize(w, top, left, bottom, right);
#endif
}

namespace {
struct SDLBorders { int top = 0, left = 0, bottom = 0, right = 0; };

SDLBorders GetBorders(SDL_Window *w)
{
	SDLBorders b;
	TVPGetWindowBordersSize(w, &b.top, &b.left, &b.bottom, &b.right);
	return b;
}
} // anonymous

// ウィンドウ移動は必ず TVPSDLSetWindowPositionKeepingSize 経由で行う。
// 別 DPI のモニタへ移してもクライアントの物理ピクセルサイズを維持するため
// (src/core/doc/WindowGeometry.md §4 の DPI ポリシー)。
void
SDL3WindowForm::MoveWindowTo(int l, int t)
{
	if (!mWindow) return;
	TVPSDLSetWindowPositionKeepingSize(mWindow, l, t);
	// surface サイズ (ビューポート計算の外側サイズ) を実値へ同期する
	// (論理サーフェス固定の環境ではその値)
	int w = 0, h = 0;
	GetSurfaceSize(w, h);
	TTVPWindowForm::ResizeWindow(w, h);
}

// 位置も吉里吉里のピクセル (SDL のウィンドウ座標 × PointScale) で扱う。 サイズ・
// System.screen* / desktop* と同じ単位にして、 画面基準の配置計算を合わせるため。
void
SDL3WindowForm::SetLeft(int l)
{
	if (!mWindow) return;
	int x = 0, y = 0;
	SDL_GetWindowPosition(mWindow, &x, &y);
	MoveWindowTo(ToPoint(l), y);
}

int
SDL3WindowForm::GetLeft() const
{
	if (!mWindow) return 0;
	int x = 0, y = 0;
	SDL_GetWindowPosition(mWindow, &x, &y);
	return ToPixel(x);
}

void
SDL3WindowForm::SetTop(int t)
{
	if (!mWindow) return;
	int x = 0, y = 0;
	SDL_GetWindowPosition(mWindow, &x, &y);
	MoveWindowTo(x, ToPoint(t));
}

int
SDL3WindowForm::GetTop() const
{
	if (!mWindow) return 0;
	int x = 0, y = 0;
	SDL_GetWindowPosition(mWindow, &x, &y);
	return ToPixel(y);
}

void
SDL3WindowForm::SetPosition(int l, int t)
{
	MoveWindowTo(ToPoint(l), ToPoint(t));
}

int
SDL3WindowForm::GetWidth() const
{
	if (!mWindow) return 0;
	int w = 0, h = 0;
	SDL_GetWindowSize(mWindow, &w, &h);
	SDLBorders b = GetBorders(mWindow);
	return ToPixel(w + b.left + b.right);
}

int
SDL3WindowForm::GetHeight() const
{
	if (!mWindow) return 0;
	int w = 0, h = 0;
	SDL_GetWindowSize(mWindow, &w, &h);
	SDLBorders b = GetBorders(mWindow);
	return ToPixel(h + b.top + b.bottom);
}

void
SDL3WindowForm::SetWidth(int w)
{
	SetSize(w, GetHeight());
}

void
SDL3WindowForm::SetHeight(int h)
{
	SetSize(GetWidth(), h);
}

void
SDL3WindowForm::SetSize(int w, int h)
{
	if (!mWindow) return;
	SDLBorders b = GetBorders(mWindow);
	int cw = w - ToPixel(b.left + b.right);
	int ch = h - ToPixel(b.top + b.bottom);
	if (cw < 1) cw = 1;
	if (ch < 1) ch = 1;
	ResizeWindow(cw, ch);   // 内部の surface サイズ追跡も更新される
}

//---------------------------------------------------------------------------
// 画面比率の固定。 SDL にリサイズ時の拘束を掛ける (min=max=同じ比率)。
// 0 (未設定) のときは拘束を外す。
//---------------------------------------------------------------------------
void SDL3WindowForm::ApplyAspectLock()
{
	if (!mWindow) return;
	int aw = GetAspectLockW(), ah = GetAspectLockH();
	float r = (aw > 0 && ah > 0) ? (float)aw / (float)ah : 0.0f;
	// 一度も固定していないなら SDL に触らない。 macOS (Cocoa) は (0,0) を渡すと
	// setContentAspectRatio(0,0) になり、 枠ドラッグのリサイズやフルスクリーン解除で
	// AppKit 内部 (_adjustNeedsDisplayRegionForNewFrame) が落ちる。
	if (r == 0.0f && !mAspectApplied) return;
#if defined(SDL_PLATFORM_MACOS)
	// 同じ理由で macOS では解除も SDL に渡さない (既知の制限: 一度固定した比率は
	// ウィンドウを作り直すまで残る)。
	if (r == 0.0f) return;
#endif
	SDL_SetWindowAspectRatio(mWindow, r, r);
	mAspectApplied = (r != 0.0f);
}

// min/max は「内側 (クライアント) サイズ」基準。SDL の
// SDL_SetWindowMinimum/MaximumSize がそのままクライアント基準なので素通し
// (macOS の Retina ではポイントへ直す)。
void SDL3WindowForm::SetMinWidth(int v)  { SetMinSize(v, mMinHeight); }
void SDL3WindowForm::SetMinHeight(int v) { SetMinSize(mMinWidth, v); }
void SDL3WindowForm::SetMinSize(int w, int h)
{
	mMinWidth = w; mMinHeight = h;
	if (mWindow) SDL_SetWindowMinimumSize(mWindow, w > 0 ? ToPoint(w) : 0, h > 0 ? ToPoint(h) : 0);
}
void SDL3WindowForm::SetMaxWidth(int v)  { SetMaxSize(v, mMaxHeight); }
void SDL3WindowForm::SetMaxHeight(int v) { SetMaxSize(mMaxWidth, v); }
void SDL3WindowForm::SetMaxSize(int w, int h)
{
	mMaxWidth = w; mMaxHeight = h;
	if (mWindow) SDL_SetWindowMaximumSize(mWindow, w > 0 ? ToPoint(w) : 0, h > 0 ? ToPoint(h) : 0);
}
int SDL3WindowForm::GetMinWidth() const  { return mMinWidth; }
int SDL3WindowForm::GetMinHeight()       { return mMinHeight; }
int SDL3WindowForm::GetMaxWidth()        { return mMaxWidth; }
int SDL3WindowForm::GetMaxHeight()       { return mMaxHeight; }

//---------------------------------------------------------------------------
// 内側 (クライアント) サイズ。
//   基底はリサイズ要求値をキャッシュして返すため、min/max でクランプされたり
//   要求が通らなかったときに実サイズと食い違う。 SDL へ問い合わせて実値を返す。
//---------------------------------------------------------------------------
int
SDL3WindowForm::GetInnerWidth() const
{
	if (mFixedSurfaceWidth > 0) return mFixedSurfaceWidth;
	if (!mWindow) return TTVPWindowForm::GetInnerWidth();
	int w = 0, h = 0;
	SDL_GetWindowSize(mWindow, &w, &h);
	return ToPixel(w);
}

int
SDL3WindowForm::GetInnerHeight() const
{
	if (mFixedSurfaceHeight > 0) return mFixedSurfaceHeight;
	if (!mWindow) return TTVPWindowForm::GetInnerHeight();
	int w = 0, h = 0;
	SDL_GetWindowSize(mWindow, &w, &h);
	return ToPixel(h);
}

// SDL には「枠スタイル」という 1 つの属性は無く、枠の有無 (bordered) と
// リサイズ可否 (resizable) の組み合わせで表現する。値そのものは保持して返す。
void
SDL3WindowForm::SetBorderStyle(enum tTVPBorderStyle st)
{
	mBorderStyle = st;
	if (!mWindow) return;
	bool bordered = (st != bsNone);
	SDL_SetWindowBordered(mWindow, bordered);
	ApplyResizable();   // disableResize と合わせて反映する
	ApplyMaximizeBoxOption();
}

//---------------------------------------------------------------------------
// -maximizebox=no のとき Windows の最大化ボタンを外す。
// リサイズ (ドラッグ + aspectLock) は残したまま、タイトルバーの最大化と
// タイトルバーのダブルクリック / Win+↑ による最大化だけを封じる。
// SDL に該当 API は無いのでネイティブスタイルを直接落とす。
//---------------------------------------------------------------------------
void SDL3WindowForm::ApplyMaximizeBoxOption()
{
#if defined(_WIN32)
	if (!mWindow) return;
	static int noMaximize = -1;   // -1=未判定 (オプションは起動後不変)
	if (noMaximize < 0) {
		noMaximize = 0;
		tTJSVariant val;
		if (TVPGetCommandLine(TJS_W("-maximizebox"), &val)) {
			ttstr s(val);
			if (s == TJS_W("no")) noMaximize = 1;
		}
	}
	if (!noMaximize) return;
	HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(mWindow),
		SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
	if (!hwnd) return;
	LONG_PTR style = ::GetWindowLongPtr(hwnd, GWL_STYLE);
	if (style & WS_MAXIMIZEBOX) {
		::SetWindowLongPtr(hwnd, GWL_STYLE, style & ~WS_MAXIMIZEBOX);
		::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}
#endif
}

enum tTVPBorderStyle
SDL3WindowForm::GetBorderStyle() const
{
	return mBorderStyle;
}

//---------------------------------------------------------------------------
// ウィンドウ状態 / 矩形 / 拡張イベント (doc/WindowState.md)
//   windowEx プラグイン (Win32 専用) から本体へ移した機能の SDL 版。
//   ⚠ SDL に無いもの (枠ドラッグ中の onMoving / onResizing、onMoveSizeBegin /
//      onMoveSizeEnd、onMaximizeQuery、onPaste) は**実装できない**。
//      いずれも「OS がドラッグ中に同期で問い合わせてくる」類で SDL は通さない。
//---------------------------------------------------------------------------
bool SDL3WindowForm::GetMaximized() const
{
	if (!mWindow) return false;
	return (SDL_GetWindowFlags(mWindow) & SDL_WINDOW_MAXIMIZED) != 0;
}
bool SDL3WindowForm::GetMinimized() const
{
	if (!mWindow) return false;
	return (SDL_GetWindowFlags(mWindow) & SDL_WINDOW_MINIMIZED) != 0;
}
void SDL3WindowForm::Maximize()
{
	if (!mWindow) return;
	UpdateNormalRect();
	SDL_MaximizeWindow(mWindow);
}
void SDL3WindowForm::Minimize()
{
	if (!mWindow) return;
	UpdateNormalRect();
	SDL_MinimizeWindow(mWindow);
}
void SDL3WindowForm::ShowRestore()
{
	if (mWindow) SDL_RestoreWindow(mWindow);
}
// 通常状態のときだけ現在値を控える。最大化中に呼ばれても上書きしない
void SDL3WindowForm::UpdateNormalRect()
{
	if (!mWindow) return;
	Uint32 flags = SDL_GetWindowFlags(mWindow);
	if (flags & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN)) return;
	int l = 0, t = 0, w = 0, h = 0;
	if (!GetWindowRectScreen(l, t, w, h)) return;
	mNormalLeft = l; mNormalTop = t; mNormalWidth = w; mNormalHeight = h;
	mHasNormalRect = true;
}
bool SDL3WindowForm::GetNormalRect(int &l, int &t, int &w, int &h) const
{
	if (!mHasNormalRect) {
		// まだ一度も控えていない (= ずっと通常状態) なら現在値でよい
		return GetWindowRectScreen(l, t, w, h);
	}
	l = mNormalLeft; t = mNormalTop; w = mNormalWidth; h = mNormalHeight;
	return true;
}
// SDL_GetWindowPosition / Size はクライアント (内側) を返すので、
// 外形は装飾の厚み (SDL_GetWindowBordersSize) を足して求める
bool SDL3WindowForm::GetWindowRectScreen(int &l, int &t, int &w, int &h) const
{
	int cl = 0, ct = 0, cw = 0, ch = 0;
	if (!GetClientRectScreen(cl, ct, cw, ch)) return false;
	int top = 0, left = 0, bottom = 0, right = 0;
	// 取れない環境 (枠なし / Wayland 等) は外形 = クライアント (枠 0)
	TVPGetWindowBordersSize(mWindow, &top, &left, &bottom, &right);
	l = cl - left; t = ct - top; w = cw + left + right; h = ch + top + bottom;
	return true;
}
bool SDL3WindowForm::GetClientRectScreen(int &l, int &t, int &w, int &h) const
{
	if (!mWindow) return false;
	int x = 0, y = 0, cw = 0, ch = 0;
	SDL_GetWindowPosition(mWindow, &x, &y);
	SDL_GetWindowSize(mWindow, &cw, &ch);
	l = x; t = y; w = cw; h = ch;
	return true;
}
bool SDL3WindowForm::SetClientRectScreen(int l, int t, int w, int h)
{
	if (!mWindow) return false;
	SDL_SetWindowPosition(mWindow, l, t);
	SDL_SetWindowSize(mWindow, w, h);
	return true;
}
// ⚠ SDL にウィンドウの移動を止める口は無い (WM に任せているため)。
//    値は保持して返すが効果は無い。枠なし (bsNone) なら WM はそもそも動かさない
void SDL3WindowForm::SetMoveDisabled(bool b)
{
	mMoveDisabled = b;
}
void SDL3WindowForm::SetResizeDisabled(bool b)
{
	mResizeDisabled = b;
	ApplyResizable();
}
// borderStyle が許していて、かつ disableResize でないときだけリサイズ可
void SDL3WindowForm::ApplyResizable()
{
	if (!mWindow) return;
	bool resizable = (mBorderStyle == bsSizeable || mBorderStyle == bsSizeToolWin);
	SDL_SetWindowResizable(mWindow, resizable && !mResizeDisabled);
}
// onDeviceChanged(arrival) を投げる。入力デバイスの抜き差し
void SDL3WindowForm::FireDeviceChanged(bool arrival)
{
	if (!mDeviceChangeEnabled || !TJSNativeInstance) return;
	iTJSDispatch2 *obj = TJSNativeInstance->GetOwnerNoAddRef();
	if (!obj) return;
	tTJSVariant args[1] = { arrival };
	static ttstr evname(TJS_W("onDeviceChanged"));
	TVPPostEvent(obj, obj, evname, 0, TVP_EPT_POST | TVP_EPT_DISCARDABLE, 1, args);
}
// 拡張イベントを投げる。registerExEvent() していなければ何もしない
void SDL3WindowForm::FireExEvent(const tjs_char *name, int argc, int a0, int a1)
{
	if (!mExEventEnabled || !TJSNativeInstance) return;
	iTJSDispatch2 *obj = TJSNativeInstance->GetOwnerNoAddRef();
	if (!obj) return;
	tTJSVariant args[2];
	args[0] = (tjs_int)a0;
	args[1] = (tjs_int)a1;
	ttstr evname(name);
	TVPPostEvent(obj, obj, evname, 0, TVP_EPT_POST, argc, args);
}

void
SDL3WindowForm::SetStayOnTop(bool b)
{
	if (mWindow) SDL_SetWindowAlwaysOnTop(mWindow, b);
}

bool
SDL3WindowForm::GetStayOnTop() const
{
	if (!mWindow) return false;
	return (SDL_GetWindowFlags(mWindow) & SDL_WINDOW_ALWAYS_ON_TOP) != 0;
}

void
SDL3WindowForm::BringToFront()
{
	if (mWindow) SDL_RaiseWindow(mWindow);
}

void
SDL3WindowForm::SetFullScreenMode(bool b)
{
	if (mWindow) {
		SDL_SetWindowFullscreen(mWindow, b);
		// Wayland などではフルスクリーンの切り替えが非同期で、コンポジタが応答するまで
		// SDL_GetWindowFlags が古い値を返す。直後に GetFullScreenMode() を読むスクリプト
		// (Window.fullScreen = false の直後に fullScreen を見る等) が食い違わないよう、
		// 確定を待つ (同期的な環境ではすぐ戻る。待ちすぎたら SDL 側の既定タイムアウトで戻る)
		SDL_SyncWindow(mWindow);
	}
	// フルスクリーン解除で SDL がウィンドウスタイルを復元し WS_MAXIMIZEBOX が
	// 戻るため再適用 (非同期に復元される環境向けに LEAVE_FULLSCREEN でも呼ぶ)
	if (!b) ApplyMaximizeBoxOption();
}

bool
SDL3WindowForm::GetFullScreenMode() const
{
	if (!mWindow) return false;
	return (SDL_GetWindowFlags(mWindow) & SDL_WINDOW_FULLSCREEN) != 0;
}

void
SDL3WindowForm::GetCursorPos(tjs_int &x, tjs_int &y)
{
	// 仮想カーソルが有効ならそちらが真実 (doc/VirtualCursor.md)。 キー / パッドの
	// ナビで動かした位置も実マウスの位置もここに集約されている。
	if (VirtualCursor.Get(x, y)) return;

	float xpos = 0, ypos = 0;
	if (mWindow) {
		SDL_GetMouseState(&xpos, &ypos);
		WindowToSurface(xpos, ypos, false);   // 論理サーフェス固定環境のみ換算
	}
	// SDL_GetMouseState はウィンドウクライアント座標。 この関数の契約は
	// 「描画矩形内の座標」なので destRect オフセットを引く (SetCursorPos の逆)。
	tjs_int cx = (tjs_int)xpos, cy = (tjs_int)ypos;
	TranslateWindowToDrawArea(cx, cy);
	x = cx;
	y = cy;
}

void
SDL3WindowForm::SetCursorVisible(bool visible)
{
	// SDL のカーソル表示はプロセスグローバル (ウィンドウ単位ではない)。
	// TTVPWindowForm::SetMouseCursorState が状態変化時のみ呼んでくる。
	if (visible) SDL_ShowCursor();
	else         SDL_HideCursor();
}

void
SDL3WindowForm::SetCursorPos(tjs_int x, tjs_int y)
{
	// 実カーソルを動かす経路。 仮想位置も揃えておく。
	VirtualCursor.Set(x, y);
	if (mWindow) {
		// 引数は「描画矩形内の座標」(iTVPWindow::SetCursorPos の契約。 入力側の
		// OnMouse* が TranslateWindowToDrawArea で destRect オフセットを引いた
		// 座標で流れてくるのと対)。 SDL の warp はウィンドウクライアント座標
		// なので destRect オフセットを足し戻す (win32 実装と同じ変換)。
		// フルスクリーンのレターボックス等で destRect が (0,0) 以外のとき、
		// これが無いと warp 先がオフセット分ズレる。
		TranslateDrawAreaToWindow(x, y);
		float wx = (float)x, wy = (float)y;
		if (mFixedSurfaceWidth <= 0 || mFixedSurfaceHeight <= 0) {
			// サーフェス (ピクセル) → ウィンドウ座標 (ポイント)。 macOS の Retina 以外は等倍
			float s = PointScale();
			wx /= s; wy /= s;
		}
		SDL_WarpMouseInWindow(mWindow, wx, wy);
	}
}

void
SDL3WindowForm::SetEnableTouch( bool b )
{
	mEnableTouch = b && checkTouchDevice();
}

bool
SDL3WindowForm::GetEnableTouch() const
{
	return mEnableTouch;
}

bool
SDL3WindowForm::GetEnableTouchMouse() const
{
#ifdef TVP_OWN_TOUCH_MOUSE
	return sOwnTouchMouse;
#else
	return SDL_GetHintBoolean(SDL_HINT_TOUCH_MOUSE_EVENTS, true) == true;
#endif
}

void
SDL3WindowForm::SetEnableTouchMouse( bool b )
{
#ifdef TVP_OWN_TOUCH_MOUSE
	// SDL 標準の変換は常に止めておき (main.cpp)、 自前変換を切り替える
	sOwnTouchMouse = b;
	if (!b) TouchMouseReset();
#else
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, b ? "1" : "0");
#endif
}

extern tjs_uint16 TVPTransSDLKeyToVirtualKey(tjs_int sdlKey);

//< SDLイベント処理
bool
SDL3WindowForm::AppEvent(const SDL_Event& event)
{
#ifdef TVP_OWN_TOUCH_MOUSE
	if (sTouchTimerEvent && event.type == sTouchTimerEvent) {
		// マウスダウン保留の期限。 2 本目が来なかったので通常の押下として確定
		// (長押しも通常どおり onMouseDown が先に届く)
		TouchMouseFlushPending();
		return true;
	}
#endif
	switch (event.type) {
		case SDL_EVENT_KEYBOARD_ADDED:
		case SDL_EVENT_KEYBOARD_REMOVED: {
			// 物理キーボードの抜き差しでベースラインのテキスト入力を切り替える。
			// (家庭用機は起動後に初めてキーボードが登録されるのでここが本番)
			TVPUpdateBaselineTextInput(mWindow, mImeMode);
			break;
		}
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP: {
			int message = (event.type == SDL_EVENT_KEY_UP) ? AM_KEY_UP : AM_KEY_DOWN;
			int key = TVPTransSDLKeyToVirtualKey(event.key.key);
			// キーの取りこぼし / 変換ミスの切り分け用。 SDL が何を渡してきて
			// 仮想キーへ何に化けたかを一行で出す (-loglevel=debug)。
			TVPLOG_DEBUG("[key] {} keycode=0x{:08X} scancode={} raw=0x{:04X} "
			             "mod=0x{:04X} repeat={} -> vk={}",
			             (event.type == SDL_EVENT_KEY_UP) ? "up" : "down",
			             (unsigned)event.key.key, (int)event.key.scancode,
			             (unsigned)event.key.raw, (unsigned)event.key.mod,
			             (int)event.key.repeat, key);
			int shift = 0;
			if (event.key.mod & SDL_KMOD_SHIFT) {
				SendMessage(message, VK_SHIFT, 0);
				shift |= TVP_SS_SHIFT;
			}
			if (event.key.mod & SDL_KMOD_CTRL) {
				SendMessage(message, VK_CONTROL, 0);
				shift |= TVP_SS_CTRL;
			}
			if (event.key.mod & SDL_KMOD_ALT) {
				SendMessage(message, VK_MENU, 0);
				shift |= TVP_SS_ALT;
			}
			if (event.key.repeat) shift |= TVP_SS_REPEAT;
			SendMessage(message, key, shift);
			break;
		}
		case SDL_EVENT_TEXT_INPUT: {
			// 文字列単位のテキスト入力 (IME 確定文字列はまとまって 1 イベントで
			// 届く)。 UTF-16 へ変換して onTextInput へ流す。 Elements への転送
			// (テキスト欄 focus 時の消費) と Layer 系への互換分解配送は
			// tTJSNI_BaseWindow::OnTextInput が一括で行う (キーイベントと同じ
			// 「posted input event → dialog intercept」の経路に統一)。
			// SDL 経路では Window.onKeyPress は発火しない (onTextInput へ一斉移行)。
			const char* u8 = event.text.text;
			if (u8 && *u8) {
				tjs_int n = TVPUtf8ToWideCharString(u8, NULL);
				if (n > 0) {
					tjs_char* buf = new tjs_char[n + 1];
					TVPUtf8ToWideCharString(u8, buf);
					buf[n] = 0;
					OnTextInput(ttstr(buf));
					delete[] buf;
				}
			}
			break;
		}
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP: {
			static int buttonmap[] = {mbLeft, mbMiddle, mbRight, mbX1, mbX2};
			int button = buttonmap[event.button.button-1];
			int message = (event.type == SDL_EVENT_MOUSE_BUTTON_UP) ? AM_MOUSE_UP : AM_MOUSE_DOWN;
			int shift = 0;
			int mod = SDL_GetModState();
			if (mod & SDL_KMOD_SHIFT) shift |= TVP_SS_SHIFT;
			if (mod & SDL_KMOD_CTRL) shift |= TVP_SS_CTRL;
			if (mod & SDL_KMOD_ALT) shift |= TVP_SS_ALT;
			// ダブルクリックは win32 の WM_*BUTTONDBLCLK と同じ順序で
			// (dblclick → down) 流す。generic 側で onDoubleClick を発火し、
			// 続く up での onClick を抑止する。
			float bx = event.button.x, by = event.button.y;
			WindowToSurface(bx, by, true);
			if (message == AM_MOUSE_DOWN && event.button.clicks >= 2) {
				SendMouseMessage(AM_MOUSE_DBLCLK, button, shift, bx, by);
			}
			SendMouseMessage(message, button, shift, bx, by);
			break;
		}
		case SDL_EVENT_MOUSE_MOTION: {
			int shift = 0;
			int mod = SDL_GetModState();
			if (mod & SDL_KMOD_SHIFT) shift |= TVP_SS_SHIFT;
			if (mod & SDL_KMOD_CTRL) shift |= TVP_SS_CTRL;
			if (mod & SDL_KMOD_ALT) shift |= TVP_SS_ALT;
			float mx = event.motion.x, my = event.motion.y;
			WindowToSurface(mx, my, true);
			SendMouseMessage(AM_MOUSE_MOVE, 0, shift, mx, my);
			break;
		}
		case SDL_EVENT_MOUSE_WHEEL: {
			int shift = 0;
			int mod = SDL_GetModState();
			if (mod & SDL_KMOD_SHIFT) shift |= TVP_SS_SHIFT;
			if (mod & SDL_KMOD_CTRL) shift |= TVP_SS_CTRL;
			if (mod & SDL_KMOD_ALT) shift |= TVP_SS_ALT;
			float x, y;
			SDL_GetMouseState(&x, &y);
			WindowToSurface(x, y, false);
			// SDL3 の wheel.y はノッチ単位 (±1.0、 精密ホイールは小数)。
			// TJS の onMouseWheel delta は win32 WHEEL_DELTA (±120) 単位
			// なので換算する。 小数分は残差として持ち越し、 精密ホイールの
			// 微小デルタも積もれば届くようにする。
			mWheelAccum += event.wheel.y * 120.0f;
			int delta = (int)mWheelAccum;
			if (delta != 0) {
				mWheelAccum -= delta;
				SendMouseMessage(AM_MOUSE_WHEEL, delta, shift, (int)x, (int)y);
			}
			break;
		}
		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED:
		case SDL_EVENT_FINGER_MOTION: {
			TouchMouseFinger(event);
			if (event.type == SDL_EVENT_FINGER_CANCELED) break;
			if (mEnableTouch) {
				int type = (event.type == SDL_EVENT_FINGER_UP) ? AM_TOUCH_UP :
						(event.type == SDL_EVENT_FINGER_DOWN) ? AM_TOUCH_DOWN : AM_TOUCH_MOVE;
				float x = event.tfinger.x * mSurfaceWidth; // Convert to pixels
				float y = event.tfinger.y * mSurfaceHeight; // Convert to pixels
				float c = event.tfinger.pressure; // Pressure
				int id = event.tfinger.fingerID; // Finger ID
				tjs_uint64 tick = event.tfinger.timestamp; // Timestamp in nanoseconds
				SendTouchMessage(type, x, y, c, id, tick);
			}
			break;
		}
		case SDL_EVENT_WINDOW_CLOSE_REQUESTED: {
			TVPLOG_DEBUG("Window close requested");
			// modal dialog 表示中でも Close 要求はゲーム側 (onCloseQuery) へ
			// 届ける。 KAG 側は askOnClose なら Elements の終了確認モーダルを
			// さらに上へ重ねて表示し、 確定するまで実際には閉じない
			// (super.onCloseQuery(false) でキャンセルされる)。
			// 旧実装はモーダル表示中ここで握り潰していた (「dialog 側で意図的に
			// close するまで閉じられない」ガード) が、 boot ランチャーや
			// grabFocus メニュー表示中に × が無反応になるため撤廃 (2026-08-06)。
			// モーダル多重 (ランチャー上の終了確認等) は manager の複数
			// インスタンス + nested pump で成立する。
			Close();
			break;
		}
#if defined(SDL_PLATFORM_MACOS)
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			// 倍率の違うディスプレイへ移ると、 ポイントのサイズが同じでも吉里吉里から
			// 見える inner (ピクセル) が変わるので、 リサイズとして通知する
			SendMessage(AM_DISPLAY_RESIZE, event.window.data1, event.window.data2);
			break;
#endif
		case SDL_EVENT_WINDOW_RESIZED: {
			int w = event.window.data1;
			int h = event.window.data2;
			TVPLOG_DEBUG("Window resized: {}x{}", w, h);
			SendMessage(AM_DISPLAY_RESIZE, w, h);
			UpdateNormalRect();
			break;
		}
		//-- 拡張イベント (doc/WindowState.md)。registerExEvent() したときだけ飛ぶ
		case SDL_EVENT_WINDOW_MOVED: {
			UpdateNormalRect();
			FireExEvent(TJS_W("onMove"), 2, ToPixel(event.window.data1), ToPixel(event.window.data2));
			break;
		}
		case SDL_EVENT_WINDOW_RESTORED:
			UpdateNormalRect();
			break;
		case SDL_EVENT_WINDOW_MINIMIZED:
			FireExEvent(TJS_W("onMinimize"));
			break;
		case SDL_EVENT_WINDOW_MAXIMIZED:
			FireExEvent(TJS_W("onMaximize"));
			break;
		case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: {
			// -dpiscaling=yes では拡大率が変わると吉里吉里から見える inner (仮想ピクセル) が
			// 変わるので、 リサイズとして通知する
			if (TVPSDLDpiScalingEnabled()) SendMessage(AM_DISPLAY_RESIZE, 0, 0);
			// SDL は倍率で持っているので 96dpi 基準へ直して渡す (Win32 版と揃える)
			float sc = mWindow ? SDL_GetWindowDisplayScale(mWindow) : 1.0f;
			int dpi = (int)(96.0f * (sc > 0.0f ? sc : 1.0f));
			FireExEvent(TJS_W("onDPIChanged"), 2, dpi, dpi);
			break;
		}
		case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
		case SDL_EVENT_DISPLAY_ADDED:
		case SDL_EVENT_DISPLAY_REMOVED:
		case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
			FireExEvent(TJS_W("onDisplayChanged"));
			break;
		//-- 入力デバイスの抜き差し (registerDeviceChange() したときだけ飛ぶ)
		case SDL_EVENT_JOYSTICK_ADDED:
		case SDL_EVENT_GAMEPAD_ADDED:
			FireDeviceChanged(true);
			break;
		case SDL_EVENT_JOYSTICK_REMOVED:
		case SDL_EVENT_GAMEPAD_REMOVED:
			FireDeviceChanged(false);
			break;
		case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: {
			// スタイル復元で最大化ボタンが戻るのを抑える (SetFullScreenMode 参照)
			ApplyMaximizeBoxOption();
			break;
		}
	}
	return true;
}

#ifdef TVP_USE_OPENGL

// ----------------------------------------------------
// OpenGLコンテキスト実装
// ----------------------------------------------------

class SDL3GLContext : public iTVPGLContext
{
private:
	SDL_Window *mWindow;
	SDL_GLContext mGLContext;
	bool mOwned;      ///< このラッパが mGLContext を所有し破棄する責任を持つか (分離コンテキスト時 true)
	int mRefCount;    ///< 分離コンテキスト用の参照カウント (mOwned 時のみ有効)

public:
	// separateShared=false: 画面デバイス用。ウィンドウの「主コンテキスト」(一度だけ確定して
	//   キャッシュされる。TVPGetOrCreateMainGLContext 参照) を返す。破棄しない
	//   (mOwned=false, Release は no-op)。★カレントを直接採用しないのが要点
	//   (compositor の分離コンテキストを誤採用して黒画面になるのを防ぐ)。
	// separateShared=true: オフスクリーン合成 (GLCompositor) 用。画面デバイスと FBO/GL
	//   ステートを共有して黒画面になるのを避けるため、専用の GL コンテキストを生成する。
	//   現在のコンテキストがあればそれと共有グループにし (SDL_GL_SHARE_WITH_CURRENT_CONTEXT。
	//   テクスチャ/シェーダ等のリソースは共有、FBO/VAO 等コンテナは独立)、生成後は
	//   直前のカレントコンテキストへ戻して画面デバイスの状態を乱さない。このラッパが
	//   所有し Release() で破棄する。
	SDL3GLContext(SDL_Window *window, bool separateShared)
	: mWindow(window), mGLContext(nullptr), mOwned(false), mRefCount(1)
	{
#ifdef __EMSCRIPTEN__
		// WebGL は 1 ウィンドウ (canvas) に 1 コンテキストしか作れないので、分離コンテキストは
		// 作らず主コンテキストを使う (GLCompositor は自前の FBO に描くので画面とは混ざらない)
		separateShared = false;
#endif
		if (separateShared) {
			SDL_GLContext prev = SDL_GL_GetCurrentContext();
			// 現在のコンテキストがあれば共有グループにする (無ければ単独コンテキスト)
			SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, prev ? 1 : 0);
			mGLContext = TVPCreateGLContextWithFallback(mWindow);  // 生成すると mGLContext がカレントになる
			if (!mGLContext) TVPLOG_ERROR("SDL_GL_CreateContext (compositor) failed: {}", SDL_GetError());
			// 後続の画面コンテキスト生成に共有属性が波及しないよう戻す
			SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
			// 直前のコンテキストを復帰し、画面デバイスの想定を乱さない
			if (prev) SDL_GL_MakeCurrent(mWindow, prev);
			mOwned = (mGLContext != nullptr);
		} else {
			// ウィンドウの主コンテキストを取得 (初回のみ確定・以降キャッシュ)。
			// カレント (=compositor の分離コンテキストの可能性) をそのまま採らない。
			mGLContext = TVPGetOrCreateMainGLContext(mWindow);
			// 画面用は従来どおり破棄しない (mOwned=false)
		}
	}

	int Release()
	{
		if (!mOwned) return 0;   // 画面用: 従来どおり no-op (主コンテキストは破棄しない)
		if (--mRefCount == 0) {
			if (mGLContext) {
				SDL_GL_DestroyContext(mGLContext);
				mGLContext = nullptr;
			}
			delete this;
			return 0;
		}
		return mRefCount;
	}

	void *NativeWindow() 
	{
		return mWindow;
	}

	void GetSurfaceSize(int *width, int *height) 
	{
		if (mWindow) {
			// GL の描画バッファの実サイズ (glViewport 等の基準)。 高解像度ウィンドウ
			// (iOS の Retina 等) では論理サイズ (SDL_GetWindowSize) と異なる
			SDL_GetWindowSizeInPixels(mWindow, width, height);
		}
	}

	void MakeCurrent() 
	{
		if (mWindow && mGLContext) {
			SDL_GL_MakeCurrent(mWindow, mGLContext);
		}
	}

	void Swap() 
	{
		if (mWindow) {
			SDL_GL_SwapWindow(mWindow);
		}
	}

	void SetWaitVSync(bool waitVSync) {
		if (mWindow) {
			SDL_GL_MakeCurrent(mWindow, mGLContext);
			SDL_GL_SetSwapInterval(waitVSync ? 1 : 0);
		}
	}
};

iTVPGLContext *iTVPGLContext::GetContext(void *nativeWindow, bool separateShared)
{
	return new SDL3GLContext((SDL_Window*)nativeWindow, separateShared);
}

void* TVPGLGetProcAddress(const char * procname) 
{
	return (void*)SDL_GL_GetProcAddress(procname);
}

#endif
