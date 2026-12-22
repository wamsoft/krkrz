//---------------------------------------------------------------------------
//!@file Elements ダイアログ: 描画命令を受けて GPU で描く描画アダプタの口
//---------------------------------------------------------------------------
// iTVPDialogRenderer (画素を受けて貼る) を実装した描画アダプタのうち、Elements の
// 描画命令をそのまま受けて自分で描けるもの (GPU モードなど) が併せて実装する。
// manager は dynamic_cast で見つけ、見つかれば画素を作らずに命令を渡す
// (doc/ElementsVectorRendering.md §4)。本体の中だけの口 (tp_stub には出さない)。
//
// 同じ layer で AcquireBuffer (画素の経路) と BeginLayerSink (命令の経路) を
// 切り替えてよい。切り替えたときは前の経路の中身を捨てる (manager は全面を
// 描き直す)。PresentOverlay / ReleaseLayer はどちらの経路の layer にも効く。
//---------------------------------------------------------------------------
#ifndef ELEMENTS_DIALOG_SINK_RENDERER_H
#define ELEMENTS_DIALOG_SINK_RENDERER_H

namespace cycfi { namespace elements { class render_sink; } }

class iTVPDialogSinkRenderer
{
public:
	virtual ~iTVPDialogSinkRenderer() = default;

	//! layer の描画先 (w x h px) へ描く受け口を返す。使えなければ nullptr
	//! (manager は画素の経路で描く)。描画先を作り直した (大きさが変わった・画素の
	//! 経路から切り替えた) ときは fresh を true にする (中身が無いので全面を描く)
	virtual cycfi::elements::render_sink* BeginLayerSink(const void* layer, int w, int h,
	                                                    bool& fresh) = 0;
	//! 受け取った命令を描画先へ描き終える (PresentOverlay より前に呼ぶ)
	virtual void EndLayerSink(const void* layer) = 0;
};

#endif
