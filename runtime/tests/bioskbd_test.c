/* A host test of the BIOS's keyboard (runtime/port/sys/bioskbd.c), not part of any build:
   cc -std=gnu11 -Wall -Wextra -I runtime/tests -I runtime/port -I runtime/port/platform \
      runtime/tests/bioskbd_test.c runtime/port/sys/bioskbd.c -o /tmp/bioskbd && /tmp/bioskbd
   The words each shift state gives, the locks, the grey keys and the enhanced keyboard's new keys
   as functions 0 and 10h give them, the shift flags, the full buffer, the typematic repeat, and
   bioskey, kbhit and getch on top. */
#include <stdio.h>
#include "port.h"
#include "plat.h"
#include <bios.h>
#include <conio.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

void port_log(const char *fmt, ...) { (void)fmt; }
void plat_sleep_ns(uint64_t ns) { (void)ns; printf("FAIL a read waited with no key\n"); fails++; }

static void press(uint8_t sc) { bios_kbd_byte(sc); bios_kbd_byte(sc | 0x80); }
static void down(uint8_t sc) { bios_kbd_byte(sc); }
static void up(uint8_t sc) { bios_kbd_byte(sc | 0x80); }
static void grey(uint8_t sc) { bios_kbd_byte(0xE0); bios_kbd_byte(sc); bios_kbd_byte(0xE0); bios_kbd_byte(sc | 0x80); }

/* int 16h function ah: AX, or -1 for ZF set */
static int int16(unsigned ah)
{
    uint16_t ax = (uint16_t)(ah << 8), fl = 0;
    CHECK(bios_int16(&ax, 0, &fl));
    return fl & 0x40 ? -1 : ax;
}

static int empty(void) { return int16(0x11) == -1; }

int main(void)
{
    int i;

    /* a letter in each shift state, and Caps Lock */
    press(0x1E);
    CHECK(int16(0x01) == 0x1E61);
    CHECK(int16(0x00) == 0x1E61);
    CHECK(empty());
    down(0x2A); press(0x1E); up(0x2A);
    CHECK(int16(0x00) == 0x1E41);
    down(0x1D); press(0x1E); up(0x1D);
    CHECK(int16(0x00) == 0x1E01);
    down(0x38); press(0x1E); up(0x38);
    CHECK(int16(0x00) == 0x1E00);
    press(0x3A);                                /* Caps Lock on */
    press(0x1E); press(0x02);
    CHECK(int16(0x00) == 0x1E41);
    CHECK(int16(0x00) == 0x0231);               /* not the digits */
    down(0x36); press(0x1E); up(0x36);
    CHECK(int16(0x00) == 0x1E61);
    /* a held Caps Lock repeats its make code: one toggle a press */
    down(0x3A); down(0x3A); up(0x3A);         /* two makes: two toggles would leave it on */
    press(0x1E);
    CHECK(int16(0x00) == 0x1E61);
    CHECK(empty());

    /* the shift flags */
    down(0x2A); down(0x1D);
    CHECK((int16(0x02) & 0xFF) == 0x06);
    CHECK(bioskey(2) == 0x06);
    up(0x2A); up(0x1D);
    CHECK((int16(0x02) & 0xFF) == 0x00);
    bios_kbd_byte(0xE0); down(0x1D);            /* right Ctrl: AH of function 12h */
    CHECK((int16(0x12) & 0x04FF) == 0x0404);
    bios_kbd_byte(0xE0); up(0x1D);

    /* the grey keys: E0h with 10h, 0 with 0; the grey Enter and / keep their scan codes for 0 */
    grey(0x48);
    CHECK(int16(0x11) == 0x48E0);
    CHECK(int16(0x01) == 0x4800);
    CHECK(int16(0x00) == 0x4800);
    grey(0x1C);
    CHECK(int16(0x10) == 0xE00D);
    grey(0x1C);
    CHECK(int16(0x00) == 0x1C0D);
    grey(0x35);
    CHECK(int16(0x00) == 0x352F);
    /* a grey key's fake shift changes nothing */
    bios_kbd_byte(0xE0); bios_kbd_byte(0x2A); grey(0x4B); bios_kbd_byte(0xE0); bios_kbd_byte(0xAA);
    CHECK(int16(0x10) == 0x4BE0);

    /* the new keys: 10h only; functions 0 and 1 drop them */
    press(0x57);
    CHECK(int16(0x10) == 0x8500);
    press(0x57); press(0x1E);
    CHECK(int16(0x01) == 0x1E61);
    CHECK(int16(0x00) == 0x1E61);
    CHECK(empty());

    /* the keypad and Num Lock */
    press(0x48);
    CHECK(int16(0x00) == 0x4800);
    press(0x45);
    press(0x48);
    CHECK(int16(0x00) == 0x4838);
    down(0x2A); press(0x48); up(0x2A);
    CHECK(int16(0x00) == 0x4800);
    press(0x45);

    /* Insert toggles once a press, held or not */
    down(0x52); down(0x52); up(0x52);
    CHECK((int16(0x02) & 0x80) == 0x80);
    for (i = 0; i < 2; i++) CHECK(int16(0x00) == 0x5200);
    press(0x52);
    CHECK((int16(0x02) & 0x80) == 0);
    int16(0x00);

    /* the buffer holds 15 */
    for (i = 0; i < 20; i++) press(0x02);
    for (i = 0; i < 15; i++) CHECK(int16(0x00) == 0x0231);
    CHECK(empty());

    /* function 05h: store a word */
    {
        uint16_t ax = 0x0500, fl = 0;
        CHECK(bios_int16(&ax, 0x1234, &fl) && (ax & 0xFF) == 0);
        CHECK(int16(0x10) == 0x1234);
    }

    /* the typematic repeat: 500 ms, then every 92 */
    down(0x1E);
    CHECK(int16(0x00) == 0x1E61);
    bios_kbd_tick_ms(499);
    CHECK(empty());
    bios_kbd_tick_ms(1);
    CHECK(int16(0x00) == 0x1E61);
    bios_kbd_tick_ms(91);
    CHECK(empty());
    bios_kbd_tick_ms(1);
    CHECK(int16(0x00) == 0x1E61);
    up(0x1E);
    bios_kbd_tick_ms(1000);
    CHECK(empty());
    bios_kbd_byte(0xE0); down(0x48);            /* a grey key repeats as itself */
    bios_kbd_tick_ms(500);
    CHECK(int16(0x10) == 0x48E0);
    CHECK(int16(0x10) == 0x48E0);
    bios_kbd_byte(0xE0); up(0x48);
    bios_kbd_tick_ms(1000);
    CHECK(empty());

    /* Alt with Esc, Enter, Backspace, punctuation and the keypad's signs: 10h and 11h only */
    {
        static const uint8_t alt[] = {0x01, 0x0E, 0x1A, 0x1B, 0x1C, 0x27, 0x28, 0x29, 0x2B, 0x33, 0x34, 0x35, 0x37, 0x4A, 0x4E};
        for (i = 0; i < (int)sizeof alt; i++) {
            down(0x38); press(alt[i]); up(0x38);
            CHECK(int16(0x11) == alt[i] << 8);
            CHECK(int16(0x01) == -1);           /* dropped */
            CHECK(empty());
        }
    }

    /* no repeat between a grey key's two bytes: the held letter repeats after them */
    down(0x1E);
    CHECK(int16(0x00) == 0x1E61);
    bios_kbd_byte(0xE0);
    bios_kbd_tick_ms(500);
    CHECK(empty());
    down(0x48);
    CHECK(int16(0x10) == 0x48E0);
    CHECK(empty());
    bios_kbd_byte(0xE0);
    bios_kbd_tick_ms(1000);
    up(0x48);
    bios_kbd_tick_ms(1000);
    CHECK(empty());                             /* and the grey key was let go */
    up(0x1E);

    /* Borland's: bioskey, kbhit, getch (an extended key as 0, then its scan code) */
    CHECK(bioskey(1) == 0 && !kbhit());
    press(0x3B);
    CHECK(bioskey(1) == 0x3B00 && kbhit());
    CHECK(getch() == 0 && kbhit());
    CHECK(getch() == 0x3B && !kbhit());
    press(0x1C);
    CHECK(getch() == 0x0D);
    press(0x1E);
    CHECK(bioskey(0) == 0x1E61);

    printf("%d of %d checks passed\n", checks - fails, checks);
    return fails != 0;
}
