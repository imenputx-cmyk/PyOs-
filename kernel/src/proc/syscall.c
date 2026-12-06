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
    struct process *child = process_spawn(m->name, m->data, m->size, NULL, &err);
    return child ? (int64_t)child->pid : -E_NOMEM;
}

static int64_t sys_wait(uint64_t pid) {
    while (process_alive(pid)) thread_sleep_ms(5);
    return 0;
}

static struct regs *on_syscall(struct regs *r) {
    /* Sistem cagrisi sirasinda diger kesmeler gelebilsin (orn. klavye). */
    interrupts_enable();
    uint64_t a1 = r->rdi, a2 = r->rsi, a3 = r->rdx;

    switch (r->rax) {
    case SYS_EXIT:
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
    default:            r->rax = (uint64_t)-E_NOSYS; break;
    }
    interrupts_disable();
    return r;
}

void syscall_init(void) {
    interrupt_register(VEC_SYSCALL, on_syscall);
}
