//---------------------------------------------------------------------------
//!@file 本体の小さな画面 (PocketScreen.h) を SDL の窓に出す
//
// 使い方は 2 つ。
//   - 起動の途中 (-userconf / -about): SDL_AppInit の中 (ゲームの窓も描画デバイスもまだ無い) から呼ばれ、
//     閉じるまで自分でイベントを回す
//   - ゲームの実行中 (System.showVersion): ゲームと並行して動く。イベントは TVPPocketScreenHandleEvent、
//     描き直しは TVPPocketScreenIterate で受け取る。パッドはゲームのものなので使わない
// 描画は CPU で済んでいるので、窓の surface へ写すだけ。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#ifdef KRKRZ_USERCONF

#include "PocketScreen.h"
#include "CharacterSet.h"
#include "DebugIntf.h"
#include "app.h"
#include "PocketScreenWindow.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

const Uint64 kRepeatDelay = 400, kRepeatInterval = 70;   // パッドの押しっぱなし (ms)

ttstr FromU8(const char* s)
{
	tjs_string w;
	TVPUtf8ToUtf16(w, std::string(s ? s : ""));
	return ttstr(w.c_str());
}

class ScreenWindow {
public:
	explicit ScreenWindow(tTVPPocketScreen& screen) : screen_(screen) {}
	~ScreenWindow()
	{
		for (SDL_Gamepad* p : pads_) SDL_CloseGamepad(p);
		if (!window_) return;
		bool focused = SDL_GetKeyboardFocus() == window_;
		SDL_DestroyWindow(window_);
		// 閉じたあと、開く前に使っていた窓 (ゲーム) へ戻す。macOS は自動では戻らない
		SDL_Window* owner = focused && owner_ ? SDL_GetWindowFromID(owner_) : nullptr;
		if (owner) SDL_RaiseWindow(owner);
	}

	bool Open()
	{
		// 100% で 960x640。表示倍率を掛け、ディスプレイの作業領域に収める
		SDL_DisplayID display = TVPGetStartupDisplayID();
		if (!display) display = SDL_GetPrimaryDisplay();
		float content = std::max(0.5f, SDL_GetDisplayContentScale(display));
		int w = (int)(960 * content), h = (int)(640 * content);
		SDL_Rect area;
		if (SDL_GetDisplayUsableBounds(display, &area)) {
			w = std::min(w, area.w);
			h = std::min(h, area.h - 40);   // 枠の分
		}
		SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef SDL_PLATFORM_MACOS
		// 何も指定しないと SDL が OpenGL の窓にし、GLES のライブラリを読もうとする
		// (起動の途中では場所をまだ教えていないので失敗する)
		flags |= SDL_WINDOW_METAL;
#endif
		owner_ = SDL_GetWindowID(SDL_GetKeyboardFocus());
		window_ = SDL_CreateWindow(screen_.Logic().Title().c_str(), w, h, flags);
		if (!window_) {
			TVPAddImportantLog(ttstr(TJS_W("UserConfig: cannot create a window: ")) + FromU8(SDL_GetError()));
			return false;
		}
		SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED_DISPLAY(display), SDL_WINDOWPOS_CENTERED_DISPLAY(display));
		SDL_SetWindowMinimumSize(window_, std::min(w, (int)(480 * content)), std::min(h, (int)(360 * content)));
		Draw(true);
		if (!drawn_) return false;
		SDL_ShowWindow(window_);
		SDL_RaiseWindow(window_);
		return true;
	}

	void Run()
	{
		while (!screen_.Logic().Done()) {
			SDL_Event ev;
			bool got = heldKey_ >= 0 ? SDL_WaitEventTimeout(&ev, 15) : SDL_WaitEvent(&ev);
			for (; got; got = SDL_PollEvent(&ev)) {
				Handle(ev);
				if (screen_.Logic().Done()) return;
			}
			Repeat();
			TextInput();
			Draw(false);
		}
	}

	//! @brief この窓あてのイベントなら処理する
	bool HandleOwn(const SDL_Event& ev)
	{
		if (SDL_GetWindowFromEvent(&ev) != window_) return false;
		Handle(ev);
		dirty_ = true;
		return true;
	}
	void Iterate()
	{
		if (!dirty_) return;
		dirty_ = false;
		TextInput();
		// surface の転送が GL を使う環境があるので、ゲームのコンテキストを元に戻す
		SDL_Window* window = SDL_GL_GetCurrentWindow();
		SDL_GLContext context = SDL_GL_GetCurrentContext();
		Draw(false);
		if (context && SDL_GL_GetCurrentContext() != context) SDL_GL_MakeCurrent(window, context);
	}
	void Raise() { SDL_RaiseWindow(window_); }

private:
	tTVPPocketScreen& screen_;
	SDL_Window* window_ = nullptr;
	SDL_WindowID owner_ = 0;
	std::vector<SDL_Gamepad*> pads_;
	float mouseX_ = -1, mouseY_ = -1;
	bool mouseDown_ = false, expose_ = false, drawn_ = false, dirty_ = false;
	SDL_FingerID finger_ = 0;
	bool dragging_ = false;
	float fingerY_ = 0, fingerX_ = 0;
	int heldKey_ = -1;             // パッドで押しっぱなしの方向
	Uint64 repeatAt_ = 0;
	int stickKey_ = -1;

	void Draw(bool force)
	{
		int w = 0, h = 0;
		SDL_GetWindowSizeInPixels(window_, &w, &h);
		if (w <= 0 || h <= 0) return;
		screen_.Resize(w, h, SDL_GetWindowDisplayScale(window_), SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK);
		bool changed = screen_.Update();
		if ((!changed && !force && !expose_) || !screen_.Pixels()) return;
		expose_ = false;
		SDL_Surface* to = SDL_GetWindowSurface(window_);
		SDL_Surface* from = SDL_CreateSurfaceFrom(screen_.Width(), screen_.Height(), SDL_PIXELFORMAT_RGBA32,
			const_cast<uint8_t*>(screen_.Pixels()), (int)screen_.Stride());
		if (to && from) {
			SDL_SetSurfaceBlendMode(from, SDL_BLENDMODE_NONE);
			drawn_ = SDL_BlitSurface(from, nullptr, to, nullptr) && SDL_UpdateWindowSurface(window_);
		}
		if (!to || !from || !drawn_)
			TVPAddImportantLog(ttstr(TJS_W("UserConfig: cannot draw to the window: ")) + FromU8(SDL_GetError()));
		SDL_DestroySurface(from);
	}

	void Pointer()
	{
		float d = SDL_GetWindowPixelDensity(window_);
		screen_.Logic().OnPointer((int)std::floor(mouseX_ * d), (int)std::floor(mouseY_ * d), mouseDown_);
	}

	void TextInput()
	{
		bool want = screen_.Logic().WantsText();
		if (want == SDL_TextInputActive(window_)) return;
		if (want) SDL_StartTextInput(window_); else SDL_StopTextInput(window_);
	}

	void Hold(int key)
	{
		heldKey_ = key;
		if (key < 0) return;
		screen_.Logic().OnKey((tTVPPocketKey)key);
		repeatAt_ = SDL_GetTicks() + kRepeatDelay;
	}
	void Repeat()
	{
		if (heldKey_ < 0 || SDL_GetTicks() < repeatAt_) return;
		screen_.Logic().OnKey((tTVPPocketKey)heldKey_);
		repeatAt_ = SDL_GetTicks() + kRepeatInterval;
	}

	void Key(const SDL_KeyboardEvent& k)
	{
		iTVPPocketScreenLogic& l = screen_.Logic();
		if (k.mod & (SDL_KMOD_ALT | SDL_KMOD_CTRL | SDL_KMOD_GUI)) return;
		switch (k.key) {
		case SDLK_UP: l.OnKey(tTVPPocketKey::Up); break;
		case SDLK_DOWN: l.OnKey(tTVPPocketKey::Down); break;
		case SDLK_LEFT: l.OnKey(tTVPPocketKey::Left); break;
		case SDLK_RIGHT: l.OnKey(tTVPPocketKey::Right); break;
		case SDLK_PAGEUP: l.OnKey(tTVPPocketKey::PageUp); break;
		case SDLK_PAGEDOWN: l.OnKey(tTVPPocketKey::PageDown); break;
		case SDLK_HOME: l.OnKey(tTVPPocketKey::Home); break;
		case SDLK_END: l.OnKey(tTVPPocketKey::End); break;
		case SDLK_TAB: l.OnKey(k.mod & SDL_KMOD_SHIFT ? tTVPPocketKey::Prev : tTVPPocketKey::Next); break;
		case SDLK_BACKSPACE: l.OnKey(tTVPPocketKey::Erase); break;
		// 押しっぱなしで 2 度押さない
		case SDLK_RETURN: case SDLK_KP_ENTER: if (!k.repeat) l.OnKey(tTVPPocketKey::Ok); break;
		case SDLK_SPACE: if (!k.repeat && !l.WantsText()) l.OnKey(tTVPPocketKey::Ok); break;
		case SDLK_ESCAPE: if (!k.repeat) l.OnKey(tTVPPocketKey::Back); break;
		default: break;
		}
	}

	static int PadDirection(Uint8 button)
	{
		switch (button) {
		case SDL_GAMEPAD_BUTTON_DPAD_UP: return (int)tTVPPocketKey::Up;
		case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return (int)tTVPPocketKey::Down;
		case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return (int)tTVPPocketKey::Left;
		case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return (int)tTVPPocketKey::Right;
		case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return (int)tTVPPocketKey::PageUp;
		case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return (int)tTVPPocketKey::PageDown;
		default: return -1;
		}
	}

	void Pad(const SDL_GamepadButtonEvent& b)
	{
		int dir = PadDirection(b.button);
		if (dir >= 0) {
			if (b.down) Hold(dir);
			else if (heldKey_ == dir) heldKey_ = -1;
			return;
		}
		if (!b.down) return;
		iTVPPocketScreenLogic& l = screen_.Logic();
		// 決定・取消は刻印に従う (A が右にあるパッドでは右が決定)
		SDL_GamepadButtonLabel label = SDL_GetGamepadButtonLabel(SDL_GetGamepadFromID(b.which), (SDL_GamepadButton)b.button);
		if (label == SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN) {   // 刻印が分からないパッドは位置で
			if (b.button == SDL_GAMEPAD_BUTTON_SOUTH) label = SDL_GAMEPAD_BUTTON_LABEL_A;
			else if (b.button == SDL_GAMEPAD_BUTTON_EAST) label = SDL_GAMEPAD_BUTTON_LABEL_B;
		}
		if (label == SDL_GAMEPAD_BUTTON_LABEL_A || label == SDL_GAMEPAD_BUTTON_LABEL_CROSS) l.OnKey(tTVPPocketKey::Ok);
		else if (label == SDL_GAMEPAD_BUTTON_LABEL_B || label == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE) l.OnKey(tTVPPocketKey::Back);
		else if (b.button == SDL_GAMEPAD_BUTTON_START) l.OnKey(tTVPPocketKey::Next);
	}

	void Stick(const SDL_GamepadAxisEvent& a)
	{
		if (a.axis != SDL_GAMEPAD_AXIS_LEFTX && a.axis != SDL_GAMEPAD_AXIS_LEFTY) return;
		SDL_Gamepad* pad = SDL_GetGamepadFromID(a.which);
		int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
		int on = stickKey_ >= 0 ? 12000 : 20000;   // 入りと切りの境を離して、ばたつかせない
		int key = -1;
		if (std::max(std::abs(x), std::abs(y)) > on)
			key = (int)(std::abs(x) > std::abs(y) ? (x > 0 ? tTVPPocketKey::Right : tTVPPocketKey::Left) : (y > 0 ? tTVPPocketKey::Down : tTVPPocketKey::Up));
		if (key == stickKey_) return;
		stickKey_ = key;
		Hold(key);
	}

	// 指: 動かしたら送り、動かさずに離したら押したことにする
	void Finger(const SDL_TouchFingerEvent& f)
	{
		float x = f.x * screen_.Width(), y = f.y * screen_.Height();
		iTVPPocketScreenLogic& l = screen_.Logic();
		if (f.type == SDL_EVENT_FINGER_DOWN) {
			if (finger_) return;
			finger_ = f.fingerID; fingerX_ = x; fingerY_ = y; dragging_ = false;
			l.OnPointer((int)x, (int)y, true);
		} else if (f.fingerID != finger_) return;
		else if (f.type == SDL_EVENT_FINGER_MOTION) {
			if (!dragging_ && std::fabs(y - fingerY_) < 10 * SDL_GetWindowDisplayScale(window_)) return;
			dragging_ = true;
			int dy = (int)(fingerY_ - y);
			if (dy) { l.OnScroll((int)fingerX_, (int)fingerY_, dy); fingerY_ -= dy; }
		} else {
			if (f.type == SDL_EVENT_FINGER_CANCELED) l.OnScroll((int)fingerX_, (int)fingerY_, 0);
			l.OnPointer((int)fingerX_, (int)fingerY_, false);
			l.OnPointer(-1, -1, false);
			finger_ = 0;
		}
	}

	void Handle(const SDL_Event& ev)
	{
		iTVPPocketScreenLogic& l = screen_.Logic();
		switch (ev.type) {
		case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: l.OnCloseRequest(); break;
		case SDL_EVENT_WINDOW_EXPOSED: expose_ = true; break;
		case SDL_EVENT_WINDOW_FOCUS_LOST: heldKey_ = -1; break;
		case SDL_EVENT_WINDOW_MOUSE_LEAVE: if (!mouseDown_) { mouseX_ = mouseY_ = -1; Pointer(); } break;
		case SDL_EVENT_MOUSE_MOTION: mouseX_ = ev.motion.x; mouseY_ = ev.motion.y; Pointer(); break;
		case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
			if (ev.button.button != SDL_BUTTON_LEFT) break;
			mouseX_ = ev.button.x; mouseY_ = ev.button.y; mouseDown_ = ev.button.down; Pointer();
			break;
		case SDL_EVENT_MOUSE_WHEEL: {
			float d = SDL_GetWindowPixelDensity(window_);
			float dir = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? 1.0f : -1.0f;
			l.OnScroll((int)(ev.wheel.mouse_x * d), (int)(ev.wheel.mouse_y * d), (int)std::lround(ev.wheel.y * dir * 60 * SDL_GetWindowDisplayScale(window_)));
			break;
		}
		case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED: Finger(ev.tfinger); break;
		case SDL_EVENT_KEY_DOWN: Key(ev.key); break;
		case SDL_EVENT_TEXT_INPUT: l.OnText(ev.text.text); break;
		case SDL_EVENT_GAMEPAD_ADDED: if (SDL_Gamepad* p = SDL_OpenGamepad(ev.gdevice.which)) pads_.push_back(p); break;
		case SDL_EVENT_GAMEPAD_REMOVED: heldKey_ = stickKey_ = -1; break;
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: Pad(ev.gbutton); break;
		case SDL_EVENT_GAMEPAD_AXIS_MOTION: Stick(ev.gaxis); break;
		default: break;
		}
	}
};

} // anonymous

bool TVPRunPocketScreenWindow(tTVPPocketScreen& screen)
{
	ScreenWindow w(screen);
	if (!w.Open()) return false;
	w.Run();
	return true;
}

//---------------------------------------------------------------------------
// ゲームの実行中に開く画面
//---------------------------------------------------------------------------
namespace {

struct OpenScreen {
	std::unique_ptr<iTVPPocketScreenLogic> logic;
	std::unique_ptr<tTVPPocketScreen> screen;
	std::unique_ptr<ScreenWindow> window;   // 先に消える (宣言と逆の順)
};
std::unique_ptr<OpenScreen> g_open;

void Failed(const std::exception& e)
{
	TVPAddImportantLog(ttstr(TJS_W("UserConfig: the screen was closed by an error: ")) + FromU8(e.what()));
	g_open.reset();
}

} // anonymous

bool TVPOpenPocketScreen(std::unique_ptr<iTVPPocketScreenLogic> logic)
{
	if (g_open) { g_open->window->Raise(); return true; }
	SDL_Window* window = SDL_GL_GetCurrentWindow();
	SDL_GLContext context = SDL_GL_GetCurrentContext();
	try {
		std::unique_ptr<OpenScreen> s(new OpenScreen());
		s->logic = std::move(logic);
		s->screen.reset(new tTVPPocketScreen(*s->logic));
		s->window.reset(new ScreenWindow(*s->screen));
		if (s->window->Open()) g_open = std::move(s);
	} catch (const std::exception& e) {
		TVPAddImportantLog(ttstr(TJS_W("UserConfig: cannot show the screen: ")) + FromU8(e.what()));
	}
	if (context && SDL_GL_GetCurrentContext() != context) SDL_GL_MakeCurrent(window, context);
	return g_open != nullptr;
}

bool TVPPocketScreenHandleEvent(const SDL_Event& ev)
{
	if (!g_open) return false;
	try { return g_open->window->HandleOwn(ev); } catch (const std::exception& e) { Failed(e); return true; }
}

void TVPPocketScreenIterate()
{
	if (!g_open) return;
	if (g_open->logic->Done()) { g_open.reset(); return; }
	try { g_open->window->Iterate(); } catch (const std::exception& e) { Failed(e); }
}

void TVPClosePocketScreen() { g_open.reset(); }

#endif // KRKRZ_USERCONF
