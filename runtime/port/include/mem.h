/* mem.h for the port: Borland's <mem.h> is the memory half of <string.h>, plus movedata. */
#ifndef EXHUME_PORT_MEM_H
#define EXHUME_PORT_MEM_H
#include <string.h>
#include <dos.h>
void movmem(const void *src, void *dst, unsigned n);       /* overlapping, as memmove */
void setmem(void *dst, unsigned n, char value);
#endif
