/* Serenity Studio for Windows - openHorizon, hosted.

   Run in Serenity Studio starts a modified openHorizon: its own desktop
   (openhorizon/shell/gui.c), its RAM disk (kernel/fs.c), its library
   (kernel/lib.c) and the Serenity language, built for Windows. This file
   stands in for the parts of the kernel that talk to hardware: the timer,
   the clock, the PC speaker, the serial port and the drive letters.
   Windows itself is only touched in studio.c, through the host_ calls. */
#include "oh.h"

/* ---- from studio.c (Windows) ---- */
unsigned host_ms(void);
void host_clock(int *y, int *mo, int *d, int *h, int *mi, int *s, int *wd);
void host_print(const char *text);
void host_beep(int hz, int ms);

static struct bootinfo boot = { .mem_top = 256u << 20 };
struct bootinfo *g_boot = &boot;

u32 time_ms(void) { return host_ms(); }
void rtc_read(struct rtc_time *t) { host_clock(&t->year, &t->month, &t->day, &t->hour, &t->min, &t->sec, &t->wday); }
void serial_puts(const char *s) { host_print(s); }
void beep(u32 hz, u32 ms) { host_beep((int)hz, (int)ms); }
void cpu_info(char *vendor, char *brand) { strcpy(vendor, "Windows"); strcpy(brand, "Serenity Studio for Windows"); }

/* the RAM disk has no real volumes under it, and there is no /Drives */
struct fnode *fs_drives_dir(void) { return NULL; }
bool vol_load(struct fnode *n) { (void)n; return false; }
bool vol_readonly(struct fnode *n) { (void)n; return false; }
struct fnode *vol_create(struct fnode *d, const char *name, bool dir) { (void)d; (void)name; (void)dir; return NULL; }
bool vol_write(struct fnode *f) { (void)f; return false; }
bool vol_delete(struct fnode *f) { (void)f; return false; }
bool vol_rename(struct fnode *f, const char *name) { (void)f; (void)name; return false; }

/* drive letters: only R:, the RAM disk, is here ("R:\app.ser" is "/app.ser") */
bool sh_abs_path(const char *in, char *out, int size) {
    if ((in[0] == 'R' || in[0] == 'r') && in[1] == ':') in += 2;
    else if (in[0] && in[1] == ':') return false;
    int j = 0;
    if (*in != '\\' && *in != '/') out[j++] = '/';
    for (; *in && j < size - 1; in++) out[j++] = *in == '\\' ? '/' : *in;
    out[j] = 0;
    while (j > 1 && out[j - 1] == '/') out[--j] = 0;
    return true;
}
struct fnode *sh_resolve(const char *path) {
    char hp[300];
    return sh_abs_path(path, hp, sizeof hp) ? fs_lookup(hp) : NULL;
}
void sh_dos(struct fnode *n, char *out, int size) {
    char p[300]; fs_path(n, p, sizeof p);
    snprintf(out, size, "R:%s", p);
    for (char *c = out; *c; c++) if (*c == '/') *c = '\\';
}

/* ---- for studio.c ---- */
void ohg_start(u32 *buf, int w, int h, const u8 *fnt);
void ohg_open(const char *path);
void ohg_key(int k, int mods);

static bool started;
void oh_init(void *heap, unsigned bytes, const unsigned char *font) {
    if (started) return;
    started = true;
    heap_init((uptr)heap, (uptr)heap + bytes);
    fs_init();
    boot.font = (uptr)font;
}
/* put the program on the RAM disk as R:\<name> and open the desktop with it */
void oh_run(unsigned *pixels, int w, int h, const unsigned char *font, const char *name, const char *src, unsigned len) {
    char path[160], hp[170];
    snprintf(path, sizeof path, "R:\\%s", name);
    sh_abs_path(path, hp, sizeof hp);
    struct fnode *f = fs_lookup(hp);
    if (!f) f = fs_create(hp, false);
    if (f) fs_write(f, src, len);
    ohg_start(pixels, w, h, font);
    ohg_open(path);
}

/* Windows keys to openHorizon's: vk is a virtual-key code, or 0 with ch a typed character */
void oh_vkey(int vk, int ch, int ctrl, int shift, int alt) {
    int mods = (ctrl ? MOD_CTRL : 0) | (shift ? MOD_SHIFT : 0) | (alt ? MOD_ALT : 0), k = 0;
    if (!vk) { if (ch >= 32 && ch < 256) ohg_key(ch, mods); return; }
    switch (vk) {
    case 0x0D: k = KEY_ENTER; break;     case 0x08: k = KEY_BACKSPACE; break; case 0x09: k = KEY_TAB; break;
    case 0x1B: k = KEY_ESC; break;       case 0x26: k = KEY_UP; break;        case 0x28: k = KEY_DOWN; break;
    case 0x25: k = KEY_LEFT; break;      case 0x27: k = KEY_RIGHT; break;     case 0x24: k = KEY_HOME; break;
    case 0x23: k = KEY_END; break;       case 0x21: k = KEY_PGUP; break;      case 0x22: k = KEY_PGDN; break;
    case 0x2E: k = KEY_DELETE; break;
    default:
        if (vk >= 0x70 && vk <= 0x7B) k = KEY_F1 + (vk - 0x70);
        else if (ctrl && ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))) k = vk >= 'A' && vk <= 'Z' ? vk + 32 : vk;
    }
    if (k) ohg_key(k, mods);
}
