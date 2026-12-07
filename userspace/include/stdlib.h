/* stdlib.h - C kutuphanesinin kucuk bir kismi (disaridan gelen kodlar icin, ornegin lwIP). */
#pragma once
#include <stddef.h>

void *malloc(size_t size);
void  free(void *p);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t size);
int   atoi(const char *s);
long  strtol(const char *s, char **end, int base);
static inline int  abs(int v)   { return v < 0 ? -v : v; }
static inline long labs(long v) { return v < 0 ? -v : v; }
