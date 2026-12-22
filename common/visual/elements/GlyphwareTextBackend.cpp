//---------------------------------------------------------------------------
// Elements の文字の塗りを glyphware のグリフビットマップで行う text_backend
// (試作。ThorVG 置き換えの検証用、既定は無効)
//
// Elements の文字の塗り (既定)。ThorVG の tvg::Text はグリフの輪郭を毎フレーム
// 塗っていた (描画コストの大半)。ここでは:
//   1. glyphware::layoutLine で整形 (BiDi・フォールバック・HarfBuzz)
//   2. グリフごとのビットマップ (FreeType のラスタ) をキャッシュ
//   3. 文字列 1 本ぶんを ARGB (前乗算) に合成して描画先へ直接重ねる (回転した文字は
//      グリフを回してラスタする。グラデーションの文字は被覆率に色を掛け、縁取り
//      (stroke_text) は glyphware に輪郭を太らせて塗らせる)
// ThorVG 入りのビルドで図形を ThorVG で描く設定 (-elementsraster=thorvg) のときは、
// 文字列を tvg::Picture として積み、スキュー・回転などは ThorVG の backend に任せる。
//
// 文字の寸法 (measure_text / measure_font) は描き方に関係なく常に glyphware で測る
// (GlyphwareElementsFonts.cpp。ThorVG 経路と同じ数字)。
//
// ThorVG 入りのビルドだけ -elementstext=thorvg / 環境変数 KRKRZ_ELEMENTS_TEXT=thorvg で
// ThorVG の文字へ戻せる (検討書 doc/ElementsVectorRendering.md)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#if defined(KRKRZ_USE_GLYPHWARE)
#include "StoragesResourceLoader.h"   // TVPGetElementsDefaultFontFamily
#include "GlyphwareElementsFonts.h"   // TVPElementsGwMeasureText / Font
#include "GlyphwareHost.h"            // EffectiveKey / BuildChain
#include "CharacterSet.h"             // TVPUtf16ToUtf8
#include "DebugIntf.h"                // TVPAddLog
#include "SysInitIntf.h"              // TVPGetCommandLine (-elementstext)
#include "glyphware/Face.h"
#include "glyphware/Layout.h"
#include <atomic>
#include <elements/support/canvas.hpp>
#include <elements/support/detail/soft_raster.hpp>
#include <elements/support/font.hpp>
#include <elements/support/text_backend.hpp>
#if ELEMENTS_USE_THORVG
#include <thorvg.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using cycfi::elements::canvas;
using cycfi::elements::color;
using cycfi::elements::point;

void SplitFamilies(const std::string& s, std::vector<std::string>& out)
{
	std::string::size_type pos = 0;
	while (pos <= s.size()) {
		std::string::size_type comma = s.find(',', pos);
		std::string tok = s.substr(pos, comma == std::string::npos
			? std::string::npos : comma - pos);
		const auto b = tok.find_first_not_of(" \t");
		const auto e = tok.find_last_not_of(" \t");
		if (b != std::string::npos) out.push_back(tok.substr(b, e - b + 1));
		if (comma == std::string::npos) break;
		pos = comma + 1;
	}
}

// BlockTextBackend.cpp の BuildChainKey と同じ並び (自身の鍵 → theme families)
std::string BuildChainKey(const std::string& fontKey)
{
	std::vector<std::string> keys;
	auto push = [&keys](const std::string& k) {
		if (k.empty()) return;
		if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
	};
	push(fontKey);
	std::string families;
	{
		ttstr f = TVPGetElementsDefaultFontFamily();
		if (!f.IsEmpty()) TVPUtf16ToUtf8(families, tjs_string(f.c_str()));
	}
	std::vector<std::string> fams;
	SplitFamilies(families, fams);
	for (const std::string& fam : fams) {
		cycfi::elements::font_descr d{ std::string_view(fam) };
		cycfi::elements::font fnt{ d };
		push(fnt.file());
	}
	std::string chain;
	for (const std::string& k : keys) {
		if (!chain.empty()) chain += ',';
		chain += k;
	}
	return chain;
}

inline std::uint32_t Clamp8(float v)
{
	int i = int(v * 255.0f + 0.5f);
	return std::uint32_t(i < 0 ? 0 : i > 255 ? 255 : i);
}

// 前乗算 ARGB に 0..255 を掛ける
inline std::uint32_t ScaleArgb(std::uint32_t c, std::uint32_t k)
{
	if (k >= 255) return c;
	return ((((c >> 24) * k + 127) / 255) << 24) | (((((c >> 16) & 0xff) * k + 127) / 255) << 16)
		| (((((c >> 8) & 0xff) * k + 127) / 255) << 8) | (((c & 0xff) * k + 127) / 255);
}

//---------------------------------------------------------------------------
// グリフのビットマップのキャッシュ
//---------------------------------------------------------------------------
struct GlyphKey {
	const glyphware::Face* face;
	std::uint32_t gid;
	int px;
	bool operator==(const GlyphKey& o) const { return face == o.face && gid == o.gid && px == o.px; }
};
struct GlyphKeyHash {
	size_t operator()(const GlyphKey& k) const {
		return std::hash<const void*>()(k.face) ^ (size_t(k.gid) * 2654435761u) ^ (size_t(k.px) << 20);
	}
};
struct GlyphImage {
	std::shared_ptr<glyphware::Face> faceRef;   // キーの Face* を生かしておく
	int left = 0, top = 0, width = 0, height = 0;
	bool color = false;                         // true = BGRA (前乗算)、false = 8bit 被覆率
	std::vector<std::uint8_t> pixels;
	bool valid = false;
};

class GlyphCache {
public:
	const GlyphImage& Get(const std::shared_ptr<glyphware::Face>& face, std::uint32_t gid, int px)
	{
		GlyphKey key{ face.get(), gid, px };
		auto it = Map.find(key);
		if (it != Map.end()) return it->second;
		if (Bytes > MaxBytes) { Map.clear(); Bytes = 0; }
		GlyphImage& img = Map[key];
		img.faceRef = face;
		glyphware::GlyphBitmap bmp;
		if (face->setPixelSize(px) && face->glyphBitmap(gid, true, bmp) && bmp.width > 0 && bmp.rows > 0) {
			img.color = bmp.format == glyphware::BitmapFormat::BGRA;
			const int bpp = img.color ? 4 : 1;
			img.left = bmp.left; img.top = bmp.top; img.width = bmp.width; img.height = bmp.rows;
			img.pixels.resize(size_t(bmp.width) * bmp.rows * bpp);
			for (int r = 0; r < bmp.rows; r++) {
				const std::uint8_t* src = bmp.pitch >= 0 ? bmp.buffer + size_t(r) * bmp.pitch
					: bmp.buffer + size_t(bmp.rows - 1 - r) * size_t(-bmp.pitch);
				std::memcpy(img.pixels.data() + size_t(r) * bmp.width * bpp, src, size_t(bmp.width) * bpp);
			}
			img.valid = true;
			Bytes += img.pixels.size();
		}
		return img;
	}
private:
	static constexpr size_t MaxBytes = 16u * 1024u * 1024u;
	std::unordered_map<GlyphKey, GlyphImage, GlyphKeyHash> Map;
	size_t Bytes = 0;
};

//---------------------------------------------------------------------------
class tTVPGlyphwareTextBackend : public cycfi::elements::text_backend
{
public:
	tTVPGlyphwareTextBackend(std::shared_ptr<cycfi::elements::text_backend> fallback, bool drawGw)
		: Fallback(std::move(fallback)), DrawGw(drawGw) {}

	void fill_text(canvas& cnv, std::string_view utf8, point p) override
	{
		if (!DrawGw || !FillGlyphware(cnv, utf8, p)) Fallback->fill_text(cnv, utf8, p);
	}
	void stroke_text(canvas& cnv, std::string_view utf8, point p) override
	{
		if (!DrawGw || !FillRotated(cnv, utf8, p, true)) Fallback->stroke_text(cnv, utf8, p);
	}
	cycfi::elements::text_metrics measure_text(canvas& cnv, char const* utf8) override
	{
		cycfi::elements::text_metrics m;
		if (TVPElementsGwMeasureText(cnv.get_state(), utf8, m)) return m;
		return Fallback->measure_text(cnv, utf8);
	}
	cycfi::elements::font_metrics measure_font(canvas& cnv) override
	{
		cycfi::elements::font_metrics m;
		if (TVPElementsGwMeasureFont(cnv.get_state(), m)) return m;
		return Fallback->measure_font(cnv);
	}

private:
	bool PrepareChain(const canvas::canvas_state& st, std::vector<std::shared_ptr<glyphware::Face>>& chain)
	{
		const std::string& fontKey = st.font_file.empty() ? st.font_family : st.font_file;
		auto it = ChainKeys.find(fontKey);
		if (it == ChainKeys.end())
			it = ChainKeys.emplace(fontKey, TVPGlyphwareEffectiveKey(BuildChainKey(fontKey))).first;
		if (it->second.empty()) return false;
		TVPGlyphwareBuildChain(it->second, chain);
		return !chain.empty();
	}

	// 文字列 1 本ぶんの合成結果 (色込み、全体の不透明度は貼るときに掛ける)
	struct RunEntry {
		std::unique_ptr<std::uint32_t[]> pixels;   // Picture が参照し続ける
#if ELEMENTS_USE_THORVG
		tvg::Picture* pic = nullptr;               // テンプレート (貼るときは duplicate)
#endif
		int w = 0, h = 0;
		int x0 = 0, y0 = 0;                        // ビットマップ左上 - ベースライン原点
		float width = 0, ascent = 0, descent = 0;  // device px
		bool empty = false;                        // 空白だけ
		std::uint64_t id = 0;                      // 描画命令の受け口へ渡す番号 (作るたびに新しい番号)
	};

	// fc = 文字の色。グラデーションで塗るときは白で作り、貼るときに色を掛ける
	bool BuildRun(const canvas::canvas_state& st, std::string_view utf8, const color& fc, int px, RunEntry& out)
	{
		std::vector<std::shared_ptr<glyphware::Face>> chain;
		if (!PrepareChain(st, chain)) return false;
		glyphware::LineLayout line = glyphware::layoutLine(utf8, glyphware::BaseDirection::Auto, chain, px);
		const float spacing = st.letter_spacing;
		out.width = line.width * spacing;
		out.ascent = line.ascent;
		out.descent = line.descent;

		Placed_.clear();
		int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
		for (const auto& g : line.glyphs) {
			std::shared_ptr<glyphware::Face> face;
			for (auto& f : chain) if (f.get() == g.face) { face = f; break; }
			if (!face) continue;
			const GlyphImage& img = Cache.Get(face, g.gid, px);
			if (!img.valid) continue;
			const int gx = int(std::floor((g.x + g.xOffset) * spacing + 0.5f)) + img.left;
			const int gy = int(std::floor(g.y + g.yOffset + 0.5f)) - img.top;
			Placed_.push_back({ &img, gx, gy });
			x0 = std::min(x0, gx); y0 = std::min(y0, gy);
			x1 = std::max(x1, gx + img.width); y1 = std::max(y1, gy + img.height);
		}
		if (Placed_.empty()) { out.empty = true; return true; }
		const int w = x1 - x0, h = y1 - y0;
		if (w <= 0 || h <= 0 || size_t(w) * h > 4u * 1024u * 1024u) return false;

		// 合成 (ARGB8888 前乗算)
		const std::uint32_t ca = Clamp8(fc.alpha);
		const std::uint32_t cr = Clamp8(fc.red), cg = Clamp8(fc.green), cb = Clamp8(fc.blue);
		out.pixels.reset(new std::uint32_t[size_t(w) * h]);
		std::uint32_t* pix = out.pixels.get();
		std::fill_n(pix, size_t(w) * h, 0u);
		for (const PlacedEntry& pl : Placed_) {
			const GlyphImage& img = *pl.img;
			for (int r = 0; r < img.height; r++) {
				std::uint32_t* dst = pix + size_t(pl.y - y0 + r) * w + (pl.x - x0);
				if (img.color) {
					const std::uint8_t* src = img.pixels.data() + size_t(r) * img.width * 4;
					for (int c = 0; c < img.width; c++) {
						const std::uint32_t sa = src[c * 4 + 3] * ca / 255;
						if (!sa) continue;
						const std::uint32_t sb = src[c * 4 + 0] * ca / 255, sg = src[c * 4 + 1] * ca / 255,
							sr = src[c * 4 + 2] * ca / 255;
						const std::uint32_t d = dst[c], inv = 255 - sa;
						dst[c] = ((sa + ((d >> 24) * inv) / 255) << 24)
							| ((sr + (((d >> 16) & 0xff) * inv) / 255) << 16)
							| ((sg + (((d >> 8) & 0xff) * inv) / 255) << 8)
							| (sb + ((d & 0xff) * inv) / 255);
					}
				} else {
					const std::uint8_t* src = img.pixels.data() + size_t(r) * img.width;
					for (int c = 0; c < img.width; c++) {
						const std::uint32_t cov = src[c];
						if (!cov) continue;
						const std::uint32_t sa = cov * ca / 255;
						const std::uint32_t d = dst[c], inv = 255 - sa;
						dst[c] = ((sa + ((d >> 24) * inv) / 255) << 24)
							| ((cr * sa / 255 + (((d >> 16) & 0xff) * inv) / 255) << 16)
							| ((cg * sa / 255 + (((d >> 8) & 0xff) * inv) / 255) << 8)
							| (cb * sa / 255 + ((d & 0xff) * inv) / 255);
					}
				}
			}
		}
#if ELEMENTS_USE_THORVG
		auto* pic = tvg::Picture::gen();
		if (pic->load(pix, std::uint32_t(w), std::uint32_t(h), tvg::ColorSpace::ARGB8888, /*copy=*/false)
		    != tvg::Result::Success) {
			tvg::Paint::rel(pic);
			return false;
		}
		pic->ref();
		out.pic = pic;
#endif
		out.w = w; out.h = h; out.x0 = x0; out.y0 = y0;
		return true;
	}

	// 回転した文字 (直接塗るモードのときだけ)。字形の輪郭を回転込みで glyphware に
	// ラスタさせて (FreeType の被覆率なので斜めでも正確)、その場で重ねる。角度が毎フレーム
	// 変わるアニメが主な用途なので、キャッシュは持たない。
	// カラーの字形 (ビットマップ絵文字・COLR) は横書き用の字形キャッシュの BGRA 画像を
	// 回転して双一次補間で貼る (輪郭が無い、または輪郭だと単色になってしまうため)。
	struct RotGlyph {
		int x, y, w, h;          // device の外接矩形
		size_t off;              // 単色: RotMask_ の位置 / カラー: RotColor_ の位置
		bool color = false;
		float px = 0, py = 0;    // カラー: ペン位置 (device)
		int left = 0, top = 0;   // カラー: 画像の左上 - ペン位置 (回転前)
		int iw = 0, ih = 0;      // カラー: 画像の大きさ
	};
	cycfi::elements::detail::soft_gradient Grad_;   // グラデーションで塗るとき
	std::vector<std::uint8_t> RotMask_;
	std::vector<std::uint8_t> RotColor_;
	std::vector<RotGlyph> RotGlyphs_;
	std::vector<std::uint32_t> RotRow_;

	// stroke = true なら文字の縁取り (stroke_text)。輪郭を線の太さで太らせた形を線のスタイルで
	// 塗り、内側は塗らない。ThorVG 経路と同じく文字揃えは見ない (ベースライン・左端が p)。
	// 回っていない文字の縁取りもここで描く (縁取りは使う所が少ないのでキャッシュは持たない)
	bool FillRotated(canvas& cnv, std::string_view utf8, point p, bool stroke = false)
	{
		if (!canvas::soft_mode()) return false;
		auto const& st = cnv.get_state();
		auto const& m = st.matrix;
		// 回転 + 一様な拡大だけ (スキュー・反転は従来経路)
		const float det = m.e11 * m.e22 - m.e12 * m.e21;
		if (det <= 0.0f) return false;
		const float sc = std::sqrt(det);
		if (std::fabs(m.e11 - m.e22) > 1e-3f * sc || std::fabs(m.e12 + m.e21) > 1e-3f * sc) return false;
		auto const* fc = std::get_if<color>(stroke ? &st.stroke_style_data : &st.fill_style_data);
		const bool useGrad = !fc;
		if (useGrad && !cnv.soft_gradient_style(stroke, Grad_)) return false;
		const float strokeW = stroke ? st.line_width_val * sc : 0.0f;
		if (stroke && strokeW <= 0.0f) return true;
		if (utf8.empty()) return true;
		const int px = int(st.font_size * sc + 0.5f);
		if (px <= 0) return false;
		std::vector<std::shared_ptr<glyphware::Face>> chain;
		if (!PrepareChain(st, chain)) return false;
		const glyphware::LineLayout line = glyphware::layoutLine(utf8, glyphware::BaseDirection::Auto, chain, px);
		const float spacing = st.letter_spacing;
		const float width = line.width * spacing;

		// 揃え (横書きの経路と同じ規則。回転前の座標で求める)
		float dx = 0, dy = -line.ascent;
		if (!stroke) {
			switch (st.align & 0x3) {
				case canvas::text_alignment::right:  dx = -width; break;
				case canvas::text_alignment::center: dx = -width / 2; break;
				default: break;
			}
			switch (st.align & 0x1C) {
				case canvas::text_alignment::top:    dy = 0; break;
				case canvas::text_alignment::middle: dy = -(line.ascent + line.descent) / 2; break;
				case canvas::text_alignment::bottom: dy = -(line.ascent + line.descent); break;
				default: dy = -line.ascent; break;
			}
		}
		const float r11 = m.e11 / sc, r12 = m.e12 / sc, r21 = m.e21 / sc, r22 = m.e22 / sc;
		const float ox = m.e11 * p.x + m.e12 * p.y + m.e13, oy = m.e21 * p.x + m.e22 * p.y + m.e23;

		RotMask_.clear();
		RotColor_.clear();
		RotGlyphs_.clear();
		int bx0 = INT32_MAX, by0 = INT32_MAX, bx1 = INT32_MIN, by1 = INT32_MIN;
		for (const auto& g : line.glyphs) {
			std::shared_ptr<glyphware::Face> face;
			for (auto& f : chain) if (f.get() == g.face) { face = f; break; }
			if (!face) continue;
			// ペン位置 (回転前のベースライン座標 → device)
			const float lx = dx + (g.x + g.xOffset) * spacing, ly = dy + line.ascent + g.y + g.yOffset;
			const float X = ox + r11 * lx + r12 * ly, Y = oy + r21 * lx + r22 * ly;
			const float fX = std::floor(X), fY = std::floor(Y);
			// カラーの字形なら横書き用の画像を回して貼る。COLR は輪郭も持つので、カラーの
			// フォントと分かっているときは先に見る。分からないときは輪郭が無かったときに見る
			auto addColor = [&]() -> bool {
				if (stroke) return false;   // 縁取りはカラーの絵を使わない (輪郭だけ)
				const GlyphImage& img = Cache.Get(face, g.gid, px);
				if (!img.valid || !img.color || img.width <= 0 || img.height <= 0) return false;
				{
					// 画像の 4 隅を回して外接矩形を求める
					float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
					for (int c = 0; c < 4; c++) {
						const float u = float(img.left + ((c & 1) ? img.width : 0));
						const float v = float(-img.top + ((c & 2) ? img.height : 0));
						const float qx = X + r11 * u + r12 * v, qy = Y + r21 * u + r22 * v;
						mnx = std::min(mnx, qx); mny = std::min(mny, qy);
						mxx = std::max(mxx, qx); mxy = std::max(mxy, qy);
					}
					RotGlyph rg;
					rg.x = int(std::floor(mnx)); rg.y = int(std::floor(mny));
					rg.w = int(std::ceil(mxx)) - rg.x; rg.h = int(std::ceil(mxy)) - rg.y;
					rg.off = RotColor_.size();
					rg.color = true; rg.px = X; rg.py = Y;
					rg.left = img.left; rg.top = img.top; rg.iw = img.width; rg.ih = img.height;
					// 字形キャッシュは同じ呼び出しの中で捨てられることがあるので写しておく
					RotColor_.insert(RotColor_.end(), img.pixels.begin(), img.pixels.end());
					RotGlyphs_.push_back(rg);
					bx0 = std::min(bx0, rg.x); by0 = std::min(by0, rg.y);
					bx1 = std::max(bx1, rg.x + rg.w); by1 = std::max(by1, rg.y + rg.h);
				}
				return true;
			};
			if (face->descriptor().color && addColor()) continue;
			// ビットマップだけのフォント (CBDT の絵文字など) は unitsPerEm が 0 になる
			const float upem = face->lineMetrics().unitsPerEm;
			if (upem <= 0) {
				if (addColor()) continue;
				if (stroke) continue;   // 輪郭の無い字は縁取りしない
				return false;   // 単色のビットマップだけのフォントは従来経路
			}
			const float k = float(px) / upem;
			glyphware::RenderParams rp;
			// 字形は y 上向き。device (y 下向き) の回転を y 反転で挟んで渡す
			rp.transform = { r11 * k, -r12 * k, X - fX, -r21 * k, r22 * k, -(Y - fY) };
			rp.strokeWidth = strokeW;
			glyphware::GlyphMask gm;
			if (!face->renderGlyphMask(g.gid, rp, gm)) {
				// 空白は塗る所が無いので false が返る。輪郭の無いビットマップ絵文字もここに来る。
				// 単色の絵が有るのに輪郭が無い字形 (単色ビットマップ) は従来経路へ
				if (addColor()) continue;
				if (stroke) continue;
				const GlyphImage& img = Cache.Get(face, g.gid, px);
				if (img.valid && img.width > 0 && img.height > 0) return false;
				continue;
			}
			if (gm.width <= 0 || gm.rows <= 0) continue;
			RotGlyph rg;
			rg.x = int(fX) + gm.left; rg.y = int(fY) - gm.top; rg.w = gm.width; rg.h = gm.rows;
			rg.off = RotMask_.size();
			for (int r = 0; r < gm.rows; r++)
				RotMask_.insert(RotMask_.end(), gm.buffer + size_t(r) * gm.pitch, gm.buffer + size_t(r) * gm.pitch + gm.width);
			RotGlyphs_.push_back(rg);
			bx0 = std::min(bx0, rg.x); by0 = std::min(by0, rg.y);
			bx1 = std::max(bx1, rg.x + rg.w); by1 = std::max(by1, rg.y + rg.h);
		}
		if (RotGlyphs_.empty()) return true;

		const cycfi::elements::detail::soft_rect bounds{ bx0, by0, bx1, by1 };
		cycfi::elements::detail::soft_target t;
		if (!cnv.begin_direct(t, &bounds)) return false;
		const float ga = std::clamp(st.global_alpha, 0.0f, 1.0f);
		// グラデーションのときの ca は全体の不透明度だけ (カラーの字形に掛ける。色表には込み)
		const std::uint32_t ca = Clamp8((useGrad ? 1.0f : fc->alpha) * ga);
		if (!ca) return true;
		const std::uint32_t pr = useGrad ? 0 : Clamp8(fc->red) * ca / 255;
		const std::uint32_t pg = useGrad ? 0 : Clamp8(fc->green) * ca / 255;
		const std::uint32_t pb = useGrad ? 0 : Clamp8(fc->blue) * ca / 255;
		for (const RotGlyph& rg : RotGlyphs_) {
			const int x0 = std::max(t.clip.x0, rg.x), x1 = std::min(t.clip.x1, rg.x + rg.w);
			const int y0 = std::max(t.clip.y0, rg.y), y1 = std::min(t.clip.y1, rg.y + rg.h);
			if (x0 >= x1 || y0 >= y1) continue;
			RotRow_.resize(size_t(x1 - x0));
			if (rg.color) {
				DrawRotatedColor(t, rg, x0, y0, x1, y1, r11, r12, r21, r22, ca);
				continue;
			}
			for (int y = y0; y < y1; y++) {
				const std::uint8_t* cov = RotMask_.data() + rg.off + size_t(y - rg.y) * rg.w + (x0 - rg.x);
				if (useGrad) {
					const float py = float(y) + 0.5f;
					for (int x = 0; x < x1 - x0; x++)
						RotRow_[x] = cov[x] ? ScaleArgb(Grad_.at(float(x0 + x) + 0.5f, py), cov[x]) : 0u;
					cycfi::elements::detail::blend_premul_span(t.pixels + size_t(y) * t.stride + x0, RotRow_.data(), x1 - x0);
					continue;
				}
				for (int x = 0; x < x1 - x0; x++) {
					const std::uint32_t c = cov[x];
					RotRow_[x] = c ? (((ca * c + 127) / 255) << 24) | (((pr * c + 127) / 255) << 16)
						| (((pg * c + 127) / 255) << 8) | ((pb * c + 127) / 255) : 0u;
				}
				cycfi::elements::detail::blend_premul_span(t.pixels + size_t(y) * t.stride + x0, RotRow_.data(), x1 - x0);
			}
		}
		return true;
	}

	// カラーの字形を回して貼る。device の画素の中心を逆に回して画像の座標を求め、
	// 前乗算 BGRA を双一次補間する (画像の外は透明)
	void DrawRotatedColor(const cycfi::elements::detail::soft_target& t, const RotGlyph& rg,
		int x0, int y0, int x1, int y1, float r11, float r12, float r21, float r22, std::uint32_t ca)
	{
		const std::uint8_t* img = RotColor_.data() + rg.off;
		const int iw = rg.iw, ih = rg.ih;
		auto texel = [&](int ix, int iy, int ch) -> float {
			if (ix < 0 || iy < 0 || ix >= iw || iy >= ih) return 0.0f;
			return float(img[(size_t(iy) * iw + ix) * 4 + ch]);
		};
		const float k = float(ca) / 255.0f;
		for (int y = y0; y < y1; y++) {
			for (int x = x0; x < x1; x++) {
				const float ex = x + 0.5f - rg.px, ey = y + 0.5f - rg.py;
				// 回転は直交行列なので逆は転置
				const float u = r11 * ex + r21 * ey - rg.left - 0.5f;
				const float v = r12 * ex + r22 * ey + rg.top - 0.5f;
				std::uint32_t out = 0;
				if (u > -1.0f && v > -1.0f && u < iw && v < ih) {
					const float fu = std::floor(u), fv = std::floor(v);
					const int iu = int(fu), iv = int(fv);
					const float au = u - fu, av = v - fv;
					const float w00 = (1 - au) * (1 - av), w10 = au * (1 - av), w01 = (1 - au) * av, w11 = au * av;
					std::uint32_t c[4];
					for (int ch = 0; ch < 4; ch++) {
						const float s = texel(iu, iv, ch) * w00 + texel(iu + 1, iv, ch) * w10
							+ texel(iu, iv + 1, ch) * w01 + texel(iu + 1, iv + 1, ch) * w11;
						c[ch] = std::uint32_t(std::min(255.0f, s * k + 0.5f));
					}
					// BGRA → ARGB8888 (前乗算のまま)。丸めで色が α を超えないように抑える
					const std::uint32_t a = c[3];
					out = (a << 24) | (std::min(c[2], a) << 16) | (std::min(c[1], a) << 8) | std::min(c[0], a);
				}
				RotRow_[x - x0] = out;
			}
			cycfi::elements::detail::blend_premul_span(t.pixels + size_t(y) * t.stride + x0, RotRow_.data(), x1 - x0);
		}
	}

	bool FillGlyphware(canvas& cnv, std::string_view utf8, point p)
	{
		auto const& st = cnv.get_state();
		// 回転は直接塗るモードなら輪郭を回して塗る。それ以外とスキューは従来経路
		if (st.matrix.e12 != 0.0f || st.matrix.e21 != 0.0f) return FillRotated(cnv, utf8, p);
		const float sx = st.matrix.e11, sy = st.matrix.e22;
		if (sx <= 0.0f || sy <= 0.0f || std::fabs(sx - sy) > 1e-4f) return false;
		auto const* fc = std::get_if<color>(&st.fill_style_data);
		// グラデーションは直接塗るモードのときだけ (白で作った画像に色を掛けて重ねる)
		const bool useGrad = !fc && canvas::soft_mode() && cnv.soft_gradient_style(false, Grad_);
		if (!fc && !useGrad) return false;
		static const color white{ 1, 1, 1, 1 };
		if (useGrad) fc = &white;
		if (utf8.empty()) return true;
		const int px = int(st.font_size * sx + 0.5f);
		if (px <= 0) return false;

		// 文字列単位のキャッシュ (ThorVG 経路と違い、初回から載せる: 作るのが安いため)
		std::string& key = KeyBuf;
		key.assign(utf8.data(), utf8.size());
		key += '\x1f'; key += st.font_file.empty() ? st.font_family : st.font_file;
		key += '\x1f'; key += st.text_locale;
		char tail[64];
		std::snprintf(tail, sizeof(tail), "\x1f%d\x1f%.4f\x1f%08x", px, st.letter_spacing,
			unsigned((Clamp8(fc->red) << 24) | (Clamp8(fc->green) << 16) | (Clamp8(fc->blue) << 8) | Clamp8(fc->alpha)));
		key += tail;
		auto it = Runs.find(key);
		if (it == Runs.end()) {
			// 溢れたら全部捨てる。ただし今のバッチに積んだ複製がまだ画素を参照して
			// いるので、前回積んだ後に flush が済んでいるときだけ
			if (RunPixels > MaxRunPixels && cnv.flush_generation() != LastAddGen) ClearRuns();
			RunEntry ent;
			if (!BuildRun(st, utf8, *fc, px, ent)) return false;
			RunPixels += size_t(ent.w) * ent.h;
			ent.id = NextRunId();
			it = Runs.emplace(key, std::move(ent)).first;
		}
		const RunEntry& run = it->second;
		if (run.empty) return true;

		// 揃え (従来経路と同じ規則。device px で求める)
		float dx = 0, dy = 0;
		switch (st.align & 0x3) {
			case canvas::text_alignment::right:  dx = -run.width; break;
			case canvas::text_alignment::center: dx = -run.width / 2; break;
			default: break;
		}
		switch (st.align & 0x1C) {
			case canvas::text_alignment::top:    dy = 0; break;
			case canvas::text_alignment::middle: dy = -(run.ascent + run.descent) / 2; break;
			case canvas::text_alignment::bottom: dy = -(run.ascent + run.descent); break;
			default: dy = -run.ascent; break;
		}
		// ベースラインの原点 (device px、整数画素へ吸着)
		const float bx = std::floor(st.matrix.e11 * p.x + st.matrix.e13 + dx + 0.5f);
		const float by = std::floor(st.matrix.e22 * p.y + st.matrix.e23 + dy + run.ascent + 0.5f);

		// 描画命令の受け口 (GPU 版など) へは、作った画像を番号付きで渡す。受け口は番号で
		// 覚えて次からは画素を受け取り直さない (グラデーションは画素ごとに色が変わるので渡さない)
		if (!useGrad && cnv.draw_cached_image(run.id, run.pixels.get(), run.w, run.h, run.w,
				int(bx) + run.x0, int(by) + run.y0,
				std::uint8_t(st.global_alpha < 1.0f ? Clamp8(st.global_alpha) : 255)))
			return true;

		// 直接塗るモード (ELEMENTS_RASTER=soft): 合成済みの画素をそのまま重ねる
		cycfi::elements::detail::soft_target t;
		const cycfi::elements::detail::soft_rect runBounds{int(bx) + run.x0, int(by) + run.y0,
			int(bx) + run.x0 + run.w, int(by) + run.y0 + run.h};
		if (cnv.begin_direct(t, &runBounds)) {
			const int ox = int(bx) + run.x0, oy = int(by) + run.y0;
			const int cx0 = std::max(t.clip.x0, ox), cy0 = std::max(t.clip.y0, oy);
			const int cx1 = std::min(t.clip.x1, ox + run.w), cy1 = std::min(t.clip.y1, oy + run.h);
			const std::uint32_t ga = st.global_alpha < 1.0f ? Clamp8(st.global_alpha) : 255;
			for (int y = cy0; y < cy1; y++) {
				const std::uint32_t* src = run.pixels.get() + size_t(y - oy) * run.w + (cx0 - ox);
				std::uint32_t* dst = t.pixels + size_t(y) * t.stride + cx0;
				if (useGrad && cx1 > cx0) {
					// 単色の字 (白: 4 成分が同じ) は被覆率でグラデーションの色を掛ける。
					// カラーの字形はそのままの色 (全体の不透明度だけ掛ける。色表には込み)
					RotRow_.resize(size_t(cx1 - cx0));
					const float py = float(y) + 0.5f;
					for (int x = 0; x < cx1 - cx0; x++) {
						const std::uint32_t c = src[x], a = c >> 24;
						if (!a) { RotRow_[x] = 0; continue; }
						const bool gray = ((c >> 16) & 0xff) == a && ((c >> 8) & 0xff) == a && (c & 0xff) == a;
						RotRow_[x] = gray ? ScaleArgb(Grad_.at(float(cx0 + x) + 0.5f, py), a)
						                  : (ga < 255 ? ScaleArgb(c, ga) : c);
					}
					cycfi::elements::detail::blend_premul_span(dst, RotRow_.data(), cx1 - cx0);
					continue;
				}
				cycfi::elements::detail::blend_premul_span(dst, src, cx1 - cx0, ga);
			}
			return true;
		}

#if !ELEMENTS_USE_THORVG
		return true;   // ThorVG 無し: 直接塗れない (描画先が無い) ときは描かない
#else
		if (useGrad) return false;   // 白の画像を ThorVG に積むわけにはいかない
		auto* pic = static_cast<tvg::Picture*>(run.pic->duplicate());
		if (!pic) return false;
		tvg::Matrix m = { 1, 0, bx + float(run.x0), 0, 1, by + float(run.y0), 0, 0, 1 };
		pic->transform(m);
		if (st.global_alpha < 1.0f) pic->opacity(std::uint8_t(Clamp8(st.global_alpha)));
		if (auto* clip = cnv.make_clip_shape()) pic->clip(clip);
		cnv.add_pending(pic);
		LastAddGen = cnv.flush_generation();
		return true;
#endif
	}

	void ClearRuns()
	{
#if ELEMENTS_USE_THORVG
		for (auto& kv : Runs) if (kv.second.pic) kv.second.pic->unref();
#endif
		Runs.clear();
		RunPixels = 0;
	}

	static constexpr size_t MaxRunPixels = 4u * 1024u * 1024u;
	std::unordered_map<std::string, RunEntry> Runs;
	size_t RunPixels = 0;
	// RunEntry::id の採番。受け口は番号だけで画像を見分けるので、backend が複数あっても
	// 重ならないようにプロセスで 1 つ (捨てた番号は戻さない)
	static std::uint64_t NextRunId()
	{
		static std::atomic<std::uint64_t> serial{ 0 };
		return ++serial;
	}
	std::uint64_t LastAddGen = ~std::uint64_t(0);
	std::string KeyBuf;

	std::shared_ptr<cycfi::elements::text_backend> Fallback;
	bool DrawGw;   // 塗りも glyphware (試作)。偽なら寸法だけ
	std::unordered_map<std::string, std::string> ChainKeys;
	GlyphCache Cache;
	struct PlacedEntry { const GlyphImage* img; int x, y; };
	std::vector<PlacedEntry> Placed_;
};

} // namespace

//---------------------------------------------------------------------------
void TVPInstallElementsGlyphwareTextBackend()
{
	// 文字は既定で glyphware のグリフビットマップで塗る。ThorVG 入りのビルドだけ
	// 起動オプション -elementstext=thorvg (無ければ環境変数 KRKRZ_ELEMENTS_TEXT=thorvg)
	// で ThorVG の文字 (tvg::Text) へ戻せる。
	bool on = true;
	tTJSVariant v;
	if (TVPGetCommandLine(TJS_W("-elementstext"), &v)) {
		on = ttstr(v) != TJS_W("thorvg");
	} else {
#if defined(__ORBIS__) || defined(__PROSPERO__)
		const char* sel = nullptr;   // 環境変数の無い SDK (std::getenv が無い)
#else
		const char* sel = std::getenv("KRKRZ_ELEMENTS_TEXT");
#endif
		if (sel && std::strcmp(sel, "thorvg") == 0) on = false;
	}
	static bool installed = false;
	if (installed) return;
	installed = true;
#if !ELEMENTS_USE_THORVG
	on = true;   // ThorVG 無しのビルドでは文字は常に glyphware で塗る
#endif
	// 寸法は常に glyphware。塗りは指定があるときだけ
	auto fallback = canvas::get_text_backend();
#if ELEMENTS_USE_THORVG
	if (!fallback) fallback = cycfi::elements::create_tvg_text_backend();
#endif
	canvas::set_text_backend(std::make_shared<tTVPGlyphwareTextBackend>(fallback, on));
#if ELEMENTS_USE_THORVG
	if (!on) TVPAddLog(TJS_W("Elements: text is drawn with ThorVG (-elementstext=thorvg)"));
#endif
}
//---------------------------------------------------------------------------

#else   // !KRKRZ_USE_GLYPHWARE
void TVPInstallElementsGlyphwareTextBackend() {}
#endif
