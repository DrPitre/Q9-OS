#ifndef Q9_WINDOW_H
#define Q9_WINDOW_H
#include <stdint.h>

/* Character spans are consumed synchronously. No pointers survive a blit. */
enum { WM_COLS = 128, WM_ROWS = 48, WM_COUNT = 4 };
struct wm_cell {
    uint8_t glyph, attr, style;
};
struct wm_span {
    unsigned x, y, count;
    const struct wm_cell *cells;
    const uint32_t *palette;
};
enum { WM_UNDERLINE = 1, WM_CURSOR = 2, WM_BLINK = 4 };
/* Border segments connect the center of a cell to its edges. */
enum { WM_LINE_N = 8, WM_LINE_S = 16, WM_LINE_W = 32, WM_LINE_E = 64 };
/* Keyboard events above the byte range cannot collide with SCF input. */
enum {
    WM_FIRST = 256,
    WM_NEXT = WM_FIRST + WM_COUNT,
    WM_PREVIOUS,
    WM_MAX,
    WM_GRID,
    WM_HORIZONTAL,
    WM_VERTICAL,
    WM_LEFT,
    WM_RIGHT,
    WM_UP,
    WM_DOWN,
    WM_DEV,
    WM_40,
    WM_80,
    WM_NATIVE
};
#endif
