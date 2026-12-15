/* dos.h for the port: Borland's <dos.h> as the game uses it. Declarations only; the port
   provides each name (docs/port.md). Shadows nothing: the DOS build never sees the port's directory. */
#ifndef EXHUME_PORT_DOS_H
#define EXHUME_PORT_DOS_H
#include <stdint.h>

/* MK_FP, FP_SEG and FP_OFF are in compat.h, which every port compile includes first. */

struct WORDREGS { unsigned short ax, bx, cx, dx, si, di, cflag, flags; };
struct BYTEREGS { unsigned char al, ah, bl, bh, cl, ch, dl, dh; };
union REGS { struct WORDREGS x; struct BYTEREGS h; };
struct SREGS { unsigned short es, cs, ss, ds; };

void bc_geninterrupt(int intno);
#define geninterrupt(n) bc_geninterrupt(n)
int int86(int intno, union REGS *in, union REGS *out);
int int86x(int intno, union REGS *in, union REGS *out, struct SREGS *s);
int intdos(union REGS *in, union REGS *out);
int intdosx(union REGS *in, union REGS *out, struct SREGS *s);
void segread(struct SREGS *s);

void outportb(unsigned port, unsigned char value);
unsigned char inportb(unsigned port);
void outport(unsigned port, unsigned value);
unsigned inport(unsigned port);

void (*getvect(int intno))();
void setvect(int intno, void (*isr)());
void disable(void);
void enable(void);

void movedata(unsigned srcseg, unsigned srcoff, unsigned dstseg, unsigned dstoff, unsigned n);

void sound(unsigned hz);
void nosound(void);
void delay(unsigned ms);

struct dfree { unsigned df_avail, df_total, df_bsec, df_sclus; };
void getdfree(unsigned char drive, struct dfree *df);

/* The directory search in Microsoft's form, on findfirst's (dir.h): the same 43 bytes as an ffblk,
   packed (compat.h packs the game's view; borland.c packs its own), DOS's 32-bit size. 0, or DOS's
   error: 18 when nothing (more) matches. */
#pragma pack(push, 1)
struct find_t {
    char reserved[21];
    char attrib;
    unsigned short wr_time;
    unsigned short wr_date;
    int size;
    char name[13];
};
#pragma pack(pop)
unsigned _dos_findfirst(const char *path, unsigned attrib, struct find_t *found);
unsigned _dos_findnext(struct find_t *found);

/* The drive (1 for A:): the port has one, C:, the game's own directory (direct.h too). DOS's
   unsigned is 16 bits. */
void _dos_getdrive(unsigned short *drive);

/* Ctrl-Break's handler (int 23h): kept, and never called, as the port has no Ctrl-Break. Its
   int is DOS's, 16 bits. */
void ctrlbrk(short (*handler)(void));

/* Borland's overlay manager (OVERLAY.LIB): the port has no overlays, so this does nothing. */
int _OvrInitEms(unsigned emsHandle, unsigned firstPage, unsigned pages);

extern unsigned _psp;
#endif
