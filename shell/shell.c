/* openHorizon - the shell.

   Drives have letters: R: is the RAM disk (the file tree, "/"), and every
   volume under /Drives gets the next free letter from C: up. Paths use
   \ or /.  To add a command, write a cmd_ function and add it to cmds[]. */
#include "oh.h"

static char cwd[256] = "/";                 /* full path of the current folder */
static struct fnode *letters[26];           /* volume roots by letter; R: is the RAM disk */

#define C_ERR  A(LRED, BLACK)
#define C_OK   A(LGREEN, BLACK)
#define C_DIM  A(DGRAY, BLACK)
#define C_HEAD A(YELLOW, BLACK)
#define C_DIR  A(LBLUE, BLACK)
#define C_CMD  A(LCYAN, BLACK)

/* ---------------------------------------------------------------- drive letters and paths */
static bool in_drives(struct fnode *v) {
    struct fnode *dr = fs_drives_dir();
    for (struct fnode *c = dr ? dr->child : NULL; c; c = c->next) if (c == v) return true;
    return false;
}
void drives_refresh(void) {
    for (int i = 2; i < 26; i++) if (letters[i] && !in_drives(letters[i])) letters[i] = NULL;
    struct fnode *dr = fs_drives_dir();
    for (struct fnode *v = dr ? dr->child : NULL; v; v = v->next) {
        if (!v->vol || drive_letter(v)) continue;
        for (int i = 2; i < 26; i++) if (i != 'R' - 'A' && !letters[i]) { letters[i] = v; break; }
    }
    if (!fs_lookup(cwd)) strcpy(cwd, "/");
}
char drive_letter(struct fnode *root) {
    for (int i = 2; i < 26; i++) if (letters[i] == root) return (char)('A' + i);
    return 0;
}
/* the volume root a full path is on, or NULL for the RAM disk */
static struct fnode *vol_of(const char *hp, int *rootlen) {
    for (int i = 2; i < 26; i++) {
        if (!letters[i]) continue;
        char p[200]; fs_path(letters[i], p, sizeof p);
        int n = strlen(p);
        if (!strncasecmp(hp, p, n) && (hp[n] == 0 || hp[n] == '/')) { if (rootlen) *rootlen = n; return letters[i]; }
    }
    if (rootlen) *rootlen = 0;
    return NULL;
}
/* "/Drives/Disk 1 (FAT32)/docs" -> "C:\docs" */
static void dos_path(const char *hp, char *out, int size) {
    int rl; struct fnode *v = vol_of(hp, &rl);
    snprintf(out, size, "%c:\\", v ? drive_letter(v) : 'R');
    const char *rest = hp + rl;
    while (*rest == '/') rest++;
    int n = strlen(out);
    for (; *rest && n < size - 1; rest++) out[n++] = *rest == '/' ? '\\' : *rest;
    out[n] = 0;
}
/* "C:\docs\..\x.txt", "\docs", "a/b" -> a full path, kept inside its drive */
static bool abs_path(const char *in, char *out, int size) {
    char p[256]; int n = 0;
    if (in[0] == '"') in++;
    for (; *in && *in != '"' && n < 255; in++) p[n++] = *in == '\\' ? '/' : *in;
    p[n] = 0;
    char base[256]; const char *rest;
    if (p[0] && p[1] == ':') {
        int L = toupper(p[0]) - 'A';
        if (L < 0 || L >= 26) return false;
        if (L == 'R' - 'A') strcpy(base, "/");
        else if (letters[L]) fs_path(letters[L], base, sizeof base);
        else return false;
        rest = p + 2;
    } else if (p[0] == '/') {                             /* the root of the current drive */
        int rl; struct fnode *v = vol_of(cwd, &rl);
        if (v) fs_path(v, base, sizeof base); else strcpy(base, "/");
        rest = p;
    } else { strlcpy(base, cwd, sizeof base); rest = p; }
    /* .. can't leave the drive's root */
    int keep; vol_of(base, &keep);
    static char segs[32][128]; int ns = 0;
    char root[200]; memcpy(root, base, keep); root[keep] = 0;
    for (int pass = 0; pass < 2; pass++) {
        const char *s = pass ? rest : base + keep;
        while (*s) {
            while (*s == '/') s++;
            if (!*s) break;
            const char *e = s; while (*e && *e != '/') e++;
            int l = e - s;
            if (l == 1 && s[0] == '.') {}
            else if (l == 2 && s[0] == '.' && s[1] == '.') { if (ns) ns--; }
            else if (ns < 32) { memcpy(segs[ns], s, MIN(l, 127)); segs[ns][MIN(l, 127)] = 0; ns++; }
            s = e;
        }
    }
    strlcpy(out, keep ? root : "", size);
    for (int i = 0; i < ns; i++) { strlcat(out, "/", size); strlcat(out, segs[i], size); }
    if (!out[0]) strlcpy(out, "/", size);
    return true;
}
static struct fnode *resolve(const char *path) {
    char hp[256];
    return abs_path(path, hp, sizeof hp) ? fs_lookup(hp) : NULL;
}
static void dos(struct fnode *n, char *out, int size) { char hp[256]; fs_path(n, hp, sizeof hp); dos_path(hp, out, size); }

/* ---------------------------------------------------------------- arguments */
static const char *next_arg(const char *a, char *out, int size) {
    while (*a == ' ') a++;
    int i = 0;
    if (*a == '"') { a++; while (*a && *a != '"' && i < size - 1) out[i++] = *a++; if (*a == '"') a++; }
    else while (*a && *a != ' ' && i < size - 1) out[i++] = *a++;
    out[i] = 0;
    while (*a == ' ') a++;
    return a;
}
static struct fnode *need(const char *a, const char *cmd) {
    struct fnode *f = a[0] ? resolve(a) : NULL;
    if (!f) con_cprintf(C_ERR, "%s: can't find %s\n", cmd, a[0] ? a : "that (give a name)");
    return f;
}

/* ---------------------------------------------------------------- commands */
struct cmd { const char *name; void (*fn)(const char *); const char *help; };
static const struct cmd cmds[];
static int ncmds(void);

static void banner(void) {
    con_cprintf(C_HEAD, "\n  %s %s %s", OS_NAME, OS_VERSION, OS_EDITION);
    con_write("  -  the open-source base of HorizonOS\n\n  Type ");
    con_cprintf(C_CMD, "help");
    con_write(" to see the commands. Tab completes names, PgUp scrolls back.\n\n");
}

static void cmd_help(const char *a) {
    (void)a;
    for (int i = 0; i < ncmds(); i++)
        if (cmds[i].help) { con_cprintf(C_CMD, "  %-9s", cmds[i].name); con_printf("%s\n", cmds[i].help); }
    con_cprintf(C_DIM, "C: switches to drive C. Up/Down recall commands.\n");
}
static void cmd_clear(const char *a) { (void)a; con_clear(); }
static void cmd_echo(const char *a) { con_printf("%s\n", a); }
static void cmd_ver(const char *a) {
    (void)a;
    con_cprintf(C_HEAD, "%s %s  (%s edition)\n", OS_NAME, OS_VERSION, OS_EDITION);
    con_write("The open-source base of HorizonOS: 32-bit protected mode, written in C.\n");
    con_cprintf(C_DIM, "MIT licence.\n");
}
static void cmd_time(const char *a) { (void)a; struct rtc_time r; rtc_read(&r); con_printf("%02d:%02d:%02d\n", r.hour, r.min, r.sec); }
static void cmd_date(const char *a) {
    (void)a; struct rtc_time r; rtc_read(&r);
    static const char *days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *months[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    con_printf("%s, %s %d, %d\n", days[r.wday % 7], months[(r.month + 11) % 12], r.day, r.year);
}
static void cmd_mem(const char *a) {
    (void)a;
    u32 heap = heap_used();
    con_printf("Installed (up to 4 GB)  %8u MB\n", (g_boot->mem_top + 512 * 1024) / (1024 * 1024));
    con_printf("In use                  %8u KB  (RAM disk R: %u KB)\n", heap / 1024, fs_total_bytes() / 1024);
    con_cprintf(C_OK, "Free                    %8u KB\n", (heap_total() - heap) / 1024);
}

/* ---- files ---- */
static void cmd_drive(char letter) {
    int L = toupper(letter) - 'A';
    if (L == 'R' - 'A') { strcpy(cwd, "/"); return; }
    if (L < 0 || L >= 26 || !letters[L]) { con_cprintf(C_ERR, "There is no drive %c: (type drives to see them)\n", toupper(letter)); return; }
    fs_path(letters[L], cwd, sizeof cwd);
}
static void cmd_drives(const char *a) {
    (void)a;
    con_cprintf(C_DIR, "  R:"); con_printf("  RAM disk                      %u files  (gone when you restart)\n", fs_total_files());
    for (int i = 2; i < 26; i++) {
        struct fnode *v = letters[i];
        if (!v || !v->vol) continue;
        char f[24], t[24]; size_str(vol_total_bytes(v->vol), t); size_str(vol_free_bytes(v->vol), f);
        con_cprintf(C_DIR, "  %c:", 'A' + i);
        con_printf("  %-30s", v->name);
        if (v->vol->readonly) con_printf("%s, read-only\n", t); else con_printf("%s free of %s\n", f, t);
    }
}
static void cmd_dir(const char *a) {
    char arg[200]; next_arg(a, arg, sizeof arg);
    struct fnode *d = arg[0] ? resolve(arg) : fs_lookup(cwd);
    if (!d) { con_cprintf(C_ERR, "dir: can't find %s\n", arg); return; }
    if (!fs_load(d)) { con_cprintf(C_ERR, "dir: the drive couldn't be read\n"); return; }
    char p[256]; dos(d, p, sizeof p);
    if (!d->dir) { con_printf("%s  %u bytes\n", p, d->size); return; }
    con_cprintf(C_DIM, " Folder of %s\n\n", p);
    int nf = 0, nd = 0;
    for (struct fnode *c = d->child; c; c = c->next) {
        if (c->dir) { con_cprintf(C_DIR, "  <DIR>        %s\n", c->name); nd++; }
        else { con_printf("  %11u  %s\n", c->size, c->name); nf++; }
    }
    con_cprintf(C_DIM, "  %d file%s, %d folder%s\n", nf, nf == 1 ? "" : "s", nd, nd == 1 ? "" : "s");
}
static void cmd_cd(const char *a) {
    char arg[200]; next_arg(a, arg, sizeof arg);
    if (!arg[0]) { char p[256]; dos_path(cwd, p, sizeof p); con_printf("%s\n", p); return; }
    struct fnode *d = resolve(arg);
    if (!d || !d->dir) { con_cprintf(C_ERR, "cd: there is no folder %s\n", arg); return; }
    fs_path(d, cwd, sizeof cwd);
}
static void cmd_type(const char *a) {
    char arg[200]; next_arg(a, arg, sizeof arg);
    struct fnode *f = need(arg, "type");
    if (!f) return;
    if (f->dir) { con_cprintf(C_ERR, "type: %s is a folder\n", arg); return; }
    if (!fs_load(f)) { con_cprintf(C_ERR, "type: the drive couldn't be read\n"); return; }
    for (u32 i = 0; i < f->size; i++) {
        char ch = (char)f->data[i];
        if (ch == '\r') continue;
        con_putc(ch && (ch >= 32 || ch == '\n' || ch == '\t') ? ch : '.');
    }
    con_newline_if_needed();
}
static void cmd_write(const char *a) {
    char name[200]; const char *text = next_arg(a, name, sizeof name);
    if (!name[0]) { con_cprintf(C_ERR, "usage: write <file> <text>\n"); return; }
    char hp[256];
    if (!abs_path(name, hp, sizeof hp)) { con_cprintf(C_ERR, "write: no such drive\n"); return; }
    struct fnode *f = fs_lookup(hp);
    if (!f) f = fs_create(hp, false);
    if (!f || f->dir) { con_cprintf(C_ERR, "write: can't write %s\n", name); return; }
    if (!fs_write(f, text, strlen(text)) || !fs_append(f, "\r\n", 2)) { con_cprintf(C_ERR, "write: the drive is read-only or full\n"); return; }
    con_cprintf(C_OK, "Wrote %s (%u bytes)\n", name, f->size);
}
static void cmd_mkdir(const char *a) {
    char name[200]; next_arg(a, name, sizeof name);
    char hp[256];
    if (!name[0] || !abs_path(name, hp, sizeof hp)) { con_cprintf(C_ERR, "usage: mkdir <folder>\n"); return; }
    if (fs_lookup(hp)) { con_cprintf(C_ERR, "mkdir: %s already exists\n", name); return; }
    if (!fs_create(hp, true)) con_cprintf(C_ERR, "mkdir: can't make %s (read-only drive?)\n", name);
}
static void cmd_del(const char *a) {
    char name[200]; next_arg(a, name, sizeof name);
    struct fnode *f = need(name, "del");
    if (!f) return;
    if (f == fs_root() || f->is_mount || f == fs_drives_dir() || drive_letter(f)) { con_cprintf(C_ERR, "del: %s can't be deleted\n", name); return; }
    if (fs_readonly(f)) { con_cprintf(C_ERR, "del: that drive is read-only\n"); return; }
    if (f->dir && f->child) { char q[300]; snprintf(q, sizeof q, "%s is a folder with %d things in it. Delete it all?", name, fs_count(f)); if (!con_ask(q)) return; }
    char p[256]; dos(f, p, sizeof p);
    if (!fs_delete(f)) { con_cprintf(C_ERR, "del: couldn't delete %s\n", p); return; }
    con_cprintf(C_OK, "Deleted %s\n", p);
    if (!fs_lookup(cwd)) strcpy(cwd, "/");
}
static void cmd_copy(const char *a) {
    char src[200], dst[200]; a = next_arg(a, src, sizeof src); next_arg(a, dst, sizeof dst);
    struct fnode *f = src[0] ? resolve(src) : NULL;
    if (!f || !dst[0]) { con_cprintf(C_ERR, "usage: copy <file> <folder or new name>   e.g. copy notes.txt C:\n"); return; }
    if (f->dir) { con_cprintf(C_ERR, "copy: %s is a folder (use move for folders)\n", src); return; }
    if (!fs_load(f)) { con_cprintf(C_ERR, "copy: the drive couldn't be read\n"); return; }
    struct fnode *d = resolve(dst), *n;
    if (d && d->dir) n = fs_create_in(d, f->name, false);
    else { char hp[256]; if (!abs_path(dst, hp, sizeof hp)) { con_cprintf(C_ERR, "copy: no such drive\n"); return; } n = fs_create(hp, false); }
    if (!n || n == f || !fs_write(n, f->data, f->size)) { con_cprintf(C_ERR, "copy: couldn't copy (read-only or full drive?)\n"); return; }
    char p[256]; dos(n, p, sizeof p);
    con_cprintf(C_OK, "Copied %u bytes to %s\n", f->size, p);
}
static void cmd_move(const char *a) {
    char src[200], dst[200]; a = next_arg(a, src, sizeof src); next_arg(a, dst, sizeof dst);
    struct fnode *f = src[0] ? resolve(src) : NULL;
    if (!f || !dst[0]) { con_cprintf(C_ERR, "usage: move <file or folder> <folder or new name>\n"); return; }
    if (f == fs_root() || f->is_mount || f == fs_drives_dir() || drive_letter(f)) { con_cprintf(C_ERR, "move: %s can't be moved\n", src); return; }
    struct fnode *d = resolve(dst), *tdir; const char *name; char hp[256];
    if (d && d->dir) { tdir = d; name = f->name; }
    else {
        if (!abs_path(dst, hp, sizeof hp)) { con_cprintf(C_ERR, "move: no such drive\n"); return; }
        char *sl = strrchr(hp, '/'); name = sl + 1;
        if (sl == hp) tdir = fs_root(); else { *sl = 0; tdir = fs_lookup(hp); }
        if (!tdir || !tdir->dir || !*name) { con_cprintf(C_ERR, "move: there is no such folder\n"); return; }
    }
    for (struct fnode *p = tdir; p; p = p->parent) if (p == f) { con_cprintf(C_ERR, "move: a folder can't go inside itself\n"); return; }
    if (tdir == f->parent) {
        if (!fs_rename(f, name)) con_cprintf(C_ERR, "move: can't rename (the name is taken, or the drive is read-only)\n");
        else con_cprintf(C_OK, "Renamed to %s\n", name);
        return;
    }
    if (fs_lookup_from(tdir, name)) { con_cprintf(C_ERR, "move: %s is already there\n", name); return; }
    if (fs_readonly(f)) { con_cprintf(C_ERR, "move: that drive is read-only; use copy\n"); return; }
    if (!fs_copy_tree(f, tdir, name)) { con_cprintf(C_ERR, "move: the copy failed (read-only or full drive?)\n"); return; }
    fs_delete(f);
    char p[256]; dos(tdir, p, sizeof p);
    con_cprintf(C_OK, "Moved to %s\n", p);
    if (!fs_lookup(cwd)) strcpy(cwd, "/");
}

/* ---- power ---- */
static void cmd_reboot(const char *a) { (void)a; con_cprintf(C_DIM, "Restarting...\n"); sys_reboot(); }
/* purge: wipe all of memory and restart, for when openHorizon is in a state it cannot recover from */
static void cmd_purge(const char *a) {
    (void)a;
    con_cprintf(C_ERR, "PURGE: this erases EVERYTHING in memory (files kept only in memory are lost) and restarts.\n");
    con_cprintf(C_DIM, "Press any key within 5 seconds to cancel.\n");
    for (int s = 5; s > 0; s--) {
        con_cprintf(C_DIM, "  %d...\n", s);
        u32 end = time_ms() + 1000;
        while (time_ms() < end) { if (key_peek(NULL)) { con_cprintf(C_OK, "Cancelled. Nothing was erased.\n"); return; } hlt(); pop(POP_IDLE); }
    }
    con_cprintf(C_ERR, "Purging...\n");
    __asm__ volatile("cli");
    heap_purge();
    sys_reboot();
}
#ifdef OH_CLI
static void cmd_gui_none(const char *a) { (void)a; con_write("This is the CLI edition: it has no desktop. The GUI edition (openHorizon-GUI.iso) has one.\n"); }
#endif
static void cmd_intro(const char *a) { (void)a; intro_text(); }
/* ---- openHorizon 1.2: usage (Pops per second) ---- */
static void usage_show(void) {
    const struct pop_stats *s = pops_stats();
    if (!s->seconds) { con_cprintf(C_DIM, "Counting the first second. Try again in a moment.\n"); return; }
    con_cprintf(C_HEAD, "  Pops per second   %u\n", s->per_sec);
    con_printf("  Average, last minute  %u    Busiest second  %u    All Pops  %u\n\n", pops_average(), s->peak, s->total);
    u32 big = 1; for (int k = 0; k < POP_KINDS; k++) if (s->kind[k] > big) big = s->kind[k];
    for (int k = 0; k < POP_KINDS; k++) {
        int n = (int)((u64)s->kind[k] * 24 / big); if (s->kind[k] && !n) n = 1;
        con_printf("  %-15s ", pop_name(k));
        g_attr = C_CMD; for (int i = 0; i < n; i++) con_putc((char)0xDB); g_attr = 0x07;
        for (int i = n; i < 24; i++) con_putc(' ');
        con_printf(" %u\n", s->kind[k]);
    }
    con_write("\n  Last 30 seconds  ");
    u32 mx = 1; for (int i = 0; i < s->nhist; i++) if (s->hist[i] > mx) mx = s->hist[i];
    static const u8 lv[5] = { ' ', 0xB0, 0xB1, 0xB2, 0xDB };
    g_attr = C_CMD;
    for (int i = MAX(0, s->nhist - 30); i < s->nhist; i++) con_putc((char)lv[s->hist[i] ? 1 + (int)((u64)s->hist[i] * 3 / mx) : 0]);
    g_attr = 0x07;
    con_write("\n");
}
static void cmd_usage(const char *a) {
    if (!strcasecmp(a, "live")) {
        for (;;) {
            con_clear();
            con_cprintf(C_DIM, "usage live: updates every second. Press any key to stop.\n\n");
            usage_show();
            u32 sec = pops_stats()->seconds;
            while (pops_stats()->seconds == sec) { if (key_peek(NULL)) { con_write("\n"); return; } hlt(); pop(POP_IDLE); }
        }
    }
    if (a[0]) { con_write("usage: usage   or   usage live\n"); return; }
    usage_show();
    con_cprintf(C_DIM, "\nA Pop is one small thing openHorizon does: idle, working, any time.\n");
}
static void cmd_crash(const char *a) { (void)a; __asm__ volatile("ud2"); }   /* to see the Kernel Error screen */
static void cmd_shutdown(const char *a) { (void)a; con_cprintf(C_DIM, "Turning off...\n"); sys_shutdown(); }

/* ---- openHorizon 1.1: more commands ---- */
static void run(char *line);
static int script_depth;

/* run a script: one command a line; # starts a comment */
static void run_script(struct fnode *f, const char *shown) {
    if (script_depth >= 4) { con_cprintf(C_ERR, "run: scripts can call each other only 4 deep\n"); return; }
    if (!fs_load(f)) { con_cprintf(C_ERR, "run: the drive couldn't be read\n"); return; }
    char *copy = kmalloc(f->size + 1);
    if (!copy) return;
    memcpy(copy, f->data, f->size); copy[f->size] = 0;
    script_depth++;
    (void)shown;
    for (char *p = copy; *p; ) {
        char *e = p; while (*e && *e != '\n') e++;
        char save = *e; *e = 0;
        char line[256]; strlcpy(line, p, sizeof line);
        int l = strlen(line); while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0;
        char *s = line; while (*s == ' ' || *s == '\t') s++;
        if (*s && *s != '#') run(s);
        if (esc_pressed()) { con_cprintf(C_DIM, "(the script was stopped)\n"); break; }
        *e = save; p = *e ? e + 1 : e;
    }
    script_depth--;
    kfree(copy);
}
static void cmd_run(const char *a) {
    char arg[200]; next_arg(a, arg, sizeof arg);
    struct fnode *f = need(arg, "run");
    if (!f) return;
    if (f->dir) { con_cprintf(C_ERR, "run: %s is a folder\n", arg); return; }
    run_script(f, arg);
}
static void cmd_pause(const char *a) {
    con_cprintf(C_DIM, "%s", a[0] ? a : "Press any key to go on...");
    key_get(NULL);
    con_putc('\n');
}
static void cmd_edit(const char *a) {
    char arg[200]; next_arg(a, arg, sizeof arg);
    if (!arg[0]) { con_cprintf(C_ERR, "usage: edit <file>   e.g. edit notes.txt\n"); return; }
    char hp[256];
    if (!abs_path(arg, hp, sizeof hp)) { con_cprintf(C_ERR, "edit: no such drive\n"); return; }
    char shown[256]; dos_path(hp, shown, sizeof shown);
    edit_file(hp, shown);
}

static void tree_of(struct fnode *d, char *prefix, int depth, int *count) {
    if (depth > 12 || !fs_load(d)) return;
    for (struct fnode *c = d->child; c; c = c->next) {
        bool last = !c->next;
        con_printf("%s%c%c%c ", prefix, last ? 0xC0 : 0xC3, 0xC4, 0xC4);
        if (c->dir) con_cprintf(C_DIR, "%s\n", c->name); else con_printf("%s\n", c->name);
        (*count)++;
        if (c->dir && strlen(prefix) < 200) {
            int pl = strlen(prefix);
            strlcat(prefix, last ? "    " : "\xB3   ", 256);
            tree_of(c, prefix, depth + 1, count);
            prefix[pl] = 0;
        }
        if (esc_pressed()) return;
    }
}
static void cmd_tree(const char *a) {
    char arg[200]; next_arg(a, arg, sizeof arg);
    struct fnode *d = arg[0] ? resolve(arg) : fs_lookup(cwd);
    if (!d || !d->dir) { con_cprintf(C_ERR, "tree: there is no folder %s\n", arg); return; }
    char p[256]; dos(d, p, sizeof p);
    con_cprintf(C_DIR, "%s\n", p);
    static char prefix[256]; prefix[0] = 0;
    int n = 0;
    tree_of(d, prefix, 0, &n);
    con_cprintf(C_DIM, "%d thing%s\n", n, n == 1 ? "" : "s");
}

static int find_in(struct fnode *f, const char *text, bool show_name) {
    if (!fs_load(f) || !f->data) return 0;
    int hits = 0, ln = 1;
    const char *s = (const char *)f->data, *end = s + f->size;
    while (s < end) {
        const char *e = s; while (e < end && *e != '\n') e++;
        char line[200]; int l = MIN((int)(e - s), 199);
        memcpy(line, s, l); line[l] = 0;
        if (l && line[l - 1] == '\r') line[--l] = 0;
        if (strcasestr(line, text)) {
            if (show_name) con_cprintf(C_DIR, "%s ", f->name);
            con_cprintf(C_DIM, "%4d: ", ln);
            con_printf("%s\n", line);
            hits++;
        }
        s = e + 1; ln++;
    }
    return hits;
}
static void cmd_find(const char *a) {
    char text[100], where[200];
    a = next_arg(a, text, sizeof text); next_arg(a, where, sizeof where);
    if (!text[0]) { con_cprintf(C_ERR, "usage: find <text> [file or folder]   e.g. find hello notes.txt\n"); return; }
    struct fnode *f = where[0] ? resolve(where) : fs_lookup(cwd);
    if (!f) { con_cprintf(C_ERR, "find: can't find %s\n", where); return; }
    int hits = 0;
    if (!f->dir) hits = find_in(f, text, false);
    else if (fs_load(f)) for (struct fnode *c = f->child; c; c = c->next) if (!c->dir && c->size < (1u << 20)) hits += find_in(c, text, true);
    con_cprintf(hits ? C_OK : C_DIM, "%d line%s with \"%s\"\n", hits, hits == 1 ? "" : "s", text);
}

/* calc: + - * / % ^ and brackets, with decimals */
static const char *cp; static bool calc_err;
static double c_expr(void);
static void c_space(void) { while (*cp == ' ') cp++; }
static double c_atom(void) {
    c_space();
    if (*cp == '(') { cp++; double v = c_expr(); c_space(); if (*cp == ')') cp++; else calc_err = true; return v; }
    if (*cp == '-') { cp++; return -c_atom(); }
    if (*cp == '+') { cp++; return c_atom(); }
    if (!isdigit(*cp) && *cp != '.') { calc_err = true; return 0; }
    double v = 0, f = 0.1;
    while (isdigit(*cp)) v = v * 10 + (*cp++ - '0');
    if (*cp == '.') { cp++; while (isdigit(*cp)) { v += (*cp++ - '0') * f; f /= 10; } }
    return v;
}
static double c_pow(void) {
    double b = c_atom(); c_space();
    if (*cp == '^') { cp++; double e = c_pow(); double r = 1; int n = (int)e; bool neg = n < 0; if (neg) n = -n; while (n--) r *= b; return neg ? 1 / r : r; }
    return b;
}
static double c_term(void) {
    double v = c_pow();
    for (;;) {
        c_space();
        if (*cp == '*' || *cp == 'x') { cp++; v *= c_pow(); }
        else if (*cp == '/') { cp++; double d = c_pow(); if (d == 0) calc_err = true; else v /= d; }
        else if (*cp == '%') { cp++; double d = c_pow(); if (d == 0) calc_err = true; else v -= (double)(long long)(v / d) * d; }
        else return v;
    }
}
static double c_expr(void) {
    double v = c_term();
    for (;;) { c_space(); if (*cp == '+') { cp++; v += c_term(); } else if (*cp == '-') { cp++; v -= c_term(); } else return v; }
}
static void cmd_calc(const char *a) {
    if (!a[0]) { con_cprintf(C_ERR, "usage: calc <sum>   e.g. calc (2 + 3) * 4.5\n"); return; }
    cp = a; calc_err = false;
    double v = c_expr(); c_space();
    if (calc_err || *cp) { con_cprintf(C_ERR, "calc: I can't work that out (use numbers, + - * / %% ^ and brackets)\n"); return; }
    bool neg = v < 0; if (neg) v = -v;
    if (v > 1e15) { con_cprintf(C_ERR, "calc: that's too big\n"); return; }
    u64 whole = (u64)v; u64 frac = (u64)((v - (double)whole) * 1000000.0 + 0.5);
    if (frac >= 1000000) { whole++; frac -= 1000000; }
    char f[8]; snprintf(f, sizeof f, "%06u", (u32)frac);
    int l = 6; while (l && f[l - 1] == '0') f[--l] = 0;
    con_cprintf(C_OK, "= %s%u%s%s\n", neg ? "-" : "", (u32)whole, l ? "." : "", f);
}

static void cmd_history(const char *a) {
    (void)a; const char *s; int n = con_history(0, &s);
    for (int i = 0; i < n; i++) { con_history(i, &s); con_cprintf(C_DIM, "%3d  ", i + 1); con_printf("%s\n", s); }
}
static void cmd_color(const char *a) {
    static const char hexd[] = "0123456789abcdef";
    if (strlen(a) != 2 || !strchr(hexd, tolower(a[0])) || !strchr(hexd, tolower(a[1])) || tolower(a[0]) == tolower(a[1])) {
        con_cprintf(C_ERR, "usage: color <background><text>, two hex digits, e.g. color 0a (green on black), color 07 (back to normal)\n");
        con_printf("0 black  1 blue  2 green  3 cyan  4 red  5 magenta  6 brown  7 grey\n8 dark grey  9 light blue  a light green  b light cyan  c light red  d pink  e yellow  f white\n");
        return;
    }
    g_attr = (u8)((strchr(hexd, tolower(a[0])) - hexd) << 4 | (strchr(hexd, tolower(a[1])) - hexd));
}
static void cmd_uptime(const char *a) {
    (void)a; u32 s = time_ms() / 1000;
    con_printf("Up for %u:%02u:%02u (started in %u ms)\n", s / 3600, s / 60 % 60, s % 60, g_boot_ms);
}
static void cmd_hex(const char *a) {
    char arg[200]; a = next_arg(a, arg, sizeof arg);
    struct fnode *f = need(arg, "hex");
    if (!f) return;
    if (f->dir || !fs_load(f)) { con_cprintf(C_ERR, "hex: can't read %s\n", arg); return; }
    u32 from = (u32)atoi(a), to = MIN(f->size, from + 512);
    for (u32 o = from; o < to; o += 16) {
        con_cprintf(C_DIM, "%08x  ", o);
        for (u32 i = 0; i < 16; i++) { if (o + i < to) con_printf("%02x ", f->data[o + i]); else con_write("   "); }
        con_write(" ");
        for (u32 i = 0; i < 16 && o + i < to; i++) { u8 c = f->data[o + i]; con_putc(c >= 32 && c < 127 ? (char)c : '.'); }
        con_putc('\n');
    }
    if (to < f->size) con_cprintf(C_DIM, "(%u more bytes: hex %s %u)\n", f->size - to, arg, to);
}
static void cmd_beep(const char *a) {
    int hz = a[0] ? atoi(a) : 880;
    beep((u32)CLAMP(hz, 40, 15000), 200);
}

/* for gui.c and scripts */
struct fnode *sh_resolve(const char *path) { return resolve(path); }
bool sh_abs_path(const char *in, char *out, int size) { return abs_path(in, out, size); }
void sh_dos(struct fnode *n, char *out, int size) { dos(n, out, size); }
void sh_run(char *line) { run(line); }

/* Commands with help text are listed by help; the others are other names for them. */
static const struct cmd cmds[] = {
    {"help", cmd_help, "Show the commands"},
    {"cls", cmd_clear, "Clear the screen"}, {"clear", cmd_clear, NULL},
    {"echo", cmd_echo, "Print text: echo <text>"},
    {"ver", cmd_ver, "Which openHorizon this is"},
    {"date", cmd_date, "Today's date"},
    {"time", cmd_time, "The time"},
    {"mem", cmd_mem, "Memory in use and free"},
    {"drives", cmd_drives, "Drives with letters and free space (C: switches)"},
    {"dir", cmd_dir, "List a folder: dir [folder]"}, {"ls", cmd_dir, NULL},
    {"cd", cmd_cd, "Go into a folder: cd docs  cd ..  cd \\  cd C:\\docs"},
    {"type", cmd_type, "Show a text file: type notes.txt"}, {"cat", cmd_type, NULL},
    {"write", cmd_write, "Make a file: write <file> <text>"},
    {"mkdir", cmd_mkdir, "Make a folder: mkdir <name>"}, {"md", cmd_mkdir, NULL},
    {"del", cmd_del, "Delete a file or folder: del <name>"}, {"rm", cmd_del, NULL},
    {"copy", cmd_copy, "Copy a file: copy notes.txt C:"}, {"cp", cmd_copy, NULL},
    {"move", cmd_move, "Move or rename: move a.txt b.txt"}, {"mv", cmd_move, NULL}, {"ren", cmd_move, NULL},
    {"edit", cmd_edit, "Edit a text file: edit notes.txt"},
    {"run", cmd_run, "Run a script (one command a line): run hello.ohs"},
    {"pause", cmd_pause, "Wait for a key (for scripts)"},
    {"tree", cmd_tree, "A folder and everything in it: tree [folder]"},
    {"find", cmd_find, "Find text in a file or folder: find hello notes.txt"},
    {"hex", cmd_hex, "A file's bytes: hex file.bin [from]"},
    {"calc", cmd_calc, "Work out a sum: calc (2 + 3) * 4.5"},
    {"history", cmd_history, "The commands you typed"},
    {"color", cmd_color, "Text colours: color 0a"}, {"colour", cmd_color, NULL},
    {"uptime", cmd_uptime, "How long openHorizon has been running"},
    {"beep", cmd_beep, "A beep from the PC speaker: beep [pitch]"},
    {"disks", cmd_disks, "Disks and their partitions"},
    {"format", cmd_format, "Make a drive an empty FAT32 drive: format C: [name]"},
    {"install", cmd_install, "Install openHorizon on a hard disk (Sakura)"},
#ifdef OH_CLI
    {"gui", cmd_gui_none, "The desktop (in the GUI edition)"},
#else
    {"gui", cmd_gui, "The desktop: files, notes and Serenity apps"},
#endif
    {"usage", cmd_usage, "Pops per second: what openHorizon is doing (usage live)"},
    {"intro", cmd_intro, "Play the startup animation again"},
    {"crash", cmd_crash, NULL},
    {"purge", cmd_purge, "Erase all memory and restart (only if openHorizon is stuck)"},
    {"reboot", cmd_reboot, "Restart the computer"},
    {"shutdown", cmd_shutdown, "Turn the computer off"},
};
static int ncmds(void) { return (int)ARRAY_LEN(cmds); }

/* ---------------------------------------------------------------- Tab completion */
static void complete(char *buf, int *len, int size) {
    int start = 0; for (int i = *len - 1; i >= 0; i--) if (buf[i] == ' ') { start = i + 1; break; }
    const char *word = buf + start;
    bool quoted = false;
    if (*word == '"') { quoted = true; word++; }
    static char cands[64][64]; int nc = 0;
    char dirpart[200] = "", prefix[100];
    if (start == 0) {                                   /* the first word: a command */
        strlcpy(prefix, word, sizeof prefix);
        for (int i = 0; i < ncmds() && nc < 64; i++) if (!strncasecmp(cmds[i].name, prefix, strlen(prefix))) strlcpy(cands[nc++], cmds[i].name, 64);
    } else {                                            /* a file or folder name */
        const char *sl = NULL; for (const char *p = word; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') sl = p;
        if (sl) { int n = MIN((int)(sl - word + 1), 199); memcpy(dirpart, word, n); dirpart[n] = 0; }
        strlcpy(prefix, sl ? sl + 1 : word, sizeof prefix);
        struct fnode *d = dirpart[0] ? resolve(dirpart) : fs_lookup(cwd);
        if (d && d->dir && fs_load(d))
            for (struct fnode *c = d->child; c && nc < 64; c = c->next)
                if (!strncasecmp(c->name, prefix, strlen(prefix))) { strlcpy(cands[nc], c->name, 62); if (c->dir) strlcat(cands[nc], "\\", 64); nc++; }
    }
    if (!nc) return;
    char common[64]; strlcpy(common, cands[0], sizeof common);       /* the longest common start */
    for (int i = 1; i < nc; i++) { int k = 0; while (common[k] && tolower(common[k]) == tolower(cands[i][k])) k++; common[k] = 0; }
    char out[300];
    bool space = strchr(common, ' ') != NULL || quoted;
    bool folder = common[0] && common[strlen(common) - 1] == '\\';
    snprintf(out, sizeof out, "%s%s%s%s", space ? "\"" : "", dirpart, common, space && nc == 1 && !folder ? "\"" : "");
    if (nc == 1 && !space && !folder) strlcat(out, " ", sizeof out);
    buf[start] = 0;
    strlcat(buf, out, size);
    *len = strlen(buf);
}

/* ---------------------------------------------------------------- the loop */
static void run(char *line) {
    pop(POP_CMD);
    while (*line == ' ') line++;
    int l = strlen(line);
    while (l && line[l - 1] == ' ') line[--l] = 0;
    if (!*line) return;
    if (l == 2 && line[1] == ':' && isalpha(line[0])) { cmd_drive(line[0]); return; }
    char name[32]; int i = 0;
    while (line[i] && line[i] != ' ' && i < 31) { name[i] = (char)tolower(line[i]); i++; }
    name[i] = 0;
    const char *args = line + i;
    while (*args == ' ') args++;
    if (!strcmp(name, "cd..")) { cmd_cd(".."); return; }
    if (!strcmp(name, "cd\\")) { cmd_cd("\\"); return; }
    for (int k = 0; k < ncmds(); k++)
        if (!strcmp(cmds[k].name, name)) { cmds[k].fn(args); return; }
    {   /* a script typed by name: hello or hello.ohs */
        char nm[200]; next_arg(line, nm, sizeof nm);
        char with[210]; snprintf(with, sizeof with, "%s.ohs", nm);
        struct fnode *f = resolve(with);
        if (!f && strlen(nm) > 4 && !strcasecmp(nm + strlen(nm) - 4, ".ohs")) f = resolve(nm);
        if (f && !f->dir) { run_script(f, nm); return; }
    }
    con_cprintf(C_ERR, "There is no command called '%s'. Type help to see them.\n", name);
}

void shell_run(void) {
    banner();
    g_complete = complete;
    drives_refresh();
    for (int i = 2; i < 26; i++) {                       /* a drive with autorun.ohs: run it */
        if (!letters[i]) continue;
        struct fnode *f = fs_lookup_from(letters[i], "autorun.ohs");
        if (f && !f->dir) { con_cprintf(C_DIM, "Running %c:\\autorun.ohs\n", 'A' + i); fs_path(letters[i], cwd, sizeof cwd); run_script(f, "autorun.ohs"); break; }
    }
    char line[256];
    for (;;) {
        drives_refresh();
        char p[256], prompt[300];
        dos_path(cwd, p, sizeof p);
        snprintf(prompt, sizeof prompt, "\x01%c%s\x01\x07> ", A(LBLUE, BLACK), p);
        con_readline(prompt, line, sizeof line);
        run(line);
        con_newline_if_needed();
    }
}
