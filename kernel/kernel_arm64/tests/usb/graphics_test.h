/* Included after the host substitutions for the window and display commands. */
#include <stdlib.h>
#define q9a_program graphics_demo
#include "../../programs/wgfx.c"
#undef q9a_program

static void graphics_test(void)
{
    assert(!graphics_demo(""));
    const char *preview = getenv("Q9A_GRAPHICS_PREVIEW");
    if (preview) {
        FILE *file = fopen(preview, "wb");
        assert(file);
        fprintf(file, "P6\n1024 768\n255\n");
        for (unsigned y = 0; y < 768; ++y)
            for (unsigned x = 0; x < 1024; ++x) {
                uint32_t c = pixels[y][x];
                fputc(c >> 16, file);
                fputc(c >> 8, file);
                fputc(c, file);
            }
        assert(!fclose(file));
    }
    assert(!windows[0].reverse && !windows[0].style && windows[0].visible);
    assert(layout == GRID && focus == 0 && !surfaces[0].mode && !surfaces[3].mode);
    assert(surfaces[1].mode == 1 && surfaces[2].mode == 2);
    /* 496x352 content, 469x352 image centered between black bars. */
    assert(!pixels[16][520] && pixels[16][533] == 0x27215a);
    assert(pixels[576][256] == 0x0b1129);
    assert(pixels[100][600] && pixels[560][120]);
    assert(!surfaces[1].remaining && !surfaces[2].remaining);
    hot(59);
    keypress(0, 58);
    q9a_driver_dispatch(0, Q9D_POLL, 0, 0);
    for (const char *p = "\033[11~"; *p; ++p)
        assert(q9a_driver_dispatch(0, Q9D_READ, 0, 1) == *p);
    hot(40);
    assert(layout == FULL && pixels[0][0] == 0x27215a);
    hot(40);
    assert(pixels[16][533] == 0x27215a);
    SEND(1, "\033\162\001\144\145\146\033\163\001");
    hot(58);
    assert(pixels[16][533] == 0x27215a); /* unpresented palette and pixels */
    SEND(1, "\033\172");
    assert(pixels[16][533] == 0x646566 && pixels[367][1001] == 0x646566);
    SEND(1, "\033\164\000\000\000\022\033\172");
    assert(pixels[16][533] == surfaces[1].palette[2] && pixels[16][535] == 0x646566);
    SEND(1, "\033\171\000\000\000\000\003\001\000");
    SEND(2, "\033\163\377\033\172");
    SEND(1, "\033\015\033\172");
    assert(!surfaces[1].remaining && surfaces[1].front[1] == 11 && surfaces[1].front[2] == 13);
    assert(surfaces[2].front[0] == 255);
    /* Clip a raw block across the lower right corner, then reject invalid dimensions. */
    SEND(1, "\033\171\001\077\307\000\002\002\007\010\011\012\033\172");
    assert(surfaces[1].front[63999] == 7 && surfaces[1].front[0] == 0);
    SEND(1, "\033\171\000\000\000\001\101\310");
    assert(!surfaces[1].remaining);
    SEND(1, "\033\163\000\033\174\000\000\000\002\033\172");
    assert(surfaces[1].front[63999] == 2);
    SEND(1, "\033\166\000\012\012\000\024\024\003\033\174\000\017\017\004");
    SEND(1, "\033\170\000\000\000\005\005\033\172");
    assert(surfaces[1].front[15 * 320 + 15] == 4 && surfaces[1].front[15 * 320 + 10] == 3);
    assert(surfaces[1].front[5] == 5 && surfaces[1].front[6] == 2);
    /* Move a text window across the graphics. A present must respect z-order. */
    assert(!window_command("/w4 75 3 32 12"));
    SEND(3, "\033\063\000\014Text");
    assert(!pixels[96][640]);
    SEND(1, "\033\163\001\033\172");
    assert(!pixels[96][640]);
    SEND(3, "\033\044");
    assert(pixels[96][640] == 0x646566);
    hot(10);
    hot(59);
    assert(!window_command("/w2 text"));
    SEND(1, "\014Saved");
    assert(!window_command("/w2 g2"));
    SEND(1, "\033\163\017\033\172\033\171\000\000\000\001\100\310");
    assert(surfaces[1].remaining == 64000 && pixels[100][600] == 0xffffff);
    hot(23);
    assert(!surfaces[1].remaining && !surfaces[1].mode && shadow[1][65].glyph == 'S');
    assert(!pixels[100][600]);
    assert(!window_command("/w2 g1"));
    /* Accept the full frame and its trailing Present in one raw write. */
    static uint8_t frame[8+64000+2]={27,0x79,0,0,0,1,64,200};
    for (unsigned i=0;i<64000;i++) frame[8+i]=i;
    frame[64008]=27;
    frame[64009]=0x7a;
    send(1,(const char *)frame,sizeof frame);
    assert(!surfaces[1].remaining && !windows[1].prefix);
    for (unsigned i=0;i<64000;i++) assert(surfaces[1].front[i]==(i&15));
    puts("PASS mixed graphics, palettes, clipping, flood fill, overlap, restore and interrupted transfers");
}
