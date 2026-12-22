//---------------------------------------------------------------------------
//!@file バージョン情報 (-about / System.showVersion) の画面の中身 (AboutScreen.h)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#ifdef KRKRZ_USERCONF

#include "AboutScreen.h"
#include "CharacterSet.h"
#include "ClipboardIntf.h"
#include "UserConfigModel.h"

namespace {

struct Texts { const char *title, *license, *environment, *copy, *close, *copied, *copyFailed; };
const Texts kJa = { "吉里吉里Z バージョン情報", "ライセンス", "環境情報", "環境情報をコピー", "閉じる", "環境情報をコピーしました", "コピーできませんでした" };
const Texts kEn = { "About Kirikiri Z", "License", "Environment", "Copy environment info", "Close", "Copied the environment info", "Could not copy" };
const Texts kChs = { "吉里吉里Z 版本信息", "许可证", "环境信息", "复制环境信息", "关闭", "已复制环境信息", "无法复制" };
const Texts kCht = { "吉里吉里Z 版本資訊", "授權", "環境資訊", "複製環境資訊", "關閉", "已複製環境資訊", "無法複製" };

const Texts& T(const std::string& lang)
{
	return lang == "en" ? kEn : lang == "chs" ? kChs : lang == "cht" ? kCht : kJa;
}

std::string U8(const ttstr& s)
{
	std::string out;
	TVPUtf16ToUtf8(out, s.AsStdString());
	out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
	return out;
}

} // anonymous

//---------------------------------------------------------------------------
tTVPAboutScreen::tTVPAboutScreen(const tTVPAboutText& text) : lang_(TVPGetUserConfigLanguage()), environment_(text.environment)
{
	body_[TabLicense] = U8(text.license);
	body_[TabEnvironment] = U8(text.environment);
}

std::string tTVPAboutScreen::Title() const { return T(lang_).title; }

void tTVPAboutScreen::WrapBody(int tab, int width, const tTVPPocketPainter& paint)
{
	if (wrapWidth_[tab] == width && wrapScale_ == paint.scale) return;
	wrapWidth_[tab] = width;
	std::vector<Line>& lines = lines_[tab];
	lines.clear();
	const std::string& s = body_[tab];
	for (size_t start = 0; start < s.size();) {
		size_t end = s.find('\n', start);
		if (end == std::string::npos) end = s.size();
		std::string row = s.substr(start, end - start);
		start = end + 1;
		size_t head = row.find_first_not_of(' ');
		if (head != std::string::npos && row.find("   ", head) != std::string::npos) {
			// 空白で桁をそろえた一覧。字幅がそろっていない書体なので、桁の位置へ置き直す
			Line line;
			int column = 0;
			for (size_t i = 0; i < row.size();) {
				size_t from = row.find_first_not_of(' ', i);
				if (from == std::string::npos) break;
				column += (int)(from - i);
				size_t to = row.find("  ", from);
				if (to == std::string::npos) to = row.size();
				std::string part = row.substr(from, to - from);
				line.parts.push_back({ column, part });
				for (unsigned char c : part) if ((c & 0xc0) != 0x80) column += c >= 0xe0 ? 2 : 1;
				i = to;
			}
			lines.push_back(std::move(line));
			continue;
		}
		for (auto& part : paint.m.Wrap(row, TVP_POCKET_TEXT_NORMAL, false, width)) lines.push_back(Line{ { { 0, part } } });
	}
}

void tTVPAboutScreen::Layout(int W, int H, float scale, bool dark, iTVPPocketTextMeasure& m, tTVPPocketFrame& out)
{
	const Texts& t = T(lang_);
	const tTVPPocketPainter paint(m, dark, scale);
	const tTVPPocketPalette& p = paint.p;
	auto S = [&](float v) { return paint.S(v); };
	const int pad = S(16), bh = S(34), headH = S(44), tabH = S(38), footH = bh + S(20);
	out.bg = p.page;
	auto over = [this](int target) { return !showFocus_ && target_[target].Has(px_, py_); };
	auto focused = [this](int target) { return showFocus_ && focus_ == target; };

	{
		tTVPPocketGroup g;
		g.w = W; g.h = headH;
		paint.Label(g, pad, (headH - m.LineHeight(TVP_POCKET_TEXT_LARGE)) / 2, W - pad * 2, t.title, p.fg, TVP_POCKET_TEXT_LARGE, true);
		out.groups.push_back(std::move(g));
	}
	{
		tTVPPocketGroup g;
		g.y = headH; g.w = W; g.h = tabH;
		int x = pad / 2;
		for (int i = 0; i < 2; i++) {
			const char* s = i == TabLicense ? t.license : t.environment;
			bool on = i == tab_;
			int w = m.Width(s, TVP_POCKET_TEXT_NORMAL, true) + S(28);
			target_[i] = { x, headH, w, tabH - S(6) };
			if (on || over(i)) paint.Rect(g, x, 0, w, tabH - S(6), on ? p.select : p.hover, paint.radius);
			paint.Label(g, x + S(14), (tabH - S(6) - paint.lh) / 2, w - S(14), s, on ? p.accent : p.muted, TVP_POCKET_TEXT_NORMAL, on);
			x += w + S(6);
		}
		out.groups.push_back(std::move(g));
	}
	{
		tTVPPocketGroup g;
		g.y = H - footH; g.w = W; g.h = footH;
		int y = S(10), w = paint.ButtonWidth(t.close), x = W - pad - w;
		target_[ButtonClose] = { x, g.y + y, w, bh };
		paint.Button(g, x, y, w, bh, t.close, true, focused(ButtonClose), over(ButtonClose));
		w = paint.ButtonWidth(t.copy);
		x -= w + S(10);
		target_[ButtonCopy] = { x, g.y + y, w, bh };
		paint.Button(g, x, y, w, bh, t.copy, false, focused(ButtonCopy), over(ButtonCopy));
		if (message_) paint.Label(g, pad, y + (bh - paint.lhS) / 2, x - pad - S(12), message_ == 1 ? t.copied : t.copyFailed,
			message_ == 1 ? p.accent : p.bad, TVP_POCKET_TEXT_SMALL, true);
		out.groups.push_back(std::move(g));
	}

	// ---- 本文
	tTVPPocketRect body{ pad / 2, headH + tabH, std::max(1, W - pad), std::max(1, H - headH - tabH - footH) };
	tTVPPocketGroup g;
	g.x = body.x; g.y = body.y; g.w = body.w; g.h = body.h;
	paint.Rect(g, 0, 0, g.w, g.h, p.panel, paint.radius, p.line, paint.hair);
	out.groups.push_back(g);
	g.items.clear();
	g.x += paint.hair; g.y += paint.hair; g.w -= paint.hair * 2; g.h -= paint.hair * 2;

	const int rowH = paint.lh + S(2), width = std::max(1, g.w - pad * 2), column = std::max(1, S(8));
	if (wrapScale_ != scale) wrapWidth_[0] = wrapWidth_[1] = 0;
	wrapScale_ = scale;
	WrapBody(tab_, width, paint);
	const std::vector<Line>& lines = lines_[tab_];
	tTVPPocketScroll& sc = scroll_[tab_];
	line_ = rowH * 2;
	page_ = std::max(rowH, g.h - rowH * 2);
	sc.max = std::max(0, (int)lines.size() * rowH + S(20) - g.h);
	sc.Move(0);
	for (int i = std::max(0, (sc.pos - S(10)) / rowH); i < (int)lines.size(); i++) {
		int y = S(10) + i * rowH - sc.pos;
		if (y >= g.h) break;
		for (const auto& part : lines[i].parts)
			paint.Label(g, pad + part.first * column, y, width - part.first * column, part.second, p.fg);
	}
	out.groups.push_back(std::move(g));
	paint.ScrollBar(out, body, sc);
}

//---------------------------------------------------------------------------
void tTVPAboutScreen::Activate(int target)
{
	switch (target) {
	case TabLicense: case TabEnvironment: tab_ = target; break;
	case ButtonCopy:
		try { TVPClipboardSetText(environment_); message_ = 1; } catch (...) { message_ = 2; }
		break;
	case ButtonClose: done_ = true; break;
	}
}

void tTVPAboutScreen::OnKey(tTVPPocketKey key)
{
	showFocus_ = true;
	tTVPPocketScroll& sc = scroll_[tab_];
	switch (key) {
	case tTVPPocketKey::Up: sc.Move(-line_); break;
	case tTVPPocketKey::Down: sc.Move(line_); break;
	case tTVPPocketKey::PageUp: sc.Move(-page_); break;
	case tTVPPocketKey::PageDown: sc.Move(page_); break;
	case tTVPPocketKey::Home: sc.Move(-sc.max); break;
	case tTVPPocketKey::End: sc.Move(sc.max); break;
	case tTVPPocketKey::Left: tab_ = TabLicense; break;
	case tTVPPocketKey::Right: tab_ = TabEnvironment; break;
	case tTVPPocketKey::Next: case tTVPPocketKey::Prev: focus_ = focus_ == ButtonClose ? ButtonCopy : ButtonClose; break;
	case tTVPPocketKey::Ok: Activate(focus_); break;
	case tTVPPocketKey::Back: done_ = true; break;
	default: break;
	}
}

int tTVPAboutScreen::TargetAt(int x, int y) const
{
	for (int i = 0; i < TargetCount; i++) if (target_[i].Has(x, y)) return i;
	return -1;
}

void tTVPAboutScreen::OnPointer(int x, int y, bool down)
{
	if (x != px_ || y != py_ || down != down_) showFocus_ = false;
	px_ = x; py_ = y;
	if (down && !down_) press_ = TargetAt(x, y);
	else if (!down && down_) {
		if (press_ >= 0 && press_ == TargetAt(x, y)) Activate(press_);
		press_ = -1;
	}
	down_ = down;
}

void tTVPAboutScreen::OnScroll(int, int, int dy)
{
	press_ = -1;   // 指で送ったときは、離しても押したことにしない
	scroll_[tab_].Move(dy);
}

#endif // KRKRZ_USERCONF
