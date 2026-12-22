//---------------------------------------------------------------------------
//!@file エンジン設定 (-userconf) の中身 (UserConfigModel.h)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#ifdef KRKRZ_USERCONF

#include "UserConfigModel.h"
#include "UserConfig.h"
#include "CharacterSet.h"
#include "DebugIntf.h"
#include "MsgLanguage.h"
#include "ReadOptionDesc.h"
#include "SysInitIntf.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <set>

namespace {

std::string U8(const tjs_string& s)
{
	std::string out;
	TVPUtf16ToUtf8(out, s);
	return out;
}

tjs_string U16(const std::string& s)
{
	tjs_string out;
	TVPUtf8ToUtf16(out, s);
	return out;
}

std::filesystem::path ToFsPath(const std::string& s)
{
#ifdef _WIN32
	tjs_string w = U16(s);
	return std::filesystem::path(std::wstring(w.begin(), w.end()));
#else
	return std::filesystem::path(s);
#endif
}

// 選択肢の既定値。IsDefault が無ければ先頭
tjs_string DefaultOf(const tTVPCommandOption& opt)
{
	if (opt.Type == tTVPCommandOption::VT_String) return opt.Value;
	for (const auto& v : opt.Values) if (v.IsDefault) return v.Value;
	return opt.Values.empty() ? tjs_string() : opt.Values.front().Value;
}

// 今の値 (.cf / .cfu / 起動引数を反映したもの)。無ければ既定値
tjs_string CurrentOf(const tTVPCommandOption& opt, const tjs_string& def)
{
	tTJSVariant v;
	tjs_string arg = tjs_string(TJS_W("-")) + opt.Name;
	if (!TVPGetCommandLine(arg.c_str(), &v)) return def;
	tjs_string cur = ttstr(v).AsStdString();
	if (opt.Type == tTVPCommandOption::VT_Select) {
		for (const auto& c : opt.Values) if (c.Value == cur) return cur;
		return def;   // 選択肢に無い値は既定値として見せる
	}
	return cur;
}

//---------------------------------------------------------------------------
// .cfu の書き出し (WINVER の旧設定ダイアログと同じ書式)
//---------------------------------------------------------------------------
const char* const kCfuHeader =
"; ============================================================================\r\n"
"; *DO NOT EDIT* this file unless you are understanding what you are doing.\r\n"
"; FYI:\r\n"
";  Each line consists of NAME=\"VALUE\" pair, VALUE is a series of\r\n"
";  \\xNN, where NN is hexadecimal representation of UNICODE codepoint.\r\n"
";  For example, opt=\"\\x61\\x62\\x63\\x3042\\x3044\\x3046\" means that the\r\n"
";  value of options \"opt\" is alphabets a, b, and c followed by Japanese\r\n"
";  Hiraganas A, I, and U.\r\n"
";  DO NOT PUT non-escaped value like opt=\"abc\". This doesn't work and should\r\n"
";  be like opt=\"\\x61\\x62\\x63\".\r\n"
"; ============================================================================\r\n";

std::string EncodeCfuValue(const tjs_string& value)
{
	std::string ret = "\"";
	char tmp[16];
	for (tjs_char ch : value) {
		snprintf(tmp, sizeof(tmp), "\\x%X", static_cast<unsigned>(ch));
		ret += tmp;
	}
	return ret + "\"";
}

// 既存の .cfu のうち、設定画面で扱わない項目の行を残す (手で足した行などを消さない)。
// 扱う項目のうち既存の .cfu にあったものの名前は present に入れる
std::vector<std::string> KeepUnmanagedLines(const std::filesystem::path& path,
                                            const std::set<std::string>& managed,
                                            std::set<std::string>& present)
{
	std::vector<std::string> kept;
	std::ifstream in(path, std::ios::binary);
	if (!in) return kept;
	std::string line;
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		size_t p = line.find_first_not_of(" \t");
		if (p == std::string::npos || line[p] == ';') continue;
		size_t eq = line.find('=', p);
		if (eq == std::string::npos) continue;
		std::string key = line.substr(p, eq - p);
		while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
		if (managed.count(key)) { present.insert(key); continue; }
		kept.push_back(line);
	}
	return kept;
}

} // anonymous

//---------------------------------------------------------------------------
// 画面の文言の言語 ("ja" / "en" / "chs" / "cht")。項目の説明文は optiondesc 側で選ばれている
std::string TVPGetUserConfigLanguage()
{
	std::vector<std::string> sfx = TVPGetMessageResourceSuffixes();
	std::string s = sfx.empty() ? std::string() : sfx.front();
	if (s == "-en") return "en";
	if (s == "-chs") return "chs";
	if (s == "-cht") return "cht";
	return "ja";
}
//---------------------------------------------------------------------------
tTVPUserConfigModel::tTVPUserConfigModel()
	: language_(TVPGetUserConfigLanguage()), file_(U8(TVPGetUserConfigFilePath()))
{
	std::unique_ptr<tTVPCommandOptionList> options(TVPGetEngineCommandDesc());
	if (!options) options.reset(new tTVPCommandOptionList());
	TVPMergeAllPluginCommandDesc(*options);

	for (const auto& cat : options->Categories) {
		Category c;
		c.name = U8(cat.Name);
		for (const auto& opt : cat.Options) {
			if (!opt.User) continue;
			if (opt.Type != tTVPCommandOption::VT_Select && opt.Type != tTVPCommandOption::VT_String) continue;
			if (opt.Type == tTVPCommandOption::VT_Select && opt.Values.empty()) continue;
			Item it;
			it.name = U8(opt.Name);
			it.caption = U8(opt.Caption);
			it.description = U8(opt.Description);
			it.isSelect = opt.Type == tTVPCommandOption::VT_Select;
			it.length = opt.Length;
			for (const auto& v : opt.Values) it.values.push_back({ U8(v.Value), U8(v.Description) });
			tjs_string def = DefaultOf(opt);
			it.def = U8(def);
			it.current = U8(CurrentOf(opt, def));
			c.items.push_back(std::move(it));
		}
		if (!c.items.empty()) categories_.push_back(std::move(c));
	}
}
//---------------------------------------------------------------------------
tTVPUserConfigModel::SaveResult tTVPUserConfigModel::Save(
	const std::map<std::string, std::string>& values, int* written, std::string* badName) const
{
	if (written) *written = 0;
	if (file_.empty()) return SaveResult::NoPath;

	std::set<std::string> managed;
	for (const auto& c : categories_) for (const auto& it : c.items) managed.insert(it.name);
	std::filesystem::path path = ToFsPath(file_);
	std::set<std::string> present;
	std::vector<std::string> kept = KeepUnmanagedLines(path, managed, present);

	std::string lines;
	int count = 0;
	for (const auto& c : categories_) for (const auto& it : c.items) {
		auto found = values.find(it.name);
		if (found == values.end()) continue;
		tjs_string v = U16(found->second);
		if (it.isSelect) {
			bool ok = false;
			for (const auto& choice : it.values) if (choice.value == found->second) { ok = true; break; }
			if (!ok) {
				if (badName) *badName = it.name;
				return SaveResult::InvalidValue;
			}
		} else if (it.length > 0 && (tjs_int)v.size() > it.length) {
			v.resize(it.length);
		}
		// 書くのは «この画面で変えた項目» と «もともと .cfu にあった項目» だけ。
		// 変えていない項目は書かず、ゲーム側の .cf や埋め込みの設定が効くようにする
		// (.cf の値をそのまま .cfu へ写すと、後で制作側が .cf を変えても効かなくなる)
		if (v == U16(it.current) && !present.count(it.name)) continue;
		lines += it.name + "=" + EncodeCfuValue(v) + "\r\n";
		count++;
	}

	std::error_code ec;
	if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) return SaveResult::WriteFailed;
	out << kCfuHeader;
	for (const auto& k : kept) out << k << "\r\n";
	out << lines;
	out.close();
	if (!out) return SaveResult::WriteFailed;

	TVPAddImportantLog(ttstr(TJS_W("UserConfig: saved ")) + ttstr(U16(file_).c_str()));
	if (written) *written = count;
	return SaveResult::Ok;
}

#endif // KRKRZ_USERCONF
