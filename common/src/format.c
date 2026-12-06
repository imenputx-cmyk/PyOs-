/* format.c - printf tarzi bicimlendirme. Hem cekirdek hem kullanici programlari kullanir.
 * Desteklenen bicimler: %d %i %u %x %X %p %s %c %%
 * Uzunluk: l, ll, z     Genislik/dolgu: %5d, %-10s, %08x     Hassasiyet: %.*s */
#include <format.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* ---- Bicimlendirme cekirdegi: karakterleri bir tampona yazar ---- */
struct out { char *buf; size_t size, pos; };

static void put(struct out *o, char c) {
    if (o->pos + 1 < o->size) o->buf[o->pos] = c;
    o->pos++;
}

static void put_padded(struct out *o, const char *s, size_t len, int width, bool left, char pad) {
    int fill = width > (int)len ? width - (int)len : 0;
    if (!left) while (fill-- > 0) put(o, pad);
    for (size_t i = 0; i < len; i++) put(o, s[i]);
    if (left) while (fill-- > 0) put(o, ' ');
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    struct out o = { buf, size, 0 };

    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(&o, *fmt); continue; }
        fmt++;

        bool left = false; char pad = ' ';
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') pad = '0';
            else break;
        }
        int width = 0;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');

        int precision = -1;                /* %.5s veya %.*s: en fazla bu kadar bayt */
        if (*fmt == '.') {
            fmt++; precision = 0;
            if (*fmt == '*') { precision = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') precision = precision * 10 + (*fmt++ - '0');
        }

        int lng = 0;                       /* 0: int, 1: long, 2: long long / size_t */
        while (*fmt == 'l' || *fmt == 'z') { lng += (*fmt == 'z') ? 2 : 1; fmt++; }

        char tmp[24]; size_t len = 0;
        switch (*fmt) {
        case 'd': case 'i': {
            int64_t v = lng ? va_arg(ap, int64_t) : va_arg(ap, int);
            bool neg = v < 0;
            uint64_t u = neg ? -(uint64_t)v : (uint64_t)v;
            do { tmp[len++] = '0' + u % 10; u /= 10; } while (u);
            if (neg) tmp[len++] = '-';
            for (size_t i = 0; i < len / 2; i++) { char t = tmp[i]; tmp[i] = tmp[len-1-i]; tmp[len-1-i] = t; }
            put_padded(&o, tmp, len, width, left, pad);
            break;
        }
        case 'u': case 'x': case 'X': case 'p': {
            uint64_t u; unsigned base = (*fmt == 'u') ? 10 : 16;
            const char *digits = (*fmt == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (*fmt == 'p') { u = (uint64_t)va_arg(ap, void *); put(&o, '0'); put(&o, 'x'); width = 16; pad = '0'; }
            else u = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            do { tmp[len++] = digits[u % base]; u /= base; } while (u);
            for (size_t i = 0; i < len / 2; i++) { char t = tmp[i]; tmp[i] = tmp[len-1-i]; tmp[len-1-i] = t; }
            put_padded(&o, tmp, len, width, left, pad);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t slen = 0;
            while (s[slen] && (precision < 0 || slen < (size_t)precision)) slen++;
            put_padded(&o, s, slen, width, left, ' ');
            break;
        }
        case 'c': tmp[0] = (char)va_arg(ap, int); put_padded(&o, tmp, 1, width, left, ' '); break;
        case '%': put(&o, '%'); break;
        case '\0': fmt--; break;
        default: put(&o, '%'); put(&o, *fmt); break;
        }
    }
    if (size) buf[o.pos < size ? o.pos : size - 1] = '\0';
    return (int)o.pos;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

