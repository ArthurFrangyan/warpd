#include "windows.hpp"
#include <vector>
#include <memory>
#include <map>

#define TRANSPARENT_COLOR RGB(0,0,1)
#define AcquireMutex(mtx) assert(WaitForSingleObject(mtx, INFINITE) == WAIT_OBJECT_0)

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
static HFONT hint_font = NULL;
static int hint_border_radius = 0;

static std::vector<screen> screens;

static void draw_hints(struct screen *scr)
{
	HBRUSH bgbrush = CreateSolidBrush(hint_bgcol);
	HFONT old_font = NULL;

	SetBkColor(scr->dc, hint_bgcol);
	SetTextColor(scr->dc, hint_fgcol);

	// Set the hint font if available
	if (hint_font) {
		old_font = (HFONT)SelectObject(scr->dc, hint_font);
	}

	for (size_t i = 0; i < scr->nhints; i++) {
		RECT rect;
		struct hint *h = &scr->hints[i];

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
			wchar_t *wlabel = new wchar_t[label_len];
			MultiByteToWideChar(CP_UTF8, 0, h->label, -1, wlabel, label_len);
			
			// Draw text with proper Unicode support
			DrawTextW(scr->dc, wlabel, -1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
			
			delete[] wlabel;
		} else {
			// Fallback to ANSI if UTF-8 conversion fails
			DrawTextA(scr->dc, h->label, -1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
		}
	}

	// Restore old font
	if (old_font) {
		SelectObject(scr->dc, old_font);
	}

	DeleteObject(bgbrush);
}

static void clear(struct screen *scr)
{
	RECT rect;
	static HBRUSH br = 0;

	if (!br)
		br = CreateSolidBrush(TRANSPARENT_COLOR);

	rect.left = scr->x;
	rect.top = scr->y;
	rect.right = scr->x + scr->w;
	rect.bottom = scr->y + scr->h;

	FillRect(scr->dc, &rect, br);
}

static void redraw(struct screen *scr)
{
	clear(scr);

	// Optimize brush creation by caching brushes by color
	static std::map<COLORREF, HBRUSH> brush_cache;
	
	for (size_t i = 0; i < scr->nboxes; i++) {
		COLORREF color = scr->boxes[i].color;
		HBRUSH brush;
		
		// Check if we already have a brush for this color
		auto it = brush_cache.find(color);
		if (it != brush_cache.end()) {
			brush = it->second;
		} else {
			// Create new brush and cache it
			brush = CreateSolidBrush(color);
			brush_cache[color] = brush;
		}
		
		FillRect(scr->dc, &scr->boxes[i].rect, brush);
	}

	draw_hints(scr);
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

static HWND create_overlay(int x, int y, int w, int h)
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

	HWND wnd = CreateWindowEx(WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST |
				      WS_EX_LAYERED, // Optional window styles.
				  CLASS_NAME,	     // Window class
				  "",		     // Window text
				  WS_POPUP,	     // Window style

				  // Size and position
				  x, y, w, h,

				  NULL,	     // Parent window
				  NULL,	     // Menu
				  hInstance, // Instance handle
				  NULL	     // Additional application data
	);

	assert(wnd);

	SetLayeredWindowAttributes(wnd, TRANSPARENT_COLOR, 0, LWA_COLORKEY);
	return wnd;
}

static BOOL CALLBACK screenCallback(HMONITOR mon, HDC hdc, LPRECT dim, LPARAM lParam)
{
	AcquireMutex(mtx);

	screens.emplace_back();
	struct screen *scr = &screens.back();

	scr->x = dim->left;
	scr->y = dim->top;
	scr->w = dim->right - dim->left;
	scr->h = dim->bottom - dim->top;

	scr->nboxes = 0;
	scr->nhints = 0;

	scr->overlay = create_overlay(scr->x, scr->y, scr->w, scr->h);
	scr->dc = GetDC(scr->overlay);

	ShowWindow(scr->overlay, SW_SHOW);

	ReleaseMutex(mtx);

	return TRUE;
}

/* Main draw loop. */

static DWORD WINAPI uithread(void *arg)
{
	HANDLE *init_event = (HANDLE*)arg;
	
	EnumDisplayMonitors(0, 0, screenCallback, 0);
	
	// Signal that initialization is complete
	if (init_event) {
		SetEvent(*init_event);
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
	// Clean up old font
	if (hint_font) {
		DeleteObject(hint_font);
		hint_font = NULL;
	}

	// Create new font
	if (font_family && strlen(font_family) > 0) {
		// Convert font family to wide string
		int family_len = MultiByteToWideChar(CP_UTF8, 0, font_family, -1, NULL, 0);
		if (family_len > 0) {
			wchar_t *wfont_family = new wchar_t[family_len];
			MultiByteToWideChar(CP_UTF8, 0, font_family, -1, wfont_family, family_len);
			
			hint_font = CreateFontW(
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
				wfont_family                     // FaceName
			);
			
			delete[] wfont_family;
		}
	}
}

extern "C" void wn_screen_set_hint_border_radius(int radius)
{
	hint_border_radius = radius;
}

extern "C" void wn_init_screen()
{
	mtx = CreateMutex(0, 0, NULL);

	// Create event for proper synchronization
	static HANDLE init_event = CreateEvent(NULL, TRUE, FALSE, NULL);
	
	CreateThread(0, 0, uithread, &init_event, 0, &ui_thread_id);
	
	// Wait for initialization to complete with timeout
	DWORD result = WaitForSingleObject(init_event, 5000); // 5 second timeout
	if (result != WAIT_OBJECT_0) {
		// Fallback to sleep if event wait fails
		Sleep(200);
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
