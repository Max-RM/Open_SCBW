// web/wasm_backend.cpp — software implementation of the native_window /
// native_window_drawing / native_sound interfaces for the browser build.
//
// Replaces ui/sdl2.cpp. OpenBW renders into an 8-bit indexed buffer, expands it
// through the palette into an RGBA framebuffer, and this backend keeps that
// framebuffer in wasm linear memory. JS reads it each frame and blits it to a
// <canvas>. Input is injected by JS through the openbw_* exports below.
//
// Pixel format: 32-bit RGBA, little-endian byte order R,G,B,A — matching what
// canvas ImageData expects, so JS can use the buffer directly.

#include "native_window.h"
#include "native_window_drawing.h"
#include "native_sound.h"

#include <cstdint>
#include <cstring>
#include <vector>
#include <deque>
#include <array>
#include <memory>

// ---------------------------------------------------------------------------
// native_window
// ---------------------------------------------------------------------------
namespace native_window {

struct queued_event : event_t {
	uint8_t modifiers = 0;
	queued_event(const event_t& value, uint8_t mask) : event_t(value), modifiers(mask) {}
};

struct window_impl {
	int width = 0, height = 0;
	std::vector<uint8_t> framebuffer;                 // width*height*4 RGBA
	std::deque<queued_event> events;
	std::array<bool, 512> keys{};
	int mouse_x = 0, mouse_y = 0;
	int button_state = 0;                             // bit (1<<(button-1))
	void enqueue(const event_t& e) {
		// Input is buffered until render. A Shift/Ctrl press, click and release
		// may all arrive in one frame; the click must retain its own modifiers.
		uint8_t mask = (keys[224] ? 1 : 0) | (keys[225] ? 2 : 0)
			| (keys[228] ? 4 : 0) | (keys[229] ? 8 : 0);
		events.emplace_back(e, mask);
	}
};

// The single live window; the JS input exports target it.
static window_impl* g_window = nullptr;

window::window() {}
window::~window() {}
window::window(window&&) = default;

void window::destroy() {
	if (impl && g_window == impl.get()) g_window = nullptr;
	impl.reset();
}

bool window::create(const char* title, int x, int y, int width, int height) {
	(void)title; (void)x; (void)y;
	impl = std::make_unique<window_impl>();
	impl->width = width;
	impl->height = height;
	impl->framebuffer.assign((size_t)width * height * 4, 0);
	g_window = impl.get();
	return true;
}

void window::get_cursor_pos(int* x, int* y) {
	if (x) *x = impl ? impl->mouse_x : 0;
	if (y) *y = impl ? impl->mouse_y : 0;
}

bool window::peek_message(event_t& e) {
	if (!impl || impl->events.empty()) return false;
	e = impl->events.front();
	uint8_t mask = impl->events.front().modifiers;
	impl->keys[224] = (mask & 1) != 0; impl->keys[225] = (mask & 2) != 0;
	impl->keys[228] = (mask & 4) != 0; impl->keys[229] = (mask & 8) != 0;
	impl->events.pop_front();
	return true;
}

bool window::show_cursor(bool) { return true; }

bool window::get_key_state(int scancode) {
	if (!impl || scancode < 0 || scancode >= (int)impl->keys.size()) return false;
	return impl->keys[scancode];
}

bool window::get_mouse_button_state(int button) {
	if (!impl) return false;
	return (impl->button_state & (1 << (button - 1))) != 0;
}

void window::update_surface() {}   // JS reads the framebuffer directly

window::operator bool() const { return (bool)impl; }

}  // namespace native_window

// ---------------------------------------------------------------------------
// JS input + framebuffer exports (called from the JS host)
// ---------------------------------------------------------------------------
using native_window::g_window;
using ev_t = native_window::event_t;

#define OPENBW_EXPORT(name) extern "C"

OPENBW_EXPORT(openbw_framebuffer) uint8_t* openbw_framebuffer() {
	return g_window ? g_window->framebuffer.data() : nullptr;
}
OPENBW_EXPORT(openbw_framebuffer_width) int openbw_framebuffer_width() {
	return g_window ? g_window->width : 0;
}
OPENBW_EXPORT(openbw_framebuffer_height) int openbw_framebuffer_height() {
	return g_window ? g_window->height : 0;
}

OPENBW_EXPORT(openbw_mouse_move) void openbw_mouse_move(int x, int y) {
	if (!g_window) return;
	g_window->mouse_x = x;
	g_window->mouse_y = y;
	ev_t e;
	e.type = ev_t::type_mouse_motion;
	e.mouse_x = x; e.mouse_y = y;
	e.button_state = g_window->button_state;
	g_window->enqueue(e);
}

// button: SDL-style 1=left, 2=middle, 3=right
OPENBW_EXPORT(openbw_mouse_button) void openbw_mouse_button(int down, int button, int x, int y, int clicks) {
	if (!g_window || button < 1 || button > 3) return;
	g_window->mouse_x = x;
	g_window->mouse_y = y;
	int bit = 1 << (button - 1);
	if (down) g_window->button_state |= bit;
	else g_window->button_state &= ~bit;
	ev_t e;
	e.type = down ? ev_t::type_mouse_button_down : ev_t::type_mouse_button_up;
	e.button = button;
	e.mouse_x = x; e.mouse_y = y;
	e.button_state = g_window->button_state;
	e.clicks = clicks;
	g_window->enqueue(e);
}

OPENBW_EXPORT(openbw_key) void openbw_key(int down, int sym, int scancode) {
	if (!g_window) return;
	if (scancode >= 0 && scancode < (int)g_window->keys.size()) g_window->keys[scancode] = down != 0;
	ev_t e;
	e.type = down ? ev_t::type_key_down : ev_t::type_key_up;
	e.sym = sym;
	e.scancode = scancode;
	g_window->enqueue(e);
}

// A host-rendered command button uses its exact identity, not a possibly
// shared classic hotkey. Keep it in the same modifier-snapshotted event queue.
OPENBW_EXPORT(openbw_command_button) void openbw_command_button(int index, int token) {
    if (!g_window || index < 0 || index >= 256 || token <= 0) return;
    ev_t e;
    e.type = ev_t::type_command_button;
    e.command_index = index;
    e.command_token = token;
    g_window->enqueue(e);
}

// ---------------------------------------------------------------------------
// native_window_drawing — software surfaces
// ---------------------------------------------------------------------------
namespace native_window_drawing {

// Shared software core: palette, indexed/RGBA surfaces and the opaque blit fast
// paths. windows/win32_backend.cpp includes the same header, so both hosts draw
// through one implementation.
#include "software_drawing.h"

std::unique_ptr<surface> get_window_surface(native_window::window* wnd) {
	auto* impl = wnd->impl.get();
	return std::unique_ptr<surface>(new mem_surface(impl->width, impl->height, 4, impl->framebuffer.data()));
}

}  // namespace native_window_drawing

// ---------------------------------------------------------------------------
// native_sound — bridged to the JS host's Web Audio (see openbw.js).
// The engine loads WAV bytes from the MPQs and hands them to load_wav; JS
// decodes them to AudioBuffers (by id) and plays/stops them per channel.
// ---------------------------------------------------------------------------
extern "C" {

int js_sound_load(const void* data, unsigned size);              // -> sound id

void js_sound_play(int id, int channel, int volume, int pan);

int js_sound_is_playing(int channel);

void js_sound_stop(int channel);

void js_sound_set_volume(int channel, int volume);
}

namespace native_sound {

int frequency = 0;
int channels = 8;

struct wasm_sound : sound {
	int id;
	explicit wasm_sound(int id) : id(id) {}
};

void init() {}
void play(int channel, sound* s, int volume, int pan) {
	js_sound_play(s ? ((wasm_sound*)s)->id : -1, channel, volume, pan);
}
bool is_playing(int channel) { return js_sound_is_playing(channel) != 0; }
void stop(int channel) { js_sound_stop(channel); }
void set_volume(int channel, int volume) { js_sound_set_volume(channel, volume); }
std::unique_ptr<sound> load_wav(const void* data, size_t size) {
	return std::unique_ptr<sound>(new wasm_sound(js_sound_load(data, (unsigned)size)));
}

}  // namespace native_sound

// Used only when a touchscreen gesture is cancelled or becomes a pan/pinch.
// Drop queued pointer events so a down/up in the same frame cannot commit it.
extern "C" void openbw_discard_pointer_events() {
    using namespace native_window;
    if (!g_window) return;
    auto& q = g_window->events;
    for (auto i=q.begin();i!=q.end();) {
        if (i->type == event_t::type_mouse_motion || i->type == event_t::type_mouse_button_down || i->type == event_t::type_mouse_button_up) i=q.erase(i);
        else ++i;
    }
    g_window->button_state = 0;
}

// Focus/device transitions must not leave held modifiers or a queued click.
extern "C" void openbw_reset_input() {
    if (!g_window) return;
    g_window->events.clear();
    g_window->keys.fill(false);
    g_window->button_state = 0;
}
