// windows/win32_overlay.h — optional per-frame overlay hook for the Win32
// frontend.
//
// The engine composites the whole frame in software and present() is a single
// BitBlt. The HUD text (resources, unit panel, command card labels) is drawn by
// GDI on top of that blit, in the same 640x480 logical space. Keeping the hook
// here lets win32_backend.cpp stay a pure platform layer, and a headless or
// screenshot run simply never installs it.

#ifndef OPENSCBW_WIN32_OVERLAY_H
#define OPENSCBW_WIN32_OVERLAY_H

#include <windows.h>

namespace native_overlay {

using draw_fn = void (*)(HDC dc, int width, int height);

inline draw_fn present_hook = nullptr;

inline void draw(HDC dc, int width, int height) {
	if (present_hook) present_hook(dc, width, height);
}

}  // namespace native_overlay

#endif
