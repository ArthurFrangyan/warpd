#include "windows.hpp"
#include <vector>
#include <memory>
#include <stdexcept>
#include <algorithm>
#include <string>
#include <cstdint>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

#define TRANSPARENT_COLOR RGB(0,0,1)
#define AcquireMutex(mtx) assert(WaitForSingleObject(mtx, INFINITE) == WAIT_OBJECT_0)

// RAII wrapper for Windows handles
class HandleWrapper {
public:
    explicit HandleWrapper(HANDLE handle) : handle_(handle) {}
    ~HandleWrapper() { if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }
    
    HANDLE get() const { return handle_; }
    HANDLE release() { HANDLE h = handle_; handle_ = nullptr; return h; }
    
    HandleWrapper(const HandleWrapper&) = delete;
    HandleWrapper& operator=(const HandleWrapper&) = delete;
    
    HandleWrapper(HandleWrapper&& other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
    HandleWrapper& operator=(HandleWrapper&& other) noexcept {
        if (this != &other) {
            if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }
    
private:
    HANDLE handle_;
};

// RAII wrapper for GDI objects
class GDIObjectWrapper {
public:
    explicit GDIObjectWrapper(HGDIOBJ obj) : obj_(obj) {}
    ~GDIObjectWrapper() { if (obj_) DeleteObject(obj_); }
    
    HGDIOBJ get() const { return obj_; }
    HGDIOBJ release() { HGDIOBJ obj = obj_; obj_ = nullptr; return obj; }
    
    GDIObjectWrapper(const GDIObjectWrapper&) = delete;
    GDIObjectWrapper& operator=(const GDIObjectWrapper&) = delete;
    
    GDIObjectWrapper(GDIObjectWrapper&& other) noexcept : obj_(other.obj_) { other.obj_ = nullptr; }
    GDIObjectWrapper& operator=(GDIObjectWrapper&& other) noexcept {
        if (this != &other) {
            if (obj_) DeleteObject(obj_);
            obj_ = other.obj_;
            other.obj_ = nullptr;
        }
        return *this;
    }
    
private:
    HGDIOBJ obj_;
};

static DWORD ui_thread_id;
static HANDLE mtx;

struct box {
	RECT rect;
	COLORREF color;
};

struct screen {
	/* Position in the virtual screen space */
	int x;
	int y;
	int w;
	int h;
	
	struct hint hints[4096];
	struct box boxes[128];

	size_t nboxes;
	size_t nhints;

	HANDLE mtx;
	HWND overlay;
	HDC memdc;
	HBITMAP dib;
	HBITMAP old_bmp;
	uint32_t *pixels;
	int stride;
	RECT monitor_rect;
	RECT work_rect;
	bool overlay_covering_monitor;
	bool overlay_visible;
};

static COLORREF hint_bgcol;
static COLORREF hint_fgcol;
static uint8_t hint_bg_alpha = 0xFF;
static uint8_t hint_fg_alpha = 0xFF;
static int hint_border_radius = 0;
static GDIObjectWrapper hint_font_wrapper(nullptr);

static std::vector<screen> screens;

static inline uint32_t colorref_to_argb(COLORREF color, uint8_t alpha = 0xFF)
{
	uint8_t a = alpha;
	uint8_t r = GetRValue(color);
	uint8_t g = GetGValue(color);
	uint8_t b = GetBValue(color);

	if (a < 0xFF) {
		r = static_cast<uint8_t>((r * a + 127) / 255);
		g = static_cast<uint8_t>((g * a + 127) / 255);
		b = static_cast<uint8_t>((b * a + 127) / 255);
	}

	return (static_cast<uint32_t>(alpha) << 24) |
	       (static_cast<uint32_t>(r) << 16) |
	       (static_cast<uint32_t>(g) << 8) |
	       static_cast<uint32_t>(b);
}

static inline bool clip_rect_to_screen(const RECT &rect, int width, int height, RECT &out)
{
	out.left = std::max<LONG>(rect.left, 0);
	out.top = std::max<LONG>(rect.top, 0);
	out.right = std::min<LONG>(rect.right, static_cast<LONG>(width));
	out.bottom = std::min<LONG>(rect.bottom, static_cast<LONG>(height));
	return !(out.left >= out.right || out.top >= out.bottom);
}

static inline void fill_rect_argb(struct screen *scr, const RECT &rect, uint32_t argb)
{
	if (!scr->pixels)
		return;

	RECT clipped;
	if (!clip_rect_to_screen(rect, scr->w, scr->h, clipped))
		return;

	for (int y = clipped.top; y < clipped.bottom; ++y) {
		uint32_t *row = scr->pixels + static_cast<size_t>(y) * scr->stride;
		for (int x = clipped.left; x < clipped.right; ++x)
			row[x] = argb;
	}
}

static inline void ensure_alpha_opaque(struct screen *scr, const RECT &rect, uint32_t bg_argb)
{
	if (!scr->pixels)
		return;

	RECT clipped;
	if (!clip_rect_to_screen(rect, scr->w, scr->h, clipped))
		return;

	for (int y = clipped.top; y < clipped.bottom; ++y) {
		uint32_t *row = scr->pixels + static_cast<size_t>(y) * scr->stride;
		for (int x = clipped.left; x < clipped.right; ++x) {
			if (row[x] != bg_argb)
				row[x] |= 0xFF000000u;
		}
	}
}

static void set_overlay_region(struct screen *scr, bool cover_monitor);
static void ensure_taskbar_on_top(void);

static void present_screen(struct screen *scr)
{
	if (!scr->memdc)
		return;

	bool has_content = (scr->nhints > 0) || (scr->nboxes > 0);
	if (!has_content) {
		if (scr->overlay_visible) {
			SetWindowPos(scr->overlay, HWND_NOTOPMOST,
				    scr->monitor_rect.left, scr->monitor_rect.top,
				    scr->monitor_rect.right - scr->monitor_rect.left,
				    scr->monitor_rect.bottom - scr->monitor_rect.top,
				    SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_HIDEWINDOW);
			scr->overlay_visible = false;
		}
		if (scr->overlay_covering_monitor)
			set_overlay_region(scr, false);
		return;
	}

	if (!scr->overlay_covering_monitor)
		set_overlay_region(scr, true);

	POINT src = {0, 0};
	POINT dst = {scr->x, scr->y};
	SIZE size = {scr->w, scr->h};
	BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
	if (!scr->overlay_visible) {
		ShowWindow(scr->overlay, SW_SHOWNOACTIVATE);
		scr->overlay_visible = true;
	}
	SetWindowPos(scr->overlay, HWND_TOPMOST, scr->x, scr->y, scr->w, scr->h,
		    SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
	UpdateLayeredWindow(scr->overlay, NULL, &dst, &size, scr->memdc, &src, 0, &blend, ULW_ALPHA);
	SetWindowPos(scr->overlay, HWND_TOPMOST, 0, 0, 0, 0,
		    SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER);
	ensure_taskbar_on_top();
}

static void init_screen_surface(struct screen *scr)
{
	HDC screen_dc = GetDC(NULL);
	if (!screen_dc)
		throw std::runtime_error("Failed to acquire screen DC");

	scr->memdc = CreateCompatibleDC(screen_dc);
	ReleaseDC(NULL, screen_dc);
	if (!scr->memdc)
		throw std::runtime_error("Failed to create memory DC");

	BITMAPINFO bmi = {0};
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = scr->w;
	bmi.bmiHeader.biHeight = -scr->h; // Top-down
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	void *bits = nullptr;
	scr->dib = CreateDIBSection(scr->memdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
	if (!scr->dib || !bits)
		throw std::runtime_error("Failed to create overlay DIB section");

	scr->old_bmp = static_cast<HBITMAP>(SelectObject(scr->memdc, scr->dib));
	scr->pixels = static_cast<uint32_t *>(bits);
	scr->stride = scr->w;
	std::fill_n(scr->pixels, static_cast<size_t>(scr->stride) * scr->h, 0);
	SetBkMode(scr->memdc, TRANSPARENT);
}

static void destroy_screen_surface(struct screen *scr)
{
	if (scr->memdc) {
		if (scr->old_bmp)
			SelectObject(scr->memdc, scr->old_bmp);
		if (scr->dib)
			DeleteObject(scr->dib);
		DeleteDC(scr->memdc);
	}
	scr->memdc = NULL;
	scr->dib = NULL;
	scr->old_bmp = NULL;
	scr->pixels = NULL;
	scr->stride = 0;
}

static void draw_hints(struct screen *scr)
{
	try {
		if (!scr->memdc || !scr->pixels)
			return;

		HFONT old_font = NULL;

		// Draw boxes to pixel buffer
		for (size_t i = 0; i < scr->nboxes; i++) {
			RECT box_rect = scr->boxes[i].rect;
			fill_rect_argb(scr, box_rect, colorref_to_argb(scr->boxes[i].color));
		}

		// Draw hints background in pixel buffer
		uint32_t bg_argb = colorref_to_argb(hint_bgcol, hint_bg_alpha);
		for (size_t i = 0; i < scr->nhints; i++) {
			const struct hint *h = &scr->hints[i];
			RECT rect = {h->x, h->y, h->x + h->w, h->y + h->h};
			fill_rect_argb(scr, rect, bg_argb);
		}

		// Draw hints text via GDI on top
		SetTextColor(scr->memdc, hint_fgcol);
		if (hint_font_wrapper.get())
			old_font = static_cast<HFONT>(SelectObject(scr->memdc, hint_font_wrapper.get()));

		for (size_t i = 0; i < scr->nhints; i++) {
			RECT rect = {scr->hints[i].x, scr->hints[i].y, scr->hints[i].x + scr->hints[i].w, scr->hints[i].y + scr->hints[i].h};
			int label_len = MultiByteToWideChar(CP_UTF8, 0, scr->hints[i].label, -1, NULL, 0);
			if (label_len > 0) {
				std::vector<wchar_t> wlabel(label_len);
				MultiByteToWideChar(CP_UTF8, 0, scr->hints[i].label, -1, wlabel.data(), label_len);
				DrawTextW(scr->memdc, wlabel.data(), -1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
			} else {
				DrawTextA(scr->memdc, scr->hints[i].label, -1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
			}
			ensure_alpha_opaque(scr, rect, bg_argb);
		}

		if (old_font)
			SelectObject(scr->memdc, old_font);

		present_screen(scr);
	} catch (const std::exception& e) {
		// Log error but don't crash the application
		OutputDebugStringA(("Error in draw_hints: " + std::string(e.what()) + "\n").c_str());
	}
}

static void clear(struct screen *scr)
{
	if (!scr->pixels)
		return;

	std::fill_n(scr->pixels, static_cast<size_t>(scr->stride) * scr->h, 0);
}

static void redraw(struct screen *scr)
{
	try {
		clear(scr);
		
		draw_hints(scr);
	} catch (const std::exception& e) {
		// Log error but don't crash the application
		OutputDebugStringA(("Error in redraw: " + std::string(e.what()) + "\n").c_str());
	}
}

LRESULT CALLBACK OverlayRedrawProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	if (Msg == WM_PAINT) {
		for (size_t i = 0; i < screens.size(); i++) {
			if (screens[i].overlay == hWnd)
				redraw(&screens[i]);
		}
	}

	return DefWindowProc(hWnd, Msg, wParam, lParam);
}

static void set_overlay_region(struct screen *scr, bool cover_monitor)
{
	const RECT &target = cover_monitor ? scr->monitor_rect : scr->work_rect;

	int left = target.left - scr->monitor_rect.left;
	int top = target.top - scr->monitor_rect.top;
	int right = target.right - scr->monitor_rect.left;
	int bottom = target.bottom - scr->monitor_rect.top;

	HRGN region = CreateRectRgn(left, top, right, bottom);
	if (!region)
		return;

	if (!SetWindowRgn(scr->overlay, region, FALSE))
		DeleteObject(region);

	scr->overlay_covering_monitor = cover_monitor;
}

static void ensure_taskbar_on_top(void)
{
	HWND taskbar = FindWindowA("Shell_TrayWnd", NULL);
	if (taskbar) {
		SetWindowPos(taskbar, HWND_TOPMOST, 0, 0, 0, 0,
			    SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER);
	}
}

static HWND create_overlay(const RECT &monitor_rect, const RECT &work_rect)
{
	static WNDCLASS wc = {0};
	static bool init = false;

	const char CLASS_NAME[] = "warpd";

	HINSTANCE hInstance = GetModuleHandle(NULL);

	if (!init) {
		wc.lpfnWndProc = OverlayRedrawProc; // Window callback function
		wc.hInstance = hInstance;
		wc.lpszClassName = CLASS_NAME;
		RegisterClass(&wc);
		init = true;
	}

	DWORD ex_style = WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
	int x = monitor_rect.left;
	int y = monitor_rect.top;
	int w = monitor_rect.right - monitor_rect.left;
	int h = monitor_rect.bottom - monitor_rect.top;

	HWND wnd = CreateWindowEx(
		ex_style,
		CLASS_NAME,
		"",
		WS_POPUP,
		x,
		y,
		w,
		h,
		NULL,
		NULL,
		hInstance,
		NULL);

	assert(wnd);

	SetWindowPos(wnd, HWND_NOTOPMOST, x, y, w, h,
		    SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_HIDEWINDOW);
	return wnd;
}
static BOOL CALLBACK screenCallback(HMONITOR mon, HDC hdc, LPRECT lprcMonitor, LPARAM dwData)
{
	AcquireMutex(mtx);

	screens.emplace_back();
	struct screen *scr = &screens.back();
	ZeroMemory(scr, sizeof(*scr));

	MONITORINFO mi = {0};
	mi.cbSize = sizeof(mi);
	if (!GetMonitorInfo(mon, &mi)) {
		if (lprcMonitor) {
			mi.rcMonitor = *lprcMonitor;
			mi.rcWork = mi.rcMonitor;
		} else {
			ZeroMemory(&mi, sizeof(mi));
		}
	}

	RECT monitor_rect = mi.rcMonitor;
	RECT work_rect = mi.rcWork;
	if (work_rect.right <= work_rect.left || work_rect.bottom <= work_rect.top)
		work_rect = monitor_rect;

	scr->x = monitor_rect.left;
	scr->y = monitor_rect.top;
	scr->w = monitor_rect.right - monitor_rect.left;
	scr->h = monitor_rect.bottom - monitor_rect.top;
	scr->monitor_rect = monitor_rect;
	scr->work_rect = work_rect;
	scr->overlay_covering_monitor = false;
	scr->overlay_visible = false;

	BOOL result = TRUE;
	try {
		scr->overlay = create_overlay(monitor_rect, work_rect);
		set_overlay_region(scr, false);
		init_screen_surface(scr);
		clear(scr);
		present_screen(scr);
		ShowWindow(scr->overlay, SW_HIDE);
		scr->overlay_visible = false;
	} catch (const std::exception &e) {
		OutputDebugStringA(("screenCallback error: " + std::string(e.what()) + "\n").c_str());
		destroy_screen_surface(scr);
		if (scr->overlay) {
			DestroyWindow(scr->overlay);
			scr->overlay = NULL;
		}
		screens.pop_back();
		result = FALSE;
	} catch (...) {
		OutputDebugStringA("screenCallback error: unknown exception\n");
		destroy_screen_surface(scr);
		if (scr->overlay) {
			DestroyWindow(scr->overlay);
			scr->overlay = NULL;
		}
		screens.pop_back();
		result = FALSE;
	}

	ReleaseMutex(mtx);

	return result;
}

/* Main draw loop. */

static DWORD WINAPI uithread(void *arg)
{
	HANDLE init_event = reinterpret_cast<HANDLE>(arg);

	EnumDisplayMonitors(nullptr, nullptr, screenCallback, 0);

	if (init_event)
		SetEvent(init_event);

	MSG msg;
	while (GetMessage(&msg, nullptr, 0, 0)) {
		AcquireMutex(mtx);

		DispatchMessage(&msg);

		if (msg.message == WM_USER)
			redraw(reinterpret_cast<struct screen *>(msg.lParam));

		ReleaseMutex(mtx);
	}

	return 0;
}

/* internal screen API */

extern "C" void wn_screen_redraw(struct screen *scr)
{
	PostThreadMessage(ui_thread_id, WM_USER, 0, (LPARAM)scr);
}

extern "C" void wn_screen_set_hints(struct screen *scr, struct hint *hints, size_t nhints)
{
	AcquireMutex(mtx);

	assert(nhints < sizeof scr->hints / sizeof scr->hints[0]);
	memcpy(scr->hints, hints, sizeof(struct hint) * nhints);
	scr->nhints = nhints;

	ReleaseMutex(mtx);
}

extern "C" void wn_screen_get_dimensions(struct screen *scr, int *xoff, int *yoff, int *w, int *h)
{
	if (xoff) *xoff = scr->x;
	if (yoff) *yoff = scr->y;
	if (w) *w = scr->w;
	if (h) *h = scr->h;
}

extern "C" void wn_screen_add_box(struct screen *scr, int x, int y, int w, int h, COLORREF color)
{
	AcquireMutex(mtx);

	assert(scr->nboxes < sizeof scr->boxes / sizeof scr->boxes[0]);

	struct box *box = &scr->boxes[scr->nboxes];

	box->rect.top = y;
	box->rect.left = x;
	box->rect.right = x + w;
	box->rect.bottom = y + h;

	box->color = color;
	scr->nboxes++;

	ReleaseMutex(mtx);
}

extern "C" void wn_screen_clear(struct screen *scr)
{
	AcquireMutex(mtx);

	scr->nboxes = 0;
	scr->nhints = 0;

	ReleaseMutex(mtx);
}

extern "C" void wn_screen_set_hintinfo(COLORREF _hint_bgcol, COLORREF _hint_fgcol)
{
	hint_bg_alpha = static_cast<uint8_t>((static_cast<uint32_t>(_hint_bgcol) >> 24) & 0xFF);
	hint_fg_alpha = static_cast<uint8_t>((static_cast<uint32_t>(_hint_fgcol) >> 24) & 0xFF);
	if (!hint_fg_alpha)
		hint_fg_alpha = 0xFF;

	hint_bgcol = _hint_bgcol & 0x00FFFFFF;
	hint_fgcol = _hint_fgcol & 0x00FFFFFF;
}

extern "C" void wn_screen_set_hint_font(const char *font_family, int font_size)
{
	try {
		// Clean up old font using RAII
		hint_font_wrapper = GDIObjectWrapper(nullptr);

		// Create new font
		if (font_family && strlen(font_family) > 0) {
			// Convert font family to wide string using RAII
			int family_len = MultiByteToWideChar(CP_UTF8, 0, font_family, -1, NULL, 0);
			if (family_len > 0) {
				std::vector<wchar_t> wfont_family(family_len);
				MultiByteToWideChar(CP_UTF8, 0, font_family, -1, wfont_family.data(), family_len);
				
				HFONT font = CreateFontW(
					font_size > 0 ? font_size : 14,  // Height
					0,                               // Width
					0,                               // Escapement
					0,                               // Orientation
					FW_NORMAL,                       // Weight
					FALSE,                           // Italic
					FALSE,                           // Underline
					FALSE,                           // StrikeOut
					DEFAULT_CHARSET,                 // CharSet
					OUT_DEFAULT_PRECIS,              // OutPrecision
					CLIP_DEFAULT_PRECIS,             // ClipPrecision
					ANTIALIASED_QUALITY,             // Quality
					DEFAULT_PITCH | FF_DONTCARE,     // PitchAndFamily
					wfont_family.data()              // FaceName
				);
				
				if (!font) {
					throw std::runtime_error("Failed to create font");
				}
				
				hint_font_wrapper = GDIObjectWrapper(font);
			}
		}
	} catch (const std::exception& e) {
		// Log error but don't crash the application
		OutputDebugStringA(("Error in wn_screen_set_hint_font: " + std::string(e.what()) + "\n").c_str());
	}
}

extern "C" void wn_screen_set_hint_border_radius(int radius)
{
	hint_border_radius = radius;
}

extern "C" void wn_init_screen()
{
	try {
		mtx = CreateMutex(0, 0, NULL);
		if (!mtx) {
			throw std::runtime_error("Failed to create mutex");
		}

		// Create event for proper synchronization
		static HandleWrapper init_event_wrapper(CreateEvent(NULL, TRUE, FALSE, NULL));
		if (!init_event_wrapper.get()) {
			throw std::runtime_error("Failed to create initialization event");
		}
		
		HANDLE thread_handle = CreateThread(0, 0, uithread, init_event_wrapper.get(), 0, &ui_thread_id);
		if (!thread_handle) {
			throw std::runtime_error("Failed to create UI thread");
		}
		CloseHandle(thread_handle); // We only need the thread ID
		
		// Wait for initialization to complete with timeout
		DWORD result = WaitForSingleObject(init_event_wrapper.get(), 5000); // 5 second timeout
		if (result != WAIT_OBJECT_0) {
			// Fallback to sleep if event wait fails
			Sleep(200);
			OutputDebugStringA("Warning: Screen initialization timeout, using fallback\n");
		}
	} catch (const std::exception& e) {
		// Log error and terminate gracefully (no exceptions across extern "C" boundary)
		OutputDebugStringA(("Critical error in wn_init_screen: " + std::string(e.what()) + "\n").c_str());
		ExitProcess(1);
	}
}

extern "C" struct screen *wn_get_screen_at(int x, int y)
{
	for (size_t i = 0; i < screens.size(); i++) {
		if (
			x >= screens[i].x && x <= screens[i].x + screens[i].w &&
			y >= screens[i].y && y <= screens[i].y + screens[i].h
		)
			return &screens[i];
	}

	return NULL;
}

extern "C" size_t wn_get_screen_count()
{
	return screens.size();
}

extern "C" struct screen *wn_get_screen_by_index(size_t index)
{
	if (index < screens.size()) {
		return &screens[index];
	}
	return NULL;
}
