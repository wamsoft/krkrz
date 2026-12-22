//---------------------------------------------------------------------------
// krkrz wrap: 独立 SDL_Window モーダル (Phase 6c step1) はライブラリ
// elements_modal::run_modal にデリゲート、 オーバーレイモーダル (step2) は
// krkrz overlay 経路 (TVPElementsDialogManager) を nested pump で駆動する。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "../base/PocketScreenWindow.h"   // ゲーム中に開く本体の画面
#include "SDLElementsModalRunner.h"
#include "DialogEventHandler.h"
#include "ElementsDialogManager.h"
#include "DrawDevice.h"  // TVPGetDialogOverlayPresentCount
#include "DebugIntf.h"
#include "EventIntf.h"     // TVPDeliverWindowUpdateEvents / TVPGetSystemEventDisabledState
#include "LogIntf.h"       // TVPLOG_INFO (pump 診断ログ)
#include "CharacterSet.h"
#include "Application.h"
#include "WindowForm.h"
#include "app.h"           // SDL3Application (overlay モードの nested iterate 用)
#include "REPL.h"          // TVPDrainREPL: modal 中も REPL/agent を回す

#include <elements_modal/modal.h>

#include <SDL3/SDL.h>

#include <string>

// sdl3/environ/main.cpp。 接続機器の抜き差しの後始末。
extern void TVPProcessDeviceSDLEvent(const SDL_Event *event);

#ifdef __EMSCRIPTEN__
// wasm メインループ (sdl3/environ/main.cpp) が定義する JSPI import。
// requestAnimationFrame を await して次フレームまでメインスタックを suspend する。
extern "C" void krkrz_jspi_wait_frame();
#endif

//---------------------------------------------------------------------------
// 内部: elements_modal::result → tTVPElementsModalResult への変換
//---------------------------------------------------------------------------
namespace {

tTVPElementsModalResult ToKrkrzResult(elements_modal::result&& src)
{
	tTVPElementsModalResult out;

	// Action: utf-8 → utf-16
	{
		tjs_string utf16;
		TVPUtf8ToUtf16(utf16, src.action);
		out.Action = ttstr(utf16.c_str());
	}

	// Values: elements_modal::value_t → tTJSVariant
	for (auto&& kv : src.values) {
		tjs_string utf16_id;
		TVPUtf8ToUtf16(utf16_id, kv.first);
		ttstr id(utf16_id.c_str());

		tTJSVariant v;
		std::visit([&](auto&& val) {
			using T = std::decay_t<decltype(val)>;
			if constexpr (std::is_same_v<T, bool>) {
				v = val;
			} else if constexpr (std::is_same_v<T, std::int64_t>) {
				v = static_cast<tjs_int64>(val);
			} else if constexpr (std::is_same_v<T, double>) {
				v = static_cast<tjs_real>(val);
			} else if constexpr (std::is_same_v<T, std::string>) {
				tjs_string u16;
				TVPUtf8ToUtf16(u16, val);
				v = ttstr(u16.c_str());
			}
		}, kv.second);
		out.Values.emplace(std::move(id), std::move(v));
	}
	return out;
}

} // anonymous

//---------------------------------------------------------------------------
// elements_modal::value_t → tTJSVariant 単発変換 + iTVPDialogEventHandler
// 橋渡し callback。 modal callback 経路用。
//---------------------------------------------------------------------------
namespace {
tTJSVariant ValueToVariant(const elements_modal::value_t& v)
{
	tTJSVariant out;
	std::visit([&](auto&& val) {
		using T = std::decay_t<decltype(val)>;
		if constexpr (std::is_same_v<T, bool>) {
			out = val;
		} else if constexpr (std::is_same_v<T, std::int64_t>) {
			out = static_cast<tjs_int64>(val);
		} else if constexpr (std::is_same_v<T, double>) {
			out = static_cast<tjs_real>(val);
		} else if constexpr (std::is_same_v<T, std::string>) {
			tjs_string u16;
			TVPUtf8ToUtf16(u16, val);
			out = ttstr(u16.c_str());
		}
	}, v);
	return out;
}

elements_modal::event_callback MakeHandlerBridge(iTVPDialogEventHandler* handler)
{
	if (!handler) return {};
	return [handler](const std::string& id, bool is_button_click,
	                 const elements_modal::value_t& payload) {
		tjs_string ts_id;
		TVPUtf8ToUtf16(ts_id, id);
		ttstr id_tt(ts_id.c_str());
		if (is_button_click) {
			tTJSVariant empty;
			handler->OnAction(id_tt, empty);
		} else {
			tTJSVariant v = ValueToVariant(payload);
			handler->OnAction(id_tt, v);
		}
	};
}
// 既存ゲームの iterate を nested で回し、 自分のインスタンス (handler が所有)
// が閉じるまで block する。 複数インスタンス共存に対応するため、 「何か
// アクティブか」ではなく「自分の handler のインスタンスがアクティブか」で
// 終了判定する (背景の非モーダル常駐 UI が居ても抜けられる)。 抜けたら結果を
// 取り出す。 overlay モーダル / フロー overlay の双方で共有。
// 新しいフレームがまったく出てこない時間の上限。 通常は毎 pump で
// RequestUpdate → Show() が走るので 16ms 程度で提示回数が増える。 これだけ
// 待っても 1 枚も増えないなら描画が止まっている (ウィンドウ未表示・テクスチャ
// 未生成など) ので、 畳んで呼出側がネイティブのダイアログへ回せるようにする。
const Uint64 kModalNoPaintTimeoutMs = 500;

//! @return  true  = 通常どおり閉じた (out_result 有効)
//!          false = 一度も描画されなかったので中断した (呼出側はネイティブへ)
bool PumpModalLoop(SDL3Application* app, tTVPElementsDialogManager& mgr,
                   iTVPDialogEventHandler* handler,
                   tTVPElementsModalResult& out_result)
{
	// 提示回数が最後に増えた時刻。 増えないまま時間が経ったら描画が止まって
	// いると判断する。
	tjs_uint64 lastPresent   = TVPGetDialogOverlayPresentCount();
	Uint64     lastPresentMs = SDL_GetTicks();

	while (mgr.IsHandlerActive(handler)) {
		SDL_PumpEvents();
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) {
			// システム / OS からの終了要求。 ここで握り潰すと、 モーダルを
			// 出している間 (起動直後のランチャー等) は終了できず、 CS 機では
			// 「終了中」の表示のままアプリが応答しなくなる。 モーダルを畳んで
			// イベントを積み直し、 通常のループ (SDL_AppEvent) に処理させる。
			if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_TERMINATING) {
				mgr.Close(handler);
				SDL_PushEvent(&ev);
				break;
			}
			// 接続機器の抜き差しは通常ループ (SDL_AppEvent) と同じ順で
			// 追従させる。 これを飛ばすと、 モーダル中に抜いたパッドの
			// ハンドルが残り、 接続数も古いままで操作不能になる。
			TVPProcessDeviceSDLEvent(&ev);
			app->AppEvent(ev);
			if (!mgr.IsHandlerActive(handler)) break;
		}
		if (!mgr.IsHandlerActive(handler)) break;
		// 終了が決まったら (onCloseQuery 経由の Terminate 等) モーダルを畳む。
		// 判定が無いと、 通常ループの IsTerminated へ戻れず回り続ける。
		if (app->IsTerminated()) {
			mgr.Close(handler);
			break;
		}

		app->AppIterate();
		TVPPocketScreenIterate();
		app->SendPadEvent();
		if (!app->IsInBackground()) app->RequestUpdate();
		app->Dispatch();
		// 未処理のスクリプト例外のダイアログ (TVPShowScriptException) はシステムイベントを
		// 止めてから出る。 止まっている間は Dispatch がイベント配送ごと飛ばすので、
		// ウィンドウ更新も配送されず、 ダイアログ (DrawDevice::Show で描く overlay) が
		// 一度も描画されないまま入力待ちになる。 ウィンドウ更新だけはここで配送する
		// (スクリプトのイベントやタイマーは止めたまま)。
		if (TVPGetSystemEventDisabledState()) {
			try {
				// キー / パッド入力も同様に配送されないので、 入力イベントだけ届ける
				TVPDeliverInputEvents();
				TVPDeliverWindowUpdateEvents();
			} catch (...) {
				// 描画中の例外で modal を抜けない (次の周回で再試行)
			}
		}
#ifdef KRKRZ_USE_REPL
		TVPDrainREPL();   // modal ブロック中も -replfile / Agent を処理する
			              // (boot ランチャー等のモーダルを外部エージェントで検証可能に)
#endif
		// 描画が回っていなければ (ウィンドウ未表示・テクスチャ未生成など)
		// overlay は描かれない。 そのまま回し続けると「真っ黒のまま固まった」
		// ようにしか見えないので、 畳んで呼出側へ返す。
		//   バックグラウンド中は pump 自身が RequestUpdate を止めているので
		//   除外する (alt-tab しただけでモーダルが消えてしまわないように)。
		const tjs_uint64 present = TVPGetDialogOverlayPresentCount();
		if (present != lastPresent) {
			lastPresent   = present;
			lastPresentMs = SDL_GetTicks();
		} else if (!app->IsInBackground() &&
		           (SDL_GetTicks() - lastPresentMs) > kModalNoPaintTimeoutMs) {
			TVPAddImportantLog(TJS_W("ElementsModal overlay: not presented; "
				"falling back to the native dialog"));
			mgr.Close(handler);
			mgr.FlushPendingTeardowns();
			return false;
		}

#ifdef __EMSCRIPTEN__
		// wasm: SDL_Delay でメインスレッドをブロックするとブラウザのイベント
		// ループが止まる (描画・入力・オーディオが凍る)。JSPI で次フレームまで
		// メインスタックを suspend し、ブラウザに制御を返す。このネストループは
		// promising な main() (sdl3/environ/main.cpp) 配下なので suspend が成立する。
		krkrz_jspi_wait_frame();
#else
		SDL_Delay(8);
#endif
	}

	// finish → teardown は次フレームの PaintOverlay へ遅延されるが、 pump は
	// その前に抜ける。 呼出側の handler (スタック上の短命オブジェクト等) が
	// 解放される前に、 ここで遅延分を同期破棄して OnClosed まで済ませる
	// (放置すると次フレームに use-after-free)。
	mgr.FlushPendingTeardowns();

	// "close_on_click" / フロー <exit> で finish した場合は mgr が結果を
	// スナップ済み。 Esc/外部 Close 等で結果が無い場合は空のまま返る。
	mgr.TakeLastModalResult(handler, out_result.Action, out_result.Values);
	return true;
}

// オーバーレイで出せる状態か。 DrawDevice が一度も画面を提示していない段階
// (ウィンドウ構築中など) は、 出しても描かれないので最初から断る。
bool CanPresentOverlay(const tjs_char* who)
{
	if (TVPGetDialogOverlayPresentCount() != 0) return true;
	TVPAddImportantLog(ttstr(who) +
		TJS_W(": no frame presented yet; the native dialog is used instead"));
	return false;
}

}  // anonymous

//---------------------------------------------------------------------------
// Phase 6c step1: 独立 SDL_Window モーダル — elements_modal::run_modal にデリゲート
//---------------------------------------------------------------------------
bool TVPRunElementsModalWindow(
	const std::string& json_utf8,
	const ttstr& title,
	int width, int height,
	iTVPDialogEventHandler* handler,
	tTVPElementsModalResult& out_result)
{
	if (width <= 0 || height <= 0) {
		TVPAddImportantLog(TJS_W("ElementsModal: invalid window size"));
		return false;
	}

	// ELEMENTS_FILE_IO_SUPPORT=OFF ビルドのため、 elements_modal::run_modal は
	// 自前で font 登録できない。 krkrz 側で resource_loader install + 既定
	// font directory のスキャンを先に走らせておく (idempotent)。
	tTVPElementsDialogManager::Instance().EnsureRuntimeInitialized();

	// title: utf-16 → utf-8
	std::string title_utf8;
	{
		tjs_string ts(title.c_str());
		TVPUtf16ToUtf8(title_utf8, ts);
	}
	if (title_utf8.empty()) title_utf8 = "Modal Dialog";

	// 親 SDL_Window: krkrz の main window form から
	SDL_Window* parent_window = nullptr;
	if (Application) {
		if (auto* form = Application->MainWindowForm()) {
			parent_window = static_cast<SDL_Window*>(form->NativeWindowHandle());
		}
	}

	// DPI 対応: 引数 width/height を「論理サイズ」とみなし、実モニタの content scale
	// に合わせて物理サイズへ拡大 + pixel_scale で高密度レンダリングする。これをしないと
	// 高 DPI モニタでダイアログが極端に小さく表示される。倍率は SDL_GetWindowDisplayScale
	// (content scale。GetWindowPixelDensity ではない) を使う。
	float dscale = 1.0f;
	if (parent_window) {
		float s = SDL_GetWindowDisplayScale(parent_window);
		if (s > 0.0f) dscale = s;
	} else {
		SDL_DisplayID disp = SDL_GetPrimaryDisplay();
		if (disp) { float s = SDL_GetDisplayContentScale(disp); if (s > 0.0f) dscale = s; }
	}

	elements_modal::config cfg;
	cfg.title_utf8  = std::move(title_utf8);
	cfg.width       = (int)(width  * dscale);
	cfg.height      = (int)(height * dscale);
	cfg.pixel_scale = dscale;
	cfg.parent      = parent_window;
	cfg.on_event    = MakeHandlerBridge(handler);
	// font_directory は空 — elements_modal 側の default 探索 (external/elements/...)
	// に任せる。 krkrz と同じ "data/font" を見たいときは別途指定する余地あり。

	elements_modal::result r;
	if (!elements_modal::run_modal(json_utf8, cfg, r)) {
		return false;
	}
	out_result = ToKrkrzResult(std::move(r));
	return true;
}

//---------------------------------------------------------------------------
// Phase 6c step2: オーバーレイモーダル — krkrz DialogManager 経路で起動して
// SDL_PollEvent を nested で回し、 閉じるまで block。 dialog の自動終了は
// overlay_session 側で "close_on_click": true な button を契機に行い、 manager
// が結果を保存する。 呼出側は handler に転送された onAction イベントの中で
// `dlg.close()` を呼んで終了させることもできる。
//---------------------------------------------------------------------------
bool TVPRunElementsModalOverlay(
	const std::string& json_utf8,
	iTVPDialogEventHandler* handler,
	tTVPElementsModalResult& out_result,
	const std::map<ttstr, ttstr>* initial_vars)
{
	auto& mgr = tTVPElementsDialogManager::Instance();
	if (mgr.IsHandlerActive(handler)) {
		TVPAddImportantLog(TJS_W("ElementsModal overlay: this handler already active"));
		return false;
	}

	SDL3Application* app = GetSDL3Application();
	if (!app) {
		TVPAddImportantLog(TJS_W("ElementsModal overlay: SDL3Application not available"));
		return false;
	}
	if (!CanPresentOverlay(TJS_W("ElementsModal overlay"))) return false;

	// 呼出側が用意した handler をそのまま渡す。 state widget 値変化と
	// 全 button click が OnAction に来る。 "close_on_click": true な button は
	// onAction 発火後に session が自動 finish → PaintOverlay が結果スナップして
	// mgr を teardown する。 modal=true で背景の非モーダル UI / ゲームへ入力を
	// 通さない。
	if (!mgr.ShowFromJsonString(json_utf8, handler, nullptr, /*modal=*/true)) {
		return false;
	}

	// pump 前に初期変数を注入 (subscribe 済 widget が表示へ反映する)。
	if (initial_vars) {
		for (const auto& kv : *initial_vars) mgr.SetVar(handler, kv.first, kv.second);
	}

	// 既存ゲームの iterate を nested で回し、 閉じたら結果を取り出す。
	return PumpModalLoop(app, mgr, handler, out_result);
}

//---------------------------------------------------------------------------
// navigator フロー (複数画面遷移) のブロッキング実行 — overlay 版
//---------------------------------------------------------------------------
bool TVPRunElementsFlowOverlayManifest(
	const ttstr& manifest_path,
	iTVPDialogEventHandler* handler,
	tTVPElementsModalResult& out_result)
{
	auto& mgr = tTVPElementsDialogManager::Instance();
	if (mgr.IsHandlerActive(handler)) {
		TVPAddImportantLog(TJS_W("ElementsFlow overlay: this handler already active"));
		return false;
	}
	SDL3Application* app = GetSDL3Application();
	if (!app) {
		TVPAddImportantLog(TJS_W("ElementsFlow overlay: SDL3Application not available"));
		return false;
	}
	if (!CanPresentOverlay(TJS_W("ElementsFlow overlay"))) return false;
	// ブロッキングフローは modal=true (背景 UI / ゲームへ入力を通さない)。
	if (!mgr.StartFlowFromManifest(manifest_path, handler, nullptr, /*modal=*/true)) {
		return false;
	}
	return PumpModalLoop(app, mgr, handler, out_result);
}

bool TVPRunElementsFlowOverlayScreens(
	const std::map<std::string, std::string>& screens,
	const std::string& entry,
	iTVPDialogEventHandler* handler,
	tTVPElementsModalResult& out_result)
{
	auto& mgr = tTVPElementsDialogManager::Instance();
	if (mgr.IsHandlerActive(handler)) {
		TVPAddImportantLog(TJS_W("ElementsFlow overlay: this handler already active"));
		return false;
	}
	SDL3Application* app = GetSDL3Application();
	if (!app) {
		TVPAddImportantLog(TJS_W("ElementsFlow overlay: SDL3Application not available"));
		return false;
	}
	if (!CanPresentOverlay(TJS_W("ElementsFlow overlay"))) return false;
	if (!mgr.StartFlowFromScreens(screens, entry, handler, nullptr, /*modal=*/true)) {
		return false;
	}
	return PumpModalLoop(app, mgr, handler, out_result);
}
