/* Four independent character surfaces. Only the display backend touches pixels. */
#include "window.h"
#include "drivers/native.h"

struct rect {
    unsigned x, y, w, h;
};
struct window {
    struct wm_cell text[WM_ROWS][WM_COLS];
    struct rect box;
    uint32_t palette[16];
    unsigned col, row, fg, bg, border, visible, reverse, style, hidden;
    unsigned prefix, command, need, used;
    unsigned char args[8], queue[256];
    uint8_t head, tail;
};
static struct window windows[WM_COUNT];
static struct q9a_console_devices devices;
static unsigned cols, rows, focus, layout, previous, started, native_cols, native_rows;
static unsigned blink_off, has_blink;
static struct rect saved[WM_COUNT];
static unsigned saved_hidden[WM_COUNT];
static unsigned order[WM_COUNT];
enum { GRID, HORIZONTAL, VERTICAL, DEVELOPMENT, FULL, CUSTOM };
static const uint32_t defaults[16] = {0x000000, 0x2040b0, 0x20b040, 0x20b0b0, 0xc03030, 0xb040b0,
                                      0xc09030, 0xdddddd, 0x686868, 0x5080ff, 0x50ff70, 0x50ffff,
                                      0xff6060, 0xff80ff, 0xffe060, 0xffffff};
static void reset_palette(struct window *w)
{
    for (unsigned i = 0; i < 16; i++)
        w->palette[i] = defaults[i];
}
static unsigned inset(void) { return layout == FULL ? 0 : 1; }
static unsigned width(const struct window *w) { return w->box.w - 2 * inset(); }
static unsigned height(const struct window *w) { return w->box.h - 2 * inset(); }
static struct wm_cell cell(const struct window *w, unsigned char c)
{
    unsigned attr = w->reverse ? w->bg + 16 * w->fg : w->fg + 16 * w->bg;
    return (struct wm_cell){c, attr, w->style};
}
static void erase(struct window *w, unsigned row, unsigned x)
{
    for (; x < WM_COLS; x++)
        w->text[row][x] = cell(w, ' ');
}
static void clear(struct window *w)
{
    for (unsigned r = 0; r < WM_ROWS; r++)
        erase(w, r, 0);
    w->row = w->col = 0;
}
static void span(unsigned x, unsigned y, unsigned count, const struct wm_cell *cells,
                 const uint32_t *palette)
{
    struct wm_span s = {x, y, count, cells, palette};
    q9a_driver_call(&devices.output, Q9D_BLIT, (uintptr_t)&s, sizeof(s));
}
static int shown(unsigned id)
{
    if (windows[id].hidden)
        return 0;
    if (layout == FULL)
        return id == focus;
    if (layout == HORIZONTAL || layout == VERTICAL)
        return id / 2 == focus / 2;
    if (layout == DEVELOPMENT)
        return id != 3;
    return 1;
}
static void paint(unsigned id, unsigned y, unsigned left, unsigned right)
{
    struct window *w = &windows[id];
    struct rect b = w->box;
    struct wm_cell line[WM_COLS];
    unsigned color = id == focus ? w->border : 8;
    for (unsigned x = left; x < right; x++) {
        if (inset() && (!x || x == b.w - 1 || !y || y == b.h - 1)) {
            unsigned edges = 0;
            if (!y || y == b.h - 1)
                edges |= (x ? WM_LINE_W : 0) | (x + 1 < b.w ? WM_LINE_E : 0);
            if (!x || x == b.w - 1)
                edges |= (y ? WM_LINE_N : 0) | (y + 1 < b.h ? WM_LINE_S : 0);
            line[x] = (struct wm_cell){' ', color, edges};
            if (!y && b.w >= 7 && x > 0 && x < 6)
                line[x] = (struct wm_cell){x == 4 ? '1' + id : "  /w  "[x], color, 0};
        } else {
            line[x] = w->text[y - inset()][x - inset()];
            if (blink_off && (line[x].style & WM_BLINK))
                line[x].glyph = ' ';
            if (id == focus && w->visible && w->row + inset() == y && w->col + inset() == x)
                line[x].style |= WM_CURSOR;
        }
    }
    span(b.x + left, b.y + y, right - left, line + left, w->palette);
}
/* Repaint only the damaged rectangle. Custom windows may overlap. */
static void damage(unsigned x, unsigned y, unsigned width_, unsigned height_)
{
    for (unsigned i = 0; i < WM_COUNT; i++) {
        unsigned id = order[i];
        struct rect b = windows[id].box;
        if (!shown(id) || x >= b.x + b.w || x + width_ <= b.x)
            continue;
        unsigned left = x > b.x ? x - b.x : 0, right = x + width_ < b.x + b.w ? x + width_ - b.x : b.w;
        for (unsigned r = y > b.y ? y : b.y; r < y + height_ && r < b.y + b.h; r++)
            paint(id, r - b.y, left, right);
    }
}
static void redraw(void)
{
    if (layout == CUSTOM) {
        struct wm_cell blank[WM_COLS];
        for (unsigned x = 0; x < cols; x++)
            blank[x] = (struct wm_cell){' ', 0, 0};
        for (unsigned y = 0; y < rows; y++)
            span(0, y, cols, blank, defaults);
    }
    damage(0, 0, cols, rows);
}
static void place(struct window *w, struct rect box)
{
    w->box = box;
    /* Keep the cursor row in view when shrinking. */
    if (w->row >= height(w)) {
        unsigned n = w->row - height(w) + 1;
        for (unsigned r = 0; r < WM_ROWS - n; r++)
            for (unsigned x = 0; x < WM_COLS; x++)
                w->text[r][x] = w->text[r + n][x];
        for (unsigned r = WM_ROWS - n; r < WM_ROWS; r++)
            erase(w, r, 0);
        w->row -= n;
    }
    if (w->col >= width(w))
        w->col = width(w) - 1;
}
static void arrange(unsigned mode)
{
    if (mode != FULL && (cols != native_cols || rows != native_rows)) {
        q9a_driver_call(&devices.output, Q9D_GRID, 0, 0);
        cols = native_cols;
        rows = native_rows;
    }
    if (mode == FULL && layout != FULL) {
        previous = layout;
        for (unsigned i = 0; i < WM_COUNT; i++) {
            saved[i] = windows[i].box;
            saved_hidden[i] = windows[i].hidden;
        }
    }
    if (layout == FULL && mode == CUSTOM)
        for (unsigned i = 0; i < WM_COUNT; i++) {
            windows[i].box = saved[i];
            windows[i].hidden = i != focus && saved_hidden[i];
        }
    unsigned half = cols / 2, mid = rows / 2;
    layout = mode;
    for (unsigned i = 0; i < WM_COUNT; i++) {
        struct window *w = &windows[i];
        if (mode != CUSTOM && mode != FULL)
            w->hidden = 0;
        if (mode == CUSTOM) {
            place(w, w->box);
            continue;
        }
        if (mode == DEVELOPMENT && i == 3) {
            place(w, (struct rect){half, mid, cols - half, rows - mid});
            continue;
        }
        unsigned x = i & 1 ? half : 0, y = i & 2 ? mid : 0;
        struct rect b = {x, y, x ? cols - half : half, y ? rows - mid : mid};
        if (mode == FULL)
            b = (struct rect){0, 0, cols, rows};
        if (mode == HORIZONTAL)
            b = (struct rect){0, x ? mid : 0, cols, x ? rows - mid : mid};
        if (mode == VERTICAL)
            b = (struct rect){x, 0, b.w, rows};
        if (mode == DEVELOPMENT && i == 2)
            b = (struct rect){0, mid, cols, rows - mid};
        place(w, b);
    }
    redraw();
}
static void select_window(unsigned id)
{
    focus = id;
    if (layout == DEVELOPMENT && id == 3)
        layout = GRID;
    windows[id].hidden = 0;
    unsigned j = 0;
    for (unsigned i = 0; i < WM_COUNT; i++)
        if (order[i] != id)
            order[j++] = order[i];
    order[j] = id;
    arrange(layout);
}
static void screen_mode(unsigned columns)
{
    int64_t size = q9a_driver_call(&devices.output, Q9D_GRID, columns, 0);
    if (size <= 0 || (size & 65535) > WM_COLS || (size & 65535) < 16 || (size >> 16) > WM_ROWS ||
        (size >> 16) < 8)
        return;
    cols = size & 65535;
    rows = size >> 16;
    arrange(FULL);
}
static void action(unsigned key)
{
    if (key >= WM_FIRST && key < WM_NEXT)
        select_window(key - WM_FIRST);
    else if (key == WM_NEXT || key == WM_PREVIOUS) {
        unsigned id = focus;
        do {
            id = (id + (key == WM_NEXT ? 1 : WM_COUNT - 1)) % WM_COUNT;
        } while (id != focus && windows[id].hidden);
        select_window(id);
    } else if (key == WM_MAX) {
        if (layout == FULL)
            arrange(previous);
        else {
            previous = layout;
            arrange(FULL);
        }
    } else if (key == WM_40)
        screen_mode(40);
    else if (key == WM_80)
        screen_mode(80);
    else if (key == WM_NATIVE)
        screen_mode(0);
    else if (key == WM_GRID)
        arrange(GRID);
    else if (key == WM_HORIZONTAL)
        arrange(HORIZONTAL);
    else if (key == WM_VERTICAL)
        arrange(VERTICAL);
    else if (key == WM_DEV) {
        if (focus == 3)
            focus = 0;
        arrange(DEVELOPMENT);
    } else if (key >= WM_LEFT && key <= WM_DOWN) {
        unsigned id = focus;
        if (layout == HORIZONTAL || layout == VERTICAL)
            id ^= 1;
        else if (key == WM_LEFT)
            id &= ~1U;
        else if (key == WM_RIGHT)
            id |= 1;
        else if (key == WM_UP)
            id &= ~2U;
        else
            id |= 2;
        select_window(id);
    }
}
static void scroll(struct window *w)
{
    for (unsigned r = 1; r < height(w); r++)
        for (unsigned x = 0; x < WM_COLS; x++)
            w->text[r - 1][x] = w->text[r][x];
    erase(w, height(w) - 1, 0);
    w->row = height(w) - 1;
}
static void escape(unsigned id, unsigned prefix, unsigned code)
{
    struct window *w = &windows[id];
    const unsigned char *a = w->args;
    if (prefix == 2) {
        unsigned x = a[0] - 32U, y = a[1] - 32U;
        if (x < width(w) && y < height(w)) {
            w->col = x;
            w->row = y;
        }
    } else if (prefix == 5) {
        if (code == 0x20 || code == 0x21)
            w->visible = code & 1;
    } else if (prefix == 0x1f) {
        if (code == 0x20 || code == 0x21)
            w->reverse = !(code & 1);
        if (code == 0x22)
            w->style |= WM_UNDERLINE;
        if (code == 0x23)
            w->style &= ~WM_UNDERLINE;
        if (code == 0x24) {
            w->style |= WM_BLINK;
            has_blink = 1;
        }
        if (code == 0x25)
            w->style &= ~WM_BLINK;
    } else
        switch (code) {
        case 0x20: { /* DWSet: the current screen omits the border parameter. */
            struct rect b = {a[1], a[2], a[3], a[4]};
            if ((a[0] == 1 || a[0] == 2) && !b.x && !b.y && b.w == (a[0] == 1 ? 40 : 80) && b.h == 24 &&
                a[5] < 16 && a[6] < 16 && a[7] < 16) {
                focus = id;
                w->fg = a[5];
                w->bg = a[6];
                w->border = a[7];
                clear(w);
                screen_mode(b.w);
                return;
            }
            if (b.w < 4 || b.h < 3 || b.x + b.w > native_cols || b.y + b.h > native_rows || a[5] > 15 ||
                a[6] > 15 || (a[0] && a[7] > 15))
                return;
            if (layout == FULL)
                arrange(GRID);
            layout = CUSTOM;
            w->box = b;
            w->fg = a[5];
            w->bg = a[6];
            if (a[0])
                w->border = a[7];
            clear(w);
            select_window(id);
            return;
        }
        case 0x21:
            select_window(id);
            return;
        case 0x24:
            if (layout == FULL)
                arrange(GRID);
            layout = CUSTOM;
            w->hidden = 1;
            if (id == focus) {
                for (unsigned i = 0; i < WM_COUNT; i++)
                    if (!windows[i].hidden) {
                        select_window(i);
                        return;
                    }
                w->hidden = 0;
            }
            redraw();
            return;
        case 0x70: /* Q9 layout extension */
            if (a[0] > 6)
                return;
            select_window(id);
            if (a[0] <= DEVELOPMENT) {
                if (a[0] == DEVELOPMENT && focus == 3)
                    focus = 0;
                arrange(a[0]);
            } else
                screen_mode(a[0] == 4 ? 0 : a[0] == 5 ? 80 : 40);
            return;
        case 0x30:
            reset_palette(w);
            break;
        case 0x31:
            if (a[0] < 16 && a[1] < 64) {
                unsigned c = a[1]; /* CoCo RGB palette bits: R G B r g b */
                unsigned r = ((c >> 4) & 2) | ((c >> 2) & 1), g = ((c >> 3) & 2) | ((c >> 1) & 1),
                         b = ((c >> 2) & 2) | (c & 1);
                w->palette[a[0]] = (r * 85 << 16) | (g * 85 << 8) | b * 85;
            }
            break;
        case 0x32:
            if (a[0] < 16)
                w->fg = a[0];
            return;
        case 0x33:
            if (a[0] < 16)
                w->bg = a[0];
            return;
        case 0x34:
            if (a[0] < 16)
                w->border = a[0];
            break;
        default:
            return;
        }
    if (shown(id))
        damage(w->box.x, w->box.y, w->box.w, w->box.h);
}
static unsigned parameters(unsigned prefix, unsigned code)
{
    if (prefix == 5)
        return code >= 0x22 && code <= 0x24;
    if (prefix != 0x1b)
        return 0;
    if (code == 0x20)
        return 8;
    if (code == 0x70)
        return 1;
    if (code == 0x31)
        return 2;
    return code >= 0x32 && code <= 0x34;
}
/* A command can span writes. Interpret parameters as raw bytes, including NUL. */
static void write_byte(unsigned id, unsigned char c)
{
    struct window *w = &windows[id];
    unsigned x = w->col, y = w->row, all = 0;
    if (w->prefix) {
        if (!w->need) {
            w->command = c;
            w->need = parameters(w->prefix, c);
            if (w->need)
                return;
        } else {
            w->args[w->used++] = c;
            if (w->prefix == 0x1b && w->command == 0x20 && w->used == 1 && !c)
                w->need = 7;
            if (w->used < w->need)
                return;
        }
        unsigned prefix = w->prefix;
        w->prefix = w->used = w->need = 0;
        escape(id, prefix, w->command);
        if (prefix != 2 && prefix != 5)
            return;
    } else
        switch (c) {
        case 2:
        case 5:
        case 27:
        case 31:
            w->prefix = c;
            w->need = c == 2 ? 2 : 0;
            return;
        case 1:
            w->col = w->row = 0;
            break;
        case 3:
            w->col = 0;
            erase(w, y, 0);
            all = 1;
            break;
        case 4:
            erase(w, y, x);
            all = 1;
            break;
        case 6:
            w->col++;
            break;
        case 8:
            if (x)
                w->col--;
            else if (y) {
                w->row--;
                w->col = width(w) - 1;
            }
            break;
        case 9:
            if (y)
                w->row--;
            break;
        case 10:
            w->row++;
            break;
        case 11:
            erase(w, y, x);
            for (unsigned r = y + 1; r < WM_ROWS; r++)
                erase(w, r, 0);
            all = 1;
            break;
        case 12:
            clear(w);
            all = 1;
            break;
        case 13:
            w->col = 0;
            break;
        default:
            if (c < 32 || c > 126)
                return;
            w->text[y][x] = cell(w, c);
            w->col++;
        }
    if (w->col >= width(w)) {
        w->col = 0;
        w->row++;
    }
    if (w->row >= height(w)) {
        scroll(w);
        all = 1;
    }
    if (!shown(id))
        return;
    unsigned left = w->box.x + inset(), top = w->box.y + inset();
    if (all)
        damage(left, top, width(w), height(w));
    else {
        damage(left + x, top + y, 1, 1);
        if (id == focus && (x != w->col || y != w->row))
            damage(left + w->col, top + w->row, 1, 1);
    }
}
static void poll_input(void)
{
    /* Bound work per scheduler poll even under continuous keyboard traffic. */
    for (unsigned n = 0; n < 32; n++) {
        int c = (int)q9a_driver_call(&devices.input, Q9D_READ, 0, 0);
        if (c < 0)
            break;
        if (c >= WM_FIRST) {
            action(c);
            continue;
        }
        struct window *w = &windows[focus];
        uint8_t next = w->head + 1;
        if (next != w->tail) {
            w->queue[w->head] = (uint8_t)c;
            w->head = next;
        }
    }
}
int64_t q9a_driver_dispatch(void *data, uint64_t op, uintptr_t a, uintptr_t b)
{
    (void)data;
    if (op == Q9D_START) {
        if (started)
            return 0;
        if (!a || b != sizeof(devices))
            return -1;
        devices = *(const struct q9a_console_devices *)a;
        if (!devices.input.entry || !devices.output.entry)
            return -1;
        int64_t size = q9a_driver_call(&devices.output, Q9D_GRID, 0, 0);
        if (size <= 0)
            return -1;
        cols = size & 65535;
        rows = size >> 16;
        if (cols > WM_COLS || rows > WM_ROWS || cols < 16 || rows < 8)
            return -1;
        for (unsigned i = 0; i < WM_COUNT; i++) {
            struct window *w = &windows[i];
            order[i] = i;
            reset_palette(w);
            w->fg = 15;
            w->border = 11;
            w->visible = 1;
            clear(w);
        }
        native_cols = cols;
        native_rows = rows;
        started = 1;
        screen_mode(80);
        if (layout != FULL)
            arrange(GRID);
        else
            for (unsigned i = 1; i < WM_COUNT; i++)
                windows[i].hidden = 1;
        return 0;
    }
    if (op == Q9D_STOP)
        return 0;
    if (!started)
        return -1;
    if (op == Q9D_POLL) {
        poll_input();
        if (has_blink && a != blink_off) {
            blink_off = a;
            damage(0, 0, cols, rows);
        }
        return 0;
    }
    if (b >= WM_COUNT)
        return -1;
    struct window *w = &windows[b];
    if (op == Q9D_WRITE) {
        write_byte(b, a);
        return 0;
    }
    if (op == Q9D_GRID)
        return width(w) | (height(w) << 16);
    if (op == Q9D_READ) {
        if (w->head == w->tail)
            return -1;
        return w->queue[w->tail++];
    }
    return -1;
}
