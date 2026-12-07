// windows/gui_main.cpp — native Windows frontend for OpenSCBW.
//
// This is the user-facing Windows entry point: a small Win32 launcher picks the
// game-data folder and a map, then hands control to the shared OpenBW gameplay
// layer (web/sandbox.h) which renders through windows/win32_backend.cpp.
//
// Deliberately C++ + plain Win32/GDI, no Java, no SDL, no OpenGL. Windows 7 x86
// is the compatibility floor; the same source builds x64 and ARM later.
//
// Usage (all optional):
//   OpenSCBW.exe [--data <dir>] [--maps <dir>] [--map <file>] [--race terran|zerg|protoss]
//                [--slot <n>] [--play] [--auto] [--validate]
//   --play      start the game immediately instead of showing the launcher
//   --auto      exit after the game window closes
//   --validate  check paths and exit (0 = ok, 2 = problem); useful for scripts

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "sandbox.h"
#include "native_hud.h"
#include "win32_overlay.h"

using namespace bwgame;

// ---------------------------------------------------------------------------
// Diagnostics: the GUI has no console, so log to OutputDebugString and a file.
// ---------------------------------------------------------------------------
namespace bwgame {
namespace ui {
static FILE* log_file = nullptr;
void log_str(a_string str) {
	if (!log_file) {
		char path[MAX_PATH];
		DWORD n = GetTempPathA(sizeof(path), path);
		if (n && n + 20 < sizeof(path)) std::strcat(path, "openscbw.log");
		else std::strcpy(path, "openscbw.log");
		log_file = std::fopen(path, "ab");
	}
	if (log_file) { std::fwrite(str.data(), 1, str.size(), log_file); std::fflush(log_file); }
	OutputDebugStringA(std::string(str.data(), str.size()).c_str());
}
void fatal_error_str(a_string str) {
	log_str(str);
	OutputDebugStringA("\n");
	throw std::runtime_error(std::string(str.data(), str.size()));
}
}
}

namespace {

// --- string/path helpers ---------------------------------------------------
std::string ansi_from_wide(const std::wstring& w) {
	if (w.empty()) return {};
	int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s((size_t)n, '\0');
	if (n) WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
	return s;
}

std::wstring wide_from_ansi(const std::string& s) {
	if (s.empty()) return {};
	int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), nullptr, 0);
	std::wstring w((size_t)n, L'\0');
	if (n) MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), &w[0], n);
	return w;
}

std::wstring join_path(const std::wstring& dir, const wchar_t* name) {
	if (dir.empty()) return name;
	wchar_t last = dir.back();
	if (last == L'\\' || last == L'/') return dir + name;
	return dir + L"\\" + name;
}

bool file_exists_ci(const std::wstring& dir, const wchar_t* name) {
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW(join_path(dir, L"*").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return false;
	bool found = false;
	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
		if (_wcsicmp(fd.cFileName, name) == 0) { found = true; break; }
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	return found;
}

bool has_ext_ci(const wchar_t* name, const wchar_t* ext) {
	size_t n = wcslen(name), m = wcslen(ext);
	if (n < m) return false;
	return _wcsicmp(name + (n - m), ext) == 0;
}

// --- settings (HKCU\Software\OpenSCBW) -------------------------------------
const wchar_t* kRegKey = L"Software\\OpenSCBW";
std::wstring reg_get(const wchar_t* name) {
	HKEY key;
	std::wstring out;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegKey, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
		wchar_t buf[32768];
		DWORD size = sizeof(buf);
		DWORD type = 0;
		if (RegQueryValueExW(key, name, nullptr, &type, (BYTE*)buf, &size) == ERROR_SUCCESS && type == REG_SZ)
			out.assign(buf, size / sizeof(wchar_t) ? (size / sizeof(wchar_t)) - 1 : 0);
		RegCloseKey(key);
	}
	return out;
}
void reg_set(const wchar_t* name, const std::wstring& value) {
	HKEY key;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
		RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)value.c_str(),
		               (DWORD)((value.size() + 1) * sizeof(wchar_t)));
		RegCloseKey(key);
	}
}

// --- launcher state --------------------------------------------------------
struct MapEntry {
	std::wstring path;
	std::wstring label;
};

HINSTANCE g_instance = nullptr;
HWND g_main = nullptr;
HWND g_title = nullptr;
HWND g_data_edit = nullptr;
HWND g_maps_edit = nullptr;
HWND g_list = nullptr;
HWND g_race = nullptr;
HWND g_play = nullptr;
HWND g_status = nullptr;
HFONT g_font = nullptr;
HFONT g_title_font = nullptr;

std::wstring g_data_dir;
std::wstring g_maps_dir;
std::vector<MapEntry> g_maps;
bool g_auto = false;
bool g_starting = false;

enum {
	ID_DATA_BROWSE = 100,
	ID_MAPS_BROWSE,
	ID_MAP_LIST,
	ID_RACE,
	ID_PLAY,
	ID_EXIT,
};

bool data_ready() {
	return file_exists_ci(g_data_dir, L"StarDat.mpq") &&
	       file_exists_ci(g_data_dir, L"BrooDat.mpq") &&
	       file_exists_ci(g_data_dir, L"patch_rt.mpq");
}

std::wstring data_status() {
	if (g_data_dir.empty()) return L"Choose the folder containing StarDat.mpq, BrooDat.mpq and patch_rt.mpq.";
	if (data_ready()) return L"Game data ready.";
	std::wstring missing;
	const wchar_t* required[] = { L"StarDat.mpq", L"BrooDat.mpq", L"patch_rt.mpq" };
	for (const wchar_t* name : required)
		if (!file_exists_ci(g_data_dir, name)) {
			if (!missing.empty()) missing += L", ";
			missing += name;
		}
	return L"Missing: " + missing;
}

void update_status() {
	std::wstring text = data_status();
	if (!g_maps.empty()) text += L"  Maps: " + std::to_wstring(g_maps.size()) + L".";
	SetWindowTextW(g_status, text.c_str());
}

void scan_maps_recursive(const std::wstring& dir, const std::wstring& rel, int depth) {
	if (depth > 8 || g_maps.size() >= 20000) return;
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW(join_path(dir, L"*").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
		std::wstring full = join_path(dir, fd.cFileName);
		std::wstring next_rel = rel.empty() ? fd.cFileName : rel + L"\\" + fd.cFileName;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			scan_maps_recursive(full, next_rel, depth + 1);
		} else if (has_ext_ci(fd.cFileName, L".scm") || has_ext_ci(fd.cFileName, L".scx")) {
			g_maps.push_back({ full, next_rel });
			if (g_maps.size() >= 20000) break;
		}
	} while (FindNextFileW(h, &fd));
	FindClose(h);
}

void rebuild_map_list() {
	g_maps.clear();
	if (!g_maps_dir.empty()) scan_maps_recursive(g_maps_dir, L"", 0);
	std::sort(g_maps.begin(), g_maps.end(), [](const MapEntry& a, const MapEntry& b) {
		return _wcsicmp(a.label.c_str(), b.label.c_str()) < 0;
	});
	SendMessageW(g_list, LB_RESETCONTENT, 0, 0);
	for (const MapEntry& m : g_maps)
		SendMessageW(g_list, LB_ADDSTRING, 0, (LPARAM)m.label.c_str());
	if (!g_maps.empty()) SendMessageW(g_list, LB_SETCURSEL, 0, 0);
	SetWindowTextW(g_maps_edit, g_maps_dir.c_str());
	SetWindowTextW(g_data_edit, g_data_dir.c_str());
	update_status();
}

bool browse_folder(HWND owner, const wchar_t* title, std::wstring& out) {
	BROWSEINFOW bi{};
	bi.hwndOwner = owner;
	bi.lpszTitle = title;
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
	LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
	if (!pidl) return false;
	wchar_t path[MAX_PATH];
	bool ok = SHGetPathFromIDListW(pidl, path) != FALSE;
	CoTaskMemFree(pidl);
	if (ok) out = path;
	return ok;
}

race_t race_from_index(int index) {
	if (index == 1) return race_t::zerg;
	if (index == 2) return race_t::protoss;
	return race_t::terran;
}

// --- game session ----------------------------------------------------------
static openscbw::hud_play_ui* g_hud = nullptr;
static void hud_overlay_entry(HDC dc, int width, int height) {
	if (g_hud) g_hud->draw_overlay(dc, width, height);
}

void run_game(const std::string& data_dir, const std::string& map_file, int slot, race_t race) {
	// The native HUD is laid out for the original 640x480 console; everything
	// below the playfield is drawn by hud_play_ui.
	const int screen_width = openscbw::hud_play_ui::kScreenW;
	const int screen_height = openscbw::hud_play_ui::kScreenH;
	auto clock = std::chrono::high_resolution_clock();
	auto load_start = clock.now();

	auto load_data_file = data_loading::data_files_directory(data_dir.c_str());
	game_player player(load_data_file);
	openscbw::hud_play_ui ui(std::move(player), slot, race);
	ui.exit_on_close = false;
	ui.load_data_file = [&](a_vector<uint8_t>& data, a_string filename) {
		load_data_file(data, std::move(filename));
	};
	ui.init();
	ui.load_console();

	data_loading::mpq_file<> map_loader(map_file.c_str());
	setup_melee(ui.player.st(), map_loader, slot, race);

	ui.wnd.create("StarCraft", 0, 0, screen_width, screen_height);
	ui.resize(screen_width, screen_height);
	ui.set_image_data();
	xy start = ui.game_st.start_locations[slot];
	ui.screen_pos = start - xy(screen_width / 2, int(ui.camera_height()) / 2);

	g_hud = &ui;
	native_overlay::present_hook = &hud_overlay_entry;

	ui::log("loaded in %dms - map '%s', %dx%d, slot %d\n",
		(int)std::chrono::duration_cast<std::chrono::milliseconds>(clock.now() - load_start).count(),
		ui.game_st.scenario_name, (int)ui.game_st.map_width, (int)ui.game_st.map_height, slot);

	const auto frame_time = std::chrono::milliseconds(42);
	auto last_frame = clock.now();
	while (!ui.window_closed) {
		auto now = clock.now();
		int steps = 0;
		while (now - last_frame >= frame_time && steps < 8) {
			last_frame += frame_time;
			++steps;
			if (!ui.outgoing.empty()) {
				ui.apply_commands(slot, ui.outgoing.data(), ui.outgoing.size());
				ui.outgoing.clear();
			}
			ui.state_functions::next_frame();
		}
		ui.update();
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	}
	native_overlay::present_hook = nullptr;
	g_hud = nullptr;
	ui.wnd.destroy();
}

void set_launcher_enabled(bool enabled) {
	EnableWindow(g_data_edit, enabled);
	EnableWindow(g_maps_edit, enabled);
	EnableWindow(g_list, enabled);
	EnableWindow(g_race, enabled);
	EnableWindow(g_play, enabled);
	EnableWindow(GetDlgItem(g_main, ID_DATA_BROWSE), enabled);
	EnableWindow(GetDlgItem(g_main, ID_MAPS_BROWSE), enabled);
}

void start_selected_game() {
	if (g_starting) return;
	int index = (int)SendMessageW(g_list, LB_GETCURSEL, 0, 0);
	if (index < 0 || index >= (int)g_maps.size()) {
		MessageBoxW(g_main, L"Select a map first.", L"StarCraft", MB_ICONINFORMATION);
		return;
	}
	if (!data_ready()) {
		MessageBoxW(g_main, data_status().c_str(), L"Game data", MB_ICONWARNING);
		return;
	}
	int race_index = (int)SendMessageW(g_race, CB_GETCURSEL, 0, 0);
	reg_set(L"DataDir", g_data_dir);
	reg_set(L"MapsDir", g_maps_dir);
	reg_set(L"Race", std::to_wstring(race_index < 0 ? 0 : race_index));

	g_starting = true;
	set_launcher_enabled(false);
	ShowWindow(g_main, SW_HIDE);
	std::string error;
	try {
		run_game(ansi_from_wide(g_data_dir), ansi_from_wide(g_maps[index].path), 0,
		         race_from_index(race_index));
	} catch (const std::exception& e) {
		error = e.what();
	} catch (...) {
		error = "Unknown error while starting the game.";
	}
	g_starting = false;
	set_launcher_enabled(true);
	ShowWindow(g_main, SW_SHOW);
	SetForegroundWindow(g_main);
	update_status();
	if (!error.empty())
		MessageBoxA(g_main, error.c_str(), "StarCraft", MB_ICONERROR);
	if (g_auto) PostMessageW(g_main, WM_CLOSE, 0, 0);
}

// --- window plumbing -------------------------------------------------------
void layout_controls(HWND hwnd) {
	RECT r;
	GetClientRect(hwnd, &r);
	int m = 16;
	int w = r.right - r.left - m * 2;
	int right_w = 230;
	int left_w = w - right_w - m;

	MoveWindow(g_title, m, 10, w, 36, TRUE);
	MoveWindow(GetDlgItem(hwnd, 1), m, 52, left_w, 18, TRUE);
	MoveWindow(g_data_edit, m, 72, left_w - 104, 26, TRUE);
	MoveWindow(GetDlgItem(hwnd, ID_DATA_BROWSE), m + left_w - 96, 72, 96, 26, TRUE);

	MoveWindow(GetDlgItem(hwnd, 2), m, 110, left_w, 18, TRUE);
	MoveWindow(g_maps_edit, m, 130, left_w - 104, 26, TRUE);
	MoveWindow(GetDlgItem(hwnd, ID_MAPS_BROWSE), m + left_w - 96, 130, 96, 26, TRUE);

	int list_y = 166;
	int list_h = r.bottom - list_y - 54;
	if (list_h < 80) list_h = 80;
	MoveWindow(g_list, m, list_y, left_w, list_h, TRUE);

	int x = m + left_w + m;
	MoveWindow(GetDlgItem(hwnd, 3), x, 110, right_w, 18, TRUE);
	MoveWindow(g_race, x, 130, right_w, 200, TRUE);
	MoveWindow(g_play, x, 176, right_w, 40, TRUE);
	MoveWindow(GetDlgItem(hwnd, ID_EXIT), x, 222, right_w, 32, TRUE);

	MoveWindow(g_status, m, r.bottom - 40, w, 32, TRUE);
}

LRESULT CALLBACK launcher_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	switch (msg) {
	case WM_CREATE: {
		g_title = CreateWindowExW(0, L"STATIC", L"StarCraft", WS_CHILD | WS_VISIBLE | SS_LEFT,
			0, 0, 0, 0, hwnd, nullptr, g_instance, nullptr);
		CreateWindowExW(0, L"STATIC", L"Game data folder", WS_CHILD | WS_VISIBLE,
			0, 0, 0, 0, hwnd, (HMENU)1, g_instance, nullptr);
		g_data_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
			WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY,
			0, 0, 0, 0, hwnd, nullptr, g_instance, nullptr);
		CreateWindowExW(0, L"BUTTON", L"Browse...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			0, 0, 0, 0, hwnd, (HMENU)ID_DATA_BROWSE, g_instance, nullptr);

		CreateWindowExW(0, L"STATIC", L"Maps folder", WS_CHILD | WS_VISIBLE,
			0, 0, 0, 0, hwnd, (HMENU)2, g_instance, nullptr);
		g_maps_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
			WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY,
			0, 0, 0, 0, hwnd, nullptr, g_instance, nullptr);
		CreateWindowExW(0, L"BUTTON", L"Browse...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			0, 0, 0, 0, hwnd, (HMENU)ID_MAPS_BROWSE, g_instance, nullptr);

		g_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
			WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
			0, 0, 0, 0, hwnd, (HMENU)ID_MAP_LIST, g_instance, nullptr);

		CreateWindowExW(0, L"STATIC", L"Race", WS_CHILD | WS_VISIBLE,
			0, 0, 0, 0, hwnd, (HMENU)3, g_instance, nullptr);
		g_race = CreateWindowExW(0, L"COMBOBOX", L"",
			WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, hwnd, (HMENU)ID_RACE, g_instance, nullptr);
		SendMessageW(g_race, CB_ADDSTRING, 0, (LPARAM)L"Terran");
		SendMessageW(g_race, CB_ADDSTRING, 0, (LPARAM)L"Zerg");
		SendMessageW(g_race, CB_ADDSTRING, 0, (LPARAM)L"Protoss");
		SendMessageW(g_race, CB_SETCURSEL, 0, 0);

		g_play = CreateWindowExW(0, L"BUTTON", L"Play", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
			0, 0, 0, 0, hwnd, (HMENU)ID_PLAY, g_instance, nullptr);
		CreateWindowExW(0, L"BUTTON", L"Exit", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			0, 0, 0, 0, hwnd, (HMENU)ID_EXIT, g_instance, nullptr);

		g_status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
			0, 0, 0, 0, hwnd, nullptr, g_instance, nullptr);

		g_font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
			L"Segoe UI");
		g_title_font = CreateFontW(-30, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
			L"Segoe UI");
		if (!g_font) g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
		if (!g_title_font) g_title_font = g_font;
		SendMessageW(g_title, WM_SETFONT, (WPARAM)g_title_font, TRUE);
		for (HWND h : { g_data_edit, g_maps_edit, g_list, g_race, g_play, g_status,
		                GetDlgItem(hwnd, 1), GetDlgItem(hwnd, 2), GetDlgItem(hwnd, 3),
		                GetDlgItem(hwnd, ID_DATA_BROWSE), GetDlgItem(hwnd, ID_MAPS_BROWSE),
		                GetDlgItem(hwnd, ID_EXIT) })
			SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);

		layout_controls(hwnd);
		return 0;
	}
	case WM_SIZE:
		if (g_title) layout_controls(hwnd);
		return 0;
	case WM_GETMINMAXINFO: {
		auto* mmi = (MINMAXINFO*)lp;
		mmi->ptMinTrackSize.x = 760;
		mmi->ptMinTrackSize.y = 520;
		return 0;
	}
	case WM_COMMAND: {
		int id = LOWORD(wp);
		int code = HIWORD(wp);
		if (id == ID_DATA_BROWSE) {
			std::wstring dir = g_data_dir;
			if (browse_folder(hwnd, L"Select the folder with StarDat.mpq, BrooDat.mpq and patch_rt.mpq", dir)) {
				g_data_dir = dir;
				SetWindowTextW(g_data_edit, g_data_dir.c_str());
				reg_set(L"DataDir", g_data_dir);
				update_status();
			}
			return 0;
		}
		if (id == ID_MAPS_BROWSE) {
			std::wstring dir = g_maps_dir;
			if (browse_folder(hwnd, L"Select a folder with .scm/.scx maps", dir)) {
				g_maps_dir = dir;
				reg_set(L"MapsDir", g_maps_dir);
				rebuild_map_list();
			}
			return 0;
		}
		if (id == ID_PLAY || (id == ID_MAP_LIST && code == LBN_DBLCLK)) {
			start_selected_game();
			return 0;
		}
		if (id == ID_EXIT) {
			DestroyWindow(hwnd);
			return 0;
		}
		return 0;
	}
	case WM_DESTROY:
		if (g_title_font && g_title_font != g_font) DeleteObject(g_title_font);
		if (g_font) DeleteObject(g_font);
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool create_launcher() {
	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = launcher_proc;
	wc.hInstance = g_instance;
	wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	wc.hIcon = LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
	wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
	wc.lpszClassName = L"OpenSCBWLauncher";
	if (!RegisterClassExW(&wc)) return false;

	RECT r{ 0, 0, 1000, 680 };
	AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
	g_main = CreateWindowExW(0, wc.lpszClassName, L"StarCraft - OpenSCBW",
		WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
		r.right - r.left, r.bottom - r.top, nullptr, nullptr, g_instance, nullptr);
	return g_main != nullptr;
}

void load_settings() {
	g_data_dir = reg_get(L"DataDir");
	g_maps_dir = reg_get(L"MapsDir");
	int race = 0;
	std::wstring race_text = reg_get(L"Race");
	if (!race_text.empty()) race = _wtoi(race_text.c_str());
	if (race < 0 || race > 2) race = 0;
	if (g_race) SendMessageW(g_race, CB_SETCURSEL, race, 0);
}

}  // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show) {
	g_instance = instance;
	SetProcessDPIAware();
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

	bool play_now = false;
	bool validate = false;
	std::wstring cli_data, cli_maps, cli_map;
	int cli_race = -1;
	int cli_slot = 0;
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	for (int i = 1; i < argc; ++i) {
		std::wstring a = argv[i];
		auto next = [&](std::wstring& out) { if (i + 1 < argc) out = argv[++i]; };
		if (a == L"--data") next(cli_data);
		else if (a == L"--maps") next(cli_maps);
		else if (a == L"--map") next(cli_map);
		else if (a == L"--race") {
			std::wstring r; next(r);
			if (_wcsicmp(r.c_str(), L"zerg") == 0) cli_race = 1;
			else if (_wcsicmp(r.c_str(), L"protoss") == 0) cli_race = 2;
			else cli_race = 0;
		} else if (a == L"--slot") {
			std::wstring s; next(s); cli_slot = _wtoi(s.c_str());
		} else if (a == L"--play") play_now = true;
		else if (a == L"--auto") { play_now = true; g_auto = true; }
		else if (a == L"--validate") validate = true;
	}
	if (argv) LocalFree(argv);

	if (!create_launcher()) {
		MessageBoxW(nullptr, L"Cannot create the launcher window.", L"StarCraft", MB_ICONERROR);
		return 1;
	}
	load_settings();
	if (!cli_data.empty()) g_data_dir = cli_data;
	if (!cli_maps.empty()) g_maps_dir = cli_maps;
	if (cli_race >= 0) SendMessageW(g_race, CB_SETCURSEL, cli_race, 0);

	rebuild_map_list();
	if (!cli_map.empty()) {
		std::wstring wanted = cli_map;
		int found = -1;
		for (size_t i = 0; i < g_maps.size(); ++i)
			if (_wcsicmp(g_maps[i].path.c_str(), wanted.c_str()) == 0 ||
			    _wcsicmp(g_maps[i].label.c_str(), wanted.c_str()) == 0) { found = (int)i; break; }
		if (found < 0) {
			// The map may be outside the selected maps folder; add it explicitly.
			g_maps.push_back({ wanted, wanted });
			SendMessageW(g_list, LB_ADDSTRING, 0, (LPARAM)wanted.c_str());
			found = (int)g_maps.size() - 1;
		}
		SendMessageW(g_list, LB_SETCURSEL, found, 0);
	}

	if (validate) {
		bool ok = data_ready() && !g_maps.empty();
		if (!ok) {
			std::wstring text = data_status();
			if (g_maps.empty()) text += L"\nNo .scm/.scx maps found in the selected folder.";
			MessageBoxW(g_main, text.c_str(), L"StarCraft validation", MB_ICONWARNING);
			DestroyWindow(g_main);
			return 2;
		}
		DestroyWindow(g_main);
		return 0;
	}

	ShowWindow(g_main, show ? show : SW_SHOW);
	UpdateWindow(g_main);

	if (play_now) {
		// Let the launcher finish painting before the engine takes over.
		PostMessageW(g_main, WM_COMMAND, MAKEWPARAM(ID_PLAY, BN_CLICKED), 0);
	}

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	CoUninitialize();
	return 0;
}
