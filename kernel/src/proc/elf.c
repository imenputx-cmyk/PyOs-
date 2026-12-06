#include <elf.h>
#include <vmm.h>
#include <pmm.h>
#include <mm.h>
#include <process.h>
#include <string.h>

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Elf64_Phdr;

#define PT_LOAD 1
#define PF_X    1
#define PF_W    2

bool elf_load(uint64_t *pml4, const void *data, size_t size, uint64_t *entry, const char **error) {
    const Elf64_Ehdr *eh = data;
    if (size < sizeof *eh || memcmp(eh->e_ident, "\x7f" "ELF", 4) != 0) { *error = "ELF dosyası değil"; return false; }
    if (eh->e_ident[4] != 2 || eh->e_machine != 62) { *error = "x86_64 programı değil"; return false; }
    if (eh->e_type != 2) { *error = "çalıştırılabilir (ET_EXEC) değil"; return false; }
    if (eh->e_phoff + (uint64_t)eh->e_phnum * sizeof(Elf64_Phdr) > size) { *error = "bozuk başlık"; return false; }

    const Elf64_Phdr *ph = (const Elf64_Phdr *)((const uint8_t *)data + eh->e_phoff);
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD || ph[i].p_memsz == 0) continue;
        uint64_t va = ph[i].p_vaddr, memsz = ph[i].p_memsz, filesz = ph[i].p_filesz;
        if (va + memsz < va || va + memsz > USER_STACK_TOP - USER_STACK_PAGES * PAGE_SIZE ||
            filesz > memsz || ph[i].p_offset + filesz > size) {
            *error = "geçersiz bölüm adresi"; return false;
        }

        /* Bolumun kapladigi her sayfa icin bellek ayir ve esle. */
        for (uint64_t page = ALIGN_DOWN(va, PAGE_SIZE); page < va + memsz; page += PAGE_SIZE) {
            uint64_t *pte = vmm_get_pte(pml4, page);
            if (pte && (*pte & PTE_PRESENT)) {        /* iki bolum ayni sayfayi paylasiyor */
                if (ph[i].p_flags & PF_W) *pte |= PTE_WRITE;
                if (ph[i].p_flags & PF_X) *pte &= ~PTE_NX;
                continue;
            }
            uint64_t phys = pmm_alloc_page();
            if (!phys) { *error = "bellek yetmedi"; return false; }
            memset(phys_to_virt(phys), 0, PAGE_SIZE);
            uint64_t flags = PTE_USER | ((ph[i].p_flags & PF_W) ? PTE_WRITE : 0)
                                      | ((ph[i].p_flags & PF_X) ? 0 : PTE_NX);
            vmm_map(pml4, page, phys, flags);
        }

        /* Dosyadaki icerigi sayfa sayfa kopyala (geri kalani sifir: .bss). */
        const uint8_t *src = (const uint8_t *)data + ph[i].p_offset;
        for (uint64_t done = 0; done < filesz; ) {
            uint64_t v = va + done;
            uint64_t chunk = PAGE_SIZE - (v & (PAGE_SIZE - 1));
            if (chunk > filesz - done) chunk = filesz - done;
            memcpy(phys_to_virt(vmm_translate(pml4, v)), src + done, chunk);
            done += chunk;
        }
    }
    *entry = eh->e_entry;
    return true;
}
