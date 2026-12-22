//---------------------------------------------------------------------------
//!@file Elements の描画命令を 2D メッシュに積む受け口 (GPU 版の共通部分)
//---------------------------------------------------------------------------
// GPU モード (sdl3/visual/SDLGpuDialogRenderer) と OpenGL ES (common/visual/opengl/
// OGLDialogRenderer) の描画アダプタが共有する。描画の仕組みに依るのはテクスチャの
// 作成・転送 (iTVPElementsMeshTextures) と、積んだメッシュを描くところだけ。
// 設計は doc/ElementsVectorRendering.md §4。
//---------------------------------------------------------------------------
#ifndef ELEMENTS_MESH_SINK_H
#define ELEMENTS_MESH_SINK_H

#include "GpuPluginIntf.h"
#include "elements/ElementsShapeMesh.h"
#include <elements/support/render_sink.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

//! 2D メッシュのテクスチャ (画素は前乗算の BGRA。メモリ上 B,G,R,A)
class iTVPElementsMeshTextures
{
public:
	virtual ~iTVPElementsMeshTextures() = default;
	virtual void* Create(uint32_t w, uint32_t h) = 0;
	virtual void Update(void* tex, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
	                    const uint32_t* pixels, int pitch) = 0;
	virtual void Release(void* tex) = 0;
};

//---------------------------------------------------------------------------
// 命令を 2D メッシュに積む受け口
//
// 1 フレームぶんの命令を頂点 / 項目の列にためて、Finish のあと描画アダプタが
// 2D メッシュの描画 1 回 (GPU モードは kzgpu の Mesh2DRenderer、OpenGL ES は
// GLMesh2D) にまとめて描く。テクスチャの作成と転送は iTVPElementsMeshTextures 越し。
//   - 画像 (draw_bitmap: 文字・画像・受け口が描けなかった図形を CPU で描いたもの) は
//     アトラス (2048x2048 のテクスチャを必要なだけ) へ詰めて四角形で貼る。
//     アトラスの左上 4x4 は白で、単色の塗りもここを引くので、塗りと画像が交互に
//     来ても項目が分かれない
//   - 塗りと線は、凸な形なら縁のなめらかさ付きの三角形 (ElementsShapeMesh) で描く。
//     単色は頂点色、線形グラデーションは色表を 1 行の画像にしてアトラスから引く。
//     描けない形 (凹んだ形・放射グラデーションなど) は false を返して canvas に
//     画像で渡し直してもらう (§9.4)
//   - クリア (透明で置き換え) は合成しない項目。全面のクリアが最初に来たらパスの
//     クリアにする
// 座標は描画先の画素 (左上原点)。書いてよい範囲 (clip) は、四角形は CPU で切って
// 守り、三角形の形ははみ出すときだけ項目ごとの切り抜きを使う。
//---------------------------------------------------------------------------
class tTVPElementsMeshSink : public cycfi::elements::render_sink
{
public:
	//! rectClear: 描く側が ClearRect (最初に来た一部分のクリア) を扱う
	explicit tTVPElementsMeshSink(iTVPElementsMeshTextures* tex, bool rectClear = false)
		: Tex(tex), RectClear(rectClear) {}
	~tTVPElementsMeshSink() override
	{
		for (auto& p : Pages) Tex->Release(p.tex);
		for (auto& p : CachePages) Tex->Release(p.tex);
	}

	//! w x h の描画先へ描く 1 フレームを始める
	void BeginLayer(int w, int h)
	{
		W = w; H = h;
		Pos.clear(); Uv.clear(); Col.clear(); Idx.clear(); Items.clear();
		ClearAllFlag = false;
		HasClearRect = false;
		PageUsed = 0;
		for (auto& p : Pages) { p.x = WhiteSize + 1; p.y = 0; p.shelfH = WhiteSize + 1; }
		if (CacheReset) {
			// 覚えた画像のアトラスが埋まったので最初から詰め直す (前のフレームの描画は
			// 送り済みなので、ここで上書きしてよい)
			Cache.clear();
			for (auto& p : CachePages) p.ResetShelves();
			CacheReset = false;
		}
	}

	//! 積み終えた: 画像をテクスチャへ送る。このあと ClearAll / HasItems / GetBatch で描く
	void Finish()
	{
		UploadCache();
		// 画像はページごとに 1 回でまとめて送る (送るたびに固定の手間がかかる)
		for (auto& pg : Pages) {
			if (pg.dx0 < pg.dx1 && pg.dy0 < pg.dy1)
				Tex->Update(pg.tex, (uint32_t)pg.dx0, (uint32_t)pg.dy0,
				            (uint32_t)(pg.dx1 - pg.dx0), (uint32_t)(pg.dy1 - pg.dy0),
				            &pg.staging[(size_t)pg.dy0 * PageSize + pg.dx0], PageSize * 4);
			pg.dx0 = pg.dy0 = PageSize; pg.dx1 = pg.dy1 = 0;
		}
	}
	//! 描画先を透明で塗りつぶしてから描く (全面のクリアが最初に来た)
	bool ClearAll() const { return ClearAllFlag; }
	//! 描く前に透明で塗りつぶす範囲 (rectClear のときだけ。左上原点)。無ければ nullptr
	const cycfi::elements::detail::soft_rect* ClearRect() const { return HasClearRect ? &ClearRectArea : nullptr; }
	bool HasItems() const { return !Items.empty(); }
	//! 積んだ 2D メッシュ (描画先の画素の座標、行列は単位)
	void GetBatch(tTVPGpuMesh2DBatch& b) const
	{
		b = {};
		b.size = sizeof(b);
		b.itemSize = sizeof(tTVPGpuMesh2DItem);
		b.matrix[0] = 1; b.matrix[3] = 1;
		b.opacity = 1.0f;
		b.positions = Pos.data();
		b.texCoords = Uv.data();
		b.colors = Col.data();
		b.vertexCount = (tjs_uint32)(Pos.size() / 2);
		b.indices = Idx.data();
		b.indexCount = (tjs_uint32)Idx.size();
		b.items = Items.data();
		b.itemCount = (tjs_uint32)Items.size();
	}

	bool fill(path_ref const& path, cycfi::elements::vg::matrix const& m, paint const& p,
	          bool even_odd, cycfi::elements::detail::soft_rect const& clip) override
	{
		(void)even_odd;   // 扱うのは凸な輪郭 1 つだけなので塗りの規則で変わらない
		if (p.gradient && p.gradient->radial) return false;
		float x0, y0, x1, y1;
		auto whole = [](float v) { return std::fabs(v - std::round(v)) < 1e-3f; };
		if (p.gradient || m.e12 != 0 || m.e21 != 0 || !AxisRect(path, m, x0, y0, x1, y1)
		    || !whole(x0) || !whole(y0) || !whole(x1) || !whole(y1)) {
			// 画素の境目にそろった矩形以外: 凸な形なら縁のなめらかさ付きの三角形で
			if (!TVPElementsTessFill(path, m, Shape)) return false;
			return EmitShape(p, clip);
		}
		int ix0 = std::max((int)std::lround(x0), clip.x0), iy0 = std::max((int)std::lround(y0), clip.y0);
		int ix1 = std::min((int)std::lround(x1), clip.x1), iy1 = std::min((int)std::lround(y1), clip.y1);
		if (ix0 >= ix1 || iy0 >= iy1 || !p.a) return true;
		auto pm = [&](uint8_t c) { return (uint32_t)((c * p.a + 127) / 255); };
		const uint32_t col = pm(p.r) | (pm(p.g) << 8) | (pm(p.b) << 16) | ((uint32_t)p.a << 24);
		const int page = EnsurePage(0);
		if (page < 0) return false;
		const float wc = (WhiteSize * 0.5f) / PageSize;
		Quad((float)ix0, (float)iy0, (float)ix1, (float)iy1, wc, wc, wc, wc, col,
		     TVP_MESH2D_BLEND_PREMULTIPLIED, Pages[page].tex, true);
		return true;
	}

	bool stroke(path_ref const& path, cycfi::elements::vg::matrix const& m, float width, paint const& p,
	            cycfi::elements::detail::soft_rect const& clip) override
	{
		if (p.gradient && p.gradient->radial) return false;
		if (!TVPElementsTessStroke(path, m, width, Shape)) return false;
		return EmitShape(p, clip);
	}

	void draw_bitmap(std::uint32_t const* pixels, int w, int h, int stride, int x, int y) override
	{
		// アトラスへ詰める大きさに分けて貼る
		const int tile = PageSize / 2;
		for (int ty = 0; ty < h; ty += tile) {
			for (int tx = 0; tx < w; tx += tile) {
				const int cw = std::min(tile, w - tx), ch = std::min(tile, h - ty);
				int page, ax, ay;
				if (!Alloc(cw, ch, page, ax, ay)) return;
				Page& pg = Pages[page];
				for (int yy = 0; yy < ch; yy++)
					std::memcpy(&pg.staging[(size_t)(ay + yy) * PageSize + ax],
					            pixels + (size_t)(ty + yy) * stride + tx, (size_t)cw * 4);
				pg.dx0 = std::min(pg.dx0, ax); pg.dy0 = std::min(pg.dy0, ay);
				pg.dx1 = std::max(pg.dx1, ax + cw); pg.dy1 = std::max(pg.dy1, ay + ch);
				const float s = 1.0f / PageSize;
				Quad((float)(x + tx), (float)(y + ty), (float)(x + tx + cw), (float)(y + ty + ch),
				     ax * s, ay * s, (ax + cw) * s, (ay + ch) * s, 0xffffffffu,
				     TVP_MESH2D_BLEND_PREMULTIPLIED, Pages[page].tex);
			}
		}
	}

	// 中身の変わらない画像 (文字の行など)。id ごとにアトラス (フレームをまたいで持つ) に
	// 置いておき、初めての画像だけ送る
	bool draw_image(std::uint64_t id, std::uint32_t const* pixels, int w, int h, int stride,
	                int x, int y, std::uint8_t alpha, cycfi::elements::detail::soft_rect const& clip) override
	{
		if (w <= 0 || h <= 0 || w > CachePageSize || h > CachePageSize / 4) return false;
		auto it = Cache.find(id);
		if (it == Cache.end()) {
			CacheEntry e;
			if (!CacheAlloc(w, h, e)) return false;   // 埋まった: 今回は画像の経路で描く
			CachePage& pg = CachePages[e.page];
			Pending& pd = pg.pending.emplace_back();
			pd.x = e.x; pd.y = e.y; pd.w = w; pd.h = h;
			pd.pixels.resize((size_t)w * h);
			for (int yy = 0; yy < h; yy++)
				std::memcpy(&pd.pixels[(size_t)yy * w], pixels + (size_t)yy * stride, (size_t)w * 4);
			it = Cache.emplace(id, e).first;
		}
		const CacheEntry& e = it->second;
		const int x0 = std::max({ x, clip.x0, 0 }), y0 = std::max({ y, clip.y0, 0 });
		const int x1 = std::min({ x + w, clip.x1, W }), y1 = std::min({ y + h, clip.y1, H });
		if (x0 >= x1 || y0 >= y1 || !alpha) return true;
		const float s = 1.0f / CachePageSize;
		const uint32_t a = alpha;
		Quad((float)x0, (float)y0, (float)x1, (float)y1,
		     (e.x + x0 - x) * s, (e.y + y0 - y) * s, (e.x + x1 - x) * s, (e.y + y1 - y) * s,
		     a | (a << 8) | (a << 16) | (a << 24), TVP_MESH2D_BLEND_PREMULTIPLIED, CachePages[e.page].tex);
		return true;
	}

	void clear(cycfi::elements::detail::soft_rect const& r) override
	{
		const int x0 = std::max(r.x0, 0), y0 = std::max(r.y0, 0);
		const int x1 = std::min(r.x1, W), y1 = std::min(r.y1, H);
		if (x0 >= x1 || y0 >= y1) return;
		if (Items.empty() && x0 == 0 && y0 == 0 && x1 == W && y1 == H) {
			ClearAllFlag = true;   // パスを開くときのクリアで済ませる
			return;
		}
		if (RectClear && Items.empty() && !ClearAllFlag && !HasClearRect) {
			// 部分再描画の最初のクリア。四角形で描くと合成の切り替えで項目が分かれる
			ClearRectArea = { x0, y0, x1, y1 };
			HasClearRect = true;
			return;
		}
		Quad((float)x0, (float)y0, (float)x1, (float)y1, 0, 0, 0, 0, 0u,
		     TVP_MESH2D_BLEND_OPAQUE, nullptr);
	}

private:
	static constexpr int PageSize = 2048;
	static constexpr int WhiteSize = 4;
	struct Page
	{
		void* tex = nullptr;
		int x = 0, y = 0, shelfH = 0;           //!< 棚詰めの位置
		std::vector<uint32_t> staging;          //!< 書き込み待ちの画素 (テクスチャと同じ大きさ)
		int dx0 = PageSize, dy0 = PageSize, dx1 = 0, dy1 = 0;   //!< このフレームで書いた範囲
	};

	// 覚えた画像のアトラス。棚詰めで、送るのは «前回送った位置より後» の範囲だけ
	// (前の画像の上を書き直さない)。埋まったら次のフレームの頭で全部捨てて詰め直す
	static constexpr int CachePageSize = 2048;
	static constexpr int MaxCachePages = 2;
	struct Pending { int x, y, w, h; std::vector<uint32_t> pixels; };
	struct CachePage
	{
		void* tex = nullptr;
		int x = 0, y = 0, shelfH = 0;           //!< 棚詰めの位置
		int markX = 0, markY = 0;               //!< 前回送った時点の位置 (この棚の markX から右と、下の棚が新しい)
		std::vector<Pending> pending;           //!< まだ送っていない画像
		// 左上は白 (塗りの項目をここからも引けるように。アトラスと同じ位置・同じ大きさ)
		void ResetShelves() { x = markX = WhiteSize + 1; y = markY = 0; shelfH = WhiteSize + 1; pending.clear(); }
	};
	struct CacheEntry { int page = 0, x = 0, y = 0; };
	std::vector<CachePage> CachePages;
	std::unordered_map<std::uint64_t, CacheEntry> Cache;
	bool CacheReset = false;
	std::vector<uint32_t> UploadBuf;

	bool CacheAlloc(int w, int h, CacheEntry& e)
	{
		for (size_t i = 0;; i++) {
			if (i == CachePages.size()) {
				if ((int)i >= MaxCachePages) { CacheReset = true; return false; }
				CachePage p;
				p.tex = Tex->Create(CachePageSize, CachePageSize);
				if (!p.tex) { CacheReset = true; return false; }
				const std::vector<uint32_t> white(WhiteSize * WhiteSize, 0xffffffffu);
				Tex->Update(p.tex, 0, 0, WhiteSize, WhiteSize, white.data(), WhiteSize * 4);
				p.ResetShelves();
				CachePages.push_back(std::move(p));
			}
			CachePage& p = CachePages[i];
			int px = p.x, py = p.y, sh = p.shelfH;
			if (px + w > CachePageSize) { py += sh; px = 0; sh = 0; }
			if (py + h > CachePageSize) continue;   // このページは埋まった
			e.page = (int)i; e.x = px; e.y = py;
			p.x = px + w + 1; p.y = py; p.shelfH = std::max(sh, h + 1);
			return true;
		}
	}

	// まだ送っていない画像を、ページごとに «前回の棚の残り» と «その下の棚» の 2 つの
	// 矩形にまとめて送る (どちらも前に置いた画像とは重ならない)
	void UploadCache()
	{
		for (auto& p : CachePages) {
			if (p.pending.empty()) continue;
			auto upload = [&](bool sameShelf) {
				int x0 = CachePageSize, y0 = CachePageSize, x1 = 0, y1 = 0;
				for (const Pending& pd : p.pending) {
					if ((pd.y == p.markY) != sameShelf) continue;
					x0 = std::min(x0, pd.x); y0 = std::min(y0, pd.y);
					x1 = std::max(x1, pd.x + pd.w); y1 = std::max(y1, pd.y + pd.h);
				}
				if (x0 >= x1 || y0 >= y1) return;
				const int bw = x1 - x0, bh = y1 - y0;
				UploadBuf.assign((size_t)bw * bh, 0u);
				for (const Pending& pd : p.pending) {
					if ((pd.y == p.markY) != sameShelf) continue;
					for (int yy = 0; yy < pd.h; yy++)
						std::memcpy(&UploadBuf[(size_t)(pd.y - y0 + yy) * bw + (pd.x - x0)],
						            &pd.pixels[(size_t)yy * pd.w], (size_t)pd.w * 4);
				}
				Tex->Update(p.tex, (uint32_t)x0, (uint32_t)y0, (uint32_t)bw, (uint32_t)bh,
				                   UploadBuf.data(), bw * 4);
			};
			upload(true);
			upload(false);
			p.pending.clear();
			p.markX = p.x; p.markY = p.y;
		}
	}

	iTVPElementsMeshTextures* Tex;
	int W = 0, H = 0;
	bool ClearAllFlag = false;
	bool RectClear = false, HasClearRect = false;
	cycfi::elements::detail::soft_rect ClearRectArea = {};
	bool LastSolid = false;   //!< 最後の項目が左上の白しか引いていない (テクスチャを選び直せる)
	std::vector<Page> Pages;
	int PageUsed = 0;
	std::vector<float> Pos, Uv;
	std::vector<uint32_t> Col, Idx;
	std::vector<tTVPGpuMesh2DItem> Items;
	tTVPElementsShapeMesh Shape;

	// i 枚目のアトラスを用意する (左上 4x4 は白)。失敗は -1
	int EnsurePage(int i)
	{
		while ((int)Pages.size() <= i) {
			Page p;
			p.tex = Tex->Create(PageSize, PageSize);
			if (!p.tex) return -1;
			std::vector<uint32_t> white(WhiteSize * WhiteSize, 0xffffffffu);
			Tex->Update(p.tex, 0, 0, WhiteSize, WhiteSize, white.data(), WhiteSize * 4);
			p.x = WhiteSize + 1; p.y = 0; p.shelfH = WhiteSize + 1;
			p.staging.resize((size_t)PageSize * PageSize);
			// まとめて送る範囲が左上にかかっても白が残るように、手元の写しにも白を置く
			for (int y = 0; y < WhiteSize; y++)
				for (int x = 0; x < WhiteSize; x++) p.staging[(size_t)y * PageSize + x] = 0xffffffffu;
			Pages.push_back(std::move(p));
		}
		return i;
	}

	// アトラスに w x h の場所を取る (棚詰め。間を 1 画素空ける)
	bool Alloc(int w, int h, int& page, int& ax, int& ay)
	{
		for (;;) {
			if (EnsurePage(PageUsed) < 0) return false;
			Page& p = Pages[PageUsed];
			// 棚の幅は描画先の幅まで (まとめて送る範囲が画面の大きさ程度で収まる)
			const int shelfW = std::min(PageSize, std::max(W, PageSize / 2));
			if (p.x + w > shelfW) { p.y += p.shelfH; p.x = 0; p.shelfH = 0; }
			if (p.y + h <= PageSize) {
				page = PageUsed; ax = p.x; ay = p.y;
				p.x += w + 1;
				p.shelfH = std::max(p.shelfH, h + 1);
				return true;
			}
			PageUsed++;
			if (PageUsed > 16) return false;   // 1 フレームでこれを超えることは無いはず
		}
	}

	void Quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
	          uint32_t col, uint32_t blend, void* tex, bool solid = false)
	{
		BeginItem(blend, tex, nullptr, solid);
		const uint32_t base = (uint32_t)(Pos.size() / 2);
		const float px[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };
		const float uv[8] = { u0, v0, u1, v0, u1, v1, u0, v1 };
		Pos.insert(Pos.end(), px, px + 8);
		Uv.insert(Uv.end(), uv, uv + 8);
		for (int i = 0; i < 4; i++) Col.push_back(col);
		const uint32_t id[6] = { base, base + 1, base + 2, base, base + 2, base + 3 };
		Idx.insert(Idx.end(), id, id + 6);
		Items.back().indexCount += 6;
	}

	// 項目をそろえる (合成・テクスチャ・切り抜きが前と同じなら続けて積む)
	// solid: 左上の白しか引かない塗り。白はどのアトラスでも同じ位置にあるので、前後の
	// 項目のテクスチャに合わせて 1 つにまとめる
	void BeginItem(uint32_t blend, void* tex, const cycfi::elements::detail::soft_rect* clip, bool solid)
	{
		const uint32_t flags = clip ? TVP_MESH2D_FLAG_CLIP : 0;
		if (!Items.empty()) {
			tTVPGpuMesh2DItem& b = Items.back();
			if (b.blend == blend && (b.texture == tex || solid || LastSolid) && b.flags == flags && b.texture
			    && (!clip || (b.clip[0] == clip->x0 && b.clip[1] == clip->y0
			                  && b.clip[2] == clip->x1 && b.clip[3] == clip->y1))) {
				if (!solid) { b.texture = tex; LastSolid = false; }
				return;
			}
		}
		tTVPGpuMesh2DItem it = {};
		it.type = TVP_MESH2D_ITEM_DRAW;
		it.flags = flags;
		it.texture = tex;
		it.blend = blend;
		it.stencil = TVP_MESH2D_STENCIL_NONE;
		it.firstIndex = (uint32_t)Idx.size();
		it.colorScale = 1.0f;
		it.alphaMul = 1.0f;
		if (clip) {
			it.clip[0] = (float)clip->x0; it.clip[1] = (float)clip->y0;
			it.clip[2] = (float)clip->x1; it.clip[3] = (float)clip->y1;
		}
		Items.push_back(it);
		LastSolid = solid;
	}

	// Shape (被覆率付きの三角形) を積む。単色は頂点色 (前乗算 × 被覆率) で、線形の
	// グラデーションは色表を 1 行の画像にしてアトラスに置き、位置から求めた横座標で引く
	bool EmitShape(paint const& p, cycfi::elements::detail::soft_rect const& clip)
	{
		const size_t nv = Shape.cov.size();
		if (!nv) return true;
		float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
		for (size_t i = 0; i < nv; i++) {
			bx0 = std::min(bx0, Shape.xy[i * 2]); bx1 = std::max(bx1, Shape.xy[i * 2]);
			by0 = std::min(by0, Shape.xy[i * 2 + 1]); by1 = std::max(by1, Shape.xy[i * 2 + 1]);
		}
		if (bx1 <= clip.x0 || bx0 >= clip.x1 || by1 <= clip.y0 || by0 >= clip.y1) return true;
		const bool needClip = bx0 < clip.x0 || by0 < clip.y0 || bx1 > clip.x1 || by1 > clip.y1;
		const cycfi::elements::detail::soft_gradient* g = p.gradient;
		int page;
		float u0 = 0, v0 = 0, ut = 0;   // 色表: u = u0 + t * ut
		if (g) {
			// 範囲外の t は端の色 (CPU の色表の引き方と同じ)。行の両端に端の色を伸ばして置く
			float tmin = 1e30f, tmax = -1e30f;
			for (size_t i = 0; i < nv; i++) {
				const float t = g->gx * Shape.xy[i * 2] + g->gy * Shape.xy[i * 2 + 1] + g->g0;
				tmin = std::min(tmin, t); tmax = std::max(tmax, t);
			}
			const int padL = int(std::ceil(std::max(0.0f, -tmin) * 255.0f)) + 1;
			const int padR = int(std::ceil(std::max(0.0f, tmax - 1.0f) * 255.0f)) + 1;
			const int sw = padL + 256 + padR;
			if (sw > PageSize / 2) return false;
			int ax, ay;
			if (!Alloc(sw, 1, page, ax, ay)) return false;
			Page& pg = Pages[page];
			uint32_t* row = &pg.staging[(size_t)ay * PageSize + ax];
			for (int i = 0; i < sw; i++) row[i] = g->lut[std::clamp(i - padL, 0, 255)];
			pg.dx0 = std::min(pg.dx0, ax); pg.dy0 = std::min(pg.dy0, ay);
			pg.dx1 = std::max(pg.dx1, ax + sw); pg.dy1 = std::max(pg.dy1, ay + 1);
			u0 = (ax + padL + 0.5f) / PageSize;
			ut = 255.0f / PageSize;
			v0 = (ay + 0.5f) / PageSize;
		} else {
			page = EnsurePage(0);
			if (page < 0) return false;
			u0 = v0 = (WhiteSize * 0.5f) / PageSize;
		}
		if (!g && !p.a) return true;
		BeginItem(TVP_MESH2D_BLEND_PREMULTIPLIED, Pages[page].tex, needClip ? &clip : nullptr, !g);
		const uint32_t base = (uint32_t)(Pos.size() / 2);
		const float pa = p.a / 255.0f;
		for (size_t i = 0; i < nv; i++) {
			const float x = Shape.xy[i * 2], y = Shape.xy[i * 2 + 1], c = Shape.cov[i];
			Pos.push_back(x); Pos.push_back(y);
			if (g) {
				Uv.push_back(u0 + (g->gx * x + g->gy * y + g->g0) * ut); Uv.push_back(v0);
				const uint32_t k = (uint32_t)std::lround(c * 255.0f);
				Col.push_back(k | (k << 8) | (k << 16) | (k << 24));
			} else {
				Uv.push_back(u0); Uv.push_back(v0);
				const float f = pa * c;
				const uint32_t r = (uint32_t)std::lround(p.r * f), gg = (uint32_t)std::lround(p.g * f);
				const uint32_t b = (uint32_t)std::lround(p.b * f), a = (uint32_t)std::lround(p.a * c);
				Col.push_back(r | (gg << 8) | (b << 16) | (a << 24));
			}
		}
		for (uint32_t id : Shape.idx) Idx.push_back(base + id);
		Items.back().indexCount += (uint32_t)Shape.idx.size();
		return true;
	}

	// パスが軸に沿った矩形 1 つなら device 座標の範囲を返す
	static bool AxisRect(path_ref const& path, cycfi::elements::vg::matrix const& m,
	                     float& x0, float& y0, float& x1, float& y1)
	{
		using pc = cycfi::elements::vg::path_command;
		size_t n = path.ncmds;
		if (n && path.cmds[n - 1] == pc::Close) n--;
		if (n != 4 && n != 5) return false;
		if (path.cmds[0] != pc::MoveTo) return false;
		for (size_t i = 1; i < n; i++) if (path.cmds[i] != pc::LineTo) return false;
		if (path.npts < n) return false;
		float xs[5], ys[5];
		for (size_t i = 0; i < n; i++) {
			xs[i] = m.e11 * path.pts[i].x + m.e13;
			ys[i] = m.e22 * path.pts[i].y + m.e23;
		}
		if (n == 5 && (xs[4] != xs[0] || ys[4] != ys[0])) return false;
		// 4 隅が順に辺でつながっていて、各辺が縦か横
		for (int i = 0; i < 4; i++) {
			const int j = (i + 1) & 3;
			if (xs[i] != xs[j] && ys[i] != ys[j]) return false;
		}
		x0 = std::min({ xs[0], xs[1], xs[2], xs[3] }); x1 = std::max({ xs[0], xs[1], xs[2], xs[3] });
		y0 = std::min({ ys[0], ys[1], ys[2], ys[3] }); y1 = std::max({ ys[0], ys[1], ys[2], ys[3] });
		// 4 隅が矩形の角に乗っていること
		for (int i = 0; i < 4; i++)
			if ((xs[i] != x0 && xs[i] != x1) || (ys[i] != y0 && ys[i] != y1)) return false;
		return x1 > x0 && y1 > y0;
	}
};

#endif
