//---------------------------------------------------------------------------
//!@file 本体の小さな画面で共通の見た目 (色・箱・文字・ボタン)
//---------------------------------------------------------------------------
#ifndef __POCKET_SCREEN_PARTS_H__
#define __POCKET_SCREEN_PARTS_H__

#include "PocketScreen.h"

#include <algorithm>

struct tTVPPocketPalette { const char *page, *panel, *line, *fg, *muted, *accent, *onAccent, *select, *hover, *bad, *bar; };

inline const tTVPPocketPalette& TVPGetPocketPalette(bool dark)
{
	static const tTVPPocketPalette light = { "#eef0f3", "#ffffff", "#d9dde3", "#1d2129", "#5f6673", "#2f6fde", "#ffffff", "#dfe8fa", "#f0f4fc", "#c7362f", "#b4bac4" };
	static const tTVPPocketPalette darkOne = { "#15171b", "#1f2227", "#343941", "#e4e6ea", "#a3aab6", "#6b9cf0", "#10131a", "#2a3a5a", "#2a2e35", "#f0716a", "#565d69" };
	return dark ? darkOne : light;
}

struct tTVPPocketRect {
	int x = 0, y = 0, w = 0, h = 0;
	bool Has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct tTVPPocketScroll {
	int pos = 0, max = 0;
	bool Move(int d)
	{
		int next = std::max(0, std::min(max, pos + d));
		bool moved = next != pos;
		pos = next;
		return moved;
	}
};

//! @brief UTF-8 の最後の 1 文字の始まり
inline size_t TVPPocketLastCharStart(const std::string& s)
{
	size_t p = s.size();
	while (p > 0 && ((unsigned char)s[--p] & 0xc0) == 0x80) {}
	return p;
}

//! @brief 並びへ箱や文字を足す
struct tTVPPocketPainter {
	iTVPPocketTextMeasure& m;
	const tTVPPocketPalette& p;
	float scale;
	int radius, ring, hair, lh, lhS;

	tTVPPocketPainter(iTVPPocketTextMeasure& text, bool dark, float s)
		: m(text), p(TVPGetPocketPalette(dark)), scale(s), radius(S(6)), ring(std::max(2, S(2))), hair(std::max(1, S(1))),
		  lh(text.LineHeight(TVP_POCKET_TEXT_NORMAL)), lhS(text.LineHeight(TVP_POCKET_TEXT_SMALL)) {}

	int S(float v) const { return (int)(v * scale + 0.5f); }

	//! @brief 幅に収まらなければ «…» で詰める
	std::string Fit(std::string s, int size, bool bold, int width) const
	{
		if (width <= 0) return std::string();
		if (m.Width(s, size, bold) <= width) return s;
		std::vector<std::string> lines = m.Wrap(s, size, bold, std::max(1, width - m.Width("…", size, bold)));
		s = lines.empty() ? std::string() : lines.front();
		while (!s.empty() && m.Width(s + "…", size, bold) > width) s.erase(TVPPocketLastCharStart(s));
		return s + "…";
	}
	void Rect(tTVPPocketGroup& g, int x, int y, int w, int h, const char* bg, int r = 0, const char* bc = nullptr, int bw = 0) const
	{
		tTVPPocketItem i;
		i.x = x; i.y = y; i.w = w; i.h = h; i.bg = bg; i.radius = r;
		if (bc) { i.border = bc; i.borderWidth = bw; }
		g.items.push_back(std::move(i));
	}
	void Label(tTVPPocketGroup& g, int x, int y, int w, const std::string& s, const char* color,
		int size = TVP_POCKET_TEXT_NORMAL, bool bold = false) const
	{
		if (s.empty() || w <= 0) return;
		tTVPPocketItem i;
		i.x = x; i.y = y; i.w = w; i.h = m.LineHeight(size);
		i.text = Fit(s, size, bold, w); i.color = color; i.size = size; i.bold = bold;
		g.items.push_back(std::move(i));
	}
	int ButtonWidth(const std::string& s) const { return m.Width(s, TVP_POCKET_TEXT_NORMAL, false) + S(28); }
	void Button(tTVPPocketGroup& g, int x, int y, int w, int h, const std::string& s, bool primary, bool focus, bool over) const
	{
		if (focus) Rect(g, x - ring * 2, y - ring * 2, w + ring * 4, h + ring * 4, "", radius + ring * 2, p.accent, ring);
		Rect(g, x, y, w, h, primary ? p.accent : over ? p.hover : p.panel, radius, primary ? (over ? p.fg : p.accent) : over ? p.accent : p.line, hair);
		int tw = m.Width(s, TVP_POCKET_TEXT_NORMAL, false);
		Label(g, x + std::max(S(6), (w - tw) / 2), y + (h - lh) / 2, w - S(12), s, primary ? p.onAccent : p.fg);
	}
	void ScrollBar(tTVPPocketFrame& out, const tTVPPocketRect& r, const tTVPPocketScroll& s) const
	{
		if (s.max <= 0) return;
		tTVPPocketGroup g;
		g.x = r.x + r.w - S(8); g.y = r.y + S(2); g.w = S(6); g.h = r.h - S(4);
		int len = std::max(S(24), (int)((long long)g.h * r.h / (r.h + s.max)));
		Rect(g, 0, (int)((long long)(g.h - len) * s.pos / s.max), S(5), len, p.bar, S(2));
		out.groups.push_back(std::move(g));
	}
};

#endif
