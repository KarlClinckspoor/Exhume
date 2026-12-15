/* pic.c: the PC's two 8259 interrupt controllers, as a program reaches them through ports 20h,
   21h, A0h and A1h: the masks it reads and writes, and its end of interrupt.

   A program masks an IRQ around work its handler must not interrupt (Ultima VIII's kernel masks
   IRQ 0, the timer, while it changes the timer's process lists). The port's hardware (the PIT
   thread, say) raises an IRQ with pic_raise: the program's handler for it, set with
   pic_handler, runs at once when the line is unmasked; while it is masked the PIC holds one
   request, and the handler runs when the program unmasks the line, as the 8259 raised the held
   request then. More requests while one is held are lost, as on the PC.

   The handler runs on the thread that raised the IRQ or unmasked it, so it must do only what is
   safe there (count, with an atomic). The in-service register is not kept: an end of interrupt
   is accepted and does nothing. */
#include <stdint.h>
#include "port.h"

/* The masks as a PC's BIOS leaves them: IRQ 0 (the timer), 1 (the keyboard), 2 (the cascade)
   and 6 (the floppy) unmasked, the slave's all masked. */
static uint8_t mask[2] = {0xB8, 0xFF};
static uint16_t held;                   /* a request held per IRQ, bit n for IRQ n */
static void (*handler[16])(void);

void pic_handler(int irq, void (*fn)(void))
{
    if (irq >= 0 && irq < 16) __atomic_store_n(&handler[irq], fn, __ATOMIC_RELEASE);
}

static int masked(int irq)
{
    uint8_t m = __atomic_load_n(&mask[irq >> 3], __ATOMIC_ACQUIRE);
    /* an IRQ on the slave also needs the cascade, IRQ 2, unmasked */
    if (irq >= 8 && (__atomic_load_n(&mask[0], __ATOMIC_ACQUIRE) & 4)) return 1;
    return (m >> (irq & 7)) & 1;
}

static void run(int irq)
{
    void (*fn)(void) = __atomic_load_n(&handler[irq], __ATOMIC_ACQUIRE);
    if (fn) fn();
}

void pic_raise(int irq)
{
    if (irq < 0 || irq >= 16) return;
    if (!masked(irq)) { run(irq); return; }
    __atomic_or_fetch(&held, (uint16_t)(1u << irq), __ATOMIC_ACQ_REL);
    /* unmasked meanwhile, after pic_outb looked at held: take the request back and run it */
    if (!masked(irq) && (__atomic_fetch_and(&held, (uint16_t)~(1u << irq), __ATOMIC_ACQ_REL) & (1u << irq)))
        run(irq);
}

/* The held requests the new masks let through, each run once. */
static void release(void)
{
    int irq;
    for (irq = 0; irq < 16; irq++)
        if (!masked(irq) && (__atomic_fetch_and(&held, (uint16_t)~(1u << irq), __ATOMIC_ACQ_REL) & (1u << irq)))
            run(irq);
}

int pic_port(unsigned port)
{
    return port == 0x20 || port == 0x21 || port == 0xA0 || port == 0xA1;
}

void pic_outb(unsigned port, uint8_t v)
{
    switch (port) {
    case 0x21: __atomic_store_n(&mask[0], v, __ATOMIC_RELEASE); release(); break;
    case 0xA1: __atomic_store_n(&mask[1], v, __ATOMIC_RELEASE); release(); break;
    case 0x20: case 0xA0:
        /* an end of interrupt (OCW2), or anything else written to a command port */
        if ((v & 0x18) != 0x00 || (v & 0xE0) != 0x20) port_log("pic: command %02Xh to %03Xh ignored\n", v, port);
        break;
    }
}

uint8_t pic_inb(unsigned port)
{
    switch (port) {
    case 0x21: return __atomic_load_n(&mask[0], __ATOMIC_ACQUIRE);
    case 0xA1: return __atomic_load_n(&mask[1], __ATOMIC_ACQUIRE);
    }
    /* the command ports read the request or in-service register: none is kept */
    port_log("pic: read of %03Xh, no register kept\n", port);
    return 0;
}
