//---------------------------------------------------------------------------
//!@file バージョン情報 (-about / System.showVersion) の入口 (AboutPage.h)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "AboutPage.h"
#include "AboutScreen.h"
#include "MsgIntf.h"
#include "DebugIntf.h"
#include "SysInitIntf.h"
#include "WinConsole.h"   // TVPWriteStdErrText
#include "LicenseIntf.h"  // TVP_TEXT_EOL

#include <cstdlib>
#include <memory>

extern ttstr TVPGetLicenseString();   // common/msg/MsgIntf.cpp

tTVPAboutText TVPMakeAboutText()
{
	tTVPAboutText t;
	t.version = TVPGetVersionInformation();
	t.license = TVPGetLicenseString();
	t.environment = TVPGetImportantLog();
	return t;
}

namespace {

// wait: 閉じるまで待つ。false: 画面を出せなかった
bool ShowScreen(bool wait)
{
#ifdef KRKRZ_USERCONF
	std::unique_ptr<tTVPAboutScreen> screen(new tTVPAboutScreen(TVPMakeAboutText()));
	return wait ? TVPRunPocketScreen(*screen) : TVPOpenPocketScreen(std::move(screen));
#else
	(void)wait;
	return false;
#endif
}

} // anonymous

#ifdef __WINVER__

bool TVPShowAboutScreen() { return ShowScreen(false); }

#else

namespace {

// gamescope (Steam Deck のゲームモード) は 1 つの窓しか表示できない。
// ゲームの窓が無い -about は出せるが、ゲーム中に開く窓は出せない
bool IsSecondWindowUnavailable()
{
#if defined(__linux__) && !defined(__ANDROID__)
	return std::getenv("GAMESCOPE_WAYLAND_DISPLAY") != nullptr;
#else
	return false;
#endif
}

} // anonymous

//---------------------------------------------------------------------------
bool TVPCheckAboutPage()
{
	if (!TVPGetCommandLine(TJS_W("-about"))) return false;
	if (!ShowScreen(true)) {
		TVPWriteStdErrText(TVPGetAboutString().c_str());
		TVPWriteStdErrText(TVP_TEXT_EOL);
	}
	return true;
}
//---------------------------------------------------------------------------
void TVPShowAboutPage()
{
	if (!IsSecondWindowUnavailable() && ShowScreen(false)) return;
	TVPAddImportantLog(TJS_W("About: the version information screen cannot be shown here (see System.getAboutString())"));
}

#endif // __WINVER__
