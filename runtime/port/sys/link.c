/* link.c: a link between the running game and another program on this computer (link.h).

   The other program listens on the loopback address and starts the game with the port and a token; the game
   connects. Loopback TCP is the one kind of channel that is the same code on every host.

   To the other program go frames: the payload's length, 4 bytes, low first; the kind, a letter; the
   payload. The first is T, the token. B, empty, goes out every second whatever the game does, so that a
   game in a menu is told from one that is gone. The other kinds are the project's. Back come lines of text,
   the project's commands.

   The game's thread only copies into a ring and out of another; a thread of the link's own has the socket.
   Nothing here reads the game's clock, its input or its memory, so a replay with the link is the replay
   without it. What the project sends and does with a command is its own business: one that changes the game
   belongs in no recording. */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Sock;
#define NO_SOCK INVALID_SOCKET
#define close_sock closesocket
#define WOULD_BLOCK (WSAGetLastError() == WSAEWOULDBLOCK)
#define SEND_FLAGS 0
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int Sock;
#define NO_SOCK (-1)
#define close_sock close
#define WOULD_BLOCK (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0                    /* macOS: SO_NOSIGPIPE instead */
#endif
#endif
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "portgame.h"
#include "link.h"

/* plat.h's, which windows.h's names keep out of this file */
uint64_t plat_counter(void);
uint64_t plat_counter_hz(void);
void plat_sleep_ns(uint64_t ns);
int plat_thread_start(const char *name, int (*fn)(void *), void *arg);

#define OUT_SIZE (1u << 20)             /* powers of two: the counts wrap */
#define IN_SIZE (1u << 12)

/* one thread writes a ring and moves its head, the other reads it and moves its tail */
static uint8_t out[OUT_SIZE], in[IN_SIZE];
static uint32_t out_head, out_tail, in_head, in_tail;
static uint32_t frame_end;              /* the link's thread: where the frame being sent ends in out */
static Sock sock = NO_SOCK;
static int up, stopping, gone;

static uint32_t get(const uint32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void set(uint32_t *p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static int flag(const int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void raise_flag(int *p) { __atomic_store_n(p, 1, __ATOMIC_RELEASE); }

int link_on(void) { return up && !flag(&gone); }

static uint32_t put(uint32_t at, const void *data, size_t n)
{
    const uint8_t *p = data;
    size_t first = OUT_SIZE - (at & (OUT_SIZE - 1));
    if (first > n) first = n;
    if (n) {
        memcpy(out + (at & (OUT_SIZE - 1)), p, first);
        memcpy(out, p + first, n - first);
    }
    return at + (uint32_t)n;
}

int link_send_parts(char kind, const LinkPart *parts, int count)
{
    uint8_t head[5];
    size_t n = 0;
    uint32_t at = out_head;
    int i;
    if (!link_on()) return -1;
    for (i = 0; i < count; i++) n += parts[i].n;
    if (n + sizeof head > OUT_SIZE - (at - get(&out_tail))) return -1;
    for (i = 0; i < 4; i++) head[i] = (uint8_t)(n >> 8 * i);
    head[4] = (uint8_t)kind;
    at = put(at, head, sizeof head);
    for (i = 0; i < count; i++) at = put(at, parts[i].data, parts[i].n);
    set(&out_head, at);
    return 0;
}

int link_send(char kind, const void *data, size_t n)
{
    LinkPart part;
    part.data = data;
    part.n = n;
    return link_send_parts(kind, &part, 1);
}

const char *link_command(void)
{
    static char line[512];
    uint32_t at = in_tail, head = get(&in_head);
    size_t n = 0;
    for (; at != head; at++) {
        char c = (char)in[at & (IN_SIZE - 1)];
        if (c == '\n') {
            line[n] = 0;
            if (n && line[n - 1] == '\r') line[n - 1] = 0;
            set(&in_tail, at + 1);
            return line;
        }
        if (n < sizeof line - 1) line[n++] = c;
    }
    return NULL;                        /* not a whole line yet */
}

/* ---- the link's thread ---- */

/* 1 if something went or came, 0 if there was nothing, -1 when the other end is gone */
static int send_some(void)
{
    uint32_t tail = out_tail, head = get(&out_head), n = head - tail, room = OUT_SIZE - (tail & (OUT_SIZE - 1));
    int sent;
    if (!n) return 0;
    if (tail == frame_end) {            /* a frame begins: only whole ones are in the ring */
        uint32_t len = 0;
        int i;
        for (i = 0; i < 4; i++) len |= (uint32_t)out[(tail + (uint32_t)i) & (OUT_SIZE - 1)] << 8 * i;
        frame_end = tail + 5 + len;
    }
    if (n > frame_end - tail) n = frame_end - tail;
    if (n > room) n = room;
    sent = (int)send(sock, (const char *)out + (tail & (OUT_SIZE - 1)), n, SEND_FLAGS);
    if (sent < 0) return WOULD_BLOCK ? 0 : -1;
    set(&out_tail, tail + (uint32_t)sent);
    return sent > 0;
}

/* between frames; one that does not go whole ends the link, since half of it would spoil the next */
static int beat(void)
{
    static const char b[5] = {0, 0, 0, 0, 'B'};
    int sent;
    if (out_tail != frame_end) return 0;
    sent = (int)send(sock, b, sizeof b, SEND_FLAGS);
    if (sent < 0) return WOULD_BLOCK ? 0 : -1;
    return sent == (int)sizeof b ? 0 : -1;
}

static int receive_some(void)
{
    char buf[512];
    uint32_t head = in_head, room = IN_SIZE - (head - get(&in_tail));
    int n, i;
    if (!room) return 0;                /* the game has not read the last ones: they wait in the socket */
    n = (int)recv(sock, buf, room < sizeof buf ? room : sizeof buf, 0);
    if (!n) return -1;
    if (n < 0) return WOULD_BLOCK ? 0 : -1;
    for (i = 0; i < n; i++) in[(head + (uint32_t)i) & (IN_SIZE - 1)] = (uint8_t)buf[i];
    set(&in_head, head + (uint32_t)n);
    return 1;
}

static int link_thread(void *arg)
{
    uint64_t hz = plat_counter_hz(), last = plat_counter();
    (void)arg;
    for (;;) {
        int s = send_some(), r = s < 0 ? -1 : receive_some();
        if (s < 0 || r < 0) break;
        if (plat_counter() - last > hz) {
            last = plat_counter();
            if (beat() < 0) break;
        }
        if (flag(&stopping) && out_tail == get(&out_head)) break;
        if (!s && !r) plat_sleep_ns(5000000);
    }
    close_sock(sock);
    raise_flag(&gone);
    return 0;
}

int link_start(int port, const char *token)
{
    struct sockaddr_in to;
    int one = 1;
    if (up) {
        if (!flag(&gone)) return -1;    /* there is one */
        /* the last one's thread has ended: from the beginning */
        out_head = out_tail = in_head = in_tail = frame_end = 0;
        up = stopping = gone = 0;
    }
#ifdef _WIN32
    WSADATA wsa;
    u_long nonblocking = 1;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) {
        fprintf(stderr, PORT_NAME ": link: no sockets\n");
        return -1;
    }
#endif
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == NO_SOCK || connect(sock, (struct sockaddr *)&to, sizeof to)) {
        fprintf(stderr, PORT_NAME ": link: nothing answers at 127.0.0.1:%d\n", port);
        if (sock != NO_SOCK) close_sock(sock);
        return -1;
    }
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
#ifdef _WIN32
    ioctlsocket(sock, FIONBIO, &nonblocking);
#else
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
#endif
    up = 1;
    link_send('T', token, strlen(token));
    if (plat_thread_start("link", link_thread, NULL)) {
        fprintf(stderr, PORT_NAME ": link: no thread for it\n");
        close_sock(sock);
        up = 0;
        return -1;
    }
    return 0;
}

void link_stop(void)
{
    int i;
    if (!up) return;
    raise_flag(&stopping);
    for (i = 0; i < 40 && !flag(&gone); i++) plat_sleep_ns(5000000);
}
