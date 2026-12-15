/* pit.c: replaces the PC's programmable interval timer as an AIL 2 game uses it (first written
   for UW2Decomp's port). AIL.ASM reprogrammed channel 0 and ran the timers registered with
   AIL_register_timer from it (UW2: the game clock at 256 Hz, SOUND.C's cllbck_tst, among them),
   and the BIOS kept its 18.2 Hz tick. Here a thread of the port's own measures the host's
   high-resolution counter and gives AIL (sound/ail.c, which keeps API_timer's DDA) the time
   that has passed, so that AIL runs as many PIT ticks as the PIT would have, its timers at
   their own rates, a late wake-up running the missed ticks at once, as queued interrupts did.
   Under replay AIL takes its ticks from the replayed clock instead. The BIOS tick (for clock())
   and the keyboard's typematic repeat are driven from here too.

   A game that programs the PIT itself (Ultima VIII: its kernel sets channel 0 to the period of its
   most frequent real-time process, and runs AIL's timer as one of them) writes the control word
   and channel 0's divisor through ports 43h and 40h (sys/borland.c's outportb); the thread counts
   the PIT's input clocks, 1193182 a second, and at every tick of channel 0 (one divisor of
   clocks; 0 is 65536, as the BIOS leaves it) gives AIL the tick (ail_pit_tick: the hardware's
   clock, in a build whose ailgame.h says the game owns the PIT) and raises IRQ 0 at the PICs
   (sys/pic.c), where the game's handler (pic_handler) counts it. As on the PIT, a control word
   followed by a count starts channel 0 afresh with that count, and a count written alone takes
   effect at the next tick, when the channel reloads it. Channel 0 is counted in every build; a
   game that never sets an IRQ 0 handler sees nothing of it. */
#include <stdatomic.h>
#include "port.h"
#include "plat.h"
#include "sound/audio.h"

static _Atomic uint32_t bios_ticks;

/* Channel 0: the divisor written, a restart the PIT thread has yet to make, and the write in
   progress (the control word's access mode, for low-then-high which byte is next, and whether a
   control word came before the count); the PIT thread's own: the divisor of the tick it counts
   and the input clocks into it */
#define PIT_HZ 1193182u
static _Atomic uint32_t ch0_div = 65536;
static _Atomic int ch0_restart;
static unsigned ch0_access = 3, ch0_high, ch0_low, ch0_armed;
static uint32_t ch0_cur = 65536;
static uint64_t ch0_phase;

int pit_port(unsigned port)
{
    return port >= 0x40 && port <= 0x43;
}

static void ch0_set(unsigned d)
{
    atomic_store(&ch0_div, d ? d : 65536u);
    if (ch0_armed) {
        ch0_armed = 0;
        atomic_store(&ch0_restart, 1);
    }
}

void pit_outb(unsigned port, uint8_t v)
{
    if (port == 0x43) {
        /* counter 0's control word; a latch command (access 0) and channels 1 and 2 change
           nothing that the port keeps */
        if ((v >> 6) == 0 && (v >> 4 & 3)) {
            ch0_access = v >> 4 & 3;
            ch0_high = 0;
            ch0_armed = 1;
        }
        return;
    }
    if (port != 0x40) return;
    switch (ch0_access) {
    case 1: ch0_set(v); break;                      /* low byte only */
    case 2: ch0_set((unsigned)v << 8); break;       /* high byte only */
    default:                                        /* low, then high */
        if (!ch0_high) ch0_low = v;
        else ch0_set(ch0_low | (unsigned)v << 8);
        ch0_high ^= 1;
        break;
    }
}

uint8_t pit_inb(unsigned port)
{
    port_log("in %03Xh: the PIT's count is not kept\n", port);
    return 0;
}

uint32_t pit_ch0_divisor(void)
{
    return atomic_load(&ch0_div);
}

void pit_clocks(uint64_t n)
{
    if (atomic_exchange(&ch0_restart, 0)) {
        ch0_cur = atomic_load(&ch0_div);
        ch0_phase = 0;
    }
    ch0_phase += n;
    while (ch0_phase >= ch0_cur) {
        ch0_phase -= ch0_cur;
        ail_pit_tick(ch0_cur);
        pic_raise(0);
        ch0_cur = atomic_load(&ch0_div);
    }
}
static uint64_t hz, start;
static _Atomic int paused;                  /* the settings screen is open */
static uint64_t pause_t0, pause_total;      /* the main thread's: when it opened, and the time spent open */

uint32_t pit_bios_ticks(void)
{
    return atomic_load(&bios_ticks);
}

static int pit_thread(void *arg)
{
    uint64_t now, last = plat_counter(), prev = last, bios_next, clocks_done = 0, run = 0;
    (void)arg;
    /* 18.2065 Hz: 1193182 / 65536 */
    bios_next = start + hz * 65536 / 1193182;
    for (;;) {
        plat_sleep_ns(500000);
        now = plat_counter();
        if (atomic_load(&paused)) {
            /* the game's clock stands still: no AIL ticks, no BIOS ticks, no key repeat, and the
               BIOS tick's schedule moves on by the time spent paused */
            bios_next += now - prev;
            prev = now;
            last = now;
            continue;
        }
        ail_pit_advance((now - prev) * 1000000000u / hz);
        /* channel 0's input clocks, from the host time run unpaused, without losing the fractions */
        run += now - prev;
        {
            uint64_t clocks = run / hz * PIT_HZ + run % hz * PIT_HZ / hz;
            pit_clocks(clocks - clocks_done);
            clocks_done = clocks;
        }
        prev = now;
        while (now >= bios_next) {
            atomic_fetch_add(&bios_ticks, 1);
            bios_next += hz * 65536 / 1193182;
        }
        kbd_tick_ms((uint32_t)((now - last) * 1000 / hz));
        last = now - (now - last) % (hz / 1000 ? hz / 1000 : 1);
    }
    return 0;
}

void pit_start(void)
{
    hz = plat_counter_hz();
    start = plat_counter();
    if (plat_thread_start("pit", pit_thread, 0)) port_fatal("cannot start the timer thread");
}

/* The game is waiting on the clock (runtime/replay/replay.c's rp_time saw it read the same value
   many times over): rest half a millisecond, an eighth of the game clock's 3.9 ms tick. */
void port_idle(void)
{
    plat_sleep_ns(500000);
}

/* The settings screen opened or closed (main thread). While paused the PIT thread gives the
   game no time, and the game's thread waits at its next clock read (port_pause_wait). */
void port_pause(int on)
{
    uint64_t now = plat_counter();
    if (on && !atomic_load(&paused)) {
        pause_t0 = now;
        atomic_store(&paused, 1);
    } else if (!on && atomic_load(&paused)) {
        pause_total += now - pause_t0;
        atomic_store(&paused, 0);
    }
}

static _Atomic int parked;                   /* the game's thread is waiting in port_pause_wait */

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
/* tools/webcheck.mjs's stop case: the game's thread made to stop at its next clock read as a
   fault would stop it, so that the page can be seen to come back from it: 1 a fatal error
   (port_fatal), 2 a halt (port_halt), 3 a trap (WebAssembly's unreachable). Called on the page's
   thread; nothing calls it but the check. */
static _Atomic int test_stop;
EMSCRIPTEN_KEEPALIVE void web_test_stop(int how)
{
    atomic_store(&test_stop, how);
}
#endif

#ifndef __EMSCRIPTEN__
/* An input script's "fault" event (inscript.c; tools/blackboxcheck.py): the game's thread writes
   through a null pointer at its next clock read, a real host fault on the thread the game runs on,
   so that the check can see the black box write out the recording there (crash.c). Called on the
   main thread; nothing calls it but an input script. */
static _Atomic int test_fault;
static int *volatile fault_at;              /* never set: the write is through a null pointer */
void port_test_fault(void)
{
    atomic_store(&test_fault, 1);
}
#endif

void port_pause_wait(void)
{
#ifndef __EMSCRIPTEN__
    if (atomic_exchange(&test_fault, 0)) *fault_at = 0;
#endif
#ifdef __EMSCRIPTEN__
    switch (atomic_exchange(&test_stop, 0)) {
    case 1: port_fatal("web_test_stop: a fatal error, for the page's check");
    case 2: port_halt("web_test_stop: a halt, for the page's check");
    case 3: __builtin_trap();
    default: break;
    }
#endif
    if (!atomic_load(&paused)) return;
    atomic_store(&parked, 1);
    while (atomic_load(&paused)) plat_sleep_ns(10000000);
    atomic_store(&parked, 0);
}

/* 1 while the game's thread waits at a clock read for the pause to end: it is between two of its
   own steps, not in the middle of a file call, so another thread may write out its files (the web
   build's end of a run, platform/sdl3/plat_sdl3.c). */
int port_game_parked(void)
{
    return atomic_load(&parked);
}

/* Milliseconds spent paused so far (main thread): an input script's clock is the BIOS clock plus
   this, so that its events go on being sent while the clock stands still. */
uint32_t pit_paused_ms(void)
{
    uint64_t t = pause_total + (atomic_load(&paused) ? plat_counter() - pause_t0 : 0);
    return (uint32_t)(t * 1000 / (hz ? hz : 1));
}
