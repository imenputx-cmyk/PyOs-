#include <modules.h>
#include <limine.h>
#include <string.h>

#define MAX_MODULES 64

static struct module mods[MAX_MODULES];
static size_t        count;

static const char *basename(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

void modules_init(struct limine_module_response *resp) {
    if (!resp) return;
    for (uint64_t i = 0; i < resp->module_count && count < MAX_MODULES; i++) {
        struct limine_file *f = resp->modules[i];
        mods[count++] = (struct module){ basename(f->path), f->address, f->size };
    }
}

size_t module_count(void) { return count; }
const struct module *module_get(size_t i) { return i < count ? &mods[i] : NULL; }

const struct module *module_find(const char *name) {
    for (size_t i = 0; i < count; i++) if (strcmp(mods[i].name, name) == 0) return &mods[i];
    return NULL;
}
