//---------------------------------------------------------------------------
// Elements のフォント登録・文字の配置・文字の寸法を glyphware で直接行う
// (GlyphwareElementsFonts.cpp)
//---------------------------------------------------------------------------
#ifndef GlyphwareElementsFontsH
#define GlyphwareElementsFontsH

#include <elements/support/canvas.hpp>
#include <elements/support/text_backend.hpp>

// canvas の状態のフォントで文字列 / フォントの寸法を測る。text_backend の
// measure_text / measure_font と同じ数字を返す。測れない (フォントの鍵が無い・
// 開けない) ときは false
bool TVPElementsGwMeasureText(const cycfi::elements::canvas::canvas_state& st, const char* utf8,
	cycfi::elements::text_metrics& out);
bool TVPElementsGwMeasureFont(const cycfi::elements::canvas::canvas_state& st,
	cycfi::elements::font_metrics& out);

#endif
