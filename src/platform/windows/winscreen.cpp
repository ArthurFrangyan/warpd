#include "windows.hpp"
#include <vector>
#include <memory>
#include <map>
#include <unordered_map>
#include <stdexcept>
#include <algorithm>
#include <string>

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
	HDC dc;
};

static COLORREF hint_bgcol;
static COLORREF hint_fgcol;
static GDIObjectWrapper hint_font_wrapper(nullptr);
static int hint_border_radius = 0;

static std::vector<screen> screens;

// Improved brush cache with better performance
class BrushCache {
private:
    std::unordered_map<COLORREF, GDIObjectWrapper> cache_;
    
public:
    HBRUSH getBrush(COLORREF color) {
        auto it = cache_.find(color);
        if (it != cache_.end()) {
            return static_cast<HBRUSH>(it->second.get());
        }
        
        HBRUSH brush = CreateSolidBrush(color);
        if (!brush) {
            throw std::runtime_error("Failed to create solid brush");
        }
        
        cache_.emplace(color, GDIObjectWrapper(brush));
        return brush;
    }
    
    void clear() {
        cache_.clear();
    }
};

static BrushCache brush_cache;

static void draw_hints(struct screen *scr)
{
	try {
		// Use RAII for brush management
		GDIObjectWrapper bgbrush_wrapper(CreateSolidBrush(hint_bgcol));
		if (!bgbrush_wrapper.get()) {
			throw std::runtime_error("Failed to create background brush");
		}
		
		HBRUSH bgbrush = static_cast<HBRUSH>(bgbrush_wrapper.get());
		HFONT old_font = NULL;

		SetBkColor(scr->dc, hint_bgcol);
		SetTextColor(scr->dc, hint_fgcol);

		// Set the hint font if available
		if (hint_font_wrapper.get()) {
			old_font = static_cast<HFONT>(SelectObject(scr->dc, hint_font_wrapper.get()));
		}

		for (size_t i = 0; i < scr->nhints; i++) {
			RECT rect;
			const struct hint *h = &scr->hints[i];

			rect.left = h->x;
			rect.top = h->y;
			rect.right = h->x + h->w;
			rect.bottom = h->y + h->h;

			// Draw background with optional border radius
			if (hint_border_radius > 0) {
				// For now, use regular rectangle. TODO: implement rounded rectangles
				FillRect(scr->dc, &rect, bgbrush);
			} else {
				FillRect(scr->dc, &rect, bgbrush);
			}

			// Convert UTF-8 to wide string for proper Unicode support
			int label_len = MultiByteToWideChar(CP_UTF8, 0, h->label, -1, NULL, 0);
			if (label_len > 0) {
				// Use RAII for string management
				std::vector<wchar_t> wlabel(label_len);
				MultiByteToWideChar(CP_UTF8, 0, h->label, -1, wlabel.data(), label_len);
				
				// Draw text with proper Unicode support
				DrawTextW(scr->dc, wlabel.data(), -1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
			} else {
				// Fallback to ANSI if UTF-8 conversion fails
				DrawTextA(scr->dc, h->label, -1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
			}
		}

		// Restore old font
		if (old_font) {
			SelectObject(scr->dc, old_font);
		}
	} catch (const std::exception& e) {
		// Log error but don't crash the application
		OutputDebugStringA(("Error in draw_hints: " + std::string(e.what()) + "\n").c_str());
	}
}

static void clear(struct screen *scr)
{
	RECT rect;
	static GDIObjectWrapper br_wrapper(nullptr);
	
	if (!br_wrapper.get()) {
		HBRUSH br = CreateSolidBrush(TRANSPARENT_COLOR);
		if (!br) {
			throw std::runtime_error("Failed to create transparent brush");
		}
		br_wrapper = GDIObjectWrapper(br);
	}

	rect.left = scr->x;
	rect.top = scr->y;
	rect.right = scr->x + scr->w;
	rect.bottom = scr->y + scr->h;

	FillRect(scr->dc, &rect, static_cast<HBRUSH>(br_wrapper.get()));
}

static void redraw(struct screen *scr)
{
	try {
		clear(scr);
		
		// Use the improved brush cache
		for (size_t i = 0; i < scr->nboxes; i++) {
			COLORREF color = scr->boxes[i].color;
			HBRUSH brush = brush_cache.getBrush(color);
			FillRect(scr->dc, &scr->boxes[i].rect, brush);
		}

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

static void apply_workarea_region(HWND wnd, const RECT &monitor_rect, const RECT &work_rect)
{
	HRGN region = CreateRectRgn(
		work_rect.left - monitor_rect.left,
		work_rect.top - monitor_rect.top,
		work_rect.right - monitor_rect.left,
		work_rect.bottom - monitor_rect.top);

	if (!region)
		return;

	if (!SetWindowRgn(wnd, region, FALSE))
		DeleteObject(region);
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

	SetLayeredWindowAttributes(wnd, TRANSPARENT_COLOR, 0, LWA_COLORKEY);
	apply_workarea_region(wnd, monitor_rect, work_rect);
	SetWindowPos(wnd, HWND_TOPMOST, x, y, w, h,
		    SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
	return wnd;
}

static BOOL CALLBACK screenCallback(HMONITOR mon, HDC hdc, LPRECT lprcMonitor, LPARAM dwData)
{
	AcquireMutex(mtx);

	screens.emplace_back();
	struct screen *scr = &screens.back();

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
	scr->nboxes = 0;
	scr->nhints = 0;
	scr->overlay = create_overlay(monitor_rect, work_rect);
	scr->dc = GetDC(scr->overlay);

	ShowWindow(scr->overlay, SW_SHOWNOACTIVATE);

	ReleaseMutex(mtx);

	return TRUE;
}

/* Main draw loop. */

static DWORD WINAPI uithread(void *arg)
{
	HANDLE init_event = reinterpret_cast<HANDLE>(arg);

	EnumDisplayMonitors(0, 0, screenCallback, 0);

	// Signal that initialization is complete
	if (init_event) {
		SetEvent(init_event);
	}

	while (true) {
		MSG msg;
		GetMessage(&msg, 0, 0, 0);

		AcquireMutex(mtx);

		DispatchMessage(&msg);

		if (msg.message == WM_USER)
			redraw((struct screen *)msg.lParam);

		ReleaseMutex(mtx);
	}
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
	hint_bgcol = _hint_bgcol;
	hint_fgcol = _hint_fgcol;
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
		// Log error and rethrow as this is a critical initialization failure
		OutputDebugStringA(("Critical error in wn_init_screen: " + std::string(e.what()) + "\n").c_str());
		throw;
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
