#define INITGUID // XP 有効にするとdxguid.libが使用できないため
#include "tjsCommHead.h"

#include <algorithm>
#include <string>
#include <vector>
#include <assert.h>

#include <eh.h>

#include <DbgHelp.h>
#include <Strsafe.h>

#include "tjsError.h"
#include "tjsDebug.h"

#include "Application.h"
#include "WinConsole.h"
#include "FilePathUtil.h"
#include "SysInitIntf.h"
#include "SysInitImpl.h"
#include "UserConfig.h"
#include "DebugIntf.h"
#include "LogIntf.h"
#include "MsgImpl.h"
#include "ScriptMgnIntf.h"
#include "tjsError.h"
#include "PluginImpl.h"
#include "SystemIntf.h"

#include "Exception.h"
#include "WindowFormUnit.h"
#include "resource.h"
#include "GlobalAllocStats.h"
#include "SystemAllocatorInfo.h"
#include "SystemControl.h"
#include "MouseCursor.h"
#include "SystemImpl.h"
#include "WaveImpl.h"
#include "GraphicsLoadThread.h"
#ifdef KRKRZ_USE_REPL
#include "REPL.h"
#endif
// DAP (VSCode デバッグアダプタ) は REPL とは独立に有効化できる
// (KRKRZ_ENABLE_DAP)。MASTER ビルド等で REPL=OFF + DAP=ON になっても
// TVPCreateDAP/DestroyDAP/DrainDAP の宣言が要る。sdl3/environ/main.cpp と同じ扱い。
#ifdef KRKRZ_ENABLE_DAP
#include "tjsDebuggerCore.h"
#endif
#include "CharacterSet.h"
#include "StorageCache.h"

#include "resource.h"

#pragma comment(lib,"dbghelp.lib")
#pragma comment (lib, "winmm.lib")

/*
kernel32.lib;user32.lib;gdi32.lib;winspool.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;uuid.lib;odbc32.lib;odbccp32.lib;winmm.lib;dsound.lib;version.lib;mpr.lib;shlwapi.lib;vfw32.lib;imm32.lib;zlib_d.lib;jpeg-6bx_d.lib;libpng_d.lib;onig_s_d.lib;freetype250MT_D.lib;tvpgl_ia32.lib;tvpsnd_ia32.lib;%(AdditionalDependencies)
kernel32.lib;user32.lib;gdi32.lib;winspool.lib;comdlg32.lib;advapi32.lib;shell32.lib;ole32.lib;oleaut32.lib;uuid.lib;odbc32.lib;odbccp32.lib;winmm.lib;dsound.lib;version.lib;mpr.lib;shlwapi.lib;vfw32.lib;imm32.lib;zlib.lib;jpeg-6bx.lib;libpng.lib;onig_s.lib;freetype250MT.lib;tvpgl_ia32.lib;tvpsnd_ia32.lib;%(AdditionalDependencies)
*/

tTVPApplication* Application;
#ifdef TJS_64BIT_OS
extern void TVPHandleSEHException( int ErrorCode, EXCEPTION_RECORD *P, unsigned long long osEsp, PCONTEXT ctx);
#else
extern void TVPHandleSEHException( int ErrorCode, EXCEPTION_RECORD *P, unsigned long osEsp, PCONTEXT ctx);
#endif

// アプリケーションの開始時に呼ぶ
inline void CheckMemoryLeaksStart()
{
#ifdef  _DEBUG
   _CrtSetDbgFlag(_CrtSetDbgFlag(_CRTDBG_REPORT_FLAG) | _CRTDBG_LEAK_CHECK_DF);
#endif  // _DEBUG
}

inline void DumpMemoryLeaks()
{
#ifdef  _DEBUG
	int is_leak = _CrtDumpMemoryLeaks();
	assert( !is_leak );
#endif  // _DEBUG
}

#ifdef  _DEBUG
#ifdef _MSC_VER
class MemoryLeaksDebugBreakPoint {
public:
	MemoryLeaksDebugBreakPoint() {
		// WinMain よりも前のメモリリークを検出したい時、ここにブレークを張る
		int a = 0;
	}
};
#pragma init_seg(lib)
static MemoryLeaksDebugBreakPoint gMemoryLeaksDebugBreakPoint;
#endif
#endif

tjs_string ExePath() {
	tjs_char szFull[_MAX_PATH];
	::GetModuleFileName(NULL, (wchar_t*)szFull, sizeof(szFull) / sizeof(tjs_char));
	return tjs_string(szFull);
}

bool TVPCheckAbout();
bool TVPCheckPrintDataPath();
bool TVPCheckPrintLicense();   // LicenseIntf.cpp
void TVPOnError();

int _argc;
tjs_char ** _wargv;
extern void TVPLoadMessage();

AcceleratorKeyTable::AcceleratorKeyTable() {
	// デフォルトを読み込む
	hAccel_ = ::LoadAccelerators( (HINSTANCE)GetModuleHandle(0), MAKEINTRESOURCE(IDC_TVPWIN32));
}
AcceleratorKeyTable::~AcceleratorKeyTable() {
	std::map<HWND,AcceleratorKey*>::iterator i = keys_.begin();
	for( ; i != keys_.end(); i++ ) {
		delete (i->second);
	}
}
void AcceleratorKeyTable::AddKey( HWND hWnd, WORD id, WORD key, BYTE virt ) {
	std::map<HWND,AcceleratorKey*>::iterator i = keys_.find(hWnd);
	if( i != keys_.end() ) {
		i->second->AddKey(id,key,virt);
	} else {
		AcceleratorKey* acc = new AcceleratorKey();
		acc->AddKey( id, key, virt );
		keys_.insert( std::map<HWND, AcceleratorKey*>::value_type( hWnd, acc ) );
	}
}
void AcceleratorKeyTable::DelKey( HWND hWnd, WORD id ) {
	std::map<HWND,AcceleratorKey*>::iterator i = keys_.find(hWnd);
	if( i != keys_.end() ) {
		i->second->DelKey(id);
	}
}

void AcceleratorKeyTable::DelTable( HWND hWnd ) {
	std::map<HWND,AcceleratorKey*>::iterator i = keys_.find(hWnd);
	if( i != keys_.end() ) {
		delete (i->second);
		keys_.erase(i);
	}
}
AcceleratorKey::AcceleratorKey() : hAccel_(NULL), keys_(NULL), key_count_(0) {
}
AcceleratorKey::~AcceleratorKey() {
	if( hAccel_ != NULL ) ::DestroyAcceleratorTable( hAccel_ );
	delete[] keys_;
}
void AcceleratorKey::AddKey( WORD id, WORD key, BYTE virt ) {
	// まずは存在するかチェックする
	bool found = false;
	int index = 0;
	for( int i = 0; i < key_count_; i++ ) {
		if( keys_[i].cmd == id ) {
			index = i;
			found = true;
			break;
		}
	}
	if( found ) {
		// 既に登録されているコマンドなのでキー情報の更新を行う
		if( keys_[index].key == key && keys_[index].fVirt == virt ) {
			// 変更されていない
			return;
		}
		keys_[index].key = key;
		keys_[index].fVirt = virt;
		HACCEL hAccel = ::CreateAcceleratorTable( keys_, key_count_ );
		if( hAccel_ != NULL ) ::DestroyAcceleratorTable( hAccel_ );
		hAccel_ = hAccel;
	} else {
		ACCEL* table = new ACCEL[key_count_+1];
		for( int i = 0; i < key_count_; i++ ) {
			table[i] = keys_[i];
		}
		table[key_count_].cmd = id;
		table[key_count_].key = key;
		table[key_count_].fVirt = virt;
		key_count_++;
		HACCEL hAccel = ::CreateAcceleratorTable( table, key_count_ );
		if( hAccel_ != NULL ) ::DestroyAcceleratorTable( hAccel_ );
		hAccel_ = hAccel;
		delete[] keys_;
		keys_ = table;
	}

}
void AcceleratorKey::DelKey( WORD id ) {
	// まずは存在するかチェックする
	bool found = false;
	for( int i = 0; i < key_count_; i++ ) {
		if( keys_[i].cmd == id ) {
			found = true;
			break;
		}
	}
	if( found == false ) return;

	// 存在した場合作り直し
	ACCEL* table = new ACCEL[key_count_-1];
	int dest = 0;
	for( int i = 0; i < key_count_; i++ ) {
		if( keys_[i].cmd != id ) {
			table[dest] = keys_[i];
			dest++;
		}
	}
	key_count_--;
	HACCEL hAccel = ::CreateAcceleratorTable( table, key_count_ );
	if( hAccel_ != NULL ) ::DestroyAcceleratorTable( hAccel_ );
	hAccel_ = hAccel;
	delete[] keys_;
	keys_ = table;
}

#include "LogIntf.h"

int APIENTRY wWinMain( _In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ LPWSTR lpCmdLine, _In_ int nCmdShow ) {
	try {
		CheckMemoryLeaksStart();
		// ウォッチで _crtBreakAlloc にセットする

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
			// -loglevel=<level> を大文字小文字どちらでも受付。
			// (VERBOSE のログは既定ではコンパイル時に外れる)
			const char* logLevelArg = "-loglevel=";
			auto eq_icmp = [](const char *a, const char *b) {
				for (; *a && *b; ++a, ++b) {
					char ca = (*a >= 'a' && *a <= 'z') ? (*a - 'a' + 'A') : *a;
					char cb = (*b >= 'a' && *b <= 'z') ? (*b - 'a' + 'A') : *b;
					if (ca != cb) return false;
				}
				return *a == '\0' && *b == '\0';
			};
			for (int i = 1; i < __argc; i++) {
				char argStr[256];
				WideCharToMultiByte(CP_UTF8, 0, __wargv[i], -1, argStr, sizeof(argStr), NULL, NULL);
				if (strncmp(argStr, logLevelArg, strlen(logLevelArg)) != 0) continue;
				const char* levelStr = argStr + strlen(logLevelArg);
				if (eq_icmp(levelStr, "ERROR")) {
					logLevel = TVPLOG_LEVEL_ERROR;
				} else if (eq_icmp(levelStr, "WARNING")) {
					logLevel = TVPLOG_LEVEL_WARNING;
				} else if (eq_icmp(levelStr, "INFO")) {
					logLevel = TVPLOG_LEVEL_INFO;
				} else if (eq_icmp(levelStr, "DEBUG")) {
					logLevel = TVPLOG_LEVEL_DEBUG;
				} else if (eq_icmp(levelStr, "VERBOSE")) {
					logLevel = TVPLOG_LEVEL_VERBOSE;
				}
				break;
			}
			TVPLogInit(logLevel);
		}
#endif

		// -language=<tag> : メッセージ / リソースの言語を明示指定する。
		// WINVER のメッセージ文字列 (string_table_*.rc) や設定ダイアログの
		// 文字列は PE リソースの言語解決 (スレッド UI 言語) に従うため、
		// メッセージ読込 (TVPLoadMessage) より前にスレッド UI 言語へ反映する。
		// 未指定時は OS のユーザ言語のまま = 従来どおり OS 言語に追従する。
		// BCP-47 ("en-US" / "zh-Hans" ...) のほか短縮形 ja/en/chs/cht も受け付ける。
		{
			const wchar_t *langArg = L"-language=";
			const size_t langArgLen = wcslen(langArg);
			for (int i = 1; i < __argc; i++) {
				if (wcsncmp(__wargv[i], langArg, langArgLen) != 0) continue;
				std::wstring tag = __wargv[i] + langArgLen;
				if (_wcsicmp(tag.c_str(), L"chs") == 0) tag = L"zh-Hans";
				else if (_wcsicmp(tag.c_str(), L"cht") == 0) tag = L"zh-Hant";
				LCID lcid = ::LocaleNameToLCID(tag.c_str(), LOCALE_ALLOW_NEUTRAL_NAMES);
				if (lcid != 0) ::SetThreadUILanguage(LANGIDFROMLCID(lcid));
				break;
			}
		}

		TVPStartup();

		// メッセージ文字列をリソースから読込み
		TVPLoadMessage();

		_argc = __argc;
		_wargv = (tjs_char**)__wargv;

		MouseCursor::Initialize();
		Application = new tTVPApplication();

		// GlobalAllocStats プール初期化。Application が組み上がって
		// TVPGetCommandLine が使える状態になったので、ここで `-krkrzpoolsize`
		// (CLI / .cf) を読み取って pool 構築 + tracking flag を on。
		// SDL pool は __GENERIC__ build のみで作られる (WINVER では SDL3 を
		// 使わないので不要)。Initialize() 内で #ifdef __GENERIC__ 制御。
		TVPGlobalAllocStats::Initialize();

		Application->StartApplication( __argc, (tjs_char**)__wargv );
	
		// delete application and exit forcely
		// this prevents ugly exception message on exit
		// アプリケーションを削除し強制終了させる。
		// これは終了時の醜い例外メッセージを抑止する
		delete Application;

#ifndef _DEBUG
//		::ExitProcess(TVPTerminateCode); // ここで終了させるとメモリリーク表示が行われない
#endif
	} catch (...) {
		return 2;
	}
	return TVPTerminateCode;
}
tTVPApplication::tTVPApplication() : is_attach_console_(false), tarminate_(false), application_activating_(true)
	 , image_load_thread_(NULL)
	 , file_cache_thread_(NULL)
	 , has_map_report_process_(false), console_cache_(1024)
{
	// ゲームパッド論理管理に XInput 物理プロバイダを接続。
	PadManager_.SetProvider(&PadProvider_);
}
tTVPApplication::~tTVPApplication() {
	while( windows_list_.size() ) {
		std::vector<class TTVPWindowForm*>::iterator i = windows_list_.begin();
		delete (*i);
		// TTVPWindowForm のデストラクタ内でリストから削除されるはず
	}
	windows_list_.clear();
}
struct SEHException {
	unsigned int Code;
	_EXCEPTION_POINTERS* ExceptionPointers;
	SEHException( unsigned int code, _EXCEPTION_POINTERS* ep )
		: Code(code), ExceptionPointers(ep)
	{}
};

int TVPWriteHWEDumpFile( EXCEPTION_POINTERS* pExceptionPointers ) {
	BOOL bMiniDumpSuccessful;
	wchar_t szPath[MAX_PATH]; 
	wchar_t szFileName[MAX_PATH]; 
	const tjs_char* szAppName = TVPKirikiri;
	const tjs_char* szVersion = TVPGetVersionString().c_str();

	TVPEnsureDataPathDirectory();
	TJS_strcpy((tjs_char*)szPath, TVPNativeDataPath.c_str());

	SYSTEMTIME stLocalTime;
	::GetLocalTime( &stLocalTime );
	StringCchPrintf(szFileName, MAX_PATH, L"%s%s%s-%04d%02d%02d-%02d%02d%02d-%ld-%ld.dmp",
				szPath, szAppName, szVersion,
				stLocalTime.wYear, stLocalTime.wMonth, stLocalTime.wDay,
				stLocalTime.wHour, stLocalTime.wMinute, stLocalTime.wSecond,
				GetCurrentProcessId(), GetCurrentThreadId());
	HANDLE hDumpFile = ::CreateFile(szFileName, GENERIC_READ|GENERIC_WRITE,
				FILE_SHARE_WRITE|FILE_SHARE_READ, 0, CREATE_ALWAYS, 0, 0);

	MINIDUMP_EXCEPTION_INFORMATION ExpParam;
	ExpParam.ThreadId = ::GetCurrentThreadId();
	ExpParam.ExceptionPointers = pExceptionPointers;
	ExpParam.ClientPointers = TRUE;
	bMiniDumpSuccessful = MiniDumpWriteDump( ::GetCurrentProcess(), ::GetCurrentProcessId(), hDumpFile, MiniDumpWithDataSegs, &ExpParam, NULL, NULL);
	return EXCEPTION_EXECUTE_HANDLER;
}
static bool TVPIsHandledHWException = false;
void se_translator_function(unsigned int code, struct _EXCEPTION_POINTERS* ep) {
	if( !TVPIsHandledHWException ) {
		//ShowStackTrace( ep->ContextRecord );
		TVPWriteHWEDumpFile( ep );
#ifdef TJS_64BIT_OS
		TVPHandleSEHException( code, ep->ExceptionRecord, ep->ContextRecord->Rsp, ep->ContextRecord );
#else
		TVPHandleSEHException( code, ep->ExceptionRecord, ep->ContextRecord->Esp, ep->ContextRecord );
#endif
		TVPIsHandledHWException = true;
	}
	throw SEHException(code,ep);
}
const tjs_char* SECodeToMessage( unsigned int code ) {
	switch(code){
	case EXCEPTION_ACCESS_VIOLATION: return TVPExceptionAccessViolation;
	case EXCEPTION_BREAKPOINT: return TVPExceptionBreakpoint;
	case EXCEPTION_DATATYPE_MISALIGNMENT: return TVPExceptionDatatypeMisalignment;
	case EXCEPTION_SINGLE_STEP: return TVPExceptionSingleStep;
	case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return TVPExceptionArrayBoundsExceeded;
	case EXCEPTION_FLT_DENORMAL_OPERAND: return TVPExceptionFltDenormalOperand;
	case EXCEPTION_FLT_DIVIDE_BY_ZERO: return TVPExceptionFltDivideByZero;
	case EXCEPTION_FLT_INEXACT_RESULT: return TVPExceptionFltInexactResult;
	case EXCEPTION_FLT_INVALID_OPERATION: return TVPExceptionFltInvalidOperation;
	case EXCEPTION_FLT_OVERFLOW: return TVPExceptionFltOverflow;
	case EXCEPTION_FLT_STACK_CHECK: return TVPExceptionFltStackCheck;
	case EXCEPTION_FLT_UNDERFLOW: return TVPExceptionFltUnderflow;
	case EXCEPTION_INT_DIVIDE_BY_ZERO: return TVPExceptionIntDivideByZero;
	case EXCEPTION_INT_OVERFLOW: return TVPExceptionIntOverflow;
	case EXCEPTION_PRIV_INSTRUCTION: return TVPExceptionPrivInstruction;
	case EXCEPTION_NONCONTINUABLE_EXCEPTION: return TVPExceptionNoncontinuableException;
	case EXCEPTION_GUARD_PAGE: return TVPExceptionGuardPage;
	case EXCEPTION_ILLEGAL_INSTRUCTION: return TVPExceptionIllegalInstruction;
	case EXCEPTION_IN_PAGE_ERROR: return TVPExceptionInPageError;
	case EXCEPTION_INVALID_DISPOSITION: return TVPExceptionInvalidDisposition;
	case EXCEPTION_INVALID_HANDLE: return TVPExceptionInvalidHandle;
	case EXCEPTION_STACK_OVERFLOW: return TVPExceptionStackOverflow;
	case STATUS_UNWIND_CONSOLIDATE: return TVPExceptionUnwindCconsolidate;
	}
	return TJS_W("Unknown");
}

bool tTVPApplication::StartApplication( int argc, tjs_char* argv[] ) {
	_set_se_translator(se_translator_function);

	// DLL 検索を「アプリディレクトリ + System32 + 明示追加ディレクトリ」に限定し、
	// CWD / PATH 経由の DLL プリロード(ハイジャック)面を塞ぐ (Win8+、本ビルドは Win10)。
	::SetDefaultDllDirectories( LOAD_LIBRARY_SEARCH_DEFAULT_DIRS );
	::AddDllDirectory( (const wchar_t*)PluginPath().c_str() );

	ArgC = argc;
	ArgV = argv;
	for( int i = 0; i < argc; i++ ) {
		if(!TJS_strcmp(argv[i], TJS_W("-@processohmlog"))) {
			has_map_report_process_ = true;
		}
	}
	TVPTerminateCode = 0;

	CheckConsole();

	// try starting the program!
	bool engine_init = false;
	try {
		if(TVPCheckProcessLog()) return true; // sub-process for processing object hash map log

		TVPInitScriptEngine();
		engine_init = true;

		// banner
		TVPAddImportantLog( TVPFormatMessage(TVPProgramStartedOn, TVPGetOSName(), TVPGetPlatformName()) );

		// TVPInitializeBaseSystems
		TVPInitializeBaseSystems();

		Initialize();

		if(TVPCheckPrintDataPath()) return true;
		if(TVPExecuteUserConfig()) return true;   // -userconf: 設定画面 (UserConfig.h)
		
		image_load_thread_ = new tTVPAsyncImageLoader();
		file_cache_thread_ = new tTVPStorageCacheThread();

		TVPSystemInit();

		if(TVPCheckAbout()) return true; // version information dialog box;

		SetTitle( tjs_string(TVPKirikiri) );
		TVPSystemControl = new tTVPSystemControl();
#ifndef TVP_IGNORE_LOAD_TPM_PLUGIN
		TVPLoadPluigins(); // load plugin module *.tpm
#endif

		// -license : 収集済みライセンスを標準出力へ出して終了する。
		// プラグイン (*.tpm) が登録した分も載るよう、 ロード後に判定する。
		if(TVPCheckPrintLicense()) return true;

		// Check digitizer
		CheckDigitizer();

		// start image load thread
		image_load_thread_->StartThread();
		file_cache_thread_->StartThread();

#ifdef KRKRZ_ENABLE_DAP
		// マルチフレーム stack trace のため、StackTracer をスクリプト起動より
		// 前にセットアップしておく必要がある。
		TVPCreateDAP();
#endif

		if(TVPProjectDirSelected) TVPInitializeStartupScript();

#ifdef KRKRZ_USE_REPL
		TVPCreateREPL();
#endif

		Run();

#ifdef KRKRZ_USE_REPL
		TVPDestroyREPL();
#endif
#ifdef KRKRZ_ENABLE_DAP
		TVPDestroyDAP();
#endif

		try {
			// image_load_thread_->ExitRequest();
			delete image_load_thread_;
			image_load_thread_ = NULL;
		} catch(...) {
			// ignore errors
		}
		try {
			// ファイルキャッシュのスレッドも終了処理 (アロケータやストレージ系の
			// 後片付け) より先に止める。以前は破棄しておらず、終了処理の最中も
			// 読込みを続けうる状態だった
			delete file_cache_thread_;
			file_cache_thread_ = NULL;
		} catch(...) {
			// ignore errors
		}
		try {
			TVPSystemUninit();
		} catch(...) {
			// ignore errors
		}
	} catch( const EAbort & ) {
		// nothing to do
	} catch( const Exception &exception ) {
		TVPOnError();
		if(!TVPSystemUninitCalled)
			ShowException(exception.what());
	} catch( const TJS::eTJSScriptError &e ) {
		TVPOnError();
		if(!TVPSystemUninitCalled)
			ShowException( e.GetMessage().c_str() );
	} catch( const TJS::eTJS &e) {
		TVPOnError();
		if(!TVPSystemUninitCalled)
			ShowException( e.GetMessage().c_str() );
	} catch( const std::exception &e ) {
		ShowException( ttstr(e.what()).c_str() );
	} catch( const char* e ) {
		ShowException( ttstr(e).c_str() );
	} catch( const tjs_char* e ) {
		ShowException( e );
	} catch( const SEHException& e ) {
		PEXCEPTION_RECORD rec = e.ExceptionPointers->ExceptionRecord;
		tjs_string text(SECodeToMessage(e.Code));
		ttstr result = TJSGetStackTraceString( 10 );

		TVPLOG_CRITICAL("{}", result);

		TVPDumpHWException();
		ShowException( text.c_str() );
	} catch(...) {
		ShowException( (const tjs_char*)TVPUnknownError );
	}

	if(engine_init) TVPUninitScriptEngine();

	if(TVPSystemControl) delete TVPSystemControl;
	TVPSystemControl = NULL;

	CloseConsole();

	return false;
}

tjs_string tTVPApplication::ExePath()
{
	return ::ExePath();
}

tjs_string tTVPApplication::PluginPath()
{
	tjs_string path = ExePath();
#ifdef TJS_64BIT_OS
	path = ExtractFilePath( path ) + TJS_W("plugin64\\");
#else
	path = ExtractFilePath( path ) + TJS_W("plugin\\");
#endif
	return path;
}

/**
 * コンソールからの起動か確認し、コンソールからの起動の場合は、標準出力を割り当てる
 */
void tTVPApplication::CheckConsole() {
#ifdef TVP_LOG_TO_COMMANDLINE_CONSOLE
	if( has_map_report_process_ ) return; // 書き出し用子プロセスして起動されていた時はコンソール接続しない
	// 元のコンソールタイトルを保存 (CloseConsole で戻すため)
	wchar_t console[256] = {0};
	::GetConsoleTitle( console, 256 );
	console_title_ = tjs_string( (tjs_char*)console );

	is_attach_console_ = TVPAttachWindowsConsole();
#endif
}

void tTVPApplication::CloseConsole()
{
	TVPLOG_INFO("CloseConsole:{}", TVPTerminateCode);
	if( is_attach_console_ ) {
		::SetConsoleTitle( (const wchar_t*) console_title_.c_str() );
		TVPDetachWindowsConsole();
		is_attach_console_ = false;
	}
}

HWND tTVPApplication::GetHandle() {
	if( windows_list_.size() > 0 ) {
		return windows_list_[0]->GetHandle();
	} else {
		return (HWND)INVALID_HANDLE_VALUE;
	}
}
void tTVPApplication::Minimize() {
	size_t size = windows_list_.size();
	for( size_t i = 0; i < size; i++ ) {
		if( windows_list_[i]->GetVisible() ) {
			::ShowWindow( windows_list_[i]->GetHandle(), SW_MINIMIZE );
		}
	}
}
void tTVPApplication::Restore() {
	size_t size = windows_list_.size();
	for( size_t i = 0; i < size; i++ ) {
		if( windows_list_[i]->GetVisible() ) {
			::ShowWindow( windows_list_[i]->GetHandle(), SW_RESTORE );
		}
	}
}

void tTVPApplication::BringToFront() {
	size_t size = windows_list_.size();
	for( size_t i = 0; i < size; i++ ) {
		windows_list_[i]->BringToFront();
	}
}
void tTVPApplication::ShowException( const tjs_char* e ) {
	std::string utf8str;
	TVPUtf16ToUtf8(utf8str, e);
	TVPLOG_CRITICAL("{}", utf8str);
	::MessageBox( NULL, (const wchar_t*)e, L"FatalError", MB_OK );
}
void tTVPApplication::Run() {
	TVPTerminateCode = 0;

	// メイン メッセージ ループ:
	while( tarminate_ == false ) {
		HandleMessage();
	}
	tarminate_ = true;
}
bool tTVPApplication::ProcessMessage( MSG &msg ) {
	bool result = false;
	if( ::PeekMessage( &msg, NULL, 0, 0, PM_NOREMOVE) ) {
		BOOL msgExists = ::PeekMessage( &msg, NULL, 0, 0, PM_REMOVE);
		if( msgExists == 0 ) {
			return result;
		}
		result = true;
		if( msg.message != WM_QUIT ) {
			HACCEL hAccelTable = accel_key_.GetHandle(msg.hwnd);
			if( !TranslateAccelerator(msg.hwnd, hAccelTable, &msg) ) {
				TranslateMessage(&msg);
				DispatchMessage(&msg);
			}
		} else {
			TVPTerminateCode = (int)msg.wParam;
			tarminate_ = true;
		}
	}
	return result;
}
void tTVPApplication::ProcessMessages() {
	MSG msg = {0};
	while(ProcessMessage(msg));
}
void tTVPApplication::HandleMessage() {
#ifdef KRKRZ_USE_REPL
	// REPL ワーカーからのリクエストを 1 件ドレイン
	TVPDrainREPL();
#endif
#ifdef KRKRZ_ENABLE_DAP
	TVPDrainDAP();
#endif
	MSG msg = {0};
	if( !ProcessMessage(msg) ) {
		HandleIdle(msg);
	}
}
void tTVPApplication::HandleIdle(MSG &) {
	bool done = true;
	if( TVPSystemControl ) {
		done = TVPSystemControl->ApplicationIdle();
	}
	if( done ) {
		// WaitMessage は「最後に PeekMessage で調べた後に届いたメッセージ」でしか起きない。
		// ApplicationIdle の中 (TJS のイベント配送) で走ったコードが範囲指定の PeekMessage
		// (VideoOverlay の ClearWndProcMessages 等) をすると、その時点でキューに居た別の
		// メッセージ (タイマースレッドの wake 等) まで「調べ済み」になり、キューに残って
		// いるのに WaitMessage が眠り続ける。タイマースレッドは wake を投函済みとして
		// 二度と投げないので、無関係なメッセージが来るまで TJS のタイマーが止まっていた
		// (動画を閉じた直後に 60〜130 秒止まる)。MWMO_INPUTAVAILABLE は調べ済みでも
		// 未処理のメッセージがあれば即座に戻る。
		::MsgWaitForMultipleObjectsEx( 0, NULL, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE );
	}
}
void tTVPApplication::SetTitle( const tjs_string& caption ) {
	title_ = caption;
	if( windows_list_.size() > 0 ) {
		windows_list_[0]->SetCaption( caption );
	}
	if( is_attach_console_ ) {
		::SetConsoleTitle( (const wchar_t*)caption.c_str() );
	}
}
HWND tTVPApplication::GetMainWindowHandle() const {
	if( windows_list_.size() > 0 ) {
		return windows_list_[0]->GetHandle();
	}
	return (HWND)INVALID_HANDLE_VALUE;
}

void tTVPApplication::RemoveWindow( TTVPWindowForm* win ) {
	std::vector<class TTVPWindowForm*>::iterator it = std::remove( windows_list_.begin(), windows_list_.end(), win );
	if( it != windows_list_.end() ) {
		windows_list_.erase( it, windows_list_.end() );
	}
}

void tTVPApplication::PostMessageToMainWindow(UINT message, WPARAM wParam, LPARAM lParam) {
	if( windows_list_.size() > 0 ) {
		::PostMessage( windows_list_[0]->GetHandle(), message, wParam, lParam );
	}
}
void tTVPApplication::GetDisableWindowList( std::vector<class TTVPWindowForm*>& win ) {
	size_t count = windows_list_.size();
	for( size_t i = 0; i < count; i++ ) {
		if( windows_list_[i]->GetEnable() == false ) {
			win.push_back( windows_list_[i] );
		}
	}
}
void tTVPApplication::GetEnableWindowList( std::vector<class TTVPWindowForm*>& win, class TTVPWindowForm* activeWindow ) {
	size_t count = windows_list_.size();
	for( size_t i = 0; i < count; i++ ) {
		if( activeWindow != windows_list_[i] && windows_list_[i]->GetEnable() ) {
			win.push_back( windows_list_[i] );
		}
	}
}

void tTVPApplication::DisableWindows() {
	size_t count = windows_list_.size();
	for( size_t i = 0; i < count; i++ ) {
		windows_list_[i]->SetEnable( false );
	}
}
void tTVPApplication::EnableWindows( const std::vector<TTVPWindowForm*>& win ) {
	size_t count = win.size();
	for( size_t i = 0; i < count; i++ ) {
		win[i]->SetEnable( true );
	}
	/*
	size_t count = windows_list_.size();
	for( size_t i = 0; i < count; i++ ) {
		TTVPWindowForm* win = windows_list_[i];
		std::vector<TTVPWindowForm*>::const_iterator f = std::find( ignores.begin(), ignores.end(), win );
		if( f == ignores.end() ) {
			windows_list_[i]->SetEnable( true );
		}
	}
	*/
}


void tTVPApplication::RegisterAcceleratorKey(HWND hWnd, char virt, short key, short cmd) {
	accel_key_.AddKey( hWnd, cmd, key, virt );
}
void tTVPApplication::UnregisterAcceleratorKey(HWND hWnd, short cmd) {
	accel_key_.DelKey( hWnd, cmd );
}
void tTVPApplication::DeleteAcceleratorKeyTable( HWND hWnd ) {
	accel_key_.DelTable( hWnd );
}
void tTVPApplication::CheckDigitizer() {
	// Windows 7 以降でのみ有効
	int value = ::GetSystemMetrics(SM_DIGITIZER);
	if( value == 0 ) return;

	TVPAddLog( (const tjs_char*)TVPEnableDigitizer );
	if( value & NID_INTEGRATED_TOUCH ) {
		TVPAddLog( (const tjs_char*)TVPTouchIntegratedTouch );
	}
	if( value & NID_EXTERNAL_TOUCH ) {
		TVPAddLog( (const tjs_char*)TVPTouchExternalTouch );
	}
	if( value & NID_INTEGRATED_PEN ) {
		TVPAddLog( (const tjs_char*)TVPTouchIntegratedPen );
	}
	if( value & NID_EXTERNAL_PEN ) {
		TVPAddLog( (const tjs_char*)TVPTouchExternalPen );
	}
	if( value & NID_MULTI_INPUT ) {
		TVPAddLog( (const tjs_char*)TVPTouchMultiInput );
	}
	if( value & NID_READY ) {
		TVPAddLog( (const tjs_char*)TVPTouchReady );
	}
}
void tTVPApplication::OnActivate( HWND hWnd )
{
	if( hWnd != GetMainWindowHandle() ) return;

	application_activating_ = true;
	
	TVPRestoreFullScreenWindowAtActivation();
	TVPResetVolumeToAllSoundBuffer();

	// trigger System.onActivate event
	TVPPostApplicationActivateEvent();
}
void tTVPApplication::OnDeactivate( HWND hWnd )
{
	if( hWnd != GetMainWindowHandle() ) return;

	application_activating_ = false;
	
	TVPMinimizeFullScreenWindowAtInactivation();
	
	// fire compact event
	TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_DEACTIVATE);

	// set sound volume
	TVPResetVolumeToAllSoundBuffer();

	// trigger System.onDeactivate event
	TVPPostApplicationDeactivateEvent();
}
bool tTVPApplication::GetNotMinimizing() const
{
	HWND hWnd = GetMainWindowHandle();
	if( hWnd != INVALID_HANDLE_VALUE && hWnd != NULL ) {
		return ::IsIconic( hWnd ) == 0;
	}
	return true; // メインがない時は最小化されているとみなす
}

void tTVPApplication::OnActiveAnyWindow() {
	if( modal_window_stack_.empty() != true ) {
		tTVPWindow* win = modal_window_stack_.top();
		if( win->GetVisible() && win->GetEnable() ) {
			win->BringToFront();
		}
	}
}
void tTVPApplication::ModalFinished() {
	modal_window_stack_.pop();
	if( modal_window_stack_.empty() != true ) {
		tTVPWindow* win = modal_window_stack_.top();
		if( win->GetVisible() && win->GetEnable() ) {
			win->BringToFront();
		}
	}
}
void tTVPApplication::LoadImageRequest( class iTJSDispatch2 *owner, class tTJSNI_Bitmap* bmp, const ttstr &name ) {
	if( image_load_thread_ ) {
		image_load_thread_->LoadRequest( owner, bmp, name );
	}
}

void tTVPApplication::LoadImagePrefetchRequest( const ttstr &name ) {
	if( image_load_thread_ ) {
		image_load_thread_->PrefetchRequest( name );
	}
}

void tTVPApplication::CacheFileRequest( const ttstr &name, bool fast, tjs_uint64 minSize )
{
	if (file_cache_thread_) {
		file_cache_thread_->LoadRequest(name, fast, minSize);
	}
}

void tTVPApplication::CacheFileClear(const ttstr &name)
{
	if (file_cache_thread_) {
		file_cache_thread_->ClearCache(name);
	}
}

void tTVPApplication::CacheFileClearOld(int keepTime, bool force)
{
	TVPClearOldStorageCache(keepTime, force);
}

void tTVPApplication::CacheFileSetMaxSize( int maxSize)
{
	TVPSetMaxStorageCacheSize(maxSize);
}

void tTVPApplication::PadPoll(bool windowActive)
{
	if (windowActive) {
		PadProvider_.Poll();      // XInput 状態取り込み
		PadManager_.Update();     // active 更新 + キーイベント生成
	} else {
		PadManager_.SuspendState(); // 全キー解放
	}
}

bool tTVPApplication::CacheIsLoading(bool fast) const
{
	if (file_cache_thread_) {
		return file_cache_thread_->IsLoading(fast);
	}
	return false;
}

std::vector<std::string>* LoadLinesFromFile( const tjs_string& path ) {
	FILE *fp = NULL;
	_wfopen_s( &fp, (const wchar_t*)path.c_str(), L"r");
    if( fp == NULL ) {
		return NULL;
    }
	char buff[1024];
	std::vector<std::string>* ret = new std::vector<std::string>();
    while( fgets(buff, 1024, fp) != NULL ) {
		ret->push_back( std::string(buff) );
    }
    fclose(fp);
	return ret;
}

void TVPRegisterAcceleratorKey(HWND hWnd, char virt, short key, short cmd) {
	if( Application ) Application->RegisterAcceleratorKey( hWnd, virt, key, cmd );
}
void TVPUnregisterAcceleratorKey(HWND hWnd, short cmd) {
	if( Application ) Application->UnregisterAcceleratorKey( hWnd, cmd );
}
void TVPDeleteAcceleratorKeyTable( HWND hWnd ) {
	if( Application ) Application->DeleteAcceleratorKeyTable( hWnd );
}


tjs_int
tTVPApplication::GetDensity() const
{
	// per-monitor DPI (マニフェストは PerMonitorV2)。旧実装は GetDC(0) で
	// (a) プライマリモニタ固定 (b) DC を ReleaseDC せずリーク、の2つの不具合があった。
	HWND hWnd = GetMainWindowHandle();
	if( hWnd ) return (tjs_int)::GetDpiForWindow( hWnd );
	return (tjs_int)::GetDpiForSystem(); // メインウィンドウ未生成時のフォールバック
}

// システムアロケータ情報を返す
// デフォルトはグローバルなデフォルト実装を返す。
// 組込みプラットフォーム固有実装は、派生クラスでオーバーライドして
// プラットフォームアロケータの情報を返す。
// 注: TVPGetSystemAllocatorInfo() は Application 経由で取りに来るので、
// ここで呼ぶと無限再帰になる。default 取得は専用関数を使う。
iTVPSystemAllocatorInfo *
tTVPApplication::GetSystemAllocatorInfo()
{
	return TVPGetDefaultSystemAllocatorInfo();
}
