/* A host test of the DOS calls a program makes through geninterrupt and int86
   (runtime/port/sys/borland.c), not part of any build:
   cc -std=gnu11 -Wall -Wextra -I runtime/tests -I runtime/port -I runtime/port/platform -I runtime/port/include \
      runtime/tests/dosint_test.c runtime/port/sys/borland.c -o /tmp/dosint && /tmp/dosint
   geninterrupt(21h) takes its registers from _AX and the rest and gives them back with the carry in
   _FLAGS: close (3Eh) closes a handle and refuses one that is not open, the allocation strategy
   (58h), the handle table's size (67h), commit (68h) and record locking (5Ch) succeed, and a
   function not emulated sets the carry with AX 1, as DOS's "invalid function". Int 10h's teletype
   (AH 0Eh) writes its character to the standard output, from geninterrupt and int86 alike; its other
   functions go to the VGA BIOS (bios_int10) and int 33h to the project's mouse driver. findfirst
   gives only names of DOS's 8 and 3 characters. */
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "port.h"
#include <dir.h>
#include "plat.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

extern union port_reg16 { uint16_t x; struct { uint8_t l, h; } b; } port_ax, port_bx, port_cx, port_dx;
extern uint16_t port_flags;
void bc_geninterrupt(int n);
int bc_open(const char *path, int access, ...);
int bc_close(int fd);
struct WORDREGS { unsigned short ax, bx, cx, dx, si, di, cflag, flags; };
union REGS { struct WORDREGS x; };
int int86(int n, union REGS *in, union REGS *out);

/* what borland.c needs from the rest of the runtime: a data root in a temporary folder */
static char root[64];
int plat_resolve(const char *dospath, int mode, char *out, size_t outsz)
{
    (void)mode;
    return snprintf(out, outsz, "%s/%s", root, dospath) >= (int)outsz ? -1 : 0;
}
const char *plat_home(void) { return root; }
int plat_remove(const char *p) { (void)p; return -1; }
int plat_rename(const char *a, const char *b) { (void)a; (void)b; return -1; }
int plat_listdir(const char *d, void (*fn)(const char *, int, long, long, void *), void *ctx)
{
    static const char *names[] = {"readme.html", "a.b.c", ".hidden", "ninechars.x", "ninechars", "NOTES.TXT", "lower", "x.y"};
    unsigned i;
    (void)d;
    for (i = 0; i < sizeof names / sizeof *names; i++) fn(names[i], 0, 1, 1000000000L, ctx);
    return 0;
}
void plat_sleep_ns(uint64_t ns) { (void)ns; }
void plat_game_exit(int status) { exit(status); }
void port_log(const char *fmt, ...) { (void)fmt; }
void *port_mk_fp(unsigned seg, unsigned off) { (void)seg; (void)off; return 0; }
int port_ems_has(const void *p) { (void)p; return 0; }
int port_ems_runs_past(const void *p, unsigned long n) { (void)p; (void)n; return 0; }
uint64_t ail_now_us(void) { return 0; }
void audio_speaker(unsigned hz, uint64_t t) { (void)hz; (void)t; }
int bios_int16(uint16_t *ax, uint16_t cx, uint16_t *flags) { (void)ax; (void)cx; (void)flags; return 0; }
void int0_install(void) {}
void port_dos_int0(void) {}
int pic_port(unsigned p) { (void)p; return 0; }
void pic_outb(unsigned p, uint8_t v) { (void)p; (void)v; }
uint8_t pic_inb(unsigned p) { (void)p; return 0; }
int pit_port(unsigned p) { (void)p; return 0; }
void pit_outb(unsigned p, uint8_t v) { (void)p; (void)v; }
uint8_t pit_inb(unsigned p) { (void)p; return 0; }
uint32_t pit_bios_ticks(void) { return 0; }
void vga_outb(unsigned p, uint8_t v) { (void)p; (void)v; }
uint8_t vga_inb(unsigned p) { (void)p; return 0; }

/* int 21h through geninterrupt: the carry */
static int dos(uint16_t ax, uint16_t bx)
{
    port_ax.x = ax;
    port_bx.x = bx;
    port_flags = 0xF202;                /* the carry clear, other flags set: only the carry changes */
    bc_geninterrupt(0x21);
    return port_flags & 1;
}


/* the VGA BIOS and the project's mouse driver: the registers go in and come back */
int bios_int10(uint16_t *ax, uint16_t *bx, uint16_t *cx, uint16_t *dx, uint16_t *es, uint16_t *bp)
{
    (void)bx; (void)cx; (void)dx; (void)bp;
    if (*ax != 0x1130) return 0;
    *ax = es ? 0x1234 : 0x4321;
    return 1;
}
int mouse_int33(uint16_t *ax, uint16_t *bx, uint16_t *cx, uint16_t *dx)
{
    (void)bx; (void)dx;
    *cx = (uint16_t)(*ax + 1);
    return 1;
}

int main(void)
{
    char path[128], text[16];
    union REGS in, out;
    FILE *f;
    int fd;
    snprintf(root, sizeof root, "/tmp/dosint-%d", (int)getpid());
    snprintf(path, sizeof path, "mkdir -p %s", root);
    if (system(path)) return 1;
    snprintf(path, sizeof path, "%s/A.DAT", root);
    f = fopen(path, "wb");
    fputs("x", f);
    fclose(f);

    fd = bc_open("A.DAT", O_RDONLY);
    CHECK(fd >= 0);
    CHECK(dos(0x3E00, (uint16_t)fd) == 0);
    CHECK((port_flags & 0xF202) == 0xF202);
    CHECK(dos(0x3E00, (uint16_t)fd) == 1 && port_ax.x == 6);   /* closed already */
    CHECK(dos(0x5800, 0) == 0 && port_ax.x == 0);
    CHECK(dos(0x5801, 2) == 0);
    CHECK(dos(0x6700, 40) == 0);
    fd = bc_open("A.DAT", O_RDONLY);
    CHECK(dos(0x6800, (uint16_t)fd) == 0);
    CHECK(dos(0x5C00, (uint16_t)fd) == 0);
    bc_close(fd);
    CHECK(dos(0x6C00, 0) == 1 && port_ax.x == 1);             /* not emulated */

    snprintf(path, sizeof path, "%s/out.txt", root);
    fflush(stdout);
    fd = dup(1);
    if (!freopen(path, "w", stdout)) return 1;
    port_ax.x = 0x0E41;
    bc_geninterrupt(0x10);
    memset(&in, 0, sizeof in);
    in.x.ax = 0x0E42;
    int86(0x10, &in, &out);
    fflush(stdout);
    dup2(fd, 1);
    f = fopen(path, "rb");
    memset(text, 0, sizeof text);
    CHECK(f && fread(text, 1, sizeof text - 1, f) == 2 && !strcmp(text, "AB"));
    if (f) fclose(f);
    port_ax.x = 0x1130;
    bc_geninterrupt(0x10);
    CHECK(port_ax.x == 0x1234);
    in.x.ax = 0x1130;
    CHECK(int86(0x10, &in, &out) == 0x4321);
    port_ax.x = 3;
    bc_geninterrupt(0x33);
    CHECK(port_cx.x == 4);

    /* findfirst passes over the names DOS could not have */
    {
        struct ffblk ff;
        CHECK(findfirst("*.*", &ff, 0) == 0 && !strcmp(ff.ff_name, "NOTES.TXT"));
        CHECK(findnext(&ff) == 0 && !strcmp(ff.ff_name, "LOWER"));
        CHECK(findnext(&ff) == 0 && !strcmp(ff.ff_name, "X.Y"));
        CHECK(findnext(&ff) != 0);
    }

    snprintf(path, sizeof path, "rm -rf %s", root);
    if (system(path)) return 1;

    printf("dosint: %d of %d checks pass\n", checks - fails, checks);
    return fails != 0;
}
