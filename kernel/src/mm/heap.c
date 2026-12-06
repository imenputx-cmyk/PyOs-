#include <heap.h>
#include <pmm.h>
#include <mm.h>
#include <spinlock.h>
#include <string.h>
#include <panic.h>
#include <stdint.h>
#include <stdbool.h>

/* Her blogun basinda 16 baytlik bir baslik var. Bos bloklar adres sirasina
 * gore bagli bir listede tutulur; komsu bos bloklar birlestirilir. */
struct header {
    size_t   size;              /* basliktan sonraki kullanilabilir bayt */
    uint64_t magic;
};

struct free_block {
    struct header      h;
    struct free_block *next;
};

#define MAGIC_USED  0x5059554B4C4C4F43ull   /* bozulmalari yakalamak icin */
#define MAGIC_FREE  0x5059465245454545ull
#define MIN_PAYLOAD 16
#define GROW_PAGES  16                      /* her seferinde en az 64 KiB al */

static struct free_block *free_list;
static size_t total_bytes, used_bytes;
static spinlock_t lock = SPINLOCK_INIT;

static void insert_free(struct free_block *b) {
    b->h.magic = MAGIC_FREE;
    struct free_block *prev = NULL, *cur = free_list;
    while (cur && cur < b) { prev = cur; cur = cur->next; }

    b->next = cur;
    if (prev) prev->next = b; else free_list = b;

    /* sagdaki komsuyla birlestir */
    if (cur && (char *)b + sizeof(struct header) + b->h.size == (char *)cur) {
        b->h.size += sizeof(struct header) + cur->h.size;
        b->next = cur->next;
    }
    /* soldaki komsuyla birlestir */
    if (prev && (char *)prev + sizeof(struct header) + prev->h.size == (char *)b) {
        prev->h.size += sizeof(struct header) + b->h.size;
        prev->next = b->next;
    }
}

static bool grow(size_t need) {
    size_t pages = ALIGN_UP(need + sizeof(struct header), PAGE_SIZE) / PAGE_SIZE;
    if (pages < GROW_PAGES) pages = GROW_PAGES;
    uint64_t phys = pmm_alloc_pages(pages);
    if (!phys) return false;
    memset(phys_to_virt(phys), 0, pages * PAGE_SIZE);   /* eski icerik kalmasin */
    struct free_block *b = phys_to_virt(phys);
    b->h.size = pages * PAGE_SIZE - sizeof(struct header);
    total_bytes += pages * PAGE_SIZE;
    insert_free(b);
    return true;
}

void heap_init(void) {
    grow(0);
}

void *kmalloc(size_t size) {
    if (size == 0) return NULL;
    size = ALIGN_UP(size < MIN_PAYLOAD ? MIN_PAYLOAD : size, 16);
    spin_lock_irqsave(&lock);

    for (int attempt = 0; attempt < 2; attempt++) {
        struct free_block *prev = NULL, *cur = free_list;
        for (; cur; prev = cur, cur = cur->next) {
            if (cur->h.size < size) continue;
            struct free_block *rest_link = cur->next;
            if (cur->h.size >= size + sizeof(struct header) + MIN_PAYLOAD) {
                /* blogu bol: kalan kisim yeni bir bos blok olur */
                struct free_block *rest = (struct free_block *)((char *)cur + sizeof(struct header) + size);
                rest->h.size  = cur->h.size - size - sizeof(struct header);
                rest->h.magic = MAGIC_FREE;
                rest->next    = cur->next;
                rest_link     = rest;
                cur->h.size   = size;
            }
            if (prev) prev->next = rest_link; else free_list = rest_link;
            cur->h.magic = MAGIC_USED;
            used_bytes += cur->h.size + sizeof(struct header);
            spin_unlock_irqrestore(&lock);
            return (char *)cur + sizeof(struct header);
        }
        if (!grow(size)) break;
    }
    spin_unlock_irqrestore(&lock);
    return NULL;
}

void *kzalloc(size_t size) {
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void *ptr) {
    if (!ptr) return;
    struct free_block *b = (struct free_block *)((char *)ptr - sizeof(struct header));
    spin_lock_irqsave(&lock);
    if (b->h.magic == MAGIC_FREE) panic("kfree: blok iki kez serbest bırakıldı (%p)", ptr);
    if (b->h.magic != MAGIC_USED) panic("kfree: bozuk yığın bloğu (%p)", ptr);
    used_bytes -= b->h.size + sizeof(struct header);
    insert_free(b);
    spin_unlock_irqrestore(&lock);
}

size_t heap_total_bytes(void) { return total_bytes; }
size_t heap_used_bytes(void)  { return used_bytes; }
