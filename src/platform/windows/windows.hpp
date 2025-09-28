#ifndef _WINDOWS_HPP
#define _WINDOWS_HPP

#include <windows.h>
#include <cstdio>
#include <cassert>
#include "../../platform.h"

#define WM_CONFIG_UPDATE WM_USER
#define WM_KEY_EVENT (WM_USER+1)
#define WM_FILE_UPDATED (WM_USER+2)

struct screen;

// C++ function declarations
extern "C" {
    void wn_init_screen();
    void wn_screen_redraw(struct screen *scr);
    void wn_screen_add_box(struct screen *scr, int x, int y, int w, int h, COLORREF color);
    void wn_screen_clear(struct screen *scr);
    struct screen *wn_get_screen_at(int x, int y);
    void wn_screen_get_dimensions(struct screen *scr, int *xoff, int *yoff, int *w, int *h);
    void wn_screen_set_hints(struct screen *scr, struct hint *hints, size_t nhints);
    void wn_screen_set_hintinfo(COLORREF _hint_bgcol, COLORREF _hint_fgcol);
    void wn_screen_set_hint_font(const char *font_family, int font_size);
    void wn_screen_set_hint_border_radius(int radius);
    void wn_monitor_file(const char *path);
    size_t wn_get_screen_count();
    struct screen *wn_get_screen_by_index(size_t index);
}

#endif
