/* A host test of the PIT's channel 0 (runtime/port/sys/pit.c), not part of any build:
   cc -std=gnu11 -Wall -Wextra -I runtime/tests -I runtime/port -I runtime/port/platform runtime/tests/pit_test.c \
      runtime/port/sys/pit.c runtime/port/sys/pic.c -lpthread -o /tmp/pit && /tmp/pit
   The divisor as the control word's access modes write it (0 is 65536), a control word and count
   restarting the channel and a count alone taking effect at the next tick, each tick going to AIL
   with its length and raising IRQ 0, and a tick while the game has IRQ 0 masked held at the PICs. */
#include <stdio.h>
#include "port.h"
#include "plat.h"
#include "sound/audio.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* what pit.c calls besides the PICs: the platform's clock and thread, which the test never starts,
   the keyboard's repeat and AIL */
void port_log(const char *fmt, ...) { (void)fmt; }
void port_fatal(const char *fmt, ...) { printf("FAIL port_fatal %s\n", fmt); fails++; for (;;) ; }
uint64_t plat_counter(void) { return 0; }
uint64_t plat_counter_hz(void) { return 1000000000u; }
void plat_sleep_ns(uint64_t ns) { (void)ns; }
int plat_thread_start(const char *name, int (*fn)(void *), void *arg) { (void)name; (void)fn; (void)arg; return 0; }
void kbd_tick_ms(uint32_t ms) { (void)ms; }
void ail_pit_advance(uint64_t ns) { (void)ns; }

static unsigned ail_ticks, irqs;
static uint64_t ail_clocks;
void ail_pit_tick(uint32_t divisor) { ail_ticks++; ail_clocks += divisor; }
static void irq0(void) { irqs++; }

static void count(unsigned d)
{
    pit_outb(0x43, 0x36);                       /* counter 0, low then high, mode 3 */
    pit_outb(0x40, d & 0xFF);
    pit_outb(0x40, d >> 8 & 0xFF);
}

static void zero(void) { ail_ticks = 0; ail_clocks = 0; irqs = 0; }

int main(void)
{
    pic_handler(0, irq0);
    CHECK(pit_port(0x40) && pit_port(0x43) && !pit_port(0x44) && !pit_port(0x3F));

    /* the BIOS's 65536 until the game writes one */
    CHECK(pit_ch0_divisor() == 65536);
    pit_clocks(65535);
    CHECK(ail_ticks == 0 && irqs == 0);
    pit_clocks(1);
    CHECK(ail_ticks == 1 && ail_clocks == 65536 && irqs == 1);

    /* a control word and a count: the channel starts afresh, the clocks into the old tick lost */
    zero();
    pit_clocks(30000);
    count(4661);                                /* Ultima VIII's 256 Hz: 3906 us * 10000 / 8380 */
    CHECK(pit_ch0_divisor() == 4661);
    pit_clocks(4660);
    CHECK(ail_ticks == 0);
    pit_clocks(4661 * 9 + 1);
    CHECK(ail_ticks == 10 && ail_clocks == 46610 && irqs == 10);

    /* a count alone: the tick under way keeps its length, the next is the new one's */
    zero();
    pit_clocks(4001);                           /* 4001 into a 4661 */
    pit_outb(0x40, 1000 & 0xFF);
    pit_outb(0x40, 1000 >> 8);
    CHECK(pit_ch0_divisor() == 1000);
    pit_clocks(659);
    CHECK(ail_ticks == 0);
    pit_clocks(1 + 1000);
    CHECK(ail_ticks == 2 && ail_clocks == 4661 + 1000);

    /* 0 is 65536; the low byte alone and the high byte alone */
    count(0);
    CHECK(pit_ch0_divisor() == 65536);
    pit_outb(0x43, 0x16);
    pit_outb(0x40, 0x80);
    CHECK(pit_ch0_divisor() == 0x80);
    pit_outb(0x43, 0x26);
    pit_outb(0x40, 0x12);
    CHECK(pit_ch0_divisor() == 0x1200);

    /* a latch command between the two bytes, and channel 2's control word, change nothing */
    pit_outb(0x43, 0x36);
    pit_outb(0x40, 0x34);
    pit_outb(0x43, 0x00);
    pit_outb(0x43, 0xB6);
    pit_outb(0x42, 0x99);
    pit_outb(0x40, 0x12);
    CHECK(pit_ch0_divisor() == 0x1234);

    /* IRQ 0 masked (the kernel changing its lists): AIL still has its ticks, the PIC holds one
       request, run when the game unmasks the line */
    count(100);
    zero();
    pit_clocks(1);                              /* the restart */
    pic_outb(0x21, 0xB9);
    pit_clocks(299);
    CHECK(ail_ticks == 3 && irqs == 0);
    pic_outb(0x21, 0xB8);
    CHECK(irqs == 1);
    pit_clocks(100);
    CHECK(ail_ticks == 4 && irqs == 2);

    printf("%d of %d checks passed\n", checks - fails, checks);
    return fails != 0;
}
