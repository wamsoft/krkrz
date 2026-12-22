//---------------------------------------------------------------------------
// スクリーンカバー (Window.screenCover / Window.fadeScreenCover)
//
// ウィンドウ全体に単色を重ねる。描く位置は Elements の overlay より手前、
// デバッグ用の表示 (メモリ / パッドのオーバーレイ) より奥。レイヤではないので
// レイヤ経由の画面取得 (サムネイル等) には入らず、画面のキャプチャ
// (System.captureScreen / Agent.captureScreen) には見えているとおり入る。
//
// フェードはエンジンの時計 (TVPGetTickCount) で進めるので、スクリプトが重くても
// 描画のたびにその時点の不透明度で描かれる。フェードが終わると Window に
// onScreenCoverDone(opacity) を投げる。
//
// 状態はウィンドウごとにこのモジュールが持つ (キー = iTVPWindow*)。DrawDevice は
// 自分の Window (tTVPDrawDevice::Window) で引いて描く。
//
// 単色のほかに「今の画面の静止画」で覆える (Window.snapshotScreenCover)。静止画は
// 呼んだ時点の画面 (レイヤ + Elements の overlay。覆い自身とデバッグ用の表示は含まない) を
// DrawDevice がその場で描いて写したもので、DrawDevice が自分のテクスチャとして持つ。
// 不透明度が 0 になるか単色に戻すと捨てる (TVPScreenCoverWantsSnapshot が false になったら
// DrawDevice が解放する)。
//---------------------------------------------------------------------------
#ifndef ScreenCoverH
#define ScreenCoverH

#include "tjsTypes.h"

class iTVPWindow;
class tTJSNI_BaseWindow;

//! 描く色と不透明度 (描画側が使う)
struct tTVPScreenCoverPaint
{
	tjs_uint32 RGB;   //!< 0xRRGGBB
	tjs_uint8 Alpha;  //!< 0..255
	bool Snapshot;    //!< true なら色ではなく DrawDevice の静止画を Alpha で描く
};

//! 静止画で覆う機能を持つ DrawDevice が実装する (Window が dynamic_cast で探す)
class iTVPScreenCoverDevice
{
public:
	//! 今の画面 (レイヤ + Elements の overlay。覆いとデバッグ用の表示は除く) をその場で描いて
	//! 静止画として持つ。成功したら true
	virtual bool CaptureScreenCoverSnapshot() = 0;
protected:
	virtual ~iTVPScreenCoverDevice() {}
};

//! 静止画を持っていてよいか (false になったら DrawDevice は静止画を解放する)
bool TVPScreenCoverWantsSnapshot(iTVPWindow *window);

// ---- DrawDevice 側 ----

//! 今の時点で描くものがあれば true (Alpha > 0)
bool TVPGetScreenCoverPaint(iTVPWindow *window, tTVPScreenCoverPaint &out);

//! 覆いが見えているかフェード中なら true。毎フレーム描き直しが要るかの判定に使う
bool TVPIsScreenCoverActive(iTVPWindow *window);

// ---- Window 側 ----

//! 入力を止める指定があり、覆いが見えているかフェード中なら true
bool TVPIsScreenCoverBlockingInput(iTVPWindow *window);

//! 即時に設定する (フェード中なら打ち切る。完了イベントは出さない)。
//! 負の値の項目は変更しない
void TVPSetScreenCover(tTJSNI_BaseWindow *window, tjs_int64 rgb, tjs_int opacity, tjs_int blockInput);

//! 今の不透明度から opacity まで ms ミリ秒でフェードする。rgb が負なら色は変えない。
//! 終わると onScreenCoverDone(opacity) を投げる (ms <= 0 でも次のイベント処理で投げる)。
//! フェード中に呼ぶと、そのときの不透明度から新しいフェードを始める (前のフェードの完了イベントは出さない)
void TVPFadeScreenCover(tTJSNI_BaseWindow *window, tjs_int opacity, tjs_int ms, tjs_int64 rgb);

//! DrawDevice に静止画を撮らせ、それで覆う (不透明度 opacity、即時)。
//! DrawDevice が静止画に対応していない / 失敗したら false (状態は変えない)
bool TVPSnapshotScreenCover(tTJSNI_BaseWindow *window, tjs_int opacity);

//! 今の状態 (色 / 不透明度 / 入力を止めるか / フェード中か / 静止画か)
void TVPGetScreenCoverState(tTJSNI_BaseWindow *window, tjs_uint32 &rgb, tjs_int &opacity,
	bool &blockInput, bool &fading, bool &snapshot);

//! ウィンドウの破棄時に呼ぶ
void TVPRemoveScreenCover(tTJSNI_BaseWindow *window);

#endif
