/* A host test of mode 13h and text mode on the VGA (runtime/port/gfx/vga.c, vgabios.c), not part of any build:
   cc -std=gnu11 -Wall -Wextra -I runtime/tests -I runtime/port -I runtime/port/platform \
      runtime/tests/vga_test.c runtime/port/gfx/vga.c runtime/port/gfx/vgabios.c runtime/port/gfx/font8x8.c -o /tmp/vga && /tmp/vga
   In chained mode a byte written at A000:off is read back there and is the scan-out's pixel off
   (row off / 320, column off % 320), and the display start moves the picture by 4 pixels a
   unit; with a linear window (vga_linear_window) the same holds of the window's memory, which
   the game may also write directly. In text mode, which int 10h sets once the game has given a
   text window, the characters and colours are the window's, the fonts are in plane 2 where mode 13h
   finds them after a mode set that keeps the memory, and A000h reads FF. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int16_t rp_request;
void port_log(const char *fmt, ...) { (void)fmt; }
void port_fatal(const char *fmt, ...) { (void)fmt; exit(1); }
void pm_add(const char *name, void *base, size_t size, unsigned seg) { (void)name; (void)base; (void)size; (void)seg; }
unsigned port_fp_seg(const volatile void *p) { (void)p; return 0xC000; }
static const uint8_t *font_at;
unsigned port_fp_off(const volatile void *p) { font_at = (const uint8_t *)p; return 0x10; }
uint64_t plat_counter(void) { return 0; }
uint64_t plat_counter_hz(void) { return 1000; }

static uint8_t pix[640 * 480], pal[768];

static uint8_t value(unsigned off) { return (uint8_t)(off * 7 + (off >> 8)); }

/* how many of the 64000 pixels are not value(off + shift) */
static int differ(unsigned shift)
{
    int w, h, n = 0;
    unsigned off;
    vga_scanout_now(pix, &w, &h, pal);
    if (w != 320 || h != 200) return -1;
    for (off = 0; off < 64000; off++)
        if (pix[off] != value(off + shift)) n++;
    return n;
}

static uint16_t ax, bx, cx, dx, es, bp;
static int int10(unsigned a, unsigned b, unsigned c, unsigned d)
{
    ax = (uint16_t)a; bx = (uint16_t)b; cx = (uint16_t)c; dx = (uint16_t)d;
    return bios_int10(&ax, &bx, &cx, &dx, &es, &bp);
}

static void text(void)
{
    static uint8_t screen[0x10000], win[0x8000], dac[768];
    static uint8_t mine[VGABIOS_FONTS];
    unsigned i, bad;
    int w, h, x, y;
    const uint8_t *g;

    CHECK(int10(0x1130, 0x0300, 0, 0x1200) && es == 0xC000 && bp == 0x10 && cx == 8 && dx == 0x1218);
    g = font_at;
    CHECK(g['A' * 8] != 0 && g[' ' * 8] == 0);
    CHECK(int10(0x1130, 0x0200, 0, 0) && cx == 14 && font_at == g + 2048);
    CHECK(!int10(0x0003, 0, 0, 0));         /* no text window: the project sets the modes */
    vga_set_mode(3);
    vga_scanout_now(pix, &w, &h, pal);
    CHECK(w == 320 && pix[0] == 0);

    vga_linear_window(screen);
    vga_text_window(win);
    CHECK(int10(0x0013, 0, 0, 0) && screen[100] == 0);
    for (i = 0; i < 0x10000; i++) screen[i] = value(i);
    CHECK(int10(0x0083, 0, 0, 0) && vga_text_rows() == 25);     /* the memory kept */
    CHECK(int10(0x0F00, 0, 0, 0) && ax == 0x5003);
    for (bad = 0, i = 0; i < 0x10000; i++) bad += screen[i] != 0xFF;
    CHECK(bad == 0);
    for (bad = 0, i = 0; i < 0x8000; i += 4) bad += win[i] != value(i) || win[i + 1] != value(i + 1);
    CHECK(bad == 0);
    vga_get_dac(dac);
    CHECK(dac[0x14 * 3] == 0x2A && dac[0x14 * 3 + 1] == 0x15 && dac[0x14 * 3 + 2] == 0 && dac[63 * 3] == 63);

    CHECK(int10(0x1112, 0, 0, 0) && vga_text_rows() == 50);
    for (i = 0; i < 0x8000; i += 2) { win[i] = ' '; win[i + 1] = 0x1E; }
    win[(3 * 80 + 5) * 2] = 'A';
    CHECK(int10(0x0200, 0, 0, 0x0407) && int10(0x0300, 0, 0, 0) && dx == 0x0407);
    vga_text_pointer(81, 0xFFFF, 0x7700);
    vga_scanout_now(pix, &w, &h, pal);
    CHECK(w == 640 && h == 400);
    for (bad = 0, y = 0; y < 400; y++)
        for (x = 0; x < 640; x++) {
            int cell = y / 8 * 80 + x / 8, on = cell == 3 * 80 + 5 && (g['A' * 8 + y % 8] & 0x80 >> x % 8);
            uint8_t want = on ? 0x3E : 1;
            if (cell == 4 * 80 + 7 && y % 8 >= 6) want = 0x3E;      /* the cursor */
            if (cell == 81) want = 0x14;                            /* the pointer: 1Eh to 69h */
            bad += pix[y * 640 + x] != want;
        }
    CHECK(bad == 0);
    vga_text_pointer(-1, 0, 0);

    CHECK(int10(0x0093, 0, 0, 0) && vga_text_rows() == 0);
    CHECK(screen[(3 * 80 + 4) * 2] == ' ' && screen[1] == 0x1E && screen[3] == value(3));
    CHECK(screen['A' * 32 + 2] == g['A' * 8] && screen['A' * 32 + 6] == g['A' * 8 + 4]);
    CHECK(int10(0x0003, 0, 0, 0) && win[0] == ' ' && win[1] == 7);
    memset(mine, 0x5A, sizeof mine);
    vgabios_set_fonts(mine);
    CHECK(g[0] == 0x5A);
    CHECK(int10(0x0013, 0, 0, 0) && screen[0] == 0 && screen['A' * 32 + 2] == 0);
    vga_linear_window(0);
    vga_text_window(0);
}

int main(void)
{
    static uint8_t window[0x10000];
    unsigned off;
    int bad;
    vga_set_mode(0x13);
    for (off = 0; off < 0x10000; off++) vga_write((uint16_t)off, value(off));
    for (bad = 0, off = 0; off < 0x10000; off++) bad += vga_read((uint16_t)off) != value(off);
    CHECK(bad == 0);
    CHECK(differ(0) == 0);
    vga_outw(0x3D4, 0x0C | (0 << 8));       /* display start 10 (40 pixels in) */
    vga_outw(0x3D4, 0x0D | (10 << 8));
    CHECK(differ(40) == 0);
    vga_outw(0x3D4, 0x0D | (0 << 8));

    vga_linear_window(window);
    for (off = 0; off < 0x10000; off++) window[off] = value(off + 1);
    CHECK(differ(1) == 0);
    vga_write(5, 0xEE);
    CHECK(window[5] == 0xEE && vga_read(5) == 0xEE);
    vga_linear_window(0);
    CHECK(differ(0) == 0);

    text();
    printf("vga: %d of %d checks pass\n", checks - fails, checks);
    return fails != 0;
}
