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
#include <memory>
#include <stdexcept>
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
	try {
		static WNDCLASS wc = {0};
		static bool init = false;

		const char CLASS_NAME[] = "warpd-iconwindow";

		HINSTANCE hInstance = GetModuleHandle(NULL);
		if (!hInstance) {
			throw std::runtime_error("Failed to get module handle");
		}

		wc.lpfnWndProc = IconWindowProc; // Window callback function
		wc.hInstance = hInstance;
		wc.lpszClassName = CLASS_NAME;
		wc.hbrBackground = CreateSolidBrush(RGB(255,0,0));

		if (!RegisterClass(&wc)) {
			DWORD error = GetLastError();
			if (error != ERROR_CLASS_ALREADY_EXISTS) {
				throw std::runtime_error("Failed to register window class: " + std::to_string(error));
			}
		}

		icon_wnd = CreateWindowEx(WS_EX_TOOLWINDOW, CLASS_NAME, "warpd", WS_OVERLAPPEDWINDOW, 1, 1, 1, 1, NULL, NULL, hInstance, NULL);

		if (!icon_wnd) {
			throw std::runtime_error("Failed to create icon window");
		}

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

		if (!Shell_NotifyIconA(NIM_ADD, &nic)) {
			throw std::runtime_error("Failed to add system tray icon");
		}

		icon_menu = CreatePopupMenu();
		if (!icon_menu) {
			throw std::runtime_error("Failed to create popup menu");
		}
		
		for (size_t i = 0; i < icon_menu_items.size(); i++) {
			if (!AppendMenu(icon_menu, MF_STRING, static_cast<UINT_PTR>(i), icon_menu_items[i].c_str())) {
				throw std::runtime_error("Failed to add menu item: " + icon_menu_items[i]);
			}
		}
	} catch (const std::exception& e) {
		OutputDebugStringA(("Error in init_icon: " + std::string(e.what()) + "\n").c_str());
		throw;
	}
}

static DWORD WINAPI icon_thread(void *arg) 
{
	try {
		HICON icon = LoadIcon(GetModuleHandleA(NULL), "IDI_APPLICATION");
		if (!icon) {
			throw std::runtime_error("Failed to load application icon");
		}
		
		init_icon(icon);

		while (true) {
			MSG msg;
			if (GetMessage(&msg, 0, 0, 0) <= 0) {
				break; // WM_QUIT received
			}
			DispatchMessage(&msg);
		}
	} catch (const std::exception& e) {
		OutputDebugStringA(("Error in icon_thread: " + std::string(e.what()) + "\n").c_str());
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
	try {
		HANDLE mutex = CreateMutex(NULL, TRUE, "warpd");
		if (!mutex) {
			throw std::runtime_error("Failed to create mutex");
		}

		if (GetLastError() == ERROR_ALREADY_EXISTS) {
			MessageBox(NULL, "warpd is already running", "", MB_OK|MB_ICONSTOP);
			CloseHandle(mutex);
			return 0;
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

		// Create config directory if it doesn't exist
		if (!CreateDirectoryA(config_dir.c_str(), NULL)) {
			DWORD error = GetLastError();
			if (error != ERROR_ALREADY_EXISTS) {
				throw std::runtime_error("Failed to create config directory: " + std::to_string(error));
			}
		}
		
		// Create default config file if it doesn't exist
		HANDLE fh = CreateFileA(config_path.c_str(), GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0);
		if (fh != INVALID_HANDLE_VALUE) {
			CloseHandle(fh);
		} else {
			DWORD error = GetLastError();
			if (error != ERROR_FILE_EXISTS) {
				// Log warning but don't fail
				OutputDebugStringA(("Warning: Could not create config file: " + std::to_string(error) + "\n").c_str());
			}
		}

		// Create icon thread
		HANDLE thread_handle = CreateThread(0, 0, icon_thread, 0, 0, NULL);
		if (!thread_handle) {
			throw std::runtime_error("Failed to create icon thread");
		}
		CloseHandle(thread_handle); // We don't need to keep the handle

		platform_run(platform_main);

		// Clean up mutex
		CloseHandle(mutex);
		return 0;
	} catch (const std::exception& e) {
		// Show error message to user
		std::string error_msg = "warpd error: " + std::string(e.what());
		MessageBoxA(NULL, error_msg.c_str(), "warpd", MB_OK | MB_ICONERROR);
		OutputDebugStringA((error_msg + "\n").c_str());
		return 1;
	}
}

} // extern "C"
