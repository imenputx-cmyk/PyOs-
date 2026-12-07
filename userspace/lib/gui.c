/* gui.c - Pencere sunucusunun istemci tarafi. */
#include <gui.h>

#define MAX_WINDOWS 16

static int server = -1;          /* "pencere" sunucusu */
static int events = -1;          /* bizim olay portumuz */
static struct gui_window *windows[MAX_WINDOWS];

int gui_port(void) { return events; }

int gui_init(void) {
    if (server >= 0) return 0;
    server = name_wait("pencere", 3000);
    if (server < 0) return server;
    events = port_create();
    if (events < 0) return events;
    struct ipc_msg m, r;
    msg_init(&m, GUI_CONNECT);
    m.cap = events;                              /* sunucu bu porta olay gonderecek */
    int err = ipc_call(server, &m, &r);
    if (err < 0) return err;
    return (int)r.arg[0];
}

void gui_screen(int *w, int *h) {
    struct ipc_msg m, r;
    msg_init(&m, GUI_SCREEN);
    if (ipc_call(server, &m, &r) < 0) { *w = 800; *h = 600; return; }
    *w = (int)r.arg[0]; *h = (int)r.arg[1];
}

static int alloc_pixels(struct gui_window *win, int w, int h) {
    int mh = mem_create((size_t)w * h * 4, 0);
    if (mh < 0) return mh;
    uint32_t *px = mem_map(mh);
    if ((long)px < 0) { handle_close(mh); return (int)(long)px; }
    win->memh = mh; win->px = px; win->w = w; win->h = h;
    gfx_init(&win->c, px, w, h, w);
    gfx_fill(&win->c, 0, 0, w, h, TH_BG);
    return 0;
}

static void free_pixels(struct gui_window *win) {
    mem_unmap(win->px);
    handle_close(win->memh);
}

struct gui_window *gui_open(const char *title, int w, int h, int flags) {
    if (gui_init() < 0 || w <= 0 || h <= 0 || w > GUI_MAX_W || h > GUI_MAX_H) return NULL;
    int slot = -1;
    for (int i = 0; i < MAX_WINDOWS; i++) if (!windows[i]) { slot = i; break; }
    if (slot < 0) return NULL;
    struct gui_window *win = calloc(1, sizeof *win);
    if (!win || alloc_pixels(win, w, h) < 0) { free(win); return NULL; }

    struct ipc_msg m, r;
    msg_init(&m, GUI_CREATE);
    m.cap = win->memh;
    m.arg[0] = w; m.arg[1] = h; m.arg[2] = flags;
    strncpy_safe((char *)m.data, title, IPC_DATA_MAX);
    m.length = (uint32_t)strlen((char *)m.data) + 1;
    if (ipc_call(server, &m, &r) < 0 || r.arg[0] < 0) { free_pixels(win); free(win); return NULL; }
    win->id = (int)r.arg[0];
    windows[slot] = win;
    return win;
}

void gui_close(struct gui_window *win) {
    if (!win) return;
    struct ipc_msg m, r;
    msg_init(&m, GUI_DESTROY);
    m.arg[0] = win->id;
    ipc_call(server, &m, &r);
    for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i] == win) windows[i] = NULL;
    free_pixels(win);
    free(win);
}

void gui_title(struct gui_window *win, const char *title) {
    struct ipc_msg m;
    msg_init(&m, GUI_TITLE);
    m.arg[0] = win->id;
    strncpy_safe((char *)m.data, title, IPC_DATA_MAX);
    m.length = (uint32_t)strlen((char *)m.data) + 1;
    port_send(server, &m);
}

void gui_update(struct gui_window *win, int x, int y, int w, int h) {
    struct rect r = rect_intersect(rect_make(x, y, w, h), rect_make(0, 0, win->w, win->h));
    if (rect_empty(r)) return;
    struct ipc_msg m;
    msg_init(&m, GUI_UPDATE);
    m.arg[0] = win->id; m.arg[1] = r.x; m.arg[2] = r.y;
    m.arg[3] = (int64_t)((uint64_t)(uint32_t)r.w | ((uint64_t)(uint32_t)r.h << 32));
    port_send(server, &m);                       /* cevap beklemeden: kuyruk doluysa bekler */
}

void gui_flush(struct gui_window *win) { gui_update(win, 0, 0, win->w, win->h); }

int gui_resize(struct gui_window *win, int w, int h) {
    if (w < 64) w = 64;
    if (h < 32) h = 32;
    if (w > GUI_MAX_W || h > GUI_MAX_H) return -E_INVAL;
    struct gui_window old = *win;
    int err = alloc_pixels(win, w, h);
    if (err < 0) return err;
    struct ipc_msg m, r;
    msg_init(&m, GUI_RESIZE);
    m.cap = win->memh;
    m.arg[0] = win->id; m.arg[1] = w; m.arg[2] = h;
    err = ipc_call(server, &m, &r);
    if (err < 0 || r.arg[0] < 0) {               /* olmadi: eskisine don */
        free_pixels(win);
        *win = old;
        return err < 0 ? err : (int)r.arg[0];
    }
    free_pixels(&old);
    return 0;
}

void gui_timer(int ms, int period_ms) { timer_set(events, (uint64_t)ms, (uint64_t)period_ms); }

static struct gui_window *find(int id) {
    for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i] && windows[i]->id == id) return windows[i];
    return NULL;
}

static void decode(struct ipc_msg *m, struct gui_event *ev) {
    memset(ev, 0, sizeof *ev);
    ev->msg = *m;
    switch (m->type) {
    case GUI_EV_KEY:
        ev->key = (uint32_t)m->arg[1]; ev->mods = (int)m->arg[2]; ev->pressed = m->arg[3] != 0;
        break;
    case GUI_EV_MOUSE: {
        uint32_t p = (uint32_t)m->arg[3];
        ev->x = (int)m->arg[1]; ev->y = (int)m->arg[2];
        ev->buttons = p & 0xFF; ev->kind = (p >> 8) & 0xFF; ev->clicks = (p >> 16) & 0xFF;
        ev->wheel = (int8_t)(p >> 24);
        break;
    }
    case GUI_EV_RESIZE: ev->w = (int)m->arg[1]; ev->h = (int)m->arg[2]; break;
    case GUI_EV_FOCUS:  ev->focus = m->arg[1] != 0; break;
    case GUI_EV_CLOSE:  break;
    case IPC_TYPE_TIMER: ev->type = GUI_EV_TIMER; return;
    default: ev->type = GUI_EV_OTHER; return;
    }
    ev->type = (int)m->type;
    ev->win = find((int)m->arg[0]);
    if (ev->type == GUI_EV_FOCUS && ev->win) ev->win->focused = ev->focus;
}

int gui_wait(struct gui_event *ev) {
    struct ipc_msg m;
    int err = port_recv(events, &m);
    if (err < 0) return err;
    decode(&m, ev);
    return 0;
}

int gui_poll(struct gui_event *ev) {
    struct ipc_msg m;
    int err = port_recv_nb(events, &m);
    if (err < 0) return err;
    decode(&m, ev);
    return 0;
}

/* ---- Yardimcilar ---- */

void gui_button(struct canvas *c, struct rect r, const char *label, bool hover, bool primary) {
    uint32_t bg = primary ? (hover ? RGB(0x74, 0x9e, 0xff) : TH_ACCENT) : (hover ? RGB(0x40, 0x46, 0x54) : RGB(0x33, 0x38, 0x44));
    gfx_round(c, r.x, r.y, r.w, r.h, 6, bg);
    int tw = gfx_text_width(label);
    gfx_text(c, r.x + (r.w - tw) / 2, r.y + (r.h - FONT_H) / 2, label, primary ? RGB(0xff, 0xff, 0xff) : TH_TEXT);
}

bool gui_ctrl(const struct gui_event *ev, char letter) {
    if (ev->type != GUI_EV_KEY || !ev->pressed || !(ev->mods & MOD_CTRL)) return false;
    return ev->key == (uint32_t)letter || ev->key == (uint32_t)(letter - 'a' + 'A');
}

int gui_set_mode(int w, int h) {
    if (gui_init() < 0) return -E_PIPE;
    struct ipc_msg m, r;
    msg_init(&m, GUI_SET_MODE);
    m.arg[0] = w; m.arg[1] = h;
    int err = ipc_call(server, &m, &r);
    return err < 0 ? err : (int)r.arg[0];
}

/* ---- Pano ---- */

int gui_clip_set(const char *text, size_t len) {
    if (gui_init() < 0) return -E_PIPE;
    if (len > GUI_CLIP_MAX) len = GUI_CLIP_MAX;
    struct ipc_msg m, r;
    msg_init(&m, GUI_CLIP_SET);
    m.arg[0] = (int64_t)len;
    int mh = -1;
    if (len) {
        mh = mem_create(len, 0);
        if (mh < 0) return mh;
        char *p = mem_map(mh);
        if ((long)p < 0) { handle_close(mh); return (int)(long)p; }
        memcpy(p, text, len);
        mem_unmap(p);
        m.cap = mh;
    }
    int err = ipc_call(server, &m, &r);
    if (mh >= 0) handle_close(mh);
    return err < 0 ? err : (int)r.arg[0];
}

char *gui_clip_get(size_t *len) {
    *len = 0;
    if (gui_init() < 0) return NULL;
    struct ipc_msg m, r;
    msg_init(&m, GUI_CLIP_GET);                  /* once boyut */
    if (ipc_call(server, &m, &r) < 0 || r.arg[0] <= 0) return NULL;
    size_t n = (size_t)r.arg[0];
    int mh = mem_create(n, 0);
    if (mh < 0) return NULL;
    msg_init(&m, GUI_CLIP_GET);
    m.cap = mh;
    char *out = NULL;
    if (ipc_call(server, &m, &r) == 0 && r.arg[0] > 0) {
        if ((size_t)r.arg[0] < n) n = (size_t)r.arg[0];
        char *p = mem_map(mh);
        if ((long)p >= 0) {
            out = malloc(n + 1);
            if (out) { memcpy(out, p, n); out[n] = 0; *len = n; }
            mem_unmap(p);
        }
    }
    handle_close(mh);
    return out;
}
