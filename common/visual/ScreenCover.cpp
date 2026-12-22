//---------------------------------------------------------------------------
// スクリーンカバー (ScreenCover.h を参照)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include <vector>

#include "ScreenCover.h"
#include "WindowIntf.h"
#include "EventIntf.h"
#include "TickCount.h"
#include "DrawDevice.h"

namespace {

struct tState
{
	tTJSNI_BaseWindow *Owner = nullptr;
	iTVPWindow *Key = nullptr;
	tjs_uint32 RGB = 0x000000;
	double From = 0.0;      // フェード開始時の不透明度 (0..255)
	double To = 0.0;        // 目標 (フェードしていないときは今の値)
	tjs_uint64 Start = 0;   // フェード開始時刻 (ms)
	tjs_uint32 Duration = 0;
	bool Fading = false;
	bool DonePending = false; // フェード完了を通知する
	bool BlockInput = false;
	bool Snapshot = false;    // 色ではなく DrawDevice の静止画で覆う
};

std::vector<tState> GStates;

tState *Find(iTVPWindow *key)
{
	for (auto &s : GStates) if (s.Key == key) return &s;
	return nullptr;
}

double CurrentOpacity(const tState &s, tjs_uint64 now)
{
	if (!s.Fading) return s.To;
	if (s.Duration == 0 || now >= s.Start + s.Duration) return s.To;
	const double t = (double)(now - s.Start) / (double)s.Duration;
	return s.From + (s.To - s.From) * t;
}

tjs_uint8 ToAlpha(double v)
{
	if (v <= 0.0) return 0;
	if (v >= 255.0) return 255;
	return (tjs_uint8)(v + 0.5);
}

// フェードを進め、終わったら完了イベントを投げる。フェード中と、見えている間は
// 毎フレーム描き直しを頼む (SDL 版は更新要求が無いと Show が呼ばれないため)
class tHook : public tTVPContinuousEventCallbackIntf
{
public:
	bool Installed = false;

	void TJS_INTF_METHOD OnContinuousCallback(tjs_uint64 tick) override
	{
		const tjs_uint64 now = TVPGetTickCount();
		for (auto &s : GStates) {
			if (s.Fading) {
				s.Owner->RequestUpdate();
				if (s.Duration == 0 || now >= s.Start + s.Duration) {
					s.Fading = false;
					s.From = s.To;
					s.DonePending = true;
					// 消えきったら静止画は要らない (次の描画で DrawDevice が解放する)
					if (ToAlpha(s.To) == 0 && s.Snapshot) { s.Snapshot = false; s.Owner->RequestUpdate(); }
				}
			}
			if (s.DonePending) {
				s.DonePending = false;
				iTJSDispatch2 *obj = s.Owner->GetOwnerNoAddRef();
				if (obj) {
					static ttstr eventname(TJS_W("onScreenCoverDone"));
					tTJSVariant arg((tjs_int)ToAlpha(s.To));
					TVPPostEvent(obj, obj, eventname, 0, TVP_EPT_POST, 1, &arg);
				}
			}
		}
	}
};

tHook GHook;

void EnsureHook()
{
	if (GHook.Installed) return;
	TVPAddContinuousEventHook(&GHook);
	GHook.Installed = true;
}

tState &Get(tTJSNI_BaseWindow *window)
{
	iTVPWindow *key = window;
	if (tState *s = Find(key)) return *s;
	tState s;
	s.Owner = window;
	s.Key = key;
	GStates.push_back(s);
	EnsureHook();
	return GStates.back();
}

} // namespace

//---------------------------------------------------------------------------
bool TVPGetScreenCoverPaint(iTVPWindow *window, tTVPScreenCoverPaint &out)
{
	const tState *s = Find(window);
	if (!s) return false;
	out.RGB = s->RGB & 0xffffff;
	out.Alpha = ToAlpha(CurrentOpacity(*s, TVPGetTickCount()));
	out.Snapshot = s->Snapshot;
	return out.Alpha != 0;
}
//---------------------------------------------------------------------------
bool TVPScreenCoverWantsSnapshot(iTVPWindow *window)
{
	const tState *s = Find(window);
	return s && s->Snapshot;
}
//---------------------------------------------------------------------------
bool TVPIsScreenCoverActive(iTVPWindow *window)
{
	const tState *s = Find(window);
	if (!s) return false;
	return s->Fading || ToAlpha(s->To) != 0;
}
//---------------------------------------------------------------------------
bool TVPIsScreenCoverBlockingInput(iTVPWindow *window)
{
	const tState *s = Find(window);
	if (!s || !s->BlockInput) return false;
	return s->Fading || ToAlpha(s->To) != 0;
}
//---------------------------------------------------------------------------
void TVPSetScreenCover(tTJSNI_BaseWindow *window, tjs_int64 rgb, tjs_int opacity, tjs_int blockInput)
{
	if (!window) return;
	tState &s = Get(window);
	const tjs_uint64 now = TVPGetTickCount();
	(void)now;
	// 色を書いたら単色に戻す
	if (rgb >= 0) { s.RGB = (tjs_uint32)(rgb & 0xffffff); s.Snapshot = false; }
	if (opacity >= 0) {
		s.To = s.From = (double)(opacity > 255 ? 255 : opacity);
		s.Fading = false;
		s.DonePending = false;
		if (ToAlpha(s.To) == 0) s.Snapshot = false;
	}
	// 不透明度を指定しないときはフェードを続ける
	if (blockInput >= 0) s.BlockInput = blockInput != 0;
	window->RequestUpdate();
}
//---------------------------------------------------------------------------
void TVPFadeScreenCover(tTJSNI_BaseWindow *window, tjs_int opacity, tjs_int ms, tjs_int64 rgb)
{
	if (!window) return;
	tState &s = Get(window);
	const tjs_uint64 now = TVPGetTickCount();
	s.From = CurrentOpacity(s, now);
	if (opacity < 0) opacity = 0;
	if (opacity > 255) opacity = 255;
	s.To = (double)opacity;
	// 色を渡したら単色に戻す
	if (rgb >= 0) { s.RGB = (tjs_uint32)(rgb & 0xffffff); s.Snapshot = false; }
	s.Start = now;
	s.Duration = ms > 0 ? (tjs_uint32)ms : 0;
	s.Fading = true;
	s.DonePending = false;
	window->RequestUpdate();
}
//---------------------------------------------------------------------------
bool TVPSnapshotScreenCover(tTJSNI_BaseWindow *window, tjs_int opacity)
{
	if (!window) return false;
	iTVPScreenCoverDevice *dev = dynamic_cast<iTVPScreenCoverDevice *>(window->GetDrawDevice());
	if (!dev) return false;
	tState &s = Get(window);
	// DrawDevice は覆いとデバッグ用の表示を描かずに 1 フレーム描いて写す
	if (!dev->CaptureScreenCoverSnapshot()) return false;
	if (opacity < 0) opacity = 0;
	if (opacity > 255) opacity = 255;
	s.Snapshot = opacity != 0;
	s.To = s.From = (double)opacity;
	s.Fading = false;
	s.DonePending = false;
	window->RequestUpdate();
	return true;
}
//---------------------------------------------------------------------------
void TVPGetScreenCoverState(tTJSNI_BaseWindow *window, tjs_uint32 &rgb, tjs_int &opacity,
	bool &blockInput, bool &fading, bool &snapshot)
{
	const tState *s = window ? Find(window) : nullptr;
	if (!s) { rgb = 0; opacity = 0; blockInput = false; fading = false; snapshot = false; return; }
	rgb = s->RGB;
	opacity = ToAlpha(CurrentOpacity(*s, TVPGetTickCount()));
	blockInput = s->BlockInput;
	fading = s->Fading;
	snapshot = s->Snapshot;
}
//---------------------------------------------------------------------------
void TVPRemoveScreenCover(tTJSNI_BaseWindow *window)
{
	iTVPWindow *key = window;
	for (auto i = GStates.begin(); i != GStates.end(); ++i) {
		if (i->Key == key) { GStates.erase(i); break; }
	}
	if (GStates.empty() && GHook.Installed) {
		TVPRemoveContinuousEventHook(&GHook);
		GHook.Installed = false;
	}
}
//---------------------------------------------------------------------------
