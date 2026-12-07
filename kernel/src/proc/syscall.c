#include <syscall.h>
#include <pyos/syscalls.h>
#include <interrupts.h>
#include <process.h>
#include <sched.h>
#include <timer.h>
#include <smp.h>
#include <vmm.h>
#include <kprintf.h>
#include <cpu.h>
#include <io.h>
#include <ipc.h>
#include <modules.h>
#include <string.h>
#include <memobj.h>
#include <mm.h>
#include <pci.h>
#include <smp.h>
#include <heap.h>
#include <rtc.h>
#include <fb.h>
#include <random.h>

static int64_t sys_write(int64_t fd, uint64_t buf, uint64_t len) {
    if (fd != 1 && fd != 2) return -E_BADF;
    struct process *p = process_current();
    /* Kullanici bize cekirdek bellegini ya da eslenmemis bir adresi verebilir:
     * dokunmadan once mutlaka kontrol et! */
    if (!vmm_user_range_ok(p->pml4, buf, len, false)) return -E_FAULT;

    char chunk[256];
    for (uint64_t done = 0; done < len; ) {
        uint64_t n = len - done < sizeof chunk ? len - done : sizeof chunk;
        for (uint64_t i = 0; i < n; i++) chunk[i] = ((const char *)buf)[done + i];
        kwrite(chunk, n);
        done += n;
    }
    return (int64_t)len;
}

/* ---- Kullanici belleginden guvenli kopyalama ---- */

static bool copy_from_user(void *dst, uint64_t src, size_t len) {
    if (!vmm_user_range_ok(process_current()->pml4, src, len, false)) return false;
    memcpy(dst, (const void *)src, len);
    return true;
}

static bool copy_to_user(uint64_t dst, const void *src, size_t len) {
    if (!vmm_user_range_ok(process_current()->pml4, dst, len, true)) return false;
    memcpy((void *)dst, src, len);
    return true;
}

static int64_t sys_port_send(int64_t h, uint64_t umsg, int64_t flags) {
    struct ipc_msg m;
    if (!copy_from_user(&m, umsg, sizeof m)) return -E_FAULT;
    struct process *p = process_current();
    return ipc_send(&p->handles, (int)h, &m, (int)flags, p->pid);
}

static int64_t sys_port_recv(int64_t h, uint64_t umsg, int64_t flags) {
    struct process *p = process_current();
    /* Once yazilabilir mi bak: mesaji aldiktan sonra kopyalayamazsak kaybolurdu. */
    if (!vmm_user_range_ok(p->pml4, umsg, sizeof(struct ipc_msg), true)) return -E_FAULT;
    struct ipc_msg m;
    int err = ipc_recv(&p->handles, (int)h, &m, (int)flags);
    if (err) return err;
    if (!copy_to_user(umsg, &m, sizeof m)) return -E_FAULT;
    return 0;
}

static int64_t sys_port_call(int64_t h, uint64_t umsg, int64_t reply_h) {
    struct process *p = process_current();
    struct ipc_msg m;
    if (!vmm_user_range_ok(p->pml4, umsg, sizeof m, true)) return -E_FAULT;
    if (!copy_from_user(&m, umsg, sizeof m)) return -E_FAULT;
    int err = ipc_call(&p->handles, (int)h, &m, (int)reply_h, p->pid);
    if (err) return err;
    return copy_to_user(umsg, &m, sizeof m) ? 0 : -E_FAULT;
}

static int64_t sys_port_reply_wait(int64_t reply_h, uint64_t umsg, int64_t recv_h) {
    struct process *p = process_current();
    struct ipc_msg m;
    if (!vmm_user_range_ok(p->pml4, umsg, sizeof m, true)) return -E_FAULT;
    if (!copy_from_user(&m, umsg, sizeof m)) return -E_FAULT;
    int err = ipc_reply_wait(&p->handles, (int)reply_h, &m, (int)recv_h, p->pid);
    if (err) return err;
    return copy_to_user(umsg, &m, sizeof m) ? 0 : -E_FAULT;
}

/* G/C portlari: sadece bu surece acikca verilmis araliktakiler. */
static bool io_allowed(uint64_t port, uint64_t width) {
    struct spawn_opts *o = &process_current()->perms;
    return (width == 1 || width == 2 || width == 4) &&
           port >= o->io_base && port + width <= (uint64_t)o->io_base + o->io_count;
}

static int64_t sys_io_in(uint64_t port, uint64_t width) {
    if (!io_allowed(port, width)) return -E_PERM;
    uint16_t pt = (uint16_t)port;
    if (width == 1) return inb(pt);
    if (width == 2) { uint16_t v; __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(pt)); return v; }
    uint32_t v; __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(pt)); return v;
}

static int64_t sys_io_out(uint64_t port, uint64_t width, uint64_t value) {
    if (!io_allowed(port, width)) return -E_PERM;
    uint16_t pt = (uint16_t)port;
    if (width == 1) outb(pt, (uint8_t)value);
    else if (width == 2) __asm__ volatile ("outw %0, %1" : : "a"((uint16_t)value), "Nd"(pt));
    else __asm__ volatile ("outl %0, %1" : : "a"((uint32_t)value), "Nd"(pt));
    return 0;
}

static int64_t sys_irq_bind(uint64_t irq, int64_t h) {
    struct process *p = process_current();
    if (irq >= 16 || !(p->perms.irq_mask & (1u << irq))) return -E_PERM;
    return ipc_irq_bind(&p->handles, (uint8_t)irq, (int)h);
}

static int64_t sys_spawn(uint64_t uname, uint64_t len) {
    char name[32];
    if (len == 0 || len >= sizeof name) return -E_INVAL;
    if (!copy_from_user(name, uname, len)) return -E_FAULT;
    name[len] = '\0';
    const struct module *m = module_find(name);
    if (!m) return -E_NOENT;
    const char *err;
    struct process *child = process_spawn(m->name, m->data, m->size, NULL, NULL, 0, &err);
    return child ? (int64_t)child->pid : -E_NOMEM;
}

static int64_t sys_wait(uint64_t pid) {
    if (pid == process_current()->pid) return -E_INVAL;
    return process_wait(pid);
}

/* ---- Programi kullanicinin bellegindeki ELF'ten baslat (diskten okunmus) ---- */
static int64_t sys_spawn_elf(uint64_t ureq) {
    struct spawn_req req;
    if (!copy_from_user(&req, ureq, sizeof req)) return -E_FAULT;
    char name[32];
    if (req.name_len == 0 || req.name_len >= sizeof name) return -E_INVAL;
    if (!copy_from_user(name, req.name, req.name_len)) return -E_FAULT;
    name[req.name_len] = '\0';
    if (req.args_len > SPAWN_ARGS_MAX || req.elf_size == 0 || req.elf_size > 64ull * 1024 * 1024) return -E_INVAL;
    char *args = NULL;
    if (req.args_len) {
        args = kmalloc(req.args_len);
        if (!args) return -E_NOMEM;
        if (!copy_from_user(args, req.args, req.args_len)) { kfree(args); return -E_FAULT; }
    }
    /* ELF'i kopyalamadan, cagiranin adres alanindan okuyarak yukle. */
    if (!vmm_user_range_ok(process_current()->pml4, req.elf, req.elf_size, false)) { kfree(args); return -E_FAULT; }
    const char *err;
    struct process *child = process_spawn(name, (const void *)req.elf, req.elf_size, NULL, args, req.args_len, &err);
    kfree(args);
    return child ? (int64_t)child->pid : -E_NOEXEC;
}

/* ---- Paylasilan bellek ---- */
static int64_t sys_mem_create(uint64_t bytes, uint64_t flags) {
    struct process *p = process_current();
    bool contig = flags & MEM_CONTIGUOUS;
    if (contig && !p->perms.dma) return -E_PERM;
    struct memobj *m = memobj_create(bytes, contig);
    if (!m) return bytes == 0 || bytes > MEMOBJ_MAX_BYTES ? -E_INVAL : -E_NOMEM;
    int h = ipc_mem_insert(&p->handles, m);
    if (h < 0) memobj_unref(m);
    return h;
}

static int64_t sys_mem_map(int64_t h) {
    struct process *p = process_current();
    struct memobj *m = ipc_mem_get(&p->handles, (int)h);
    if (!m) return -E_BADF;
    return process_map_mem(p, m);           /* referansi esleme devralir */
}

static int64_t sys_mem_phys(int64_t h, uint64_t off) {
    struct process *p = process_current();
    if (!p->perms.dma) return -E_PERM;
    struct memobj *m = ipc_mem_get(&p->handles, (int)h);
    if (!m) return -E_BADF;
    int64_t r = off < (uint64_t)m->pages * PAGE_SIZE ? (int64_t)(m->phys[off / PAGE_SIZE] + off % PAGE_SIZE) : -E_INVAL;
    memobj_unref(m);
    return r;
}

static int64_t sys_mem_size(int64_t h) {
    struct memobj *m = ipc_mem_get(&process_current()->handles, (int)h);
    if (!m) return -E_BADF;
    int64_t r = (int64_t)m->pages * PAGE_SIZE;
    memobj_unref(m);
    return r;
}

static int64_t sys_entropy(uint64_t ubuf, uint64_t len) {
    uint8_t tmp[ENTROPY_MAX];
    if (len > ENTROPY_MAX) len = ENTROPY_MAX;
    size_t n = entropy_get(tmp, len);
    return copy_to_user(ubuf, tmp, n) ? (int64_t)n : -E_FAULT;
}

static int64_t sys_fb_info(uint64_t ubuf) {
    struct fb_info in = { fb_width(), fb_height(), fb_stride(), 32 };
    return copy_to_user(ubuf, &in, sizeof in) ? 0 : -E_FAULT;
}

/* ---- PCI aygiti (sadece surucuye verilen) ---- */
static int64_t sys_mmio_map(uint64_t phys, uint64_t size) {
    struct process *p = process_current();
    struct pci_device *d = p->perms.pci;
    if (!d || size == 0) return -E_PERM;
    for (int i = 0; i < PCI_BAR_COUNT; i++) {
        struct pci_info *in = &d->info;
        if (in->bar_io[i] || !in->bar_size[i]) continue;
        if (phys >= in->bar[i] && phys + size <= in->bar[i] + in->bar_size[i] && phys + size > phys)
            return process_map_mmio(p, phys, size);
    }
    return -E_PERM;
}

static int64_t sys_pci_info(uint64_t ubuf) {
    struct pci_device *d = process_current()->perms.pci;
    if (!d) return -E_PERM;
    return copy_to_user(ubuf, &d->info, sizeof d->info) ? 0 : -E_FAULT;
}

static bool pci_off_ok(uint64_t off, uint64_t width) {
    return (width == 1 || width == 2 || width == 4) && off + width <= 256 && (off & (width - 1)) == 0;
}

static int64_t sys_pci_read(uint64_t off, uint64_t width) {
    struct pci_device *d = process_current()->perms.pci;
    if (!d) return -E_PERM;
    if (!pci_off_ok(off, width)) return -E_INVAL;
    return pci_read(d, (uint8_t)off, (uint8_t)width);
}

static int64_t sys_pci_write(uint64_t off, uint64_t width, uint64_t value) {
    struct pci_device *d = process_current()->perms.pci;
    if (!d) return -E_PERM;
    if (!pci_off_ok(off, width)) return -E_INVAL;
    if (off >= 0x10 && off < 0x28) return -E_PERM;      /* BAR'lar: adresleri degistirmek yasak */
    pci_write(d, (uint8_t)off, (uint8_t)width, (uint32_t)value);
    return 0;
}

static int64_t sys_irq_bind_msi(int64_t h) {
    struct process *p = process_current();
    struct pci_device *d = p->perms.pci;
    if (!d) return -E_PERM;
    if (!d->info.has_msi) return -E_NOSYS;
    if (d->msi_slot < 0) {                              /* surucu yeniden baslarsa ayni yuva */
        int slot = ipc_msi_alloc();
        if (slot < 0) return slot;
        d->msi_slot = slot;
    }
    int err = ipc_msi_bind(&p->handles, d->msi_slot, (int)h);
    if (err) return err;
    uint8_t vec = (uint8_t)(VEC_MSI_BASE + d->msi_slot - 16);
    int ok = pci_has_msi(d) ? pci_enable_msi(d, vec, cpu_get(0)->lapic_id)
                            : pci_enable_msix(d, vec, cpu_get(0)->lapic_id);
    if (ok < 0) return -E_IO;
    return d->msi_slot;
}

static struct regs *on_syscall(struct regs *r) {
    /* Sistem cagrisi sirasinda diger kesmeler gelebilsin (orn. klavye). */
    interrupts_enable();
    uint64_t a1 = r->rdi, a2 = r->rsi, a3 = r->rdx;

    switch (r->rax) {
    case SYS_EXIT:
        process_current()->exit_code = (int)a1;
        interrupts_disable();
        return sched_exit_current(r);
    case SYS_WRITE:     r->rax = sys_write((int64_t)a1, a2, a3); break;
    case SYS_YIELD:     interrupts_disable(); r->rax = 0; return schedule(r);
    case SYS_SLEEP_MS: {
        interrupts_disable();
        r->rax = 0;
        struct thread *t = thread_current();
        t->wake_at = timer_ticks() + a1;
        t->state = THREAD_SLEEPING;
        return schedule(r);
    }
    case SYS_GETPID:    r->rax = process_current()->pid; break;
    case SYS_UPTIME_MS: r->rax = timer_ticks(); break;
    case SYS_CPU_ID:    r->rax = this_cpu()->id; break;

    case SYS_PORT_CREATE:  r->rax = ipc_port_create(&process_current()->handles); break;
    case SYS_PORT_SEND:    r->rax = sys_port_send((int64_t)a1, a2, (int64_t)a3); break;
    case SYS_PORT_RECV:    r->rax = sys_port_recv((int64_t)a1, a2, (int64_t)a3); break;
    case SYS_HANDLE_CLOSE: r->rax = ipc_close(&process_current()->handles, (int)a1); break;
    case SYS_PORT_ALIVE:   r->rax = ipc_port_alive(&process_current()->handles, (int)a1); break;
    case SYS_IRQ_BIND:     r->rax = sys_irq_bind(a1, (int64_t)a2); break;
    case SYS_IO_IN:        r->rax = sys_io_in(a1, a2); break;
    case SYS_IO_OUT:       r->rax = sys_io_out(a1, a2, a3); break;
    case SYS_SPAWN:        r->rax = sys_spawn(a1, a2); break;
    case SYS_WAIT:         r->rax = sys_wait(a1); break;
    case SYS_PORT_CALL:    r->rax = sys_port_call((int64_t)a1, a2, (int64_t)a3); break;
    case SYS_PORT_REPLY_WAIT: r->rax = sys_port_reply_wait((int64_t)a1, a2, (int64_t)a3); break;
    case SYS_SPAWN_ELF:    r->rax = sys_spawn_elf(a1); break;
    case SYS_MEM_CREATE:   r->rax = sys_mem_create(a1, a2); break;
    case SYS_MEM_MAP:      r->rax = sys_mem_map((int64_t)a1); break;
    case SYS_MEM_UNMAP:    r->rax = process_unmap(process_current(), a1); break;
    case SYS_MEM_PHYS:     r->rax = sys_mem_phys((int64_t)a1, a2); break;
    case SYS_MEM_SIZE:     r->rax = sys_mem_size((int64_t)a1); break;
    case SYS_MMIO_MAP:     r->rax = sys_mmio_map(a1, a2); break;
    case SYS_PCI_INFO:     r->rax = sys_pci_info(a1); break;
    case SYS_PCI_READ:     r->rax = sys_pci_read(a1, a2); break;
    case SYS_PCI_WRITE:    r->rax = sys_pci_write(a1, a2, a3); break;
    case SYS_IRQ_BIND_MSI: r->rax = sys_irq_bind_msi((int64_t)a1); break;
    case SYS_PROC_ALIVE:   r->rax = process_alive(a1); break;
    case SYS_TIME:         r->rax = (uint64_t)rtc_now(); break;
    case SYS_ENTROPY:      r->rax = sys_entropy(a1, a2); break;
    case SYS_TIMER:        r->rax = ipc_timer_set(&process_current()->handles, (int)a1, a2, a3); break;
    case SYS_FB_INFO:      r->rax = sys_fb_info(a1); break;
    case SYS_FB_MAP:       r->rax = process_map_fb(process_current()); break;
    case SYS_FB_MODE:      r->rax = process_fb_mode(process_current(), a1, a2); break;
    case SYS_KILL:         r->rax = process_kill(process_current(), a1); break;
    default:            r->rax = (uint64_t)-E_NOSYS; break;
    }
    interrupts_disable();
    return r;
}

void syscall_init(void) {
    interrupt_register(VEC_SYSCALL, on_syscall);
}
