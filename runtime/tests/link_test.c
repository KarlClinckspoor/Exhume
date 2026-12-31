/* A host test of the link to an editor (runtime/port/sys/link.c), not part of any build:
   cc -std=gnu11 -Wall -Wextra -I runtime/tests -I runtime/port runtime/tests/link_test.c \
      runtime/port/sys/link.c -lpthread -o /tmp/link && /tmp/link
   The token first, frames whole and in order around the ring's end, a beat while the game sends nothing, a
   frame dropped and not waited for when the other end does not read, commands cut into lines however they
   arrive, the end from each side, and a second link after the first. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "sys/link.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

uint64_t plat_counter(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
uint64_t plat_counter_hz(void) { return 1000000000u; }
void plat_sleep_ns(uint64_t ns)
{
    struct timespec t;
    t.tv_sec = (time_t)(ns / 1000000000u);
    t.tv_nsec = (long)(ns % 1000000000u);
    nanosleep(&t, NULL);
}
static int (*thread_fn)(void *);
static void *run(void *arg) { thread_fn(arg); return NULL; }
int plat_thread_start(const char *name, int (*fn)(void *), void *arg)
{
    pthread_t t;
    (void)name;
    thread_fn = fn;
    return pthread_create(&t, NULL, run, arg) || pthread_detach(t);
}

static int peer = -1;

static int read_all(void *to, size_t n)
{
    char *p = to;
    while (n) {
        ssize_t k = read(peer, p, n);
        if (k <= 0) return -1;
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

/* the next frame's kind, its payload in buf; -1 at the end */
static int frame(uint8_t *buf, size_t size, uint32_t *n)
{
    uint8_t h[5];
    if (read_all(h, 5)) return -1;
    *n = h[0] | (uint32_t)h[1] << 8 | (uint32_t)h[2] << 16 | (uint32_t)h[3] << 24;
    if (*n > size || read_all(buf, *n)) return -1;
    return h[4];
}

static int frame_but_beats(uint8_t *buf, size_t size, uint32_t *n)
{
    int k;
    while ((k = frame(buf, size, n)) == 'B') ;
    return k;
}

static const char *command(void)
{
    const char *c = NULL;
    int i;
    for (i = 0; i < 400 && !(c = link_command()); i++) plat_sleep_ns(5000000);
    return c;
}

int main(void)
{
    static uint8_t big[700000], got[1 << 20];
    struct sockaddr_in at;
    socklen_t len = sizeof at;
    int listener = socket(AF_INET, SOCK_STREAM, 0), i, sent;
    uint32_t n;
    LinkPart parts[2];
    const char *c;

    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(!bind(listener, (struct sockaddr *)&at, sizeof at) && !listen(listener, 1));
    getsockname(listener, (struct sockaddr *)&at, &len);

    CHECK(!link_on() && link_send('x', "a", 1) == -1 && !link_command());
    CHECK(link_start(ntohs(at.sin_port), "secret") == 0 && link_on());
    peer = accept(listener, NULL, NULL);
    CHECK(frame_but_beats(got, sizeof got, &n) == 'T' && n == 6 && !memcmp(got, "secret", 6));

    parts[0].data = "ab";
    parts[0].n = 2;
    parts[1].data = "cde";
    parts[1].n = 3;
    CHECK(!link_send_parts('p', parts, 2) && !link_send('e', NULL, 0));
    CHECK(frame_but_beats(got, sizeof got, &n) == 'p' && n == 5 && !memcmp(got, "abcde", 5));
    CHECK(frame_but_beats(got, sizeof got, &n) == 'e' && n == 0);

    for (i = 0; i < (int)sizeof big; i++) big[i] = (uint8_t)(i * 7 + i / 251);
    for (i = 0; i < 5; i++) {           /* past the ring's end */
        big[0] = (uint8_t)i;
        while (link_send('s', big, sizeof big)) plat_sleep_ns(1000000);
        CHECK(frame_but_beats(got, sizeof got, &n) == 's' && n == sizeof big && !memcmp(got, big, n));
    }

    CHECK(frame(got, sizeof got, &n) == 'B' && n == 0);     /* nothing sent: within a second or so */

    for (sent = i = 0; i < 40; i++) sent += !link_send('s', big, sizeof big);   /* nobody reads */
    CHECK(sent >= 1 && sent < 40);
    for (i = 0; i < sent; i++) CHECK(frame_but_beats(got, sizeof got, &n) == 's' && n == sizeof big && !memcmp(got, big, n));

    CHECK(write(peer, "goto 1 2\r\nsta", 13) == 13);
    CHECK((c = command()) && !strcmp(c, "goto 1 2"));
    plat_sleep_ns(20000000);
    CHECK(!link_command());
    CHECK(write(peer, "te on\n\n", 7) == 7);
    CHECK((c = command()) && !strcmp(c, "state on"));
    CHECK((c = command()) && !strcmp(c, ""));

    CHECK(link_start(ntohs(at.sin_port), "two") == -1 && link_on());        /* there is one */
    CHECK(write(peer, "half a li", 9) == 9);
    plat_sleep_ns(20000000);
    close(peer);                        /* the end from the other side: the game plays on */
    for (i = 0; i < 400 && link_on(); i++) plat_sleep_ns(5000000);
    CHECK(!link_on() && link_send('x', "a", 1) == -1);

    CHECK(link_start(ntohs(at.sin_port), "two") == 0 && link_on());         /* another, with nothing left of the first */
    peer = accept(listener, NULL, NULL);
    CHECK(frame_but_beats(got, sizeof got, &n) == 'T' && n == 3 && !memcmp(got, "two", 3));
    CHECK(write(peer, "new\n", 4) == 4);
    CHECK((c = command()) && !strcmp(c, "new"));
    CHECK(!link_send('z', "last", 4));
    link_stop();                        /* and from this one */
    CHECK(!link_on());
    CHECK(frame_but_beats(got, sizeof got, &n) == 'z' && n == 4 && !memcmp(got, "last", 4));
    CHECK(frame_but_beats(got, sizeof got, &n) == -1);
    close(peer);

    printf("link: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
