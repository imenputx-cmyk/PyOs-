#include <memobj.h>
#include <pmm.h>
#include <mm.h>
#include <heap.h>
#include <string.h>

struct memobj *memobj_create(uint64_t bytes, bool contiguous) {
    if (bytes == 0 || bytes > MEMOBJ_MAX_BYTES) return NULL;
    uint32_t pages = (uint32_t)(ALIGN_UP(bytes, PAGE_SIZE) / PAGE_SIZE);
    struct memobj *m = kzalloc(sizeof *m + pages * sizeof(uint64_t));
    if (!m) return NULL;
    m->refs = 1;
    m->pages = pages;
    m->contiguous = contiguous;
    if (contiguous) {
        uint64_t base = pmm_alloc_pages(pages);
        if (!base) { kfree(m); return NULL; }
        for (uint32_t i = 0; i < pages; i++) m->phys[i] = base + i * PAGE_SIZE;
    } else {
        for (uint32_t i = 0; i < pages; i++) {
            m->phys[i] = pmm_alloc_page();
            if (!m->phys[i]) {
                for (uint32_t j = 0; j < i; j++) pmm_free_page(m->phys[j]);
                kfree(m);
                return NULL;
            }
        }
    }
    for (uint32_t i = 0; i < pages; i++) memset(phys_to_virt(m->phys[i]), 0, PAGE_SIZE);
    return m;
}

void memobj_ref(struct memobj *m) { __atomic_add_fetch(&m->refs, 1, __ATOMIC_ACQ_REL); }

void memobj_unref(struct memobj *m) {
    if (__atomic_sub_fetch(&m->refs, 1, __ATOMIC_ACQ_REL) != 0) return;
    if (m->contiguous) pmm_free_pages(m->phys[0], m->pages);
    else for (uint32_t i = 0; i < m->pages; i++) pmm_free_page(m->phys[i]);
    kfree(m);
}
