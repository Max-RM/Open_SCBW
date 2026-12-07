// windows/native_hud.h — native in-game HUD for the Windows frontend.
//
// The browser build draws its console with HTML/CSS (web/classic.css), but the
// Windows port has no DOM: it blits the original race console from the MPQ into
// the indexed canvas (the exact 640x480 artwork the engine's palette already
// uses), lets the engine draw the minimap into the console's hole, and paints
// the numbers/labels over the software frame with GDI. Command and resource
// icons are rasterized by the shared gameplay layer (render_icon /
// render_res_icon), so the HUD art is the original GRP art rather than a
// hand-drawn imitation.
//
// Geometry is the one documented in web/classic.css (its pixel positions come
// from the original rez/statbtn*.bin files):
//   console  bottom 180px, artwork rows 300..480 of {t,p,z}console.pcx
//   minimap  x=6, bottom=5, 128x128 (engine draws 4px from the edges; the
//            console is shifted 2px left / 1px down so the hole lines up)
//   card     3x3 of 36x34, right=7, bottom=8, 10px column and 6px row gaps
//   info     x=265..393, y=389..447
//   res      top=4, right=7

#ifndef OPENSCBW_NATIVE_HUD_H
#define OPENSCBW_NATIVE_HUD_H

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "sandbox.h"
#include "win32_overlay.h"

namespace openscbw {

using namespace bwgame;

struct hud_play_ui : play_ui {
	using play_ui::play_ui;

	// --- layout ------------------------------------------------------------
	static const int kScreenW = 640;
	static const int kScreenH = 480;
	static const int kConsoleTop = 300;
	static const int kCardX = 505;        // 3*36 + 2*10 = 128, right edge 633
	static const int kCardY = 358;        // 3*34 + 2*6  = 114, bottom edge 472
	static const int kCardW = 36;
	static const int kCardH = 34;
	static const int kCardGapX = 10;
	static const int kCardGapY = 6;
	static const int kInfoX = 265, kInfoY = 389, kInfoW = 128, kInfoH = 58;

	bwgame::pcx_image console_art;
	bool console_ready = false;
	uint8_t console_palette[768] = {};
	bool palette_ready = false;

	// Original HUD art. Resource icons are raw (uncompressed) frames in
	// game/icons.grp; command-card icons are RLE frames in cmdicons.grp whose
	// 16-colour ramps live in ticon.pcx (ramp 0 normal, 1 disabled, 2 active).
	a_vector<uint8_t> icons_grp;
	bool icons_grp_ready = false;
	bwgame::grp_t cmd_icons;
	uint8_t cmd_ramp[6][16][3] = {};
	bool cmd_icons_ready = false;

	a_vector<uint8_t> cmd_index, icon_scratch;
	int icon_scratch_w = 0, icon_scratch_h = 0;

	// Visible command per grid slot for the frame that was just drawn. The next
	// left click consults this table (one frame of lag, same as the web UI).
	int slot_command[9] = { -1, -1, -1, -1, -1, -1, -1, -1, -1 };
	int slot_icon_frame[9] = { -1, -1, -1, -1, -1, -1, -1, -1, -1 };

	// --- console artwork ---------------------------------------------------
	void load_hud_icons() {
		if (!load_data_file) return;
		a_vector<uint8_t> data;
		if (!icons_grp_ready) {
			icons_grp_ready = true;
			load_data_file(data, "game/icons.grp");
			icons_grp = data;
		}
		if (!cmd_icons_ready) {
			cmd_icons_ready = true;
			data.clear();
			load_data_file(data, "unit/cmdbtns/cmdicons.grp");
			if (!data.empty())
				cmd_icons = read_grp(data_loading::data_reader_le(data.data(), data.data() + data.size()));
			data.clear();
			load_data_file(data, "unit/cmdbtns/ticon.pcx");
			pcx_image tint = load_pcx_data(data);
			const uint8_t* pal = data.size() >= 768 ? data.data() + data.size() - 768 : nullptr;
			if (pal) {
				// ticon.pcx is a 96x1 strip: six 16-colour ramps of palette indices.
				for (int r = 0; r != 6; ++r) {
					for (int i = 0; i != 16; ++i) {
						size_t pos = (size_t)(r * 16 + i);
						if (pos >= tint.data.size()) break;
						uint8_t pi = tint.data[pos];
						cmd_ramp[r][i][0] = pal[pi * 3 + 0];
						cmd_ramp[r][i][1] = pal[pi * 3 + 1];
						cmd_ramp[r][i][2] = pal[pi * 3 + 2];
					}
				}
			}
		}
	}

	void load_console() {
		if (!load_data_file) return;
		// race_t: zerg = 0, terran = 1, protoss = 2.
		const char* names[3] = { "game/zconsole.pcx", "game/tconsole.pcx", "game/pconsole.pcx" };
		int ri = int(my_race);
		if (ri < 0 || ri > 2) ri = 0;
		a_vector<uint8_t> data;
		load_data_file(data, names[ri]);
		// The 256-colour palette is the last 768 bytes of the PCX. game/icons.grp
		// and the minimap use it, so keep it before load_pcx_data drops it.
		if (data.size() >= 768) {
			std::memcpy(console_palette, data.data() + data.size() - 768, 768);
			palette_ready = true;
		}
		console_art = load_pcx_data(data);
		console_ready = console_art.width >= (size_t)kScreenW && console_art.height >= (size_t)kScreenH;
		if (!console_ready) {
			ui::log("HUD: %s is %dx%d, console disabled\n", names[ri],
				(int)console_art.width, (int)console_art.height);
			return;
		}
		load_hud_icons();
		// Leave room for the console under the playfield: the camera view is the
		// 640x300 area above it, exactly like the original 640x480 layout.
		hud_bottom_inset = kConsoleTop;
	}

	void blit_console(uint8_t* data, size_t pitch) {
		if (!console_ready) return;
		const int w = std::min<int>(kScreenW, (int)console_art.width);
		const int h = std::min<int>((int)console_art.height - kConsoleTop, kScreenH - kConsoleTop);
		// The engine's minimap area starts at (4, H-4-size); the console hole is
		// at (6, 347). Shift the artwork by (-2, +1) so a 128x128 minimap is
		// exactly inside its frame. The clipped 2px column is the frame's outer
		// edge and the bottom row is off-screen, so nothing visible is lost.
		const int shift_x = -2, shift_y = 1;
		int sx = shift_x < 0 ? -shift_x : 0;
		int dx = shift_x < 0 ? 0 : shift_x;
		int n = w - sx;
		if (n > kScreenW - dx) n = kScreenW - dx;
		if (n <= 0) return;
		for (int y = 0; y < h; ++y) {
			int dy = kConsoleTop + y + shift_y;
			if (dy < 0 || dy >= kScreenH) continue;
			std::memcpy(data + (size_t)dy * pitch + dx,
			            console_art.data.data() + (size_t)(kConsoleTop + y) * console_art.width + sx,
			            (size_t)n);
		}
	}

	void draw_callback(uint8_t* data, size_t pitch) override {
		play_ui::draw_callback(data, pitch);
		blit_console(data, pitch);
	}

	// --- icon rendering ----------------------------------------------------
	// game/icons.grp stores plain (not RLE) pixel arrays; index 0 is transparent.
	const uint8_t* render_raw_icon(int frame_id) {
		icon_scratch_w = icon_scratch_h = 0;
		if (!palette_ready || icons_grp.size() < 6) return nullptr;
		data_loading::data_reader_le r(icons_grp.data(), icons_grp.data() + icons_grp.size());
		int frames = r.get<uint16_t>();
		if (frame_id < 0 || frame_id >= frames) return nullptr;
		r.skip((size_t)frame_id * 8);
		r.get<uint8_t>(); r.get<uint8_t>();          // offset x, y
		int w = r.get<uint8_t>(), h = r.get<uint8_t>();
		uint32_t base = r.get<uint32_t>();
		if (!w || !h || base + (size_t)w * h > icons_grp.size()) return nullptr;
		icon_scratch.assign((size_t)w * h * 4, 0);
		for (int y = 0; y != h; ++y) {
			for (int x = 0; x != w; ++x) {
				uint8_t c = icons_grp[base + (size_t)y * w + x];
				if (!c) continue;
				uint8_t* o = &icon_scratch[((size_t)y * w + x) * 4];
				o[0] = console_palette[c * 3 + 0];
				o[1] = console_palette[c * 3 + 1];
				o[2] = console_palette[c * 3 + 2];
				o[3] = 255;
			}
		}
		icon_scratch_w = w;
		icon_scratch_h = h;
		return icon_scratch.data();
	}

	// Command-card icon: RLE frame from cmdicons.grp, recoloured with one of the
	// six 16-colour ramps from ticon.pcx. The icon is centred in the 36x34 cell
	// exactly like web/classic.js does.
	const uint8_t* render_cmd_icon(int frame_id, int ramp) {
		icon_scratch_w = icon_scratch_h = 0;
		if (cmd_icons.frames.empty() || frame_id < 0 || frame_id >= (int)cmd_icons.frames.size())
			return nullptr;
		if (ramp < 0 || ramp > 5) ramp = 0;
		const grp_t::frame_t& f = cmd_icons.frames[(size_t)frame_id];
		int w = (int)f.size.x, h = (int)f.size.y;
		int cw = (int)cmd_icons.width, ch = (int)cmd_icons.height;
		if (!w || !h || !cw || !ch) return nullptr;
		cmd_index.assign((size_t)w * h, 0xff);
		draw_frame(f, false, cmd_index.data(), (size_t)w, 0, 0, (size_t)w, (size_t)h);
		icon_scratch.assign((size_t)cw * ch * 4, 0);
		int ox = (cw - w) / 2, oy = (ch - h) / 2;
		for (int y = 0; y != h; ++y) {
			for (int x = 0; x != w; ++x) {
				uint8_t c = cmd_index[(size_t)y * w + x];
				if (c == 0xff) continue;
				int dx = ox + x, dy = oy + y;
				if (dx < 0 || dy < 0 || dx >= cw || dy >= ch) continue;
				uint8_t* o = &icon_scratch[((size_t)dy * cw + dx) * 4];
				o[0] = cmd_ramp[ramp][c & 15][0];
				o[1] = cmd_ramp[ramp][c & 15][1];
				o[2] = cmd_ramp[ramp][c & 15][2];
				o[3] = 255;
			}
		}
		icon_scratch_w = cw;
		icon_scratch_h = ch;
		return icon_scratch.data();
	}

	// --- command card slots ------------------------------------------------
	static int lookup(const int (*table)[2], size_t n, int key) {
		for (size_t i = 0; i != n; ++i)
			if (table[i][0] == key) return table[i][1];
		return -1;
	}

	static int label_slot(const char* label) {
		static const char* const names[] = {
			"Move", "Stop", "Attack", "Patrol", "Hold", "Hold Position", "Gather",
			"Return Cargo", "Repair", "Build", "Advanced", "Advanced Build",
			"Set Rally Point", "Select Larva", "Heal", "Scanner Sweep",
			"Stim Pack", "Spider Mines", "Siege Mode", "Tank Mode", "Cloak", "Decloak",
			"Burrow", "Unburrow", "Lift Off", "Land", "Merge Archon", "Dark Archon",
			"Build Interceptor", "Build Scarab", "Yamato Gun", "Lockdown",
			"Nuclear Strike", "Defensive Matrix", "EMP Shockwave", "Irradiate",
			"Psionic Storm", "Hallucination", "Recall", "Stasis Field", "Disruption Web",
			"Feedback", "Mind Control", "Maelstrom", "Parasite", "Spawn Broodlings",
			"Ensnare", "Infest CC", "Dark Swarm", "Plague", "Consume", "Restoration",
			"Optical Flare", "Unload",
		};
		static const int slots[] = {
			0, 1, 2, 3, 4, 4, 4,
			4, 3, 6, 7, 7,
			5, 0, 3, 0,
			6, 6, 6, 6, 6, 6,
			8, 8, 8, 8, 8, 8,
			6, 6, 6, 6,
			8, 6, 7, 8,
			6, 7, 6, 7, 6,
			6, 7, 8, 6, 7,
			8, 5, 6, 7, 8, 6,
			7, 8,
		};
		static_assert(sizeof(names) / sizeof(names[0]) == sizeof(slots) / sizeof(slots[0]),
		              "label slot table must stay in sync");
		for (size_t i = 0; i != sizeof(names) / sizeof(names[0]); ++i)
			if (std::strcmp(names[i], label) == 0) return slots[i];
		return -1;
	}

	static int build_slot(int unit_id) {
		// Produced building -> grid cell, copied from web/classic.js buildSlots.
		static const int table[][2] = {
			{106,0},{109,1},{110,2},{111,3},{122,4},{124,5},{112,6},{125,7},
			{113,0},{114,1},{116,2},{123,3},
			{154,0},{156,1},{157,2},{160,3},{166,4},{162,5},{172,6},{159,7},
			{155,0},{167,1},{163,2},{165,3},{169,4},{164,5},{171,6},{170,7},
			{131,0},{143,1},{149,2},{142,3},{139,4},{135,5},{141,0},{138,1},
			{134,2},{140,3},{136,4},
		};
		return lookup(table, sizeof(table) / sizeof(table[0]), unit_id);
	}

	static int training_slot(int building_id, int unit_id) {
		// Building -> produced unit -> grid cell, copied from web/classic.js.
		static const int table[][3] = {
			{106,7,0},{106,107,6},{106,108,7},
			{111,0,0},{111,32,1},{111,1,2},{111,34,3},
			{113,2,0},{113,5,1},{113,3,2},{113,120,6},
			{114,8,0},{114,11,1},{114,9,2},{114,12,3},{114,58,4},{114,115,6},
			{154,64,0},
			{160,65,0},{160,66,1},{160,67,2},{160,61,3},
			{155,69,0},{155,83,1},{155,84,2},
			{167,70,0},{167,72,1},{167,71,2},{167,60,3},
			{131,132,6},{132,133,6},
			{35,41,0},{35,37,1},{35,42,2},{35,38,3},{35,43,4},{35,47,5},{35,45,6},{35,39,7},{35,46,8},
			{38,103,6},
			{43,44,6},{43,62,7},
			{143,144,0},{143,146,1},
			{141,137,6},
		};
		for (size_t i = 0; i != sizeof(table) / sizeof(table[0]); ++i)
			if (table[i][0] == building_id && table[i][1] == unit_id) return table[i][2];
		return -1;
	}

	static int upgrade_slot(int upgrade_id) {
		static const int table[][2] = {
			{0,1},{1,3},{2,4},{3,2},{4,1},{5,1},{6,1},{7,0},{8,0},{9,1},{10,0},{11,1},
			{12,0},{13,0},{14,0},{15,2},{16,0},{17,0},{19,2},{20,3},{21,4},{22,1},{23,1},
			{24,3},{25,4},{26,5},{27,0},{28,1},{29,0},{30,1},{31,2},{32,2},{33,2},{34,0},
			{35,0},{36,1},{37,2},{38,1},{39,0},{40,2},{41,0},{42,1},{43,2},{44,2},{47,4},
			{49,5},{51,5},{52,1},{53,0},{54,3},
		};
		return lookup(table, sizeof(table) / sizeof(table[0]), upgrade_id);
	}

	static int research_slot(int tech_id) {
		static const int table[][2] = {
			{0,1},{1,0},{2,1},{3,1},{5,2},{7,0},{8,0},{9,0},{10,1},{11,2},{13,0},
			{15,0},{16,1},{17,1},{19,0},{20,1},{21,0},{22,1},{24,3},{25,3},{27,3},
			{30,4},{31,4},{32,2},
		};
		return lookup(table, sizeof(table) / sizeof(table[0]), tech_id);
	}

	void rebuild_slots() {
		for (int i = 0; i != 9; ++i) slot_command[i] = -1;
		if (card.empty()) return;

		int selected_id = -1;
		if (unit_t* u = primary_selected()) selected_id = int(u->unit_type->id);
		const bool worker = selected_id == 7 || selected_id == 41 || selected_id == 64;

		bool used[9] = {};
		std::vector<int> pending;
		pending.reserve(card.size());
		for (int i = 0; i != int(card.size()); ++i) {
			const cmd_t& c = card[i];
			if (worker && (!std::strcmp(c.label, "Patrol") || !std::strcmp(c.label, "Hold") ||
			               !std::strcmp(c.label, "Hold Position")))
				continue;
			int slot = -1;
			if (c.key == 27) {
				slot = 8;   // Cancel always sits in the bottom-right cell
			} else if (menu == 1 || menu == 2) {
				slot = build_slot(int(c.ut));
			} else if (c.upg != UpgradeTypes::None) {
				slot = upgrade_slot(int(c.upg));
			} else if (c.tech != TechTypes::None) {
				slot = research_slot(int(c.tech));
			} else {
				slot = label_slot(c.label);
				if (slot < 0 && selected_id >= 0) slot = training_slot(selected_id, int(c.ut));
				// Wraith cloak sits in the right column, everything else mid-right.
				if ((!std::strcmp(c.label, "Cloak") || !std::strcmp(c.label, "Decloak")) && selected_id == 1)
					slot = 7;
			}
			if (slot >= 0 && slot < 9 && !used[slot]) {
				used[slot] = true;
				slot_command[slot] = i;
			} else {
				pending.push_back(i);
			}
		}
		// Everything the slot tables did not place fills the first free cells in
		// engine order, so no command becomes unreachable.
		size_t p = 0;
		for (int s = 0; s != 9 && p != pending.size(); ++s) {
			if (used[s]) continue;
			used[s] = true;
			slot_command[s] = pending[p++];
		}
	}

	int card_slot_at(int x, int y) const {
		for (int gy = 0; gy != 3; ++gy) {
			for (int gx = 0; gx != 3; ++gx) {
				int left = kCardX + gx * (kCardW + kCardGapX);
				int top = kCardY + gy * (kCardH + kCardGapY);
				if (x >= left && x < left + kCardW && y >= top && y < top + kCardH)
					return gy * 3 + gx;
			}
		}
		return -1;
	}

	bool handle_game_input(const native_window::event_t& e) override {
		using ev = native_window::event_t;
		if (e.type == ev::type_mouse_button_down || e.type == ev::type_mouse_button_up)
			ui::log("HUD input: %s button %d at %d,%d\n",
			        e.type == ev::type_mouse_button_down ? "down" : "up", e.button, e.mouse_x, e.mouse_y);
		if (e.type == ev::type_mouse_button_down && e.button == 1) {
			int slot = card_slot_at(e.mouse_x, e.mouse_y);
			if (slot >= 0) {
				int index = slot_command[slot];
				if (index >= 0 && index < int(card.size())) {
					ev click;
					click.type = ev::type_command_button;
					click.command_index = index;
					click.command_token = command_token(card[index]);
					return play_ui::handle_game_input(click);
				}
				return true;   // empty cell: never fall through to world input
			}
		}
		return play_ui::handle_game_input(e);
	}

	// --- GDI overlay -------------------------------------------------------
	// The game's TBL/PCX strings are CP1251, but the host's ANSI code page is
	// not guaranteed to be Russian (TextOutA would show "Êîìàíäíûé öåíòð").
	// Convert explicitly and use the wide GDI calls.
	static const wchar_t* cp1251_table() {
		static const wchar_t table[128] = {
			0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
			0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
			0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
			0x003F, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
			0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
			0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
			0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
			0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
			0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
			0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
			0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427,
			0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
			0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437,
			0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
			0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
			0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F,
		};
		return table;
	}

	static std::wstring widen(const char* s) {
		std::wstring out;
		if (!s) return out;
		for (const unsigned char* p = (const unsigned char*)s; *p; ++p)
			out.push_back(*p < 0x80 ? (wchar_t)*p : cp1251_table()[*p - 0x80]);
		return out;
	}

	static HFONT make_font(int px, bool bold) {
		// Tahoma renders the CP1251 game strings cleanly at these sizes; Arial
		// bold at 13px produced broken Cyrillic in the first HUD screenshot.
		return CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
		                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                   NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
	}

	struct fonts_t {
		HFONT tiny = nullptr;
		HFONT small = nullptr;
		HFONT normal = nullptr;
		HFONT bold = nullptr;
		HFONT title = nullptr;
		fonts_t() {
			tiny = make_font(8, false);
			small = make_font(9, false);
			normal = make_font(11, false);
			bold = make_font(11, true);
			title = make_font(12, true);
		}
	};
	static fonts_t& fonts() {
		static fonts_t f;
		return f;
	}

	static void text(HDC dc, HFONT font, COLORREF color, int x, int y, const char* s, UINT align = TA_LEFT) {
		if (!s || !*s) return;
		std::wstring w = widen(s);
		if (w.empty()) return;
		SelectObject(dc, font);
		SetTextColor(dc, color);
		SetBkMode(dc, TRANSPARENT);
		SetTextAlign(dc, align);
		TextOutW(dc, x, y, w.c_str(), (int)w.size());
	}

	static int text_width(HDC dc, HFONT font, const char* s) {
		SIZE size{};
		std::wstring w = widen(s);
		if (w.empty()) return 0;
		SelectObject(dc, font);
		GetTextExtentPoint32W(dc, w.c_str(), (int)w.size(), &size);
		return size.cx;
	}

	// AlphaBlend of an engine RGBA icon (alpha 0 = transparent). Reuses one
	// DIB section so per-frame HUD drawing does not allocate GDI objects.
	static void blit_rgba(HDC dc, const uint8_t* rgba, int w, int h, int x, int y, int tw, int th) {
		if (!rgba || w <= 0 || h <= 0 || tw <= 0 || th <= 0) return;
		static HBITMAP bitmap = nullptr;
		static HDC memdc = nullptr;
		static void* bits = nullptr;
		static int bw = 0, bh = 0;
		if (!bitmap || bw != w || bh != h) {
			if (bitmap) DeleteObject(bitmap);
			if (!memdc) memdc = CreateCompatibleDC(dc);
			BITMAPINFO bmi{};
			bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			bmi.bmiHeader.biWidth = w;
			bmi.bmiHeader.biHeight = -h;   // top-down
			bmi.bmiHeader.biPlanes = 1;
			bmi.bmiHeader.biBitCount = 32;
			bmi.bmiHeader.biCompression = BI_RGB;
			bitmap = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
			if (!bitmap || !bits) { bitmap = nullptr; return; }
			SelectObject(memdc, bitmap);
			bw = w; bh = h;
		}
		uint8_t* dst = (uint8_t*)bits;
		for (int i = 0; i != w * h; ++i) {
			dst[i * 4 + 0] = rgba[i * 4 + 2];   // B
			dst[i * 4 + 1] = rgba[i * 4 + 1];   // G
			dst[i * 4 + 2] = rgba[i * 4 + 0];   // R
			dst[i * 4 + 3] = rgba[i * 4 + 3];   // A
		}
		BLENDFUNCTION blend{};
		blend.BlendOp = AC_SRC_OVER;
		blend.SourceConstantAlpha = 255;
		blend.AlphaFormat = AC_SRC_ALPHA;
		AlphaBlend(dc, x, y, tw, th, memdc, 0, 0, w, h, blend);
	}

	struct card_line_t {
		std::string key, label;
		bool enabled = true;
		bool active = false;
		int icon = -1;   // command_icon from the engine (unit id or cmdicons frame)
		int unit = -1;   // produced unit id, -1 for plain orders
	};

	static std::vector<card_line_t> parse_card(const char* text) {
		std::vector<card_line_t> out;
		if (!text) return out;
		const char* p = std::strchr(text, '\n');
		if (!p) return out;
		++p;
		while (*p) {
			const char* end = std::strchr(p, '\n');
			std::string line = end ? std::string(p, end) : std::string(p);
			// KEY \t Label \t enabled \t icon \t minerals \t gas \t affordable \t
			// requires \t desc \t active \t command_icon \t ...
			std::vector<std::string> f;
			size_t start = 0;
			for (;;) {
				size_t tab = line.find('\t', start);
				f.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
				if (tab == std::string::npos) break;
				start = tab + 1;
			}
			card_line_t c;
			if (f.size() > 1) { c.key = f[0]; c.label = f[1]; }
			if (f.size() > 2) c.enabled = f[2] != "0";
			if (f.size() > 3) c.unit = std::atoi(f[3].c_str());
			if (f.size() > 9) c.active = f[9] == "1";
			if (f.size() > 10) c.icon = std::atoi(f[10].c_str());
			out.push_back(c);
			if (!end) break;
			p = end + 1;
		}
		return out;
	}

	void draw_resources(HDC dc) {
		int p = my_player;
		int ri = int(my_race);
		if (ri < 0 || ri > 2) ri = 0;
		int used = st.supply_used[p][ri].raw_value / 2;
		int total = std::min<int>(200, available_supply(p, (size_t)ri).raw_value / 2);
		char minerals[32], gas[32], supply[32];
		std::snprintf(minerals, sizeof(minerals), "%d", int(st.current_minerals[p]));
		std::snprintf(gas, sizeof(gas), "%d", int(st.current_gas[p]));
		std::snprintf(supply, sizeof(supply), "%d/%d", used, total);

		// #resources{top:4px;right:7px;padding:2px 7px;gap:12px}: 14px icons from
		// game/icons.grp (0 minerals, 1+race gas, 4+race supply).
		const int icon = 14, icon_gap = 3, gap = 12, y = 5;
		int frames[3] = { 0, 1 + ri, 4 + ri };
		const char* values[3] = { minerals, gas, supply };
		int width[3];
		for (int i = 0; i != 3; ++i)
			width[i] = icon + icon_gap + text_width(dc, fonts().normal, values[i]);
		int x = 633 - 7 - (width[0] + width[1] + width[2] + 2 * gap);
		const COLORREF value_color = RGB(229, 230, 199);
		for (int i = 0; i != 3; ++i) {
			const uint8_t* res = render_raw_icon(frames[i]);
			if (res) blit_rgba(dc, res, icon_scratch_w, icon_scratch_h, x, y, icon, icon);
			text(dc, fonts().normal, value_color, x + icon + icon_gap, y, values[i]);
			x += width[i] + gap;
		}
	}

	void draw_unit_info(HDC dc) {
		if (card_text.empty()) return;
		std::string head(card_text.c_str());
		size_t nl = head.find('\n');
		if (nl != std::string::npos) head.resize(nl);
		std::vector<std::string> f;
		size_t start = 0;
		for (;;) {
			size_t tab = head.find('\t', start);
			f.push_back(head.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
			if (tab == std::string::npos) break;
			start = tab + 1;
		}
		const int cx = kInfoX + kInfoW / 2;
		int y = kInfoY + 3;
		std::string name;
		if (current_selection.size() > 1) name = std::to_string((int)current_selection.size()) + " units selected";
		else name = f.empty() ? std::string() : f[0];
		text(dc, fonts().title, RGB(238, 231, 201), cx, y, name.c_str(), TA_CENTER);
		y += 16;
		std::string hp = f.size() > 1 ? f[1] : std::string();
		if (hp.rfind("HP ", 0) == 0) hp.erase(0, 3);
		if (!hp.empty()) {
			// Green above 2/3, yellow above 1/3, red below, as in the original.
			int cur = 0, max = 0;
			if (std::sscanf(hp.c_str(), "%d/%d", &cur, &max) == 2 && max > 0) {
				int pct = cur * 100 / max;
				COLORREF c = pct > 66 ? RGB(88, 181, 78) : pct >= 33 ? RGB(218, 193, 72) : RGB(211, 73, 56);
				text(dc, fonts().normal, c, cx, y, hp.c_str(), TA_CENTER);
				// health bar under the number
				int bar_w = 96, bar_h = 4;
				int bx = cx - bar_w / 2, by = kInfoY + kInfoH - 6;
				RECT r{ bx, by, bx + bar_w, by + bar_h };
				HBRUSH bg = CreateSolidBrush(RGB(23, 32, 21));
				FillRect(dc, &r, bg);
				DeleteObject(bg);
				RECT fill{ bx + 1, by + 1, bx + 1 + (bar_w - 2) * pct / 100, by + bar_h - 1 };
				HBRUSH fg = CreateSolidBrush(c);
				FillRect(dc, &fill, fg);
				DeleteObject(fg);
			}
			y += 14;
		}
		if (f.size() > 2 && !f[2].empty())
			text(dc, fonts().normal, RGB(170, 205, 231), cx, y, f[2].c_str(), TA_CENTER);
		if (f.size() > 3 && !f[3].empty())
			text(dc, fonts().small, RGB(232, 183, 214), cx, kInfoY + kInfoH - 20, f[3].c_str(), TA_CENTER);
	}

	static void wrapped_label(HDC dc, HFONT font, COLORREF color, int x, int y, int w,
	                          const char* label, int line_height) {
		// The card cells are 36px wide; break at spaces and hard-wrap long words.
		std::string rest = label;
		int line = 0;
		while (!rest.empty() && line < 2) {
			size_t take = std::string::npos;
			if (text_width(dc, font, rest.c_str()) > w) {
				size_t space = rest.find_last_of(' ', w / 2);
				take = space == std::string::npos ? rest.size() : space;
				while (take && text_width(dc, font, rest.substr(0, take).c_str()) > w) --take;
				if (!take) take = 1;
			}
			std::string part = rest.substr(0, take);
			text(dc, font, color, x, y + line * line_height, part.c_str(), TA_CENTER);
			if (take == std::string::npos) break;
			while (take < rest.size() && rest[take] == ' ') ++take;
			rest.erase(0, take);
			++line;
		}
	}

	static int order_icon_frame(const char* label) {
		// Plain orders: frames in unit/cmdbtns/cmdicons.grp (web/classic.js orderIcons).
		struct entry { const char* name; int frame; };
		static const entry table[] = {
			{"Move",228},{"Stop",229},{"Attack",230},{"Gather",231},{"Repair",232},
			{"Return Cargo",233},{"Cancel",236},{"Back",236},{"Halt Construction",236},
			{"Patrol",254},{"Hold",255},{"Hold Position",255},{"Set Rally Point",286},
			{"Lift Off",282},{"Land",283},{"Burrow",259},{"Unburrow",260},
			{"Stim Pack",237},{"Siege Mode",245},{"Tank Mode",246},
		};
		for (const entry& e : table)
			if (std::strcmp(e.name, label) == 0) return e.frame;
		return -1;
	}

	static int menu_icon_frame(const char* label, int race) {
		static const int build[3] = { 257, 234, 272 };   // zerg, terran, protoss
		static const int advanced[3] = { 258, 235, 273 };
		if (race < 0 || race > 2) race = 1;
		if (std::strcmp(label, "Build") == 0) return build[race];
		if (std::strcmp(label, "Advanced") == 0 || std::strcmp(label, "Advanced Build") == 0)
			return advanced[race];
		return -1;
	}

	void draw_command_card(HDC dc, const std::vector<card_line_t>& lines) {
		int race = int(my_race);
		for (int slot = 0; slot != 9; ++slot) {
			int index = slot_command[slot];
			if (index < 0 || index >= int(lines.size())) continue;
			const card_line_t& c = lines[index];
			int gx = slot % 3, gy = slot / 3;
			int left = kCardX + gx * (kCardW + kCardGapX);
			int top = kCardY + gy * (kCardH + kCardGapY);

			// Same selection rule as the web UI: engine command icon, else the
			// produced unit, else the fixed order icon.
			int frame = c.icon >= 0 ? c.icon : c.unit >= 0 ? c.unit : order_icon_frame(c.label.c_str());
			if (frame < 0) frame = menu_icon_frame(c.label.c_str(), race);
			int ramp = !c.enabled ? 1 : c.active ? 2 : 0;
			const uint8_t* icon = render_cmd_icon(frame, ramp);
			if (icon) {
				blit_rgba(dc, icon, icon_scratch_w, icon_scratch_h, left, top,
				          icon_scratch_w, icon_scratch_h);
			} else {
				COLORREF label_color = c.enabled ? RGB(185, 232, 150) : RGB(112, 124, 100);
				wrapped_label(dc, fonts().tiny, label_color, left + kCardW / 2, top + 2,
				              kCardW - 2, c.label.c_str(), 8);
			}
			if (!c.key.empty() && c.key[0] != 27)
				text(dc, fonts().tiny, RGB(231, 213, 120), left + kCardW - 2, top + 1,
				     c.key.c_str(), TA_RIGHT);
		}
	}

	void draw_overlay(HDC dc, int width, int height) {
		static bool logged = false;
		if (!logged) {
			logged = true;
			ui::log("HUD overlay %dx%d console=%d\n", width, height, console_ready ? 1 : 0);
		}
		// The window is created at the native 640x480 console resolution, so the
		// classic pixel geometry applies directly.
		if (width != kScreenW || height != kScreenH) return;
		rebuild_slots();
		std::vector<card_line_t> lines = parse_card(card_text.c_str());
		draw_resources(dc);
		draw_unit_info(dc);
		draw_command_card(dc, lines);
	}
};

}  // namespace openscbw

#endif
