#include "tjsCommHead.h"
#include "CharacterSet.h"
#include "EventIntf.h"
#include "LogIntf.h"
#include "SysInitIntf.h"
#include "SystemIntf.h"
#include "LicenseIntf.h"     // TVPCheckPrintLicense (-license)
#include "SysInitImpl.h"     // TVPCheckPrintDataPath (-printdatapath)
#include "../base/PocketScreenWindow.h"   // ゲーム中に開く本体の画面
#include "AboutPage.h"       // TVPCheckAboutPage (-about)
#ifdef KRKRZ_USE_REPL
#include "REPL.h"
#endif
// tjsDebuggerCore.h は DAP 関数 (TVPCreateDAP 等) も宣言する。 DAP は REPL とは
// 独立に有効化できる (KRKRZ_ENABLE_DAP) ので、 REPL=OFF + DAP=ON でも include する。
#if defined(KRKRZ_USE_REPL) || defined(KRKRZ_ENABLE_DAP)
#include "tjsDebuggerCore.h"
#endif
#include "WinConsole.h"
#include "GlobalAllocStats.h"   // SDL_SetMemoryFunctions wrapper の入口
#include "app.h"
#include "BootError.h"   // 起動失敗の報告 / -boottest

#include "UserConfig.h"   // -userconf (Elements の有無に関係なく使う)

// wasm (Emscripten) では SDL_MAIN_USE_CALLBACKS を使わない。
// この方式は内部で emscripten_set_main_loop を使うが、そのコールバックは JSPI で
// promising されないため、モーダルダイアログの同期待機ループ (SDLElementsModalRunner
// の PumpModalLoop) から JSPI で「メインスレッドを返しつつ待つ」ことができない
// (SuspendError になる)。代わりに、自動で promising される自前 main() の while
// ループで SDL_AppInit/AppEvent/AppIterate/AppQuit を駆動する (下方 __EMSCRIPTEN__
// ブロック)。これによりモーダルのネストループからも JSPI 待機が成立する。
#ifndef __EMSCRIPTEN__
#define SDL_MAIN_USE_CALLBACKS
#include <SDL3/SDL_main.h>
#else
#include <SDL3/SDL_init.h>   // SDL_AppResult / SDL_App* コールバック型
#include <SDL3/SDL_events.h>
#include <emscripten.h>
#endif

#include <algorithm>
#include <string>
#include <vector>
#include <SDL3/SDL_filesystem.h>  // SDL_GetBasePath / SDL_GetPathInfo (ANGLE)
#include <SDL3/SDL_hints.h>

// 最後に押されたパッドをメインパッドにする
// 0: 無効 (旧挙動: 最初に認識されたパッドを保持、それが切断されない限り別パッドに
//          切り替わらない)
// 1: 有効 (現在の既定。ボタン or タッチパッド DOWN が来たパッドを以後のメインとする)
//
// 複数パッド対応は別課題。本機能はあくまで「1 枚のメインパッドを最後に触ったものに
// 追従させる」だけ。ボタン入力ベースなのでスティックドリフトでは切り替わらない。
#ifndef USE_LAST_PUSHDOWN_PAD
#define USE_LAST_PUSHDOWN_PAD 1
#endif

SDL_Joystick *joystick = NULL;
int gamepad_count = 0;

// 接続中に「開いている」全ゲームパッド。物理 index (接続順) はこの並び。
// SDL はここに登録 (= SDL_OpenGamepad) したパッドのボタンイベントしか生成しない
// ため、複数パッドを扱うには全機を開いたまま保持する。論理層 (0=最後に操作した
// パッド / 1..N=実パッド) と last-operated 追従は tTVPPadManager が担う。
static std::vector<SDL_Gamepad *> g_open_gamepads;

// tTVPPadManager (物理プロバイダ = SDL3Application) から参照する物理パッドアクセス。
SDL_Gamepad *TVPGetOpenGamepad(int idx)
{
    if (idx < 0 || idx >= (int)g_open_gamepads.size()) return nullptr;
    return g_open_gamepads[idx];
}
int TVPGetOpenGamepadCount()
{
    return (int)g_open_gamepads.size();
}

// 追加のゲームパッドマッピング (resource の gamecontrollerdb.txt) を登録する。
// sdl3/environ/pad.cpp。初回のみ実際に読み込む。
extern void InitPadMapping();

// which のパッドを (未オープンなら) 開いて g_open_gamepads に登録し、ハンドルを返す。
// 既に開いていれば同じハンドルを返す (再オープンによる refcount 増加を避ける)。
static SDL_Gamepad *EnsureGamepadOpen(SDL_JoystickID which)
{
    // マッピングはパッドを開く前に登録しておく必要がある
    // (開いた後に足しても、そのパッドの割り当てには反映されない)。
    InitPadMapping();

    SDL_Gamepad *gp = SDL_GetGamepadFromID(which);
    if (!gp) {
        gp = SDL_OpenGamepad(which);
        if (!gp) {
            SDL_Log("Failed to open gamepad ID %u: %s",
                    (unsigned int) which, SDL_GetError());
            return nullptr;
        }
    }
    if (std::find(g_open_gamepads.begin(), g_open_gamepads.end(), gp)
            == g_open_gamepads.end()) {
        g_open_gamepads.push_back(gp);
    }
    return gp;
}

// ジョイパッドの論理アクセサ (GetJoypadType / GetJoypadCount / HasJoypad /
// RumbleGamepad / StopRumbleGamepad / GetPadState / GetPadAxis) は tTVPApplication
// 基底が tTVPPadManager へ委譲する。SDL3Application は物理プロバイダ
// (iTVPPhysicalPadProvider) を sdl3/environ/pad.cpp で実装する。

static void ShowGamepadInfo(const char *state)
{
    SDL_JoystickID *ids = SDL_GetGamepads(&gamepad_count);
    if (gamepad_count == 0) {
        SDL_Log("%s:No gamepads connected", state);
    } else {
        SDL_Log("%s:Connected gamepads:", state);
        for (int i = 0; i < gamepad_count; ++i) {
            SDL_Gamepad *gp = SDL_OpenGamepad(ids[i]);
            if (gp) {
                SDL_Log("Gamepad ID %u: %s", ids[i], SDL_GetGamepadName(gp));
                SDL_CloseGamepad(gp);
            } else {
                SDL_Log("Failed to open gamepad ID %u: %s", ids[i], SDL_GetError());
            }
        }
        SDL_free(ids);
    }
}

// 接続機器の抜き差しへの追従。 開いたハンドルの開け閉めと接続数の数え直しを
// 行う。 モーダルの nested pump (SDLElementsModalRunner) は SDL_AppEvent を
// 通らないので、 そちらからも同じ順でここを通す必要がある。 通らないと
// モーダル中に抜いたパッドのハンドルが残り、 接続数も古いままになって
// 操作不能になる。
void TVPProcessDeviceSDLEvent(const SDL_Event *event)
{
    switch (event->type) {
    case SDL_EVENT_WINDOW_SHOWN:
        // ウィンドウが表示されたときの処理
        {
            SDL_Window *window = SDL_GetWindowFromEvent(event);
            if (window) {
                SDL_Log("Window shown: %s", SDL_GetWindowTitle(window));
            }
            ShowGamepadInfo("window show"); // Show connected gamepads info
        }
        break;
    
    case SDL_EVENT_JOYSTICK_ADDED:
        /* this event is sent for each hotplugged stick, but also each already-connected joystick during SDL_Init(). */
        if (joystick == NULL) {  /* we don't have a stick yet and one was added, open it! */
            joystick = SDL_OpenJoystick(event->jdevice.which);
            if (!joystick) {
                SDL_Log("Failed to open joystick ID %u: %s", (unsigned int) event->jdevice.which, SDL_GetError());
            }
        } else {
            SDL_Log("Joystick already opened, ignoring additional add event for ID %u", (unsigned int) event->jdevice.which);
        }
        break;
    
    case SDL_EVENT_JOYSTICK_REMOVED:
        if (joystick && (SDL_GetJoystickID(joystick) == event->jdevice.which)) {
            SDL_CloseJoystick(joystick);  /* our joystick was unplugged. */
            joystick = NULL;
        }
        break;
    
    case SDL_EVENT_GAMEPAD_ADDED:
        /* this event is sent for each hotplugged stick, but also each already-connected joystick during SDL_Init(). */
        // 全ゲームパッドを開いたまま保持する (開いていないパッドは SDL がボタン
        // イベントを生成せず、「最後に押したパッドへ切替」が効かないため)。
        {
            // 接続された全ゲームパッドを開いて保持する。論理層 (active/last-operated)
            // は tTVPPadManager が毎フレームのポーリングで追従する。
            EnsureGamepadOpen(event->gdevice.which);
        }
        ShowGamepadInfo("added"); // Show connected gamepads info
        break;

    case SDL_EVENT_GAMEPAD_REMOVED:
        {
            SDL_JoystickID which = event->gdevice.which;
            // 保持リストから該当ハンドルを探して除去 + クローズ (SDL の削除後 ID
            // 検索に頼らず、開済みハンドルの instance id を突き合わせる)。
            // active の再選択は tTVPPadManager が次フレームのポーリングで行う。
            for (auto it = g_open_gamepads.begin(); it != g_open_gamepads.end(); ++it) {
                if (SDL_GetGamepadID(*it) == which) {
                    SDL_CloseGamepad(*it);
                    g_open_gamepads.erase(it);
                    break;
                }
            }
        }
        ShowGamepadInfo("removed"); // Show connected gamepads info
        break;
    default:
        break;
    }
}

#if defined(SDL_PLATFORM_IOS)
#include <pthread.h>
#include <unistd.h>
#include <stdlib.h>
//---------------------------------------------------------------------------
// iOS: メインスレッド以外からの exit() で静的破棄に入らせない
//
// OS がアプリを終了させるとき (デバイスのシャットダウン等) は、
// applicationWillTerminate (= SDL_EVENT_TERMINATING) のあと、 UIKit が
// BackBoard との XPC 接続切断の通知スレッドから exit() を呼ぶことがある。
// このときメインスレッドはまだ SDL_AppQuit (TVPSystemUninit) を実行中で、
// 別スレッドの exit() による静的オブジェクトの破棄 (__cxa_finalize) と
// 重なってデータ競合になり落ちる (tTJSMessageHolder の破棄などで NULL 参照)。
//
// atexit ハンドラは、 それより前に構築済みの静的オブジェクトの破棄より先に
// 呼ばれる。 そこでメインスレッド以外から来た exit() は _exit で即終了させる。
// 後始末 (セーブ等) は TERMINATING の処理でメインスレッドが済ませている前提。
// メインスレッドからの exit (通常終了 / System.exit) は従来どおり進める。
// 遅れて構築された関数内 static より先に走るよう、 TERMINATING 受信時にも
// 登録し直す (二重に呼ばれても害はない)。
//---------------------------------------------------------------------------
static void TVPAtExitFromOtherThread()
{
    if (!pthread_main_np()) {
        _exit(0);
    }
}
static void TVPRegisterAtExitFromOtherThread()
{
    atexit(TVPAtExitFromOtherThread);
}
#endif

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    switch (event->type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS; // アプリを正常終了
    
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        // バックグラウンドに入る前に描画を停止
        {
            SDL3Application *app = static_cast<SDL3Application *>(appstate);
            if (app) {
                SDL_Log("App will enter background");
                app->SetInBackground(true);
            }
        }
        break;

    case SDL_EVENT_DID_ENTER_BACKGROUND:
        // バックグラウンドに完全に入った（リソース解放などに使う）
        SDL_Log("App did enter background");
        break;

    case SDL_EVENT_WILL_ENTER_FOREGROUND:
        // フォアグラウンドに戻る直前（リソース再取得準備）
        SDL_Log("App will enter foreground");
        break;

    case SDL_EVENT_DID_ENTER_FOREGROUND:
        // フォアグラウンドに戻ったら描画を再開
        {
            SDL3Application *app = static_cast<SDL3Application *>(appstate);
            if (app) {
                SDL_Log("App did enter foreground");
                app->SetInBackground(false);
            }
        }
        break;

    case SDL_EVENT_LOW_MEMORY:
        // メモリ不足警告 - キャッシュ解放等を行う。
        // P4 で MAX → MINIMIZE に降格 (doc/legacy/ImagePreloadAndCache.md §18.2 C)。
        // pinned (UI 等) は残し transient のみ全消しする。
        // OOM 一歩手前なので解放はするが、復帰時の UI 再ロードコストは避けたい。
        SDL_Log("Low memory warning - releasing transient caches");
        TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MINIMIZE);
        break;

    case SDL_EVENT_LOCALE_CHANGED:
        // ロケール変更
        SDL_Log("Locale changed");
        break;

    case SDL_EVENT_SYSTEM_THEME_CHANGED:
        // システムテーマ変更（ダーク/ライトモード）
        SDL_Log("System theme changed");
        break;

    case SDL_EVENT_TERMINATING:
        // OS からの終了通知。 後始末をしたうえで、 ここで必ずループを終える。
        // 以前は break していたためアプリが動き続け、 CS 機ではシステムが
        // 「終了中」の表示のまま待ち続けていた。
        {
#if defined(SDL_PLATFORM_IOS)
            TVPRegisterAtExitFromOtherThread();
#endif
            TVPFireOnApplicationTerminating();
            SDL3Application *app = static_cast<SDL3Application *>(appstate);
            if (app) {
                app->OnTerminatingEnd();
            }
        }
        return SDL_APP_SUCCESS;

    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_JOYSTICK_ADDED:
    case SDL_EVENT_JOYSTICK_REMOVED:
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
        TVPProcessDeviceSDLEvent(event);
        break;


    }
	SDL3Application *app = static_cast<SDL3Application *>(appstate);	
	if (app) {
		return app->AppEvent(*event); // イベントを処理
	}
	return SDL_APP_CONTINUE; // イベントを無視
}

extern void InitAudioSystem();
extern void DoneAudioSystem();

extern void DoneStorageSystem();

// 機種別グローバル初期化処理（実体は各プラットフォーム別の app ファイルで定義）
extern void TVPAppInit(int argc, char *argv[]);

//---------------------------------------------------------------------------
// SDL_Init に失敗したときだけ、 起動失敗の表示を利用者の言語で出すために
// メッセージ資材をその場で読む。 普段はアプリ本体の準備 (TVPStartup →
// InitArgs → InitPath) とメッセージの読込みを SDL_Init の後で行うが、
// どれも SDL の初期化を必要としないので、 ここで先に走らせても表示には
// 足りる。 起動はこのあと打ち切るので、 作ったアプリ本体は片付けない
// (appstate には渡さないので SDL_AppQuit も触らない)。
// 途中で失敗したら何もしない (BootError が日英並記の文で出す)。
//---------------------------------------------------------------------------
static void TVPLoadMessagesForBootFailure(int argc, char *argv[])
{
	try {
		TVPStartup();
		SDL3Application *app = GetSDL3Application();
		app->InitArgs(argc, argv);
		if (!app->InitPath()) return;
		app->LoadMessageResource();
	} catch (...) {
	}
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
#ifdef KRKRZ_SDLMEMORY_STAT
    // SDL3 内部の malloc/calloc/realloc/free を本体の Sdl collector に redirect。
    // SDL_Init / SDL_LogInfo 等あらゆる SDL 関数より前で差し替える必要がある
    // (それ以降に呼ばれた SDL alloc を全部捕捉するため)。失敗しても致命傷
    // ではないので戻り値は無視。fallback path も用意してあるので、抜け漏れ
    // が一部あっても crash はしない。
    //
    // KRKRZ_SDLMEMORY_STAT=OFF (デフォルト) では SDL のデフォルトアロケータを
    // そのまま使う。家庭用機等で SDL_SetMemoryFunctions が動作しない/問題を起こす
    // 環境への対応。
    SDL_SetMemoryFunctions(&TVPGlobalAllocStats::SdlMalloc,
                           &TVPGlobalAllocStats::SdlCalloc,
                           &TVPGlobalAllocStats::SdlRealloc,
                           &TVPGlobalAllocStats::SdlFree);
#endif

    // Windows で GUI サブシステム化した場合、親シェルのコンソールに attach して
    // stdout/stderr (ログ出力) と REPL の stdin を可視化する。
    // 非 Windows / 既にコンソールを持っている場合は no-op。
    TVPAttachWindowsConsole();

    // ログレベル設定
#ifdef MASTER
    TVPLogInit(TVPLOG_LEVEL_WARNING);
#else
    {
#ifdef NDEBUG
        TVPLogLevel logLevel = TVPLOG_LEVEL_INFO;
#else
        TVPLogLevel logLevel = TVPLOG_LEVEL_DEBUG;
#endif
        // -loglevel=<level> をパース。値は大文字小文字どちらでも受け付ける。
        // VERBOSE のログは既定ではコンパイル時に外れる (LogIntf.h の TVPLOG_LEVEL)。
        const char *prefix = "-loglevel=";
        const size_t prefix_len = strlen(prefix); // 10
        auto eq_icmp = [](const char *a, const char *b) {
            for (; *a && *b; ++a, ++b) {
                char ca = (*a >= 'a' && *a <= 'z') ? (*a - 'a' + 'A') : *a;
                char cb = (*b >= 'a' && *b <= 'z') ? (*b - 'a' + 'A') : *b;
                if (ca != cb) return false;
            }
            return *a == '\0' && *b == '\0';
        };
        for (int i = 1; i < argc; i++) {
            if (strncmp(argv[i], prefix, prefix_len) != 0) continue;
            const char *level = argv[i] + prefix_len;
            if (eq_icmp(level, "ERROR")) {
                logLevel = TVPLOG_LEVEL_ERROR;
            } else if (eq_icmp(level, "WARNING")) {
                logLevel = TVPLOG_LEVEL_WARNING;
            } else if (eq_icmp(level, "INFO")) {
                logLevel = TVPLOG_LEVEL_INFO;
            } else if (eq_icmp(level, "DEBUG")) {
                logLevel = TVPLOG_LEVEL_DEBUG;
            } else if (eq_icmp(level, "VERBOSE")) {
                logLevel = TVPLOG_LEVEL_VERBOSE;
            }
            break;
        }
        TVPLogInit(logLevel);
    }
#endif

    // -boottest=<stage> の読み取り。 SDL_Init より前に効かせる必要があるので
    // argv を直接見る (.cf からは読めない)。
    TVPParseBootTestArg(argc, argv);

    // 各機種別のグローバル初期化処理を呼び出す SDL_Init より前のタイミング
    TVPAppInit(argc, argv);

    // 「最後のトップレベルウィンドウに閉じる要求が来たら SDL_EVENT_QUIT も投げる」
    // という SDL の既定を切る。 これが有効だと、 ウィンドウの × を押したときに
    // SDL_EVENT_WINDOW_CLOSE_REQUESTED と SDL_EVENT_QUIT が両方積まれ、
    // 前者から始まった onCloseQuery (終了確認ダイアログ) の最中に後者が
    // SDL_AppEvent へ届いて無条件終了してしまう ("いいえ" を選べない)。
    // 終了は onCloseQuery の結果を受けた Application->Terminate() 経由
    // (SDL_AppIterate の IsTerminated) で行うので、 自動 QUIT は不要。
    // 外部要因の QUIT (OS のログオフ等) は従来どおり SDL_AppEvent が処理する。
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");

#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_ANDROID)
    // タッチ→マウス変換はエンジン側で行う (2 本指タップ = 戻る と両立させるため。
    // SDL3WindowForm::TouchMouseFinger)。 SDL 標準の変換は止める。
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
#endif
    {
        bool initOk = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO);
        if (initOk && TVPIsBootTestStage("sdlinit")) {
            // 人工的に失敗させて、 エラー表示の出かたを確かめる
            SDL_SetError("forced by -boottest=sdlinit");
            initOk = false;
        }
        if (!initOk) {
            // ここで黙って落ちると、 利用者からは「ランチャーから起動しても
            // 何も出ない」としか見えない。 必ず画面に出してから終わる。
            std::string detail;
            detail += "SDL error: ";
            detail += SDL_GetError();
            detail += "\n";
            detail += "video: " + TVPDescribeVideoDrivers() + "\n";
            detail += "overlays: " + TVPGetLoadedOverlayModules();
            // 表示の文言は利用者の言語で出したいが、 メッセージ資材は普段
            // SDL_Init の後に読む。 失敗したときだけここで読む (普段の起動順は
            // 変えない)。 読めなければ BootError 側の日英並記になる。
            TVPLoadMessagesForBootFailure(argc, argv);
            TVPReportBootFailure("E-SDLINIT-01",
                "SDL_Init(VIDEO|GAMEPAD|AUDIO) failed", detail,
                tTVPBootHint::SDLInit);
            return SDL_APP_FAILURE;
        }
    }
    //SDL_AddGamepadMappingsFromFile("gamecontrollerdb.txt");

#ifdef TVP_USE_OPENGL
	// OpenGLESコンテキストの設定
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
#endif

    // resource:// などの追加ストレージシステム初期化のため先に呼び出す
    TVPStartup();

    SDL3Application *app = GetSDL3Application();
    app->SetTitle(TJS_W("krkrz"));
	app->InitArgs(argc, argv);

    if (!app->InitPath()) {
        TVPLOG_ERROR("Failed to initialize paths");
        delete app;
        return SDL_APP_FAILURE;
    }

    app->AppInit();

	// メッセージ資材を先に読む。音声の初期化 (InitMiniAudio) が起動オプション
	// (-soundpoolsize 等) を読み、そこで設定ファイルの解析が走るため、その前に
	// 済ませておかないと解析中のログがメッセージ ID のまま出る (WINVER の
	// TVPStartup → TVPLoadMessage と同じ順)。失敗時は InitializeApplication が
	// 読み直してエラーにする。
	try { app->LoadMessageResource(); } catch (...) {}

	// -printdatapath : データ保存場所を標準出力へ出して終了する (WINVER と同じ)。
	// 音声やスクリプトエンジンを立ち上げる前に済ませる
	if (TVPCheckPrintDataPath()) {
		delete app;
		return SDL_APP_SUCCESS;
	}

	InitAudioSystem();

	// アプリ初期化
	if (!app->InitializeApplication()) {
		// `-userconf` (設定画面) を実行して終えた場合は graceful exit。
		if (TVPGetUserConfigExitFlag()) {
			delete app;
			DoneAudioSystem();
			return SDL_APP_SUCCESS;
		}
		TVPLOG_ERROR("failed to initialize application");
        delete app;
        DoneAudioSystem();
        return SDL_APP_FAILURE;
	}

	// -license : 収集済みライセンスを標準出力へ出して終了する。
	// 静的リンクプラグインの登録 (TVPLoadStaticPluigins) まで済んだ状態で判定する。
	if (TVPCheckPrintLicense()) {
		delete app;
		DoneAudioSystem();
		return SDL_APP_SUCCESS;
	}

	// -about : バージョン情報の画面を出し、閉じられたら終了する
	// (出せない環境では標準エラー出力へ出す)。-license と同じく
	// プラグインの登録まで済んだ状態で判定する
	if (TVPCheckAboutPage()) {
		delete app;
		DoneAudioSystem();
		return SDL_APP_SUCCESS;
	}

    // GlobalAllocStats プール初期化。Application + InitPath が済んで
    // TVPGetCommandLine が使える状態になったので、ここで `-krkrzpoolsize` /
    // `-sdlpoolsize` (CLI / .cf) を読み取って pool 構築 + tracking flag を on。
    // これより前の SDL_Init / config 読み出し時の alloc は全部素 malloc 直行
    // (オーバーヘッドゼロ、stats 対象外) で動く。
    TVPGlobalAllocStats::Initialize();

#if defined(TVP_USE_OPENGL) && defined(KRKRZ_ANGLE_GLES_LIB) && defined(KRKRZ_ANGLE_EGL_LIB)
	// macOS: OpenGL ES は Contents/Frameworks に同梱した ANGLE (Metal) で提供する。
	// SDL は既定でライブラリ名 (libGLESv2.dylib / libEGL.dylib) だけで dlopen するので、
	// バンドル内の絶対パスをヒントで渡す (ウィンドウ / コンテキスト生成前に必要)。
	{
		const char *base = SDL_GetBasePath();   // .app/Contents/Resources/
		if (base) {
			std::string fw = std::string(base) + "../Frameworks/";
			std::string gles = fw + KRKRZ_ANGLE_GLES_LIB;
			std::string egl  = fw + KRKRZ_ANGLE_EGL_LIB;
			if (SDL_GetPathInfo(gles.c_str(), nullptr) && SDL_GetPathInfo(egl.c_str(), nullptr)) {
				SDL_SetHint(SDL_HINT_OPENGL_LIBRARY, gles.c_str());
				SDL_SetHint(SDL_HINT_EGL_LIBRARY, egl.c_str());
				TVPLOG_INFO("ANGLE: {} / {}", gles, egl);
			} else {
				TVPLOG_WARNING("ANGLE libraries not found in {}", fw);
			}
		}
	}
#endif

#ifdef TVP_USE_OPENGL
	// -forceegl=yes : GLES コンテキストを最初から EGL (Windows では ANGLE の
	// libEGL.dll / libGLESv2.dll) で作らせる。SDL は既定で、ネイティブ GL の
	// ES プロファイル (Windows なら WGL_EXT_create_context_es2_profile) が
	// 使えればそちらを優先し、使えない場合のみ EGL へフォールバックする。
	// GL ドライバの ES プロファイル実装に問題がある環境の切り分け / 回避用。
	// このヒントは最初の GL ウィンドウ / コンテキスト生成時に参照されるため、
	// TVPGetCommandLine が使えるここ (ウィンドウ生成前) で設定すれば間に合う。
	{
		tTJSVariant val;
		if (TVPGetCommandLine(TJS_W("-forceegl"), &val)) {
			ttstr s(val);
			if (s == TJS_W("yes") || s == TJS_W("true") ||
			    s == TJS_W("on") || s == TJS_W("1")) {
				SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");
				TVPLOG_INFO("-forceegl: SDL_OPENGL_ES_DRIVER=1 (create GLES context via EGL)");
			}
		}
	}
#endif

#ifdef KRKRZ_ENABLE_DAP
	// DAP server 起動 (-dap=<port> 指定時のみ)。
	// マルチフレーム stack trace のため、StackTracer をスクリプト起動より
	// 前にセットアップしておく必要がある (起動後だと最初の関数呼び出し
	// frame が記録されない)。
	TVPCreateDAP();
#endif

	// スクリプト起動開始
	app->Startup();

#ifdef KRKRZ_USE_REPL
	// REPL thread 起動 (TTY 有効時または -repl 指定時のみ)
	TVPCreateREPL();
#endif

    app->AppInitDone();
    app->OnTerminatingStart();

#if defined(SDL_PLATFORM_IOS)
    TVPRegisterAtExitFromOtherThread();
#endif

    *appstate = app;
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result) 
{
    if (joystick) {
        SDL_CloseJoystick(joystick);
        joystick = NULL;
    }

#ifdef KRKRZ_USE_REPL
    TVPDestroyREPL();
#endif
#ifdef KRKRZ_ENABLE_DAP
    TVPDestroyDAP();
#endif

    TVPClosePocketScreen();

    SDL3Application *app = static_cast<SDL3Application *>(appstate);
    if (app) {
        TVPSystemUninit();
        app->AppQuit();
        delete app;
    }

    DoneAudioSystem();
    DoneStorageSystem();

    TVPDetachWindowsConsole();
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
#ifdef KRKRZ_USE_REPL
    // REPL ワーカーからのリクエストを 1 件ドレインしてから通常処理へ
    TVPDrainREPL();
#endif
#ifdef KRKRZ_ENABLE_DAP
    TVPDrainDAP();
#endif

    SDL3Application *app = static_cast<SDL3Application *>(appstate);
    if (app) {
        app->AppIterate();
        TVPPocketScreenIterate();
        app->SendPadEvent();
		if (!app->IsInBackground()) {
			app->RequestUpdate(); // 画面再描画用に常に更新要求を送る
		}
		app->Dispatch();
		if (app->IsTerminated()) {
			return app->TerminateCode() ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
		}
    }
    return SDL_APP_CONTINUE;
}

#ifdef __EMSCRIPTEN__
//---------------------------------------------------------------------------
// wasm 専用メインループ
//
// JSPI import。requestAnimationFrame を await して次フレームまでメインスタックを
// suspend する。呼ぶ側 (main -> SDL_AppIterate / PumpModalLoop) は promising な
// main() 配下にあるため、深いネストからでも suspend が伝播する。
// SDLElementsModalRunner の PumpModalLoop からも同じ関数を呼ぶ (extern 宣言)。
//---------------------------------------------------------------------------
EM_ASYNC_JS(void, krkrz_jspi_wait_frame, (), {
	await new Promise(function (resolve) { requestAnimationFrame(resolve); });
});

#ifdef KRKRZ_EMSCRIPTEN_PERSISTENT_PATH
//---------------------------------------------------------------------------
// セーブデータ永続化 (IDBFS) のマウント + 復元。
//
// SDL の SDL_EMSCRIPTEN_PERSISTENT_PATH 機構は SDL_RunApp の中で IDBFS を
// マウントするが、wasm は自前 main() で SDL_AppInit を直接呼ぶため
// SDL_RunApp を通らず、マウントが行われない (= /persist が素の MEMFS になり
// セーブが毎回消える)。同等の処理をここで行う: IDBFS を autoPersist 付きで
// マウントし、IndexedDB からの復元 (syncfs(true)) を JSPI で待ってから
// エンジンを開始する。以後の書き込みは autoPersist が自動で IndexedDB へ
// 書き戻す。SDL_GetPrefPath はこの配下を返す (SDL は同オプション付きビルド)。
// -lidbfs.js のリンクが前提。
//---------------------------------------------------------------------------
EM_ASYNC_JS(void, krkrz_mount_persistent_js, (const char *cpath), {
	var path = UTF8ToString(cpath);
	try {
		try { FS.mkdir(path); } catch (e) { /* 既存 */ }
		FS.mount(IDBFS, { autoPersist: true }, path);
		await new Promise(function (resolve) {
			FS.syncfs(true, function (err) {
				if (err) console.warn('krkrz: IDBFS restore failed:', err);
				resolve();
			});
		});
	} catch (e) {
		console.error('krkrz: persistent storage mount failed:', e);
	}
});
#endif

int main(int argc, char *argv[])
{
	void *appstate = nullptr;
#ifdef KRKRZ_EMSCRIPTEN_PERSISTENT_PATH
	// セーブデータ (user://) の復元完了を待ってからエンジンを開始する
	krkrz_mount_persistent_js(KRKRZ_EMSCRIPTEN_PERSISTENT_PATH);
#endif
	if (SDL_AppInit(&appstate, argc, argv) != SDL_APP_CONTINUE) {
		SDL_AppQuit(appstate, SDL_APP_SUCCESS);
		return 0;
	}

	SDL_AppResult rc = SDL_APP_CONTINUE;
	while (rc == SDL_APP_CONTINUE) {
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) {
			rc = SDL_AppEvent(appstate, &ev);
			if (rc != SDL_APP_CONTINUE) break;
		}
		if (rc == SDL_APP_CONTINUE) {
			rc = SDL_AppIterate(appstate);
		}
		// 次フレームまで JSPI で待機 (メインスレッドをブラウザに返す)。
		// promising な main() 配下なので suspend が成立する。
		krkrz_jspi_wait_frame();
	}

	SDL_AppQuit(appstate, rc);
	return 0;
}
#endif // __EMSCRIPTEN__
