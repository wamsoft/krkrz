//---------------------------------------------------------------------------
//!@file Elements の図形を三角形に分ける (ElementsShapeMesh.h)
//---------------------------------------------------------------------------
#include "ElementsShapeMesh.h"
#include <algorithm>
#include <cmath>

namespace {

namespace vg = cycfi::elements::vg;
using path_ref = cycfi::elements::render_sink::path_ref;

struct P { float x, y; };

// パスを device 座標の折れ線にする。輪郭が 1 つでなければ false。
// 曲線の分け方は elements の soft_raster::flatten と同じ (制御点の折れ線の長さ 2px ごと)
bool Flatten(const path_ref& path, const vg::matrix& m, std::vector<P>& out, bool& closed)
{
	out.clear();
	closed = false;
	auto xf = [&m](const vg::point& p) -> P {
		return { m.e11 * p.x + m.e12 * p.y + m.e13, m.e21 * p.x + m.e22 * p.y + m.e23 };
	};
	size_t pi = 0;
	int subs = 0;
	P cur{ 0, 0 };
	for (size_t i = 0; i < path.ncmds; i++) {
		switch (path.cmds[i]) {
		case vg::path_command::MoveTo:
			if (pi >= path.npts) return false;
			if (++subs > 1) return false;
			cur = xf(path.pts[pi++]);
			out.push_back(cur);
			break;
		case vg::path_command::LineTo:
			if (pi >= path.npts) return false;
			if (out.empty()) { subs = 1; out.push_back(cur); }
			cur = xf(path.pts[pi++]);
			out.push_back(cur);
			break;
		case vg::path_command::CubicTo: {
			if (pi + 3 > path.npts) return false;
			if (out.empty()) { subs = 1; out.push_back(cur); }
			const P p0 = cur, p1 = xf(path.pts[pi]), p2 = xf(path.pts[pi + 1]), p3 = xf(path.pts[pi + 2]);
			pi += 3;
			const float len = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y)
				+ std::hypot(p3.x - p2.x, p3.y - p2.y);
			const int n = std::clamp(int(std::ceil(len / 2.0f)), 2, 64);
			for (int k = 1; k <= n; k++) {
				const float t = float(k) / n, u = 1 - t;
				const float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
				out.push_back({ a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y });
			}
			cur = p3;
			break;
		}
		case vg::path_command::Close:
			// 閉じたあとに何か続く形は扱わない
			if (i + 1 != path.ncmds) return false;
			closed = true;
			break;
		}
	}
	// 同じ点の連続を落とす
	std::vector<P> q;
	q.reserve(out.size());
	for (const P& p : out)
		if (q.empty() || std::fabs(p.x - q.back().x) > 1e-4f || std::fabs(p.y - q.back().y) > 1e-4f) q.push_back(p);
	if (q.size() > 2 && std::fabs(q.front().x - q.back().x) < 1e-4f && std::fabs(q.front().y - q.back().y) < 1e-4f) {
		q.pop_back();
		closed = true;
	}
	out.swap(q);
	return !out.empty();
}

// 凸な輪郭。各辺の外向きの法線と、頂点を外へ d ずらす向き (角の二等分) を持つ
struct Convex
{
	std::vector<P> p;
	std::vector<P> n;      // 辺 i (p[i] → p[i+1]) の外向きの単位法線
	std::vector<P> mv;     // 頂点 i を外へ 1 ずらす量 (n[i-1] と n[i] の両方から 1 離れる)
	float minWidth = 0;    // 輪郭の一番薄い向きの幅

	bool Build(const std::vector<P>& pts)
	{
		p = pts;
		const size_t N = p.size();
		if (N < 3) return false;
		double area = 0;
		for (size_t i = 0; i < N; i++) {
			const P& a = p[i]; const P& b = p[(i + 1) % N];
			area += double(a.x) * b.y - double(b.x) * a.y;
		}
		if (std::fabs(area) < 1e-3) return false;
		const float s = area > 0 ? 1.0f : -1.0f;
		n.resize(N);
		for (size_t i = 0; i < N; i++) {
			const P& a = p[i]; const P& b = p[(i + 1) % N];
			const float dx = b.x - a.x, dy = b.y - a.y, l = std::hypot(dx, dy);
			if (l <= 0) return false;
			n[i] = { s * dy / l, -s * dx / l };
		}
		// 凸か: 曲がる向きが全部同じで、ひと回りの曲がりが 360 度 (自己交差していない)
		double turn = 0;
		for (size_t i = 0; i < N; i++) {
			const P& n0 = n[(i + N - 1) % N]; const P& n1 = n[i];
			const float cr = n0.x * n1.y - n0.y * n1.x, dt = n0.x * n1.x + n0.y * n1.y;
			if (cr * s < -1e-4f) return false;
			turn += std::atan2(double(cr) * s, double(dt));
		}
		if (std::fabs(turn - 2 * 3.14159265358979) > 1e-2) return false;
		mv.resize(N);
		for (size_t i = 0; i < N; i++) {
			const P& n0 = n[(i + N - 1) % N]; const P& n1 = n[i];
			float mx = n0.x + n1.x, my = n0.y + n1.y;
			const float ml = std::hypot(mx, my);
			if (ml < 1e-6f) return false;
			mx /= ml; my /= ml;
			// 鋭い角で伸びすぎないように抑える (凸な輪郭の角は 180 度未満)
			const float c = std::max(mx * n1.x + my * n1.y, 0.25f);
			mv[i] = { mx / c, my / c };
		}
		// 一番薄い向きの幅: 各辺から一番遠い頂点までの距離の最小
		minWidth = 1e30f;
		for (size_t i = 0; i < N; i++) {
			float far = 0;
			for (size_t j = 0; j < N; j++) {
				const float d = -((p[j].x - p[i].x) * n[i].x + (p[j].y - p[i].y) * n[i].y);
				far = std::max(far, d);
			}
			minWidth = std::min(minWidth, far);
		}
		return true;
	}
	P Off(size_t i, float d) const { return { p[i].x + mv[i].x * d, p[i].y + mv[i].y * d }; }
	// 面取りの角: 頂点 i の手前の辺 / 先の辺の法線で d ずらした点
	P BevelIn(size_t i, float d) const { const P& nn = n[(i + p.size() - 1) % p.size()]; return { p[i].x + nn.x * d, p[i].y + nn.y * d }; }
	P BevelOut(size_t i, float d) const { return { p[i].x + n[i].x * d, p[i].y + n[i].y * d }; }
};

void AddVert(tTVPElementsShapeMesh& out, P p, float c)
{
	out.xy.push_back(p.x); out.xy.push_back(p.y); out.cov.push_back(c);
}

// 同じ頂点数の 2 つの輪 (base から N 個ずつ並ぶ a, b) の間を三角形で埋める
void Strip(tTVPElementsShapeMesh& out, uint32_t a, uint32_t b, uint32_t N)
{
	for (uint32_t i = 0; i < N; i++) {
		const uint32_t j = (i + 1) % N;
		const uint32_t t[6] = { a + i, b + i, b + j, a + i, b + j, a + j };
		out.idx.insert(out.idx.end(), t, t + 6);
	}
}

void Fan(tTVPElementsShapeMesh& out, uint32_t a, uint32_t N)
{
	for (uint32_t i = 1; i + 1 < N; i++) {
		const uint32_t t[3] = { a, a + i, a + i + 1 };
		out.idx.insert(out.idx.end(), t, t + 3);
	}
}

} // namespace

bool TVPElementsTessFill(const path_ref& path, const vg::matrix& m, tTVPElementsShapeMesh& out)
{
	out.clear();
	std::vector<P> pts;
	bool closed;
	if (!Flatten(path, m, pts, closed)) return false;
	Convex cv;
	if (!cv.Build(pts)) return false;
	// 内側へ 0.5 ずらしても形が残る太さが要る (細い形は CPU の被覆率のほうが正しい)
	if (cv.minWidth < 2.0f) return false;
	const uint32_t N = uint32_t(cv.p.size());
	for (uint32_t i = 0; i < N; i++) AddVert(out, cv.Off(i, -0.5f), 1.0f);
	for (uint32_t i = 0; i < N; i++) AddVert(out, cv.Off(i, 0.5f), 0.0f);
	Fan(out, 0, N);
	Strip(out, 0, N, N);
	return true;
}

bool TVPElementsTessStroke(const path_ref& path, const vg::matrix& m, float width, tTVPElementsShapeMesh& out)
{
	out.clear();
	std::vector<P> pts;
	bool closed;
	if (!Flatten(path, m, pts, closed)) return false;
	// 線の太さは変換の拡大率で (soft_raster と同じ)
	const float scale = std::sqrt(std::fabs(m.e11 * m.e22 - m.e12 * m.e21));
	float hw = 0.5f * width * scale;
	if (hw <= 0) return false;
	// 1 画素より細い線は 1 画素の線を薄くして描く (覆う面積がほぼ同じ)
	float k = 1.0f;
	if (hw < 0.5f) { k = hw * 2.0f; hw = 0.5f; }

	if (pts.size() == 2 && !closed) {
		// 線分 1 本。線端は四角 (端から太さの半分だけ伸ばす)
		const float dx = pts[1].x - pts[0].x, dy = pts[1].y - pts[0].y, l = std::hypot(dx, dy);
		if (l <= 0) return false;
		const P u{ dx / l, dy / l }, v{ -u.y, u.x };
		auto ring = [&](float e, float c) {
			const P a{ pts[0].x - u.x * e, pts[0].y - u.y * e }, b{ pts[1].x + u.x * e, pts[1].y + u.y * e };
			AddVert(out, { a.x + v.x * e, a.y + v.y * e }, c);
			AddVert(out, { b.x + v.x * e, b.y + v.y * e }, c);
			AddVert(out, { b.x - v.x * e, b.y - v.y * e }, c);
			AddVert(out, { a.x - v.x * e, a.y - v.y * e }, c);
		};
		ring(hw - 0.5f, k);
		ring(hw + 0.5f, 0.0f);
		Fan(out, 0, 4);
		Strip(out, 0, 4, 4);
		return true;
	}
	if (!closed || pts.size() < 3) return false;   // 折れ線の線は CPU へ
	Convex cv;
	if (!cv.Build(pts)) return false;
	// 内側の縁が反対側と重ならないこと
	if (cv.minWidth < 2.0f * hw + 2.0f) return false;
	const uint32_t N = uint32_t(cv.p.size());
	// 外側は面取り (角ごとに 2 点)、内側は角を合わせた 1 点を 2 つ並べて頂点数をそろえる
	auto outer = [&](float d, float c) {
		for (uint32_t i = 0; i < N; i++) { AddVert(out, cv.BevelIn(i, d), c); AddVert(out, cv.BevelOut(i, d), c); }
	};
	auto inner = [&](float d, float c) {
		for (uint32_t i = 0; i < N; i++) { const P q = cv.Off(i, d); AddVert(out, q, c); AddVert(out, q, c); }
	};
	outer(hw + 0.5f, 0.0f);
	outer(hw - 0.5f, k);
	inner(-hw + 0.5f, k);
	inner(-hw - 0.5f, 0.0f);
	const uint32_t R = 2 * N;
	Strip(out, 0, R, R);
	Strip(out, R, 2 * R, R);
	Strip(out, 2 * R, 3 * R, R);
	return true;
}
