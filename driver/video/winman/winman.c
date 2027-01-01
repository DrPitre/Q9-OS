/* Independent text and graphics surfaces. Only the display backend touches pixels. */
#include "defaults.h"
#include "../../../include/q9io_abi.h"
#include "../../../include/q9driver.h"
#include "graphics.h"

struct window {
    struct wm_cell text[WM_ROWS][WM_COLS];
    unsigned press_sequence, press_x, press_y;
    struct rect box;
    struct rect pixel_remainder, normal_remainder;
    uint32_t palette[16], background[16];
    unsigned col, row, fg, bg, border, visible, cursor, cursor_ms, reverse, style, hidden;
    unsigned pointer, font, backdrop, prefix, command, need, used;
    unsigned terminal, saved_fg, saved_bg, saved_style, saved_reverse, saved_visible;
    struct q9a_window_defaults initial;
    unsigned ended, detached, depth, minimized, maximized, owner, closing, close_sent;
    unsigned char program[12];
    struct rect normal;
    uint64_t generation;
    struct rect area;
    struct {
        struct rect area, box;
        unsigned col, row, fg, bg, style, reverse, key;
        unsigned text_x, logic, scale, pattern, transparent, proportional, font, pointer, visible, cursor, cursor_ms;
        int pen_x, pen_y;
    } overlays[8];
    unsigned text_x, screen, logic, scale, pattern, protect, transparent, proportional;
    int pen_x, pen_y;
    unsigned char title[12];
    unsigned char args[12], queue[256];
    uint8_t head, tail, after_cr, wrapped;
};
static struct window windows[WM_COUNT];
static struct q9a_console_devices devices;
static unsigned keyboard_only, preserve_primary;
static unsigned return_columns;
static unsigned cols, rows, focus, layout, previous, started, native_cols, native_rows;
enum { BLINK_MS = 500 };
static unsigned blink_off, has_blink, cursor_off, cursor_focus = WM_COUNT;
static uint32_t cursor_epoch;
static struct rect saved[WM_COUNT];
static struct rect saved_remainder[WM_COUNT];
static unsigned cw, ch;
static unsigned saved_hidden[WM_COUNT];
static unsigned order[WM_COUNT], units = WM_BASE;
static uint64_t switch_until, clock_ms;
static unsigned wallpaper;
enum {
    DESKTOP = 0x101a24, ACTIVE_HEADER = 0x15584f, INACTIVE_HEADER = 0x2d3948,
    ACTIVE_LABEL = 0xf6fffc, INACTIVE_LABEL = 0xd9e1ea, INACTIVE_EDGE = 0x697b8e,
    ACTIVE_BADGE = 0x124239, INACTIVE_BADGE = 0x212b38, PRESSED_BUTTON = 0x112d2a
};
static void restart_cursor(unsigned id)
{
    if (id != focus) return;
    cursor_epoch = (uint32_t)clock_ms;
    cursor_focus = id;
    cursor_off = 0;
}
static unsigned across(void) { return units > WM_BASE ? 6 : WM_ACROSS; }
enum { GRID, HORIZONTAL, VERTICAL, DEVELOPMENT, FULL, CUSTOM, MOSAIC };
static const uint32_t defaults[16] = {0x000000, 0x2040b0, 0x20b040, 0x20b0b0, 0xc03030, 0xb040b0,
                                      0xc09030, 0xdddddd, 0x686868, 0x5080ff, 0x50ff70, 0x50ffff,
                                      0xff6060, 0xff80ff, 0xffe060, 0xffffff};
static void reset_palette(struct window *w)
{
    for (unsigned i = 0; i < 16; i++)
        w->palette[i] = w->background[i] = defaults[i];
}
static unsigned inset(void) { return layout == FULL ? 0 : 1; }
static unsigned width(const struct window *w) { return w->area.w ? w->area.w : w->box.w - 2 * inset(); }
static unsigned height(const struct window *w) { return w->area.h ? w->area.h : w->box.h - 2 * inset(); }
static struct wm_cell cell(const struct window *w, unsigned char c)
{
    unsigned attr = w->reverse ? w->bg + 16 * w->fg : w->fg + 16 * w->bg;
    return (struct wm_cell){c, attr, w->style};
}
static void erase(struct window *w, unsigned row, unsigned x)
{
    for (; x < (w->area.w ? w->area.w : WM_COLS); x++)
        w->text[row + w->area.y][x + w->area.x] = cell(w, ' ');
}
static void clear(struct window *w)
{
    for (unsigned r = 0; r < (w->area.h ? w->area.h : WM_ROWS); r++)
        erase(w, r, 0);
    w->row = w->col = 0;
}
static void redraw(void);
#include "buffers.h"
static void span(unsigned x, unsigned y, unsigned count, const struct wm_cell *cells,
                 const uint32_t *palette, const uint32_t *background, unsigned font, unsigned cursor,
                 struct wm_clip clip)
{
    struct wm_span s = {x, y, count, cells, palette, font_view(font), background, cursor, clip};
    q9a_driver_call(&devices.output, Q9D_BLIT, (uintptr_t)&s, sizeof(s));
}
static int shown(unsigned id)
{
    if (id >= units || windows[id].detached || windows[id].hidden || windows[id].ended)
        return 0;
    if (layout == FULL)
        return id == focus;
    if (layout == HORIZONTAL || layout == VERTICAL)
        return id / 2 == focus / 2;
    if (layout == DEVELOPMENT)
        return id != 3;
    return 1;
}
/* The compositor and pointer share the same title-bar slots. */
enum { TITLE_MINIMIZE='_', TITLE_MAXIMIZE='+', TITLE_RESTORE='=', TITLE_CLOSE='X', TITLE_CLOSING='?' };
static unsigned pressed_window, pressed_control, pressed_inside;
static uint64_t pressed_generation;
static unsigned button(unsigned id, unsigned x)
{
    const struct window *w = &windows[id];
    if (keyboard_only || layout != CUSTOM || x == 0 || x + 1 >= w->box.w) return 0;
    unsigned right = w->box.w - x;
    unsigned spacing = w->box.w >= 14 ? 2 : 1;
    unsigned close = spacing + 1;
    if (right == close && id) return w->closing ? TITLE_CLOSING : TITLE_CLOSE;
    if (right == close + spacing && !w->depth)
        return w->maximized ? TITLE_RESTORE : TITLE_MAXIMIZE;
    return right == close + 2 * spacing ? TITLE_MINIMIZE : 0;
}
static unsigned control_icon(unsigned control)
{
    switch (control) {
    case TITLE_CLOSE: return WM_ICON_CLOSE;
    case TITLE_CLOSING: return WM_ICON_PENDING;
    case TITLE_MAXIMIZE: return WM_ICON_MAXIMIZE;
    case TITLE_RESTORE: return WM_ICON_RESTORE;
    default: return WM_ICON_MINIMIZE;
    }
}

static uint32_t pane_background(unsigned id)
{
    const struct window *w = &windows[id];
    return surfaces[id].mode ? 0 : w->background[0];
}
static uint32_t frame_header(unsigned id) { return id == focus ? ACTIVE_HEADER : INACTIVE_HEADER; }
static uint32_t frame_edge(unsigned id)
{
    const struct window *w = &windows[id];
    return id == focus ? w->palette[w->border] : INACTIVE_EDGE;
}
static unsigned window_descriptor(unsigned id, char name[4])
{
    unsigned unit = id + 1;
    name[0] = '/';
    name[1] = 'w';
    name[2] = '0' + (unit < 10 ? unit : unit / 10);
    name[3] = unit < 10 ? ' ' : '0' + unit % 10;
    return unit < 10 ? 3 : 4;
}

static void paint_frame(unsigned id, unsigned y, unsigned left, unsigned right, unsigned shift,
                        struct wm_clip clip)
{
    const struct window *w = &windows[id];
    struct rect b = w->box;
    int active = id == focus;
    enum { BODY, HEADER, EDGE, LABEL, BUTTON, CLOSE, BADGE, PRESSED };
    const uint32_t colors[16] = {
        [BODY] = pane_background(id),
        [HEADER] = frame_header(id),
        [EDGE] = frame_edge(id),
        [LABEL] = active ? ACTIVE_LABEL : INACTIVE_LABEL,
        [BUTTON] = active ? 0x21695d : 0x354353,
        [CLOSE] = active ? 0x854052 : 0x543a45,
        [PRESSED] = PRESSED_BUTTON,
        [BADGE] = active ? ACTIVE_BADGE : INACTIVE_BADGE,
    };
    struct wm_cell line[WM_COLS];
    const unsigned char *title = w->title[0] ? w->title : w->program;
    char label[4];
    unsigned label_width = window_descriptor(id, label);
    unsigned end = b.w - 1;
    if (layout == CUSTOM && !keyboard_only)
        end = b.w >= 14 ? b.w - 8 : b.w >= 6 ? b.w - 5 : 1;
    int badge = end >= 8;
    unsigned start = badge ? 7 : 1;
    unsigned title_width = 0;
    while (title_width < sizeof(w->title) && title[title_width]) ++title_width;
    if (!badge && !title_width && end - start >= label_width) {
        title = (const unsigned char *)label;
        title_width = label_width;
    }
    unsigned background = y ? BODY : HEADER;
    for (unsigned x = left; x < right; ++x) {
        unsigned edges = (x == 0 ? WM_FRAME_LEFT : 0) | (x + 1 == b.w ? WM_FRAME_RIGHT : 0) |
                         (y + 1 == b.h ? WM_FRAME_BOTTOM : 0);
        unsigned chrome = y ? 0 : WM_FRAME_CHROME;
        line[x] = (struct wm_cell){' ', EDGE + 16 * background, edges | chrome};
        if (y || edges)
            continue;
        unsigned control = button(id, x);
        if (control) {
            unsigned fill = control == TITLE_CLOSE || control == TITLE_CLOSING ? CLOSE : BUTTON;
            if (pressed_control == control && pressed_window == id && pressed_inside)
                fill = PRESSED;
            line[x] = (struct wm_cell){control_icon(control), LABEL + 16 * fill, WM_FRAME_ICON | chrome};
        } else if (badge && x == 1 && active) {
            line[x] = (struct wm_cell){WM_ICON_ACTIVE, LABEL + 16 * BADGE, WM_FRAME_ICON | chrome};
        } else if (badge && x >= 2 && x < 2 + label_width) {
            line[x] = (struct wm_cell){label[x-2], LABEL + 16 * BADGE, WM_FRAME_TEXT | chrome};
        } else if (x >= start && x < end && x - start < title_width) {
            line[x] = x + 1 == end && title_width > end - start ?
                (struct wm_cell){WM_ICON_MORE, LABEL + 16 * HEADER, WM_FRAME_ICON | chrome} :
                (struct wm_cell){title[x-start], LABEL + 16 * HEADER, WM_FRAME_TEXT | chrome};
        }
    }
    span(b.x + left + shift, b.y + y, right - left, line + left, colors, colors, 0, 0, clip);
}

static void paint_text(unsigned id, unsigned y, unsigned left, unsigned right, struct wm_clip clip)
{
    const struct window *w = &windows[id];
    struct wm_cell line[WM_COLS];
    unsigned pad = inset();
    for (unsigned x = left; x < right; ++x) {
        line[x] = w->text[y - pad][x - pad];
        if (blink_off && (line[x].style & WM_BLINK))
            line[x].glyph = ' ';
        line[x].style &= ~WM_BLINK;
        if (id == focus && w->visible && !cursor_off && w->row + w->area.y + pad == y &&
            w->col + w->area.x + pad == x)
            line[x].style |= WM_CURSOR;
    }
    unsigned x = w->box.x + left, row = w->box.y + y;
    struct buffer *image = w->backdrop ? lookup(w->backdrop) : 0;
    if (image && image->format == 0x89 && cw && ch) {
        if (!clip.w) clip = (struct wm_clip){x*cw, row*ch, (right-left)*cw, ch, 0, 0};
        struct wm_image_span run = {
            {x, row, right-left, line + left, w->palette, font_view(w->font),
             w->background, w->cursor, clip},
            image->bytes, image->width, image->height,
            {(w->box.x + pad)*cw + clip.dx, (w->box.y + pad)*ch + clip.dy,
             (w->box.w - 2*pad)*cw, (w->box.h - 2*pad)*ch, 0, 0}
        };
        if (!q9a_driver_call(&devices.output, Q9D_WINDOW_BACKDROP, (uintptr_t)&run, sizeof(run)))
            return;
    }
    span(x, row, right-left, line + left, w->palette, w->background, w->font, w->cursor, clip);
}
/* Cache the topmost window at each cell. Only geometry, visibility and
 * stacking changes affect ownership. Text and graphics writes reuse it. */
static uint8_t owners[WM_ROWS][WM_COLS];
static void map_row(uint8_t *owner, unsigned r)
{
    for (unsigned x = 0; x < cols; ++x)
        owner[x] = WM_COUNT;
    for (unsigned i = 0; i < WM_COUNT; i++) {
        unsigned id = order[i];
        struct rect b = windows[id].box;
        if (shown(id) && r >= b.y && r < b.y + b.h)
            for (unsigned x = b.x; x < b.x + b.w; ++x)
                owner[x] = id;
    }
}
enum { TAB_MIN = 5, TAB_MAX = 13 };
struct tasks {
    unsigned windows[WM_COUNT], count, first, width;
};

static int task_visible(void)
{
    return !keyboard_only && (layout == CUSTOM || switch_until);
}

static int main_shell(void)
{
    const struct window *w = &windows[0];
    return w->owner > 1 && !w->ended && !w->detached &&
           w->program[0] == 'q' && w->program[1] == '9' &&
           w->program[2] == 's' && w->program[3] == 'h' && !w->program[4];
}

static struct tasks collect_tasks(void)
{
    struct tasks tasks = {0};
    if (!task_visible()) return tasks;
    unsigned active = 0;
    for (unsigned i = 0; i < units; ++i) {
        const struct window *w = &windows[i];
        if (w->ended || w->detached || (w->hidden && !w->minimized)) continue;
        if (i == focus) active = tasks.count;
        tasks.windows[tasks.count++] = i;
    }
    unsigned width = tasks.count ? cols / tasks.count : TAB_MIN;
    tasks.width = width < TAB_MIN ? TAB_MIN : width > TAB_MAX ? TAB_MAX : width;
    unsigned visible = cols / tasks.width;
    if (active >= visible)
        tasks.first = active - visible + 1;
    return tasks;
}

static unsigned task_at(unsigned x)
{
    struct tasks tasks = collect_tasks();
    if (!tasks.width || x >= (cols / tasks.width) * tasks.width) return WM_COUNT;
    unsigned index = tasks.first + x / tasks.width;
    return index < tasks.count ? tasks.windows[index] : WM_COUNT;
}

static void task_strip(void)
{
    if (!task_visible()) return;
    static const uint32_t colors[16] = {ACTIVE_LABEL, INACTIVE_HEADER, ACTIVE_HEADER,
                                      DESKTOP, INACTIVE_LABEL};
    struct tasks tasks = collect_tasks();
    struct wm_cell strip[WM_COLS];
    unsigned style = WM_FRAME_CHROME | WM_FRAME_TEXT;
    for (unsigned x = 0; x < cols; ++x)
        strip[x] = (struct wm_cell){' ', 0x30, style};
    unsigned x = 0;
    for (unsigned i = tasks.first; i < tasks.count && x + tasks.width <= cols; ++i) {
        unsigned id = tasks.windows[i];
        const struct window *w = &windows[id];
        unsigned attr = id == focus ? 0x20 : w->minimized ? 0x34 : 0x14;
        char label[4];
        unsigned length = window_descriptor(id, label);
        for (unsigned j = 0; j < length; ++j)
            strip[x+1+j] = (struct wm_cell){label[j],attr,style};
        const unsigned char *title = w->title[0] ? w->title : w->program;
        for (unsigned j = 0; j < sizeof(w->title) && title[j] && length+2+j < tasks.width; ++j)
            strip[x+length+2+j] = (struct wm_cell){title[j],attr,style};
        for (unsigned j = 0; j < tasks.width; ++j)
            strip[x+j].attr = j+1 == tasks.width && tasks.width > TAB_MIN ? 0x30 : attr;
        x += tasks.width;
    }
    span(0,rows-1,cols,strip,colors,colors,0,0,(struct wm_clip){0});
}
static unsigned min_pixel(unsigned a, unsigned b) { return a < b ? a : b; }

static struct rect pixel_box(struct rect b, struct rect remainder)
{
    return (struct rect){b.x * cw + remainder.x, b.y * ch + remainder.y,
                         b.w * cw + remainder.w, b.h * ch + remainder.h};
}

static struct rect window_pixels(const struct window *w)
{
    return pixel_box(w->box, w->pixel_remainder);
}

static struct rect canvas_pixels(const struct window *w)
{
    struct rect b = window_pixels(w);
    unsigned pad = inset();
    return (struct rect){b.x + pad * cw, b.y + pad * ch, b.w - 2 * pad * cw, b.h - 2 * pad * ch};
}

static int pixel_composition(void)
{
    if (layout == CUSTOM && cw && ch)
        for (unsigned i = 0; i < units; ++i) {
            struct rect r = windows[i].pixel_remainder;
            if (r.x || r.y || r.w || r.h)
                return 1;
        }
    return 0;
}

static void canvas_run(unsigned id, unsigned row, unsigned left, unsigned right,
                       unsigned only, struct wm_clip clip)
{
    const struct window *w = &windows[id];
    struct rect b = w->box, r = w->pixel_remainder;
    struct surface *g = &surfaces[id];
    unsigned pad = inset();
    struct wm_font_view label_font = {0};
    if (g->label_count) {
        label_font = font_view(0xc804);
        if (!label_font.bytes)
            label_font = font_view(0);
    }
    struct wm_raster run = {b.x + pad, b.y + pad, b.w - 2 * pad + !!r.w, b.h - 2 * pad + !!r.h,
                            left, row, right - left, g->front, g->palette,
                            0, 0, surface_width(g), surface_height(g), clip, r.w ? cw - r.w : 0, r.h ? ch - r.h : 0,
                            g->labels, g->label_count, label_font, surface_width(g), surface_height(g)};
    if (only == id) {
        run.x0 = g->x0;
        run.y0 = g->y0;
        run.x1 = g->x1;
        run.y1 = g->y1;
    }
    q9a_driver_call(&devices.output, Q9D_RASTER, (uintptr_t)&run, sizeof(run));
}

static void window_run(unsigned id, unsigned row, unsigned left, unsigned right,
                       unsigned only)
{
    struct rect b = windows[id].box;
    struct wm_clip clip = {0};
    unsigned pad = inset();
    if (row < pad || row >= b.h - pad) {
        paint_frame(id, row, left, right, 0, clip);
        return;
    }
    if (left < pad) {
        paint_frame(id, row, 0, 1, 0, clip);
        left = pad;
    }
    if (right > b.w - pad) {
        paint_frame(id, row, b.w - 1, b.w, 0, clip);
        right = b.w - pad;
    }
    if (left >= right)
        return;
    if (surfaces[id].mode)
        canvas_run(id, row - pad, left - pad, right - pad, only, clip);
    else
        paint_text(id, row, left, right, clip);
}

static const struct wm_cell blank[WM_COLS] = {0};

static struct wm_clip intersect_pixels(struct wm_clip clip, struct rect b)
{
    unsigned right = min_pixel(clip.x + clip.w, b.x + b.w);
    unsigned bottom = min_pixel(clip.y + clip.h, b.y + b.h);
    if (clip.x < b.x) clip.x = b.x;
    if (clip.y < b.y) clip.y = b.y;
    clip.w = right > clip.x ? right - clip.x : 0;
    clip.h = bottom > clip.y ? bottom - clip.y : 0;
    return clip;
}

static void fill_pixels(struct rect b, struct wm_clip clip, uint32_t color)
{
    clip = intersect_pixels(clip, b);
    if (!clip.w || !clip.h) return;
    unsigned left = clip.x / cw, end = (clip.x + clip.w + cw - 1) / cw;
    unsigned bottom = clip.y + clip.h;
    for (unsigned row = clip.y / ch; row * ch < bottom; ++row) {
        struct wm_clip run = intersect_pixels(clip, (struct rect){0, row * ch, cols * cw, ch});
        span(left, row, end - left, blank, &color, &color, 0, 0, run);
    }
}

static void paint_wallpaper(struct wm_clip clip)
{
    struct buffer *image = wallpaper ? lookup(wallpaper) : 0;
    if (image && image->format == 0x89) {
        struct wm_backdrop run = {image->bytes, image->width, image->height, clip};
        if (!q9a_driver_call(&devices.output, Q9D_BACKDROP, (uintptr_t)&run, sizeof(run)))
            return;
    }
    fill_pixels((struct rect){0, 0, cols * cw, rows * ch}, clip, DESKTOP);
}

static void pixel_title(unsigned id, struct rect outer, unsigned first, unsigned end,
                        unsigned shift, struct wm_clip clip)
{
    const struct window *w = &windows[id];
    unsigned origin = outer.x + shift;
    struct wm_clip title = intersect_pixels(clip, (struct rect){origin + first * cw, outer.y,
                                                               (end - first) * cw, ch});
    if (!title.w || !title.h) return;
    unsigned offset = w->pixel_remainder.x + shift;
    title.dx = offset % cw;
    title.dy = w->pixel_remainder.y;
    paint_frame(id, 0, (title.x - origin) / cw, (title.x + title.w - origin + cw - 1) / cw,
                offset / cw, title);
}

/* Borders follow the exact outer edges. The text grid stays anchored at
 * the inner origin, leaving any fraction of a cell as background. */
static void window_pixel_region(unsigned id, struct rect outer, struct wm_clip clip, unsigned only)
{
    const struct window *w = &windows[id];
    unsigned right = outer.x + outer.w, bottom = outer.y + outer.h;
    unsigned extra = w->pixel_remainder.w;
    unsigned split = w->box.w - 1;
    if (extra && !keyboard_only)
        split = w->box.w >= 14 ? w->box.w - 8 : w->box.w >= 6 ? w->box.w - 5 : 0;
    uint32_t edge = frame_edge(id), body = pane_background(id);
    pixel_title(id, outer, 0, split, 0, clip);
    if (extra) {
        struct rect gap = {outer.x + split * cw, outer.y, extra, ch};
        pixel_title(id, outer, split, split + 1, 0, intersect_pixels(clip, gap));
    }
    pixel_title(id, outer, split, w->box.w, extra, clip);
    fill_pixels((struct rect){outer.x, outer.y + ch, cw, outer.h - ch}, clip, body);
    fill_pixels((struct rect){right - cw, outer.y + ch, cw, outer.h - ch}, clip, body);
    fill_pixels((struct rect){outer.x + cw, bottom - ch, outer.w - 2 * cw, ch}, clip, body);
    fill_pixels((struct rect){outer.x, outer.y + ch, 1, outer.h - ch}, clip, edge);
    fill_pixels((struct rect){right - 1, outer.y + ch, 1, outer.h - ch}, clip, edge);
    fill_pixels((struct rect){outer.x, bottom - 1, outer.w, 1}, clip, edge);

    struct rect inner = {outer.x + cw, outer.y + ch, outer.w - 2 * cw, outer.h - 2 * ch};
    struct wm_clip content = intersect_pixels(clip, inner);
    if (!content.w || !content.h) return;
    int graphics = surfaces[id].mode;
    if (!graphics) {
        unsigned text_w = inner.w - w->pixel_remainder.w;
        unsigned text_h = inner.h - w->pixel_remainder.h;
        uint32_t bg = w->background[w->reverse ? w->fg : w->bg];
        if (text_w < inner.w)
            fill_pixels((struct rect){inner.x + text_w, inner.y, inner.w - text_w, text_h}, content, bg);
        if (text_h < inner.h)
            fill_pixels((struct rect){inner.x, inner.y + text_h, inner.w, inner.h - text_h}, content, bg);
        content = intersect_pixels(content, (struct rect){inner.x, inner.y, text_w, text_h});
        if (!content.w || !content.h) return;
    }
    content.dx = w->pixel_remainder.x;
    content.dy = w->pixel_remainder.y;
    unsigned left = (content.x - inner.x) / cw;
    unsigned end = (content.x + content.w - inner.x + cw - 1) / cw;
    unsigned limit = content.y + content.h;
    for (unsigned row = (content.y - inner.y) / ch; inner.y + row * ch < limit; ++row) {
        struct wm_clip run = intersect_pixels(content, (struct rect){inner.x, inner.y + row * ch, inner.w, ch});
        if (graphics)
            canvas_run(id, row, left, end, only, run);
        else
            paint_text(id, row + 1, left + 1, end + 1, run);
    }
}

/* Find visible rectangles at window edges without a per-pixel owner map. */
static void compose_pixels(struct rect damage, unsigned only)
{
    struct rect boxes[WM_COUNT];
    unsigned ids[WM_COUNT], count = 0;
    for (unsigned i = 0; i < WM_COUNT; ++i) {
        unsigned id = order[i];
        if (!shown(id)) continue;
        struct window *w = &windows[id];
        boxes[count] = window_pixels(w);
        ids[count++] = id;
    }
    unsigned bottom = damage.y + damage.h, right = damage.x + damage.w;
    for (unsigned y = damage.y; y < bottom;) {
        unsigned next_y = bottom;
        for (unsigned i = 0; i < count; ++i) {
            struct rect b = boxes[i];
            if (b.x >= right || b.x + b.w <= damage.x) continue;
            if (y < b.y && b.y < next_y) next_y = b.y;
            if (y - b.y < b.h && b.y + b.h < next_y) next_y = b.y + b.h;
        }
        for (unsigned x = damage.x; x < right;) {
            unsigned next_x = right, top = count;
            for (unsigned i = 0; i < count; ++i) {
                struct rect b = boxes[i];
                if (y - b.y >= b.h) continue;
                if (x - b.x < b.w) {
                    top = i;
                    if (b.x + b.w < next_x) next_x = b.x + b.w;
                } else if (x < b.x && b.x < next_x) {
                    next_x = b.x;
                }
            }
            struct wm_clip clip = {x, y, next_x - x, next_y - y, 0, 0};
            if (top < count) {
                unsigned id = ids[top];
                if (only == WM_COUNT || only == id)
                    window_pixel_region(id, boxes[top], clip, only);
            } else if (only == WM_COUNT) {
                paint_wallpaper(clip);
            }
            x = next_x;
        }
        y = next_y;
    }
    if (bottom > (rows - 1) * ch) task_strip();
}

static void compose(unsigned x, unsigned y, unsigned wide, unsigned high, unsigned only)
{
    if (pixel_composition()) {
        if (only < WM_COUNT && !shown(only)) return;
        struct rect extra = only < WM_COUNT ? windows[only].pixel_remainder :
                              (struct rect){0, 0, 2 * (cw - 1), 2 * (ch - 1)};
        struct rect b = pixel_box((struct rect){x, y, wide, high}, extra);
        b.w = min_pixel(b.w, cols * cw - b.x);
        b.h = min_pixel(b.h, rows * ch - b.y);
        compose_pixels(b, only);
        return;
    }
    for (unsigned r = y; r < y + high; ++r) {
        const uint8_t *owner = owners[r];
        for (unsigned k = x; k < x + wide;) {
            unsigned id = owner[k], left = k++;
            while (k < x + wide && owner[k] == id)
                ++k;
            if (only != WM_COUNT && id != only)
                continue;
            if (id == WM_COUNT) {
                if (wallpaper && cw && ch)
                    paint_wallpaper((struct wm_clip){left*cw, r*ch, (k-left)*cw, ch, 0, 0});
                else {
                    static const uint32_t desktop[16] = {DESKTOP};
                    span(left, r, k - left, blank, desktop, desktop, 0, 0, (struct wm_clip){0});
                }
                continue;
            }
            struct rect b = windows[id].box;
            window_run(id, r - b.y, left - b.x, k - b.x, only);
        }
    }
    if (y + high >= rows) task_strip();
}
static void damage(unsigned x, unsigned y, unsigned wide, unsigned high)
{
    compose(x, y, wide, high, WM_COUNT);
}
static void present(unsigned id)
{
    struct surface *g = &surfaces[id];
    if (!g->x1)
        return;
    unsigned stride = surface_width(g);
    for (unsigned y = g->y0; y < g->y1; y++)
        for (unsigned x = g->x0; x < g->x1; x++)
            g->front[y * stride + x] = g->back[y * stride + x];
    for (unsigned i = 0; i < 256; i++)
        g->palette[i] = g->colors[i];
    for (unsigned i = 0; i < g->pending_labels; i++)
        g->labels[i] = g->label_back[i];
    g->label_count = g->pending_labels;
    struct rect b = windows[id].box;
    if (shown(id))
        compose(b.x, b.y, b.w, b.h, id);
    g->x0 = stride;
    g->y0 = surface_height(g);
    g->x1 = g->y1 = 0;
}
static void reset_area(struct window *w);
static void leave_graphics(struct surface *g)
{
    if (g->wide_pixels) {
        devices.release(g->wide_pixels, 2 * WM_WIDE_WIDTH * WM_WIDE_HEIGHT);
        g->wide_pixels = 0;
    }
    g->mode = g->remaining = 0;
}
static void graphics_mode(unsigned id, unsigned mode)
{
    if (mode > 3)
        return;
    struct surface *g = &surfaces[id];
    if (mode != 3)
        leave_graphics(g);
    else if (!g->wide_pixels) {
        if (!devices.allocate || !devices.release)
            return;
        g->wide_pixels = devices.allocate(2 * WM_WIDE_WIDTH * WM_WIDE_HEIGHT);
        if (!g->wide_pixels)
            return;
    }
    if (windows[id].area.w) {
        reset_area(&windows[id]);
        windows[id].row = windows[id].col = 0;
    }
    windows[id].text_x = windows[id].screen = 0;
    windows[id].scale = 0;
    g->mode = mode;
    g->remaining = 0;
    g->pending_labels = g->label_count = 0;
    if (mode) {
        unsigned pixels = surface_width(g) * surface_height(g);
        g->back = g->wide_pixels ? g->wide_pixels : g->standard;
        g->front = g->back + pixels;
        for (unsigned i = 0; i < 256; i++)
            g->colors[i] =
                i < 16 ? windows[id].palette[i]
                       : (((i >> 5) * 255 / 7) << 16) | ((((i >> 2) & 7) * 255 / 7) << 8) | ((i & 3) * 85);
        for (unsigned i = 0; i < pixels; ++i)
            g->back[i] = 0;
        dirty_all(g);
        present(id);
    } else if (shown(id)) {
        struct rect b = windows[id].box;
        damage(b.x, b.y, b.w, b.h);
    }
}
static void redraw(void)
{
    for (unsigned r = 0; r < rows; ++r)
        map_row(owners[r], r);
    damage(0, 0, cols, rows);
}
/* A focus change can only reveal cells of the raised window or change
 * the borders and text cursors of the two affected windows. */
static int focus_cell(unsigned id, unsigned x, unsigned y)
{
    const struct window *w = &windows[id];
    unsigned col = x - w->box.x, row = y - w->box.y;
    if (!col || !row || col + 1 == w->box.w || row + 1 == w->box.h)
        return 1;
    return !surfaces[id].mode && w->visible && col == w->col + w->area.x + 1 && row == w->row + w->area.y + 1;
}
static void repaint_focus(unsigned old, int closing)
{
    if (pixel_composition()) {
        redraw();
        return;
    }
    struct rect b = windows[focus].box;
    for (unsigned y = 0; y < rows; ++y) {
        unsigned start = cols;
        /* A close can expose several windows in the same row. */
        uint8_t next[WM_COLS];
        if (closing) map_row(next, y);
        for (unsigned x = 0; x < cols; ++x) {
            unsigned before = owners[y][x];
            /* Raising never changes ownership outside the new top window. */
            if (closing) owners[y][x] = next[x];
            else if (x - b.x < b.w && y - b.y < b.h)
                owners[y][x] = focus;
            unsigned id = owners[y][x];
            if (before != id || (old != focus && (id == old || id == focus) && focus_cell(id, x, y))) {
                if (start == cols) start = x;
            } else if (start != cols) {
                damage(start, y, x - start, 1);
                start = cols;
            }
        }
        if (start != cols) damage(start, y, cols - start, 1);
    }
}
#include "level2.h"
static void place(struct window *w, struct rect box)
{
    if (w->depth && (w->box.w != box.w || w->box.h != box.h))
        reset_area(w);
    w->box = box;
    if (w->area.x + w->area.w > box.w - 2 * inset() || w->area.y + w->area.h > box.h - 2 * inset())
        reset_area(w);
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
static int display_cell_pixels(void)
{
    int64_t size = q9a_driver_call(&devices.output, Q9D_VIEWPORT, 0, 0);
    if (size <= 0 || !(size & 65535) || !(size >> 16))
        return 0;
    cw = size & 65535;
    ch = size >> 16;
    return 1;
}

static void arrange(unsigned mode)
{
    if (mode != CUSTOM) return_columns=0;
    if (mode != FULL && mode != CUSTOM) switch_until=0;
    if (mode <= DEVELOPMENT && focus >= 4)
        focus = 0;
    if (mode != FULL && (cols != native_cols || rows != native_rows)) {
        q9a_driver_call(&devices.output, Q9D_GRID, 0, 0);
        cols = native_cols;
        rows = native_rows;
        display_cell_pixels();
    }
    if (mode == FULL && layout != FULL) {
        previous = layout;
        for (unsigned i = 0; i < WM_COUNT; i++) {
            saved[i] = windows[i].box;
            saved_hidden[i] = windows[i].hidden;
            saved_remainder[i] = windows[i].pixel_remainder;
        }
    }
    if (layout == FULL && mode == CUSTOM) {
        for (unsigned i = 0; i < WM_COUNT; i++) {
            windows[i].box = saved[i];
            windows[i].pixel_remainder = saved_remainder[i];
            windows[i].hidden = i != focus && saved_hidden[i];
        }
    }
    unsigned half = cols / 2, mid = rows / 2;
    layout = mode;
    unsigned count=across();
    for (unsigned i = 0; i < WM_COUNT; i++) {
        struct window *w = &windows[i];
        if (mode != CUSTOM)
            w->pixel_remainder = (struct rect){0};
        if (mode!=CUSTOM && mode!=FULL) w->minimized=w->maximized=0;
        if (mode == MOSAIC) {
            if (i>=units) { w->hidden=1; continue; }
            unsigned col = i % count, row = i / count;
            unsigned x = col * cols / count, y = row * rows / WM_DOWN_COUNT;
            w->hidden = w->ended = w->detached;
            place(w, (struct rect){x, y, (col+1)*cols/count-x, (row+1)*rows/WM_DOWN_COUNT-y});
            continue;
        }
        if (mode <= DEVELOPMENT)
            w->hidden = w->ended || i >= 4;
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
/* Leave a title strip and a portion of every pane exposed. Reposition
 * the existing surfaces without DWSet, which would erase their content. */
static void cascade(void)
{
    if (layout == FULL)
        arrange(GRID);
    layout = CUSTOM;
    unsigned count=across(), dx = cols / (count+1), dy = rows / 5;
    unsigned wide = cols - (count-1)*dx;
    unsigned high = rows - (WM_DOWN_COUNT-1)*dy;
    for (unsigned i = 0; i < WM_COUNT; i++) {
        order[i] = i;
        windows[i].minimized=windows[i].maximized=0;
        windows[i].pixel_remainder = (struct rect){0};
        windows[i].hidden = windows[i].ended || i>=units;
        place(&windows[i], (struct rect){i%count*dx, (i% (count*4))/count*dy, wide, high});
    }
    for (unsigned i = WM_COUNT; i; --i)
        if (!windows[i-1].hidden) {
            focus = i-1;
            break;
        }
    redraw();
}
static void raise_window(unsigned id)
{
    focus = id;
    if (layout == DEVELOPMENT && id == 3)
        layout = GRID;
    windows[id].hidden = windows[id].minimized = 0;
    unsigned j = 0;
    for (unsigned i = 0; i < WM_COUNT; i++)
        if (order[i] != id)
            order[j++] = order[i];
    order[j] = id;
}
static void restore_window(unsigned id, int activate);
static void select_window(unsigned id)
{
    if (windows[id].detached) return;
    if (id >= 4 && layout <= DEVELOPMENT)
        arrange(MOSAIC);
    if (windows[id].ended) {
        restore_window(id, 1);
        return;
    }
    unsigned old = focus;
    int same_layout = layout == CUSTOM || layout == GRID || layout == MOSAIC ||
                      (layout == DEVELOPMENT && id != 3) ||
                      ((layout == HORIZONTAL || layout == VERTICAL) && id / 2 == old / 2);
    if (id == old && !windows[id].hidden && order[WM_COUNT - 1] == id)
        return;
    int minimized=windows[id].minimized;
    raise_window(id);
    if (minimized) redraw();
    else if (same_layout)
        repaint_focus(old, 0);
    else
        arrange(layout);
    if (task_visible()) task_strip();
}
static void queue_key(struct window *w, unsigned key)
{
    uint8_t next = w->head + 1;
    if (next != w->tail) {
        w->queue[w->head] = (uint8_t)key;
        w->head = next;
    }
}
static void launch_shortcut(unsigned key)
{
    if (!main_shell()) return;
    select_window(0);
    queue_key(&windows[0], key == WM_OPEN_FILES ? Q9_SCF_FILES : Q9_SCF_APPS);
}
static void screen_mode(unsigned columns)
{
    int64_t size = q9a_driver_call(&devices.output, Q9D_GRID, columns, 0);
    if (size <= 0 || (size & 65535) > WM_COLS || (size & 65535) < 16 || (size >> 16) > WM_ROWS ||
        (size >> 16) < 8)
        return;
    cols = size & 65535;
    rows = size >> 16;
    display_cell_pixels();
    arrange(FULL);
}
/* Device defaults survive DWEnd, like CoWin IT.VAL/IT.STY. SCF owns
 * the open paths and their options independently of this display state. */
static void restore_window(unsigned id, int activate)
{
    struct window *w = &windows[id];
    struct q9a_window_defaults d = w->initial;
    w->text_x = w->screen = 0;
    w->logic = w->pattern = w->protect = w->transparent = w->proportional = 0;
    w->pen_x = w->pen_y = 0;
    w->scale = 1;
    w->ended = w->style = w->reverse = 0;
    w->terminal = 0;
    w->visible = 1;
    w->cursor = 0;
    w->cursor_ms = BLINK_MS;
    restart_cursor(id);
    w->fg = d.fg;
    w->bg = d.bg;
    w->border = d.border;
    w->pointer = d.pointer;
    w->font = d.font;
    reset_palette(w);
    clear(w);
    if (d.type == 1 || d.type == 2) {
        raise_window(id);
        screen_mode(d.width);
    } else {
        if (layout == FULL) {
            unsigned hidden[WM_COUNT], original = cols;
            for (unsigned i = 0; i < WM_COUNT; ++i)
                hidden[i] = windows[i].hidden;
            /* A temporary redirect should not scroll rows off /term just
             * because the default grid is two rows shorter than its text. */
            if (preserve_primary && !focus && cols + 2 <= native_cols && rows + 2 <= native_rows) {
                windows[0].box = (struct rect){0, 0, cols + 2, rows + 2};
                layout = CUSTOM;
            } else {
                arrange(GRID);
            }
            for (unsigned i = 0; i < WM_COUNT; ++i)
                windows[i].hidden = hidden[i];
            if (!focus) return_columns = original;
        }
        w->box = (struct rect){d.x, d.y, d.width, d.height};
        w->pixel_remainder = (struct rect){0};
        /* Opening a redirect must leave keyboard input with the shell. */
        unsigned old = focus;
        raise_window(id);
        if (!activate && !windows[old].hidden) focus = old;
        arrange(!activate && layout == MOSAIC ? MOSAIC : CUSTOM);
    }
}
static void action(unsigned key)
{
    if (key == WM_OPEN_FILES || key == WM_OPEN_APPS) launch_shortcut(key);
    else if (key==WM_SWITCH || key==WM_BACK) {
        unsigned id=focus;
        do {
            id=(id+(key==WM_SWITCH?1:units-1))%units;
        } while(id!=focus && windows[id].hidden && !windows[id].minimized);
        switch_until=clock_ms ? clock_ms+850 : 0;
        select_window(id);
        if (switch_until) damage(0,rows-1,cols,1);
    } else if (key >= WM_FIRST && key < WM_NEXT)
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
    } else if (key == WM_TEXT) {
        windows[focus].prefix = windows[focus].used = windows[focus].need = 0;
        graphics_mode(focus, 0);
    } else if (key == WM_40)
        screen_mode(40);
    else if (key == WM_80)
        screen_mode(80);
    else if (key == WM_NATIVE)
        screen_mode(0);
    else if (key == WM_CASCADE)
        cascade();
    else if (key == WM_MOSAIC)
        arrange(MOSAIC);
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
        if (layout == MOSAIC) {
            unsigned count=across();
            if (key == WM_LEFT && id % count) --id;
            if (key == WM_RIGHT && id % count != count-1 && id+1<units) ++id;
            if (key == WM_UP && id >= count) id -= count;
            if (key == WM_DOWN && id + count < units) id += count;
        } else if (layout == HORIZONTAL || layout == VERTICAL)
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
        for (unsigned x = w->area.x; x < w->area.x + width(w); x++)
            w->text[w->area.y + r - 1][x] = w->text[w->area.y + r][x];
    erase(w, height(w) - 1, 0);
    w->row = height(w) - 1;
}
static void put_gc(unsigned id, unsigned x, unsigned y);
static void escape(unsigned id, unsigned prefix, unsigned code)
{
    struct window *w = &windows[id];
    const unsigned char *a = w->args;
    if (prefix == 0x1b && code >= 0x71 && code <= 0x7e) {
        if (code == 0x71)
            graphics_mode(id, a[0]);
        else if (surfaces[id].mode) {
            if (code == 0x7a)
                present(id);
            else
                draw(&surfaces[id], code, a, &devices);
        }
        return;
    }
    if (prefix == 0x1b && code >= 0x40 && code <= 0x54) {
        if (code == 0x4e)
            put_gc(id, word(a), word(a + 2));
        else
            level2_draw(id, code, a);
        return;
    }
    if (prefix == 2) {
        unsigned x = a[0] - 32U, y = a[1] - 32U;
        if (x < width(w) && y < height(w)) {
            w->col = x;
            w->row = y;
        }
    } else if (prefix == 5) {
        if (code == 0x20 || code == 0x21)
            w->visible = code & 1;
        else if (code == 0x22)
            w->cursor = 1u + a[0];
        else if (code == 0x23)
            w->cursor_ms = 10u * a[0];
        else if (code == 0x24 && a[0] <= 1 && w->terminal != a[0]) {
            w->terminal = a[0];
            if (w->terminal) {
                w->saved_fg=w->fg; w->saved_bg=w->bg;
                w->saved_style=w->style; w->saved_reverse=w->reverse;
                w->saved_visible=w->visible;
                w->fg=7; w->bg=w->style=w->reverse=0;
            } else {
                w->fg=w->saved_fg; w->bg=w->saved_bg;
                w->style=w->saved_style; w->reverse=w->saved_reverse;
                w->visible=w->saved_visible;
            }
        }
        if (code >= 0x21 && code <= 0x23)
            restart_cursor(id);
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
        case 0x22:
        case 0x23:
        case 0x25:
            area_command(id, code, a);
            break;
        case 0x2c:
        case 0x2d:
            block_command(id, code, a);
            return;
        case 0x2e:
            w->pattern = word(a);
            return;
        case 0x2f:
            if (*a <= 3) w->logic = *a;
            return;
        case 0x35: w->scale = !!*a; return;
        case 0x36: w->protect = !!*a; return;
        case 0x3c: w->transparent = !!*a; return;
        case 0x3d:
            w->style = (w->style & ~WM_BOLD) | (*a ? WM_BOLD : 0);
            return;
        case 0x3f: w->proportional = !!*a; return;
        case 0x6d:
        case 0x29:
            define_buffer(a, code == 0x6d);
            return;
        case 0x2a:
            if (a[0] != 255)
                kill_buffer(word(a));
            redraw();
            return;
        case 0x6e:
        case 0x2b:
            begin_load(id, a, code == 0x6e);
            return;
        case 0x39: { /* GCSet, group zero hides the pointer. */
            struct buffer *b = lookup(word(a));
            if (!a[0])
                w->pointer = 0;
            else if (b && b->format == 0x86)
                w->pointer = b->key;
            return;
        }
        case 0x3a:
            if (word(a) && !font_view(word(a)).bytes)
                return;
            w->font = word(a);
            break;
        case 0x20: { /* DWSet: the current screen omits the border parameter. */
            struct rect b = {a[1], a[2], a[3], a[4]};
            if (!a[0] && overlaps_protected(id, cw && ch ? pixel_box(b, (struct rect){0}) : b))
                return;
            if (a[0] == 3 || a[0] == 4 || a[0] > 8)
                return;
            unsigned columns = a[0] == 5 || a[0] == 7 ? 80 : 40;
            if (a[0] >= 5 && !b.x && !b.y && b.w == columns && (b.h == 24 || b.h == 25) &&
                a[5] < 16 && a[6] < 16 && a[7] < 16) {
                reset_area(w);
                raise_window(id);
                screen_mode(columns);
                w->fg = a[5];
                w->bg = a[6];
                w->border = a[7];
                clear(w);
                graphics_mode(id, 1);
                w->screen = a[0];
                w->scale = 1;
                w->pen_x = w->pen_y = 0;
                if (w->bg) {
                    for (unsigned i = 0; i < WM_WIDTH * WM_HEIGHT; ++i)
                        surfaces[id].back[i] = w->bg;
                    dirty_all(&surfaces[id]);
                    present(id);
                }
                return;
            }
            if ((a[0] == 1 || a[0] == 2) && !b.x && !b.y && b.w == (a[0] == 1 ? 40 : 80) && b.h == 24 &&
                a[5] < 16 && a[6] < 16 && a[7] < 16) {
                reset_area(w);
                w->screen = 0;
                leave_graphics(&surfaces[id]);
                raise_window(id);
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
            reset_area(w);
            w->screen = 0;
            leave_graphics(&surfaces[id]);
            if (layout == FULL)
                arrange(GRID);
            layout = CUSTOM;
            w->maximized=0;
            w->box = b;
            w->pixel_remainder = (struct rect){0};
            w->fg = a[5];
            w->bg = a[6];
            if (a[0])
                w->border = a[7];
            clear(w);
            raise_window(id);
            arrange(CUSTOM);
            return;
        }
        case 0x21:
            select_window(id);
            return;
        case 0x24: {
            unsigned old = focus;
            reset_area(w);
            if (transfers[id].pending) release(transfers[id].pending);
            transfers[id]=(struct transfer){0};
            surfaces[id].remaining=0;
            w->prefix=w->used=w->need=0;
            w->minimized=w->maximized=w->closing=w->close_sent=0;
            w->ended = w->hidden = 1;
            w->backdrop = 0;
            w->head = w->tail = 0;
            leave_graphics(&surfaces[id]);
            clear(w);
            if (id == focus) {
                for (unsigned j = WM_COUNT; j; --j) {
                    unsigned other = order[j - 1];
                    if (!windows[other].hidden && !windows[other].ended) {
                        raise_window(other);
                        break;
                    }
                }
            }
            if (layout == CUSTOM || layout == MOSAIC) {
                repaint_focus(old, 1);
                if (task_visible()) task_strip();
            } else redraw();
            w->pixel_remainder = (struct rect){0};
            return;
        }
        case 0x6f: /* Q9 title, padded with NULs */
            for (unsigned i = 0; i < sizeof(w->title); ++i)
                w->title[i] = a[i] >= 32 && a[i] <= 126 ? a[i] : 0;
            if (shown(id) && inset())
                damage(w->box.x, w->box.y, w->box.w, 1);
            if (task_visible()) task_strip();
            return;
        case 0x68: /* Select a shared RGB image as the desktop backdrop. */
        case 0x69: { /* Select it for the receiving text window. */
            unsigned key = word(a);
            struct buffer *image = key ? lookup(key) : 0;
            if (!key || (image && image->format == 0x89)) {
                if (code == 0x68) wallpaper = key;
                else w->backdrop = key;
                redraw();
            }
            return;
        }
        case 0x70: /* Q9 layout extension */
            if (a[0] == 8) {
                cascade();
                return;
            }
            if (a[0] > 7)
                return;
            raise_window(id);
            if (a[0] == 7)
                arrange(MOSAIC);
            else if (a[0] <= DEVELOPMENT) {
                if (a[0] == DEVELOPMENT && focus == 3)
                    focus = 0;
                arrange(a[0]);
            } else
                screen_mode(a[0] == 4 ? 0 : a[0] == 5 ? 80 : 40);
            return;
        case 0x30:
            reset_palette(w);
            if (surfaces[id].mode) {
                for (unsigned j = 0; j < 16; j++)
                    surfaces[id].colors[j] = w->palette[j];
                dirty_all(&surfaces[id]);
                present(id);
            }
            break;
        case 0x31:
            if (a[0] < 16 && a[1] < 64) {
                unsigned c = a[1]; /* CoCo RGB palette bits: R G B r g b */
                unsigned r = ((c >> 4) & 2) | ((c >> 2) & 1), g = ((c >> 3) & 2) | ((c >> 1) & 1),
                         b = ((c >> 2) & 2) | (c & 1);
                w->palette[a[0]] = w->background[a[0]] = (r * 85 << 16) | (g * 85 << 8) | b * 85;
                if (surfaces[id].mode) {
                    surfaces[id].colors[a[0]] = w->palette[a[0]];
                    dirty_all(&surfaces[id]);
                    present(id);
                }
            }
            break;
        case 0x60:
        case 0x61:
            /* WildBits text LUTs use index,R,G,B,A. The display is opaque. */
            if (a[0] < 16) {
                uint32_t *lut = code == 0x60 ? w->palette : w->background;
                lut[a[0]] = (a[1] << 16) | (a[2] << 8) | a[3];
            }
            break;
        case 0x66:
            if (surfaces[id].mode) {
                surfaces[id].pending_labels = 0;
                dirty_all(&surfaces[id]);
            }
            return;
        case 0x67:
            if (surfaces[id].mode)
                canvas_label(&surfaces[id], a);
            return;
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
    if (prefix == 2 || prefix == 5 || prefix == 0x1f)
        return; /* write_byte marks cursor damage; styles affect future cells. */
    if (shown(id))
        damage(w->box.x, w->box.y, w->box.w, w->box.h);
}
static unsigned parameters(unsigned prefix, unsigned code)
{
    if (prefix == 5)
        return code >= 0x22 && code <= 0x24;
    if (prefix != 0x1b)
        return 0;
    if (code >= 0x71)
        return gfx_length(code);
    /* CoWin L0027. DWSet drops its final byte on the current screen. */
    static const uint8_t lengths[] = {
        8,0,7,0,0,4,0,0, 0,4,2,9,10,6,2,1,
        0,2,1,1,1,1,1,0, 0,2,2,0,1,1,0,1,
        4,4,4,4,4,4,4,4, 4,4,4,4,0,0,4,0,
        2,4,12,2,4
    };
    if (code == 0x60 || code == 0x61 || code == 0x67) return 5;
    if (code == 0x68 || code == 0x69) return 2;
    if (code == 0x6d) return 6;
    if (code == 0x6e) return 11;
    if (code == 0x6f)
        return 12;
    if (code == 0x70)
        return 1;
    return code >= 0x20 && code <= 0x54 ? lengths[code - 0x20] : 0;
}
/* Damage belongs to one synchronous write. Keep cursor movement off the
 * display until the final cell is known. A scroll subsumes earlier changes. */
struct text_damage {
    uint64_t rows;
    unsigned full;
    uint8_t left[WM_ROWS], right[WM_ROWS];
};
static void mark(struct text_damage *d, unsigned x, unsigned y)
{
    uint64_t bit = UINT64_C(1) << y;
    if (!(d->rows & bit)) {
        d->rows |= bit;
        d->left[y] = x;
        d->right[y] = x + 1;
    } else {
        if (x < d->left[y]) d->left[y] = x;
        if (x >= d->right[y]) d->right[y] = x + 1;
    }
}
static void flush_text(unsigned id, struct text_damage *d)
{
    struct window *w = &windows[id];
    unsigned left = w->box.x + inset() + w->area.x, top = w->box.y + inset() + w->area.y;
    if (d->full) {
        compose(left, top, width(w), height(w), id);
        d->full = 0;
        d->rows = 0;
    }
    while (d->rows) {
        unsigned r = __builtin_ctzll(d->rows);
        compose(left + d->left[r], top + r, d->right[r] - d->left[r], 1, id);
        d->rows &= d->rows - 1;
    }
}
/* A command can span writes. Interpret parameters as raw bytes, including NUL. */
static void write_byte(unsigned id, unsigned char c, struct text_damage *d)
{
    struct window *w = &windows[id];
    if (w->ended)
        restore_window(id, 1);
    unsigned x = w->col, y = w->row, all = 0, control = w->prefix;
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
        /* Layout, mode and palette changes can repaint or move the window. */
        if (prefix == 0x1b && w->command <= 0x71 && (w->command < 0x32 || w->command > 0x33))
            flush_text(id, d);
        escape(id, prefix, w->command);
        if (w->screen && prefix == 2)
            w->text_x = w->col * (w->screen == 5 || w->screen == 7 ? 4 : 8);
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
            for (unsigned r = y + 1; r < height(w); r++)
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
            if (c < 32)
                return;
            w->text[y + w->area.y][x + w->area.x] = cell(w, c);
            w->col++;
        }
    if (!control && (w->screen || w->area.w) && surfaces[id].mode)
        graphics_character(w, &surfaces[id], c, x, y);
    if (w->col >= width(w)) {
        if (w->terminal) w->col = width(w)-1;
        else { w->col = 0; w->row++; }
    }
    if (w->row >= height(w)) {
        scroll(w);
        all = 1;
    }
    if (surfaces[id].mode || !shown(id))
        return;
    if (all) d->full = 1;
    if (!d->full) {
        mark(d, x, y);
        if (id == focus && (x != w->col || y != w->row))
            mark(d, w->col, w->row);
    }
}
static void mirror_text(unsigned id, uint8_t c)
{
    if (!id && devices.mirror.entry && !surfaces[id].mode && !surfaces[id].remaining &&
        !transfers[id].remaining && !windows[id].prefix && c != 27)
        q9a_driver_call(&devices.mirror, Q9D_WRITE, c, 0);
}
static void write_bytes(unsigned id, const uint8_t *bytes, unsigned count, int mirror)
{
    struct text_damage d;
    d.rows = d.full = 0;
    struct surface *g = &surfaces[id];
    while (count) {
        unsigned n = 1;
        if (transfers[id].remaining)
            n = load_bytes(id, bytes, count);
        else if (g->remaining)
            n = block_span(g, bytes, count);
        else {
            if (mirror) mirror_text(id, *bytes);
            write_byte(id, *bytes, &d);
        }
        bytes += n;
        count -= n;
    }
    flush_text(id, &d);
    if ((windows[id].screen || windows[id].area.w) && g->mode)
        present(id);
}
#include "pointer.h"
static void put_gc(unsigned id, unsigned x, unsigned y)
{
    struct window *w = &windows[id];
    x = pixel_x(w, x);
    struct rect r = viewport(&surfaces[id]);
    if (x >= r.w || y >= r.h || !shown(id) || !pointer_grid())
        return;
    struct rect b = canvas_pixels(w);
    mouse.x = b.x + (r.x + x) * b.w / surface_width(&surfaces[id]);
    mouse.y = b.y + (r.y + y) * b.h / surface_height(&surfaces[id]);
    snap_pointer();
}
/* Use the same millisecond clock on every display. Input restarts only
 * the focused caret, never the blink attributes of text in other windows. */
static void poll_blink(uint32_t now, int input)
{
    if (input || cursor_focus != focus) {
        cursor_epoch = now;
        cursor_focus = focus;
    }
    unsigned period = windows[focus].cursor_ms;
    unsigned off = period && (((now - cursor_epoch) / period) & 1);
    unsigned changed = off != cursor_off;
    cursor_off = off;
    unsigned phase = (now / BLINK_MS) & 1;
    if (has_blink && phase != blink_off) {
        blink_off = phase;
        unsigned pad = inset();
        for (unsigned i = 0; i < units; ++i) {
            if (!shown(i) || surfaces[i].mode) continue;
            const struct window *w = &windows[i];
            for (unsigned y = 0; y + 2 * pad < w->box.h; ++y) {
                unsigned x = 0, end = w->box.w - 2 * pad;
                while (x < end) {
                    if (!(w->text[y][x].style & WM_BLINK)) { ++x; continue; }
                    unsigned start = x++;
                    while (x < end && (w->text[y][x].style & WM_BLINK)) ++x;
                    compose(w->box.x + pad + start, w->box.y + pad + y, x - start, 1, i);
                }
            }
        }
    }
    const struct window *w = &windows[focus];
    if (changed && w->visible && shown(focus) && !surfaces[focus].mode) {
        unsigned x = w->area.x + w->col, y = w->area.y + w->row;
        if (x + 2 * inset() < w->box.w && y + 2 * inset() < w->box.h)
            compose(w->box.x + inset() + x, w->box.y + inset() + y, 1, 1, focus);
    }
}
static int poll_input(void)
{
    int input = 0;
    /* Bound work per scheduler poll even under continuous keyboard traffic. */
    for (unsigned n = 0; n < 32; n++) {
        int c = (int)q9a_driver_call(&devices.input, Q9D_READ, 0, 0);
        if (c < 0)
            break;
        input = 1;
        /* Function keys are raw input for graphics and terminal sessions.
         * Reserve space for the complete sequence before queuing any bytes. */
        if (c >= WM_F1 && c < WM_F1 + 12) {
            static const uint8_t codes[] = {11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 23, 24};
            struct window *w = &windows[focus];
            if ((surfaces[focus].mode || w->terminal) && (uint8_t)(w->tail - w->head - 1) >= 5) {
                unsigned n = codes[c - WM_F1];
                w->queue[w->head++] = 27;
                if (w->terminal && c < WM_F1+4) {
                    w->queue[w->head++] = 'O';
                    w->queue[w->head++] = 'P'+c-WM_F1;
                    continue;
                }
                w->queue[w->head++] = '[';
                w->queue[w->head++] = '0' + n / 10;
                w->queue[w->head++] = '0' + n % 10;
                w->queue[w->head++] = '~';
            }
            continue;
        }
        if (c >= WM_FIRST) {
            action(c);
            continue;
        }
        queue_key(&windows[focus], c);
    }
    return input;
}
int64_t q9a_driver_dispatch(void *data, uint64_t op, uintptr_t a, uintptr_t b)
{
    (void)data;
    if (op == Q9D_START) {
        if (started)
            return 0;
        if (!a || (b != sizeof(devices) && b != sizeof(struct wm_start)))
            return -1;
        const struct wm_start *config = b == sizeof(struct wm_start) ? (const void *)a : 0;
        keyboard_only = config && config->keyboard_only;
        preserve_primary = config && config->preserve_primary;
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
            w->ended = w->detached = i && config && config->attach_on_open;
            reset_palette(w);
            w->initial = i ? wm_text_window(i & 1 ? cols / 2 : 0, i & 2 ? rows / 2 : 0,
                                            cols / 2, rows / 2, 0) : wm_primary();
            w->scale = 1;
            w->pointer = 0xcc01;
            w->fg = 15;
            w->border = 11;
            w->visible = 1;
            w->cursor = 0;
            w->cursor_ms = BLINK_MS;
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
    if (op == Q9D_STOP) {
        for (unsigned id = 0; id < WM_COUNT; ++id) {
            end_group(id);
            leave_graphics(&surfaces[id]);
        }
        for (unsigned group = 1; group <= 255; ++group)
            kill_buffer(group << 8);
        return 0;
    }
    if (!started)
        return -1;
    if (op == Q9D_STATUS) {
        if (!a || b != sizeof(struct wm_status)) return -225;
        *(struct wm_status *)a = (struct wm_status){
            focus, width(&windows[focus]), height(&windows[focus]), surfaces[focus].mode
        };
        return 0;
    }
    if (op == Q9D_DISPLAY_INFO)
        return q9a_driver_call(&devices.output,Q9D_DISPLAY_INFO,a,b);
    if (op == Q9D_MOUSE) {
        if (!a || b != sizeof(mouse))
            return -225;
        *(struct q9a_mouse_state *)a = mouse;
        return 0;
    }
    if (op == Q9D_GP_LIST)
        return list_buffers((void *)a, b);
    if (op == Q9D_POLL) {
        clock_ms=b;
        if (switch_until && b>=switch_until) {
            switch_until=0;
            damage(0,rows-1,cols,1);
        }
        int input = poll_input();
        poll_mouse(b);
        poll_blink((uint32_t)b, input);
        return 0;
    }
    if (b >= WM_COUNT)
        return -1;
    struct window *w = &windows[b];
    if (op == Q9D_CANVAS_SIZE)
        return surfaces[b].mode ? surface_width(&surfaces[b]) | (surface_height(&surfaces[b]) << 16) : 0;
    if (op == Q9D_CANVAS_MOUSE) {
        if (!a) return -225;
        *(struct q9a_canvas_mouse *)a = canvas_mouse(b);
        return 0;
    }
    if (op == Q9D_GP_GROUP) return claim_group(b);
    if (op == Q9D_SESSION) {
        struct q9a_session *session=(void *)a;
        if (!session) return -225;
        session->volume = 100;
        if (w->closing && !w->close_sent && w->closing==session->pid &&
            w->generation==session->generation && b && session->pid>1) {
            session->signal=Q9A_S_QUIT;
            w->close_sent=1;
        }
        int closed = w->closing && !session->pid;
        unsigned changed=w->owner!=session->pid || w->generation!=session->generation;
        for(unsigned i=0;!changed && session->program && i<sizeof w->program;i++) {
            changed=w->program[i]!=(unsigned char)session->program[i];
            if (!session->program[i]) break;
        }
        if (changed) {
            if (temporary[b] && w->owner &&
                (w->owner != session->pid || w->generation != session->generation)) {
                end_group(b);
                graphics_mode(b, 0);
            }
            w->generation=session->generation;
            w->owner=session->pid;
            w->closing=w->close_sent=0;
            const char *name=session->program;
            for(unsigned i=0;i<sizeof w->program;i++)
                w->program[i]=name && *name ? *name++ : 0;
            if (closed) escape(b,27,0x24);
            else if (inset() && shown(b)) damage(w->box.x,w->box.y,w->box.w,1);
            if (task_visible()) task_strip();
        }
        return 0;
    }
    if (op == Q9D_WINDOW_END) {
        /* Device termination is stronger than DWEnd. Drop incomplete
           uploads and UI state. The physical display belongs to /term. */
        if (!b) return -225;
        end_group(b);
        w->detached=1;
        escape(b,27,0x24);
        struct q9a_window_defaults initial=w->initial;
        struct rect box=w->box;
        for (unsigned i=0; i<sizeof(*w); ++i) ((unsigned char *)w)[i]=0;
        w->initial=initial;
        w->box=box;
        w->hidden=w->ended=w->detached=1;
        reset_palette(w);
        while(units>WM_BASE && windows[units-1].detached) units--;
        if (return_columns && !focus) {
            unsigned i=1;
            while (i<units && windows[i].hidden) ++i;
            if (i==units) screen_mode(return_columns);
        }
        sync_pointer();
        return 0;
    }
    if (op == Q9D_WINDOW_DEFAULTS) {
        if (!a)
            return -225;
        struct q9a_window_defaults d = *(const struct q9a_window_defaults *)a;
        if (!d.type && b)
            d = wm_grid_defaults(b, native_cols, native_rows);
        if (d.type == 255 && (d.x + d.width > native_cols || d.y + d.height > native_rows ||
                              d.width < 4 || d.height < 3))
            return -225;
        if (b>=units) {
            units=b+1;
            w->hidden=1;
        }
        w->initial = d;
        int reopen=w->detached;
        w->detached=0;
        if (!b || reopen || w->hidden || w->ended)
            restore_window(b, 0);
        return 0;
    }
    if (op == Q9D_WRITE_RECORD) {
        /* Record-oriented consoles accept CR alone as well as cooked CRLF.
         * Never translate an escape parameter, GP upload or raster byte. */
        uint8_t c = a;
        mirror_text(b, c);
        unsigned paired = w->after_cr && c == 10;
        w->after_cr = 0;
        if (paired) return 0;
        unsigned text = !w->prefix && !transfers[b].remaining && !surfaces[b].remaining;
        unsigned wrapped = w->wrapped;
        w->wrapped = 0;
        if (text && (c == 13 || c == 10)) {
            const uint8_t newline[] = {13, 10};
            write_bytes(b, newline, wrapped ? 1 : 2, 0);
            w->after_cr = c == 13;
        } else {
            write_bytes(b, &c, 1, 0);
            w->wrapped = text && c >= 32 && !w->col;
        }
        sync_pointer();
        return 0;
    }
    if (op == Q9D_WRITE) {
        uint8_t c = a;
        write_bytes(b, &c, 1, 1);
        sync_pointer();
        return 0;
    }
    if (op == Q9D_WRITE_SPAN) {
        const struct q9a_output_span *s = (const void *)a;
        if (!s || (!s->bytes && s->count)) return -1;
        write_bytes(b, s->bytes, s->count, 1);
        sync_pointer();
        return 0;
    }
    if (op == Q9D_RX_COUNT)
        return (uint8_t)(w->head - w->tail);
    if (op == Q9D_GRID)
        return width(w) | (height(w) << 16);
    if (op == Q9D_READ) {
        if (w->head == w->tail)
            return -1;
        return w->queue[w->tail++];
    }
    return -1;
}
