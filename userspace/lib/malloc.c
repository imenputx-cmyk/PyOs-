/* malloc.c - Programlar icin dinamik bellek (malloc/free).
 * Bellegi cekirdekten 1 MiB'lik (ya da daha buyuk) parcalar halinde alir
 * (mem_create + mem_map) ve ilk uyan bos blogu kullanir. */
#include <pyos.h>

struct block { size_t size; struct block *next; };    /* size: baslik haric, 16'nin kati */
#define HDR      sizeof(struct block)
#define CHUNK    (1024 * 1024)

static struct block *free_list;

static void insert_free(struct block *b) {
    /* Adrese gore sirali tut; komsularla birlestir */
    struct block **pp = &free_list;
    while (*pp && *pp < b) pp = &(*pp)->next;
    b->next = *pp;
    *pp = b;
    if (b->next && (uint8_t *)b + HDR + b->size == (uint8_t *)b->next) {
        b->size += HDR + b->next->size;
        b->next = b->next->next;
    }
    if (pp != &free_list) {
        struct block *prev = (struct block *)((uint8_t *)pp - offsetof(struct block, next));
        if ((uint8_t *)prev + HDR + prev->size == (uint8_t *)b) {
            prev->size += HDR + b->size;
            prev->next = b->next;
        }
    }
}

static bool grow(size_t need) {
    size_t bytes = need + HDR > CHUNK ? (need + HDR + 4095) & ~4095ul : CHUNK;
    int h = mem_create(bytes, 0);
    if (h < 0) return false;
    struct block *b = mem_map(h);
    handle_close(h);                      /* esleme nesneyi canli tutar */
    if ((long)b < 0) return false;
    b->size = bytes - HDR;
    insert_free(b);
    return true;
}

void *malloc(size_t size) {
    if (size == 0) size = 1;
    size = (size + 15) & ~15ul;
    for (int attempt = 0; attempt < 2; attempt++) {
        for (struct block **pp = &free_list; *pp; pp = &(*pp)->next) {
            struct block *b = *pp;
            if (b->size < size) continue;
            if (b->size >= size + HDR + 32) {             /* artani ayri bir blok yap */
                struct block *rest = (struct block *)((uint8_t *)b + HDR + size);
                rest->size = b->size - size - HDR;
                rest->next = b->next;
                b->size = size;
                *pp = rest;
            } else {
                *pp = b->next;
            }
            return (uint8_t *)b + HDR;
        }
        if (!grow(size)) return NULL;
    }
    return NULL;
}

void free(void *p) {
    if (p) insert_free((struct block *)((uint8_t *)p - HDR));
}

void *calloc(size_t n, size_t size) {
    if (size && n > (size_t)-1 / size) return NULL;
    void *p = malloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void *realloc(void *p, size_t size) {
    if (!p) return malloc(size);
    struct block *b = (struct block *)((uint8_t *)p - HDR);
    if (b->size >= size) return p;
    void *n = malloc(size);
    if (n) { memcpy(n, p, b->size); free(p); }
    return n;
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}
