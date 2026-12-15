/* direct.h for the port: the drive and the current folder of a drive, in Microsoft's form, which
   Borland C++ 3.1 has too. The port has one drive, C: (3), the game's own directory, whose current
   folder is its root (sys/borland.c). */
#ifndef EXHUME_PORT_DIRECT_H
#define EXHUME_PORT_DIRECT_H
int _getdrive(void);
int _chdrive(int drive);
char *_getdcwd(int drive, char *buf, int n);
#endif
