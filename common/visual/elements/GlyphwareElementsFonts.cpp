//---------------------------------------------------------------------------
// Elements のフォント登録・文字の配置・文字の寸法を glyphware で直接行う
//
// これまでは ThorVG の «gw» ブリッジ (GlyphwareTvgBridge.cpp) 越しに glyphware を
// 呼んでいた:
//   - フォント登録 / 配置 (elements の glyph_layout_gw.cpp) … ブリッジの関数表
//   - 文字の寸法 (text_backend_tvg の measure_text / measure_font) … tvg::Text
//   - 埋め込みのファミリ名 … tvg::Text::info
// ここでは同じ数字を glyphware から直接出す。elements の差し替え口
// (set_font_backend / set_glyph_layout_backend、text_backend の measure_*) に
// 載せるので、elements 側の ThorVG 対応はそのまま残る。
//
// 数字はブリッジ経由と一致させる (配置が変わらないように):
//   - face のピクセルサイズを unitsPerEm に固定してフォント単位で取り、size / upem 倍
//   - ascent / descent / 行の高さ / 送り幅はフォント単位で四捨五入 (ブリッジと同じ)
//   - 寸法の代替フォントは «登録順で最初に字を持つもの» (ThorVG の gw ローダと同じ)
//
// 描き方の全体は doc/ElementsVectorRendering.md §1。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#if defined(KRKRZ_USE_GLYPHWARE)
#include "GlyphwareElementsFonts.h"
#include "GlyphwareHost.h"            // TVPGlyphwareFaceForToken
#include "glyphware/Face.h"
#include "glyphware/Shaper.h"
#include <elements/support/canvas.hpp>
#include <elements/support/glyph_utils.hpp>
#include <elements/support/text_utils.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

namespace ce = cycfi::elements;

//---------------------------------------------------------------------------
// 登録したフォントの表 (鍵 = ファイルの鍵 / メモリ上のフォントの鍵)
//---------------------------------------------------------------------------
struct tTVPGwFontEntry
{
	std::shared_ptr<glyphware::Face> Face;
	int Upem = 1000;
	float Ascent = 0;    // フォント単位、正
	float Descent = 0;   // フォント単位、正
	float Height = 0;    // フォント単位 (ascent + descent + lineGap)
	bool Variable = false;
	std::string Family;  // 埋め込みのファミリ名 (typographic 優先)
};

class tTVPGwFontTable
{
public:
	static tTVPGwFontTable& Get() { static tTVPGwFontTable t; return t; }

	tTVPGwFontEntry* Find(const std::string& key)
	{
		std::lock_guard<std::mutex> lock(Mutex);
		auto it = Map.find(key);
		return it != Map.end() ? it->second.get() : nullptr;
	}

	// 鍵 (フォント名 / storage パス / 可変軸の付いた鍵) で開いて登録する
	tTVPGwFontEntry* OpenByKey(const std::string& key)
	{
		if (key.empty()) return nullptr;
		if (auto* e = Find(key)) return e;
		auto face = TVPGlyphwareFaceForToken(key);
		return Add(key, std::move(face));
	}

	// メモリ上のフォント (写しを持つ)
	tTVPGwFontEntry* OpenBuffer(const std::string& key, const std::uint8_t* data, std::size_t size)
	{
		if (key.empty() || !data || !size) return nullptr;
		if (auto* e = Find(key)) return e;
		auto blob = std::make_shared<glyphware::OwnedFontBlob>(data, size);
		return Add(key, glyphware::Face::open(blob, "@elements", 0));
	}

	// 登録順 (寸法の代替フォントの順番)
	std::vector<tTVPGwFontEntry*> Ordered()
	{
		std::lock_guard<std::mutex> lock(Mutex);
		return Order;
	}

private:
	tTVPGwFontEntry* Add(const std::string& key, std::shared_ptr<glyphware::Face> face)
	{
		if (!face) return nullptr;
		auto e = std::make_unique<tTVPGwFontEntry>();
		e->Face = std::move(face);
		int upem = int(e->Face->lineMetrics().unitsPerEm);
		if (upem <= 0) upem = 1000;
		e->Upem = upem;
		e->Face->setPixelSize(upem);
		const glyphware::LineMetrics lm = e->Face->lineMetrics();
		e->Ascent = std::fabs(float(std::lround(lm.ascent)));
		e->Descent = std::fabs(float(-std::lround(lm.descent)));
		e->Height = float(std::lround(lm.ascent + lm.descent + lm.lineGap));
		const glyphware::FontDescriptor& d = e->Face->descriptor();
		e->Variable = !d.axes.empty();
		e->Family = !d.typographicFamily.empty() ? d.typographicFamily : d.family;
		std::lock_guard<std::mutex> lock(Mutex);
		auto& slot = Map[key];
		if (slot) return slot.get();   // 先に別の呼び出しが登録した
		slot = std::move(e);
		Order.push_back(slot.get());
		return slot.get();
	}

	std::mutex Mutex;
	std::map<std::string, std::unique_ptr<tTVPGwFontEntry>> Map;
	std::vector<tTVPGwFontEntry*> Order;
};

// 共有の face は本体側 (drawText など) が大きさを変えることがあるので、
// フォント単位で取る前提 (ピクセルサイズ = upem) を毎回張り直す
inline void UnitsSize(tTVPGwFontEntry* e) { e->Face->setPixelSize(e->Upem); }

float AdvanceUnits(tTVPGwFontEntry* e, std::uint32_t gid)
{
	UnitsSize(e);
	glyphware::GlyphMetrics m;
	if (!e->Face->glyphMetrics(gid, m)) return 0.0f;
	return float(std::lround(m.advanceX));
}

// glyphware::isDefaultIgnorable と同じ規則 (ThorVG の gw ローダと揃える)
bool IsDefaultIgnorable(std::uint32_t cp)
{
	if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F)) return true;
	if (cp == 0x00AD || cp == 0x034F || cp == 0x061C) return true;
	if (cp >= 0x115F && cp <= 0x1160) return true;
	if (cp >= 0x17B4 && cp <= 0x17B5) return true;
	if (cp >= 0x180B && cp <= 0x180F) return true;
	if (cp >= 0x200B && cp <= 0x200F) return true;
	if (cp >= 0x2028 && cp <= 0x202E) return true;
	if (cp >= 0x2060 && cp <= 0x206F) return true;
	if (cp == 0x3164 || cp == 0xFEFF || cp == 0xFFA0) return true;
	if (cp >= 0xFE00 && cp <= 0xFE0F) return true;
	if (cp >= 0xFFF0 && cp <= 0xFFF8) return true;
	if (cp >= 0x1BCA0 && cp <= 0x1BCA3) return true;
	if (cp >= 0x1D173 && cp <= 0x1D17A) return true;
	if (cp >= 0xE0000 && cp <= 0xE0FFF) return true;
	return false;
}

// 登録順で primary 以外の最初に字を持つもの
tTVPGwFontEntry* FallbackFor(std::uint32_t cp, tTVPGwFontEntry* primary)
{
	for (auto* e : tTVPGwFontTable::Get().Ordered()) {
		if (e == primary) continue;
		if (e->Face->glyphIndex(char32_t(cp)) != 0) return e;
	}
	return nullptr;
}

//---------------------------------------------------------------------------
// フォント登録 (elements の font_backend)
//---------------------------------------------------------------------------
class tTVPGwFontBackend : public ce::font_backend
{
public:
	void initialize() override {}
	void register_font(std::string const& key) override { tTVPGwFontTable::Get().OpenByKey(key); }
	void register_font_buffer(std::string const& key, std::uint8_t const* data, std::size_t size) override
	{
		tTVPGwFontTable::Get().OpenBuffer(key, data, size);
	}
	bool is_variable(std::string const& key) override
	{
		auto* e = tTVPGwFontTable::Get().Find(key);
		return e && e->Variable;
	}
	std::string family_name(std::string const& key) override
	{
		auto* e = tTVPGwFontTable::Get().Find(key);
		return e ? e->Family : std::string();
	}
};

//---------------------------------------------------------------------------
// 文字の配置 (elements の glyph_layout_backend)。glyph_layout_gw.cpp と同じ手順
//---------------------------------------------------------------------------
class tTVPGwGlyphLayoutBackend : public ce::glyph_layout_backend
{
public:
	void layout(char const* first, char const* last, ce::font const& f, float size,
		float x_offset, std::vector<ce::char_pos>& positions, metrics& out) override
	{
		auto& table = tTVPGwFontTable::Get();
		tTVPGwFontEntry* face = f.file().empty() ? nullptr : table.Find(f.file());
		if (!face) { out = { 0, 0, 0 }; return; }

		// 行の寸法は primary の face から (描く側の行の寸法と同じ)
		const float us = size / float(face->Upem);
		out.ascent = face->Ascent * us;
		out.descent = face->Descent * us;
		out.leading = face->Height * us - (out.ascent + out.descent);
		if (out.leading < 0) out.leading = 0;
		if (first == last) return;

		// 代替フォント (families の順)。primary に字が無い文字は字を持つ最初の face で整形する
		std::vector<tTVPGwFontEntry*> faces{ face };
		for (auto const& fb : f.fallback_files())
			if (auto* e = table.OpenByKey(fb)) faces.push_back(e);

		std::vector<int> byteCounts;
		std::vector<std::uint32_t> cps;
		{
			unsigned state = 0, cp = 0;
			int bc = 0;
			for (auto p = first; p != last; ++p) {
				++bc;
				if (!ce::decode_utf8(state, cp, std::uint8_t(*p))) {
					byteCounts.push_back(bc);
					cps.push_back(cp);
					bc = 0;
				}
			}
		}
		const int n = int(byteCounts.size());
		positions.resize(n);
		for (int i = 0; i < n; ++i) {
			positions[i].x = 0;
			positions[i].advance = 0;
			positions[i].num_bytes = byteCounts[i];
		}

		// 文字ごとに face を選ぶ (今の face が字を持つ間は続ける)
		std::vector<int> faceOf(n, 0);
		if (faces.size() > 1) {
			int cur = 0;
			for (int i = 0; i < n; ++i) {
				int chosen = -1;
				if (faces[cur]->Face->glyphIndex(char32_t(cps[i])) != 0) chosen = cur;
				else {
					for (int fi = 0; fi < int(faces.size()); ++fi) {
						if (fi == cur) continue;
						if (faces[fi]->Face->glyphIndex(char32_t(cps[i])) != 0) { chosen = fi; break; }
					}
				}
				if (chosen < 0) chosen = 0;   // どこにも無い: primary が .notdef を描く
				faceOf[i] = cur = chosen;
			}
		}

		float cursor = x_offset;
		int runBegin = 0, byteBase = 0;
		glyphware::ShapeOptions opts;
		opts.guessSegmentProperties = true;   // ブリッジ経由と同じ
		while (runBegin < n) {
			int runEnd = runBegin + 1;
			while (runEnd < n && faceOf[runEnd] == faceOf[runBegin]) ++runEnd;
			tTVPGwFontEntry* rf = faces[faceOf[runBegin]];
			const float runScale = size / float(rf->Upem);
			int runBytes = 0;
			for (int i = runBegin; i < runEnd; ++i) runBytes += byteCounts[i];

			UnitsSize(rf);
			Shaped_.clear();
			glyphware::shapeRun(*rf->Face, std::string_view(first + byteBase, std::size_t(runBytes)), opts, Shaped_);

			std::vector<int> byteToCp(std::size_t(runBytes), -1);
			for (int ci = runBegin, off = 0; ci < runEnd; ++ci) {
				if (off < runBytes) byteToCp[std::size_t(off)] = ci;
				off += byteCounts[ci];
			}
			const std::size_t count = Shaped_.size();
			for (std::size_t gi = 0; gi < count; ++gi) {
				const float adv = Shaped_[gi].xAdvance * runScale;
				const int cluster = int(Shaped_[gi].cluster);
				int ci = (cluster >= 0 && cluster < runBytes) ? byteToCp[std::size_t(cluster)] : -1;
				if (ci >= 0 && ci < n) {
					int nextCi = runEnd;
					if (gi + 1 < count) {
						const int nc = int(Shaped_[gi + 1].cluster);
						if (nc >= 0 && nc < runBytes) {
							const int nci = byteToCp[std::size_t(nc)];
							if (nci > ci) nextCi = nci;
						}
					}
					const int span = nextCi - ci;
					const float per = adv / float(std::max(1, span));
					for (int k = 0; k < span && ci + k < n; ++k) {
						positions[ci + k].x = cursor + k * per;
						positions[ci + k].advance = per;
					}
				}
				cursor += adv;
			}
			byteBase += runBytes;
			runBegin = runEnd;
		}
	}

private:
	std::vector<glyphware::ShapedGlyph> Shaped_;
};

// 寸法を測る primary の face (canvas の状態のフォント)。ThorVG 経路が measure の
// たびに Text::load(font_file) で読み込んでいたのと同じく、未登録なら登録する
tTVPGwFontEntry* PrimaryFor(const ce::canvas::canvas_state& st)
{
	if (st.font_file.empty()) return nullptr;   // ファミリ名だけの指定は ThorVG 経路に任せる
	return tTVPGwFontTable::Get().OpenByKey(st.font_file);
}

struct tTVPGwFontsInstaller
{
	tTVPGwFontsInstaller()
	{
		// 静的初期化で差し込む (elements の差し替え口は関数内 static への代入だけ)。
		// 最初のフォント登録より前に入っている必要がある
		ce::set_font_backend(std::make_shared<tTVPGwFontBackend>());
		ce::set_glyph_layout_backend(std::make_shared<tTVPGwGlyphLayoutBackend>());
	}
} gTVPGwFontsInstaller;

} // namespace

//---------------------------------------------------------------------------
// 文字の寸法 (text_backend の measure_text と同じ数字)
//   ascent / descent / leading は primary の face、幅は 1 文字ずつの送り幅の和
//   (整形しない・字間は掛けない。ThorVG 経路と同じ)
//---------------------------------------------------------------------------
bool TVPElementsGwMeasureText(const cycfi::elements::canvas::canvas_state& st, const char* utf8,
	cycfi::elements::text_metrics& out)
{
	tTVPGwFontEntry* primary = PrimaryFor(st);
	if (!primary) return false;
	const float size = st.font_size;
	float width = 0;
	for (const char* c = utf8; *c; ) {
		const unsigned char b = std::uint8_t(*c);
		const int len = (b & 0x80) == 0 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
		std::uint32_t cp = 0;
		{
			unsigned state = 0, v = 0;
			for (int i = 0; i < len && c[i]; ++i)
				if (!cycfi::elements::decode_utf8(state, v, std::uint8_t(c[i]))) { cp = v; break; }
		}
		tTVPGwFontEntry* face = primary;
		std::uint32_t gid = face->Face->glyphIndex(char32_t(cp));
		if (!gid) {
			if (auto* fb = FallbackFor(cp, primary)) { face = fb; gid = face->Face->glyphIndex(char32_t(cp)); }
		}
		if (!gid && !IsDefaultIgnorable(cp)) {
			// どの face にも無い字は描く側と同じく U+FFFD / '?' の送り幅
			for (std::uint32_t r : { 0xFFFDu, std::uint32_t('?') }) {
				tTVPGwFontEntry* f = primary->Face->glyphIndex(char32_t(r)) ? primary : FallbackFor(r, primary);
				if (f) { face = f; gid = f->Face->glyphIndex(char32_t(r)); break; }
			}
		}
		if (gid) width += AdvanceUnits(face, gid) * size / float(face->Upem);
		int step = 0;
		while (step < len && c[step]) ++step;
		c += step;
	}
	const float us = size / float(primary->Upem);
	const float ascent = primary->Ascent * us, descent = primary->Descent * us;
	float leading = primary->Height * us - ascent - descent;
	if (leading < 0) leading = 0;
	out = { ascent, descent, leading, { width, ascent + descent } };
	return true;
}

bool TVPElementsGwMeasureFont(const cycfi::elements::canvas::canvas_state& st,
	cycfi::elements::font_metrics& out)
{
	tTVPGwFontEntry* primary = PrimaryFor(st);
	if (!primary) return false;
	const float us = st.font_size / float(primary->Upem);
	const float ascent = primary->Ascent * us, descent = primary->Descent * us, height = primary->Height * us;
	float leading = height - ascent - descent;
	if (leading < 0) leading = 0;
	out = { ascent, descent, height, leading };
	return true;
}

#endif // KRKRZ_USE_GLYPHWARE
