/* openHorizon - edit: a full-screen text editor.

   edit notes.txt opens (or starts) a file. The arrows, Home, End, PgUp and
   PgDn move; type to write. Ctrl+S saves, Ctrl+F finds, Ctrl+G goes to a
   line, Ctrl+K cuts a line and Ctrl+U puts it back, Esc leaves (it asks if
   there are changes). Files keep their line endings (\r\n or \n). */
#include "oh.h"

#define COLS 80
#define ROWS 25
#define TEXT_ROWS (ROWS - 2)                  /* a title bar on top, a help bar below */
static volatile u16 *const vga = (volatile u16 *)0xB8000;

#define T_BAR  A(BLACK, GRAY)
#define T_TEXT A(GRAY, BLACK)
#define T_NUM  A(DGRAY, BLACK)
#define T_KEY  A(BLACK, LCYAN)
#define T_MSG  A(YELLOW, BLACK)
#define GUTTER 5

struct ed {
    char **lines; int n, cap;                 /* the text, a line each (no line endings) */
    int cx, cy;                               /* the cursor: column, line */
    int top, left;                            /* the first line and column shown */
    bool dirty, crlf;
    char path[256], show[128];                /* full path; the name shown */
    char msg[80];
    char clip[256];
    char find[64];
};

static void put(int x, int y, const char *s, u8 attr, int w) {
    volatile u16 *v = vga + y * COLS + x;
    for (int i = 0; i < w && x + i < COLS; i++) { char c = *s ? *s++ : ' '; v[i] = (u16)((u8)c | attr << 8); }
}

static bool grow(struct ed *e) {
    if (e->n < e->cap) return true;
    int nc = e->cap ? e->cap * 2 : 64;
    char **nl = krealloc(e->lines, nc * sizeof *nl);
    if (!nl) return false;
    e->lines = nl; e->cap = nc;
    return true;
}
static bool insert_line(struct ed *e, int at, const char *s, int len) {
    if (!grow(e)) return false;
    char *l = kmalloc(len + 1);
    if (!l) return false;
    memcpy(l, s, len); l[len] = 0;
    memmove(e->lines + at + 1, e->lines + at, (e->n - at) * sizeof *e->lines);
    e->lines[at] = l; e->n++;
    return true;
}
static void remove_line(struct ed *e, int at) {
    kfree(e->lines[at]);
    memmove(e->lines + at, e->lines + at + 1, (e->n - at - 1) * sizeof *e->lines);
    e->n--;
}
static void set_line(struct ed *e, int at, char *s) { kfree(e->lines[at]); e->lines[at] = s; }

static void draw(struct ed *e) {
    char t[COLS + 1];
    snprintf(t, sizeof t, " edit  %s%s", e->show, e->dirty ? "  (changed)" : "");
    put(0, 0, t, T_BAR, COLS);
    snprintf(t, sizeof t, "line %d of %d, col %d ", e->cy + 1, e->n, e->cx + 1);
    put(COLS - (int)strlen(t), 0, t, T_BAR, (int)strlen(t));
    int w = COLS - GUTTER;
    for (int r = 0; r < TEXT_ROWS; r++) {
        int ln = e->top + r;
        if (ln < e->n) {
            char num[8]; snprintf(num, sizeof num, "%4d ", ln + 1);
            put(0, r + 1, num, T_NUM, GUTTER);
            const char *s = e->lines[ln];
            int len = strlen(s);
            put(GUTTER, r + 1, e->left < len ? s + e->left : "", T_TEXT, w);
        } else { put(0, r + 1, "   ~", T_NUM, GUTTER); put(GUTTER, r + 1, "", T_TEXT, w); }
    }
    if (e->msg[0]) put(0, ROWS - 1, e->msg, T_MSG, COLS);
    else {
        static const char *const keys[][2] = { { "^S", "Save" }, { "^F", "Find" }, { "^G", "Go to line" }, { "^K", "Cut line" },
                                               { "^U", "Paste line" }, { "Esc", "Leave" } };
        int x = 0;
        put(0, ROWS - 1, "", T_TEXT, COLS);
        for (unsigned i = 0; i < ARRAY_LEN(keys); i++) {
            put(x, ROWS - 1, keys[i][0], T_KEY, strlen(keys[i][0])); x += strlen(keys[i][0]) + 1;
            put(x, ROWS - 1, keys[i][1], T_TEXT, strlen(keys[i][1])); x += strlen(keys[i][1]) + 3;
        }
    }
    int pos = (e->cy - e->top + 1) * COLS + GUTTER + e->cx - e->left;
    outb(0x3D4, 0x0F); outb(0x3D5, pos & 0xFF);
    outb(0x3D4, 0x0E); outb(0x3D5, pos >> 8);
}

static void keep_visible(struct ed *e) {
    e->cy = CLAMP(e->cy, 0, e->n - 1);
    e->cx = CLAMP(e->cx, 0, (int)strlen(e->lines[e->cy]));
    if (e->cy < e->top) e->top = e->cy;
    if (e->cy >= e->top + TEXT_ROWS) e->top = e->cy - TEXT_ROWS + 1;
    int w = COLS - GUTTER - 1;
    if (e->cx < e->left) e->left = e->cx;
    if (e->cx >= e->left + w) e->left = e->cx - w + 1;
}

/* a question on the bottom line; false if Esc */
static bool prompt(const char *q, char *out, int size) {
    int len = strlen(out);
    for (;;) {
        char t[COLS + 1]; snprintf(t, sizeof t, "%s%s", q, out);
        put(0, ROWS - 1, t, T_MSG, COLS);
        int pos = (ROWS - 1) * COLS + MIN((int)strlen(t), COLS - 1);
        outb(0x3D4, 0x0F); outb(0x3D5, pos & 0xFF); outb(0x3D4, 0x0E); outb(0x3D5, pos >> 8);
        int k = key_get(NULL);
        if (k == KEY_ESC) return false;
        if (k == KEY_ENTER) return true;
        if (k == KEY_BACKSPACE && len) out[--len] = 0;
        else if (k >= 32 && k < 127 && len < size - 1) { out[len++] = (char)k; out[len] = 0; }
    }
}

static bool save(struct ed *e) {
    struct fnode *f = fs_lookup(e->path);
    if (!f) f = fs_create(e->path, false);
    if (!f || f->dir) { snprintf(e->msg, sizeof e->msg, "Can't save to %s", e->show); return false; }
    u32 total = 0;
    for (int i = 0; i < e->n; i++) total += strlen(e->lines[i]) + (e->crlf ? 2 : 1);
    char *buf = kmalloc(total + 1), *p = buf;
    if (!buf) { strlcpy(e->msg, "Not enough memory to save", sizeof e->msg); return false; }
    for (int i = 0; i < e->n; i++) {
        int l = strlen(e->lines[i]); memcpy(p, e->lines[i], l); p += l;
        if (i < e->n - 1 || l) { if (e->crlf) *p++ = '\r'; *p++ = '\n'; }
    }
    bool ok = fs_write(f, buf, (u32)(p - buf));
    kfree(buf);
    if (!ok) { snprintf(e->msg, sizeof e->msg, "Couldn't save: the drive is read-only or full"); return false; }
    e->dirty = false;
    snprintf(e->msg, sizeof e->msg, "Saved %s (%u bytes)", e->show, f->size);
    return true;
}

static void find_next(struct ed *e) {
    if (!e->find[0]) return;
    for (int k = 0; k <= e->n; k++) {
        int ln = (e->cy + k) % e->n;
        const char *s = e->lines[ln];
        const char *from = k == 0 ? s + MIN(e->cx + 1, (int)strlen(s)) : s;
        const char *hit = strcasestr(from, e->find);
        if (hit) { e->cy = ln; e->cx = (int)(hit - s); return; }
    }
    snprintf(e->msg, sizeof e->msg, "\"%s\" isn't in the file", e->find);
}

void edit_file(const char *path, const char *shown) {
    struct ed *e = kzalloc(sizeof *e);
    if (!e) { con_write("edit: not enough memory\n"); return; }
    strlcpy(e->path, path, sizeof e->path);
    strlcpy(e->show, shown, sizeof e->show);
    struct fnode *f = fs_lookup(path);
    if (f && f->dir) { con_printf("edit: %s is a folder\n", shown); kfree(e); return; }
    if (f && !fs_load(f)) { con_printf("edit: the drive couldn't be read\n"); kfree(e); return; }
    if (f) {
        const char *s = (const char *)f->data; u32 n = f->size, a = 0;
        for (u32 i = 0; i < n; i++) if (s[i] == '\r') { e->crlf = true; break; }
        for (u32 i = 0; i <= n; i++) {
            if (i == n || s[i] == '\n') {
                u32 b = i; if (b > a && s[b - 1] == '\r') b--;
                if (i < n || b > a) insert_line(e, e->n, s + a, (int)(b - a));
                a = i + 1;
            }
        }
        snprintf(e->msg, sizeof e->msg, "%d lines", e->n);
    } else { e->crlf = true; snprintf(e->msg, sizeof e->msg, "A new file: Ctrl+S saves it"); }
    if (!e->n) insert_line(e, 0, "", 0);
    for (;;) {
        keep_visible(e);
        draw(e);
        int mods, k = key_get(&mods);
        e->msg[0] = 0;
        bool ctrl = mods & MOD_CTRL;
        if (ctrl && (k == 's' || k == 'S')) { save(e); continue; }
        if (ctrl && (k == 'f' || k == 'F')) { if (prompt("Find: ", e->find, sizeof e->find)) find_next(e); continue; }
        if (ctrl && (k == 'g' || k == 'G')) { char n[12] = ""; if (prompt("Go to line: ", n, sizeof n) && atoi(n) > 0) e->cy = atoi(n) - 1; continue; }
        if (ctrl && (k == 'k' || k == 'K')) {
            strlcpy(e->clip, e->lines[e->cy], sizeof e->clip);
            if (e->n > 1) remove_line(e, e->cy); else set_line(e, 0, strdup(""));
            e->dirty = true; continue;
        }
        if (ctrl && (k == 'u' || k == 'U')) { insert_line(e, e->cy, e->clip, strlen(e->clip)); e->dirty = true; continue; }
        if (k == KEY_ESC) {
            if (e->dirty) {
                put(0, ROWS - 1, "Save the changes first? (y = save, n = throw them away, Esc = stay)", T_MSG, COLS);
                int a = key_get(NULL);
                if (a == KEY_ESC) continue;
                if ((a == 'y' || a == 'Y') && !save(e)) continue;
                if (a != 'y' && a != 'Y' && a != 'n' && a != 'N') continue;
            }
            break;
        }
        char *line = e->lines[e->cy];
        int len = strlen(line);
        switch (k) {
        case KEY_UP: e->cy--; break;
        case KEY_DOWN: e->cy++; break;
        case KEY_LEFT: if (e->cx) e->cx--; else if (e->cy) { e->cy--; e->cx = 9999; } break;
        case KEY_RIGHT: if (e->cx < len) e->cx++; else if (e->cy < e->n - 1) { e->cy++; e->cx = 0; } break;
        case KEY_HOME: e->cx = 0; break;
        case KEY_END: e->cx = len; break;
        case KEY_PGUP: e->cy -= TEXT_ROWS - 1; e->top -= TEXT_ROWS - 1; if (e->top < 0) e->top = 0; break;
        case KEY_PGDN: e->cy += TEXT_ROWS - 1; e->top += TEXT_ROWS - 1; if (e->top > e->n - 1) e->top = MAX(e->n - 1, 0); break;
        case KEY_ENTER: {
            int ind = 0; while (line[ind] == ' ') ind++;                 /* keep the indent */
            ind = MIN(ind, e->cx);
            char *rest = kmalloc(len - e->cx + ind + 1);
            if (!rest) break;
            memset(rest, ' ', ind); strcpy(rest + ind, line + e->cx);
            line[e->cx] = 0;
            if (grow(e)) { memmove(e->lines + e->cy + 2, e->lines + e->cy + 1, (e->n - e->cy - 1) * sizeof *e->lines); e->lines[e->cy + 1] = rest; e->n++; }
            else kfree(rest);
            e->cy++; e->cx = ind; e->dirty = true;
            break;
        }
        case KEY_BACKSPACE:
            if (e->cx) { memmove(line + e->cx - 1, line + e->cx, len - e->cx + 1); e->cx--; e->dirty = true; }
            else if (e->cy) {
                char *prev = e->lines[e->cy - 1]; int pl = strlen(prev);
                char *j = kmalloc(pl + len + 1);
                if (!j) break;
                memcpy(j, prev, pl); strcpy(j + pl, line);
                set_line(e, e->cy - 1, j); remove_line(e, e->cy);
                e->cy--; e->cx = pl; e->dirty = true;
            }
            break;
        case KEY_DELETE:
            if (e->cx < len) { memmove(line + e->cx, line + e->cx + 1, len - e->cx); e->dirty = true; }
            else if (e->cy < e->n - 1) {
                char *next = e->lines[e->cy + 1]; int nl = strlen(next);
                char *j = kmalloc(len + nl + 1);
                if (!j) break;
                memcpy(j, line, len); strcpy(j + len, next);
                set_line(e, e->cy, j); remove_line(e, e->cy + 1); e->dirty = true;
            }
            break;
        case KEY_TAB: k = ' ';
            for (int i = 0; i < 3; i++) {                                 /* 4 spaces */
                char *nl2 = kmalloc(strlen(e->lines[e->cy]) + 2); if (!nl2) break;
                char *ln = e->lines[e->cy];
                memcpy(nl2, ln, e->cx); nl2[e->cx] = ' '; strcpy(nl2 + e->cx + 1, ln + e->cx);
                set_line(e, e->cy, nl2); e->cx++;
            }
            line = e->lines[e->cy]; len = strlen(line);
            /* fall through: the 4th space */
        default:
            if (!ctrl && k >= 32 && k < 256) {
                char *nl2 = kmalloc(len + 2);
                if (!nl2) break;
                memcpy(nl2, line, e->cx); nl2[e->cx] = (char)k; strcpy(nl2 + e->cx + 1, line + e->cx);
                set_line(e, e->cy, nl2); e->cx++; e->dirty = true;
            }
        }
    }
    for (int i = 0; i < e->n; i++) kfree(e->lines[i]);
    kfree(e->lines); kfree(e);
    con_redraw();
}
