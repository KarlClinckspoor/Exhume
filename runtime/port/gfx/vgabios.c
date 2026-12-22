/* vgabios.c: the VGA BIOS's int 10h, as a program calls it through geninterrupt or int86
   (sys/borland.c). The mode, the cursor and the fonts work only in a game that has given the VGA a
   text window (gfx/vga.c's vga_text_window); in any other the calls are logged and do nothing, as
   before, since its project sets the modes itself. The functions:

     00h  set the mode; bit 7 of AL keeps the video memory
     01h  the cursor's shape         02h  its position        03h  both, read back
     05h  the display page: 0 is the only one
     0Fh  the mode, the columns
     11h  the fonts: 01h, 02h and 04h load the 8x14, 8x8 and 8x16 characters into a block of plane
          2, and 11h, 12h and 14h also set the rows of the screen for them; 30h gives a font's
          address in ES:BP (in every game: it needs no text mode)

   The fonts are not IBM's. The 8x8 one is font8x8.c's, and the 8x14 and 8x16 ones are it with each
   row doubled. vgabios_set_fonts puts others in their place, for a check against a machine whose
   BIOS has its own: the bytes are characters 0 to 255 of the 8x8, then the 8x14, then the 8x16. */
#include <string.h>
#include "port.h"

extern const unsigned char vga_font8x8[256][8];

#define FONT14 (256 * 8)
#define FONT16 (256 * (8 + 14))

static uint8_t fonts[VGABIOS_FONTS];
static int fonts_made, fonts_mapped;
static uint8_t bios_mode = 3;
static uint16_t cursor_shape = 0x0607;

static void fonts_make(void)
{
    int c, r;
    if (fonts_made) return;
    fonts_made = 1;
    for (c = 0; c < 256; c++) {
        for (r = 0; r < 8; r++) fonts[c * 8 + r] = vga_font8x8[c][r];
        for (r = 0; r < 14; r++) fonts[FONT14 + c * 14 + r] = vga_font8x8[c][(r + 1) / 2];
        for (r = 0; r < 16; r++) fonts[FONT16 + c * 16 + r] = vga_font8x8[c][r / 2];
    }
}

/* The pointers a program already has from function 1130h stay good: the bytes change in place. */
void vgabios_set_fonts(const uint8_t *all)
{
    fonts_made = 1;
    memcpy(fonts, all, sizeof fonts);
}

int vgabios_mode(void) { return bios_mode; }

static int font_rows(int height) { return height == 8 ? 0 : height == 14 ? FONT14 : FONT16; }

void vgabios_set_mode(int al)
{
    fonts_make();
    bios_mode = (uint8_t)(al & 0x7F);
    vga_set_mode(al);
    if (vga_text_rows()) {
        vga_load_font(0, fonts + FONT16, 16);
        cursor_shape = 0x0607;
        vga_text_cursor(0, 13, 14);
    }
}

/* the BIOS keeps the shape in an 8-row cell's lines and fits it to the cell's height */
static void show_cursor(int pos)
{
    int h = vga_text_height(), a = cursor_shape >> 8 & 0x1F, b = cursor_shape & 0x1F;
    if (cursor_shape & 0x2000) { vga_text_cursor(pos, 0x20, 0); return; }
    if (h > 8 && b < 8) { a = a == b ? h - 2 : h - 3; b = h - 2; }
    vga_text_cursor(pos, a, b);
}

int bios_int10(uint16_t *ax, uint16_t *bx, uint16_t *cx, uint16_t *dx, uint16_t *es, uint16_t *bp)
{
    int ah = *ax >> 8, al = *ax & 0xFF, h, pos;

    if (ah == 0x11 && al == 0x30) {
        static const struct { uint16_t off; uint8_t height; } which[8] = {
            {128 * 8, 8}, {FONT16, 16}, {FONT14, 14}, {0, 8}, {128 * 8, 8}, {FONT14, 14}, {FONT16, 16}, {FONT16, 16}
        };
        const uint8_t *p;
        if (!es || !bp) return 0;
        fonts_make();
        if (!fonts_mapped) {
            fonts_mapped = 1;
            pm_add("the video BIOS's fonts", fonts, sizeof fonts, 0xC000);
        }
        p = fonts + which[*bx >> 8 & 7].off;
        *es = (uint16_t)port_fp_seg(p);
        *bp = (uint16_t)port_fp_off(p);
        *cx = which[*bx >> 8 & 7].height;
        h = vga_text_rows();
        *dx = (uint16_t)((*dx & 0xFF00) | ((h ? h : 25) - 1));
        return 1;
    }
    if (!vga_has_text()) return 0;
    switch (ah) {
    case 0x00:
        vgabios_set_mode(al);
        return 1;
    case 0x01:
        cursor_shape = *cx;
        show_cursor(vga_reg_crtc(0x0E) << 8 | vga_reg_crtc(0x0F));
        return 1;
    case 0x02:
        show_cursor((*dx >> 8) * 80 + (*dx & 0xFF));
        return 1;
    case 0x03:
        pos = vga_reg_crtc(0x0E) << 8 | vga_reg_crtc(0x0F);
        *cx = cursor_shape;
        *dx = (uint16_t)(pos / 80 << 8 | pos % 80);
        return 1;
    case 0x05:
        return al == 0;
    case 0x0F:
        *ax = (uint16_t)((bios_mode == 0x13 ? 40 : 80) << 8 | bios_mode);
        *bx &= 0x00FF;
        return 1;
    case 0x11:
        h = (al & 0xF) == 1 ? 14 : (al & 0xF) == 2 ? 8 : (al & 0xF) == 4 ? 16 : 0;
        if (!h || (al & 0xE0) || !vga_text_rows()) return 0;
        fonts_make();
        vga_load_font(*bx & 7, fonts + font_rows(h), h);
        if (al & 0x10) {
            vga_text_set_height(h);
            show_cursor(vga_reg_crtc(0x0E) << 8 | vga_reg_crtc(0x0F));
        }
        return 1;
    default:
        return 0;
    }
}
