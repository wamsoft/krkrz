//---------------------------------------------------------------------------
//!@file 本体の小さな画面 (PocketScreen.h) を Win32 の窓に出す
//
// ゲームの窓も描画デバイスもまだ無い起動の途中から呼ばれ、閉じるまで自分でメッセージを回す。
// 描画は CPU で済んでいるので、GDI で窓へ写すだけ。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#ifdef KRKRZ_USERCONF

#include "PocketScreen.h"
#include "CharacterSet.h"
#include "DebugIntf.h"
#include "TVPScreen.h"
#include "XInputPad.h"
#include "resource.h"

#include <windows.h>
#include <windowsx.h>
#include <imm.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

const DWORD kRepeatDelay = 400, kRepeatInterval = 70;   // パッドの押しっぱなし (ms)
const UINT_PTR kPadTimer = 1;
const wchar_t kClassName[] = L"KrkrzPocketScreen";

class ScreenWindow {
public:
	explicit ScreenWindow(tTVPPocketScreen& screen) : screen_(screen) {}
	~ScreenWindow()
	{
		if (hwnd_) ::DestroyWindow(hwnd_);
		::UnregisterClassW(kClassName, ::GetModuleHandle(nullptr));
	}

	bool Open()
	{
		HINSTANCE inst = ::GetModuleHandle(nullptr);
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = Proc;
		wc.hInstance = inst;
		wc.hIcon = wc.hIconSm = ::LoadIcon(inst, MAKEINTRESOURCE(IDI_TVPWIN32));
		wc.hCursor = ::LoadCursor(nullptr, IDC_ARROW);
		wc.lpszClassName = kClassName;
		::RegisterClassExW(&wc);

		tjs_string title;
		TVPUtf8ToUtf16(title, screen_.Logic().Title());
		hwnd_ = ::CreateWindowExW(0, kClassName, (const wchar_t*)title.c_str(), WS_OVERLAPPEDWINDOW,
			CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, nullptr, nullptr, inst, this);
		if (!hwnd_) {
			TVPAddImportantLog(TJS_W("UserConfig: cannot create a window"));
			return false;
		}
		TVPMoveWindowToStartupDisplay(hwnd_);   // 先に -display= の画面へ移し、その倍率と作業領域を使う
		MONITORINFO mi = { sizeof(mi) };
		::GetMonitorInfo(::MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY), &mi);
		RECT r = { 0, 0, Px(960), Px(640) };
		::AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, ::GetDpiForWindow(hwnd_));
		int w = std::min<int>(r.right - r.left, mi.rcWork.right - mi.rcWork.left);
		int h = std::min<int>(r.bottom - r.top, mi.rcWork.bottom - mi.rcWork.top);
		::SetWindowPos(hwnd_, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2,
			w, h, SWP_NOZORDER | SWP_NOACTIVATE);
		SetTheme();
		TextInput();
		Draw();
		if (!screen_.Pixels()) return false;
		::ShowWindow(hwnd_, SW_SHOWNORMAL);
		::SetForegroundWindow(hwnd_);
		::SetTimer(hwnd_, kPadTimer, 15, nullptr);   // XInput は通知が無いので読みに行く
		return true;
	}

	void Run()
	{
		MSG msg;
		while (!screen_.Logic().Done()) {
			BOOL got = ::GetMessage(&msg, nullptr, 0, 0);
			if (got <= 0) { if (got == 0) ::PostQuitMessage((int)msg.wParam); return; }
			::TranslateMessage(&msg);
			::DispatchMessage(&msg);
			if (failed_) throw std::runtime_error("the PocketJS runtime failed");
		}
	}

private:
	tTVPPocketScreen& screen_;
	HWND hwnd_ = nullptr;
	tTVPXInputPadProvider pad_;
	bool dark_ = false, failed_ = false, tracking_ = false, textInput_ = true;
	wchar_t highSurrogate_ = 0;
	int wheel_ = 0;
	tjs_uint32 padState_ = 0;
	int heldKey_ = -1;
	DWORD repeatAt_ = 0;
	std::vector<uint8_t> bits_;

	int Px(int v) const { return ::MulDiv(v, (int)::GetDpiForWindow(hwnd_), 96); }

	void SetTheme()
	{
		DWORD light = 1, size = sizeof(light);
		::RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
			L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
		dark_ = light == 0;
		// 枠の色も合わせる (DWMWA_USE_IMMERSIVE_DARK_MODE。無い OS では何も起きない)
		if (HMODULE dwm = ::LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
			typedef HRESULT (WINAPI *SetAttribute)(HWND, DWORD, LPCVOID, DWORD);
			BOOL on = dark_;
			if (SetAttribute set = (SetAttribute)::GetProcAddress(dwm, "DwmSetWindowAttribute")) set(hwnd_, 20, &on, sizeof(on));
			::FreeLibrary(dwm);
		}
	}

	void Draw()
	{
		RECT r;
		::GetClientRect(hwnd_, &r);
		if (r.right <= 0 || r.bottom <= 0) return;
		screen_.Resize(r.right, r.bottom, ::GetDpiForWindow(hwnd_) / 96.0f, dark_);
		if (!screen_.Update() || !screen_.Pixels()) return;
		const int w = screen_.Width(), h = screen_.Height();
		bits_.resize((size_t)w * h * 4);
		for (int y = 0; y < h; y++) {
			const uint8_t* from = screen_.Pixels() + screen_.Stride() * y;
			uint8_t* to = bits_.data() + (size_t)w * 4 * y;
			for (int x = 0; x < w; x++, from += 4, to += 4) { to[0] = from[2]; to[1] = from[1]; to[2] = from[0]; to[3] = 255; }
		}
		::InvalidateRect(hwnd_, nullptr, FALSE);
	}

	void Paint()
	{
		PAINTSTRUCT ps;
		HDC dc = ::BeginPaint(hwnd_, &ps);
		const int w = screen_.Width(), h = screen_.Height();
		if (bits_.size() == (size_t)w * h * 4) {
			BITMAPINFO bi = {};
			bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
			bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
			bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
			::SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, bits_.data(), &bi, DIB_RGB_COLORS);
		}
		::EndPaint(hwnd_, &ps);
	}

	// 文字の入力欄にいるときだけ IME を使えるようにする (ほかでは決定キーなどを取られないように)
	void TextInput()
	{
		bool want = screen_.Logic().WantsText();
		if (want == textInput_) return;
		textInput_ = want;
		::ImmAssociateContextEx(hwnd_, nullptr, want ? IACE_DEFAULT : 0);
	}

	bool Key(WPARAM vk, bool repeat)
	{
		iTVPPocketScreenLogic& l = screen_.Logic();
		if (::GetKeyState(VK_CONTROL) < 0 || ::GetKeyState(VK_MENU) < 0) return false;
		switch (vk) {
		case VK_UP: l.OnKey(tTVPPocketKey::Up); return true;
		case VK_DOWN: l.OnKey(tTVPPocketKey::Down); return true;
		case VK_LEFT: l.OnKey(tTVPPocketKey::Left); return true;
		case VK_RIGHT: l.OnKey(tTVPPocketKey::Right); return true;
		case VK_PRIOR: l.OnKey(tTVPPocketKey::PageUp); return true;
		case VK_NEXT: l.OnKey(tTVPPocketKey::PageDown); return true;
		case VK_HOME: l.OnKey(tTVPPocketKey::Home); return true;
		case VK_END: l.OnKey(tTVPPocketKey::End); return true;
		case VK_TAB: l.OnKey(::GetKeyState(VK_SHIFT) < 0 ? tTVPPocketKey::Prev : tTVPPocketKey::Next); return true;
		case VK_BACK: l.OnKey(tTVPPocketKey::Erase); return true;
		// 押しっぱなしで 2 度押さない
		case VK_RETURN: if (!repeat) l.OnKey(tTVPPocketKey::Ok); return true;
		case VK_SPACE: if (!repeat && !l.WantsText()) l.OnKey(tTVPPocketKey::Ok); return true;
		case VK_ESCAPE: if (!repeat) l.OnKey(tTVPPocketKey::Back); return true;
		default: return false;
		}
	}

	void Char(wchar_t c)
	{
		std::wstring s;
		if (c >= 0xd800 && c < 0xdc00) { highSurrogate_ = c; return; }
		if (c >= 0xdc00 && c < 0xe000) { if (!highSurrogate_) return; s += highSurrogate_; }
		highSurrogate_ = 0;
		if (c < 0x20 || c == 0x7f) return;
		s += c;
		std::string u8;
		TVPUtf16ToUtf8(u8, tjs_string((const tjs_char*)s.c_str()));
		screen_.Logic().OnText(u8);
	}

	bool Pad()
	{
		pad_.Poll();
		tjs_uint32 state = 0;
		if (::GetForegroundWindow() == hwnd_)
			for (int i = 0; i < pad_.GetPhysicalPadCount(); i++) state |= pad_.GetPhysicalPadState(i);
		// 方向は十字キー (bit12..) と左スティック (bit16..) のどちらでも (doc/Gamepad.md §3.1)
		static const struct { tjs_uint32 mask; tTVPPocketKey key; bool repeat; } map[] = {
			{ (1u << 12) | (1u << 16), tTVPPocketKey::Left, true }, { (1u << 13) | (1u << 17), tTVPPocketKey::Up, true },
			{ (1u << 14) | (1u << 18), tTVPPocketKey::Right, true }, { (1u << 15) | (1u << 19), tTVPPocketKey::Down, true },
			{ 1u << 4, tTVPPocketKey::PageUp, true }, { 1u << 5, tTVPPocketKey::PageDown, true },
			{ 1u << 0, tTVPPocketKey::Ok, false }, { 1u << 1, tTVPPocketKey::Back, false }, { 1u << 9, tTVPPocketKey::Next, false },
		};
		bool any = false;
		DWORD now = ::GetTickCount();
		for (int i = 0; i < (int)(sizeof(map) / sizeof(map[0])); i++) {
			bool on = (state & map[i].mask) != 0, was = (padState_ & map[i].mask) != 0;
			if (on && !was) {
				screen_.Logic().OnKey(map[i].key);
				any = true;
				if (map[i].repeat) { heldKey_ = i; repeatAt_ = now + kRepeatDelay; }
			} else if (!on && heldKey_ == i) heldKey_ = -1;
		}
		padState_ = state;
		if (heldKey_ >= 0 && (LONG)(now - repeatAt_) >= 0) {
			screen_.Logic().OnKey(map[heldKey_].key);
			repeatAt_ = now + kRepeatInterval;
			any = true;
		}
		return any;
	}

	LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp)
	{
		iTVPPocketScreenLogic& l = screen_.Logic();
		switch (msg) {
		case WM_CLOSE: l.OnCloseRequest(); break;
		case WM_ERASEBKGND: return 1;
		case WM_PAINT: Paint(); return 0;
		case WM_SIZE: break;
		case WM_GETMINMAXINFO:
			((MINMAXINFO*)lp)->ptMinTrackSize = { Px(480), Px(360) };
			return 0;
		case WM_DPICHANGED: {
			const RECT* r = (const RECT*)lp;
			::SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
			break;
		}
		case WM_SETTINGCHANGE: SetTheme(); break;
		case WM_MOUSEMOVE: {
			if (!tracking_) {
				TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, hwnd_, 0 };
				tracking_ = ::TrackMouseEvent(&t) != 0;
			}
			l.OnPointer(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), (wp & MK_LBUTTON) != 0 && ::GetCapture() == hwnd_);
			break;
		}
		case WM_MOUSELEAVE: tracking_ = false; if (::GetCapture() != hwnd_) l.OnPointer(-1, -1, false); break;
		case WM_LBUTTONDOWN: ::SetCapture(hwnd_); l.OnPointer(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), true); break;
		case WM_LBUTTONUP: l.OnPointer(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), false); ::ReleaseCapture(); break;
		case WM_MOUSEWHEEL: {
			POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
			::ScreenToClient(hwnd_, &p);
			wheel_ -= GET_WHEEL_DELTA_WPARAM(wp) * Px(60);
			l.OnScroll(p.x, p.y, wheel_ / WHEEL_DELTA);
			wheel_ %= WHEEL_DELTA;   // 細かく届くホイールの端数を持ち越す
			break;
		}
		case WM_KEYDOWN: if (!Key(wp, (lp & (1 << 30)) != 0)) return ::DefWindowProcW(hwnd_, msg, wp, lp); break;
		case WM_CHAR: Char((wchar_t)wp); break;
		case WM_TIMER: if (wp != kPadTimer || !Pad()) return 0; break;
		default: return ::DefWindowProcW(hwnd_, msg, wp, lp);
		}
		TextInput();
		if (!l.Done()) Draw();
		return 0;
	}

	static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
	{
		if (msg == WM_NCCREATE) {
			ScreenWindow* self = (ScreenWindow*)((CREATESTRUCTW*)lp)->lpCreateParams;
			self->hwnd_ = hwnd;
			::SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
		}
		ScreenWindow* self = (ScreenWindow*)::GetWindowLongPtrW(hwnd, GWLP_USERDATA);
		if (!self || self->failed_) return ::DefWindowProcW(hwnd, msg, wp, lp);
		if (msg == WM_NCDESTROY) { ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); self->hwnd_ = nullptr; return ::DefWindowProcW(hwnd, msg, wp, lp); }
		try {
			return self->Handle(msg, wp, lp);
		} catch (...) {
			self->failed_ = true;   // OS のコールバックの外へ例外を出さない
			return 0;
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

bool TVPOpenPocketScreen(std::unique_ptr<iTVPPocketScreenLogic> logic)
{
	// 閉じるまでの間もゲームの窓へメッセージが届くので、もう一度呼ばれることがある
	if (HWND open = ::FindWindowExW(nullptr, nullptr, kClassName, nullptr)) {
		DWORD pid = 0;
		::GetWindowThreadProcessId(open, &pid);
		if (pid == ::GetCurrentProcessId()) { ::SetForegroundWindow(open); return true; }
	}
	return TVPRunPocketScreen(*logic);
}

#endif // KRKRZ_USERCONF
