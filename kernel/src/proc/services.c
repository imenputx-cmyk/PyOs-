#include <services.h>
#include <process.h>
#include <modules.h>
#include <sched.h>
#include <kprintf.h>
#include <console.h>
#include <ipc.h>

struct service {
    const char        *program;
    const char        *description;
    struct spawn_opts  opts;
    bool               restart;        /* cokerse yeniden baslat */
    uint64_t           pid;
    uint32_t           restarts;
};

static struct service services[] = {
    { "isimler", "isim sunucusu",   { .name_server = true },                         false, 0, 0 },
    { "klavye",  "klavye sürücüsü", { .io_base = 0x60, .io_count = 5, .irq_mask = 1u << 1 }, true, 0, 0 },
};
#define SERVICE_COUNT (sizeof services / sizeof services[0])

static bool start(struct service *s) {
    const struct module *m = module_find(s->program);
    if (!m) { klog(LOG_ERROR, "Servis programı bulunamadı: %s", s->program); return false; }
    const char *err;
    struct process *p = process_spawn(m->name, m->data, m->size, &s->opts, &err);
    if (!p) { klog(LOG_ERROR, "%s başlatılamadı: %s", s->program, err); return false; }
    s->pid = p->pid;
    return true;
}

static void supervisor(void *arg) {
    (void)arg;
    uint64_t seen = 0;
    for (;;) {
        process_wait_any_exit(&seen);  /* bir surec bitene kadar uyu, sonra servisleri kontrol et */
        for (size_t i = 0; i < SERVICE_COUNT; i++) {
            struct service *s = &services[i];
            if (!s->pid || process_alive(s->pid)) continue;
            if (!s->restart) {
                klog(LOG_ERROR, "%s (%s) durdu; yeniden başlatılamaz", s->program, s->description);
                s->pid = 0;
                continue;
            }
            klog(LOG_WARN, "%s (%s) çöktü, yeniden başlatılıyor...", s->program, s->description);
            s->restarts++;
            if (start(s)) klog(LOG_OK, "%s yeniden çalışıyor (süreç %lu)", s->program, s->pid);
            else s->pid = 0;
        }
    }
}

void services_start(void) {
    for (size_t i = 0; i < SERVICE_COUNT; i++) {
        if (start(&services[i]))
            klog(LOG_OK, "%s başladı: %s (süreç %lu)", services[i].description, services[i].program, services[i].pid);
    }
    thread_create_kernel("gözetmen", supervisor, NULL);
}

size_t services_snapshot(struct service_info *out, size_t max) {
    size_t n = 0;
    for (size_t i = 0; i < SERVICE_COUNT && n < max; i++, n++)
        out[n] = (struct service_info){ services[i].program, services[i].pid, services[i].restarts };
    return n;
}
