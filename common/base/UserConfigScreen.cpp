//---------------------------------------------------------------------------
//!@file エンジン設定 (-userconf) の画面の中身 (UserConfigScreen.h)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#ifdef KRKRZ_USERCONF

#include "UserConfigScreen.h"
#include "CharacterSet.h"
#include "PocketScreenParts.h"

#include <algorithm>

namespace {

struct Texts {
	const char *title, *file, *save, *cancel, *resetAll, *reset, *def, *changed, *saveFailed, *badValue, *noPath,
		*confirm, *discard, *back, *empty, *emptyValue;
};
// changed の %d は変えた項目の数
const Texts kJa = { "吉里吉里Z エンジン設定", "保存先: ", "保存して閉じる", "保存しないで閉じる", "すべて初期値に戻す", "初期値に戻す",
	"初期値: ", "変更した項目: %d", "保存できませんでした: ", "値が正しくありません: ", "保存先が決まりません",
	"変更を保存せずに閉じますか?", "閉じる", "戻る", "設定できる項目がありません", "(空)" };
const Texts kEn = { "Kirikiri Z Settings", "Saved to: ", "Save and close", "Close without saving", "Reset all to defaults", "Reset to default",
	"Default: ", "%d changed", "Could not save: ", "Invalid value: ", "The settings file location is unknown",
	"Close without saving your changes?", "Close", "Back", "There are no settings to change", "(empty)" };
const Texts kChs = { "吉里吉里Z 引擎设置", "保存位置：", "保存并关闭", "不保存直接关闭", "全部恢复默认", "恢复默认",
	"默认值：", "已更改 %d 项", "无法保存：", "值不正确：", "无法确定保存位置",
	"要放弃更改并关闭吗？", "关闭", "返回", "没有可设置的项目", "(空)" };
const Texts kCht = { "吉里吉里Z 引擎設定", "儲存位置：", "儲存並關閉", "不儲存直接關閉", "全部恢復預設", "恢復預設",
	"預設值：", "已變更 %d 項", "無法儲存：", "值不正確：", "無法決定儲存位置",
	"要放棄變更並關閉嗎？", "關閉", "返回", "沒有可設定的項目", "(空)" };

const Texts& T(const std::string& lang)
{
	return lang == "en" ? kEn : lang == "chs" ? kChs : lang == "cht" ? kCht : kJa;
}

} // anonymous

//---------------------------------------------------------------------------
tTVPUserConfigScreen::tTVPUserConfigScreen()
{
	for (const auto& c : model_.Categories())
		for (const auto& it : c.items) { items_.push_back(&it); values_[it.name] = it.current; }
	detail_ = ChosenIndex();
	if (items_.empty()) { zone_ = Zone::Bottom; bottom_ = 1; }
}

std::string tTVPUserConfigScreen::Title() const { return T(model_.Language()).title; }

int tTVPUserConfigScreen::DetailCount() const
{
	const auto* it = Current();
	return !it ? 0 : it->isSelect ? (int)it->values.size() + 1 : 2;
}

int tTVPUserConfigScreen::ChosenIndex() const
{
	const auto* it = Current();
	if (it) for (size_t i = 0; i < it->values.size(); i++) if (it->values[i].value == values_.at(it->name)) return (int)i;
	return 0;
}

int tTVPUserConfigScreen::ChangedCount() const
{
	return (int)std::count_if(items_.begin(), items_.end(), [this](const tTVPUserConfigModel::Item* it) { return values_.at(it->name) != it->current; });
}

bool tTVPUserConfigScreen::WantsText() const
{
	const auto* it = Current();
	return zone_ == Zone::Detail && it && !it->isSelect && detail_ == 0;
}

std::string tTVPUserConfigScreen::ValueLabel(const tTVPUserConfigModel::Item& it, const std::string& value) const
{
	for (const auto& c : it.values) if (c.value == value) return c.desc.empty() ? c.value : c.desc;
	return value.empty() ? T(model_.Language()).emptyValue : value;
}

//---------------------------------------------------------------------------
// 配置
//---------------------------------------------------------------------------
void tTVPUserConfigScreen::Layout(int W, int H, float scale, bool dark, iTVPPocketTextMeasure& m, tTVPPocketFrame& out)
{
	const Texts& t = T(model_.Language());
	const tTVPPocketPainter paint(m, dark, scale);
	const tTVPPocketPalette& p = paint.p;
	auto S = [scale](float v) { return (int)(v * scale + 0.5f); };
	const int pad = S(16), radius = paint.radius, ring = paint.ring, hair = paint.hair, lh = paint.lh, lhS = paint.lhS;
	hits_.clear();
	out.bg = p.page;

	auto rect = [&](tTVPPocketGroup& g, int x, int y, int w, int h, const char* bg, int r = 0, const char* bc = nullptr, int bw = 0) {
		paint.Rect(g, x, y, w, h, bg, r, bc, bw);
	};
	auto label = [&](tTVPPocketGroup& g, int x, int y, int w, const std::string& s, const char* color,
			int size = TVP_POCKET_TEXT_NORMAL, bool bold = false) { paint.Label(g, x, y, w, s, color, size, bold); };
	auto hovered = [this](int x, int y, int w, int h, const Rect& clip) {
		return !showFocus_ && clip.Has(px_, py_) && Rect{ x, y, w, h }.Has(px_, py_);
	};
	auto hit = [this](Zone z, int index, int x, int y, int w, int h, const Rect& clip) {
		int y0 = std::max(y, clip.y), y1 = std::min(y + h, clip.y + clip.h);
		if (y1 > y0) hits_.push_back({ z, index, x, y0, w, y1 - y0 });
	};
	auto button = [&](tTVPPocketGroup& g, Zone z, int index, int x, int y, int w, int h, const std::string& s, bool primary, bool focus, const Rect& clip) {
		bool over = hovered(g.x + x, g.y + y, w, h, clip) && (zone_ != Zone::Confirm || z == Zone::Confirm);
		paint.Button(g, x, y, w, h, s, primary, focus, over);
		hit(z, index, g.x + x, g.y + y, w, h, clip);
	};
	auto buttonWidth = [&](const std::string& s) { return paint.ButtonWidth(s); };
	auto focused = [&](Zone z, int index, int at) { return showFocus_ && zone_ == z && index == at; };
	auto scrollBar = [&](const Rect& r, const Scroll& s) { paint.ScrollBar(out, r, s); };

	// ---- 上下の帯
	const Rect all{ 0, 0, W, H };
	const int bh = S(34), headH = S(44);
	const int wSave = buttonWidth(t.save), wCancel = buttonWidth(t.cancel), wReset = buttonWidth(t.resetAll);
	const bool narrow = wSave + wCancel + wReset + pad * 2 + S(16) > W;   // ボタンが 1 段に収まらない
	const int footH = lhS + (narrow ? bh * 2 + S(36) : bh + S(28));
	{
		tTVPPocketGroup g;
		g.w = W; g.h = headH;
		label(g, pad, (headH - m.LineHeight(TVP_POCKET_TEXT_LARGE)) / 2, W - pad * 2, t.title, p.fg, TVP_POCKET_TEXT_LARGE, true);
		out.groups.push_back(std::move(g));
	}
	{
		tTVPPocketGroup g;
		g.y = H - footH; g.w = W; g.h = footH;
		int changed = ChangedCount();
		std::string count;
		if (changed) { char tmp[96]; snprintf(tmp, sizeof(tmp), t.changed, changed); count = tmp; }
		int cw = count.empty() ? 0 : m.Width(count, TVP_POCKET_TEXT_SMALL, true);
		if (!error_.empty()) label(g, pad, S(8), W - pad * 2, error_, p.bad, TVP_POCKET_TEXT_SMALL, true);
		else {
			label(g, W - pad - cw, S(8), cw, count, p.accent, TVP_POCKET_TEXT_SMALL, true);
			if (!model_.FilePath().empty()) label(g, pad, S(8), W - pad * 2 - cw - S(12), t.file + model_.FilePath(), p.muted, TVP_POCKET_TEXT_SMALL);
		}
		int y = footH - S(10) - bh, x = W - pad - wSave;
		button(g, Zone::Bottom, 2, x, y, wSave, bh, t.save, true, focused(Zone::Bottom, 2, bottom_), all);
		x -= wCancel + S(10);
		button(g, Zone::Bottom, 1, x, y, wCancel, bh, t.cancel, false, focused(Zone::Bottom, 1, bottom_), all);
		button(g, Zone::Bottom, 0, pad, narrow ? y - bh - S(8) : y, wReset, bh, t.resetAll, false, focused(Zone::Bottom, 0, bottom_), all);
		out.groups.push_back(std::move(g));
	}

	// ---- 左: 一覧
	const int bodyY = headH, bodyH = std::max(1, H - headH - footH);
	const int listW = std::min(std::max((int)(W * 0.42f), S(240)), std::max(1, W - S(220)));
	listRect_ = { pad / 2, bodyY, listW - pad / 2, bodyH };
	detailRect_ = { listW + pad / 2, bodyY, std::max(1, W - listW - pad), bodyH };
	const int rowH = lh + S(12), catH = lhS + S(16);
	page_ = std::max(rowH, bodyH - rowH);
	line_ = S(40);
	{
		int total = S(4);
		int focusTop = 0, index = 0;
		for (const auto& c : model_.Categories()) {
			if (index == selected_) focusTop = total;   // カテゴリの先頭なら見出しも見せる
			total += catH;
			for (size_t i = 0; i < c.items.size(); i++, index++, total += rowH)
				if (index == selected_ && i > 0) focusTop = total;
		}
		total += S(4);
		int focusH = rowH + (selected_ == 0 ? catH + S(4) : 0);
		if (selected_ == 0) focusTop = 0;
		list_.max = std::max(0, total - bodyH);
		if (reveal_) {
			if (focusTop < list_.pos) list_.pos = focusTop;
			else if (focusTop + focusH + catH > list_.pos + bodyH) list_.pos = focusTop + focusH + catH - bodyH;
		}
		list_.Move(0);

		tTVPPocketGroup back;
		back.x = listRect_.x; back.y = listRect_.y; back.w = listRect_.w; back.h = listRect_.h;
		rect(back, 0, 0, back.w, back.h, p.panel, radius, p.line, hair);
		out.groups.push_back(back);
		tTVPPocketGroup g = back;
		g.items.clear();
		g.x += hair; g.y += hair; g.w -= hair * 2; g.h -= hair * 2;
		int y = S(4) - list_.pos, w = g.w - (list_.max ? S(10) : 0);
		index = 0;
		auto visible = [&](int top, int h) { return top + h > 0 && top < g.h; };
		for (const auto& c : model_.Categories()) {
			if (visible(y, catH)) label(g, S(10), y + catH - lhS - S(4), w - S(20), c.name, p.muted, TVP_POCKET_TEXT_SMALL, true);
			y += catH;
			for (const auto& it : c.items) {
				if (visible(y, rowH)) {
					bool sel = index == selected_;
					const std::string& value = values_.at(it.name);
					if (sel) rect(g, S(4), y, w - S(8), rowH, p.select, radius);
					else if (zone_ != Zone::Confirm && hovered(g.x + S(4), g.y + y, w - S(8), rowH, listRect_)) rect(g, S(4), y, w - S(8), rowH, p.hover, radius);
					if (sel && showFocus_ && zone_ == Zone::List) rect(g, S(4), y, w - S(8), rowH, "", radius, p.accent, ring);
					std::string v = ValueLabel(it, value);
					int inner = w - S(28);
					bool strong = value != it.def;
					// 名前を先に置き、残りを値に使う (値にも 3 割は残す)
					int cw = std::min(m.Width(it.caption.empty() ? it.name : it.caption, TVP_POCKET_TEXT_NORMAL, false), inner * 7 / 10);
					int vw = std::min(m.Width(v, TVP_POCKET_TEXT_NORMAL, strong), inner - cw - S(10));
					label(g, S(14), y + (rowH - lh) / 2, cw, it.caption.empty() ? it.name : it.caption, p.fg);
					label(g, S(14) + inner - vw, y + (rowH - lh) / 2, vw, v, strong ? p.accent : p.muted, TVP_POCKET_TEXT_NORMAL, strong);
					hit(Zone::List, index, g.x + S(4), g.y + y, w - S(8), rowH, listRect_);
				}
				y += rowH;
				index++;
			}
		}
		if (items_.empty()) label(g, S(14), S(14), g.w - S(28), t.empty, p.muted);
		out.groups.push_back(std::move(g));
		scrollBar(listRect_, list_);
	}

	// ---- 右: 説明と選択肢
	if (const auto* it = Current()) {
		tTVPPocketGroup back;
		back.x = detailRect_.x; back.y = detailRect_.y; back.w = detailRect_.w; back.h = detailRect_.h;
		rect(back, 0, 0, back.w, back.h, p.panel, radius, p.line, hair);
		out.groups.push_back(back);
		tTVPPocketGroup g = back;
		g.items.clear();
		g.x += hair; g.y += hair; g.w -= hair * 2; g.h -= hair * 2;
		const int x0 = pad, w = g.w - pad * 2;
		const std::string& value = values_.at(it->name);

		// 1 回目で高さと焦点の位置を求め、送る量を決めてから 2 回目で置く
		std::vector<std::string> head = m.Wrap(it->caption.empty() ? it->name : it->caption, TVP_POCKET_TEXT_LARGE, true, w);
		std::vector<std::string> desc = m.Wrap(it->description, TVP_POCKET_TEXT_NORMAL, false, w);
		const int lhL = m.LineHeight(TVP_POCKET_TEXT_LARGE), descH = lh + S(3), choiceH = lh + S(12), fieldH = lh + S(14);
		int focusTop = 0, focusH = 0, total = 0;
		for (int pass = 0; pass < 2; pass++) {
			const bool draw = pass == 1;
			int y = pad - (draw ? detailScroll_.pos : 0);
			auto shown = [&](int h) { return draw && y + h > 0 && y < g.h; };
			auto mark = [&](int index, int h) { if (!draw && index == detail_) { focusTop = y; focusH = h; } };
			for (const auto& s : head) { if (shown(lhL)) label(g, x0, y, w, s, p.fg, TVP_POCKET_TEXT_LARGE, true); y += lhL; }
			if (shown(lhS)) label(g, x0, y + S(2), w, "-" + it->name, p.muted, TVP_POCKET_TEXT_SMALL);
			y += lhS + S(14);
			int count = it->isSelect ? (int)it->values.size() : 1;
			if (it->isSelect) {
				for (int i = 0; i < count; i++) {
					const auto& c = it->values[i];
					mark(i, choiceH);
					if (shown(choiceH)) {
						bool on = c.value == value, foc = focused(Zone::Detail, i, detail_);
						if (zone_ != Zone::Confirm && hovered(g.x + x0 - S(6), g.y + y, w + S(12), choiceH, detailRect_)) rect(g, x0 - S(6), y, w + S(12), choiceH, p.hover, radius);
						if (foc) rect(g, x0 - S(6), y, w + S(12), choiceH, p.select, radius, p.accent, ring);
						int d = S(16), cy = y + (choiceH - d) / 2;
						rect(g, x0, cy, d, d, on ? p.accent : p.panel, d / 2, on ? p.accent : p.muted, hair);
						if (on) rect(g, x0 + (d - S(6)) / 2, cy + (d - S(6)) / 2, S(6), S(6), p.onAccent, S(3));
						label(g, x0 + S(24), y + (choiceH - lh) / 2, w - S(24), c.desc.empty() ? c.value : c.desc, p.fg);
						hit(Zone::Detail, i, g.x + x0 - S(6), g.y + y, w + S(12), choiceH, detailRect_);
					}
					y += choiceH;
				}
			} else {
				mark(0, fieldH);
				if (shown(fieldH)) {
					bool foc = zone_ == Zone::Detail && detail_ == 0;
					rect(g, x0, y, w, fieldH, p.panel, radius, foc ? p.accent : p.line, foc ? ring : hair);
					// 後ろに足していく欄なので、入りきらなければ末尾を見せる
					std::string s = value;
					int room = w - S(20);
					while (!s.empty() && m.Width(s, TVP_POCKET_TEXT_NORMAL, false) > room) {
						size_t next = 1;
						while (next < s.size() && ((unsigned char)s[next] & 0xc0) == 0x80) next++;
						s.erase(0, next);
					}
					label(g, x0 + S(8), y + (fieldH - lh) / 2, room, s, p.fg);
					if (foc) rect(g, x0 + S(8) + (s.empty() ? 0 : m.Width(s, TVP_POCKET_TEXT_NORMAL, false)), y + S(7), hair, lh, p.fg);
					hit(Zone::Detail, 0, g.x + x0, g.y + y, w, fieldH, detailRect_);
				}
				y += fieldH;
			}
			y += S(10);
			mark(count, bh + S(8));
			{
				int rw = std::min(buttonWidth(t.reset), w);
				if (shown(bh + S(8))) {
					button(g, Zone::Detail, count, x0, y, rw, bh, t.reset, false, focused(Zone::Detail, count, detail_), detailRect_);
					label(g, x0 + rw + S(12), y + (bh - lhS) / 2, w - rw - S(12), t.def + ValueLabel(*it, it->def), p.muted, TVP_POCKET_TEXT_SMALL);
				}
				y += bh + S(16);
			}
			for (const auto& s : desc) { if (shown(descH)) label(g, x0, y, w, s, p.fg); y += descH; }
			if (!draw) {
				total = y + pad;
				detailScroll_.max = std::max(0, total - g.h);
				if (reveal_ && zone_ == Zone::Detail) {
					if (detail_ == 0) detailScroll_.pos = 0;
					else if (focusTop - S(8) < detailScroll_.pos) detailScroll_.pos = focusTop - S(8);
					else if (focusTop + focusH + S(8) > detailScroll_.pos + g.h) detailScroll_.pos = focusTop + focusH + S(8) - g.h;
				}
				detailScroll_.Move(0);
			}
		}
		out.groups.push_back(std::move(g));
		scrollBar(detailRect_, detailScroll_);
	}
	reveal_ = false;

	// ---- 確認
	if (zone_ == Zone::Confirm) {
		hits_.clear();   // 後ろのものは押せない
		int wa = buttonWidth(t.discard), wb = buttonWidth(t.back);
		int w = std::min(W - pad * 2, std::max(m.Width(t.confirm, TVP_POCKET_TEXT_NORMAL, false) + pad * 3, wa + wb + S(10) + pad * 2));
		std::vector<std::string> lines = m.Wrap(t.confirm, TVP_POCKET_TEXT_NORMAL, false, w - pad * 2);
		int h = pad * 3 + lh * (int)lines.size() + bh;
		tTVPPocketGroup g;
		g.x = (W - w) / 2; g.y = (H - h) / 2; g.w = w; g.h = h;
		rect(g, 0, 0, w, h, p.panel, S(10), p.accent, ring);
		int y = pad;
		for (const auto& s : lines) { label(g, pad, y, w - pad * 2, s, p.fg); y += lh; }
		int x = w - pad - wb;
		button(g, Zone::Confirm, 1, x, h - pad - bh, wb, bh, t.back, true, focused(Zone::Confirm, 1, confirm_), all);
		button(g, Zone::Confirm, 0, x - S(10) - wa, h - pad - bh, wa, bh, t.discard, false, focused(Zone::Confirm, 0, confirm_), all);
		out.groups.push_back(std::move(g));
	}
}

//---------------------------------------------------------------------------
// 操作
//---------------------------------------------------------------------------
void tTVPUserConfigScreen::Select(int index)
{
	if (items_.empty()) return;
	index = std::max(0, std::min((int)items_.size() - 1, index));
	if (index != selected_) { selected_ = index; detailScroll_.pos = 0; detail_ = ChosenIndex(); }
	reveal_ = true;
}

void tTVPUserConfigScreen::RequestClose()
{
	if (zone_ == Zone::Confirm) return;
	if (!ChangedCount()) { done_ = true; return; }
	zone_ = Zone::Confirm;
	confirm_ = 1;
}

void tTVPUserConfigScreen::SaveAndClose()
{
	const Texts& t = T(model_.Language());
	std::string bad;
	switch (model_.Save(values_, nullptr, &bad)) {
	case tTVPUserConfigModel::SaveResult::Ok: done_ = true; break;
	case tTVPUserConfigModel::SaveResult::NoPath: error_ = t.noPath; break;
	case tTVPUserConfigModel::SaveResult::InvalidValue: error_ = t.badValue + bad; break;
	case tTVPUserConfigModel::SaveResult::WriteFailed: error_ = t.saveFailed + model_.FilePath(); break;
	}
}

void tTVPUserConfigScreen::Activate(Zone zone, int index)
{
	switch (zone) {
	case Zone::List:
		Select(index);
		break;
	case Zone::Detail: {
		const auto* it = Current();
		if (!it) return;
		detail_ = index;
		if (index == DetailCount() - 1) values_[it->name] = it->def;
		else if (it->isSelect) values_[it->name] = it->values[index].value;
		break;
	}
	case Zone::Bottom:
		bottom_ = index;
		if (index == 0) { for (const auto* it : items_) values_[it->name] = it->def; }
		else if (index == 1) RequestClose();
		else SaveAndClose();
		break;
	case Zone::Confirm:
		if (index == 0) done_ = true;
		else { zone_ = items_.empty() ? Zone::Bottom : Zone::List; reveal_ = true; }
		break;
	}
}

void tTVPUserConfigScreen::OnKey(tTVPPocketKey key)
{
	if (key == tTVPPocketKey::Erase) {
		if (WantsText()) { std::string& v = values_[Current()->name]; v.erase(TVPPocketLastCharStart(v)); reveal_ = true; }
		return;
	}
	showFocus_ = true;
	reveal_ = true;
	if (zone_ == Zone::Confirm) {
		if (key == tTVPPocketKey::Left || key == tTVPPocketKey::Right || key == tTVPPocketKey::Next || key == tTVPPocketKey::Prev) confirm_ ^= 1;
		else if (key == tTVPPocketKey::Ok) Activate(Zone::Confirm, confirm_);
		else if (key == tTVPPocketKey::Back) Activate(Zone::Confirm, 1);
		return;
	}
	const int dir = key == tTVPPocketKey::Down || key == tTVPPocketKey::PageDown ? 1 : -1;
	if (key == tTVPPocketKey::Next || key == tTVPPocketKey::Prev) {
		if (items_.empty()) return;
		int z = ((int)zone_ + (key == tTVPPocketKey::Next ? 1 : 2)) % 3;
		zone_ = (Zone)z;
		if (zone_ == Zone::Detail) detail_ = ChosenIndex();
		return;
	}
	switch (zone_) {
	case Zone::List:
		switch (key) {
		case tTVPPocketKey::Up: case tTVPPocketKey::Down:
			if (dir > 0 && selected_ == (int)items_.size() - 1) { zone_ = Zone::Bottom; bottom_ = 2; }
			else Select(selected_ + dir);
			break;
		case tTVPPocketKey::PageUp: case tTVPPocketKey::PageDown: {   // カテゴリごとに送る
			int at = 0, prev = 0, next = (int)items_.size() - 1;
			for (const auto& c : model_.Categories()) {
				if (at < selected_) prev = at;
				else if (at > selected_) { next = at; break; }
				at += (int)c.items.size();
			}
			Select(dir > 0 ? next : prev);
			break;
		}
		case tTVPPocketKey::Home: Select(0); break;
		case tTVPPocketKey::End: Select((int)items_.size() - 1); break;
		case tTVPPocketKey::Right: case tTVPPocketKey::Ok: zone_ = Zone::Detail; detail_ = ChosenIndex(); break;
		case tTVPPocketKey::Back: RequestClose(); break;
		default: break;
		}
		break;
	case Zone::Detail:
		switch (key) {
		case tTVPPocketKey::Up:
			if (detail_ > 0) detail_--;
			else { detailScroll_.Move(-line_); reveal_ = false; }
			break;
		case tTVPPocketKey::Down:
			if (detail_ < DetailCount() - 1) detail_++;
			else if (detailScroll_.Move(line_)) reveal_ = false;   // 選択肢の下の説明を読み終わるまで送る
			else { zone_ = Zone::Bottom; bottom_ = 2; }
			break;
		case tTVPPocketKey::PageUp: case tTVPPocketKey::PageDown: detailScroll_.Move(dir * page_); reveal_ = false; break;
		case tTVPPocketKey::Home: detail_ = 0; break;
		case tTVPPocketKey::End: detail_ = DetailCount() - 1; break;
		case tTVPPocketKey::Left: case tTVPPocketKey::Back: zone_ = Zone::List; break;
		case tTVPPocketKey::Ok: Activate(Zone::Detail, detail_); break;
		default: break;
		}
		break;
	case Zone::Bottom:
		switch (key) {
		case tTVPPocketKey::Left: bottom_ = std::max(0, bottom_ - 1); break;
		case tTVPPocketKey::Right: bottom_ = std::min(2, bottom_ + 1); break;
		case tTVPPocketKey::Up: case tTVPPocketKey::Back:
			if (!items_.empty()) zone_ = Zone::List;
			else if (key == tTVPPocketKey::Back) RequestClose();
			break;
		case tTVPPocketKey::Ok: Activate(Zone::Bottom, bottom_); break;
		default: break;
		}
		break;
	default: break;
	}
}

const tTVPUserConfigScreen::Hit* tTVPUserConfigScreen::HitAt(int x, int y) const
{
	for (auto i = hits_.rbegin(); i != hits_.rend(); ++i)
		if (Rect{ i->x, i->y, i->w, i->h }.Has(x, y)) return &*i;
	return nullptr;
}

void tTVPUserConfigScreen::OnPointer(int x, int y, bool down)
{
	if (x != px_ || y != py_ || down != down_) showFocus_ = false;
	px_ = x; py_ = y;
	if (down && !down_) {
		const Hit* h = HitAt(x, y);
		pressed_ = h != nullptr;
		if (h) press_ = *h;
	} else if (!down && down_) {
		// 押した所と同じものの上で離したときだけ
		const Hit* h = HitAt(x, y);
		if (pressed_ && h && h->zone == press_.zone && h->index == press_.index) {
			Hit target = *h;
			if (target.zone != Zone::Confirm) zone_ = target.zone;
			Activate(target.zone, target.index);
		}
		pressed_ = false;
	}
	down_ = down;
}

void tTVPUserConfigScreen::OnScroll(int x, int y, int dy)
{
	if (zone_ == Zone::Confirm) return;
	pressed_ = false;   // 指で送ったときは、離しても押したことにしない
	if (listRect_.Has(x, y)) list_.Move(dy);
	else if (detailRect_.Has(x, y)) detailScroll_.Move(dy);
}

void tTVPUserConfigScreen::OnText(const std::string& utf8)
{
	if (!WantsText()) return;
	const auto* it = Current();
	std::string next = values_[it->name] + utf8;
	tjs_string w;
	TVPUtf8ToUtf16(w, next);
	if (it->length > 0 && (tjs_int)w.size() > it->length) return;
	values_[it->name] = next;
}

#endif // KRKRZ_USERCONF
