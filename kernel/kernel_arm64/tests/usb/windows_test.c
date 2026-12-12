/* Exercise real HID translation, compositor and framebuffer code together. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../../../driver/usb/host/usb.h"
#include "../../../../driver/video/pi400/framebuffer.h"
#include "../../../../driver/video/winman/winman.c"
static struct q9_framebuffer screen;
#include "../../../../driver/video/pi400/window_display.h"

static struct q9_usb_bus keyboard;
static struct q9_usb_keyboard keys;
static uint32_t pixels[768][1032];
static int64_t display(void *ctx, uint64_t op, uintptr_t a, uintptr_t b)
{
    (void)ctx;
    if (op == Q9D_GRID)
        return grid(a);
    assert(op == Q9D_BLIT && b == sizeof(struct wm_span));
    int result = blit((void *)a);
    assert(!result);
    return result;
}
static int64_t input(void *ctx, uint64_t op, uintptr_t a, uintptr_t b)
{
    (void)ctx;
    (void)a;
    (void)b;
    assert(op == Q9D_READ);
    return q9_usb_getchar(&keyboard);
}
static void keypress(unsigned mod, unsigned code)
{
    uint8_t report[8] = {mod, 0, code};
    q9_usb_keyboard_report(&keyboard, &keys, report, 8, 0);
    if (mod || code == 0x9c || code == 0xd8)
        q9_usb_keyboard_repeat(&keyboard, &keys, 501);
    report[2] = 0;
    q9_usb_keyboard_report(&keyboard, &keys, report, 8, 502);
}
static void hot(unsigned code)
{
    keypress(4, code);
    q9a_driver_dispatch(0, Q9D_POLL, 0, 0);
}
static void send(unsigned id, const char *s, unsigned n)
{
    while (n--)
        assert(!q9a_driver_dispatch(0, Q9D_WRITE, (unsigned char)*s++, id));
}
#define SEND(id, s) send(id, s, sizeof(s) - 1)
static void check_size(unsigned w, unsigned h)
{
    assert(q9a_driver_dispatch(0, Q9D_GRID, 0, focus) == (int64_t)(w + (h << 16)));
}
/* Inspect the 64x24 upper-left pane, excluding its title and text. */
static void check_frame(uint32_t color)
{
    for (unsigned y = 0; y < 384; ++y) {
        for (unsigned x = 0; x < 512; ++x) {
            if (y < 16 && x >= 8 && x < 48)
                continue;
            if (x >= 8 && x < 504 && y >= 16 && y < 368)
                continue;
            int horizontal = (y == 6 || y == 7 || y == 374 || y == 375) && x >= 3 && x <= 508;
            int vertical = (x == 3 || x == 4 || x == 507 || x == 508) && y >= 6 && y <= 375;
            assert(pixels[y][x] == (horizontal || vertical ? color : 0));
        }
    }
}
#include "window_commands.h"
int main(int argc, char **argv)
{
    memset(pixels, 0x5a, sizeof pixels);
    q9_fb_init(&screen, &pixels[0][0], 1024, 768, 1032, 768, 0, 0);
    struct q9a_console_devices dev = {.input = {0, input}, .output = {0, display}};
    keyboard.window_keys = 1;
    assert(!q9a_driver_dispatch(0, Q9D_START, (uintptr_t)&dev, sizeof dev));
    check_size(80, 24);
    assert(layout == FULL && focus == 0 && cell_width == 12 && cell_height == 32);
    hot(43);
    assert(focus == 0);
    hot(10);
    check_size(62, 22);
    check_frame(defaults[11]);
    assert(shadow[0][4].glyph == '1');
    const struct { unsigned mod, code, expected; } cycle[] = {
        {2, 0x9c, 3}, {0, 0x9c, 0}, {0, 0x9c, 1}, {32, 0x9c, 0},
        {2, 0xd8, 3}, {0, 0xd8, 0}, {0, 0xd8, 1}, {32, 0xd8, 0},
        {1, 80, 3}, {16, 79, 0}, {1, 79, 1}, {16, 80, 0}, /* Ctrl-arrows */
        {0, 0x4a, 0}, {2, 0x4a, 0}, /* Home and Shift-Home */
        {4, 80, 0}, {4, 79, 1}, {4, 79, 1}, {4, 80, 0} /* Alt stays in row */
    };
    for (unsigned i = 0; i < sizeof cycle / sizeof cycle[0]; ++i) {
        keypress(cycle[i].mod, cycle[i].code);
        q9a_driver_dispatch(0, Q9D_POLL, 0, 0);
        assert(focus == cycle[i].expected);
        check_frame(defaults[focus == 0 ? 11 : 8]);
        for (unsigned n = 0; n < 4; ++n)
            assert(q9a_driver_dispatch(0, Q9D_READ, 0, n) == -1);
    }
    SEND(0, "A\033\x32");
    SEND(1, "B");
    SEND(0, "\002C");
    assert(shadow[1][1].glyph == 'A' && shadow[1][2].fg == defaults[2]);
    assert(shadow[1][65].glyph == 'B' && shadow[1][65].fg == defaults[15]);
    SEND(0, "\033\x31\002\044");
    assert(shadow[1][2].fg == 0xff0000);
    SEND(0, "\033\x33\001\014");
    assert(shadow[2][2].bg == defaults[1]);
    SEND(0, "\002!!\037\040\037\042X");
    assert(shadow[2][2].glyph == 'X' && shadow[2][2].fg == defaults[1]);
    assert(shadow[2][2].style & WM_UNDERLINE);
    keypress(0, 4);
    keypress(4, 59);
    keypress(0, 5);
    q9a_driver_dispatch(0, Q9D_POLL, 0, 0);
    assert(focus == 1 && q9a_driver_dispatch(0, Q9D_READ, 0, 1) == 'b');
    assert(q9a_driver_dispatch(0, Q9D_READ, 0, 0) == 'a');
    assert(q9a_driver_dispatch(0, Q9D_READ, 0, 1) == -1);
    hot(43);
    assert(focus == 2);
    hot(40);
    check_size(128, 48);
    SEND(1, "hidden");
    assert(shadow[0][0].glyph == ' ');
    hot(40);
    check_size(62, 22);
    assert(shadow[1][66].glyph == 'h');
    hot(11);
    check_size(126, 22);
    hot(25);
    check_size(62, 46);
    hot(7);
    check_size(126, 22);
    hot(37);
    check_size(80, 24);
    assert(cell_width == 12 && cell_height == 32);
    hot(33);
    check_size(40, 24);
    assert(cell_width == 24 && offset_x == 32);
    SEND(2, "\014\002G7Z");
    assert(shadow[22][39].glyph == 'Z');
    hot(10);
    check_size(62, 22);
    SEND(1, "\033\040\002\000\000\120\030\007\000\001");
    check_size(80, 24);
    SEND(1, "\033\160\006");
    check_size(40, 24);
    SEND(1, "\033\160\000");
    check_size(62, 22);
    SEND(0, "\014top");
    SEND(1, "\033\040\000\000\000\020\010\007\000over");
    assert(shadow[1][1].glyph == 'o');
    SEND(1, "\033\044");
    assert(shadow[1][1].glyph == 't');
    hot(10);
    hot(58);
    for (unsigned i = 0; i < 128; i++)
        SEND(0, "test\r\n");
    assert(shadow[21][1].glyph == 't' && shadow[22][1].glyph == ' ');
    assert(shadow[1][65].glyph == 'o');
    for (int i = 1; i < argc; i++)
        procedure(argv[i]);
    for (unsigned y = 0; y < 768; y++)
        for (unsigned x = 1024; x < 1032; x++)
            assert(pixels[y][x] == 0x5a5a5a5a);
    puts("PASS Pi windows: geometry, keyboard routing, palette, controls, overlap, scroll and pitch");
}
