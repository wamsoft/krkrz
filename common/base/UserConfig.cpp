//---------------------------------------------------------------------------
//!@file エンジン設定 (-userconf) の入口 (UserConfig.h)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "UserConfig.h"
#include "DebugIntf.h"
#include "SysInitIntf.h"
#include "WinConsole.h"   // TVPWriteStdErrText
#ifdef KRKRZ_USERCONF
#include "UserConfigScreen.h"
#endif

namespace {
bool s_userconfig_exit_flag = false;
}

void TVPSetUserConfigExitFlag(bool b) { s_userconfig_exit_flag = b; }
bool TVPGetUserConfigExitFlag() { return s_userconfig_exit_flag; }

//---------------------------------------------------------------------------
bool TVPExecuteUserConfig()
{
#ifndef KRKRZ_DESKTOP
	return false;
#else
	if (!TVPGetCommandLine(TJS_W("-userconf"))) return false;
#ifdef KRKRZ_USERCONF
	tTVPUserConfigScreen screen;
	if (TVPRunPocketScreen(screen)) return true;
	const tjs_char* message = TJS_W("UserConfig: the settings screen cannot be shown in this environment");
#else
	const tjs_char* message = TJS_W("UserConfig: this build has no settings screen");
#endif
	// 設定するつもりで起動しているので、ゲームは始めない
	TVPAddImportantLog(message);
	TVPWriteStdErrText((ttstr(message) + TJS_W("\n")).c_str());
	return true;
#endif // KRKRZ_DESKTOP
}
