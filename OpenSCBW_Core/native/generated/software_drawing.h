// Software drawing core shared by the browser/Android backend (wasm_backend.cpp)
// and the native Windows backend (windows/win32_backend.cpp).
//
// Include this *inside* namespace native_window_drawing. It defines the palette,
// the RGBA/indexed in-memory surface, and the factory functions; each platform
// file supplies get_window_surface() plus its own window and sound layers.

#ifndef NATIVE_SOFTWARE_DRAWING_H
#define NATIVE_SOFTWARE_DRAWING_H

struct palette_impl : palette {
	color colors[256];
	palette_impl() { memset(colors, 0, sizeof(colors)); }
	virtual void set_colors(color c[256]) override { memcpy(colors, c, sizeof(colors)); }
};

static inline uint32_t pack(int r, int g, int b, int a) {
	return (uint32_t)(uint8_t)r | ((uint32_t)(uint8_t)g << 8) |
	       ((uint32_t)(uint8_t)b << 16) | ((uint32_t)(uint8_t)a << 24);
}

struct mem_surface : surface {
	int bpp;                            // 1 = indexed, 4 = rgba
	std::vector<uint8_t> owned;
	uint8_t* px;
	palette_impl* pal = nullptr;
	blend_mode blend = blend_mode::none;
	int alpha_mod = 255;

	mem_surface(int width, int height, int bpp, uint8_t* external = nullptr) : bpp(bpp) {
		w = width; h = height; pitch = width * bpp;
		if (external) {
			px = external;
		} else {
			owned.assign((size_t)pitch * height, 0);
			px = owned.data();
		}
	}

	virtual void set_palette(palette* p) override { pal = (palette_impl*)p; }
	virtual void* lock() override { return px; }
	virtual void unlock() override {}
	virtual void set_alpha(int a) override { alpha_mod = a; }
	virtual void set_blend_mode(blend_mode b) override { blend = b; }

	virtual void fill(int r, int g, int b, int a) override {
		if (bpp == 4) {
			uint32_t v = pack(r, g, b, a);
			uint32_t* p = (uint32_t*)px;
			for (size_t i = 0, n = (size_t)w * h; i != n; ++i) p[i] = v;
		} else {
			memset(px, r & 0xff, (size_t)pitch * h);
		}
	}

	// Read a source pixel as RGBA components.
	inline void read_rgba(int sx, int sy, int& r, int& g, int& b, int& a) const {
		if (bpp == 1) {
			uint8_t idx = px[(size_t)sy * pitch + sx];
			color c = pal ? pal->colors[idx] : color{0, 0, 0, 255};
			r = c.r; g = c.g; b = c.b; a = 255;
		} else {
			uint32_t v = ((uint32_t*)px)[(size_t)sy * (pitch / 4) + sx];
			r = v & 0xff; g = (v >> 8) & 0xff; b = (v >> 16) & 0xff; a = (v >> 24) & 0xff;
		}
	}

	// Compose one source pixel onto dst respecting the blend mode + alpha mod.
	inline void write_pixel(uint32_t* dp, int r, int g, int b, int a) const {
		if (blend != blend_mode::alpha) { *dp = pack(r, g, b, 255); return; }
		int ea = a * alpha_mod / 255;
		if (ea <= 0) return;
		if (ea >= 255) { *dp = pack(r, g, b, 255); return; }
		uint32_t o = *dp;
		int orr = o & 0xff, og = (o >> 8) & 0xff, ob = (o >> 16) & 0xff;
		*dp = pack((r * ea + orr * (255 - ea)) / 255,
		           (g * ea + og * (255 - ea)) / 255,
		           (b * ea + ob * (255 - ea)) / 255, 255);
	}

	virtual void blit(surface* dst_s, int x, int y) override {
		mem_surface* dst = (mem_surface*)dst_s;
		if (dst->bpp != 4) return;                      // only rgba destinations are used
		uint32_t* d = (uint32_t*)dst->px;
		int dpitch = dst->pitch / 4;
		int x0 = x < 0 ? -x : 0;                         // clamp the x span once per surface
		int x1 = dst->w - x < w ? dst->w - x : w;
		if (x1 <= x0) return;

		// Opaque copy fast path. This is the per-frame compose: indexed canvas ->
		// rgba and rgba -> framebuffer both land here with blending disabled.
		// Keep the arithmetic identical to write_pixel (alpha forced to 255) but
		// do one table lookup or one word copy per pixel instead of a virtual
		// read/write pair with branches.
		if (blend != blend_mode::alpha) {
			if (bpp == 1) {
				uint32_t lut[256];
				for (int i = 0; i < 256; ++i) {
					color c = pal ? pal->colors[i] : color{0, 0, 0, 255};
					lut[i] = pack(c.r, c.g, c.b, 255);
				}
				for (int sy = 0; sy < h; ++sy) {
					int dy = y + sy;
					if (dy < 0 || dy >= dst->h) continue;
					const uint8_t* srow = px + (size_t)sy * pitch;
					uint32_t* drow = d + (size_t)dy * dpitch + x;
					for (int sx = x0; sx < x1; ++sx) drow[sx] = lut[srow[sx]];
				}
				return;
			}
			if (bpp == 4) {
				for (int sy = 0; sy < h; ++sy) {
					int dy = y + sy;
					if (dy < 0 || dy >= dst->h) continue;
					const uint32_t* srow = (const uint32_t*)(px + (size_t)sy * pitch);
					uint32_t* drow = d + (size_t)dy * dpitch + x;
					for (int sx = x0; sx < x1; ++sx) drow[sx] = srow[sx] | 0xff000000u;
				}
				return;
			}
		}

		for (int sy = 0; sy < h; ++sy) {
			int dy = y + sy;
			if (dy < 0 || dy >= dst->h) continue;
			uint32_t* drow = d + (size_t)dy * dpitch + x;
			for (int sx = x0; sx < x1; ++sx) {
				int r, g, b, a;
				read_rgba(sx, sy, r, g, b, a);
				write_pixel(&drow[sx], r, g, b, a);
			}
		}
	}

	virtual void blit_scaled(surface* dst_s, int x, int y, int dw, int dh) override {
		mem_surface* dst = (mem_surface*)dst_s;
		if (dst->bpp != 4 || dw <= 0 || dh <= 0) return;
		uint32_t* d = (uint32_t*)dst->px;
		int dpitch = dst->pitch / 4;
		for (int oy = 0; oy < dh; ++oy) {
			int dy = y + oy;
			if (dy < 0 || dy >= dst->h) continue;
			int sy = oy * h / dh;
			for (int ox = 0; ox < dw; ++ox) {
				int dx = x + ox;
				if (dx < 0 || dx >= dst->w) continue;
				int r, g, b, a;
				read_rgba(ox * w / dw, sy, r, g, b, a);
				write_pixel(&d[(size_t)dy * dpitch + dx], r, g, b, a);
			}
		}
	}
};

palette* new_palette() { return new palette_impl(); }
void delete_palette(palette* pal) { delete pal; }

std::unique_ptr<surface> create_rgba_surface(int width, int height) {
	return std::unique_ptr<surface>(new mem_surface(width, height, 4));
}

std::unique_ptr<surface> convert_to_8_bit_indexed(surface* s) {
	// Content is redrawn every frame; we only need a same-size 8-bit buffer.
	return std::unique_ptr<surface>(new mem_surface(s->w, s->h, 1));
}

std::unique_ptr<surface> load_image(const char*) { return nullptr; }
std::unique_ptr<surface> load_image(const void*, size_t) { return nullptr; }

#endif
