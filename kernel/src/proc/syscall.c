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
    default:            r->rax = (uint64_t)-E_NOSYS; break;
    }
    interrupts_disable();
    return r;
}

void syscall_init(void) {
    interrupt_register(VEC_SYSCALL, on_syscall);
}
