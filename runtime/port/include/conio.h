/* conio.h for the port: Borland's console I/O. kbhit and getch read the BIOS's keyboard
   (sys/bioskbd.c). */
#ifndef EXHUME_PORT_CONIO_H
#define EXHUME_PORT_CONIO_H
int kbhit(void);
int getch(void);
/* The text window and its cursor (sys/borland.c): kept, for a program that reads them back; the
   port has no text screen, so nothing is drawn. */
enum text_modes { LASTMODE = -1, BW40 = 0, C40, BW80, C80, MONO = 7, C4350 = 64 };
void gotoxy(int x, int y);
int wherex(void);
int wherey(void);
void textmode(int mode);
void window(int left, int top, int right, int bottom);
int cprintf(const char *fmt, ...);
void clrscr(void);
#endif
