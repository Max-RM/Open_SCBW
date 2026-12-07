// windows/win32_backend.cpp — native Windows frontend for the StarDroid engine.
//
// This is the desktop counterpart of native/generated/wasm_backend.cpp: the
// drawing pipeline (indexed canvas -> RGBA -> window surface) is exactly the
// one used on Android, so the Windows test build exercises the same software
// compositor. Only the window, input and presentation layers are platform
// specific, and they use plain Win32 + GDI (no OpenGL), which also works on the
// Windows-on-ARM builds this port targets.
//
// The window surface is a top-down 32-bit DIB section. Its pixels are already
// R,G,B,A bytes, so the engine writes straight into the DIB and present is a
// single BitBlt.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>

#include "native_window.h"
#include "native_window_drawing.h"
#include "native_sound.h"
#include "win32_overlay.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>
#include <cstdio>

#if defined(STARDROID_CRASH_LOG)
static LONG WINAPI stardroid_crash_filter(EXCEPTION_POINTERS* ep) {
	auto base = (uintptr_t)GetModuleHandleW(nullptr);
	auto addr = (uintptr_t)ep->ExceptionRecord->ExceptionAddress;
	if (FILE* f = fopen("stardroid-crash.txt", "a")) {
		fprintf(f, "offset=0x%llx code=0x%x\n", (unsigned long long)(addr - base),
			(unsigned)ep->ExceptionRecord->ExceptionCode);
		if (ep->ExceptionRecord->ExceptionCode == 0xc0000005) {
			fprintf(f, "access=%llu address=0x%llx\n",
				(unsigned long long)ep->ExceptionRecord->ExceptionInformation[0],
				(unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
		}
		fclose(f);
	}
	return EXCEPTION_EXECUTE_HANDLER;
}
#endif

namespace native_window {

struct queued_event : event_t {
	uint8_t modifiers = 0;
	queued_event(const event_t& value, uint8_t mask) : event_t(value), modifiers(mask) {}
};

struct window_impl {
	HWND hwnd = nullptr;
	HDC hdc = nullptr;          // window DC
	HDC memdc = nullptr;        // DC holding the DIB section
	HBITMAP bitmap = nullptr;
	void* bits = nullptr;       // RGBA pixels of the DIB section
	int width = 0, height = 0;
	std::deque<queued_event> events;
	std::array<bool, 512> keys{};
	int mouse_x = 0, mouse_y = 0;
	int button_state = 0;

	void enqueue(const event_t& e) {
		// Same modifier snapshoting as the Android/browser backend: a click must
		// keep the modifiers that were held when it happened.
		uint8_t mask = (keys[224] ? 1 : 0) | (keys[225] ? 2 : 0)
			| (keys[228] ? 4 : 0) | (keys[229] ? 8 : 0);
		events.emplace_back(e, mask);
	}

	bool create_dib(int w, int h) {
		if (bitmap) {
			DeleteObject(bitmap);
			bitmap = nullptr;
			bits = nullptr;
		}
		if (memdc) {
			DeleteDC(memdc);
			memdc = nullptr;
		}
		BITMAPINFO bmi{};
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = w;
		bmi.bmiHeader.biHeight = -h;             // top-down: row 0 at the top
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 32;
		bmi.bmiHeader.biCompression = BI_BITFIELDS;
		bmi.bmiColors[0].rgbRed = 0xff;          // red mask   0x000000ff
		bmi.bmiColors[1].rgbGreen = 0xff;        // green mask 0x0000ff00
		bmi.bmiColors[2].rgbBlue = 0xff;         // blue mask  0x00ff0000
		bitmap = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (!bitmap || !bits) return false;
		memdc = CreateCompatibleDC(hdc);
		if (!memdc) return false;
		SelectObject(memdc, bitmap);
		width = w;
		height = h;
		return true;
	}

	void present() {
		if (!memdc) return;
		BitBlt(hdc, 0, 0, width, height, memdc, 0, 0, SRCCOPY);
		// The user-facing HUD is GDI text over the software frame (the win32
		// equivalent of the browser host's HTML overlay). Headless and
		// screenshot runs leave the hook empty.
		native_overlay::draw(hdc, width, height);
	}
};

static window_impl* g_window = nullptr;
static const wchar_t* kWindowClass = L"StarDroidTestWindow";

// Windows virtual keys -> SDL scancodes, which is the convention both ui.h and
// sandbox.h expect (79/80/81/82 arrows, 224/225/228/229 modifiers, 43/44 tab
// and space, 41 escape).
static int sdl_scancode(UINT vk, LPARAM lp) {
	bool extended = (lp & (1u << 24)) != 0;
	switch (vk) {
	case VK_LSHIFT: return 225;
	case VK_RSHIFT: return 229;
	case VK_LCONTROL: return 224;
	case VK_RCONTROL: return 228;
	case VK_LMENU: return 226;
	case VK_RMENU: return 230;
	case VK_LWIN: return 227;
	case VK_RWIN: return 231;
	case VK_ESCAPE: return 41;
	case VK_RETURN: return extended ? 88 : 40;
	case VK_BACK: return 42;
	case VK_TAB: return 43;
	case VK_SPACE: return 44;
	case VK_LEFT: return 80;
	case VK_RIGHT: return 79;
	case VK_UP: return 82;
	case VK_DOWN: return 81;
	case VK_HOME: return 74;
	case VK_END: return 77;
	case VK_PRIOR: return 75;
	case VK_NEXT: return 78;
	case VK_INSERT: return 73;
	case VK_DELETE: return 76;
	case VK_CAPITAL: return 57;
	case VK_NUMLOCK: return 83;
	case VK_SCROLL: return 71;
	case VK_PAUSE: return 72;
	case VK_SNAPSHOT: return 70;
	case VK_OEM_1: return 51;
	case VK_OEM_PLUS: return 46;
	case VK_OEM_COMMA: return 54;
	case VK_OEM_MINUS: return 45;
	case VK_OEM_PERIOD: return 55;
	case VK_OEM_2: return 56;
	case VK_OEM_3: return 53;
	case VK_OEM_4: return 47;
	case VK_OEM_5: return 49;
	case VK_OEM_6: return 48;
	case VK_OEM_7: return 52;
	case VK_MULTIPLY: return 85;
	case VK_ADD: return 87;
	case VK_SUBTRACT: return 86;
	case VK_DECIMAL: return 99;
	case VK_DIVIDE: return 84;
	default:
		if (vk >= 'A' && vk <= 'Z') return 4 + (int)(vk - 'A');
		if (vk >= '1' && vk <= '9') return 30 + (int)(vk - '1');
		if (vk == '0') return 39;
		if (vk >= VK_F1 && vk <= VK_F12) return 58 + (int)(vk - VK_F1);
		if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return vk == VK_NUMPAD0 ? 98 : 89 + (int)(vk - VK_NUMPAD1);
		return -1;
	}
}

// SDL keycodes for the keys that ui.h and sandbox.h compare against text.
static int sdl_keycode(UINT vk, int scancode) {
	if (vk >= 'A' && vk <= 'Z') return 'a' + (int)(vk - 'A');
	if (vk >= '0' && vk <= '9') return (int)vk;
	switch (vk) {
	case VK_ESCAPE: return 27;
	case VK_RETURN: return 13;
	case VK_BACK: return 8;
	case VK_TAB: return 9;
	case VK_SPACE: return 32;
	case VK_OEM_1: return ';';
	case VK_OEM_PLUS: return '=';
	case VK_OEM_COMMA: return ',';
	case VK_OEM_MINUS: return '-';
	case VK_OEM_PERIOD: return '.';
	case VK_OEM_2: return '/';
	case VK_OEM_3: return '`';
	case VK_OEM_4: return '[';
	case VK_OEM_5: return '\\';
	case VK_OEM_6: return ']';
	case VK_OEM_7: return '\'';
	default: break;
	}
	return scancode < 0 ? -1 : ((int)scancode | 0x40000000);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	auto* impl = (window_impl*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	if (!impl) return DefWindowProcW(hwnd, msg, wp, lp);
	switch (msg) {
	case WM_CLOSE:
		impl->enqueue(event_t{event_t::type_quit});
		return 0;
	case WM_DESTROY:
		return 0;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		BeginPaint(hwnd, &ps);
		impl->present();
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_SIZE:
		if (wp != SIZE_MINIMIZED && LOWORD(lp) > 0 && HIWORD(lp) > 0) {
			int w = LOWORD(lp), h = HIWORD(lp);
			impl->create_dib(w, h);
			// Report the real client size so the engine keeps its logical screen
			// dimensions in sync with the window surface. Without this the engine
			// may draw a requested 1280x800 frame into a smaller DIB (DPI/non-client
			// differences) and walk off the end of the indexed canvas.
			event_t e;
			e.type = event_t::type_resize;
			e.width = w;
			e.height = h;
			impl->enqueue(e);
		}
		return 0;
	case WM_MOUSEMOVE:
	case WM_LBUTTONDOWN:
	case WM_LBUTTONUP:
	case WM_LBUTTONDBLCLK:
	case WM_RBUTTONDOWN:
	case WM_RBUTTONUP:
	case WM_RBUTTONDBLCLK:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONUP: {
		int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
		impl->mouse_x = x;
		impl->mouse_y = y;
		int button = 0;
		if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK) button = 1;
		else if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) button = 2;
		else if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_RBUTTONDBLCLK) button = 3;
		bool down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN
			|| msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK;
		if (button) {
			int bit = 1 << (button - 1);
			if (down) {
				impl->button_state |= bit;
				SetCapture(hwnd);
			} else {
				impl->button_state &= ~bit;
				if (!impl->button_state) ReleaseCapture();
			}
		}
		event_t e;
		if (button) e.type = down ? event_t::type_mouse_button_down : event_t::type_mouse_button_up;
		else e.type = event_t::type_mouse_motion;
		e.button = button;
		e.mouse_x = x;
		e.mouse_y = y;
		e.button_state = impl->button_state;
		e.clicks = (msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK) ? 2 : (button ? 1 : -1);
		impl->enqueue(e);
		return 0;
	}
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
	case WM_KEYUP:
	case WM_SYSKEYUP: {
		bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
		UINT vk = (UINT)wp;
		// Alt is delivered as a system key with VK_MENU; recover the side.
		if (vk == VK_SHIFT) vk = (lp & (1 << 20)) ? VK_RSHIFT : VK_LSHIFT;
		if (vk == VK_CONTROL) vk = (lp & (1 << 20)) ? VK_RCONTROL : VK_LCONTROL;
		if (vk == VK_MENU) vk = (lp & (1 << 20)) ? VK_RMENU : VK_LMENU;
		int scancode = sdl_scancode(vk, lp);
		if (scancode >= 0 && scancode < (int)impl->keys.size()) impl->keys[scancode] = down;
		event_t e;
		e.type = down ? event_t::type_key_down : event_t::type_key_up;
		e.sym = sdl_keycode(vk, scancode);
		e.scancode = scancode;
		impl->enqueue(e);
		return 0;
	}
	default:
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
}

window::window() {}
window::~window() {}
window::window(window&&) = default;

void window::destroy() {
	if (impl) {
		auto* hwnd = impl->hwnd;
		if (impl->memdc) DeleteDC(impl->memdc);
		if (impl->bitmap) DeleteObject(impl->bitmap);
		// CS_OWNDC: the window DC is released together with the window.
		if (hwnd) DestroyWindow(hwnd);
		if (g_window == impl.get()) g_window = nullptr;
	}
	impl.reset();
}

bool window::create(const char* title, int x, int y, int width, int height) {
#if defined(STARDROID_CRASH_LOG)
	SetUnhandledExceptionFilter(stardroid_crash_filter);
#endif
	(void)x; (void)y;
	// Per-monitor DPI awareness keeps the requested client size in real pixels.
	typedef BOOL (WINAPI* set_awareness_t)(HANDLE);
	if (auto* user32 = GetModuleHandleW(L"user32.dll")) {
		if (auto* set_awareness = (set_awareness_t)GetProcAddress(user32, "SetProcessDpiAwarenessContext")) {
			set_awareness((HANDLE)-4);   // PER_MONITOR_AWARE_V2
		}
	}
	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	wc.hbrBackground = nullptr;
	wc.lpszClassName = kWindowClass;
	RegisterClassExW(&wc);

	RECT r{0, 0, width, height};
	AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
	wchar_t wide_title[256];
	MultiByteToWideChar(CP_UTF8, 0, title ? title : "StarCraft", -1, wide_title, 256);
	HWND hwnd = CreateWindowExW(0, kWindowClass, wide_title,
		WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
		CW_USEDEFAULT, CW_USEDEFAULT,
		r.right - r.left, r.bottom - r.top,
		nullptr, nullptr, wc.hInstance, nullptr);
	if (!hwnd) return false;

	impl = std::make_unique<window_impl>();
	impl->hwnd = hwnd;
	impl->hdc = GetDC(hwnd);
	SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)impl.get());
	if (!impl->create_dib(width, height)) return false;
	ShowWindow(hwnd, SW_SHOW);
	UpdateWindow(hwnd);
	g_window = impl.get();
	return true;
}

void window::get_cursor_pos(int* x, int* y) {
	if (x) *x = impl ? impl->mouse_x : 0;
	if (y) *y = impl ? impl->mouse_y : 0;
}

bool window::peek_message(event_t& e) {
	if (!impl) return false;
	if (impl->events.empty()) {
		MSG msg;
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
	if (!impl || impl->events.empty()) return false;
	e = impl->events.front();
	uint8_t mask = impl->events.front().modifiers;
	impl->keys[224] = (mask & 1) != 0; impl->keys[225] = (mask & 2) != 0;
	impl->keys[228] = (mask & 4) != 0; impl->keys[229] = (mask & 8) != 0;
	impl->events.pop_front();
	return true;
}

bool window::show_cursor(bool show) {
	ShowCursor(show ? TRUE : FALSE);
	return true;
}

bool window::get_key_state(int scancode) {
	if (!impl || scancode < 0 || scancode >= (int)impl->keys.size()) return false;
	return impl->keys[scancode];
}

bool window::get_mouse_button_state(int button) {
	if (!impl) return false;
	return (impl->button_state & (1 << (button - 1))) != 0;
}

void window::update_surface() {
	if (impl) impl->present();
}

window::operator bool() const { return (bool)impl; }

}  // namespace native_window

namespace native_window_drawing {

#include "../native/generated/software_drawing.h"

std::unique_ptr<surface> get_window_surface(native_window::window* wnd) {
	auto* impl = wnd->impl.get();
	return std::unique_ptr<surface>(new mem_surface(impl->width, impl->height, 4, (uint8_t*)impl->bits));
}

}  // namespace native_window_drawing

namespace native_sound {

// Win32 audio backend: decode WAV clips once, mix all active voices in software
// and stream the result through winmm waveOut.  winmm is present on every
// supported Windows (7 x86 and later) and needs no COM/WASAPI boilerplate,
// which keeps this build the simple reference for the later ARM port.

int frequency = 44100;
int channels = 32;

namespace {

constexpr int k_out_rate = 44100;
constexpr int k_max_voices = 64;
constexpr int k_buffers = 4;
constexpr int k_frames_per_buffer = 1024;

struct winmm_sound : sound {
	std::vector<int16_t> pcm;   // interleaved stereo @ k_out_rate
	size_t frames = 0;
};

struct voice {
	const winmm_sound* clip = nullptr;
	size_t pos = 0;
	int volume = 0;   // 0..128
	int pan = 0;      // -128 (left) .. +128 (right)
	bool active = false;
};

std::mutex g_mutex;
voice g_voices[k_max_voices];
bool g_started = false;
volatile bool g_running = false;
HANDLE g_thread = nullptr;
HWAVEOUT g_waveout = nullptr;
WAVEHDR g_headers[k_buffers];
std::vector<int16_t> g_buffers[k_buffers];
std::vector<float> g_mix_l, g_mix_r;

inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void mix_into(std::vector<int16_t>& out) {
	std::lock_guard<std::mutex> lock(g_mutex);
	const int n = k_frames_per_buffer;
	std::fill(g_mix_l.begin(), g_mix_l.end(), 0.0f);
	std::fill(g_mix_r.begin(), g_mix_r.end(), 0.0f);

	for (voice& v : g_voices) {
		if (!v.active) continue;
		const winmm_sound* clip = v.clip;
		if (!clip || v.pos >= clip->frames) { v.active = false; continue; }
		float lv = v.volume / 128.0f * (v.pan > 0 ? 1.0f - v.pan / 128.0f : 1.0f);
		float rv = v.volume / 128.0f * (v.pan < 0 ? 1.0f + v.pan / 128.0f : 1.0f);
		for (int i = 0; i < n; ++i) {
			if (v.pos >= clip->frames) { v.active = false; break; }
			g_mix_l[i] += clip->pcm[v.pos * 2 + 0] * (1.0f / 32768.0f) * lv;
			g_mix_r[i] += clip->pcm[v.pos * 2 + 1] * (1.0f / 32768.0f) * rv;
			++v.pos;
		}
	}

	for (int i = 0; i < n; ++i) {
		float l = g_mix_l[i], r = g_mix_r[i];
		if (l < -1.0f) l = -1.0f; else if (l > 1.0f) l = 1.0f;
		if (r < -1.0f) r = -1.0f; else if (r > 1.0f) r = 1.0f;
		out[i * 2 + 0] = (int16_t)(l * 32767.0f);
		out[i * 2 + 1] = (int16_t)(r * 32767.0f);
	}
}

DWORD WINAPI mixer_thread(LPVOID) {
	WAVEFORMATEX fmt{};
	fmt.wFormatTag = WAVE_FORMAT_PCM;
	fmt.nChannels = 2;
	fmt.nSamplesPerSec = k_out_rate;
	fmt.wBitsPerSample = 16;
	fmt.nBlockAlign = 4;
	fmt.nAvgBytesPerSec = k_out_rate * 4;

	if (waveOutOpen(&g_waveout, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
		g_waveout = nullptr;
		g_running = false;
		return 0;
	}

	g_mix_l.assign(k_frames_per_buffer, 0.0f);
	g_mix_r.assign(k_frames_per_buffer, 0.0f);

	for (int i = 0; i < k_buffers; ++i) {
		g_buffers[i].assign(k_frames_per_buffer * 2, 0);
		ZeroMemory(&g_headers[i], sizeof(WAVEHDR));
		g_headers[i].lpData = (LPSTR)g_buffers[i].data();
		g_headers[i].dwBufferLength = (DWORD)(g_buffers[i].size() * sizeof(int16_t));
		waveOutPrepareHeader(g_waveout, &g_headers[i], sizeof(WAVEHDR));
		mix_into(g_buffers[i]);
		waveOutWrite(g_waveout, &g_headers[i], sizeof(WAVEHDR));
	}

	int next = 0;
	while (g_running) {
		WAVEHDR& h = g_headers[next];
		while (g_running && !(h.dwFlags & WHDR_DONE)) Sleep(1);
		if (!g_running) break;
		mix_into(g_buffers[next]);
		h.dwFlags &= ~WHDR_DONE;
		waveOutWrite(g_waveout, &h, sizeof(WAVEHDR));
		next = (next + 1) % k_buffers;
	}

	waveOutReset(g_waveout);
	for (int i = 0; i < k_buffers; ++i) waveOutUnprepareHeader(g_waveout, &g_headers[i], sizeof(WAVEHDR));
	waveOutClose(g_waveout);
	g_waveout = nullptr;
	return 0;
}

}  // namespace

void init() {
	if (g_started) return;
	g_started = true;
	g_running = true;
	g_thread = CreateThread(nullptr, 0, mixer_thread, nullptr, 0, nullptr);
}

void play(int ch, sound* s, int volume, int pan) {
	if (ch < 0 || ch >= k_max_voices) return;
	std::lock_guard<std::mutex> lock(g_mutex);
	voice& v = g_voices[ch];
	auto* clip = static_cast<winmm_sound*>(s);
	if (volume < 0) volume = 0; else if (volume > 128) volume = 128;
	if (pan < -128) pan = -128; else if (pan > 128) pan = 128;
	v.clip = clip;
	v.pos = 0;
	v.volume = volume;
	v.pan = pan;
	v.active = clip && clip->frames > 0;
}

bool is_playing(int ch) {
	if (ch < 0 || ch >= k_max_voices) return false;
	std::lock_guard<std::mutex> lock(g_mutex);
	const voice& v = g_voices[ch];
	return v.active && v.clip && v.pos < v.clip->frames;
}

void stop(int ch) {
	if (ch < 0 || ch >= k_max_voices) return;
	std::lock_guard<std::mutex> lock(g_mutex);
	g_voices[ch].active = false;
	g_voices[ch].clip = nullptr;
}

void set_volume(int ch, int volume) {
	if (ch < 0 || ch >= k_max_voices) return;
	std::lock_guard<std::mutex> lock(g_mutex);
	if (volume < 0) volume = 0; else if (volume > 128) volume = 128;
	g_voices[ch].volume = volume;
}

std::unique_ptr<sound> load_wav(const void* data, size_t size) {
	auto out = std::unique_ptr<winmm_sound>(new winmm_sound());
	const uint8_t* d = (const uint8_t*)data;
	if (!d || size < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0)
		return out;

	int fmt = 0, chans = 0, bits = 0, rate = 0;
	const uint8_t* pcm = nullptr;
	size_t pcm_size = 0;
	size_t off = 12;
	while (off + 8 <= size) {
		const uint8_t* ck = d + off;
		uint32_t ck_size = rd32(ck + 4);
		size_t body = off + 8;
		if (body + ck_size > size) ck_size = (uint32_t)(size - body);
		if (std::memcmp(ck, "fmt ", 4) == 0 && ck_size >= 16) {
			fmt = rd16(d + body);
			chans = rd16(d + body + 2);
			rate = (int)rd32(d + body + 4);
			bits = rd16(d + body + 14);
		} else if (std::memcmp(ck, "data", 4) == 0) {
			pcm = d + body;
			pcm_size = ck_size;
		}
		off = body + ((ck_size + 1u) & ~1u);
	}

	// PCM, or WAVE_FORMAT_EXTENSIBLE (0xFFFE) whose payload is still plain PCM.
	constexpr int wave_format_extensible = 0xFFFE;
	if ((fmt != WAVE_FORMAT_PCM && fmt != wave_format_extensible) || !pcm ||
	    chans < 1 || rate <= 0 || (bits != 8 && bits != 16))
		return out;

	const size_t bytes_per_sample = (size_t)bits / 8;
	const size_t frame_bytes = bytes_per_sample * (size_t)chans;
	if (frame_bytes == 0) return out;
	const size_t src_frames = pcm_size / frame_bytes;
	if (src_frames == 0) return out;

	const size_t out_frames = (size_t)((uint64_t)src_frames * (uint64_t)k_out_rate / (uint64_t)rate) + 1;
	out->pcm.resize(out_frames * 2);
	out->frames = out_frames;

	auto sample_at = [&](size_t frame, int channel) -> float {
		size_t idx = frame * frame_bytes + (size_t)channel * bytes_per_sample;
		if (bits == 8) return ((int)pcm[idx] - 128) / 128.0f;
		return (int16_t)(pcm[idx] | (pcm[idx + 1] << 8)) / 32768.0f;
	};

	for (size_t i = 0; i < out_frames; ++i) {
		double src_pos = (double)i * (double)rate / (double)k_out_rate;
		size_t i0 = (size_t)src_pos;
		if (i0 >= src_frames) i0 = src_frames - 1;
		size_t i1 = i0 + 1 < src_frames ? i0 + 1 : src_frames - 1;
		float frac = (float)(src_pos - (double)i0);
		for (int ch = 0; ch < 2; ++ch) {
			int sc = chans == 1 ? 0 : (ch < chans ? ch : chans - 1);
			float a = sample_at(i0, sc);
			float b = sample_at(i1, sc);
			float v = a + (b - a) * frac;
			if (v < -1.0f) v = -1.0f; else if (v > 1.0f) v = 1.0f;
			out->pcm[i * 2 + ch] = (int16_t)(v * 32767.0f);
		}
	}
	return out;
}

}  // namespace native_sound
