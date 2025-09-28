/*
 * warpd - A modal keyboard-driven pointing system.
 *
 * © 2019 Raheman Vaiya (see: LICENSE).
 */

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <io.h>
#include <fcntl.h>
#include <windows.h>
#include <winuser.h>

extern "C" {
#include "../warpd.h"

// Global variables
static HWND icon_wnd;
static HMENU icon_menu;
static std::string config_path;
static std::string config_dir;

static const std::vector<std::string> icon_menu_items = {
	"edit config",
	"help",
	"exit",
};

struct platform *platform;

uint64_t get_time_us()
{
    static LARGE_INTEGER tps = {0}; // ticks per second
	LARGE_INTEGER ticks;

    if (!tps.QuadPart)
        assert(QueryPerformanceFrequency(&tps));

	QueryPerformanceCounter(&ticks);
	return (ticks.QuadPart * 1E6) / tps.QuadPart;
}

static LRESULT CALLBACK IconWindowProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	switch (Msg) {
		case WM_CLOSE:
			ShowWindow(hWnd, SW_HIDE);
			return 1;
			break;
		case WM_USER:
			if (lParam == WM_RBUTTONDOWN) {
				POINT pt;
				GetCursorPos(&pt);
				TrackPopupMenu(icon_menu, TPM_RIGHTALIGN,
						pt.x, pt.y,
						0,
						icon_wnd,
						NULL);
			}
			break;

		case WM_COMMAND:
			if (wParam < icon_menu_items.size()) {
				const std::string& item = icon_menu_items[wParam];
				if (item == "help") {
					ShellExecute(NULL, "open", "https://github.com/rvaiya/warpd/blob/master/warpd.1.md", NULL, NULL, SW_SHOWNORMAL);
				} else if (item == "exit") {
					NOTIFYICONDATA nic = {0};
					nic.cbSize = sizeof(NOTIFYICONDATA);
					nic.uID = 0;

					Shell_NotifyIconA(NIM_DELETE, &nic);
					exit(0);
				} else if (item == "edit config") {
					// TODO: make this path globally accessible
					ShellExecute(NULL, "edit", config_path.c_str(), NULL, NULL, SW_SHOWNORMAL);
				}
			}
			break;
	}

	return DefWindowProc(hWnd, Msg, wParam, lParam);
}

static void init_icon(HICON icon)
{
	static WNDCLASS wc = {0};
	static bool init = false;

	const char CLASS_NAME[] = "warpd-iconwindow";

	HINSTANCE hInstance = GetModuleHandle(NULL);

	wc.lpfnWndProc = IconWindowProc; // Window callback function
	wc.hInstance = hInstance;
	wc.lpszClassName = CLASS_NAME;
	wc.hbrBackground = CreateSolidBrush(RGB(255,0,0));

	RegisterClass(&wc);

	icon_wnd = CreateWindowEx(WS_EX_TOOLWINDOW, CLASS_NAME, "warpd", WS_OVERLAPPEDWINDOW, 1, 1, 1, 1, NULL, NULL, hInstance, NULL);

	assert(icon_wnd);

	NOTIFYICONDATA nic = {0};

	strcpy_s(nic.szTip, "warpd");
	nic.hIcon = icon;
	nic.cbSize = sizeof(NOTIFYICONDATA);
	nic.hWnd = icon_wnd;
	nic.uID = 0;
	nic.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_STATE | NIF_GUID;
	nic.uCallbackMessage = WM_USER;
	nic.dwStateMask = NIS_HIDDEN;
	nic.dwState = 0;

	Shell_NotifyIconA(NIM_ADD, &nic);

	icon_menu = CreatePopupMenu();
	for (size_t i = 0; i < icon_menu_items.size(); i++)
		AppendMenu(icon_menu, MF_STRING, static_cast<UINT_PTR>(i), icon_menu_items[i].c_str());
}

static DWORD WINAPI icon_thread(void *arg) 
{
	HICON icon = LoadIcon(GetModuleHandleA(NULL), "IDI_APPLICATION");
	init_icon(icon);

	while (true) {
		MSG msg;
		GetMessage(&msg, 0, 0, 0);
		DispatchMessage(&msg);
	}

	return 0;
}

static int platform_main(struct platform *_platform)
{
	platform = _platform;
	parse_config(config_path.c_str());
	init_mouse();
	init_hints();

	daemon_loop(config_path.c_str()); // FIXME: pass in a proper path + implement monitor_file

	return 0;
}

void redirect_stdout()
{
	HANDLE hStdHandle = GetStdHandle(STD_OUTPUT_HANDLE);
	int hConHandle = _open_osfhandle(reinterpret_cast<intptr_t>(hStdHandle), _O_TEXT);
	FILE *fp = _fdopen( hConHandle, "w" );
	*stdout = *fp;
	setvbuf( stdout, NULL, _IONBF, 0 );
}

int WINAPI WinMain (HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nShowCmd)
{
	CreateMutex( NULL, TRUE, "warpd" );

	if (GetLastError() == ERROR_ALREADY_EXISTS) {
		MessageBox(NULL, "warpd is already running", "", MB_OK|MB_ICONSTOP);
		exit(0);
	}

	// Use modern C++ string handling
	char appdata_path[MAX_PATH];
	if (GetEnvironmentVariableA("APPDATA", appdata_path, MAX_PATH) > 0) {
		config_dir = std::string(appdata_path) + "\\warpd";
		config_path = config_dir + "\\warpd.conf";
	} else {
		// Fallback
		config_dir = "C:\\Users\\Default\\AppData\\Roaming\\warpd";
		config_path = config_dir + "\\warpd.conf";
	}

	CreateDirectoryA(config_dir.c_str(), NULL);
	HANDLE fh = CreateFileA(config_path.c_str(), GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0);
	if (fh != INVALID_HANDLE_VALUE) {
		CloseHandle(fh);
	}

	CreateThread(0, 0, icon_thread, 0, 0, NULL);

	platform_run(platform_main);

	return 0;
}

} // extern "C"
