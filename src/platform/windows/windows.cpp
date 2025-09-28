#define UNICODE 1
#include <cstring>
#include <cstdlib>
#include <vector>
#include <memory>
#include <unordered_map>
#include <stdexcept>
#include <algorithm>
#include <string>

extern "C" {
#include "windows.hpp"

static int keyboard_grabbed = 0;

static struct input_event *grab_events;
static size_t ngrab_events;

static int is_grabbed_key(uint8_t code, uint8_t mods)
{
	for (size_t i = 0; i < ngrab_events; i++)
		if (grab_events[i].code == code && grab_events[i].mods == mods)
			return 1;

	return 0;
}

static const char *input_lookup_name(uint8_t code, int shifted);

static LRESULT CALLBACK keyboardHook(int nCode, WPARAM wParam, LPARAM lParam)
{
	KBDLLHOOKSTRUCT *ev = (KBDLLHOOKSTRUCT *)lParam;

	uint8_t code = ev->vkCode;
	uint8_t mods = 0;
	uint8_t pressed = 0;

	if (ev->flags & LLKHF_INJECTED)
		goto passthrough;

	// https://learn.microsoft.com/en-us/previous-versions/windows/desktop/legacy/ms644985(v=vs.85)
	switch (wParam) {
		case WM_KEYDOWN:
		case WM_SYSKEYDOWN:
			pressed = 1;
			break;
		case WM_KEYUP:
		case WM_SYSKEYUP:
			pressed = 0;
			break;
		default:
			goto passthrough;
	}

	mods = (
		((GetKeyState(VK_SHIFT) & 0x8000) ? PLATFORM_MOD_SHIFT : 0) |
		((GetKeyState(VK_CONTROL) & 0x8000) ? PLATFORM_MOD_CONTROL : 0) |
		((GetKeyState(VK_MENU) & 0x8000) ? PLATFORM_MOD_ALT : 0) |
		((GetKeyState(VK_LWIN) & 0x8000 || GetKeyState(VK_RWIN) & 0x8000) ? PLATFORM_MOD_META : 0));

	PostMessage(NULL, WM_KEY_EVENT, pressed << 16 | mods << 8 | code, 0);

	if (is_grabbed_key(code, mods))
		return 1;

	if (keyboard_grabbed)
		return 1;  // return non zero to consume the input

passthrough:
	return CallNextHookEx(NULL, nCode, wParam, lParam);
}

static COLORREF str_to_colorref(const char *s)
{
	if (!s || !*s)
		return RGB(0, 0, 0);

	if (s[0] == '#')
		s++;

	size_t len = strlen(s);
	if (len != 6 && len != 8)
		return RGB(0, 0, 0);

	unsigned long value = strtoul(s, nullptr, 16);
	uint8_t r, g, b, a = 0xFF;

	if (len == 6) {
		r = static_cast<uint8_t>((value >> 16) & 0xFF);
		g = static_cast<uint8_t>((value >> 8) & 0xFF);
		b = static_cast<uint8_t>(value & 0xFF);
	} else {
		r = static_cast<uint8_t>((value >> 24) & 0xFF);
		g = static_cast<uint8_t>((value >> 16) & 0xFF);
		b = static_cast<uint8_t>((value >> 8) & 0xFF);
		a = static_cast<uint8_t>(value & 0xFF);
	}

	COLORREF color = RGB(r, g, b);
	return color | (static_cast<COLORREF>(a) << 24);
}

static void utf8_encode(const wchar_t *wstr, char *buf, size_t buf_sz)
{
    int nw = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, buf, static_cast<int>(buf_sz), NULL, NULL);
    buf[nw] = 0;
}

/* Platform Implementation.  */

static void screen_clear(screen_t scr)
{
	wn_screen_clear(scr);
}

static void screen_draw_box(screen_t scr, int x, int y, int w, int h, const char *color)
{
	wn_screen_add_box(scr, x, y, w, h, str_to_colorref(color));
}

static struct input_event *input_next_event(int timeout)
{
	MSG msg;
	static struct input_event ev;

	UINT_PTR timer = SetTimer(0, 0, timeout, 0);

	while (true)
	{
		GetMessage(&msg, 0, 0, 0);
		TranslateMessage(&msg);
		DispatchMessage(&msg);

		switch (msg.message) {
			case WM_KEY_EVENT:
			ev.code = msg.wParam & 0xFF;
			ev.mods = (msg.wParam >> 8) & 0xFF;
			ev.pressed = (msg.wParam >> 16) & 0xFF;

			KillTimer(0, timer);
			return &ev;
			case WM_TIMER:
			KillTimer(0, timer);
			if (timeout)
				return NULL;
			break;
			case WM_FILE_UPDATED:
			return NULL;
			break;
		}
	}
}

static void init_hint(const char *bg, const char *fg, int border_radius, const char *font_family)
{
	COLORREF semi_transparent_black = RGB(0, 0, 0) |
		(static_cast<COLORREF>(0x40) << 24); /* 25% opaque black */
	COLORREF opaque_green = RGB(0, 255, 0) |
		(static_cast<COLORREF>(0xFF) << 24);

	wn_screen_set_hintinfo(semi_transparent_black, opaque_green);
	wn_screen_set_hint_border_radius(border_radius);
	wn_screen_set_hint_font(font_family, 14); // Default font size of 14
}

//====================================================================================

void screen_list(screen_t scr[MAX_SCREENS], size_t *n)
{
	*n = wn_get_screen_count();
	if (*n > MAX_SCREENS) {
		*n = MAX_SCREENS;
	}
	
	for (size_t i = 0; i < *n; i++) {
		scr[i] = wn_get_screen_by_index(i);
	}
}
//====================================================================================

void mouse_show()
{
	SystemParametersInfo(SPI_SETCURSORS, 0, NULL, 0);
}

void mouse_hide()
{
	static HCURSOR hCursor = 0;
	static HCURSOR cursor = 0;
	if (!hCursor) {
		uint8_t andmask[32*4];
		uint8_t xormask[32*4];

		memset(andmask, 0xFF, sizeof andmask);
		memset(xormask, 0x00, sizeof xormask);

		cursor = CreateCursor(GetModuleHandle(NULL),0,0,32,32, andmask, xormask);
		assert(cursor);
	}

	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32512);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32513);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32514);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32515);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32516);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32640);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32641);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32642);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32643);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32644);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32645);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32646);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32648);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32649);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32650);
	hCursor = static_cast<HCURSOR>(CopyImage(cursor, IMAGE_CURSOR, 0, 0, 0));
	SetSystemCursor(hCursor, 32651);
}

static void print_last_error()
{
	char *buf = NULL;

	FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			NULL, GetLastError(), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&buf, 0, NULL);

	printf("ERROR: %s\n", buf);
}

static struct input_event *input_wait(struct input_event *events, size_t n)
{
	grab_events = events;
	ngrab_events = n;

	while (true) {
		struct input_event *ev = input_next_event(0);

		if (!ev)
			return ev;

		for (size_t i = 0; i < n; i++)
			if (ev->pressed && events[i].code == ev->code && events[i].mods == ev->mods) {
				grab_events = NULL;
				ngrab_events = 0;

				return ev;
			}
	}
}

static void scroll(int direction)
{
	DWORD delta = -(DWORD)((float)WHEEL_DELTA/2.5);
	if (direction == SCROLL_UP)
		delta *= -1;

	mouse_event(MOUSEEVENTF_WHEEL, 0, 0, delta, 0);
}

static const char *input_lookup_name(uint8_t code, int shifted)
{
	static std::vector<std::string> keymap(256);
	static std::vector<std::string> shifted_keymap(256);
	static bool init = false;

	// FIXME: account for keymap changes.
	if (!init) {
		wchar_t buf[64];
		uint8_t state[256] = {0};

		for (int code = 0; code < 256; code++) {
			keymap[code].resize(64);
			shifted_keymap[code].resize(64);

			state[VK_SHIFT] = 0;
			int ret = ToUnicode(code, 0, state, buf, sizeof buf / sizeof buf[0], 0);
			utf8_encode(buf, keymap[code].data(), 64);
			if (!ret)
				keymap[code] = "UNKNOWN";

			state[VK_SHIFT] = 0xff;
			ret = ToUnicode(code, 0, state, buf, sizeof buf / sizeof buf[0], 0);
			utf8_encode(buf, shifted_keymap[code].data(), 64);
			if (!ret)
				shifted_keymap[code] = "UNKNOWN";

			// Use string operations instead of strcpy_s
			switch (keymap[code][0]) {
				case '\033': keymap[code] = "esc"; break;
				case '\x08': keymap[code] = "backspace"; break;
				case '\x0d': keymap[code] = "enter"; break;
				case '\x20': keymap[code] = "space"; break;
			}
		}

		// Fix up conflicting codes
		keymap[0x6E] = "decimal"; // Avoid conflict with "." (0xBE)
		shifted_keymap[0x6E] = "decimal"; // Avoid conflict with "." (0xBE)

		init = true;
	}

	if (shifted)
		return shifted_keymap[code].c_str();
	else
		return keymap[code].c_str();
}

static void send_key(uint8_t code, int pressed)
{
	INPUT input = {0};

	input.type = INPUT_KEYBOARD;
	input.ki.wVk = code;
	input.ki.dwFlags = pressed ? 0 : KEYEVENTF_KEYUP;

	SendInput(1, &input, sizeof(INPUT));
}

static void copy_selection()
{
	send_key(VK_CONTROL, 1);
	send_key('C', 1);
	send_key('C', 0);
	send_key(VK_CONTROL, 0);
}

static uint8_t input_lookup_code(const char *name, int *shifted)
{
	// TODO: fixme (eliminate input_lookup_code in platform.h and move reverse lookups into the calling code)
	
	if (!name || !shifted) {
		return 0;
	}

	try {
		std::string name_str(name);
		
		for (int i = 0; i < 256; i++) {
			if (name_str == input_lookup_name(i, 0)) {
				*shifted = 0;
				return static_cast<uint8_t>(i);
			} else if (name_str == input_lookup_name(i, 1)) {
				*shifted = 1;
				return static_cast<uint8_t>(i);
			}
		}
	} catch (const std::exception& e) {
		// Log error but don't crash
		OutputDebugStringA(("Error in input_lookup_code: " + std::string(e.what()) + "\n").c_str());
	}

	return 0;
}

static void mouse_get_position(screen_t *_scr, int *x, int *y)
{
	int sx, sy;

	POINT p;
	GetCursorPos(&p);

	struct screen *scr = wn_get_screen_at(p.x, p.y);
	assert(scr);

	wn_screen_get_dimensions(scr, &sx, &sy, NULL, NULL);

	if (_scr) *_scr = scr;
	if (x) *x = p.x - sx;
	if (y) *y = p.y - sy;
}

static void screen_get_dimensions(screen_t scr, int *w, int *h)
{
	wn_screen_get_dimensions(scr, NULL, NULL, w, h);
}

static void mouse_move(screen_t scr, int x, int y)
{
	int sx, sy;

	wn_screen_get_dimensions(scr, &sx, &sy, NULL, NULL);
	SetCursorPos(sx + x, sy + y);
}

static void input_grab_keyboard()
{
	for (int i = 0; i < 256; i++)
		if (GetKeyState(i))
			send_key(i, 0);

	keyboard_grabbed = 1;
}

static void input_ungrab_keyboard()
{
    keyboard_grabbed = 0;
}

void hint_draw(screen_t scr, struct hint *hints, size_t nhints)
{
	wn_screen_set_hints(scr, hints, nhints);
}

static void get_button_flags(int btn, DWORD *_up, DWORD *_down)
{
	DWORD up = MOUSEEVENTF_LEFTUP;
	DWORD down = MOUSEEVENTF_LEFTDOWN;
	switch (btn) {
		case 1: up = MOUSEEVENTF_LEFTUP; down = MOUSEEVENTF_LEFTDOWN; break;
		case 2: up = MOUSEEVENTF_MIDDLEUP; down = MOUSEEVENTF_MIDDLEDOWN; break;
		case 3: up = MOUSEEVENTF_RIGHTUP; down = MOUSEEVENTF_RIGHTDOWN; break;
	}

	if (_down) *_down = down;
	if (_up) *_up = up;
}

static void mouse_click(int btn)
{
	INPUT inputs[2] = {0};
	DWORD up, down;

	get_button_flags(btn, &up, &down);

	inputs[0].type = INPUT_MOUSE;
	inputs[0].mi.dwFlags = down;

	inputs[1].type = INPUT_MOUSE;
	inputs[1].mi.dwFlags = up;

	SendInput(2, inputs, sizeof(INPUT));
}

static void mouse_down(int btn)
{
	INPUT input = {0};

	input.type = INPUT_MOUSE;
	get_button_flags(btn, NULL, &input.mi.dwFlags);

	SendInput(1, &input, sizeof(INPUT));
}

static void mouse_up(int btn)
{
	INPUT input = {0};

	input.type = INPUT_MOUSE;
	get_button_flags(btn, &input.mi.dwFlags, NULL);

	SendInput(1, &input, sizeof(INPUT));
}

static void commit()
{
	screen_t scr;
	mouse_get_position(&scr, NULL, NULL);
	wn_screen_redraw(scr);
}

void platform_run(int (*main)(struct platform *platform))
{
	try {
		HHOOK hook = SetWindowsHookEx(WH_KEYBOARD_LL, keyboardHook, GetModuleHandle(NULL), 0);
		if (!hook) {
			throw std::runtime_error("Failed to set keyboard hook");
		}
		
		wn_init_screen();

		static struct platform platform = {0};

		platform.init_hint = init_hint;
		platform.hint_draw = hint_draw;
		platform.screen_draw_box = screen_draw_box;
		platform.input_next_event = input_next_event;
		platform.input_wait = input_wait;
		platform.screen_clear = screen_clear;

		platform.screen_get_dimensions = screen_get_dimensions;
		platform.screen_list = screen_list;
		platform.scroll = scroll;
		platform.mouse_click = mouse_click;
		platform.mouse_down = mouse_down;
		platform.mouse_get_position = mouse_get_position;
		platform.mouse_hide = mouse_hide;
		platform.mouse_move = mouse_move;
		platform.mouse_show = mouse_show;
		platform.mouse_up = mouse_up;
		platform.input_ungrab_keyboard = input_ungrab_keyboard;
		platform.commit = commit;
		platform.copy_selection = copy_selection;
		platform.input_grab_keyboard = input_grab_keyboard;
		platform.input_lookup_code = input_lookup_code;
		platform.input_lookup_name = input_lookup_name;
		platform.monitor_file = wn_monitor_file;

		int result = main(&platform);
		
		// Clean up hook
		UnhookWindowsHookEx(hook);
		
		exit(result);
	} catch (const std::exception& e) {
		// Log critical error
		OutputDebugStringA(("Critical error in platform_run: " + std::string(e.what()) + "\n").c_str());
		exit(1);
	}
}

} // extern "C"
