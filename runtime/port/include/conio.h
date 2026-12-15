/* conio.h for the port: Borland's console I/O. kbhit and getch read the BIOS's keyboard
   (sys/bioskbd.c). */
#ifndef EXHUME_PORT_CONIO_H
#define EXHUME_PORT_CONIO_H
int kbhit(void);
int getch(void);
int cprintf(const char *fmt, ...);
void clrscr(void);
#endif
