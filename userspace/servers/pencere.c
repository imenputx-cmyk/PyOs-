/* pencere - PyOs ++ pencere sunucusu (masaustu).
 *
 * Ekranin sahibi bu programdir. Gorevleri:
 *   - Uygulamalarin pencerelerini (paylasilan bellekteki piksellerini) ust uste
 *     dizip ekrana kopyalamak ("compositing"). Sadece degisen dikdortgenler
 *     ("hasar", damage) yeniden cizilir.
 *   - Pencere cercevesi, baslik cubugu ve dugmeleri, golge, gorev cubugu,
 *     baslat menusu, masaustu simgeleri, saat ve fare imlecini cizmek.
 *   - Klavye ve fare olaylarini dogru pencereye gondermek: tuslar odaktaki
 *     pencereye, fare olaylari imlecin altindakine gider.
 *   - Pencereyi tasima, boyutlandirma, kucultme, buyutme.
 *
 * Her sey tek bir porttan gelir: uygulama istekleri, surucunun tus/fare
 * olaylari ve saniyede bir dolan zamanlayici. */
#include <gui.h>
#include <pyos/time.h>

#define MAX_WIN      32
#define MAX_CLIENTS  32
#define TITLE_H      GUI_TITLE_H
#define BAR_H        GUI_TASKBAR_H
#define SHADOW       5
#define BTN_W        30
#define GRIP         14
#define MAX_DAMAGE   48

/* ---- Ekran ---- */
static int        W, H, desk_h;          /* desk_h: gorev cubugu haric yukseklik */
static uint32_t  *fb;                    /* ekran bellegi */
static int        fb_stride;             /* piksel cinsinden */
static uint32_t  *back, *wallpaper;
static struct canvas bc;                 /* arka tampon tuvali */

/* ---- Istemciler ve pencereler ---- */
struct client { bool used, dead; long pid; int port; };

struct win {
    bool      used, minimized, resizable, maximized;
    int       id;
    struct client *cl;
    int       x, y, w, h;                /* icerik alani (ekran koordinati) */
    uint32_t *px;
    int       memh;
    char      title[64];
    struct rect restore;                 /* buyutmeden onceki konum ve boyut */
    bool      move_pending;              /* yeniden boyutlaninca tasinacak */
    int       pend_x, pend_y;
};

static struct client clients[MAX_CLIENTS];
static struct win    wins[MAX_WIN];
static int  zorder[MAX_WIN], zcount;     /* alttan uste pencere sirasi */
static int  focus = -1;                  /* odaktaki pencere (wins indeksi) */
static int  next_id = 1;
static int  srv, kbd = -1;

/* ---- Fare durumu ---- */
static int  mx, my, mbuttons;            /* imlec ve basili dugmeler */
static int  drag = -1, drag_dx, drag_dy; /* tasinan pencere */
static int  sizing = -1;                 /* boyutlanan pencere */
static struct rect size_box;             /* boyutlandirma cercevesi */
static int  capture = -1;                /* dugme basiliyken olaylari alan pencere */
static int  hover = -1;                  /* imlecin ustunde oldugu pencere (icerik) */
static long last_click_ms;
static int  last_click_x, last_click_y, click_count;

/* ---- Masaustu ---- */
struct app { const char *label, *program; };
static const struct app apps[] = {
    { "Terminal",    "terminal" },
    { "Dosyalar",    "dosyalar" },
    { "Not Defteri", "editor"   },
    { "Yılan",       "yilan"    },
    { "Ekran",       "ekran"    },
};
#define APP_COUNT ((int)(sizeof apps / sizeof apps[0]))
static bool menu_open;
static int  menu_hover = -1;
static int  icon_selected = -1;
static int  bar_hover = -1;              /* gorev cubugunda imlecin ustundeki oge */
static char clock_text[32];

/* ---- Hasar listesi ---- */
static struct rect damage[MAX_DAMAGE];
static int ndamage;

static void add_damage(struct rect r) {
    r = rect_intersect(r, rect_make(0, 0, W, H));
    if (rect_empty(r)) return;
    for (int i = 0; i < ndamage; i++) {          /* zaten kapsanan ya da kapsayan */
        struct rect u = rect_union(damage[i], r);
        if (u.w * u.h <= damage[i].w * damage[i].h + r.w * r.h) { damage[i] = u; return; }
    }
    if (ndamage == MAX_DAMAGE) {                 /* liste doldu: hepsini birlestir */
        for (int i = 1; i < ndamage; i++) damage[0] = rect_union(damage[0], damage[i]);
        ndamage = 1;
        damage[0] = rect_union(damage[0], r);
        return;
    }
    damage[ndamage++] = r;
}

/* ---- Pencere geometrisi ---- */
static struct rect frame_of(const struct win *w) {
    return rect_make(w->x - 1, w->y - TITLE_H - 1, w->w + 2, w->h + TITLE_H + 2);
}
static struct rect bounds_of(const struct win *w) {     /* golge dahil */
    struct rect f = frame_of(w);
    return rect_make(f.x, f.y, f.w + SHADOW, f.h + SHADOW);
}
static struct rect title_of(const struct win *w) {
    return rect_make(w->x - 1, w->y - TITLE_H - 1, w->w + 2, TITLE_H + 1);
}
static struct rect content_of(const struct win *w) { return rect_make(w->x, w->y, w->w, w->h); }
/* Baslik dugmeleri: 0 kapat, 1 buyut, 2 kucult (sagdan sola) */
static struct rect button_of(const struct win *w, int i) {
    return rect_make(w->x + w->w - BTN_W * (i + 1), w->y - TITLE_H, BTN_W, TITLE_H);
}
static struct rect grip_of(const struct win *w) {
    return rect_make(w->x + w->w - GRIP, w->y + w->h - GRIP, GRIP, GRIP);
}

/* ---- Pencere sirasi ve odak ---- */
static void send_event(struct win *w, struct ipc_msg *m) {
    if (!w->cl || w->cl->dead) return;
    m->arg[0] = w->id;
    int err = port_send_nb(w->cl->port, m);
    if (err == -E_PIPE || err == -E_BADF) w->cl->dead = true;
}

static void damage_taskbar(void) { add_damage(rect_make(0, desk_h, W, BAR_H)); }

static void set_focus(int i) {
    if (i == focus) return;
    struct ipc_msg m;
    if (focus >= 0 && wins[focus].used) {
        msg_init(&m, GUI_EV_FOCUS); m.arg[1] = 0;
        send_event(&wins[focus], &m);
        add_damage(title_of(&wins[focus]));
    }
    focus = i;
    if (i >= 0) {
        msg_init(&m, GUI_EV_FOCUS); m.arg[1] = 1;
        send_event(&wins[i], &m);
        add_damage(title_of(&wins[i]));
    }
    damage_taskbar();
}

static void raise_win(int i) {
    int k = -1;
    for (int j = 0; j < zcount; j++) if (zorder[j] == i) k = j;
    if (k < 0) return;
    if (k != zcount - 1) {
        for (int j = k; j < zcount - 1; j++) zorder[j] = zorder[j + 1];
        zorder[zcount - 1] = i;
        add_damage(bounds_of(&wins[i]));
    }
}

static void focus_top(void) {                    /* en ustteki gorunur pencereye odak */
    for (int j = zcount - 1; j >= 0; j--)
        if (!wins[zorder[j]].minimized) { set_focus(zorder[j]); return; }
    set_focus(-1);
}

static void activate(int i) {
    if (wins[i].minimized) { wins[i].minimized = false; add_damage(bounds_of(&wins[i])); }
    raise_win(i);
    set_focus(i);
}

static void minimize(int i) {
    wins[i].minimized = true;
    add_damage(bounds_of(&wins[i]));
    if (focus == i) { focus = -1; focus_top(); }
    damage_taskbar();
}

static void remove_win(int i) {
    struct win *w = &wins[i];
    add_damage(bounds_of(w));
    mem_unmap(w->px);
    handle_close(w->memh);
    w->used = false;
    int k = 0;
    for (int j = 0; j < zcount; j++) if (zorder[j] != i) zorder[k++] = zorder[j];
    zcount = k;
    if (drag == i) drag = -1;
    if (sizing == i) { add_damage(size_box); sizing = -1; }
    if (capture == i) capture = -1;
    if (hover == i) hover = -1;
    if (focus == i) { focus = -1; focus_top(); }
    damage_taskbar();
}

/* Imlecin altindaki pencere (cerceve dahil) */
static int window_at(int x, int y) {
    for (int j = zcount - 1; j >= 0; j--) {
        struct win *w = &wins[zorder[j]];
        if (!w->minimized && rect_has(frame_of(w), x, y)) return zorder[j];
    }
    return -1;
}

/* ================= Cizim ================= */

static void make_wallpaper(void) {
    struct canvas c;
    gfx_init(&c, wallpaper, W, desk_h, W);
    uint32_t top = RGB(0x1c, 0x24, 0x3a), bottom = RGB(0x12, 0x14, 0x1a);
    for (int y = 0; y < desk_h; y++) gfx_fill(&c, 0, y, W, 1, gfx_mix(top, bottom, y * 255 / (desk_h ? desk_h : 1)));
    /* Hafif bir isik: sag ustte buyuk, saydam daireler */
    for (int r = 260; r > 0; r -= 20) {
        for (int dy = -r; dy <= r; dy++) {
            int w = 0;
            while ((w + 1) * (w + 1) + dy * dy <= r * r) w++;
            gfx_shade(&c, W - 220 - w, 140 + dy, 2 * w + 1, 1, TH_ACCENT, 3);
        }
    }
    const char *logo = "PyOs ++";
    int scale = 4;
    int lw = gfx_text_width(logo) * scale;
    gfx_text_big(&c, W - lw - 48, desk_h - FONT_H * scale - 36, logo, gfx_mix(bottom, TH_ACCENT, 60), scale);
}

/* Uygulama simgeleri: hepsi basit sekillerle cizilir */
static void draw_app_icon(struct canvas *c, int x, int y, int s, int app) {
    switch (app) {
    case 0:                                       /* terminal: koyu kutu, >_ */
        gfx_round(c, x, y, s, s, s / 6, RGB(0x10, 0x12, 0x16));
        gfx_frame(c, x, y, s, s, TH_BORDER);
        if (s >= 32) { gfx_text(c, x + s / 5, y + s / 2 - 8, ">_", TH_GREEN); }
        else { gfx_fill(c, x + 4, y + s / 2 - 1, s / 3, 2, TH_GREEN); }
        break;
    case 1:                                       /* dosyalar: klasor */
        gfx_round(c, x + 2, y + s / 6, s / 2, s / 4, 3, RGB(0xd9, 0xa4, 0x30));
        gfx_round(c, x + 2, y + s / 4 + 2, s - 4, s - s / 4 - 6, 4, TH_YELLOW);
        break;
    case 2:                                       /* not defteri: sayfa ve satirlar */
        gfx_round(c, x + s / 6, y + 2, s - s / 3, s - 4, 3, RGB(0xf4, 0xf5, 0xf7));
        for (int i = 0; i < 4; i++)
            gfx_fill(c, x + s / 6 + s / 10, y + s / 5 + i * s / 6, s - s / 3 - s / 5 - (i == 3 ? s / 5 : 0), s >= 32 ? 2 : 1, TH_ACCENT);
        break;
    case 3: {                                     /* yilan: yesil halkalar */
        gfx_round(c, x, y, s, s, s / 6, RGB(0x17, 0x2b, 0x22));
        int q = s / 5;
        int path[][2] = { {1, 3}, {2, 3}, {3, 3}, {3, 2}, {3, 1}, {2, 1} };
        for (int i = 0; i < 6; i++)
            gfx_round(c, x + path[i][0] * q - q / 2 + 2, y + path[i][1] * q - q / 2 + 2, q, q, q / 3, i == 5 ? TH_GREEN : RGB(0x3a, 0xa0, 0x6f));
        gfx_disc(c, x + q + 2, y + q + 2, q / 4 > 1 ? q / 4 : 1, TH_RED);
        break;
    }
    case 4: {                                     /* ekran: monitor ve ayak */
        int mh = s * 2 / 3;
        gfx_round(c, x, y + s / 10, s, mh, s / 10, RGB(0x2a, 0x30, 0x3c));
        gfx_round(c, x + s / 12, y + s / 10 + s / 12, s - s / 6, mh - s / 6, 2, TH_ACCENT);
        gfx_fill(c, x + s / 2 - s / 16, y + s / 10 + mh, s / 8 > 1 ? s / 8 : 1, s / 8, RGB(0x8a, 0x90, 0x9c));
        gfx_round(c, x + s / 4, y + s / 10 + mh + s / 8, s / 2, s / 12 > 1 ? s / 12 : 2, 1, RGB(0x8a, 0x90, 0x9c));
        break;
    }
    }
}

#define ICON_S    44
#define ICON_CELL 92
static struct rect icon_rect(int i) { return rect_make(24, 24 + i * ICON_CELL, 84, 80); }

static void draw_desktop_icons(struct canvas *c) {
    for (int i = 0; i < APP_COUNT; i++) {
        struct rect r = icon_rect(i);
        if (rect_empty(rect_intersect(r, c->clip))) continue;
        if (i == icon_selected) gfx_shade(c, r.x, r.y, r.w, r.h, TH_ACCENT, 70);
        draw_app_icon(c, r.x + (r.w - ICON_S) / 2, r.y + 6, ICON_S, i);
        int tw = gfx_text_width(apps[i].label);
        gfx_text(c, r.x + (r.w - tw) / 2 + 1, r.y + 58, apps[i].label, RGB(0, 0, 0));
        gfx_text(c, r.x + (r.w - tw) / 2, r.y + 57, apps[i].label, TH_TEXT);
    }
}

/* Gorev cubugu: [PyOs] [pencere] [pencere] ...            saat */
#define START_W 84
#define TASK_W  170
static struct rect start_rect(void) { return rect_make(6, desk_h + 6, START_W, BAR_H - 12); }
static struct rect task_rect(int k) { return rect_make(6 + START_W + 8 + k * (TASK_W + 6), desk_h + 6, TASK_W, BAR_H - 12); }
static int task_count(void) {                    /* acilis sirasina gore (id) */
    int n = 0;
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used) n++;
    return n;
}
static int task_win(int k) {                     /* k. gorev dugmesinin penceresi */
    int best = -1, rank = 0;
    for (;;) {
        best = -1;
        for (int i = 0; i < MAX_WIN; i++) {
            if (!wins[i].used) continue;
            int lower = 0;
            for (int j = 0; j < MAX_WIN; j++) if (wins[j].used && wins[j].id < wins[i].id) lower++;
            if (lower == rank) { best = i; break; }
        }
        if (rank == k || best < 0) return best;
        rank++;
    }
}

static void draw_taskbar(struct canvas *c) {
    gfx_fill(c, 0, desk_h, W, BAR_H, RGB(0x10, 0x12, 0x16));
    gfx_fill(c, 0, desk_h, W, 1, TH_BORDER);
    struct rect s = start_rect();
    gfx_round(c, s.x, s.y, s.w, s.h, 8, menu_open || bar_hover == 100 ? RGB(0x74, 0x9e, 0xff) : TH_ACCENT);
    gfx_disc(c, s.x + 16, s.y + s.h / 2, 5, RGB(0xff, 0xff, 0xff));
    gfx_text(c, s.x + 28, s.y + (s.h - FONT_H) / 2, "PyOs", RGB(0xff, 0xff, 0xff));

    int n = task_count();
    for (int k = 0; k < n; k++) {
        int i = task_win(k);
        if (i < 0) break;
        struct rect r = task_rect(k);
        if (r.x + r.w > W - 150) break;
        bool active = i == focus && !wins[i].minimized;
        gfx_round(c, r.x, r.y, r.w, r.h, 6, active ? TH_HOVER : (bar_hover == k ? TH_PANEL : RGB(0x1a, 0x1d, 0x23)));
        if (active) gfx_fill(c, r.x + 10, r.y + r.h - 2, r.w - 20, 2, TH_ACCENT);
        gfx_text_fit(c, r.x + 10, r.y + (r.h - FONT_H) / 2, wins[i].title, r.w - 20,
                     wins[i].minimized ? TH_MUTED : TH_TEXT);
    }
    int tw = gfx_text_width(clock_text);
    gfx_text(c, W - tw - 16, desk_h + (BAR_H - FONT_H) / 2, clock_text, TH_TEXT);
}

#define MENU_W     230
#define MENU_ITEM  38
static int menu_items(void) { return APP_COUNT + 1; }     /* uygulamalar + oturumu kapat */
static struct rect menu_rect(void) {
    int h = 36 + menu_items() * MENU_ITEM + 10;
    return rect_make(6, desk_h - h - 6, MENU_W, h);
}
static struct rect menu_item_rect(int i) {
    struct rect m = menu_rect();
    int y = m.y + 36 + i * MENU_ITEM + (i == APP_COUNT ? 6 : 0);
    return rect_make(m.x + 6, y, m.w - 12, MENU_ITEM - 4);
}

static void draw_menu(struct canvas *c) {
    struct rect m = menu_rect();
    gfx_shade(c, m.x + 4, m.y + 4, m.w, m.h, 0, 90);
    gfx_round(c, m.x, m.y, m.w, m.h, 10, TH_PANEL);
    gfx_text(c, m.x + 16, m.y + 12, "Uygulamalar", TH_MUTED);
    for (int i = 0; i < menu_items(); i++) {
        struct rect r = menu_item_rect(i);
        if (i == menu_hover) gfx_round(c, r.x, r.y, r.w, r.h, 6, TH_HOVER);
        if (i < APP_COUNT) {
            draw_app_icon(c, r.x + 8, r.y + (r.h - 22) / 2, 22, i);
            gfx_text(c, r.x + 42, r.y + (r.h - FONT_H) / 2, apps[i].label, TH_TEXT);
        } else {
            gfx_fill(c, r.x + 4, r.y - 5, r.w - 8, 1, TH_BORDER);
            gfx_disc(c, r.x + 19, r.y + r.h / 2, 7, TH_RED);
            gfx_fill(c, r.x + 18, r.y + r.h / 2 - 5, 2, 6, TH_PANEL);
            gfx_text(c, r.x + 42, r.y + (r.h - FONT_H) / 2, "Oturumu kapat", TH_TEXT);
        }
    }
}

static void draw_window(struct canvas *c, int i) {
    struct win *w = &wins[i];
    struct rect f = frame_of(w);
    if (rect_empty(rect_intersect(bounds_of(w), c->clip))) return;
    bool active = i == focus;

    /* golge: sag ve alt kenarda yari saydam koyu seritler */
    for (int s = 1; s <= SHADOW; s++) {
        int a = 70 - s * 12;
        gfx_shade(c, f.x + f.w + s - 1, f.y + s + 2, 1, f.h, 0, a);
        gfx_shade(c, f.x + s + 2, f.y + f.h + s - 1, f.w + s - 3, 1, 0, a);
    }
    gfx_frame(c, f.x, f.y, f.w, f.h, active ? RGB(0x4a, 0x55, 0x6e) : TH_BORDER);

    /* baslik cubugu */
    struct rect t = rect_make(w->x, w->y - TITLE_H, w->w, TITLE_H);
    gfx_fill(c, t.x, t.y, t.w, t.h, active ? TH_PANEL : RGB(0x1b, 0x1e, 0x24));
    int nbtn = w->resizable ? 3 : 2;
    gfx_text_fit(c, t.x + 12, t.y + (TITLE_H - FONT_H) / 2, w->title, t.w - 24 - nbtn * BTN_W,
                 active ? TH_TEXT : TH_MUTED);
    for (int b = 0; b < nbtn; b++) {
        int kind = (b == 1 && !w->resizable) ? 2 : b;     /* buyutulemiyorsa 2. dugme kucult */
        struct rect r = button_of(w, b);
        bool hot = rect_has(r, mx, my) && capture < 0;
        if (hot) gfx_fill(c, r.x, r.y, r.w, r.h, kind == 0 ? RGB(0xd9, 0x4b, 0x4b) : TH_HOVER);
        uint32_t ic = hot ? TH_TEXT : (active ? TH_TEXT : TH_MUTED);
        int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        if (kind == 0) {
            gfx_line(c, cx - 4, cy - 4, cx + 4, cy + 4, ic); gfx_line(c, cx - 4, cy + 4, cx + 4, cy - 4, ic);
            gfx_line(c, cx - 3, cy - 4, cx + 4, cy + 3, ic); gfx_line(c, cx - 4, cy + 3, cx + 3, cy - 4, ic);
        } else if (kind == 1) {
            gfx_frame(c, cx - 5, cy - 5, 11, 11, ic); gfx_fill(c, cx - 5, cy - 4, 11, 1, ic);
        } else {
            gfx_fill(c, cx - 5, cy + 3, 11, 2, ic);
        }
    }
    /* icerik */
    gfx_blit(c, w->x, w->y, w->px, w->w, w->h, w->w);
    if (w->resizable && !w->maximized) {          /* kose tutamagi */
        struct rect g = grip_of(w);
        for (int k = 0; k < 3; k++)
            gfx_line(c, g.x + 4 + k * 3, g.y + g.h - 2, g.x + g.w - 2, g.y + 4 + k * 3, TH_MUTED);
    }
}

static const char *cursor_img[] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ",
    "X....X      ", "X.....X     ", "X......X    ", "X.......X   ", "X........X  ",
    "X.........X ", "X......XXXXX", "X...X..X    ", "X..XX..X    ", "X.X  X..X   ",
    "XX   X..X   ", "X     X..X  ", "      X..X  ", "       XX   ",
};
#define CUR_W 12
#define CUR_H 19
static struct rect cursor_rect(void) { return rect_make(mx, my, CUR_W, CUR_H); }

static void draw_cursor(struct canvas *c) {
    for (int y = 0; y < CUR_H; y++)
        for (int x = 0; x < CUR_W; x++) {
            char ch = cursor_img[y][x];
            if (ch == 'X') gfx_fill(c, mx + x, my + y, 1, 1, RGB(0x10, 0x10, 0x10));
            else if (ch == '.') gfx_fill(c, mx + x, my + y, 1, 1, RGB(0xff, 0xff, 0xff));
        }
}

static void compose(struct rect r) {
    gfx_clip(&bc, r);
    if (r.y < desk_h) {
        struct rect d = rect_intersect(r, rect_make(0, 0, W, desk_h));
        for (int y = d.y; y < d.y + d.h; y++)
            memcpy(back + (size_t)y * W + d.x, wallpaper + (size_t)y * W + d.x, (size_t)d.w * 4);
        draw_desktop_icons(&bc);
    }
    for (int j = 0; j < zcount; j++)
        if (!wins[zorder[j]].minimized) draw_window(&bc, zorder[j]);
    if (r.y + r.h > desk_h) draw_taskbar(&bc);
    if (menu_open) draw_menu(&bc);
    if (sizing >= 0) {
        gfx_frame(&bc, size_box.x, size_box.y, size_box.w, size_box.h, TH_ACCENT);
        gfx_frame(&bc, size_box.x + 1, size_box.y + 1, size_box.w - 2, size_box.h - 2, TH_ACCENT);
    }
    draw_cursor(&bc);
    for (int y = r.y; y < r.y + r.h; y++)
        memcpy(fb + (size_t)y * fb_stride + r.x, back + (size_t)y * W + r.x, (size_t)r.w * 4);
}

static void flush_damage(void) {
    for (int i = 0; i < ndamage; i++) compose(damage[i]);
    ndamage = 0;
}

/* ================= Uygulama baslatma ================= */

static void launch(const char *program) {
    char path[64];
    snprintf(path, sizeof path, "/bin/%s", program);
    char *argv[] = { (char *)program, NULL };
    char *extra[] = { "PWD=/", NULL };
    long pid = spawn_program(path, argv, extra);
    if (pid < 0) printf("pencere: %s başlatılamadı: %s\n", program, strerror((int)-pid));
}

static void close_menu(void) {
    if (!menu_open) return;
    menu_open = false;
    menu_hover = -1;
    add_damage(menu_rect());
    damage_taskbar();
}

static bool quitting;

static void begin_logout(void) {
    quitting = true;
    struct ipc_msg m;
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used) { msg_init(&m, GUI_EV_CLOSE); send_event(&wins[i], &m); }
}

/* ================= Cozunurluk ================= */

#define MODE_FILE "/ekran.txt"

static void save_mode(void) {
    int fd = open(MODE_FILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    char buf[32];
    int n = snprintf(buf, sizeof buf, "%dx%d\n", W, H);
    write(fd, buf, (size_t)n);
    close(fd);
}

/* Ekran kartini yeni cozunurluge al: ekran bellegi, arka tampon ve duvar kagidi
 * yeniden hazirlanir, pencereler ekrana sigdirilir. */
static int set_mode(int nw, int nh) {
    if (nw == W && nh == H) return 0;
    if (nw < 640 || nh < 480 || nw > GUI_MAX_W || nh > GUI_MAX_H) return -E_INVAL;
    uint32_t *nback = malloc((size_t)nw * nh * 4);
    uint32_t *nwall = malloc((size_t)nw * (nh - BAR_H) * 4);
    if (!nback || !nwall) { free(nback); free(nwall); return -E_NOMEM; }
    int r = fb_mode(nw, nh);                      /* hata: cekirdek eski modda birakir */
    struct fb_info fi;
    uint32_t *nfb = NULL;
    if (r == 0) {
        if (fb_info(&fi) == 0 && (int)fi.width == nw && (int)fi.height == nh) nfb = fb_map();
        if (!nfb || (long)nfb < 0) {              /* olmadi: eski moda don */
            r = nfb ? (int)(long)nfb : -E_INVAL;
            nfb = NULL;
            fb_mode(W, H);
            uint32_t *o = fb_map();
            if ((long)o > 0) { mem_unmap(fb); fb = o; }
        }
    }
    if (!nfb) { free(nback); free(nwall); return r; }
    mem_unmap(fb);
    fb = nfb; fb_stride = (int)(fi.pitch / 4);
    free(back); free(wallpaper);
    back = nback; wallpaper = nwall;
    W = nw; H = nh; desk_h = H - BAR_H;
    gfx_init(&bc, back, W, H, W);
    make_wallpaper();

    /* fare ve menuler */
    if (mx >= W) mx = W - 1;
    if (my >= H) my = H - 1;
    menu_open = false; menu_hover = -1; bar_hover = -1;
    drag = sizing = capture = -1;

    /* pencereler: buyutulmusler yeni ekrani doldurur, digerleri ekranda kalir */
    for (int i = 0; i < MAX_WIN; i++) {
        struct win *w = &wins[i];
        if (!w->used) continue;
        if (w->maximized) {
            struct ipc_msg m;
            msg_init(&m, GUI_EV_RESIZE);
            w->maximized = false;                 /* GUI_RESIZE gelince tekrar buyutulmus olur */
            w->pend_x = 1; w->pend_y = TITLE_H + 1;
            w->move_pending = true;
            m.arg[1] = W - 2; m.arg[2] = desk_h - TITLE_H - 2;
            send_event(w, &m);
        }
        if (w->x + w->w + 1 > W) w->x = W - w->w - 1;
        if (w->y + w->h + 1 > desk_h) w->y = desk_h - w->h - 1;
        if (w->x < 1) w->x = 1;
        if (w->y < TITLE_H + 1) w->y = TITLE_H + 1;
        if (w->restore.x + w->restore.w > W) w->restore.x = W - w->restore.w > 1 ? W - w->restore.w : 1;
        if (w->restore.y + w->restore.h > desk_h) w->restore.y = desk_h - w->restore.h > TITLE_H + 1 ? desk_h - w->restore.h : TITLE_H + 1;
    }
    ndamage = 0;
    add_damage(rect_make(0, 0, W, H));
    printf("pencere: çözünürlük %dx%d\n", W, H);
    return 0;
}

static void load_mode(void) {
    char buf[32] = { 0 };
    int fd = open(MODE_FILE, O_RDONLY);
    if (fd < 0) return;
    read(fd, buf, sizeof buf - 1);
    close(fd);
    int w = 0, h = 0;
    char *p = buf;
    while (*p >= '0' && *p <= '9') w = w * 10 + (*p++ - '0');
    if (*p++ != 'x') return;
    while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
    if (w && h) set_mode(w, h);
}

/* ================= Fare ================= */

static void send_mouse(int i, int kind, int clicks, int wheel) {
    struct win *w = &wins[i];
    struct ipc_msg m;
    msg_init(&m, GUI_EV_MOUSE);
    m.arg[1] = mx - w->x; m.arg[2] = my - w->y;
    m.arg[3] = GUI_MOUSE_PACK(mbuttons, kind, clicks, wheel);
    send_event(w, &m);
}

static void toggle_maximize(int i) {
    struct win *w = &wins[i];
    if (!w->resizable) return;
    struct ipc_msg m;
    msg_init(&m, GUI_EV_RESIZE);
    if (!w->maximized) {
        w->restore = content_of(w);
        w->pend_x = 1; w->pend_y = TITLE_H + 1;
        m.arg[1] = W - 2; m.arg[2] = desk_h - TITLE_H - 2;
    } else {
        w->pend_x = w->restore.x; w->pend_y = w->restore.y;
        m.arg[1] = w->restore.w; m.arg[2] = w->restore.h;
    }
    w->move_pending = true;
    send_event(w, &m);                           /* uygulama GUI_RESIZE ile cevap verince olur */
}

static void press_window(int i, int button) {
    struct win *w = &wins[i];
    activate(i);
    if (button != MOUSE_LEFT) {
        if (rect_has(content_of(w), mx, my)) { capture = i; send_mouse(i, GUI_MOUSE_DOWN, 1, 0); }
        return;
    }
    if (rect_has(title_of(w), mx, my)) {
        int nbtn = w->resizable ? 3 : 2;
        for (int b = 0; b < nbtn; b++) {
            if (!rect_has(button_of(w, b), mx, my)) continue;
            int kind = (b == 1 && !w->resizable) ? 2 : b;
            struct ipc_msg m;
            if (kind == 0) { msg_init(&m, GUI_EV_CLOSE); send_event(w, &m); }
            else if (kind == 1) toggle_maximize(i);
            else minimize(i);
            return;
        }
        if (click_count >= 2) { toggle_maximize(i); return; }
        if (!w->maximized) { drag = i; drag_dx = mx - w->x; drag_dy = my - w->y; }
        return;
    }
    if (w->resizable && !w->maximized && rect_has(grip_of(w), mx, my)) {
        sizing = i;
        size_box = frame_of(w);
        add_damage(size_box);
        return;
    }
    if (rect_has(content_of(w), mx, my)) {
        capture = i;
        send_mouse(i, GUI_MOUSE_DOWN, click_count, 0);
    }
}

static void press_left_desktop(void) {
    if (menu_open) {
        struct rect m = menu_rect();
        if (rect_has(m, mx, my)) {
            for (int i = 0; i < menu_items(); i++) {
                if (!rect_has(menu_item_rect(i), mx, my)) continue;
                close_menu();
                if (i < APP_COUNT) launch(apps[i].program); else begin_logout();
                return;
            }
            return;
        }
        close_menu();
        if (rect_has(start_rect(), mx, my)) return;
    }
    if (my >= desk_h) {                           /* gorev cubugu */
        if (rect_has(start_rect(), mx, my)) { menu_open = true; add_damage(menu_rect()); damage_taskbar(); return; }
        for (int k = 0; k < task_count(); k++) {
            if (!rect_has(task_rect(k), mx, my)) continue;
            int i = task_win(k);
            if (i < 0) return;
            if (i == focus && !wins[i].minimized) minimize(i); else activate(i);
            return;
        }
        return;
    }
    int i = window_at(mx, my);
    if (i >= 0) { press_window(i, MOUSE_LEFT); return; }
    int old = icon_selected;
    icon_selected = -1;
    for (int k = 0; k < APP_COUNT; k++) if (rect_has(icon_rect(k), mx, my)) icon_selected = k;
    if (old >= 0) add_damage(icon_rect(old));
    if (icon_selected >= 0) {
        add_damage(icon_rect(icon_selected));
        if (click_count >= 2 && icon_selected == old) launch(apps[icon_selected].program);
    }
    set_focus(-1);
}

static void update_hover_items(void) {
    int mh = -1;
    if (menu_open)
        for (int i = 0; i < menu_items(); i++) if (rect_has(menu_item_rect(i), mx, my)) mh = i;
    if (mh != menu_hover) { menu_hover = mh; add_damage(menu_rect()); }
    int bh = -1;
    if (my >= desk_h) {
        if (rect_has(start_rect(), mx, my)) bh = 100;
        for (int k = 0; k < task_count(); k++) if (rect_has(task_rect(k), mx, my)) bh = k;
    }
    if (bh != bar_hover) { bar_hover = bh; damage_taskbar(); }
}

static void mouse_event(int dx, int dy, int buttons, int wheel) {
    int ox = mx, oy = my;
    struct rect old_cursor = cursor_rect();
    mx += dx; my += dy;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx > W - 1) mx = W - 1;
    if (my > H - 1) my = H - 1;
    bool moved = mx != ox || my != oy;
    if (moved) { add_damage(old_cursor); add_damage(cursor_rect()); }

    /* Baslik dugmelerinin vurgusu: imlecin girdigi/ciktigi pencerenin basligi */
    if (moved) {
        int a = window_at(ox, oy), b = window_at(mx, my);
        if (a >= 0) add_damage(title_of(&wins[a]));
        if (b >= 0 && b != a) add_damage(title_of(&wins[b]));
    }

    if (moved && drag >= 0) {
        struct win *w = &wins[drag];
        add_damage(bounds_of(w));
        w->x = mx - drag_dx; w->y = my - drag_dy;
        if (w->y < TITLE_H + 1) w->y = TITLE_H + 1;
        if (w->y > desk_h - 8) w->y = desk_h - 8;
        if (w->x > W - 60) w->x = W - 60;
        if (w->x + w->w < 60) w->x = 60 - w->w;
        add_damage(bounds_of(w));
    }
    if (moved && sizing >= 0) {
        add_damage(size_box);
        int nw = mx - size_box.x + 4, nh = my - size_box.y + 4;
        if (nw < 160) nw = 160;
        if (nh < TITLE_H + 80) nh = TITLE_H + 80;
        size_box.w = nw; size_box.h = nh;
        add_damage(size_box);
    }

    int pressed = buttons & ~mbuttons, released = mbuttons & ~buttons;
    mbuttons = buttons;

    if (pressed) {
        long now = uptime_ms();
        int ddx = mx - last_click_x, ddy = my - last_click_y;
        if ((pressed & MOUSE_LEFT) && now - last_click_ms < 450 && ddx * ddx + ddy * ddy < 36) click_count++;
        else if (pressed & MOUSE_LEFT) click_count = 1;
        if (pressed & MOUSE_LEFT) { last_click_ms = now; last_click_x = mx; last_click_y = my; }

        if (pressed & MOUSE_LEFT) press_left_desktop();
        else {
            close_menu();
            int i = window_at(mx, my);
            if (i >= 0) press_window(i, pressed & MOUSE_RIGHT ? MOUSE_RIGHT : MOUSE_MIDDLE);
        }
    } else if (moved && capture >= 0) {
        send_mouse(capture, GUI_MOUSE_MOVE, 0, 0);
    } else if (moved && drag < 0 && sizing < 0) {
        int i = window_at(mx, my);
        int h = (i >= 0 && rect_has(content_of(&wins[i]), mx, my)) ? i : -1;
        if (hover >= 0 && hover != h && wins[hover].used) send_mouse(hover, GUI_MOUSE_LEAVE, 0, 0);
        hover = h;
        if (h >= 0) send_mouse(h, GUI_MOUSE_MOVE, 0, 0);
    }

    if (released) {
        if (drag >= 0) drag = -1;
        if (sizing >= 0) {
            struct win *w = &wins[sizing];
            add_damage(size_box);
            struct ipc_msg m;
            msg_init(&m, GUI_EV_RESIZE);
            m.arg[1] = size_box.w - 2; m.arg[2] = size_box.h - TITLE_H - 2;
            w->move_pending = false;
            send_event(w, &m);
            sizing = -1;
        }
        if (capture >= 0 && wins[capture].used) send_mouse(capture, GUI_MOUSE_UP, 1, 0);
        if (!mbuttons) capture = -1;
    }

    if (wheel) {
        int i = capture >= 0 ? capture : window_at(mx, my);
        if (i >= 0 && rect_has(content_of(&wins[i]), mx, my)) send_mouse(i, GUI_MOUSE_WHEEL, 0, wheel);
    }
    if (moved) update_hover_items();
}

/* ================= Klavye ================= */

static void key_event(uint32_t key, int mods, bool pressed) {
    if (pressed && (mods & MOD_ALT) && key == KEY_TAB) {        /* Alt+Tab: siradaki pencere */
        int n = task_count();
        if (!n) return;
        int cur = -1;
        for (int k = 0; k < n; k++) if (task_win(k) == focus) cur = k;
        activate(task_win((cur + 1) % n));
        return;
    }
    if (pressed && (mods & MOD_ALT) && key == KEY_F4) {         /* Alt+F4: kapat */
        if (focus >= 0) { struct ipc_msg m; msg_init(&m, GUI_EV_CLOSE); send_event(&wins[focus], &m); }
        return;
    }
    if (pressed && (mods & MOD_CTRL) && (mods & MOD_ALT)) {     /* Ctrl+Alt+harf: uygulama ac */
        const char *p = NULL;
        switch (key) {
        case 't': p = "terminal"; break;
        case 'd': p = "dosyalar"; break;
        case 'n': p = "editor";   break;
        case 'y': p = "yilan";    break;
        }
        if (p) { launch(p); return; }
    }
    if (pressed && key == KEY_ESCAPE && menu_open) { close_menu(); return; }
    if (focus >= 0 && !wins[focus].minimized) {
        struct ipc_msg m;
        msg_init(&m, GUI_EV_KEY);
        m.arg[1] = key; m.arg[2] = mods; m.arg[3] = pressed;
        send_event(&wins[focus], &m);
    }
}

/* ================= Istekler ================= */

static struct client *client_of(long pid) {
    for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].used && clients[i].pid == pid) return &clients[i];
    return NULL;
}

static struct win *win_of(long pid, int64_t id) {
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used && wins[i].id == id && wins[i].cl && wins[i].cl->pid == pid) return &wins[i];
    return NULL;
}

static void drop_client(struct client *cl) {
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && wins[i].cl == cl) remove_win(i);
    handle_close(cl->port);
    cl->used = false;
}

/* Pano (kopyala / yapistir) */
static char  *clip;
static size_t clip_len;

static int64_t map_pixels(int memh, int w, int h, uint32_t **px) {
    if (memh < 0) return -E_INVAL;
    if (w <= 0 || h <= 0 || w > GUI_MAX_W || h > GUI_MAX_H) return -E_INVAL;
    if (mem_size(memh) < (long)w * h * 4) return -E_INVAL;
    void *p = mem_map(memh);
    if ((long)p < 0) return (long)p;
    *px = p;
    return 0;
}

static void place(struct win *w) {
    static int cascade;
    w->x = 140 + (cascade % 8) * 32;
    w->y = 50 + TITLE_H + (cascade % 8) * 28;
    cascade++;
    if (w->x + w->w > W - 10) w->x = W - 10 - w->w;
    if (w->y + w->h > desk_h - 10) w->y = desk_h - 10 - w->h;
    if (w->x < 1) w->x = 1;
    if (w->y < TITLE_H + 1) w->y = TITLE_H + 1;
}

static int64_t handle_request(struct ipc_msg *m) {
    struct client *cl = client_of((long)m->sender);
    switch (m->type) {
    case GUI_CONNECT: {
        if (m->cap < 0) return -E_INVAL;
        if (cl) { handle_close(cl->port); cl->port = m->cap; cl->dead = false; m->cap = -1; return 0; }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].used) continue;
            clients[i] = (struct client){ true, false, (long)m->sender, m->cap };
            m->cap = -1;
            return 0;
        }
        return -E_NOMEM;
    }
    case GUI_SCREEN:
        m->arg[1] = desk_h;
        return W;
    case GUI_CREATE: {
        if (!cl) return -E_PERM;
        int slot = -1;
        for (int i = 0; i < MAX_WIN; i++) if (!wins[i].used) { slot = i; break; }
        if (slot < 0) return -E_NOMEM;
        struct win *w = &wins[slot];
        memset(w, 0, sizeof *w);
        int64_t err = map_pixels(m->cap, (int)m->arg[0], (int)m->arg[1], &w->px);
        if (err < 0) return err;
        w->memh = m->cap; m->cap = -1;
        w->used = true; w->cl = cl; w->id = next_id++;
        w->w = (int)m->arg[0]; w->h = (int)m->arg[1];
        w->resizable = (m->arg[2] & GUI_RESIZABLE) != 0;
        m->data[IPC_DATA_MAX - 1] = 0;
        strncpy_safe(w->title, (char *)m->data, sizeof w->title);
        place(w);
        zorder[zcount++] = slot;
        set_focus(slot);
        add_damage(bounds_of(w));
        damage_taskbar();
        return w->id;
    }
    case GUI_UPDATE: {
        struct win *w = win_of((long)m->sender, m->arg[0]);
        if (!w || w->minimized) return 0;
        int ww = (int)(uint32_t)m->arg[3], hh = (int)(uint32_t)((uint64_t)m->arg[3] >> 32);
        struct rect r = rect_intersect(rect_make((int)m->arg[1], (int)m->arg[2], ww, hh), rect_make(0, 0, w->w, w->h));
        r.x += w->x; r.y += w->y;
        add_damage(r);
        return 0;
    }
    case GUI_TITLE: {
        struct win *w = win_of((long)m->sender, m->arg[0]);
        if (!w) return -E_INVAL;
        m->data[IPC_DATA_MAX - 1] = 0;
        strncpy_safe(w->title, (char *)m->data, sizeof w->title);
        add_damage(title_of(w));
        damage_taskbar();
        return 0;
    }
    case GUI_DESTROY: {
        struct win *w = win_of((long)m->sender, m->arg[0]);
        if (!w) return -E_INVAL;
        remove_win((int)(w - wins));
        return 0;
    }
    case GUI_RESIZE: {
        struct win *w = win_of((long)m->sender, m->arg[0]);
        if (!w) return -E_INVAL;
        uint32_t *px;
        int64_t err = map_pixels(m->cap, (int)m->arg[1], (int)m->arg[2], &px);
        if (err < 0) return err;
        add_damage(bounds_of(w));
        mem_unmap(w->px);
        handle_close(w->memh);
        w->px = px; w->memh = m->cap; m->cap = -1;
        w->w = (int)m->arg[1]; w->h = (int)m->arg[2];
        if (w->move_pending) {
            w->x = w->pend_x; w->y = w->pend_y;
            w->maximized = !w->maximized;
            w->move_pending = false;
        } else {
            w->maximized = false;
        }
        add_damage(bounds_of(w));
        return 0;
    }
    case GUI_FOCUS: {
        struct win *w = win_of((long)m->sender, m->arg[0]);
        if (w) activate((int)(w - wins));
        return 0;
    }
    case GUI_CLIP_SET: {
        /* Pano: metni kendi bellegimize kopyala (gonderen kapansa da kalsin). */
        size_t n = (size_t)m->arg[0];
        if (n > GUI_CLIP_MAX) return -E_INVAL;
        if (n == 0) { free(clip); clip = NULL; clip_len = 0; return 0; }
        if (m->cap < 0 || mem_size(m->cap) < (long)n) return -E_INVAL;
        char *src = mem_map(m->cap);
        if ((long)src < 0) return (long)src;
        char *copy = malloc(n);
        if (copy) { memcpy(copy, src, n); free(clip); clip = copy; clip_len = n; }
        mem_unmap(src);
        return copy ? 0 : -E_NOMEM;
    }
    case GUI_SET_MODE: {
        if (!m->arg[0] && !m->arg[1]) return fb_mode(0, 0);
        int r = set_mode((int)m->arg[0], (int)m->arg[1]);
        if (r == 0) save_mode();
        return r;
    }
    case GUI_CLIP_GET: {
        if (m->cap >= 0 && clip_len) {
            long room = mem_size(m->cap);
            char *dst = mem_map(m->cap);
            if ((long)dst < 0) return (long)dst;
            memcpy(dst, clip, clip_len < (size_t)room ? clip_len : (size_t)room);
            mem_unmap(dst);
        }
        return (int64_t)clip_len;
    }
    }
    return -E_NOSYS;
}

/* ================= Ana dongu ================= */

static void update_clock(void) {
    long t = time_now() + TIMEZONE_OFFSET;
    struct civil_time ct;
    unix_to_civil(t, &ct);
    static const char *months[] = { "Oca", "Şub", "Mar", "Nis", "May", "Haz", "Tem", "Ağu", "Eyl", "Eki", "Kas", "Ara" };
    char buf[32];
    snprintf(buf, sizeof buf, "%d %s  %02d:%02d", ct.day, months[(ct.month - 1) % 12], ct.hour, ct.minute);
    if (strcmp(buf, clock_text) != 0) { strncpy_safe(clock_text, buf, sizeof clock_text); damage_taskbar(); }
}

static void subscribe_input(void) {
    if (kbd >= 0 && port_alive(kbd)) return;
    if (kbd >= 0) handle_close(kbd);
    kbd = name_lookup("klavye");
    if (kbd < 0) return;
    struct ipc_msg m, r;
    msg_init(&m, KBD_SUBSCRIBE);
    m.cap = srv;
    if (ipc_call(kbd, &m, &r) < 0) { handle_close(kbd); kbd = -1; }
}

static void handle(struct ipc_msg *m) {
    switch (m->type) {
    case KBD_EVENT:
        key_event((uint32_t)m->arg[0], (int)m->arg[1], m->arg[2] != 0);
        break;
    case MOUSE_EVENT:
        mouse_event((int)m->arg[0], (int)m->arg[1], (int)m->arg[2], (int)m->arg[3]);
        break;
    case MOUSE_ABS_EVENT: {                      /* tablet: ekrandaki yere cevir */
        int x = (int)(m->arg[0] * (W - 1) / MOUSE_ABS_MAX), y = (int)(m->arg[1] * (H - 1) / MOUSE_ABS_MAX);
        mouse_event(x - mx, y - my, (int)m->arg[2], (int)m->arg[3]);
        break;
    }
    case IPC_TYPE_TIMER:
        update_clock();
        subscribe_input();
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i].used && !port_alive(clients[i].port)) clients[i].dead = true;
        break;
    default: {
        int64_t r = handle_request(m);
        if (m->reply >= 0) {
            struct ipc_msg resp;
            msg_init(&resp, m->type);
            resp.arg[0] = r; resp.arg[1] = m->arg[1];
            ipc_reply(m, &resp);
        }
    }
    }
    if (m->cap >= 0) handle_close(m->cap);
}

int main(void) {
    struct fb_info fi;
    if (fb_info(&fi) < 0) { printf("pencere: ekran bilgisi alınamadı\n"); return 1; }
    W = (int)fi.width; H = (int)fi.height; fb_stride = (int)(fi.pitch / 4);
    desk_h = H - BAR_H;
    back = malloc((size_t)W * H * 4);
    wallpaper = malloc((size_t)W * desk_h * 4);
    if (!back || !wallpaper) { printf("pencere: bellek yetmedi\n"); return 1; }

    srv = port_create();
    if (srv < 0 || name_register("pencere", srv) < 0) { printf("pencere: kayıt başarısız\n"); return 1; }

    fb = fb_map();
    if ((long)fb < 0) { printf("pencere: ekran alınamadı (%ld)\n", (long)fb); return 1; }

    gfx_init(&bc, back, W, H, W);
    make_wallpaper();
    load_mode();                                  /* kayitli cozunurluk (ekran uygulamasi) */
    mx = W / 2; my = H / 2;
    update_clock();
    subscribe_input();
    timer_set(srv, 1000, 1000);
    add_damage(rect_make(0, 0, W, H));
    flush_damage();
    printf("pencere: masaüstü hazır (%dx%d)\n", W, H);

    long quit_at = 0;
    for (;;) {
        struct ipc_msg m;
        if (port_recv(srv, &m) < 0) continue;
        handle(&m);
        for (int n = 0; n < 128 && port_recv_nb(srv, &m) == 0; n++) handle(&m);   /* birikenleri isle */
        for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].used && clients[i].dead) drop_client(&clients[i]);
        flush_damage();
        if (quitting) {
            if (!quit_at) quit_at = uptime_ms();
            /* pencereler kapandi ya da 3 saniye gecti: cik (cekirdek konsolu geri cizer) */
            if (!task_count() || uptime_ms() - quit_at > 3000) break;
        }
    }
    printf("pencere: oturum kapatıldı\n");
    return 0;
}
