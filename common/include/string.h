/* string.h - Cekirdegin kendi kucuk C kutuphanesi.
 * Isletim sistemi yazarken hazir C kutuphanesi (libc) yoktur; ihtiyac
 * duydugumuz fonksiyonlari kendimiz yazariz. */
#pragma once
#include <stddef.h>

void  *memcpy(void *dest, const void *src, size_t n);
void  *memset(void *dest, int value, size_t n);
void  *memmove(void *dest, const void *src, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strstr(const char *haystack, const char *needle);
char  *strncpy_safe(char *dest, const char *src, size_t size);  /* her zaman '\0' ile biter */
char  *strncat_safe(char *dest, const char *src, size_t size);  /* dest'in toplam boyutu size */
