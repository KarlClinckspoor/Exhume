/* bioskbd.c: the PC BIOS's keyboard, for a program that reads its keys through the BIOS (int 16h,
   or Borland's bioskey, getch and kbhit) instead of hooking int 9 itself as UW1 and UW2 do (their
   kbd_byte is their own). The project's kbd_byte passes each scan code byte to bios_kbd_byte, on the
   platform's thread, as the keyboard interrupted the CPU, and its kbd_tick_ms to bios_kbd_tick_ms.

   int 9's work, as the IBM AT BIOS did it with an enhanced (101-key) keyboard: the shift flags
   (0040:0017, the locks toggled once a press), and for each key pressed its word, scan code high
   and character low, from the table of its shift state, into the 16-word ring buffer (0040:001E,
   which holds 15; a key that finds it full is dropped, as the BIOS beeped and dropped it). The
   enhanced keyboard's grey keys (an E0 prefix) store E0h as their character, and its new keys
   (F11, F12, Alt with the grey keys) scan codes above 84h: int 16h's functions 10h and 11h give
   them as stored, functions 0 and 1 give the grey keys with character 0 and leave out the new
   ones, as the BIOS did. Alt with the keypad's digits (a character by its code), Ctrl-Break,
   Pause and SysRq are not kept.

   The keyboard repeats a held key: bios_kbd_tick_ms, from the PIT thread, sends its make code
   again after 500 ms and then 10.9 times a second, the BIOS's default typematic rate.

   int 16h (bios_int16; sys/borland.c's geninterrupt): 00h and 10h wait for a key and take it, 01h
   and 11h say whether one is waiting (ZF clear) and which, without taking it, 02h the shift flags,
   12h with the extended flags in AH, 05h stores CX as a key (AL 1 when the buffer is full); ZF is
   bit 6 of the flags word it is given.
   Borland's bioskey(cmd) is int 16h with AH = cmd (1 and 11h: 0 when no key waits); kbhit and
   getch are DOS's console input (int 21h 0Bh and 07h), which read the BIOS: getch gives an
   extended key as 0 and then its scan code. runtime/tests/bioskbd_test.c checks it. */
#include <stdatomic.h>
#include "port.h"
#include "plat.h"

#define RSHIFT 0x01
#define LSHIFT 0x02
#define CTRL   0x04
#define ALT    0x08
#define SCROLL 0x10
#define NUM    0x20
#define CAPS   0x40
#define INSERT 0x80

static atomic_flag lock = ATOMIC_FLAG_INIT;
static uint16_t buf[16];
static unsigned head, tail;             /* the next to take, the next free */
static uint8_t flags, flags2;           /* 0040:0017 and 0040:0018 (the keys held) */
static uint8_t e0;                      /* the last byte was E0h */
static uint8_t lctrl, rctrl, lalt, ralt;
static uint8_t held, held_e0;           /* the key that repeats */
static uint32_t held_ms;
static int pending = -1;                /* getch's scan code of an extended key */

static void take_lock(void) { while (atomic_flag_test_and_set(&lock)) ; }
static void give_lock(void) { atomic_flag_clear(&lock); }

/* each key's words: plain, shifted, with Ctrl, with Alt; 0 for none. The character F0h marks a key
   with Alt that only the enhanced functions give, with character 0, as the BIOS stores it. */
static const uint16_t keys[0x59][4] = {
    [0x01] = {0x011B, 0x011B, 0x011B, 0x01F0},
    [0x02] = {0x0231, 0x0221, 0, 0x7800}, [0x03] = {0x0332, 0x0340, 0x0300, 0x7900},
    [0x04] = {0x0433, 0x0423, 0, 0x7A00}, [0x05] = {0x0534, 0x0524, 0, 0x7B00},
    [0x06] = {0x0635, 0x0625, 0, 0x7C00}, [0x07] = {0x0736, 0x075E, 0x071E, 0x7D00},
    [0x08] = {0x0837, 0x0826, 0, 0x7E00}, [0x09] = {0x0938, 0x092A, 0, 0x7F00},
    [0x0A] = {0x0A39, 0x0A28, 0, 0x8000}, [0x0B] = {0x0B30, 0x0B29, 0, 0x8100},
    [0x0C] = {0x0C2D, 0x0C5F, 0x0C1F, 0x8200}, [0x0D] = {0x0D3D, 0x0D2B, 0, 0x8300},
    [0x0E] = {0x0E08, 0x0E08, 0x0E7F, 0x0EF0}, [0x0F] = {0x0F09, 0x0F00, 0x9400, 0xA500},
    [0x10] = {0x1071, 0x1051, 0x1011, 0x1000}, [0x11] = {0x1177, 0x1157, 0x1117, 0x1100},
    [0x12] = {0x1265, 0x1245, 0x1205, 0x1200}, [0x13] = {0x1372, 0x1352, 0x1312, 0x1300},
    [0x14] = {0x1474, 0x1454, 0x1414, 0x1400}, [0x15] = {0x1579, 0x1559, 0x1519, 0x1500},
    [0x16] = {0x1675, 0x1655, 0x1615, 0x1600}, [0x17] = {0x1769, 0x1749, 0x1709, 0x1700},
    [0x18] = {0x186F, 0x184F, 0x180F, 0x1800}, [0x19] = {0x1970, 0x1950, 0x1910, 0x1900},
    [0x1A] = {0x1A5B, 0x1A7B, 0x1A1B, 0x1AF0}, [0x1B] = {0x1B5D, 0x1B7D, 0x1B1D, 0x1BF0},
    [0x1C] = {0x1C0D, 0x1C0D, 0x1C0A, 0x1CF0},
    [0x1E] = {0x1E61, 0x1E41, 0x1E01, 0x1E00}, [0x1F] = {0x1F73, 0x1F53, 0x1F13, 0x1F00},
    [0x20] = {0x2064, 0x2044, 0x2004, 0x2000}, [0x21] = {0x2166, 0x2146, 0x2106, 0x2100},
    [0x22] = {0x2267, 0x2247, 0x2207, 0x2200}, [0x23] = {0x2368, 0x2348, 0x2308, 0x2300},
    [0x24] = {0x246A, 0x244A, 0x240A, 0x2400}, [0x25] = {0x256B, 0x254B, 0x250B, 0x2500},
    [0x26] = {0x266C, 0x264C, 0x260C, 0x2600}, [0x27] = {0x273B, 0x273A, 0, 0x27F0},
    [0x28] = {0x2827, 0x2822, 0, 0x28F0}, [0x29] = {0x2960, 0x297E, 0, 0x29F0},
    [0x2B] = {0x2B5C, 0x2B7C, 0x2B1C, 0x2BF0},
    [0x2C] = {0x2C7A, 0x2C5A, 0x2C1A, 0x2C00}, [0x2D] = {0x2D78, 0x2D58, 0x2D18, 0x2D00},
    [0x2E] = {0x2E63, 0x2E43, 0x2E03, 0x2E00}, [0x2F] = {0x2F76, 0x2F56, 0x2F16, 0x2F00},
    [0x30] = {0x3062, 0x3042, 0x3002, 0x3000}, [0x31] = {0x316E, 0x314E, 0x310E, 0x3100},
    [0x32] = {0x326D, 0x324D, 0x320D, 0x3200}, [0x33] = {0x332C, 0x333C, 0, 0x33F0},
    [0x34] = {0x342E, 0x343E, 0, 0x34F0}, [0x35] = {0x352F, 0x353F, 0, 0x35F0},
    [0x37] = {0x372A, 0x372A, 0x9600, 0x37F0}, [0x39] = {0x3920, 0x3920, 0x3920, 0x3920},
    [0x3B] = {0x3B00, 0x5400, 0x5E00, 0x6800}, [0x3C] = {0x3C00, 0x5500, 0x5F00, 0x6900},
    [0x3D] = {0x3D00, 0x5600, 0x6000, 0x6A00}, [0x3E] = {0x3E00, 0x5700, 0x6100, 0x6B00},
    [0x3F] = {0x3F00, 0x5800, 0x6200, 0x6C00}, [0x40] = {0x4000, 0x5900, 0x6300, 0x6D00},
    [0x41] = {0x4100, 0x5A00, 0x6400, 0x6E00}, [0x42] = {0x4200, 0x5B00, 0x6500, 0x6F00},
    [0x43] = {0x4300, 0x5C00, 0x6600, 0x7000}, [0x44] = {0x4400, 0x5D00, 0x6700, 0x7100},
    [0x47] = {0x4700, 0x4737, 0x7700, 0}, [0x48] = {0x4800, 0x4838, 0x8D00, 0},
    [0x49] = {0x4900, 0x4939, 0x8400, 0}, [0x4A] = {0x4A2D, 0x4A2D, 0x8E00, 0x4AF0},
    [0x4B] = {0x4B00, 0x4B34, 0x7300, 0}, [0x4C] = {0, 0x4C35, 0x8F00, 0},
    [0x4D] = {0x4D00, 0x4D36, 0x7400, 0}, [0x4E] = {0x4E2B, 0x4E2B, 0x9000, 0x4EF0},
    [0x4F] = {0x4F00, 0x4F31, 0x7500, 0}, [0x50] = {0x5000, 0x5032, 0x9100, 0},
    [0x51] = {0x5100, 0x5133, 0x7600, 0}, [0x52] = {0x5200, 0x5230, 0x9200, 0},
    [0x53] = {0x5300, 0x532E, 0x9300, 0},
    [0x57] = {0x8500, 0x8700, 0x8900, 0x8B00}, [0x58] = {0x8600, 0x8800, 0x8A00, 0x8C00},
};

/* the grey keys (after E0h) */
static uint16_t grey(uint8_t sc, int col)
{
    static const struct { uint8_t sc; uint16_t w[4]; } g[] = {
        {0x1C, {0xE00D, 0xE00D, 0xE00A, 0xA600}}, {0x35, {0xE02F, 0xE02F, 0x9500, 0xA400}},
        {0x47, {0x47E0, 0x47E0, 0x77E0, 0x9700}}, {0x48, {0x48E0, 0x48E0, 0x8DE0, 0x9800}},
        {0x49, {0x49E0, 0x49E0, 0x84E0, 0x9900}}, {0x4B, {0x4BE0, 0x4BE0, 0x73E0, 0x9B00}},
        {0x4D, {0x4DE0, 0x4DE0, 0x74E0, 0x9D00}}, {0x4F, {0x4FE0, 0x4FE0, 0x75E0, 0x9F00}},
        {0x50, {0x50E0, 0x50E0, 0x91E0, 0xA000}}, {0x51, {0x51E0, 0x51E0, 0x76E0, 0xA100}},
        {0x52, {0x52E0, 0x52E0, 0x92E0, 0xA200}}, {0x53, {0x53E0, 0x53E0, 0x93E0, 0xA300}},
    };
    unsigned i;
    for (i = 0; i < sizeof g / sizeof g[0]; i++)
        if (g[i].sc == sc) return g[i].w[col];
    return 0;
}

static void store(uint16_t w)
{
    unsigned next = (tail + 1) & 15;
    if (next == head) return;           /* full */
    buf[tail] = w;
    tail = next;
}

/* int 9's work for one byte */
static void int9(uint8_t b)
{
    uint8_t sc = b & 0x7F, up = b & 0x80;
    int ext = e0, col, shifted;
    uint16_t w;
    e0 = 0;
    if (b == 0xE0) { e0 = 1; return; }
    if (b == 0xE1) return;              /* Pause: not kept */
    switch (sc) {
    case 0x2A:
        if (!ext) { if (up) flags &= ~LSHIFT; else flags |= LSHIFT; }    /* E0 2A: the grey keys' fake shift */
        return;
    case 0x36:
        if (!ext) { if (up) flags &= ~RSHIFT; else flags |= RSHIFT; }
        return;
    case 0x1D:
        if (ext) rctrl = !up; else lctrl = !up;
        if (lctrl || rctrl) flags |= CTRL; else flags &= ~CTRL;
        return;
    case 0x38:
        if (ext) ralt = !up; else lalt = !up;
        if (lalt || ralt) flags |= ALT; else flags &= ~ALT;
        return;
    case 0x3A: case 0x45: case 0x46: {
        uint8_t bit = sc == 0x3A ? CAPS : sc == 0x45 ? NUM : SCROLL;
        if (up) flags2 &= ~bit;
        else if (!(flags2 & bit)) { flags2 |= bit; flags ^= bit; }   /* once a press */
        return;
    }
    default:
        break;
    }
    if (sc == 0x52 && up) flags2 &= ~INSERT;
    if (up) return;
    /* Ins as Insert, not the keypad's 0: once a press */
    if (sc == 0x52 && !(flags & (ALT | CTRL)) && (ext || !(flags & NUM) == !(flags & (LSHIFT | RSHIFT)))
        && !(flags2 & INSERT)) {
        flags2 |= INSERT;
        flags ^= INSERT;
    }
    col = flags & ALT ? 3 : flags & CTRL ? 2 : flags & (LSHIFT | RSHIFT) ? 1 : 0;
    if (ext) w = grey(sc, col);
    else if (sc < 0x59) {
        if (col <= 1 && sc >= 0x47 && sc <= 0x53 && sc != 0x4A && sc != 0x4E) {
            shifted = (col == 1) != !!(flags & NUM);        /* Num Lock swaps the keypad's two */
            w = keys[sc][shifted];
        } else if (col <= 1 && (flags & CAPS) && keys[sc][0] && (keys[sc][0] & 0xFF) >= 'a' && (keys[sc][0] & 0xFF) <= 'z')
            w = keys[sc][!col];                             /* Caps Lock swaps the letters' two */
        else
            w = keys[sc][col];
    } else
        w = 0;
    if (w) store(w);
}

void bios_kbd_byte(uint8_t b)
{
    take_lock();
    if (b != 0xE0 && b != 0xE1) {
        if (!(b & 0x80)) {
            if (held != b || held_e0 != e0) held_ms = 0;
            held = b;
            held_e0 = e0;
        } else if ((b & 0x7F) == held && held_e0 == e0)
            held = 0;
    }
    int9(b);
    give_lock();
}

void bios_kbd_tick_ms(uint32_t ms)
{
    uint32_t before;
    take_lock();
    if (held && !e0) {                  /* never between a grey key's two bytes */
        before = held_ms;
        held_ms += ms;
        /* 500 ms, then every 92 ms (10.9 a second) */
        if (held_ms >= 500 && (before < 500 || (held_ms - 500) / 92 != (before - 500) / 92)) {
            if (held_e0) int9(0xE0);
            int9(held);
        }
    }
    give_lock();
}

/* a word as functions 0 and 1 give it: the grey keys with character 0, or -1 for a key they
   leave out */
static int plain(uint16_t w)
{
    if ((w & 0xFF) == 0xF0 && w >> 8) return -1;
    if ((w & 0xFF) == 0xE0 && w >> 8) return w & 0xFF00;
    if (w >> 8 == 0xE0) return (w & 0xFF) == 0x2F ? 0x352F : 0x1C00 | (w & 0xFF);   /* grey / and Enter */
    if (w >> 8 > 0x84) return -1;
    return w;
}

/* a word as functions 10h and 11h give it */
static int enhanced(uint16_t w)
{
    return (w & 0xFF) == 0xF0 && w >> 8 ? w & 0xFF00 : w;
}

/* the next key the function would give, taking it if take; -1 for none. Functions 0 and 1 drop
   the keys they leave out. */
static int next_key(int extended, int take)
{
    int w = -1;
    take_lock();
    while (head != tail) {
        w = extended ? enhanced(buf[head]) : plain(buf[head]);
        if (w >= 0) {
            if (take) head = (head + 1) & 15;
            break;
        }
        head = (head + 1) & 15;
    }
    give_lock();
    return w;
}

static uint16_t wait_key(int extended)
{
    int w;
    while ((w = next_key(extended, 1)) < 0) plat_sleep_ns(1000000);
    return (uint16_t)w;
}

int bios_int16(uint16_t *ax, uint16_t cx, uint16_t *fl)
{
    int w;
    switch (*ax >> 8) {
    case 0x00: case 0x10:
        *ax = wait_key(*ax >> 8 == 0x10);
        return 1;
    case 0x01: case 0x11:
        w = next_key(*ax >> 8 == 0x11, 0);
        if (w < 0) *fl |= 0x40;
        else { *fl &= ~0x40; *ax = (uint16_t)w; }
        return 1;
    case 0x02:
        *ax = (*ax & 0xFF00) | flags;
        return 1;
    case 0x12:
        take_lock();
        /* AH: right Alt, right Ctrl, left Alt, left Ctrl, then the locks and SysRq held */
        *ax = (uint16_t)((ralt << 3 | rctrl << 2 | lalt << 1 | lctrl | (flags2 & (CAPS | NUM | SCROLL))) << 8 | flags);
        give_lock();
        return 1;
    case 0x05: {
        unsigned n;
        take_lock();
        n = (tail + 1) & 15;
        if (n == head) *ax = (*ax & 0xFF00) | 1;
        else { store(cx); *ax &= 0xFF00; }
        give_lock();
        return 1;
    }
    default:
        port_log("int 16h function %02Xh not emulated\n", *ax >> 8);
        return 0;
    }
}

int bioskey(int cmd)
{
    uint16_t ax = (uint16_t)(cmd << 8), fl = 0;
    bios_int16(&ax, 0, &fl);
    if ((cmd == 1 || cmd == 0x11) && (fl & 0x40)) return 0;
    if (cmd == 2) return ax & 0xFF;
    return ax;
}

int kbhit(void)
{
    return pending >= 0 || next_key(0, 0) >= 0;
}

int getch(void)
{
    int w;
    if (pending >= 0) {
        w = pending;
        pending = -1;
        return w;
    }
    w = wait_key(0);
    if ((w & 0xFF) == 0) pending = w >> 8;
    return w & 0xFF;
}
