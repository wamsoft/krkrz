//---------------------------------------------------------------------------
//!@file 本体の小さな画面を PocketJS で描く部分 (PocketScreen.h)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#ifdef KRKRZ_USERCONF

#include "PocketScreen.h"
#include "CharacterSet.h"
#include "DebugIntf.h"
#include "FontServiceIntf.h"
#include "SysInitIntf.h"
#include "UserConfigModel.h"

#include <kzpocket/PocketView.h>
#include <kzpocket/ShapedTextSource.h>
#include <pocket/spec.h>
#include "userconf_ui/host/export/pocket_profile.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

extern void TVPInializeFontRasterizers();
extern const ttstr& TVPGetDefaultFaceNames();
extern "C" const char krkrz_userconf_pkb[];
extern "C" const unsigned int krkrz_userconf_pkb_size;

namespace {

ttstr U16(const std::string& s)
{
	tjs_string w;
	TVPUtf8ToUtf16(w, s);
	return ttstr(w.c_str());
}

//---------------------------------------------------------------------------
// 文字 (本体のフォント機構)
//---------------------------------------------------------------------------
class ShapeSink : public iTVPFontShapeSink {
public:
	std::vector<tTVPFontShapedGlyph> glyphs;
	float width = 0, ascent = 0, descent = 0;
	void TJS_INTF_METHOD Begin(tjs_int count, float w, float a, float d) override
	{
		glyphs.reserve(count); width = w; ascent = a; descent = d;
	}
	void TJS_INTF_METHOD Glyph(const tTVPFontShapedGlyph& g) override { glyphs.push_back(g); }
};

class EngineText : public kzpocket::ShapedTextSource {
public:
	explicit EngineText(const ttstr& names) : chain_(TVPFontAcquireFaceChain(names))
	{
		if (!chain_ || TVPFontChainCount(chain_) <= 0) throw std::runtime_error("no font is available");
	}
	~EngineText() { if (chain_) TVPFontReleaseFaceChain(chain_); }

protected:
	bool ShapeLine(const std::string& utf8, int px, ShapedLine& out) override
	{
		out = ShapedLine();
		if (utf8.empty()) {
			tTVPFontLineMetrics m;
			if (TVPFontGetLineMetrics(TVPFontChainFaceAt(chain_, 0), px, &m)) { out.ascent = m.Ascent; out.descent = m.Descent; }
			return true;
		}
		ShapeSink sink;
		if (!TVPFontShapeLine(chain_, U16(utf8), px, TVP_FONT_BASEDIR_AUTO, &sink)) return false;
		out.width = sink.width; out.ascent = sink.ascent; out.descent = sink.descent;
		for (const auto& g : sink.glyphs)
			out.glyphs.push_back(ShapedGlyph{ g.GlyphId, (int)g.FaceIndexInChain, g.X + g.XOffset, g.Y + g.YOffset, g.Advance, g.Cluster });
		return true;
	}
	bool RenderGlyph(int face, uint32_t gid, int px, bool bold, GlyphBitmap& out) override
	{
		tTVPFontFaceHandle handle = TVPFontChainFaceAt(chain_, face);
		tTVPFontGlyphBitmap bmp;
		if (!handle || !TVPFontGetGlyphBitmap(handle, gid, px, true, bold, false, &bmp)) return false;
		out.color = bmp.Format == TVP_FONT_BITMAP_BGRA;
		size_t line = (size_t)bmp.Width * (out.color ? 4 : 1);
		out.left = bmp.Left; out.top = bmp.Top; out.width = bmp.Width; out.height = bmp.Height;
		out.pixels.resize(line * bmp.Height);
		for (int r = 0; r < bmp.Height; r++) {
			const uint8_t* src = bmp.Pitch >= 0 ? bmp.Buffer + (size_t)r * bmp.Pitch
				: bmp.Buffer + (size_t)(bmp.Height - 1 - r) * (size_t)(-bmp.Pitch);
			memcpy(out.pixels.data() + r * line, src, line);
		}
		return true;
	}
private:
	tTVPFontFaceChainHandle chain_;
};

// PocketJS は 100% の大きさ (12 / 14 / 16px) の文字を並べているつもりで、寸法と画像だけが表示倍率ぶん大きい。
// 箱の座標は C++ が物理 px で渡すので、文字の原点は動かさない
class ScaledText : public kzpocket::TextSource, public iTVPPocketTextMeasure {
public:
	explicit ScaledText(const ttstr& names) : text_(names) {}
	void SetScale(float s) { scale_ = s; }

	void Measure(const std::string& utf8, uint32_t slot, float tracking, float lineHeight, float& w, float& h) override
	{
		text_.Measure(utf8, slot, tracking, lineHeight, w, h);
		w = std::ceil(w * scale_) + 1; h = std::ceil(h * scale_);
	}
	void Wrap(const std::string& utf8, uint32_t slot, float maxWidth, std::vector<uint32_t>& breaks) override
	{
		text_.Wrap(utf8, slot, maxWidth / scale_, breaks);
	}
	bool LayoutGlyphs(const pocket_draw_op* op, float scale, std::vector<Glyph>& out, uint32_t& color) override
	{
		if (!text_.LayoutGlyphs(op, scale * scale_, out, color)) return false;
		float origin[2];
		memcpy(origin, &op->words[2], sizeof(origin));
		int dx = (int)std::floor(origin[0] * scale * (scale_ - 1) + 0.5f);
		int dy = (int)std::floor(origin[1] * scale * (scale_ - 1) + 0.5f);
		for (auto& g : out) { g.x -= dx; g.y -= dy; }
		return true;
	}

	int Width(const std::string& utf8, int size, bool bold) override
	{
		float w, h;
		Measure(utf8, Slot(size, bold), 0, NAN, w, h);
		return (int)w;
	}
	std::vector<std::string> Wrap(const std::string& utf8, int size, bool bold, int maxWidth) override
	{
		std::vector<std::string> lines;
		size_t start = 0;
		for (;;) {
			size_t nl = utf8.find('\n', start);
			std::string line = utf8.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
			std::vector<uint32_t> breaks;
			Wrap(line, Slot(size, bold), (float)maxWidth, breaks);
			tjs_string w;
			TVPUtf8ToUtf16(w, line);
			size_t from = 0;
			for (size_t i = 0; i <= breaks.size(); i++) {
				size_t to = i < breaks.size() ? breaks[i] : w.size();
				std::string part;
				TVPUtf16ToUtf8(part, w.substr(from, to - from));
				lines.push_back(part);
				from = to;
			}
			if (nl == std::string::npos) return lines;
			start = nl + 1;
		}
	}
	int LineHeight(int size) override
	{
		static const int px[] = { 12, 14, 16 };
		return (int)std::ceil(px[size] * 1.25f * scale_);
	}

private:
	static uint32_t Slot(int size, bool bold) { return (uint32_t)size + (bold ? 7 : 0); }   // kzpocket の SlotStyle
	EngineText text_;
	float scale_ = 1;
};

// 言語ごとの書体 → 本体の既定 → 埋め込みの順に、あるものだけを使う
ttstr FontNames()
{
	TVPInializeFontRasterizers();
	std::string lang = TVPGetUserConfigLanguage();
	const char* names = "Yu Gothic UI,Meiryo UI,Hiragino Sans,Noto Sans CJK JP,Noto Sans JP";
	if (lang == "en") names = "Segoe UI,Helvetica Neue,Noto Sans,Yu Gothic UI,Hiragino Sans,Noto Sans CJK JP";
	// macOS の PingFang は FreeType が描けない形式の版があるので使わない
	else if (lang == "chs") names = "Microsoft YaHei UI,Hiragino Sans GB,Noto Sans CJK SC,Noto Sans SC";
	else if (lang == "cht") names = "Microsoft JhengHei UI,Heiti TC,Noto Sans CJK TC,Noto Sans TC";
	ttstr list;
	std::string all = names;
	for (size_t p = 0; p <= all.size();) {
		size_t c = all.find(',', p);
		if (c == std::string::npos) c = all.size();
		ttstr n = U16(all.substr(p, c - p));
		if (TVPFontNameKnown(n)) { if (!list.IsEmpty()) list += TJS_W(","); list += n; }
		p = c + 1;
	}
	if (!list.IsEmpty()) list += TJS_W(",");
	return list + TVPGetDefaultFaceNames();
}

//---------------------------------------------------------------------------
void AppendJsonString(std::string& out, const std::string& s)
{
	out += '"';
	for (unsigned char c : s) {
		if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
		else if (c < 0x20) { char tmp[8]; snprintf(tmp, sizeof(tmp), "\\u%04x", c); out += tmp; }
		else out += (char)c;
	}
	out += '"';
}

void AppendRect(std::string& out, int x, int y, int w, int h)
{
	char tmp[96];
	snprintf(tmp, sizeof(tmp), "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d", x, y, w, h);
	out += tmp;
}

std::string FrameJson(const tTVPPocketFrame& f, int width, int height)
{
	std::string out = "{\"type\":\"state\",\"value\":{\"w\":" + std::to_string(width) + ",\"h\":" + std::to_string(height) + ",\"bg\":";
	AppendJsonString(out, f.bg);
	out += ",\"groups\":[";
	bool firstGroup = true;
	for (const auto& g : f.groups) {
		out += firstGroup ? "{" : ",{"; firstGroup = false;
		AppendRect(out, g.x, g.y, g.w, g.h);
		out += ",\"items\":[";
		bool first = true;
		for (const auto& i : g.items) {
			out += first ? "{" : ",{"; first = false;
			AppendRect(out, i.x, i.y, i.w, i.h);
			if (!i.bg.empty()) { out += ",\"bg\":"; AppendJsonString(out, i.bg); }
			if (i.radius) out += ",\"r\":" + std::to_string(i.radius);
			if (i.borderWidth) { out += ",\"bw\":" + std::to_string(i.borderWidth) + ",\"bc\":"; AppendJsonString(out, i.border); }
			if (!i.text.empty()) {
				out += ",\"t\":"; AppendJsonString(out, i.text);
				out += ",\"c\":"; AppendJsonString(out, i.color);
				out += ",\"s\":" + std::to_string(i.size);
				if (i.bold) out += ",\"b\":true";
			}
			out += "}";
		}
		out += "]}";
	}
	return out + "]}}";
}

void PocketLog(int level, const char* message)
{
	if (level <= 1) TVPAddImportantLog(ttstr(TJS_W("PocketJS: ")) + U16(message));
}

} // anonymous

//---------------------------------------------------------------------------
struct tTVPPocketScreen::Impl {
	iTVPPocketScreenLogic& logic;
	ScaledText text;
	std::unique_ptr<kzpocket::PocketView> view;
	int width = 1, height = 1;
	float scale = 1;
	bool dark = false;
	bool resized = true;
	std::string last;
	const uint8_t* pixels = nullptr;
	size_t stride = 0;
	bool flushed = false;

	explicit Impl(iTVPPocketScreenLogic& l) : logic(l), text(FontNames())
	{
		kzpocket::SetLogFunc(PocketLog);
		std::vector<uint8_t> package(krkrz_userconf_pkb, krkrz_userconf_pkb + krkrz_userconf_pkb_size);
		view.reset(new kzpocket::PocketView(KZPOCKET_PROFILE(pocket_profile), &text, std::move(package),
			[this](int, int, int, int, const uint8_t* p, size_t s) { pixels = p; stride = s; flushed = true; }));
	}
};

tTVPPocketScreen::tTVPPocketScreen(iTVPPocketScreenLogic& logic) : impl_(new Impl(logic)) {}
tTVPPocketScreen::~tTVPPocketScreen() = default;
int tTVPPocketScreen::Width() const { return impl_->width; }
int tTVPPocketScreen::Height() const { return impl_->height; }
const uint8_t* tTVPPocketScreen::Pixels() const { return impl_->pixels; }
size_t tTVPPocketScreen::Stride() const { return impl_->stride; }
iTVPPocketScreenLogic& tTVPPocketScreen::Logic() { return impl_->logic; }

void tTVPPocketScreen::Resize(int width, int height, float scale, bool dark)
{
	width = width < 1 ? 1 : width > MaxWidth ? MaxWidth : width;
	height = height < 1 ? 1 : height > MaxHeight ? MaxHeight : height;
	if (!(scale > 0)) scale = 1;
	if (width == impl_->width && height == impl_->height && scale == impl_->scale && dark == impl_->dark) return;
	impl_->width = width; impl_->height = height; impl_->dark = dark;
	impl_->scale = scale;
	impl_->text.SetScale(scale);
	impl_->resized = true;
}

bool tTVPPocketScreen::Update()
{
	tTVPPocketFrame frame;
	impl_->logic.Layout(impl_->width, impl_->height, impl_->scale, impl_->dark, impl_->text, frame);
	std::string json = FrameJson(frame, impl_->width, impl_->height);
	if (json == impl_->last && !impl_->resized) return false;
	impl_->last = json;
	impl_->resized = false;
	impl_->flushed = false;
	impl_->view->Post(json);
	// 届いた状態が画素になるまで進める (受け取り → 配置 → 描画で数 tick)
	for (int i = 0; i < 4; i++)
		if (!impl_->view->Tick()) throw std::runtime_error("the PocketJS runtime failed");
	return impl_->flushed;
}

//---------------------------------------------------------------------------
// 確認用: 窓を出さずに操作列を流し、画像 (BMP) を書く
//   (-userconf / -about に付ける)
//   -userconfsnapshot=<フォルダ>  最後の画面を last.bmp に書く
//   -userconfsize=<幅>x<高さ>[@倍率%][d]   既定 960x640@100。d で暗い配色
//   -userconfkeys=<操作>,...      up down left right ok back next prev pageup pagedown home end erase close
//                                 click:x:y  wheel:x:y:dy  text:文字  shot:名前
//---------------------------------------------------------------------------
namespace {

std::string OptionU8(const tjs_char* name)
{
	tTJSVariant v;
	std::string out;
	if (TVPGetCommandLine(name, &v)) TVPUtf16ToUtf8(out, ttstr(v).AsStdString());
	return out;
}

void WriteBmp(const tTVPPocketScreen& s, const std::filesystem::path& path)
{
	int w = s.Width(), h = s.Height();
	uint32_t size = (uint32_t)w * h * 4;
	uint8_t head[54] = { 'B', 'M' };
	auto put = [&head](int at, uint32_t v) { for (int i = 0; i < 4; i++) head[at + i] = (uint8_t)(v >> (8 * i)); };
	put(2, 54 + size); put(10, 54); put(14, 40); put(18, (uint32_t)w); put(22, (uint32_t)-h);
	head[26] = 1; head[28] = 32; put(34, size);
	std::vector<uint8_t> px(size);
	for (int y = 0; y < h && s.Pixels(); y++) {
		const uint8_t* from = s.Pixels() + s.Stride() * y;
		uint8_t* to = px.data() + (size_t)w * 4 * y;
		for (int x = 0; x < w; x++, from += 4, to += 4) { to[0] = from[2]; to[1] = from[1]; to[2] = from[0]; to[3] = 255; }
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write((const char*)head, sizeof(head));
	out.write((const char*)px.data(), px.size());
	if (!out) TVPAddImportantLog(TJS_W("UserConfig: cannot write the snapshot"));
}

void RunSnapshot(tTVPPocketScreen& screen, const std::string& folder)
{
	int w = 960, h = 640, percent = 100;
	std::string size = OptionU8(TJS_W("-userconfsize"));
	if (!size.empty()) sscanf(size.c_str(), "%dx%d@%d", &w, &h, &percent);
	screen.Resize(w, h, percent / 100.0f, !size.empty() && size.back() == 'd');
	screen.Update();
	std::filesystem::path dir = std::filesystem::u8path(folder);
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);

	static const char* const names[] = { "up", "down", "left", "right", "ok", "back", "next", "prev", "pageup", "pagedown", "home", "end", "erase" };
	iTVPPocketScreenLogic& logic = screen.Logic();
	std::string keys = OptionU8(TJS_W("-userconfkeys"));
	for (size_t p = 0; p < keys.size() && !logic.Done();) {
		size_t c = keys.find(',', p);
		if (c == std::string::npos) c = keys.size();
		std::string op = keys.substr(p, c - p);
		p = c + 1;
		int x = 0, y = 0, d = 0;
		bool known = true;
		if (sscanf(op.c_str(), "click:%d:%d", &x, &y) == 2) {
			logic.OnPointer(x, y, false); logic.OnPointer(x, y, true); logic.OnPointer(x, y, false);
		} else if (sscanf(op.c_str(), "wheel:%d:%d:%d", &x, &y, &d) == 3) logic.OnScroll(x, y, d);
		else if (op.compare(0, 5, "text:") == 0) logic.OnText(op.substr(5));
		else if (op.compare(0, 5, "shot:") == 0) WriteBmp(screen, dir / std::filesystem::u8path(op.substr(5) + ".bmp"));
		else if (op == "close") logic.OnCloseRequest();
		else {
			known = false;
			for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
				if (op == names[i]) { logic.OnKey((tTVPPocketKey)i); known = true; }
		}
		if (!known) TVPAddImportantLog(ttstr(TJS_W("UserConfig: unknown operation in -userconfkeys: ")) + U16(op));
		screen.Update();
	}
	WriteBmp(screen, dir / "last.bmp");
}

} // anonymous

bool TVPRunPocketScreen(iTVPPocketScreenLogic& logic)
{
	try {
		tTVPPocketScreen screen(logic);
		std::string folder = OptionU8(TJS_W("-userconfsnapshot"));
		if (!folder.empty()) { RunSnapshot(screen, folder); return true; }
		return TVPRunPocketScreenWindow(screen);
	} catch (const std::exception& e) {
		TVPAddImportantLog(ttstr(TJS_W("UserConfig: cannot show the screen: ")) + U16(e.what()));
		return false;
	}
}

#endif // KRKRZ_USERCONF
