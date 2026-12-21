/* openHorizon - gui: a small desktop in grayscale.

   The shell's gui command switches the screen to a VESA graphics mode
   (through the BIOS), starts the PS/2 mouse and shows a plain desktop:
   Files, a text reader, Serenity apps, About, and Shell to come back.
   Everything is black, white and greys; only Serenity apps draw in colour.

   gui run C:\hello.ser    opens the desktop and starts that app at once
                           (Serenity Studio for Windows uses this). */
#include "oh.h"
#include "serenity.h"

/* Serenity Studio for Windows builds this file too (-DOH_HOSTED): the same
   desktop, with Windows standing in for the graphics card, mouse and timer
   (see the ohg_ functions at the end). */
#ifdef OH_HOSTED
#define BACK_LABEL "Back to Studio"
#define LEAVE_NAME "Studio"
#define pop(k) ((void)0)
#else
#define BACK_LABEL "Power off"
#define LEAVE_NAME "Power off"
#endif

/* ---------------------------------------------------------------- colours */
#define C_BLACK  0x000000
#define C_INK    0x1A1A1A
#define C_DARK   0x3C3C3C
#define C_MID    0x7A7A7A
#define C_LIGHT  0xC8C8C8
#define C_PAPER  0xF2F2F2
#define C_WHITE  0xFFFFFF

/* ---------------------------------------------------------------- the screen */
static u32 *fb, *bb;                    /* the screen; the picture we build */
static int W, H, pitch;                 /* pitch in pixels */
static const u8 *font;
static int clip_x0, clip_y0, clip_x1, clip_y1;

static void clip_all(void) { clip_x0 = 0; clip_y0 = 0; clip_x1 = W; clip_y1 = H; }
static void clip_to(int x, int y, int w, int h) {
    clip_x0 = MAX(x, 0); clip_y0 = MAX(y, 0); clip_x1 = MIN(x + w, W); clip_y1 = MIN(y + h, H);
}
static void fill(int x, int y, int w, int h, u32 c) {
    int x0 = MAX(x, clip_x0), y0 = MAX(y, clip_y0), x1 = MIN(x + w, clip_x1), y1 = MIN(y + h, clip_y1);
    for (int j = y0; j < y1; j++) { u32 *p = bb + j * W; for (int i = x0; i < x1; i++) p[i] = c; }
}
static void pset(int x, int y, u32 c) { if (x >= clip_x0 && y >= clip_y0 && x < clip_x1 && y < clip_y1) bb[y * W + x] = c; }
static void frame(int x, int y, int w, int h, u32 c) {
    fill(x, y, w, 1, c); fill(x, y + h - 1, w, 1, c); fill(x, y, 1, h, c); fill(x + w - 1, y, 1, h, c);
}
static void glyph(int x, int y, u8 ch, u32 c) {
    const u8 *g = font + ch * 16;
    for (int r = 0; r < 16; r++) { u8 bits = g[r]; if (!bits) continue; for (int b = 0; b < 8; b++) if (bits & (0x80 >> b)) pset(x + b, y + r, c); }
}
static int text(int x, int y, const char *s, u32 c) { for (; *s; s++, x += 8) glyph(x, y, (u8)*s, c); return x; }
static int text_n(int x, int y, const char *s, int max, u32 c) {   /* at most max characters, "..." if cut */
    int n = strlen(s);
    if (n <= max) return text(x, y, s, c);
    for (int i = 0; i < max - 3 && i < n; i++) glyph(x + i * 8, y, (u8)s[i], c);
    return text(x + (max - 3) * 8, y, "...", c);
}
static void ring(int cx, int cy, int r, int t, u32 c) {           /* the openHorizon "o" */
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) {
        int d = x * x + y * y;
        if (d <= r * r && d >= (r - t) * (r - t)) pset(cx + x, cy + y, c);
    }
}

#ifndef OH_HOSTED
/* ---------------------------------------------------------------- VESA graphics */
#define VBE_SEG 0x1000                          /* the disk transfer buffer at 0x10000: free while we ask */
static u16 vbe_mode;

static bool vbe_start(void) {
    u8 *info = (u8 *)0x10000;
    struct biosregs r;
    memset(info, 0, 512); memcpy(info, "VBE2", 4);
    memset(&r, 0, sizeof r); r.eax = 0x4F00; r.es = VBE_SEG; r.edi = 0;
    if (!bios_int(0x10, &r) || (r.eax & 0xFFFF) != 0x004F || memcmp(info, "VESA", 4)) return false;
    u16 modes[128]; int n = 0;
    u16 *list = (u16 *)(uptr)(*(u16 *)(info + 16) * 16 + *(u16 *)(info + 14));
    while (n < 127 && list[n] != 0xFFFF) { modes[n] = list[n]; n++; }
    int best = -1, best_score = -1;
    u32 best_fb = 0; int bw = 0, bh = 0, bp = 0;
    for (int i = 0; i < n; i++) {
        u8 *mi = (u8 *)0x10200;
        memset(mi, 0, 256);
        memset(&r, 0, sizeof r); r.eax = 0x4F01; r.ecx = modes[i]; r.es = VBE_SEG; r.edi = 0x200;
        if (!bios_int(0x10, &r) || (r.eax & 0xFFFF) != 0x004F) continue;
        u16 attr = *(u16 *)mi;
        int w = *(u16 *)(mi + 18), h = *(u16 *)(mi + 20), bpp = mi[25];
        if ((attr & 0x91) != 0x91 || bpp != 32 || !*(u32 *)(mi + 40)) continue;   /* supported, graphics, linear */
        int score = w == 1024 && h == 768 ? 100000 : w <= 1024 && h <= 768 ? w * h / 16 : 1;
        if (w < 640 || h < 480) continue;
        if (score > best_score) { best_score = score; best = modes[i]; best_fb = *(u32 *)(mi + 40); bw = w; bh = h; bp = *(u16 *)(mi + 16); }
    }
    if (best < 0) return false;
    memset(&r, 0, sizeof r); r.eax = 0x4F02; r.ebx = (u32)best | 0x4000;
    if (!bios_int(0x10, &r) || (r.eax & 0xFFFF) != 0x004F) return false;
    vbe_mode = (u16)best; fb = (u32 *)(uptr)best_fb; W = bw; H = bh; pitch = bp / 4;
    g_graphics = true;
    return true;
}
static void vbe_stop(void) {
    struct biosregs r; memset(&r, 0, sizeof r); r.eax = 0x0003;
    bios_int(0x10, &r);
    g_graphics = false;
    outb(0x3D4, 0x0A); outb(0x3D5, 13); outb(0x3D4, 0x0B); outb(0x3D5, 14);
}

/* ---------------------------------------------------------------- the PS/2 mouse */
static volatile int m_dx, m_dy, m_wheel, m_btn;
static volatile u8 m_q[16]; static volatile int m_qh, m_qt;   /* left-button changes, in order */
static u8 pkt[4]; static int pkt_i, pkt_len = 3;

static void kbc_wait_w(void) { for (int i = 0; i < 200000 && (inb(0x64) & 2); i++) {} }
static bool kbc_wait_r(void) { for (int i = 0; i < 200000; i++) if (inb(0x64) & 1) return true; return false; }
static u8 aux(u8 v) {                                              /* a byte to the mouse; its answer */
    kbc_wait_w(); outb(0x64, 0xD4); kbc_wait_w(); outb(0x60, v);
    return kbc_wait_r() ? inb(0x60) : 0;
}
static void mouse_irq(void) {
    u8 st = inb(0x64);
    if (!(st & 1)) return;
    u8 b = inb(0x60);
    if (pkt_i == 0 && !(b & 8)) return;                            /* out of step: wait for a first byte */
    pkt[pkt_i++] = b;
    if (pkt_i < pkt_len) return;
    pkt_i = 0;
    if (pkt[0] & 0xC0) return;                                     /* overflow */
    m_dx += (int)pkt[1] - ((pkt[0] & 0x10) ? 256 : 0);
    m_dy -= (int)pkt[2] - ((pkt[0] & 0x20) ? 256 : 0);
    if (pkt_len == 4) m_wheel += (i8)(pkt[3] << 4) >> 4;
    if ((pkt[0] ^ m_btn) & 1) { m_q[m_qh % 16] = pkt[0] & 1; m_qh++; }
    m_btn = pkt[0] & 7;
}
static void mouse_start(void) {
    cli();
    kbc_wait_w(); outb(0x64, 0xA8);                                /* the mouse port on */
    kbc_wait_w(); outb(0x64, 0x20); kbc_wait_r();
    u8 cfg = inb(0x60);
    cfg |= 0x02; cfg &= ~0x20;                                     /* its interrupt on, its clock on */
    kbc_wait_w(); outb(0x64, 0x60); kbc_wait_w(); outb(0x60, cfg);
    aux(0xF6);                                                     /* defaults */
    aux(0xF3); aux(200); aux(0xF3); aux(100); aux(0xF3); aux(80);  /* the wheel's knock */
    aux(0xF2); u8 id = kbc_wait_r() ? inb(0x60) : 0;
    pkt_len = id == 3 ? 4 : 3; pkt_i = 0;
    aux(0xF4);                                                     /* report movement */
    while (inb(0x64) & 1) inb(0x60);
    m_dx = m_dy = m_wheel = m_btn = 0; m_qh = m_qt = 0;
    irq_set_handler(12, mouse_irq);
    sti();
}
static void mouse_stop(void) {
    cli();
    aux(0xF5);
    kbc_wait_w(); outb(0x64, 0x20); kbc_wait_r();
    u8 cfg = inb(0x60) & ~0x02;
    kbc_wait_w(); outb(0x64, 0x60); kbc_wait_w(); outb(0x60, cfg);
    while (inb(0x64) & 1) inb(0x60);
    outb(0xA1, inb(0xA1) | 0x10);
    irq_set_handler(12, NULL);
    sti();
}
#endif /* OH_HOSTED */

/* ---------------------------------------------------------------- windows */
#define TOP_H   26
#define TITLE_H 22
#define MAXWIN  12
#define ROW_H   20
#define TOOL_H  28
enum { W_FILES = 1, W_TEXT, W_SER, W_ABOUT, W_MSG, W_USAGE };

struct gwin {
    int kind;
    int x, y, w, h;                     /* the client area (below the title bar) */
    char title[80];
    /* Files */
    char path[256]; int sel, scroll, count;
    /* Text, and messages */
    char **lines; int nlines, top;
    /* Serenity */
    ser_vm *vm; char *src; char folder[256]; char status[96];
    bool started, failed, quitting; u32 next_tick;
};
static struct gwin *wins[MAXWIN];       /* bottom to top */
static int nwin;
static bool dirty, leave;
static int mx, my, mbtn;
static struct gwin *drag; static int drag_dx, drag_dy;
static struct gwin *pressed_in;         /* the Serenity app a button went down in */
static u32 last_click_t; static int last_click_item = -1; static struct gwin *last_click_w;
static int hover_icon = -1;

static struct gwin *top_win(void) { return nwin ? wins[nwin - 1] : NULL; }
static void raise(struct gwin *g) {
    int i = 0; while (i < nwin && wins[i] != g) i++;
    if (i == nwin) return;
    memmove(wins + i, wins + i + 1, (nwin - i - 1) * sizeof *wins);
    wins[nwin - 1] = g; dirty = true;
}
static void free_lines(struct gwin *g) { for (int i = 0; i < g->nlines; i++) kfree(g->lines[i]); kfree(g->lines); g->lines = NULL; g->nlines = 0; }
static void close_win(struct gwin *g) {
    int i = 0; while (i < nwin && wins[i] != g) i++;
    if (i == nwin) return;
    memmove(wins + i, wins + i + 1, (nwin - i - 1) * sizeof *wins);
    nwin--;
    if (g->vm) ser_free(g->vm);
    kfree(g->src); free_lines(g);
    if (drag == g) drag = NULL;
    if (pressed_in == g) pressed_in = NULL;
    kfree(g);
    dirty = true;
}
static struct gwin *new_win(int kind, const char *title, int w, int h) {
    if (nwin == MAXWIN) close_win(wins[0]);
    struct gwin *g = kzalloc(sizeof *g);
    if (!g) return NULL;
    g->kind = kind; strlcpy(g->title, title, sizeof g->title);
    g->w = MIN(w, W - 4); g->h = MIN(h, H - TOP_H - TITLE_H - 4);
    static int cascade;
    g->x = 140 + cascade * 26; g->y = TOP_H + TITLE_H + 20 + cascade * 26;
    cascade = (cascade + 1) % 8;
    if (g->x + g->w > W - 2) g->x = MAX(W - g->w - 2, 2);
    if (g->y + g->h > H - 2) g->y = MAX(H - g->h - 2, TOP_H + TITLE_H);
    wins[nwin++] = g; dirty = true;
    return g;
}
static void add_line(struct gwin *g, const char *s, int len) {
    if (g->nlines % 64 == 0) { char **nl = krealloc(g->lines, (g->nlines + 64) * sizeof *nl); if (!nl) return; g->lines = nl; }
    char *l = kmalloc(len + 1); if (!l) return;
    memcpy(l, s, len); l[len] = 0;
    for (int i = 0; i < len; i++) if (l[i] == '\t') l[i] = ' ';
    g->lines[g->nlines++] = l;
}
static void set_text(struct gwin *g, const char *s, u32 n) {
    free_lines(g);
    u32 a = 0;
    for (u32 i = 0; i <= n; i++) if (i == n || s[i] == '\n') {
        u32 b = i; if (b > a && s[b - 1] == '\r') b--;
        if (i < n || b > a) add_line(g, s + a, (int)(b - a));
        a = i + 1;
    }
}
static void message(const char *title, const char *msg) {
    struct gwin *g = new_win(W_MSG, title, 420, 120);
    if (!g) return;
    set_text(g, msg, strlen(msg));
    g->x = (W - g->w) / 2; g->y = (H - g->h) / 2;
}

/* ---------------------------------------------------------------- Files */
static void join(char *out, int size, const char *dir, const char *name) {
    int n = strlen(dir);
    snprintf(out, size, "%s%s%s", dir, n && dir[n - 1] == '\\' ? "" : "\\", name);
}
static struct fnode *nth_child(struct fnode *d, int k) {
    int i = 0;
    for (struct fnode *c = d->child; c; c = c->next) {
        if (c->name[0] == '.') continue;
        if (i++ == k) return c;
    }
    return NULL;
}
/* the root view lists the drives */
static int drive_list(char *letters_out) {
    int n = 0;
    for (char L = 'A'; L <= 'Z'; L++) {
        char p[4] = { L, ':', '\\', 0 };
        if (sh_resolve(p)) letters_out[n++] = L;
    }
    return n;
}
static void files_open(const char *path);
static void text_open(const char *path);
static void ser_open(const char *path);

static void files_activate(struct gwin *g, int k) {
    if (!g->path[0]) {
        char ls[26]; int n = drive_list(ls);
        if (k < n) { snprintf(g->path, sizeof g->path, "%c:\\", ls[k]); g->sel = 0; g->scroll = 0; }
    } else {
        struct fnode *d = sh_resolve(g->path);
        struct fnode *c = d && fs_load(d) ? nth_child(d, k) : NULL;
        if (!c) return;
        char p[256]; join(p, sizeof p, g->path, c->name);
        if (c->dir) { strlcpy(g->path, p, sizeof g->path); g->sel = 0; g->scroll = 0; }
        else {
            const char *dot = strrchr(c->name, '.');
            if (dot && !strcasecmp(dot, ".ser")) ser_open(p);
            else text_open(p);
        }
    }
    snprintf(g->title, sizeof g->title, "Files - %s", g->path[0] ? g->path : "Drives");
    dirty = true;
}
static void files_up(struct gwin *g) {
    int n = strlen(g->path);
    if (n <= 3) g->path[0] = 0;
    else {
        while (n > 3 && g->path[n - 1] != '\\') n--;
        if (n > 3) n--;
        g->path[n] = 0;
        if (n == 2) strlcat(g->path, "\\", sizeof g->path);
    }
    g->sel = 0; g->scroll = 0;
    snprintf(g->title, sizeof g->title, "Files - %s", g->path[0] ? g->path : "Drives");
    dirty = true;
}
static void files_paint(struct gwin *g) {
    fill(g->x, g->y, g->w, TOOL_H, C_LIGHT);
    fill(g->x, g->y + TOOL_H - 1, g->w, 1, C_MID);
    frame(g->x + 6, g->y + 4, 44, 20, C_INK); fill(g->x + 7, g->y + 5, 42, 18, C_WHITE);
    text(g->x + 12, g->y + 6, "Up", g->path[0] ? C_INK : C_MID);
    glyph(g->x + 32, g->y + 6, 0x18, g->path[0] ? C_INK : C_MID);
    text_n(g->x + 60, g->y + 6, g->path[0] ? g->path : "Drives", (g->w - 70) / 8, C_INK);
    int y0 = g->y + TOOL_H, rows = (g->h - TOOL_H) / ROW_H;
    char ls[26]; struct fnode *d = NULL;
    int n;
    if (!g->path[0]) n = drive_list(ls);
    else {
        d = sh_resolve(g->path);
        n = 0;
        if (d && fs_load(d)) for (struct fnode *c = d->child; c; c = c->next) if (c->name[0] != '.') n++;
        if (!d) { text(g->x + 10, y0 + 10, "This folder is gone.", C_DARK); return; }
    }
    g->count = n;
    g->scroll = CLAMP(g->scroll, 0, MAX(n - rows, 0));
    if (!n) text(g->x + 10, y0 + 10, "(empty)", C_MID);
    for (int r = 0; r < rows && g->scroll + r < n; r++) {
        int k = g->scroll + r, y = y0 + r * ROW_H;
        bool sel = k == g->sel;
        if (sel) fill(g->x, y, g->w, ROW_H, C_INK);
        u32 ink = sel ? C_WHITE : C_INK, dim = sel ? C_LIGHT : C_MID;
        if (!g->path[0]) {
            char p[4] = { ls[k], ':', '\\', 0 };
            struct fnode *root = sh_resolve(p);
            fill(g->x + 10, y + 5, 16, 11, dim); fill(g->x + 12, y + 7, 3, 3, ink);
            char t[80]; snprintf(t, sizeof t, "%c:  %s", ls[k], ls[k] == 'R' ? "RAM disk" : root ? root->name : "");
            text_n(g->x + 34, y + 2, t, (g->w - 44) / 8, ink);
        } else {
            struct fnode *c = nth_child(d, k);
            if (!c) break;
            if (c->dir) { fill(g->x + 10, y + 6, 7, 3, dim); fill(g->x + 10, y + 8, 16, 9, dim); }
            else { frame(g->x + 12, y + 3, 12, 15, dim); fill(g->x + 14, y + 7, 8, 1, dim); fill(g->x + 14, y + 10, 8, 1, dim); fill(g->x + 14, y + 13, 6, 1, dim); }
            char sz[24] = "";
            if (!c->dir) size_str(c->size, sz);
            int namew = (g->w - 44 - 90) / 8;
            text_n(g->x + 34, y + 2, c->name, namew, ink);
            text(g->x + g->w - 10 - (int)strlen(sz) * 8, y + 2, sz, dim);
        }
    }
    if (n > rows) {                                               /* a scroll bar */
        int th = MAX((g->h - TOOL_H) * rows / n, 16), ty = y0 + (g->h - TOOL_H - th) * g->scroll / MAX(n - rows, 1);
        fill(g->x + g->w - 5, ty, 4, th, C_MID);
    }
}
static void files_click(struct gwin *g, int x, int y) {
    if (y < TOOL_H) { if (x >= 6 && x < 50 && g->path[0]) files_up(g); return; }
    int k = g->scroll + (y - TOOL_H) / ROW_H;
    if (k >= g->count) return;
    u32 now = time_ms();
    bool dbl = last_click_w == g && last_click_item == k && now - last_click_t < 500;
    g->sel = k; dirty = true;
    last_click_w = g; last_click_item = k; last_click_t = now;
    if (dbl) { last_click_item = -1; files_activate(g, k); }
}
static void files_key(struct gwin *g, int k) {
    int rows = (g->h - TOOL_H) / ROW_H;
    if (k == KEY_UP && g->sel > 0) g->sel--;
    else if (k == KEY_DOWN && g->sel < g->count - 1) g->sel++;
    else if (k == KEY_PGUP) g->sel = MAX(g->sel - rows, 0);
    else if (k == KEY_PGDN) g->sel = MIN(g->sel + rows, g->count - 1);
    else if (k == KEY_ENTER) { files_activate(g, g->sel); return; }
    else if (k == KEY_BACKSPACE && g->path[0]) { files_up(g); return; }
    else return;
    if (g->sel < g->scroll) g->scroll = g->sel;
    if (g->sel >= g->scroll + rows) g->scroll = g->sel - rows + 1;
    dirty = true;
}
static void files_open(const char *path) {
    struct gwin *g = new_win(W_FILES, "Files - Drives", 460, 360);
    if (!g) return;
    if (path) { strlcpy(g->path, path, sizeof g->path); snprintf(g->title, sizeof g->title, "Files - %s", path); }
}

/* ---------------------------------------------------------------- the text reader */
static void text_paint(struct gwin *g) {
    fill(g->x, g->y, g->w, g->h, C_WHITE);
    int rows = (g->h - 8) / 16, cols = (g->w - 16) / 8;
    g->top = CLAMP(g->top, 0, MAX(g->nlines - rows, 0));
    for (int r = 0; r < rows && g->top + r < g->nlines; r++) {
        const char *s = g->lines[g->top + r];
        for (int i = 0; i < cols && s[i]; i++) glyph(g->x + 8 + i * 8, g->y + 4 + r * 16, (u8)s[i], C_INK);
    }
    if (g->nlines > rows) {
        int th = MAX(g->h * rows / g->nlines, 16), ty = g->y + (g->h - th) * g->top / MAX(g->nlines - rows, 1);
        fill(g->x + g->w - 5, ty, 4, th, C_MID);
    }
}
static void text_key(struct gwin *g, int k) {
    int rows = (g->h - 8) / 16;
    switch (k) {
    case KEY_UP: g->top--; break; case KEY_DOWN: g->top++; break;
    case KEY_PGUP: g->top -= rows - 1; break; case KEY_PGDN: case ' ': g->top += rows - 1; break;
    case KEY_HOME: g->top = 0; break; case KEY_END: g->top = g->nlines; break;
    default: return;
    }
    dirty = true;
}
static void text_open(const char *path) {
    struct fnode *f = sh_resolve(path);
    if (!f || f->dir || !fs_load(f)) { message("Can't open it", "That file can't be read."); return; }
    const char *name = strrchr(path, '\\'); name = name ? name + 1 : path;
    struct gwin *g = new_win(W_TEXT, name, 600, 420);
    if (!g) return;
    u32 n = MIN(f->size, 4u << 20);
    bool binary = false;
    for (u32 i = 0; i < MIN(n, 4096u); i++) if (!f->data[i]) { binary = true; break; }
    if (binary) { const char *m = "This file isn't text.\nType  hex <file>  in the shell to see its bytes."; set_text(g, m, strlen(m)); }
    else set_text(g, (const char *)f->data, n);
}

/* ---------------------------------------------------------------- Serenity apps */
static void *h_alloc(void *c, unsigned n) { (void)c; return kzalloc(n); }
static void h_free(void *c, void *p) { (void)c; kfree(p); }
static void h_print(void *c, const char *t) { struct gwin *g = c; strlcpy(g->status, t, sizeof g->status); dirty = true; serial_puts(t); serial_puts("\n"); }
static void h_window(void *c, const char *title, int w, int h) {
    struct gwin *g = c;
    strlcpy(g->title, title, sizeof g->title);
    g->w = MIN(w, W - 4); g->h = MIN(h + 18, H - TOP_H - TITLE_H - 4);
    if (g->x + g->w > W - 2) g->x = MAX(W - g->w - 2, 2);
    if (g->y + g->h > H - 2) g->y = MAX(H - g->h - 2, TOP_H + TITLE_H);
    dirty = true;
}
static void h_beep(void *c, int hz, int ms) { (void)c; beep((u32)CLAMP(hz, 40, 15000), (u32)CLAMP(ms, 1, 1000)); }
static unsigned h_ms(void *c) { (void)c; return time_ms(); }
static void h_clock(void *c, int *y, int *mo, int *d, int *h, int *mi, int *s) {
    (void)c; struct rtc_time t; rtc_read(&t);
    *y = t.year; *mo = t.month; *d = t.day; *h = t.hour; *mi = t.min; *s = t.sec;
}
/* save() and load(): files called <name>.dat beside the app */
static void data_path(struct gwin *g, const char *name, char *out, int size) {
    char fn[80]; int j = 0;
    for (int i = 0; name[i] && j < 60; i++) { char ch = name[i]; fn[j++] = isalnum(ch) || ch == '-' || ch == '_' ? ch : '_'; }
    fn[j] = 0; strlcat(fn, ".dat", sizeof fn);
    join(out, size, g->folder, fn);
}
static int h_save(void *c, const char *name, const char *data, unsigned len) {
    char p[300]; data_path(c, name, p, sizeof p);
    char hp[300];
    if (!sh_abs_path(p, hp, sizeof hp)) return 0;
    struct fnode *f = fs_lookup(hp);
    if (!f) f = fs_create(hp, false);
    if (!f && sh_abs_path("R:\\", hp, sizeof hp)) {               /* a CD: keep it on the RAM disk */
        char q[300]; data_path(c, name, q, sizeof q);
        const char *fn = strrchr(q, '\\'); snprintf(p, sizeof p, "R:\\%s", fn ? fn + 1 : q);
        if (sh_abs_path(p, hp, sizeof hp)) { f = fs_lookup(hp); if (!f) f = fs_create(hp, false); }
    }
    return f && !f->dir && fs_write(f, data, len);
}
static char *h_load(void *c, const char *name, unsigned *len) {
    char p[300]; data_path(c, name, p, sizeof p);
    struct fnode *f = sh_resolve(p);
    if (!f) { const char *fn = strrchr(p, '\\'); char q[300]; snprintf(q, sizeof q, "R:\\%s", fn ? fn + 1 : p); f = sh_resolve(q); }
    if (!f || f->dir || !fs_load(f)) return NULL;
    char *m = kmalloc(f->size + 1);
    if (!m) return NULL;
    memcpy(m, f->data, f->size); m[f->size] = 0; *len = f->size;
    return m;
}
static void h_quit(void *c) { struct gwin *g = c; g->quitting = true; }

static void ser_fail(struct gwin *g) {
    g->failed = true;
    snprintf(g->status, sizeof g->status, "Stopped: %s", ser_error(g->vm));
    serial_puts("serenity: "); serial_puts(ser_error(g->vm)); serial_puts("\n");
    dirty = true;
}
static void ser_after(struct gwin *g) {
    if (g->failed) return;
    if (ser_event(g->vm, "draw")) { ser_fail(g); return; }
    if (ser_dirty(g->vm)) dirty = true;
}
static void ser_tick(struct gwin *g) {
    if (g->failed) return;
    u32 now = time_ms();
    if (!g->started) {
        g->started = true; g->next_tick = now;
        if (ser_event(g->vm, "start")) { ser_fail(g); return; }
        ser_after(g); return;
    }
    if ((int)(now - g->next_tick) < 0) return;
    g->next_tick += 33;
    if ((int)(now - g->next_tick) > 200) g->next_tick = now + 33;
    if (ser_event(g->vm, "tick")) { ser_fail(g); return; }
    ser_after(g);
}
static void ser_paint(struct gwin *g) {
    int cw = ser_width(g->vm), ch = ser_height(g->vm);
    const unsigned *px = ser_pixels(g->vm);
    int vh = g->h - 18;
    fill(g->x, g->y, g->w, g->h, C_PAPER);
    for (int y = 0; y < ch && y < vh; y++) {
        int sy = g->y + y; if (sy < clip_y0 || sy >= clip_y1) continue;
        u32 *d = bb + sy * W;
        for (int x = 0; x < cw && x < g->w; x++) { int sx = g->x + x; if (sx >= clip_x0 && sx < clip_x1) d[sx] = px[y * cw + x] & 0xFFFFFF; }
    }
    fill(g->x, g->y + g->h - 18, g->w, 18, g->failed ? C_INK : C_LIGHT);
    text_n(g->x + 6, g->y + g->h - 17, g->status, (g->w - 12) / 8, g->failed ? C_WHITE : C_INK);
}
static const char *key_name(int key, char *one) {
    switch (key) {
    case KEY_ENTER: return "enter"; case KEY_BACKSPACE: return "backspace"; case KEY_TAB: return "tab";
    case KEY_ESC: return "esc"; case ' ': return "space"; case KEY_UP: return "up"; case KEY_DOWN: return "down";
    case KEY_LEFT: return "left"; case KEY_RIGHT: return "right"; case KEY_HOME: return "home"; case KEY_END: return "end";
    case KEY_PGUP: return "pageup"; case KEY_PGDN: return "pagedown"; case KEY_DELETE: return "delete";
    }
    if (key >= KEY_F1 && key <= KEY_F12) { int n = key - KEY_F1 + 1; one[0] = 'f'; if (n >= 10) { one[1] = '1'; one[2] = (char)('0' + n - 10); one[3] = 0; } else { one[1] = (char)('0' + n); one[2] = 0; } return one; }
    if (key > 32 && key < 127) { one[0] = (char)key; one[1] = 0; return one; }
    return NULL;
}
static void ser_open(const char *path) {
    struct fnode *f = sh_resolve(path);
    if (!f || f->dir || !fs_load(f)) { message("Can't open it", "That app can't be read."); return; }
    struct gwin *g = new_win(W_SER, "Serenity app", 320, 240);
    if (!g) return;
    strlcpy(g->folder, path, sizeof g->folder);
    char *slash = strrchr(g->folder, '\\'); if (slash) slash[slash == g->folder + 2 ? 1 : 0] = 0;
    g->src = kmalloc(f->size + 1);
    if (!g->src) { close_win(g); return; }
    memcpy(g->src, f->data, f->size); g->src[f->size] = 0;
    struct ser_host h = { g, h_alloc, h_free, h_print, h_window, h_beep, h_ms, h_clock, h_save, h_load, h_quit, font };
    g->vm = ser_new(&h);
    if (!g->vm) { close_win(g); message("Serenity", "Not enough memory for the app."); return; }
    strlcpy(g->status, "Serenity " SER_VERSION, sizeof g->status);
    if (ser_load(g->vm, g->src)) {
        char m[200]; snprintf(m, sizeof m, "This app has a mistake:\n%s", ser_error(g->vm));
        serial_puts("serenity: "); serial_puts(ser_error(g->vm)); serial_puts("\n");
        close_win(g); message("Serenity", m); return;
    }
    strlcpy(g->title, ser_title(g->vm), sizeof g->title);
    h_window(g, ser_title(g->vm), ser_width(g->vm), ser_height(g->vm));
}

/* ---------------------------------------------------------------- About */
static void about_paint(struct gwin *g) {
    fill(g->x, g->y, g->w, g->h, C_WHITE);
    ring(g->x + g->w / 2, g->y + 62, 40, 9, C_INK);
    char t[96];
    snprintf(t, sizeof t, "%s %s", OS_NAME, OS_VERSION);
#ifndef OH_HOSTED
    strlcat(t, " GUI", sizeof t);
#endif
    text(g->x + (g->w - (int)strlen(t) * 8) / 2, g->y + 118, t, C_BLACK);
    const char *sub = "the open-source base of HorizonOS";
    text(g->x + (g->w - (int)strlen(sub) * 8) / 2, g->y + 138, sub, C_MID);
    char v[16], b[52]; cpu_info(v, b);
    snprintf(t, sizeof t, "Processor  %s", b[0] ? b : v);
    text_n(g->x + 20, g->y + 172, t, (g->w - 40) / 8, C_INK);
    snprintf(t, sizeof t, "Memory     %u MB", g_boot->mem_top >> 20);
    text(g->x + 20, g->y + 190, t, C_INK);
    snprintf(t, sizeof t, "Screen     %d x %d", W, H);
    text(g->x + 20, g->y + 208, t, C_INK);
    snprintf(t, sizeof t, "Serenity   %s", SER_VERSION);
    text(g->x + 20, g->y + 226, t, C_INK);
}
#ifndef OH_HOSTED
/* ---------------------------------------------------------------- Usage: Pops per second */
static void usage_paint(struct gwin *g) {
    const struct pop_stats *s = pops_stats();
    fill(g->x, g->y, g->w, g->h, C_WHITE);
    char t[96];
    snprintf(t, sizeof t, "%u", s->per_sec);
    for (int i = 0; t[i]; i++) {                                   /* the number, 3 times as big */
        const u8 *gl = font + (u8)t[i] * 16;
        for (int r = 0; r < 16; r++) for (int b = 0; b < 8; b++) if (gl[r] & (0x80 >> b)) fill(g->x + 16 + i * 24 + b * 3, g->y + 8 + r * 3, 3, 3, C_BLACK);
    }
    text(g->x + 16 + (int)strlen(t) * 24 + 8, g->y + 34, "Pops per second", C_MID);
    snprintf(t, sizeof t, "Last minute %u    Busiest %u    All %u", pops_average(), s->peak, s->total);
    text_n(g->x + 16, g->y + 70, t, (g->w - 32) / 8, C_INK);
    u32 big = 1; for (int k = 0; k < POP_KINDS; k++) if (s->kind[k] > big) big = s->kind[k];
    int bx = g->x + 150, bw = g->w - 150 - 80;
    for (int k = 0; k < POP_KINDS; k++) {
        int y = g->y + 96 + k * 22;
        text(g->x + 16, y, pop_name(k), C_INK);
        int n = (int)((u64)s->kind[k] * (u32)bw / big); if (s->kind[k] && !n) n = 1;
        fill(bx, y + 2, bw, 12, C_PAPER); fill(bx, y + 2, n, 12, C_DARK);
        snprintf(t, sizeof t, "%u", s->kind[k]);
        text(bx + bw + 8, y, t, C_INK);
    }
    int gy = g->y + 96 + POP_KINDS * 22 + 14, gh = g->h - (gy - g->y) - 14;
    if (gh > 20) {
        text(g->x + 16, gy - 2, "Last minute", C_MID);
        int top = gy + 18, hh = gy + gh - top;
        fill(g->x + 16, top, g->w - 32, hh, C_PAPER);
        u32 mx = 1; for (int i = 0; i < s->nhist; i++) if (s->hist[i] > mx) mx = s->hist[i];
        int cw = (g->w - 32) / 60; if (cw < 1) cw = 1;
        for (int i = 0; i < s->nhist; i++) { int h = (int)((u64)s->hist[i] * (u32)hh / mx); fill(g->x + 16 + i * cw, top + hh - h, cw - 1 > 0 ? cw - 1 : 1, h, C_DARK); }
    }
}
#endif
static void msg_paint(struct gwin *g) {
    fill(g->x, g->y, g->w, g->h, C_WHITE);
    for (int i = 0; i < g->nlines; i++) text_n(g->x + 14, g->y + 14 + i * 18, g->lines[i], (g->w - 28) / 8, C_INK);
    frame(g->x + g->w - 74, g->y + g->h - 32, 60, 22, C_INK);
    text(g->x + g->w - 60, g->y + g->h - 29, "OK", C_INK);
}

/* ---------------------------------------------------------------- the desktop */
struct icon { const char *name; int kind; };
static const struct icon icons[] = { { "Files", 0 }, { "Read me", 1 },
#ifndef OH_HOSTED
    { "Usage", 4 },
#endif
    { "About", 2 }, { LEAVE_NAME, 3 } };
#define ICON_X 24
#define ICON_Y (TOP_H + 24)
#define ICON_STEP 92
static void icon_xy(int k, int *x, int *y) {                    /* a second column when the screen is short */
    int per = (H - ICON_Y - 30) / ICON_STEP; if (per < 1) per = 1;
    *x = ICON_X + (k / per) * 96; *y = ICON_Y + (k % per) * ICON_STEP;
}

static void icon_art(int k, int x, int y, u32 ink, u32 bg) {
    switch (k) {
    case 0: fill(x + 8, y + 12, 20, 8, ink); fill(x + 8, y + 18, 48, 32, ink); fill(x + 12, y + 24, 40, 2, bg); break;
    case 1: fill(x + 14, y + 8, 36, 46, ink); fill(x + 17, y + 11, 30, 40, bg);
            for (int i = 0; i < 5; i++) fill(x + 21, y + 17 + i * 7, i == 4 ? 14 : 22, 2, ink); break;
    case 2: ring(x + 32, y + 30, 22, 6, ink); break;
#ifndef OH_HOSTED
    case 3: ring(x + 32, y + 32, 20, 5, ink); fill(x + 24, y + 6, 16, 22, bg); fill(x + 29, y + 8, 6, 26, ink); break;
    case 4: fill(x + 8, y + 40, 8, 10, ink); fill(x + 20, y + 28, 8, 22, ink); fill(x + 32, y + 18, 8, 32, ink); fill(x + 44, y + 8, 8, 42, ink); break;
#else
    case 3: fill(x + 6, y + 10, 52, 40, ink); fill(x + 9, y + 18, 46, 29, bg); fill(x + 9, y + 12, 46, 4, bg);
            glyph(x + 13, y + 24, '>', ink); fill(x + 23, y + 36, 10, 2, ink); break;
#endif
    }
}
static void draw_desktop(void) {
    for (int y = TOP_H; y < H; y++) {                              /* a soft grey, darker towards the bottom */
        int v = 0x6A - (y - TOP_H) * 0x2A / H;
        u32 c = (u32)(v << 16 | v << 8 | v);
        u32 *p = bb + y * W; for (int x = 0; x < W; x++) p[x] = c;
    }
    ring(W / 2, (H + TOP_H) / 2, 120, 22, 0x5E5E5E);
    for (unsigned k = 0; k < ARRAY_LEN(icons); k++) {
        int x, y; icon_xy((int)k, &x, &y);
        bool hot = hover_icon == (int)k;
        if (hot) fill(x - 8, y - 4, 80, 86, 0x8A8A8A);
        icon_art(icons[k].kind, x, y, C_WHITE, hot ? 0x8A8A8A : 0x666666 - (u32)((y - TOP_H) * 0x2A / H) * 0x010101);
        int tw = strlen(icons[k].name) * 8;
        text(x + 32 - tw / 2 + 1, y + 61, icons[k].name, C_BLACK);
        text(x + 32 - tw / 2, y + 60, icons[k].name, C_WHITE);
    }
    /* the top bar */
    fill(0, 0, W, TOP_H, C_BLACK);
    ring(15, TOP_H / 2, 7, 2, C_WHITE);
    text(30, 5, OS_NAME, C_WHITE);
    struct rtc_time t; rtc_read(&t);
    static const char *const days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const mons[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    char c[40]; snprintf(c, sizeof c, "%s %d %s  %02d:%02d", days[t.wday % 7], t.day, mons[CLAMP(t.month, 1, 12) - 1], t.hour, t.min);
    text(W - 12 - (int)strlen(c) * 8, 5, c, C_WHITE);
#ifdef OH_HOSTED
    text(W / 2 - (int)strlen(BACK_LABEL) * 4, 5, BACK_LABEL, C_LIGHT);
#endif
}
static void draw_window(struct gwin *g, bool focused) {
    int x = g->x, y = g->y - TITLE_H, w = g->w, h = g->h + TITLE_H;
    clip_all();
    fill(x + 4, y + 4, w + 2, h + 2, 0x303030);                    /* a hard shadow */
    frame(x - 1, y - 1, w + 2, h + 2, C_BLACK);
    fill(x, y, w, TITLE_H, focused ? C_INK : C_MID);
    clip_to(x, y, w - 30, TITLE_H);
    text(x + 8, y + 3, g->title, focused ? C_WHITE : C_PAPER);
    clip_all();
    frame(x + w - 22, y + 4, 15, 14, C_WHITE);                     /* close */
    for (int i = 0; i < 7; i++) { pset(x + w - 18 + i, y + 7 + i, C_WHITE); pset(x + w - 12 - i, y + 7 + i, C_WHITE); }
    clip_to(g->x, g->y, g->w, g->h);
    switch (g->kind) {
    case W_FILES: fill(g->x, g->y, g->w, g->h, C_WHITE); files_paint(g); break;
    case W_TEXT: text_paint(g); break;
    case W_SER: ser_paint(g); break;
    case W_ABOUT: about_paint(g); break;
    case W_MSG: msg_paint(g); break;
#ifndef OH_HOSTED
    case W_USAGE: usage_paint(g); break;
#endif
    }
    clip_all();
}

/* the arrow */
static const char *const arrow[] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
    "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.....XXXXX ", "X..X..X     ",
    "X.X X..X    ", "XX  X..X    ", "X    X..X   ", "     X..X   ", "      XX    " };
static int cur_x = -100, cur_y = -100;
static void present(void) {
    if (!fb) return;                                              /* Studio shows bb itself */
    for (int y = 0; y < H; y++) memcpy(fb + y * pitch, bb + y * W, W * 4);
    cur_x = -100;
}
static void cursor_restore(void) {
    if (!fb) return;
    if (cur_x < -50) return;
    for (int y = 0; y < 17; y++) { int sy = cur_y + y; if (sy < 0 || sy >= H) continue;
        for (int x = 0; x < 12; x++) { int sx = cur_x + x; if (sx >= 0 && sx < W) fb[sy * pitch + sx] = bb[sy * W + sx]; } }
}
static void cursor_draw(void) {
    if (!fb) return;
    cur_x = mx; cur_y = my;
    for (int y = 0; y < 17; y++) { int sy = my + y; if (sy >= H) break;
        for (int x = 0; x < 12; x++) { int sx = mx + x; if (sx >= W) break; char c = arrow[y][x];
            if (c == 'X') fb[sy * pitch + sx] = C_BLACK; else if (c == '.') fb[sy * pitch + sx] = C_WHITE; } }
}
static void compose(void) {
    pop(POP_DRAW);
    clip_all();
    draw_desktop();
    for (int i = 0; i < nwin; i++) draw_window(wins[i], i == nwin - 1);
    present();
    cursor_draw();
    dirty = false;
}

static const char readme[] =
    "Welcome to the openHorizon desktop!\n\n"
    "Everything here is black, white and grey on purpose:\n"
    "openHorizon is the plain, open-source base of HorizonOS.\n\n"
    "  Files     look through your drives. Double-click a folder\n"
    "            to open it, a text file to read it, or a .ser\n"
    "            file to run that Serenity app.\n"
    "  About     what's in this PC.\n"
    "  Usage     how many Pops happen per second. A Pop is one small\n"
    "            thing openHorizon does: idle, working, any time.\n"
    "  Power off turns the computer off (also at the top).\n\n"
    "Windows move by their title bar and close with the x.\n"
    "The mouse wheel and the arrow keys scroll.\n\n"
    "Serenity apps are made in Serenity Studio, on HorizonOS 2.0\n"
    "or on Windows. On openHorizon they run in their own colours.\n\n"
    "This is the GUI edition. For the command line (shell, editor,\n"
    "installer) use the CLI edition, openHorizon-CLI.iso.\n";

static void open_icon(int k) {
    switch (k) {
    case 0: files_open(NULL); break;
    case 1: { struct gwin *g = new_win(W_TEXT, "Read me", 520, 440); if (g) set_text(g, readme, sizeof readme - 1); break; }
    case 2: { struct gwin *g = new_win(W_ABOUT, "About openHorizon", 380, 250); if (g) { g->x = (W - g->w) / 2; g->y = (H - g->h) / 2; } break; }
    case 3: leave = true; break;
#ifndef OH_HOSTED
    case 4: { struct gwin *g = new_win(W_USAGE, "Usage", 460, 420); if (g) { g->x = (W - g->w) / 2 + 40; g->y = (H - g->h) / 2; } break; }
#endif
    }
}
static int icon_at(int x, int y) {
    for (unsigned k = 0; k < ARRAY_LEN(icons); k++) {
        int ix, iy; icon_xy((int)k, &ix, &iy); ix -= 8; iy -= 4;
        if (x >= ix && x < ix + 80 && y >= iy && y < iy + 86) return (int)k;
    }
    return -1;
}
static struct gwin *win_at(int x, int y) {
    for (int i = nwin - 1; i >= 0; i--) {
        struct gwin *g = wins[i];
        if (x >= g->x - 1 && x < g->x + g->w + 1 && y >= g->y - TITLE_H - 1 && y < g->y + g->h + 1) return g;
    }
    return NULL;
}

static void on_down(void) {
    struct gwin *g = win_at(mx, my);
    if (!g) {
        if (my < TOP_H) {
#ifdef OH_HOSTED
            if (mx >= W / 2 - 60 && mx < W / 2 + 60) leave = true;
#endif
            return;
        }
        int k = icon_at(mx, my);
        if (k < 0) return;
        u32 now = time_ms();
        if (last_click_w == NULL && last_click_item == 100 + k && now - last_click_t < 500) { last_click_item = -1; open_icon(icons[k].kind); }
        else { last_click_w = NULL; last_click_item = 100 + k; last_click_t = now; }
        return;
    }
    raise(g);
    int lx = mx - g->x, ly = my - g->y;
    if (ly < 0) {                                                  /* the title bar */
        if (lx >= g->w - 24) { close_win(g); return; }
        drag = g; drag_dx = lx; drag_dy = ly;
        return;
    }
    switch (g->kind) {
    case W_FILES: files_click(g, lx, ly); break;
    case W_MSG: if (lx >= g->w - 74 && ly >= g->h - 32) close_win(g); break;
    case W_SER:
        if (g->failed || ly >= g->h - 18) break;
        pressed_in = g;
        ser_mouse(g->vm, lx, ly, 1);
        if (ser_event_xy(g->vm, "click", lx, ly)) ser_fail(g); else ser_after(g);
        break;
    }
}
static void on_up(void) {
    drag = NULL;
    struct gwin *g = pressed_in;
    pressed_in = NULL;
    if (g && !g->failed) {
        int lx = mx - g->x, ly = my - g->y;
        ser_mouse(g->vm, lx, ly, 0);
        if (ser_event_xy(g->vm, "release", lx, ly)) ser_fail(g); else ser_after(g);
    }
}
static void on_move(void) {
    if (drag) {
        drag->x = CLAMP(mx - drag_dx, 40 - drag->w, W - 40);
        drag->y = CLAMP(my - drag_dy, TOP_H + TITLE_H, H - 10);
        dirty = true;
        return;
    }
    int hi = win_at(mx, my) ? -1 : icon_at(mx, my);
    if (hi != hover_icon) { hover_icon = hi; dirty = true; }
    struct gwin *g = pressed_in ? pressed_in : top_win();
    if (g && g->kind == W_SER && !g->failed) {
        int lx = mx - g->x, ly = my - g->y;
        if (pressed_in || (lx >= 0 && ly >= 0 && lx < g->w && ly < g->h - 18)) {
            ser_mouse(g->vm, lx, ly, pressed_in != NULL);
            if (ser_has(g->vm, "move")) { if (ser_event_xy(g->vm, "move", lx, ly)) ser_fail(g); else ser_after(g); }
        }
    }
}
static void on_wheel(int n) {
    struct gwin *g = win_at(mx, my);
    if (!g) return;
    if (g->kind == W_TEXT) { g->top += n * 3; dirty = true; }
    else if (g->kind == W_FILES) { g->scroll += n * 3; dirty = true; }
}
static void on_key(int k, int mods) {
    struct gwin *g = top_win();
    if ((mods & MOD_CTRL) && (k == 'w' || k == 'W') && g) { close_win(g); return; }
    if ((mods & MOD_ALT) && k == KEY_F4 && g) { close_win(g); return; }
    if (!g) return;
    switch (g->kind) {
    case W_FILES: files_key(g, k); break;
    case W_TEXT: text_key(g, k); break;
    case W_MSG: case W_ABOUT: if (k == KEY_ENTER || k == KEY_ESC) close_win(g); break;
    case W_SER: {
        if (g->failed) break;
        char one[4]; const char *nm = key_name(k, one);
        if (!nm) break;
        if (ser_event_key(g->vm, nm)) ser_fail(g); else ser_after(g);
        break;
    }
    }
}

#ifndef OH_HOSTED
static bool g_failed;
bool gui_failed(void) { return g_failed; }
void cmd_gui(const char *a) {
    char first[300] = "";
    while (*a == ' ') a++;
    if (!strncasecmp(a, "run ", 4)) {
        a += 4; while (*a == ' ') a++;
        strlcpy(first, a, sizeof first);
        int l = strlen(first); while (l && first[l - 1] == ' ') first[--l] = 0;
        if (l >= 2 && first[0] == '"' && first[l - 1] == '"') { memmove(first, first + 1, l - 2); first[l - 2] = 0; }
        struct fnode *f = sh_resolve(first);
        if (!f || f->dir) { con_printf("gui: there is no app called %s\n", first); return; }
        char hp[256], dosp[256];
        sh_abs_path(first, hp, sizeof hp);
        sh_dos(f, dosp, sizeof dosp);
        strlcpy(first, dosp, sizeof first);
    } else if (*a) { con_write("usage: gui   or   gui run <app.ser>\n"); return; }
    font = (const u8 *)g_boot->font;
    static u8 font_copy[4096];
    memcpy(font_copy, font, 4096); font = font_copy;
    g_failed = false;
    if (!vbe_start()) { g_failed = true; con_write("gui: this PC has no 32-bit VESA graphics mode (the desktop needs one).\n"); return; }
    bb = kmalloc((u32)W * H * 4);
    if (!bb) { g_failed = true; vbe_stop(); con_redraw(); con_write("gui: not enough memory for the screen\n"); return; }
    slog("gui: %dx%d, mode %x\n", W, H, vbe_mode);
    if (!first[0]) intro_gfx(bb, fb, W, H, pitch, font);
    mouse_start();
    mx = W / 2; my = H / 2; mbtn = 0; leave = false; nwin = 0; drag = NULL; pressed_in = NULL;
    if (first[0]) ser_open(first);
    else open_icon(1);
    compose();
    u32 last_min = 0xFFFFFFFF, last_frame = 0;
    while (!leave) {
        /* the mouse */
        cli(); int dx = m_dx, dy = m_dy, wh = m_wheel, btn = m_btn; m_dx = m_dy = m_wheel = 0; sti();
        if (dx || dy) {
            mx = CLAMP(mx + dx, 0, W - 1); my = CLAMP(my + dy, 0, H - 1);
            on_move();
        }
        (void)btn;
        while (m_qt != m_qh) {                                     /* every press and release, even quick ones */
            int down = m_q[m_qt % 16]; m_qt++;
            if (down && !(mbtn & 1)) { mbtn |= 1; on_down(); }
            else if (!down && (mbtn & 1)) { mbtn &= ~1; on_up(); }
        }
        if (wh) on_wheel(wh);
        /* the keyboard */
        int mods, k;
        while ((k = key_peek(&mods))) on_key(k, mods);
        /* apps */
        for (int i = 0; i < nwin; i++) {
            struct gwin *g = wins[i];
            if (g->kind != W_SER) continue;
            if (g->quitting) { close_win(g); i--; continue; }
            pop(POP_APP);
            ser_tick(g);
        }
        u32 now = time_ms();
        { static u32 sec_seen; u32 sec = pops_stats()->seconds; if (sec != sec_seen) { sec_seen = sec; for (int i = 0; i < nwin; i++) if (wins[i]->kind == W_USAGE) dirty = true; } }
        if (now / 60000 != last_min) { last_min = now / 60000; dirty = true; }
        if (dirty && now - last_frame >= 15) { compose(); last_frame = now; }
        else if (dx || dy) { cursor_restore(); cursor_draw(); }
        hlt(); pop(POP_IDLE);
    }
    for (int i = nwin - 1; i >= 0; i--) close_win(wins[i]);
    mouse_stop();
    kfree(bb); bb = NULL;
    vbe_stop();
    con_redraw();
}
#endif /* OH_HOSTED */

#ifdef OH_HOSTED
/* ---------------------------------------------------------------- for Serenity Studio for Windows */
void ohg_start(u32 *buf, int w, int h, const u8 *fnt) {
    bb = buf; fb = NULL; W = w; H = h; pitch = w; font = fnt;
    mx = W / 2; my = H / 2; mbtn = 0; leave = false; nwin = 0; drag = NULL; pressed_in = NULL;
    hover_icon = -1; last_click_item = -1; dirty = true;
}
void ohg_open(const char *path) { ser_open(path); }
void ohg_readme(void) { open_icon(1); }
void ohg_mouse(int x, int y) { if (x == mx && y == my) return; mx = CLAMP(x, 0, W - 1); my = CLAMP(y, 0, H - 1); on_move(); }
void ohg_button(bool down) {
    if (down && !(mbtn & 1)) { mbtn |= 1; on_down(); }
    else if (!down && (mbtn & 1)) { mbtn &= ~1; on_up(); }
}
void ohg_wheel(int n) { on_wheel(n); }
void ohg_key(int k, int mods) { on_key(k, mods); }
bool ohg_turn(void) {                                          /* apps run, the clock; true if bb changed */
    for (int i = 0; i < nwin; i++) {
        struct gwin *g = wins[i];
        if (g->kind != W_SER) continue;
        if (g->quitting) { close_win(g); i--; continue; }
        ser_tick(g);
    }
    static u32 last_min = 0xFFFFFFFF;
    u32 now = time_ms();
    if (now / 60000 != last_min) { last_min = now / 60000; dirty = true; }
    if (!dirty) return false;
    compose();
    return true;
}
bool ohg_leave(void) { return leave; }
void ohg_stop(void) { for (int i = nwin - 1; i >= 0; i--) close_win(wins[i]); }
#endif
