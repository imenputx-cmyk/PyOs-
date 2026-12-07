#include <string.h>
#include <stdint.h>

/* "rep movsb/stosb": islemcinin kendi blok kopyalama komutu. Modern islemcilerde
 * (ve QEMU'da) bayt bayt donguden cok daha hizlidir. */
void *memcpy(void *dest, const void *src, size_t n) {
    void *d = dest;
    __asm__ volatile ("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
    return dest;
}

void *memset(void *dest, int value, size_t n) {
    void *d = dest;
    __asm__ volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(value) : "memory");
    return dest;
}

void *memmove(void *dest, const void *src, size_t n) {
    uint8_t *d = dest; const uint8_t *s = src;
    if (d < s) { while (n--) *d++ = *s++; }
    else       { d += n; s += n; while (n--) *--d = *--s; }
    return dest;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (; n--; x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (uint8_t)*a - (uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (uint8_t)*a - (uint8_t)*b;
        if (!*a) return 0;
    }
    return 0;
}

char *strncpy_safe(char *dest, const char *src, size_t size) {
    size_t i = 0;
    if (size == 0) return dest;
    for (; i + 1 < size && src[i]; i++) dest[i] = src[i];
    dest[i] = '\0';
    return dest;
}

char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char *)last;
    }
}

char *strncat_safe(char *dest, const char *src, size_t size) {
    size_t n = strlen(dest);
    if (n < size) strncpy_safe(dest + n, src, size - n);
    return dest;
}

char *strstr(const char *h, const char *n) {
    size_t nl = strlen(n);
    if (!nl) return (char *)h;
    for (; *h; h++) if (*h == *n && strncmp(h, n, nl) == 0) return (char *)h;
    return NULL;
}
