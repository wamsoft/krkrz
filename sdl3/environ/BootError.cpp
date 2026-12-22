//---------------------------------------------------------------------------
/*
	TVP2 ( T Visual Presenter 2 )  A script authoring tool
	Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

	See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
//!@file 起動時の致命的な失敗の報告
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "BootError.h"
#include "LogIntf.h"
#include "CharacterSet.h"
#include "MsgIntf.h"

#include <SDL3/SDL.h>

#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

//---------------------------------------------------------------------------
// -boottest=<stage>
//---------------------------------------------------------------------------
namespace {
std::string TVPBootTestStage;
}

void TVPParseBootTestArg(int argc, char **argv)
{
	static const char kOpt[] = "-boottest=";
	TVPBootTestStage.clear();
	for (int i = 1; i < argc; i++) {
		if (!argv[i]) continue;
		if (std::strncmp(argv[i], kOpt, sizeof(kOpt) - 1) != 0) continue;
		TVPBootTestStage = argv[i] + (sizeof(kOpt) - 1);
	}
	if (!TVPBootTestStage.empty()) {
		// 人工的な失敗なので、 ログには必ず「仕込みである」と分かるよう残す。
		SDL_Log("[boot] -boottest=%s : the matching stage will be forced to fail",
			TVPBootTestStage.c_str());
	}
}

bool TVPIsBootTestStage(const char *stage)
{
	if (!stage || TVPBootTestStage.empty()) return false;
	return TVPBootTestStage == stage;
}

//---------------------------------------------------------------------------
// 診断情報
//---------------------------------------------------------------------------
std::string TVPDescribeVideoDrivers()
{
	std::string s = "current: ";
	const char *cur = SDL_GetCurrentVideoDriver();
	s += (cur && *cur) ? cur : "(none)";
	s += " / available: ";

	int n = SDL_GetNumVideoDrivers();
	if (n <= 0) {
		s += "(none)";
		return s;
	}
	for (int i = 0; i < n; i++) {
		const char *d = SDL_GetVideoDriver(i);
		if (!d) continue;
		if (i) s += ",";
		s += d;
	}
	return s;
}

//---------------------------------------------------------------------------
// D3D/GL をフックすることが知られている常駐モジュールの検出 (Windows のみ)。
// 「画面が出ない」報告の一次切り分け材料としてログとエラーダイアログに載せる。
//---------------------------------------------------------------------------
std::string TVPGetLoadedOverlayModules()
{
#ifdef _WIN32
	static const wchar_t * const kOverlayModules[] = {
		L"gameoverlayrenderer64.dll",	// Steam
		L"gameoverlayrenderer.dll",		// Steam (32bit)
		L"DiscordHook64.dll",			// Discord
		L"RTSSHooks64.dll",				// RivaTuner Statistics Server / Afterburner
		L"graphics-hook64.dll",			// OBS
		L"nvspcap64.dll",				// NVIDIA ShadowPlay
		L"igo64.dll",					// Intel
		L"AMDGameOverlay64.dll",		// AMD
		L"GameBarPresenceWriter.dll",	// Xbox Game Bar
	};
	std::string found;
	for (const wchar_t *mod : kOverlayModules) {
		if (!::GetModuleHandleW(mod)) continue;
		if (!found.empty()) found += ",";
		for (const wchar_t *c = mod; *c; ++c) found += (char)*c;	// 名前は ASCII 固定
	}
	return found.empty() ? std::string("(none)") : found;
#else
	return std::string("(n/a)");
#endif
}

//---------------------------------------------------------------------------
// 表示
//---------------------------------------------------------------------------
namespace {

void TVPShowBootMessageBox(const std::string &title, const std::string &body)
{
#ifdef _WIN32
	// SDL のビデオサブシステムに頼らない。 ウィンドウが 1 枚も作れない状況でも
	// 確実に出したいので Win32 を直に呼ぶ。 MB_SETFOREGROUND / MB_TOPMOST は、
	// ランチャー (Steam) 経由の起動で裏に隠れないようにするため。
	tjs_string wtitle, wbody;
	TVPUtf8ToUtf16(wtitle, title);
	TVPUtf8ToUtf16(wbody,  body);
	::MessageBoxW(NULL, (const wchar_t *)wbody.c_str(), (const wchar_t *)wtitle.c_str(),
		MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
#else
	// SDL_ShowSimpleMessageBox は parent に NULL を渡せ、 ドキュメント上は
	// SDL_Init の前でも呼べる。 ただしコンシューマ機には実装が無く失敗する
	// (そこは上のログが頼り)。
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), body.c_str(), NULL);
#endif
}

} // anonymous

namespace {

// メッセージ資材の文字列を UTF-8 で。 資材が読めていなければ空
std::string TVPBootMessage(const tjs_char *msg)
{
	std::string out;
	if (msg) TVPUtf16ToUtf8(out, tjs_string(msg));
	return out;
}

const tjs_char *TVPBootHintMessage(tTVPBootHint hint)
{
	switch (hint) {
	case tTVPBootHint::SDLInit:  return TVPBootHintSDLInit;
	case tTVPBootHint::Window:   return TVPBootHintWindow;
	case tTVPBootHint::Renderer: return TVPBootHintRenderer;
	default: return nullptr;
	}
}

// メッセージ資材が読めていないときの案内 (英語。 定型文は日英を並べる)
const char *TVPBootHintFallback(tTVPBootHint hint)
{
	switch (hint) {
	case tTVPBootHint::SDLInit:
		return "The display, audio or gamepad system could not be initialized.\n"
		       "Closing background software that hooks the screen (overlays, recording,\n"
		       "remote desktop) or updating the graphics driver may fix this.";
	case tTVPBootHint::Window:
		return "The game window could not be created.\n"
		       "Closing background software that hooks the screen (overlays, recording,\n"
		       "remote desktop) or updating the graphics driver may fix this.";
	case tTVPBootHint::Renderer:
		return "Screen rendering could not be initialized.\n"
		       "Disabling software that draws overlays (Steam, Discord, recording tools, etc.)\n"
		       "or starting with -renderer=opengl or -renderer=software may work around this.";
	default:
		return nullptr;
	}
}

} // anonymous

void TVPReportBootFailure(const char *code, const char *what,
	const std::string &detail, tTVPBootHint hint)
{
	if (!code) code = "E-BOOT-00";
	if (!what) what = "startup failed";

	// --- ログ (画面が読めない / 出ない環境ではこれだけが頼りになる) ---
	//   grep しやすいよう改行を潰して 1 行にまとめる。
	std::string flat = detail;
	for (size_t i = 0; i < flat.size(); i++) {
		if (flat[i] == '\n' || flat[i] == '\r') flat[i] = ' ';
	}
	TVPLOG_CRITICAL("[boot] {} {} | {}", code, what, flat);
	SDL_Log("[boot] %s %s | %s", code, what, flat.c_str());

	// --- 画面 ---
	//   文言はメッセージ資材から起動時の言語で引く。 資材が読めていない
	//   (読む前の失敗 / 資材が壊れている) ときは組み込みの日英並記にする。
	//   what と detail は問い合わせで照合しやすいよう英語のまま載せる。
	std::string title, lead, codeline, hintText, report;
	if ((const tjs_char *)TVPBootFailedTitle) {
		title    = TVPBootMessage(TVPBootFailedTitle);
		lead     = TVPBootMessage(TVPBootFailedLead);
		codeline = TVPBootMessage(TVPFormatMessage(TVPBootFailedCode, ttstr(code)).c_str());
		hintText = TVPBootMessage(TVPBootHintMessage(hint));
		report   = TVPBootMessage(TVPBootFailedReport);
	} else {
		title    = "起動できませんでした / Startup failed";
		lead     = "ゲームを起動できませんでした。\nThe game could not start.";
		codeline = std::string("エラーコード / error code:  ") + code;
		if (const char *h = TVPBootHintFallback(hint)) hintText = h;
		report   = "お手数ですが、 このエラーコードを添えてご連絡ください。\n"
		           "Please report this error code.";
	}

	std::string body;
	body += lead;
	body += "\n\n";
	body += codeline;
	body += "\n";
	body += what;
	body += "\n\n";
	body += detail;
	if (!hintText.empty()) {
		body += "\n\n";
		body += hintText;
	}
	body += "\n\n";
	body += report;

	TVPShowBootMessageBox(title, body);
}

void TVPAbortBoot(const char *code, const char *what,
	const std::string &detail, tTVPBootHint hint)
{
	TVPReportBootFailure(code, what, detail, hint);

	// ここから先は窓もレンダラも無いので、 普通の終了処理 (スクリプト例外 →
	// 確認ダイアログ → Terminate) には乗せられない。 溜まっているログを
	// 吐き切ってからそのまま落とす。
#ifdef TVP_USE_LOGCORE
	try { TVPFlushQueuedLoggingEvents(); } catch (...) {}
#endif
	std::exit(3);
}
