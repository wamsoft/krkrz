//---------------------------------------------------------------------------
//!@file Elements の図形を三角形に分ける (GPU 版の描画命令の受け口が使う)
//---------------------------------------------------------------------------
// Elements の描画命令 (render_sink::fill / stroke のパス) のうち、凸な 1 つの輪郭の塗り
// (角丸矩形・円・楕円・矩形) と、その輪郭線・線分 1 本の線を、縁のなめらかさ付きの三角形に
// する。縁は 1 画素の帯 (内側 0.5 画素で被覆率 1、外側 0.5 画素で 0) で、まっすぐな縁なら
// CPU の被覆率 (画素の箱で覆う面積) と同じになる。曲線の折れ線への分け方も CPU の描画
// (elements の soft_raster) と同じにしてある。
//
// 描画の仕組み (SDL_GPU / OpenGL ES) には依らない。頂点ごとの被覆率を出すだけで、色や
// テクスチャ座標は呼び出し側が付ける。扱えない形 (凹んだ形・穴の開いた形・細すぎる形・
// 折れ線の線) は false を返すので、呼び出し側は CPU の描画へ回す。
//---------------------------------------------------------------------------
#ifndef ELEMENTS_SHAPE_MESH_H
#define ELEMENTS_SHAPE_MESH_H

#include <elements/support/render_sink.hpp>
#include <cstdint>
#include <vector>

struct tTVPElementsShapeMesh
{
	std::vector<float> xy;          //!< 頂点の device 座標 (x, y の組)
	std::vector<float> cov;         //!< 頂点の被覆率 (0〜1)
	std::vector<std::uint32_t> idx; //!< 三角形の列 (この中の頂点番号)
	void clear() { xy.clear(); cov.clear(); idx.clear(); }
};

//! 塗り。凸な 1 つの閉じた輪郭だけ
bool TVPElementsTessFill(const cycfi::elements::render_sink::path_ref& path,
	const cycfi::elements::vg::matrix& m, tTVPElementsShapeMesh& out);

//! 線 (太さは user 単位)。凸な 1 つの閉じた輪郭の輪郭線 (角は面取り) と、線分 1 本 (線端は四角)
bool TVPElementsTessStroke(const cycfi::elements::render_sink::path_ref& path,
	const cycfi::elements::vg::matrix& m, float width, tTVPElementsShapeMesh& out);

#endif
