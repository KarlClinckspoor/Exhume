/* A host test of the 8259 PICs (runtime/port/sys/pic.c), not part of any build:
   cc -std=gnu11 -Wall -Wextra -I runtime/tests -I runtime/port runtime/tests/pic_test.c runtime/port/sys/pic.c \
      -lpthread -o /tmp/pic && /tmp/pic
   (with -fsanitize=thread too, for the raising thread against the masking one)
   The masks read back as written, a masked IRQ's request is held and run once at its unmasking,
   and no request is run twice or lost while one thread raises and another masks and unmasks. */
#include <pthread.h>
#include <stdio.h>
#include "port.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

void port_log(const char *fmt, ...) { (void)fmt; }

static unsigned ran0, ran9;
static void irq0(void) { __atomic_add_fetch(&ran0, 1, __ATOMIC_RELAXED); }
static void irq9(void) { __atomic_add_fetch(&ran9, 1, __ATOMIC_RELAXED); }

/* The race: one thread raises IRQ 0 N times, as the PIT does, the other masks and unmasks it, as
   the game does. Each raise is run at once or held; a held one is run at the next unmasking or
   lost to a later raise while still held, never run twice. */
#define N 200000
static volatile int raising;
static unsigned raised;

static void *raiser(void *arg)
{
    int i;
    (void)arg;
    for (i = 0; i < N; i++) { pic_raise(0); __atomic_add_fetch(&raised, 1, __ATOMIC_RELAXED); }
    __atomic_store_n(&raising, 0, __ATOMIC_RELEASE);
    return NULL;
}

int main(void)
{
    pthread_t t;
    unsigned before;

    CHECK(pic_port(0x20) && pic_port(0x21) && pic_port(0xA0) && pic_port(0xA1));
    CHECK(!pic_port(0x40) && !pic_port(0x22));
    CHECK(pic_inb(0x21) == 0xB8 && pic_inb(0xA1) == 0xFF);

    /* no handler: nothing runs, nothing breaks */
    pic_raise(3);
    pic_raise(16);
    pic_raise(-1);

    pic_handler(0, irq0);
    pic_raise(0);
    CHECK(ran0 == 1);

    /* masked: held, one request however many come, run at the unmasking */
    pic_outb(0x21, pic_inb(0x21) | 1);
    CHECK(pic_inb(0x21) == 0xB9);
    pic_raise(0);
    pic_raise(0);
    CHECK(ran0 == 1);
    pic_outb(0x21, pic_inb(0x21) & ~1);
    CHECK(ran0 == 2);
    pic_outb(0x21, pic_inb(0x21));      /* nothing held now */
    CHECK(ran0 == 2);

    /* an end of interrupt changes nothing */
    pic_outb(0x20, 0x20);
    pic_outb(0xA0, 0x20);
    CHECK(pic_inb(0x21) == 0xB8);

    /* the slave: IRQ 9 needs its own bit and the cascade's */
    pic_handler(9, irq9);
    pic_raise(9);
    CHECK(ran9 == 0);
    pic_outb(0xA1, 0xFD);
    CHECK(ran9 == 1);
    pic_outb(0x21, 0xBC);               /* the cascade masked */
    pic_raise(9);
    CHECK(ran9 == 1);
    pic_outb(0x21, 0xB8);
    CHECK(ran9 == 2);

    /* the race */
    before = ran0;
    raising = 1;
    pthread_create(&t, NULL, raiser, NULL);
    while (__atomic_load_n(&raising, __ATOMIC_ACQUIRE)) {
        pic_outb(0x21, 0xB9);
        pic_outb(0x21, 0xB8);
    }
    pthread_join(t, NULL);
    pic_outb(0x21, 0xB8);
    CHECK(ran0 - before <= N);
    CHECK(ran0 - before > 0);
    /* masked at the end and raised once: exactly that one comes */
    pic_outb(0x21, 0xB9);
    before = ran0;
    pic_raise(0);
    pic_outb(0x21, 0xB8);
    CHECK(ran0 == before + 1);

    printf("pic_test: %d of %d checks pass\n", checks - fails, checks);
    return fails != 0;
}
