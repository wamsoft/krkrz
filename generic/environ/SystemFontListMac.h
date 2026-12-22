//---------------------------------------------------------------------------
// macOS の OS フォントの一覧 (SystemFontListMac.cpp)
//---------------------------------------------------------------------------
#ifndef __SYSTEM_FONT_LIST_MAC_H__
#define __SYSTEM_FONT_LIST_MAC_H__

#include <string>
#include <vector>

struct tTVPMacFontEntry {
	std::string name;	// family 名 (UTF-8)
	std::string path;	// ファイルのパス (UTF-8)
	int index;		// ファイル内の書体番号 (.ttc 以外は 0)
};

void TVPEnumerateMacSystemFonts(std::vector<tTVPMacFontEntry> &out);

#endif
