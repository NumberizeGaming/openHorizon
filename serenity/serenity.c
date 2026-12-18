/* Serenity 1.0 - the interpreter. See serenity.h.

   The program is read into tokens, then a tree; names are looked up once,
   before it runs (each becomes a global, a local slot or a built-in), and the
   tree is walked to run it. Text and lists live on a small heap that is
   swept for garbage at the start of a statement once enough has been made.
   Values held only by the C code in the middle of an expression are pushed on
   the interpreter's stack while other code runs, so the sweep sees them. */
#include "serenity.h"

typedef unsigned char u8;
typedef unsigned int u32;

#define STACK_MAX   8192
#define DEPTH_MAX   200
#define STEP_LIMIT  40000000u        /* statements one event may take before it counts as stuck */
#define TIME_LIMIT  4000u            /* or milliseconds */
#define GC_EVERY    (2u << 20)       /* bytes made between sweeps */
#define HEAP_MAX    (48u << 20)      /* a program may keep this much */

/* ------------------------------------------------------------------ */
/* little helpers (no C library)                                       */
static void mcpy(void *d, const void *s, u32 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; }
static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int neq(const char *a, int n, const char *b) { for (int i = 0; i < n; i++) if (a[i] != b[i] || !b[i]) return 0; return b[n] == 0; }
static int is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }

static double s_floor(double x) {
    if (x != x) return x;
    if (x >= 2147483647.0 || x <= -2147483647.0) {
        if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;   /* already whole */
        volatile double t = x < 0 ? x - 4503599627370496.0 : x + 4503599627370496.0;
        t = x < 0 ? t + 4503599627370496.0 : t - 4503599627370496.0;
        if (t > x) t -= 1.0;
        return t;
    }
    int i = (int)x;
    double d = (double)i;
    return d > x ? d - 1.0 : d;
}
static double s_fabs(double x) { return x < 0 ? -x : x; }
static double s_sqrt(double x) {
    if (x <= 0) return 0;
    double r = x > 1 ? x / 2 : 1;
    for (int i = 0; i < 60; i++) { double n = (r + x / r) / 2; if (n == r) break; r = n; }
    return r;
}
static double s_fmod(double a, double b) { return a - s_floor(a / b) * b; }
static double s_sin_deg(double deg) {
    double d = s_fmod(deg, 360.0);
    if (d > 180) d -= 360;
    double x = d * 3.14159265358979323846 / 180.0, x2 = x * x, term = x, sum = x;
    for (int k = 1; k < 12; k++) { term *= -x2 / ((2 * k) * (2 * k + 1)); sum += term; }
    return sum;
}

/* ------------------------------------------------------------------ */
/* values and the heap                                                 */
enum { V_NIL, V_NUM, V_BOOL, V_STR, V_LIST, V_FUNC };
typedef struct val { u8 t; double n; void *o; } val;

struct gch { struct gch *next; u8 type, mark, perm; u32 size; };
struct sstr { struct gch h; u32 len; char s[1]; };
struct slist { struct gch h; u32 n, cap; val *v; };

/* ------------------------------------------------------------------ */
/* tokens                                                              */
enum { TK_EOF, TK_NL, TK_NUM, TK_STR, TK_NAME, TK_OP, TK_KW };
enum { K_VAR = 1, K_FUNC, K_ON, K_END, K_IF, K_THEN, K_ELIF, K_ELSE, K_WHILE, K_DO, K_REPEAT, K_TIMES,
       K_FOR, K_TO, K_STEP, K_IN, K_RETURN, K_BREAK, K_CONTINUE, K_AND, K_OR, K_NOT, K_TRUE, K_FALSE, K_NIL };
static const char *const keywords[] = { "", "var", "func", "on", "end", "if", "then", "elif", "else", "while", "do",
    "repeat", "times", "for", "to", "step", "in", "return", "break", "continue", "and", "or", "not", "true", "false", "nil" };
enum { O_ADD = 1, O_SUB, O_MUL, O_DIV, O_MOD, O_LP, O_RP, O_LB, O_RB, O_COMMA, O_EQ, O_NE, O_LT, O_GT, O_LE, O_GE, O_SET, O_SEMI };
struct tok { u8 kind, kw, op; int line; const char *s; int len; double num; };

/* ------------------------------------------------------------------ */
/* the tree                                                            */
enum { N_NUM, N_STR, N_TRUE, N_FALSE, N_NIL, N_NAME, N_LOCAL, N_GLOBAL, N_BUILTIN, N_LIST, N_INDEX, N_CALL,
       N_BIN, N_AND, N_OR, N_NOT, N_NEG,
       S_EXPR, S_ASSIGN, S_IDXSET, S_IF, S_WHILE, S_REPEAT, S_FORTO, S_FORIN, S_RETURN, S_BREAK, S_CONT, S_FUNC };
struct node {
    u8 k, op, decl;
    int line;
    struct node *a, *b, *c, *d, *next;
    double num;
    struct sstr *str;
    const char *name; int nlen;
    int slot;                          /* local or global slot, built-in number, function number */
};

struct fn {
    const char *name; int nlen;
    int nparams, nlocals, line;
    const char *lnames[64]; int llen[64];
    struct node *params, *body;
};

/* built-in functions */
enum { B_PRINT, B_WINDOW, B_CLEAR, B_RECT, B_BOX, B_CIRCLE, B_RING, B_LINE, B_TEXT, B_TEXTWIDTH, B_PIXEL, B_RGB,
       B_BEEP, B_RANDOM, B_LEN, B_STR, B_NUM, B_INT, B_ROUND, B_ABS, B_MIN, B_MAX, B_SQRT, B_SIN, B_COS,
       B_PUSH, B_POP, B_INSERT, B_REMOVE, B_CONTAINS, B_FIND, B_JOIN, B_SPLIT, B_UPPER, B_LOWER, B_SLICE, B_LIST,
       B_TIME, B_HOUR, B_MINUTE, B_SECOND, B_DAY, B_MONTH, B_YEAR, B_MOUSEX, B_MOUSEY, B_MOUSEDOWN,
       B_SAVE, B_LOAD, B_WIDTH, B_HEIGHT, B_QUIT, B_COUNT };
static const char *const builtin_names[B_COUNT] = { "print", "window", "clear", "rect", "box", "circle", "ring", "line",
    "text", "textwidth", "pixel", "rgb", "beep", "random", "len", "str", "num", "int", "round", "abs", "min", "max",
    "sqrt", "sin", "cos", "push", "pop", "insert", "remove", "contains", "find", "join", "split", "upper", "lower",
    "slice", "list", "time", "hour", "minute", "second", "day", "month", "year", "mousex", "mousey", "mousedown",
    "save", "load", "width", "height", "quit" };
static const struct { const char *name; u32 rgb; } colours[] = {
    { "black", 0x000000 }, { "white", 0xFFFFFF }, { "gray", 0x808080 }, { "lightgray", 0xC8C8C8 }, { "darkgray", 0x404040 },
    { "red", 0xE53935 }, { "orange", 0xFB8C00 }, { "yellow", 0xFDD835 }, { "green", 0x43A047 }, { "lime", 0x9CCC65 },
    { "blue", 0x1E88E5 }, { "navy", 0x1A237E }, { "cyan", 0x00BCD4 }, { "teal", 0x00897B }, { "purple", 0x8E24AA },
    { "pink", 0xEC407A }, { "brown", 0x6D4C41 },
};
#define NCOLOURS ((int)(sizeof colours / sizeof colours[0]))

/* ------------------------------------------------------------------ */
struct ser_vm {
    struct ser_host h;
    char err[200]; int err_line;
    /* compiling */
    const char *src;
    struct tok *toks; int ntok, pos;
    struct fn *fns; int nfn, capfn;
    struct fn *cur;                    /* the function being resolved (0: top level) */
    struct node *top;
    void **blocks; int nblocks, capblocks;   /* every allocation of the tree, freed at the end */
    /* globals */
    const char **gname; int *glen; val *gval; int ng, capg;
    /* running */
    val stack[STACK_MAX]; int sp, base, depth;
    val ret;
    u32 steps, t0;
    struct gch *heap; u32 made, kept;
    int ev_start, ev_tick, ev_draw, ev_click, ev_release, ev_move, ev_key;
    int quit;
    int mx, my, mdown;
    u32 rng;
    /* the canvas */
    u32 *px; int w, hgt; char title[64]; int dirty;
};

static void *vm_alloc(ser_vm *vm, u32 n) { return vm->h.alloc(vm->h.ctx, n); }
static void vm_free(ser_vm *vm, void *p) { if (p) vm->h.free(vm->h.ctx, p); }

/* errors: "line N: text" */
static int fail(ser_vm *vm, int line, const char *a, const char *b, int blen, const char *c) {
    if (vm->err[0]) return -1;
    char *o = vm->err; int n = 0, cap = (int)sizeof vm->err - 1;
    vm->err_line = line;
    const char *p = "line ";
    while (*p && n < cap) o[n++] = *p++;
    char d[12]; int k = 0; int l = line; do { d[k++] = (char)('0' + l % 10); l /= 10; } while (l && k < 11);
    while (k && n < cap) o[n++] = d[--k];
    o[n++] = ':'; o[n++] = ' ';
    for (p = a; p && *p && n < cap; ) o[n++] = *p++;
    for (int i = 0; b && i < blen && b[i] && n < cap; i++) o[n++] = b[i];
    for (p = c; p && *p && n < cap; ) o[n++] = *p++;
    o[n] = 0;
    return -1;
}

/* ------------------------------------------------------------------ */
/* the heap                                                            */
static void gc(ser_vm *vm);
static void *gc_new(ser_vm *vm, u8 type, u32 size) {
    if (vm->kept + vm->made + size > HEAP_MAX) gc(vm);
    if (vm->kept + vm->made + size > HEAP_MAX) return 0;
    struct gch *o = vm_alloc(vm, size);
    if (!o) { gc(vm); o = vm_alloc(vm, size); if (!o) return 0; }
    o->type = type; o->size = size;
    o->next = vm->heap; vm->heap = o;
    vm->made += size;
    return o;
}
static struct sstr *new_str(ser_vm *vm, const char *s, u32 len) {
    struct sstr *o = gc_new(vm, V_STR, (u32)sizeof(struct sstr) + len);
    if (!o) return 0;
    o->len = len;
    if (s) mcpy(o->s, s, len);
    o->s[len] = 0;
    return o;
}
static struct slist *new_list(ser_vm *vm, u32 cap) {
    struct slist *l = gc_new(vm, V_LIST, sizeof(struct slist));
    if (!l) return 0;
    if (cap < 4) cap = 4;
    l->v = vm_alloc(vm, cap * (u32)sizeof(val));
    if (!l->v) return 0;
    l->cap = cap;
    vm->made += cap * (u32)sizeof(val);
    return l;
}
static int list_grow(ser_vm *vm, struct slist *l, u32 need) {
    if (need <= l->cap) return 1;
    u32 cap = l->cap * 2; while (cap < need) cap *= 2;
    val *v = vm_alloc(vm, cap * (u32)sizeof(val));
    if (!v) return 0;
    mcpy(v, l->v, l->n * (u32)sizeof(val));
    vm_free(vm, l->v);
    vm->made += (cap - l->cap) * (u32)sizeof(val);
    l->h.size += (cap - l->cap) * (u32)sizeof(val);
    l->v = v; l->cap = cap;
    return 1;
}
static void mark_val(val v);
static void mark_obj(struct gch *o) {
    if (!o || o->mark) return;
    o->mark = 1;
    if (o->type == V_LIST) { struct slist *l = (struct slist *)o; for (u32 i = 0; i < l->n; i++) mark_val(l->v[i]); }
}
static void mark_val(val v) { if (v.t == V_STR || v.t == V_LIST) mark_obj(v.o); }
static void gc(ser_vm *vm) {
    for (int i = 0; i < vm->ng; i++) mark_val(vm->gval[i]);
    for (int i = 0; i < vm->sp; i++) mark_val(vm->stack[i]);
    mark_val(vm->ret);
    struct gch **pp = &vm->heap;
    u32 kept = 0;
    while (*pp) {
        struct gch *o = *pp;
        if (o->mark || o->perm) { o->mark = 0; kept += o->size; pp = &o->next; continue; }
        *pp = o->next;
        if (o->type == V_LIST) vm_free(vm, ((struct slist *)o)->v);
        vm_free(vm, o);
    }
    vm->kept = kept; vm->made = 0;
}

/* ------------------------------------------------------------------ */
/* numbers and text                                                    */
static int fmt_num(double v, char *out) {
    int n = 0;
    if (v != v) { mcpy(out, "nan", 4); return 3; }
    if (v < 0) { out[n++] = '-'; v = -v; }
    if (v > 1e300) { mcpy(out + n, "infinity", 9); return n + 8; }
    double ip = s_floor(v), fr = v - ip;
    long frac = (long)(fr * 1000000.0 + 0.5);
    if (frac >= 1000000) { ip += 1; frac -= 1000000; }
    char d[400]; int k = 0;
    do { double q = s_floor(ip / 10); int dig = (int)(ip - q * 10); if (dig < 0) dig = 0; if (dig > 9) dig = 9; d[k++] = (char)('0' + dig); ip = q; } while (ip >= 1 && k < 390);
    while (k) out[n++] = d[--k];
    if (frac) {
        char f[6]; for (int i = 5; i >= 0; i--) { f[i] = (char)('0' + frac % 10); frac /= 10; }
        int last = 5; while (last >= 0 && f[last] == '0') last--;
        out[n++] = '.';
        for (int i = 0; i <= last; i++) out[n++] = f[i];
    }
    out[n] = 0;
    return n;
}

/* text for any value, into a growing buffer */
struct sb { char *p; u32 n, cap; ser_vm *vm; int bad; };
static void sb_add(struct sb *b, const char *s, u32 len) {
    if (b->bad) return;
    if (b->n + len + 1 > b->cap) {
        u32 cap = b->cap ? b->cap * 2 : 64; while (cap < b->n + len + 1) cap *= 2;
        char *p = vm_alloc(b->vm, cap);
        if (!p) { b->bad = 1; return; }
        if (b->p) { mcpy(p, b->p, b->n); vm_free(b->vm, b->p); }
        b->p = p; b->cap = cap;
    }
    mcpy(b->p + b->n, s, len); b->n += len; b->p[b->n] = 0;
}
static void sb_val(struct sb *b, val v, int depth, int quote) {
    char t[420];
    switch (v.t) {
    case V_NIL: sb_add(b, "nil", 3); break;
    case V_BOOL: if (v.n) sb_add(b, "true", 4); else sb_add(b, "false", 5); break;
    case V_NUM: sb_add(b, t, (u32)fmt_num(v.n, t)); break;
    case V_FUNC: sb_add(b, "<func>", 6); break;
    case V_STR: { struct sstr *s = v.o; if (quote) sb_add(b, "\"", 1); sb_add(b, s->s, s->len); if (quote) sb_add(b, "\"", 1); break; }
    case V_LIST: {
        struct slist *l = v.o;
        if (depth > 3) { sb_add(b, "[...]", 5); break; }
        sb_add(b, "[", 1);
        for (u32 i = 0; i < l->n; i++) { if (i) sb_add(b, ", ", 2); sb_val(b, l->v[i], depth + 1, 1); }
        sb_add(b, "]", 1);
        break; }
    }
}
static val mk_num(double n) { val v; v.t = V_NUM; v.n = n; v.o = 0; return v; }
static val mk_bool(int b) { val v; v.t = V_BOOL; v.n = b ? 1 : 0; v.o = 0; return v; }
static val mk_nil(void) { val v; v.t = V_NIL; v.n = 0; v.o = 0; return v; }
static val mk_obj(u8 t, void *o) { val v; v.t = t; v.n = 0; v.o = o; return v; }

static int truthy(val v) {
    switch (v.t) {
    case V_NIL: return 0;
    case V_BOOL: case V_NUM: return v.n != 0;
    case V_STR: return ((struct sstr *)v.o)->len != 0;
    default: return 1;
    }
}
static const char *type_name(val v) {
    static const char *const n[] = { "nothing (nil)", "a number", "true/false", "text", "a list", "a func" };
    return n[v.t];
}

/* ------------------------------------------------------------------ */
/* reading the program into tokens                                     */
static int lex(ser_vm *vm) {
    const char *s = vm->src;
    int cap = 256, line = 1, depth = 0;
    vm->toks = vm_alloc(vm, cap * (u32)sizeof(struct tok));
    if (!vm->toks) return fail(vm, 1, "out of memory", 0, 0, 0);
    vm->ntok = 0;
    for (;;) {
        if (vm->ntok + 2 >= cap) {
            struct tok *t = vm_alloc(vm, cap * 2 * (u32)sizeof(struct tok));
            if (!t) return fail(vm, line, "out of memory", 0, 0, 0);
            mcpy(t, vm->toks, vm->ntok * (u32)sizeof(struct tok));
            vm_free(vm, vm->toks); vm->toks = t; cap *= 2;
        }
        struct tok *t = &vm->toks[vm->ntok];
        t->kind = 0; t->kw = 0; t->op = 0; t->num = 0;
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        if (*s == '#') { while (*s && *s != '\n') s++; continue; }
        t->line = line; t->s = s; t->len = 0;
        if (!*s) { if (vm->ntok && vm->toks[vm->ntok - 1].kind != TK_NL) { t->kind = TK_NL; vm->ntok++; t = &vm->toks[vm->ntok]; t->line = line; } t->kind = TK_EOF; vm->ntok++; return 0; }
        if (*s == '\n') {
            s++; line++;
            if (depth > 0) continue;                       /* inside ( ) or [ ]: a line break is just space */
            if (vm->ntok && vm->toks[vm->ntok - 1].kind != TK_NL) { t->kind = TK_NL; vm->ntok++; }
            continue;
        }
        if (is_digit(*s) || (*s == '.' && is_digit(s[1]))) {
            double v = 0;
            if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
                s += 2;
                for (;;) {
                    int c = *s, d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (d < 0) break;
                    v = v * 16 + d; s++;
                }
            } else {
                while (is_digit(*s)) v = v * 10 + (*s++ - '0');
                if (*s == '.' && is_digit(s[1])) { s++; double f = 0.1; while (is_digit(*s)) { v += (*s++ - '0') * f; f /= 10; } }
            }
            t->kind = TK_NUM; t->num = v; t->len = (int)(s - t->s);
            vm->ntok++;
            continue;
        }
        if (is_alpha(*s)) {
            while (is_alpha(*s) || is_digit(*s)) s++;
            t->len = (int)(s - t->s);
            t->kind = TK_NAME;
            for (int k = 1; k < (int)(sizeof keywords / sizeof keywords[0]); k++)
                if (neq(t->s, t->len, keywords[k])) { t->kind = TK_KW; t->kw = (u8)k; break; }
            vm->ntok++;
            continue;
        }
        if (*s == '"' || *s == '\'') {
            char q = *s++;
            t->s = s;
            while (*s && *s != q && *s != '\n') { if (*s == '\\' && s[1]) s++; s++; }
            if (*s != q) return fail(vm, line, "this text has no closing quote", 0, 0, 0);
            t->len = (int)(s - t->s);
            s++;
            t->kind = TK_STR;
            vm->ntok++;
            continue;
        }
        static const char two[][3] = { "==", "!=", "<=", ">=" };
        static const u8 twoop[] = { O_EQ, O_NE, O_LE, O_GE };
        int op = 0;
        for (int k = 0; k < 4; k++) if (s[0] == two[k][0] && s[1] == two[k][1]) { op = twoop[k]; s += 2; break; }
        if (!op) {
            switch (*s) {
            case '+': op = O_ADD; break; case '-': op = O_SUB; break; case '*': op = O_MUL; break;
            case '/': op = O_DIV; break; case '%': op = O_MOD; break; case '(': op = O_LP; break;
            case ')': op = O_RP; break; case '[': op = O_LB; break; case ']': op = O_RB; break;
            case ',': op = O_COMMA; break; case '<': op = O_LT; break; case '>': op = O_GT; break;
            case '=': op = O_SET; break; case ';': op = O_SEMI; break;
            }
            if (!op) { char c[2] = { *s, 0 }; return fail(vm, line, "I don't understand the symbol ", c, 1, ""); }
            s++;
        }
        if (op == O_LP || op == O_LB) depth++;
        if ((op == O_RP || op == O_RB) && depth > 0) depth--;
        t->kind = TK_OP; t->op = (u8)op; t->len = (int)(s - t->s);
        vm->ntok++;
    }
}

/* ------------------------------------------------------------------ */
/* the parser                                                          */
static void *tree_alloc(ser_vm *vm, u32 n) {
    if (vm->nblocks == vm->capblocks) {
        int cap = vm->capblocks ? vm->capblocks * 2 : 256;
        void **b = vm_alloc(vm, (u32)cap * (u32)sizeof(void *));
        if (!b) return 0;
        if (vm->blocks) { mcpy(b, vm->blocks, (u32)vm->nblocks * (u32)sizeof(void *)); vm_free(vm, vm->blocks); }
        vm->blocks = b; vm->capblocks = cap;
    }
    void *p = vm_alloc(vm, n);
    if (p) vm->blocks[vm->nblocks++] = p;
    return p;
}
static struct tok *peek(ser_vm *vm) { return &vm->toks[vm->pos]; }
static struct tok *next(ser_vm *vm) { struct tok *t = &vm->toks[vm->pos]; if (t->kind != TK_EOF) vm->pos++; return t; }
static int is_op(ser_vm *vm, int op) { struct tok *t = peek(vm); return t->kind == TK_OP && t->op == op; }
static int is_kw(ser_vm *vm, int kw) { struct tok *t = peek(vm); return t->kind == TK_KW && t->kw == kw; }
static struct node *mk(ser_vm *vm, int k, int line) {
    struct node *n = tree_alloc(vm, sizeof *n);
    if (!n) { fail(vm, line, "out of memory", 0, 0, 0); return 0; }
    n->k = (u8)k; n->line = line;
    return n;
}
static const char *tok_text(struct tok *t) {
    static const char *const ops[] = { "", "+", "-", "*", "/", "%", "(", ")", "[", "]", ",", "==", "!=", "<", ">", "<=", ">=", "=", ";" };
    if (t->kind == TK_EOF) return "the end of the program";
    if (t->kind == TK_NL) return "the end of the line";
    if (t->kind == TK_OP) return ops[t->op];
    return 0;
}
static struct node *perr(ser_vm *vm, const char *want) {
    struct tok *t = peek(vm);
    const char *tt = tok_text(t);
    char buf[120]; int n = 0;
    const char *p = want; while (*p && n < 60) buf[n++] = *p++;
    p = ", but found "; while (*p) buf[n++] = *p++;
    if (tt) { p = tt; while (*p && n < 118) buf[n++] = *p++; buf[n] = 0; fail(vm, t->line, buf, 0, 0, 0); }
    else { buf[n++] = '\''; buf[n] = 0; fail(vm, t->line, buf, t->s, t->len > 30 ? 30 : t->len, "'"); }
    return 0;
}
static struct node *expr(ser_vm *vm);
static struct node *block(ser_vm *vm);

static struct sstr *perm_str(ser_vm *vm, const char *s, int len, int escapes) {
    struct sstr *o = new_str(vm, 0, (u32)len);
    if (!o) return 0;
    o->h.perm = 1;
    u32 n = 0;
    for (int i = 0; i < len; i++) {
        char c = s[i];
        if (escapes && c == '\\' && i + 1 < len) {
            c = s[++i];
            if (c == 'n') c = '\n'; else if (c == 't') c = '\t';
        }
        o->s[n++] = c;
    }
    o->s[n] = 0; o->len = n;
    return o;
}

/* a list of expressions up to the closing ) or ] */
static struct node *expr_list(ser_vm *vm, int close, int *count) {
    struct node *first = 0, **tail = &first;
    *count = 0;
    if (is_op(vm, close)) { next(vm); return 0; }
    for (;;) {
        struct node *e = expr(vm);
        if (!e) return 0;
        *tail = e; tail = &e->next; (*count)++;
        if (is_op(vm, O_COMMA)) { next(vm); continue; }
        if (is_op(vm, close)) { next(vm); return first; }
        perr(vm, close == O_RP ? "I expected , or )" : "I expected , or ]");
        return 0;
    }
}
static struct node *primary(ser_vm *vm) {
    struct tok *t = next(vm);
    struct node *n;
    if (t->kind == TK_NUM) { n = mk(vm, N_NUM, t->line); if (n) n->num = t->num; return n; }
    if (t->kind == TK_STR) { n = mk(vm, N_STR, t->line); if (n && !(n->str = perm_str(vm, t->s, t->len, 1))) return 0; return n; }
    if (t->kind == TK_NAME) { n = mk(vm, N_NAME, t->line); if (n) { n->name = t->s; n->nlen = t->len; } return n; }
    if (t->kind == TK_KW && t->kw == K_TRUE) return mk(vm, N_TRUE, t->line);
    if (t->kind == TK_KW && t->kw == K_FALSE) return mk(vm, N_FALSE, t->line);
    if (t->kind == TK_KW && t->kw == K_NIL) return mk(vm, N_NIL, t->line);
    if (t->kind == TK_OP && t->op == O_LP) {
        n = expr(vm);
        if (!n) return 0;
        if (!is_op(vm, O_RP)) return perr(vm, "I expected )");
        next(vm);
        return n;
    }
    if (t->kind == TK_OP && t->op == O_LB) {
        n = mk(vm, N_LIST, t->line);
        if (!n) return 0;
        int cnt; n->a = expr_list(vm, O_RB, &cnt);
        if (vm->err[0]) return 0;
        n->slot = cnt;
        return n;
    }
    vm->pos--;
    return perr(vm, "I expected a value");
}
static struct node *postfix(ser_vm *vm) {
    struct node *n = primary(vm);
    while (n) {
        if (is_op(vm, O_LP)) {
            int line = next(vm)->line;
            struct node *c = mk(vm, N_CALL, line);
            if (!c) return 0;
            c->a = n;
            int cnt; c->b = expr_list(vm, O_RP, &cnt);
            if (vm->err[0]) return 0;
            c->slot = cnt;
            n = c;
        } else if (is_op(vm, O_LB)) {
            int line = next(vm)->line;
            struct node *ix = mk(vm, N_INDEX, line);
            if (!ix) return 0;
            ix->a = n; ix->b = expr(vm);
            if (!ix->b) return 0;
            if (!is_op(vm, O_RB)) return perr(vm, "I expected ]");
            next(vm);
            n = ix;
        } else break;
    }
    return n;
}
static struct node *unary(ser_vm *vm) {
    if (is_op(vm, O_SUB)) {
        int line = next(vm)->line;
        struct node *n = mk(vm, N_NEG, line);
        if (n && !(n->a = unary(vm))) return 0;
        return n;
    }
    return postfix(vm);
}
static struct node *binary(ser_vm *vm, int level);
static const u8 level_ops[3][4] = { { O_EQ, O_NE, O_LT, O_GT }, { O_ADD, O_SUB }, { O_MUL, O_DIV, O_MOD } };
static int at_level_op(ser_vm *vm, int level) {
    struct tok *t = peek(vm);
    if (t->kind != TK_OP) return 0;
    if (level == 0) return t->op == O_EQ || t->op == O_NE || t->op == O_LT || t->op == O_GT || t->op == O_LE || t->op == O_GE;
    for (int i = 0; i < 4 && level_ops[level][i]; i++) if (t->op == level_ops[level][i]) return 1;
    return 0;
}
static struct node *binary(ser_vm *vm, int level) {
    if (level == 3) return unary(vm);
    struct node *l = binary(vm, level + 1);
    while (l && at_level_op(vm, level)) {
        struct tok *t = next(vm);
        struct node *n = mk(vm, N_BIN, t->line);
        if (!n) return 0;
        n->op = t->op; n->a = l; n->b = binary(vm, level + 1);
        if (!n->b) return 0;
        l = n;
        if (level == 0 && at_level_op(vm, 0)) { fail(vm, peek(vm)->line, "use 'and' to join two comparisons, like: a < b and b < c", 0, 0, 0); return 0; }
    }
    return l;
}
static struct node *not_expr(ser_vm *vm) {
    if (is_kw(vm, K_NOT)) {
        int line = next(vm)->line;
        struct node *n = mk(vm, N_NOT, line);
        if (n && !(n->a = not_expr(vm))) return 0;
        return n;
    }
    return binary(vm, 0);
}
static struct node *and_expr(ser_vm *vm) {
    struct node *l = not_expr(vm);
    while (l && is_kw(vm, K_AND)) {
        int line = next(vm)->line;
        struct node *n = mk(vm, N_AND, line);
        if (!n) return 0;
        n->a = l; n->b = not_expr(vm);
        if (!n->b) return 0;
        l = n;
    }
    return l;
}
static struct node *expr(ser_vm *vm) {
    struct node *l = and_expr(vm);
    while (l && is_kw(vm, K_OR)) {
        int line = next(vm)->line;
        struct node *n = mk(vm, N_OR, line);
        if (!n) return 0;
        n->a = l; n->b = and_expr(vm);
        if (!n->b) return 0;
        l = n;
    }
    return l;
}

static int end_of_stmt(ser_vm *vm) {
    struct tok *t = peek(vm);
    if (t->kind == TK_NL || (t->kind == TK_OP && t->op == O_SEMI)) { next(vm); return 1; }
    if (t->kind == TK_EOF) return 1;
    if (t->kind == TK_KW && (t->kw == K_END || t->kw == K_ELSE || t->kw == K_ELIF)) return 1;
    perr(vm, "I expected the end of the line");
    return 0;
}
static struct node *name_node(ser_vm *vm, const char *what) {
    struct tok *t = peek(vm);
    if (t->kind != TK_NAME) return perr(vm, what);
    next(vm);
    struct node *n = mk(vm, N_NAME, t->line);
    if (n) { n->name = t->s; n->nlen = t->len; }
    return n;
}
static int expect_end(ser_vm *vm, const char *what, int line) {
    if (is_kw(vm, K_END)) { next(vm); return 1; }
    char buf[80]; int n = 0;
    const char *p = "I expected 'end' to close the '"; while (*p) buf[n++] = *p++;
    while (*what) buf[n++] = *what++;
    p = "' on line "; while (*p) buf[n++] = *p++;
    char d[12]; int k = 0; do { d[k++] = (char)('0' + line % 10); line /= 10; } while (line);
    while (k) buf[n++] = d[--k];
    buf[n] = 0;
    perr(vm, buf);
    return 0;
}

static struct node *func_def(ser_vm *vm, int is_event, int line) {
    struct tok *nt = peek(vm);
    if (nt->kind != TK_NAME) return perr(vm, is_event ? "I expected an event name, like tick or click" : "I expected the func's name");
    next(vm);
    if (vm->nfn == vm->capfn) {
        int cap = vm->capfn ? vm->capfn * 2 : 16;
        struct fn *f = vm_alloc(vm, (u32)cap * (u32)sizeof(struct fn));
        if (!f) { fail(vm, line, "out of memory", 0, 0, 0); return 0; }
        if (vm->fns) { mcpy(f, vm->fns, (u32)vm->nfn * (u32)sizeof(struct fn)); vm_free(vm, vm->fns); }
        vm->fns = f; vm->capfn = cap;
    }
    struct node *n = mk(vm, S_FUNC, line);
    if (!n) return 0;
    int idx = vm->nfn++;
    struct fn *f = &vm->fns[idx];
    f->line = line;
    if (is_event) {
        char *nm = tree_alloc(vm, (u32)nt->len + 4);
        if (!nm) return 0;
        nm[0] = 'o'; nm[1] = 'n'; nm[2] = ':'; mcpy(nm + 3, nt->s, (u32)nt->len); nm[nt->len + 3] = 0;
        f->name = nm; f->nlen = nt->len + 3;
    } else { f->name = nt->s; f->nlen = nt->len; }
    n->slot = idx; n->name = f->name; n->nlen = f->nlen;
    if (is_op(vm, O_LP)) {
        next(vm);
        struct node **tail = &f->params;
        if (is_op(vm, O_RP)) next(vm);
        else for (;;) {
            struct node *p = name_node(vm, "I expected a name for the input");
            if (!p) return 0;
            *tail = p; tail = &p->next; f->nparams++;
            if (is_op(vm, O_COMMA)) { next(vm); continue; }
            if (is_op(vm, O_RP)) { next(vm); break; }
            return perr(vm, "I expected , or )");
        }
    } else if (!is_event) return perr(vm, "I expected ( after the func's name");
    f->body = block(vm);
    if (vm->err[0]) return 0;
    if (!expect_end(vm, is_event ? "on" : "func", line)) return 0;
    return n;
}

static struct node *statement(ser_vm *vm, int top) {
    struct tok *t = peek(vm);
    int line = t->line;
    if (t->kind == TK_KW) switch (t->kw) {
    case K_VAR: {
        next(vm);
        struct node *n = mk(vm, S_ASSIGN, line);
        if (!n || !(n->a = name_node(vm, "I expected a name after var"))) return 0;
        n->decl = 1;
        if (is_op(vm, O_SET)) { next(vm); if (!(n->b = expr(vm))) return 0; }
        else if (!(n->b = mk(vm, N_NIL, line))) return 0;
        return n; }
    case K_FUNC: case K_ON:
        if (!top) { fail(vm, line, t->kw == K_FUNC ? "a func" : "an 'on' event", 0, 0, " must be at the top of the program, not inside a block"); return 0; }
        next(vm);
        return func_def(vm, t->kw == K_ON, line);
    case K_IF: {
        next(vm);
        struct node *n = mk(vm, S_IF, line);
        if (!n || !(n->a = expr(vm))) return 0;
        if (is_kw(vm, K_THEN)) next(vm);
        n->b = block(vm);
        if (vm->err[0]) return 0;
        struct node *cur = n;
        while (is_kw(vm, K_ELIF)) {
            int l2 = next(vm)->line;
            struct node *e = mk(vm, S_IF, l2);
            if (!e || !(e->a = expr(vm))) return 0;
            if (is_kw(vm, K_THEN)) next(vm);
            e->b = block(vm);
            if (vm->err[0]) return 0;
            cur->c = e; cur->decl = 1;            /* decl: the else part is an elif */
            cur = e;
        }
        if (is_kw(vm, K_ELSE)) { next(vm); cur->c = block(vm); if (vm->err[0]) return 0; }
        if (!expect_end(vm, "if", line)) return 0;
        return n; }
    case K_WHILE: {
        next(vm);
        struct node *n = mk(vm, S_WHILE, line);
        if (!n || !(n->a = expr(vm))) return 0;
        if (is_kw(vm, K_DO)) next(vm);
        n->b = block(vm);
        if (vm->err[0] || !expect_end(vm, "while", line)) return 0;
        return n; }
    case K_REPEAT: {
        next(vm);
        struct node *n = mk(vm, S_REPEAT, line);
        if (!n || !(n->a = expr(vm))) return 0;
        if (is_kw(vm, K_TIMES)) next(vm);
        n->b = block(vm);
        if (vm->err[0] || !expect_end(vm, "repeat", line)) return 0;
        return n; }
    case K_FOR: {
        next(vm);
        struct node *v = name_node(vm, "I expected a name after for");
        if (!v) return 0;
        struct node *n;
        if (is_op(vm, O_SET)) {
            next(vm);
            n = mk(vm, S_FORTO, line);
            if (!n || !(n->b = expr(vm))) return 0;
            if (!is_kw(vm, K_TO)) return perr(vm, "I expected 'to'");
            next(vm);
            if (!(n->c = expr(vm))) return 0;
            if (is_kw(vm, K_STEP)) { next(vm); if (!(n->d = expr(vm))) return 0; }
        } else if (is_kw(vm, K_IN)) {
            next(vm);
            n = mk(vm, S_FORIN, line);
            if (!n || !(n->b = expr(vm))) return 0;
        } else return perr(vm, "I expected = or 'in'");
        n->a = v;
        if (is_kw(vm, K_DO)) next(vm);
        struct node *body = block(vm);
        if (vm->err[0] || !expect_end(vm, "for", line)) return 0;
        n->next = 0;
        /* the body goes in a spare field: d is the step for "to", so keep the body in str's place */
        n->str = (struct sstr *)body;
        return n; }
    case K_RETURN: {
        next(vm);
        struct node *n = mk(vm, S_RETURN, line);
        if (!n) return 0;
        struct tok *p = peek(vm);
        if (!(p->kind == TK_NL || p->kind == TK_EOF || (p->kind == TK_OP && p->op == O_SEMI) || (p->kind == TK_KW && (p->kw == K_END || p->kw == K_ELSE || p->kw == K_ELIF))))
            if (!(n->a = expr(vm))) return 0;
        return n; }
    case K_BREAK: next(vm); return mk(vm, S_BREAK, line);
    case K_CONTINUE: next(vm); return mk(vm, S_CONT, line);
    case K_END: case K_ELSE: case K_ELIF:
        fail(vm, line, "there is an extra '", t->s, t->len, "' here, with nothing to close"); return 0;
    }
    struct node *e = expr(vm);
    if (!e) return 0;
    if (is_op(vm, O_SET)) {
        next(vm);
        if (e->k == N_NAME) {
            struct node *n = mk(vm, S_ASSIGN, line);
            if (!n) return 0;
            n->a = e;
            if (!(n->b = expr(vm))) return 0;
            return n;
        }
        if (e->k == N_INDEX) {
            struct node *n = mk(vm, S_IDXSET, line);
            if (!n) return 0;
            n->a = e->a; n->b = e->b;
            if (!(n->c = expr(vm))) return 0;
            return n;
        }
        fail(vm, line, "the left side of = must be a name or a list item", 0, 0, 0);
        return 0;
    }
    if (e->k != N_CALL) {
        if (e->k == N_BIN && e->op == O_EQ) { fail(vm, line, "this compares with ==, use = to set a variable", 0, 0, 0); return 0; }
        fail(vm, line, "this line does nothing: call a func, or set a variable with =", 0, 0, 0);
        return 0;
    }
    struct node *n = mk(vm, S_EXPR, line);
    if (n) n->a = e;
    return n;
}
static struct node *stmts(ser_vm *vm, int top) {
    struct node *first = 0, **tail = &first;
    for (;;) {
        while (peek(vm)->kind == TK_NL || is_op(vm, O_SEMI)) next(vm);
        struct tok *t = peek(vm);
        if (t->kind == TK_EOF) break;
        if (!top && t->kind == TK_KW && (t->kw == K_END || t->kw == K_ELSE || t->kw == K_ELIF)) break;
        struct node *s = statement(vm, top);
        if (!s) return 0;
        *tail = s; tail = &s->next;
        if (!end_of_stmt(vm)) return 0;
    }
    return first;
}
static struct node *block(ser_vm *vm) { return stmts(vm, 0); }

/* ------------------------------------------------------------------ */
/* names                                                               */
static int global_find(ser_vm *vm, const char *s, int len) {
    for (int i = 0; i < vm->ng; i++) if (vm->glen[i] == len) { int k = 0; while (k < len && vm->gname[i][k] == s[k]) k++; if (k == len) return i; }
    return -1;
}
static int global_add(ser_vm *vm, const char *s, int len) {
    int i = global_find(vm, s, len);
    if (i >= 0) return i;
    if (vm->ng == vm->capg) {
        int cap = vm->capg ? vm->capg * 2 : 64;
        const char **gn = vm_alloc(vm, (u32)cap * (u32)sizeof(char *));
        int *gl = vm_alloc(vm, (u32)cap * (u32)sizeof(int));
        val *gv = vm_alloc(vm, (u32)cap * (u32)sizeof(val));
        if (!gn || !gl || !gv) return -1;
        if (vm->ng) {
            mcpy(gn, vm->gname, (u32)vm->ng * (u32)sizeof(char *)); mcpy(gl, vm->glen, (u32)vm->ng * (u32)sizeof(int));
            mcpy(gv, vm->gval, (u32)vm->ng * (u32)sizeof(val));
            vm_free(vm, vm->gname); vm_free(vm, vm->glen); vm_free(vm, vm->gval);
        }
        vm->gname = gn; vm->glen = gl; vm->gval = gv; vm->capg = cap;
    }
    vm->gname[vm->ng] = s; vm->glen[vm->ng] = len; vm->gval[vm->ng] = mk_nil();
    return vm->ng++;
}
static int builtin_find(const char *s, int len) {
    for (int i = 0; i < B_COUNT; i++) if (neq(s, len, builtin_names[i])) return i;
    return -1;
}
static int local_find(struct fn *f, const char *s, int len) {
    for (int i = 0; i < f->nlocals; i++) if (f->llen[i] == len) { int k = 0; while (k < len && f->lnames[i][k] == s[k]) k++; if (k == len) return i; }
    return -1;
}
static int local_add(ser_vm *vm, struct fn *f, struct node *n) {
    int i = local_find(f, n->name, n->nlen);
    if (i >= 0) return i;
    if (f->nlocals >= 64) return fail(vm, n->line, "this func has too many variables (64 at most)", 0, 0, 0);
    f->lnames[f->nlocals] = n->name; f->llen[f->nlocals] = n->nlen;
    return f->nlocals++;
}

/* the globals the top level makes: var, =, for, and every func and event */
static int collect(ser_vm *vm, struct node *s) {
    for (; s; s = s->next) {
        switch (s->k) {
        case S_ASSIGN: if (global_add(vm, s->a->name, s->a->nlen) < 0) return fail(vm, s->line, "out of memory", 0, 0, 0); break;
        case S_FUNC:
            if (vm->fns[s->slot].name[0] != 'o' || vm->fns[s->slot].name[2] != ':') {
                int g = global_add(vm, s->name, s->nlen);
                if (g < 0) return -1;
                vm->gval[g].t = V_FUNC; vm->gval[g].n = s->slot;
            }
            break;
        case S_FORTO: case S_FORIN:
            if (global_add(vm, s->a->name, s->a->nlen) < 0) return -1;
            if (collect(vm, (struct node *)s->str) < 0) return -1;
            break;
        case S_IF: if (collect(vm, s->b) < 0) return -1; if (s->decl) { struct node one = *s->c; one.next = 0; if (collect(vm, &one) < 0) return -1; } else if (collect(vm, s->c) < 0) return -1; break;
        case S_WHILE: case S_REPEAT: if (collect(vm, s->b) < 0) return -1; break;
        }
    }
    return 0;
}

static int resolve_list(ser_vm *vm, struct node *n);
static int resolve_read(ser_vm *vm, struct node *n) {
    if (vm->cur) { int l = local_find(vm->cur, n->name, n->nlen); if (l >= 0) { n->k = N_LOCAL; n->slot = l; return 0; } }
    int g = global_find(vm, n->name, n->nlen);
    if (g >= 0) { n->k = N_GLOBAL; n->slot = g; return 0; }
    int b = builtin_find(n->name, n->nlen);
    if (b >= 0) { n->k = N_BUILTIN; n->slot = b; return 0; }
    return fail(vm, n->line, "I don't know what '", n->name, n->nlen, "' is (make it first with var)");
}
static int resolve_target(ser_vm *vm, struct node *n, int declare) {
    if (!vm->cur) { n->k = N_GLOBAL; n->slot = global_add(vm, n->name, n->nlen); return n->slot < 0 ? -1 : 0; }
    int l = local_find(vm->cur, n->name, n->nlen);
    if (l < 0 && !declare) { int g = global_find(vm, n->name, n->nlen); if (g >= 0) { n->k = N_GLOBAL; n->slot = g; return 0; } }
    if (l < 0 && builtin_find(n->name, n->nlen) >= 0 && !declare)
        return fail(vm, n->line, "'", n->name, n->nlen, "' is a built-in func; pick another name");
    if (l < 0) l = local_add(vm, vm->cur, n);
    if (l < 0) return -1;
    n->k = N_LOCAL; n->slot = l;
    return 0;
}
static int resolve(ser_vm *vm, struct node *n) {
    if (!n) return 0;
    switch (n->k) {
    case N_NAME: return resolve_read(vm, n);
    case N_LIST: return resolve_list(vm, n->a);
    case N_CALL: if (resolve(vm, n->a) < 0) return -1; return resolve_list(vm, n->b);
    case N_INDEX: case N_BIN: case N_AND: case N_OR: return resolve(vm, n->a) < 0 ? -1 : resolve(vm, n->b);
    case N_NOT: case N_NEG: case S_EXPR: case S_RETURN: return resolve(vm, n->a);
    case S_ASSIGN: if (resolve(vm, n->b) < 0) return -1; return resolve_target(vm, n->a, n->decl);
    case S_IDXSET: if (resolve(vm, n->a) < 0 || resolve(vm, n->b) < 0) return -1; return resolve(vm, n->c);
    case S_IF:
        if (resolve(vm, n->a) < 0 || resolve_list(vm, n->b) < 0) return -1;
        if (n->decl) return resolve(vm, n->c);          /* an elif: one statement */
        return resolve_list(vm, n->c);
    case S_WHILE: case S_REPEAT: if (resolve(vm, n->a) < 0) return -1; return resolve_list(vm, n->b);
    case S_FORTO:
        if (resolve(vm, n->b) < 0 || resolve(vm, n->c) < 0 || resolve(vm, n->d) < 0) return -1;
        if (resolve_target(vm, n->a, 1) < 0) return -1;
        return resolve_list(vm, (struct node *)n->str);
    case S_FORIN:
        if (resolve(vm, n->b) < 0) return -1;
        if (resolve_target(vm, n->a, 1) < 0) return -1;
        return resolve_list(vm, (struct node *)n->str);
    case S_FUNC: {
        if (vm->cur) return fail(vm, n->line, "a func can't be inside another func", 0, 0, 0);
        struct fn *f = &vm->fns[n->slot];
        vm->cur = f;
        for (struct node *p = f->params; p; p = p->next) {
            if (local_find(f, p->name, p->nlen) >= 0) { vm->cur = 0; return fail(vm, p->line, "two inputs are both called '", p->name, p->nlen, "'"); }
            if (local_add(vm, f, p) < 0) { vm->cur = 0; return -1; }
        }
        int r = resolve_list(vm, f->body);
        vm->cur = 0;
        return r; }
    }
    return 0;
}
static int resolve_list(ser_vm *vm, struct node *n) { for (; n; n = n->next) if (resolve(vm, n) < 0) return -1; return 0; }

/* ------------------------------------------------------------------ */
/* running                                                             */
enum { R_OK, R_BREAK, R_CONT, R_RET, R_ERR };
static int push(ser_vm *vm, val v, int line) {
    if (vm->sp >= STACK_MAX) return fail(vm, line, "too much is going on at once (the stack is full)", 0, 0, 0);
    vm->stack[vm->sp++] = v;
    return 0;
}
static int rt_err(ser_vm *vm, int line, const char *a, const char *b, const char *c) {
    return fail(vm, line, a, b, b ? (int)slen(b) : 0, c);
}
static int eval(ser_vm *vm, struct node *n, val *out);
static int exec_list(ser_vm *vm, struct node *s);
static int call_fn(ser_vm *vm, int fi, int argc, int line, val *out);
static int call_builtin(ser_vm *vm, int b, int argc, int line, val *out);

static val mk_str_val(ser_vm *vm, const char *s, u32 len) {
    struct sstr *o = new_str(vm, s, len);
    return o ? mk_obj(V_STR, o) : mk_nil();
}
static int to_text(ser_vm *vm, val v, val *out, int line) {
    if (v.t == V_STR) { *out = v; return 0; }
    struct sb b = { 0, 0, 0, vm, 0 };
    sb_val(&b, v, 0, 0);
    if (b.bad) { vm_free(vm, b.p); return rt_err(vm, line, "out of memory", 0, 0); }
    *out = mk_str_val(vm, b.p ? b.p : "", b.n);
    vm_free(vm, b.p);
    if (out->t == V_NIL) return rt_err(vm, line, "out of memory", 0, 0);
    return 0;
}
static int str_cmp(struct sstr *a, struct sstr *b) {
    u32 n = a->len < b->len ? a->len : b->len;
    for (u32 i = 0; i < n; i++) if (a->s[i] != b->s[i]) return (u8)a->s[i] < (u8)b->s[i] ? -1 : 1;
    return a->len < b->len ? -1 : a->len > b->len ? 1 : 0;
}
static int equal(val a, val b) {
    if (a.t != b.t) return 0;
    switch (a.t) {
    case V_NIL: return 1;
    case V_NUM: case V_BOOL: case V_FUNC: return a.n == b.n;
    case V_STR: return str_cmp(a.o, b.o) == 0;
    default: return a.o == b.o;
    }
}

static int binop(ser_vm *vm, int op, val a, val b, val *out, int line) {
    if (op == O_EQ) { *out = mk_bool(equal(a, b)); return 0; }
    if (op == O_NE) { *out = mk_bool(!equal(a, b)); return 0; }
    if (op == O_ADD && (a.t == V_STR || b.t == V_STR)) {
        val sa, sbv;
        if (push(vm, a, line) || push(vm, b, line)) return -1;
        if (to_text(vm, a, &sa, line)) return -1;
        vm->stack[vm->sp - 2] = sa;
        if (to_text(vm, b, &sbv, line)) return -1;
        vm->stack[vm->sp - 1] = sbv;
        struct sstr *x = sa.o, *y = sbv.o;
        struct sstr *r = new_str(vm, 0, x->len + y->len);
        vm->sp -= 2;
        if (!r) return rt_err(vm, line, "out of memory (the text is too long)", 0, 0);
        mcpy(r->s, x->s, x->len); mcpy(r->s + x->len, y->s, y->len); r->s[x->len + y->len] = 0;
        *out = mk_obj(V_STR, r);
        return 0;
    }
    if (op == O_ADD && a.t == V_LIST && b.t == V_LIST) {
        struct slist *x = a.o, *y = b.o;
        if (push(vm, a, line) || push(vm, b, line)) return -1;
        struct slist *r = new_list(vm, x->n + y->n);
        vm->sp -= 2;
        if (!r) return rt_err(vm, line, "out of memory", 0, 0);
        mcpy(r->v, x->v, x->n * (u32)sizeof(val)); mcpy(r->v + x->n, y->v, y->n * (u32)sizeof(val));
        r->n = x->n + y->n;
        *out = mk_obj(V_LIST, r);
        return 0;
    }
    if (a.t == V_STR && b.t == V_STR && (op == O_LT || op == O_GT || op == O_LE || op == O_GE)) {
        int c = str_cmp(a.o, b.o);
        *out = mk_bool(op == O_LT ? c < 0 : op == O_GT ? c > 0 : op == O_LE ? c <= 0 : c >= 0);
        return 0;
    }
    if (op == O_MUL && a.t == V_STR && b.t == V_NUM) {            /* "ab" * 3 */
        struct sstr *x = a.o; int k = (int)b.n; if (k < 0) k = 0;
        if ((double)x->len * k > 16000000.0) return rt_err(vm, line, "that text would be too long", 0, 0);
        if (push(vm, a, line)) return -1;
        struct sstr *r = new_str(vm, 0, x->len * (u32)k);
        vm->sp--;
        if (!r) return rt_err(vm, line, "out of memory", 0, 0);
        for (int i = 0; i < k; i++) mcpy(r->s + i * x->len, x->s, x->len);
        r->s[x->len * (u32)k] = 0;
        *out = mk_obj(V_STR, r);
        return 0;
    }
    static const char *const names[] = { "", "+", "-", "*", "/", "%", "", "", "", "", "", "==", "!=", "<", ">", "<=", ">=" };
    if (a.t != V_NUM || b.t != V_NUM) {
        char m[100]; int n = 0;
        const char *p = "I can't use "; while (*p) m[n++] = *p++;
        p = names[op]; while (*p) m[n++] = *p++;
        p = " on "; while (*p) m[n++] = *p++;
        p = type_name(a.t != V_NUM ? a : b); while (*p) m[n++] = *p++;
        m[n] = 0;
        return rt_err(vm, line, m, 0, 0);
    }
    double x = a.n, y = b.n, r = 0;
    switch (op) {
    case O_ADD: r = x + y; break;
    case O_SUB: r = x - y; break;
    case O_MUL: r = x * y; break;
    case O_DIV: if (y == 0) return rt_err(vm, line, "I can't divide by zero", 0, 0); r = x / y; break;
    case O_MOD: if (y == 0) return rt_err(vm, line, "I can't divide by zero (in %)", 0, 0); r = s_fmod(x, y); break;
    case O_LT: *out = mk_bool(x < y); return 0;
    case O_GT: *out = mk_bool(x > y); return 0;
    case O_LE: *out = mk_bool(x <= y); return 0;
    case O_GE: *out = mk_bool(x >= y); return 0;
    }
    *out = mk_num(r);
    return 0;
}

static int index_of(ser_vm *vm, val idx, u32 n, int line, u32 *out) {
    if (idx.t != V_NUM) return rt_err(vm, line, "a position must be a number, not ", type_name(idx), "");
    double d = s_floor(idx.n);
    if (d < 0) d += n;
    if (d < 0 || d >= n) {
        char m[96], a[24], b[24];
        fmt_num(idx.n, a); fmt_num((double)n, b);
        int k = 0; const char *p = "position "; while (*p) m[k++] = *p++;
        p = a; while (*p) m[k++] = *p++;
        p = " is outside the list or text (it has "; while (*p) m[k++] = *p++;
        p = b; while (*p) m[k++] = *p++;
        m[k] = 0;
        return rt_err(vm, line, m, ")", 0);
    }
    *out = (u32)d;
    return 0;
}

static int eval(ser_vm *vm, struct node *n, val *out) {
    switch (n->k) {
    case N_NUM: *out = mk_num(n->num); return 0;
    case N_STR: *out = mk_obj(V_STR, n->str); return 0;
    case N_TRUE: *out = mk_bool(1); return 0;
    case N_FALSE: *out = mk_bool(0); return 0;
    case N_NIL: *out = mk_nil(); return 0;
    case N_LOCAL: *out = vm->stack[vm->base + n->slot]; return 0;
    case N_GLOBAL: *out = vm->gval[n->slot]; return 0;
    case N_BUILTIN: return rt_err(vm, n->line, "a built-in func needs ( ) to be used", 0, 0);
    case N_LIST: {
        struct slist *l = new_list(vm, (u32)n->slot);
        if (!l) return rt_err(vm, n->line, "out of memory", 0, 0);
        if (push(vm, mk_obj(V_LIST, l), n->line)) return -1;
        for (struct node *e = n->a; e; e = e->next) {
            val v;
            if (eval(vm, e, &v)) return -1;
            l->v[l->n++] = v;
        }
        vm->sp--;
        *out = mk_obj(V_LIST, l);
        return 0; }
    case N_INDEX: {
        val c, i;
        if (eval(vm, n->a, &c) || push(vm, c, n->line) || eval(vm, n->b, &i)) return -1;
        u32 k;
        if (c.t == V_LIST) { vm->sp--; if (index_of(vm, i, ((struct slist *)c.o)->n, n->line, &k)) return -1; *out = ((struct slist *)c.o)->v[k]; return 0; }
        if (c.t == V_STR) {
            if (index_of(vm, i, ((struct sstr *)c.o)->len, n->line, &k)) return -1;
            *out = mk_str_val(vm, ((struct sstr *)c.o)->s + k, 1);     /* c stays on the stack while this is made */
            vm->sp--;
            return 0;
        }
        vm->sp--;
        return rt_err(vm, n->line, "I can't use [ ] on ", type_name(c), " (only on lists and text)"); }
    case N_CALL: {
        int base = vm->sp, argc = 0;
        for (struct node *e = n->b; e; e = e->next) {
            val v;
            if (eval(vm, e, &v) || push(vm, v, n->line)) return -1;
            argc++;
        }
        int r;
        if (n->a->k == N_BUILTIN) r = call_builtin(vm, n->a->slot, argc, n->line, out);
        else {
            val f;
            if (eval(vm, n->a, &f)) return -1;
            if (f.t != V_FUNC) return rt_err(vm, n->line, "this isn't a func, it is ", type_name(f), "");
            r = call_fn(vm, (int)f.n, argc, n->line, out);
        }
        vm->sp = base;
        return r; }
    case N_BIN: {
        val a, b;
        if (eval(vm, n->a, &a) || push(vm, a, n->line) || eval(vm, n->b, &b)) return -1;
        vm->sp--;
        return binop(vm, n->op, a, b, out, n->line); }
    case N_AND: { val a; if (eval(vm, n->a, &a)) return -1; if (!truthy(a)) { *out = mk_bool(0); return 0; } if (eval(vm, n->b, &a)) return -1; *out = mk_bool(truthy(a)); return 0; }
    case N_OR: { val a; if (eval(vm, n->a, &a)) return -1; if (truthy(a)) { *out = a.t == V_BOOL ? a : mk_bool(1); return 0; } if (eval(vm, n->b, &a)) return -1; *out = mk_bool(truthy(a)); return 0; }
    case N_NOT: { val a; if (eval(vm, n->a, &a)) return -1; *out = mk_bool(!truthy(a)); return 0; }
    case N_NEG: {
        val a; if (eval(vm, n->a, &a)) return -1;
        if (a.t != V_NUM) return rt_err(vm, n->line, "I can't make ", type_name(a), " negative");
        *out = mk_num(-a.n); return 0; }
    }
    return rt_err(vm, n->line, "internal error (eval)", 0, 0);
}

static void store(ser_vm *vm, struct node *t, val v) {
    if (t->k == N_LOCAL) vm->stack[vm->base + t->slot] = v;
    else vm->gval[t->slot] = v;
}
static int tick(ser_vm *vm, int line) {
    if (!(++vm->steps & 4095) && vm->h.ms && vm->h.ms(vm->h.ctx) - vm->t0 > TIME_LIMIT)
        return rt_err(vm, line, "this is taking too long (over 4 seconds): is there a loop that never ends?", 0, 0);
    if (vm->steps > STEP_LIMIT) return rt_err(vm, line, "this is taking too long: is there a loop that never ends?", 0, 0);
    if (vm->made > GC_EVERY) gc(vm);
    return 0;
}
static int exec(ser_vm *vm, struct node *s) {
    if (tick(vm, s->line)) return R_ERR;
    switch (s->k) {
    case S_EXPR: { val v; return eval(vm, s->a, &v) ? R_ERR : R_OK; }
    case S_ASSIGN: { val v; if (eval(vm, s->b, &v)) return R_ERR; store(vm, s->a, v); return R_OK; }
    case S_IDXSET: {
        val c, i, v;
        if (eval(vm, s->a, &c) || push(vm, c, s->line) || eval(vm, s->b, &i) || push(vm, i, s->line) || eval(vm, s->c, &v)) return R_ERR;
        vm->sp -= 2;
        if (c.t != V_LIST) return rt_err(vm, s->line, "I can only change items of a list, not of ", type_name(c), ""), R_ERR;
        u32 k;
        if (index_of(vm, i, ((struct slist *)c.o)->n, s->line, &k)) return R_ERR;
        ((struct slist *)c.o)->v[k] = v;
        return R_OK; }
    case S_IF: {
        val c;
        if (eval(vm, s->a, &c)) return R_ERR;
        if (truthy(c)) return exec_list(vm, s->b);
        if (s->decl) return exec(vm, s->c);
        return exec_list(vm, s->c); }
    case S_WHILE:
        for (;;) {
            val c;
            if (eval(vm, s->a, &c)) return R_ERR;
            if (!truthy(c)) return R_OK;
            int r = exec_list(vm, s->b);
            if (r == R_BREAK) return R_OK;
            if (r == R_RET || r == R_ERR) return r;
            if (tick(vm, s->line)) return R_ERR;
        }
    case S_REPEAT: {
        val c;
        if (eval(vm, s->a, &c)) return R_ERR;
        if (c.t != V_NUM) return rt_err(vm, s->line, "repeat needs a number, not ", type_name(c), ""), R_ERR;
        for (double k = 0; k < c.n; k += 1) {
            int r = exec_list(vm, s->b);
            if (r == R_BREAK) return R_OK;
            if (r == R_RET || r == R_ERR) return r;
            if (tick(vm, s->line)) return R_ERR;
        }
        return R_OK; }
    case S_FORTO: {
        val a, b, st = mk_num(1);
        if (eval(vm, s->b, &a) || eval(vm, s->c, &b) || (s->d && eval(vm, s->d, &st))) return R_ERR;
        if (a.t != V_NUM || b.t != V_NUM || st.t != V_NUM) return rt_err(vm, s->line, "for ... to needs numbers", 0, 0), R_ERR;
        if (st.n == 0) return rt_err(vm, s->line, "step can't be 0", 0, 0), R_ERR;
        for (double k = a.n; st.n > 0 ? k <= b.n : k >= b.n; k += st.n) {
            store(vm, s->a, mk_num(k));
            int r = exec_list(vm, (struct node *)s->str);
            if (r == R_BREAK) return R_OK;
            if (r == R_RET || r == R_ERR) return r;
            if (tick(vm, s->line)) return R_ERR;
        }
        return R_OK; }
    case S_FORIN: {
        val c;
        if (eval(vm, s->b, &c) || push(vm, c, s->line)) return R_ERR;
        int res = R_OK;
        if (c.t == V_LIST) {
            for (u32 i = 0; i < ((struct slist *)c.o)->n; i++) {
                store(vm, s->a, ((struct slist *)c.o)->v[i]);
                int r = exec_list(vm, (struct node *)s->str);
                if (r == R_BREAK) break;
                if (r == R_RET || r == R_ERR) { res = r; break; }
                if (tick(vm, s->line)) { res = R_ERR; break; }
            }
        } else if (c.t == V_STR) {
            for (u32 i = 0; i < ((struct sstr *)c.o)->len; i++) {
                val ch = mk_str_val(vm, ((struct sstr *)c.o)->s + i, 1);
                store(vm, s->a, ch);
                int r = exec_list(vm, (struct node *)s->str);
                if (r == R_BREAK) break;
                if (r == R_RET || r == R_ERR) { res = r; break; }
                if (tick(vm, s->line)) { res = R_ERR; break; }
            }
        } else { rt_err(vm, s->line, "for ... in needs a list or text, not ", type_name(c), ""); res = R_ERR; }
        vm->sp--;
        return res; }
    case S_RETURN:
        if (s->a) { if (eval(vm, s->a, &vm->ret)) return R_ERR; } else vm->ret = mk_nil();
        return R_RET;
    case S_BREAK: return R_BREAK;
    case S_CONT: return R_CONT;
    case S_FUNC: return R_OK;
    }
    return R_OK;
}
static int exec_list(ser_vm *vm, struct node *s) {
    for (; s; s = s->next) {
        int r = exec(vm, s);
        if (r != R_OK) return r;
    }
    return R_OK;
}

static int call_fn(ser_vm *vm, int fi, int argc, int line, val *out) {
    struct fn *f = &vm->fns[fi];
    if (argc != f->nparams) {
        char m[100], a[12], b[12]; fmt_num(f->nparams, a); fmt_num(argc, b);
        int k = 0; const char *p = "this func takes "; while (*p) m[k++] = *p++;
        p = a; while (*p) m[k++] = *p++;
        p = f->nparams == 1 ? " input, but got " : " inputs, but got "; while (*p) m[k++] = *p++;
        p = b; while (*p) m[k++] = *p++;
        m[k] = 0;
        return rt_err(vm, line, m, 0, 0);
    }
    if (vm->depth >= DEPTH_MAX) return rt_err(vm, line, "too many funcs inside each other (a func that calls itself forever?)", 0, 0);
    int base = vm->sp - argc;
    if (base + f->nlocals + 1 >= STACK_MAX) return rt_err(vm, line, "the stack is full", 0, 0);
    for (int i = argc; i < f->nlocals; i++) vm->stack[base + i] = mk_nil();
    vm->sp = base + f->nlocals;
    int old = vm->base;
    vm->base = base; vm->depth++;
    vm->ret = mk_nil();
    int r = exec_list(vm, f->body);
    vm->depth--; vm->base = old;
    vm->sp = base;
    if (r == R_ERR) return -1;
    if (r == R_BREAK || r == R_CONT) return rt_err(vm, line, "break or continue outside a loop", 0, 0);
    *out = r == R_RET ? vm->ret : mk_nil();
    vm->ret = mk_nil();
    return 0;
}

/* ------------------------------------------------------------------ */
/* the canvas                                                          */
static void px_set(ser_vm *vm, int x, int y, u32 c) { if (x >= 0 && y >= 0 && x < vm->w && y < vm->hgt) vm->px[y * vm->w + x] = c; }
static void fill_rect(ser_vm *vm, int x, int y, int w, int h, u32 c) {
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > vm->w) w = vm->w - x; if (y + h > vm->hgt) h = vm->hgt - y;
    for (int j = 0; j < h; j++) { u32 *p = vm->px + (y + j) * vm->w + x; for (int i = 0; i < w; i++) p[i] = c; }
}
static void draw_line(ser_vm *vm, int x0, int y0, int x1, int y1, u32 c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int guard = 0; guard < 20000; guard++) {
        px_set(vm, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
static void draw_circle(ser_vm *vm, int cx, int cy, int r, u32 c, int fill) {
    if (r < 0) return;
    if (r > 4000) r = 4000;
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0; while ((dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
        if (fill) fill_rect(vm, cx - dx, cy + dy, 2 * dx + 1, 1, c);
        else {
            int in = 0; while (in < dx && (in + 1) * (in + 1) + dy * dy <= (r - 1) * (r - 1)) in++;
            if (r <= 1) in = -1;
            fill_rect(vm, cx - dx, cy + dy, dx - in, 1, c);
            fill_rect(vm, cx + in + 1, cy + dy, dx - in, 1, c);
        }
    }
}
static void draw_text(ser_vm *vm, int x, int y, const char *s, u32 len, u32 c, int sc) {
    if (!vm->h.font) return;
    int x0 = x;
    for (u32 i = 0; i < len; i++) {
        u8 ch = (u8)s[i];
        if (ch == '\n') { x = x0; y += 16 * sc; continue; }
        const u8 *g = vm->h.font + ch * 16;
        for (int r = 0; r < 16; r++)
            for (int b = 0; b < 8; b++)
                if (g[r] & (0x80 >> b)) { if (sc == 1) px_set(vm, x + b, y + r, c); else fill_rect(vm, x + b * sc, y + r * sc, sc, sc, c); }
        x += 8 * sc;
    }
}
static int set_canvas(ser_vm *vm, int w, int h) {
    if (w < 40) w = 40; if (h < 30) h = 30; if (w > 1600) w = 1600; if (h > 1200) h = 1200;
    u32 *p = vm_alloc(vm, (u32)(w * h) * 4u);
    if (!p) return -1;
    for (int i = 0; i < w * h; i++) p[i] = 0xFFFFFF;
    vm_free(vm, vm->px);
    vm->px = p; vm->w = w; vm->hgt = h; vm->dirty = 1;
    if (vm->h.window) vm->h.window(vm->h.ctx, vm->title, w, h);
    return 0;
}

/* ------------------------------------------------------------------ */
/* built-in funcs                                                      */
static int arg_num(ser_vm *vm, val *a, int i, int line, const char *fname, double *out) {
    if (a[i].t != V_NUM) {
        char m[80]; int k = 0; const char *p = fname; while (*p) m[k++] = *p++;
        p = "() needs a number for input "; while (*p) m[k++] = *p++;
        m[k++] = (char)('1' + i); m[k] = 0;
        return rt_err(vm, line, m, ", not ", type_name(a[i]));
    }
    *out = a[i].n;
    return 0;
}
static int nargs_ok(ser_vm *vm, int argc, int lo, int hi, int line, const char *fname) {
    if (argc >= lo && argc <= hi) return 0;
    char m[100], d[12]; int k = 0; const char *p = fname; while (*p) m[k++] = *p++;
    p = "() takes "; while (*p) m[k++] = *p++;
    fmt_num(lo, d); p = d; while (*p) m[k++] = *p++;
    if (hi != lo) { p = hi > 9 ? " or more" : " to "; while (*p) m[k++] = *p++; if (hi <= 9) { fmt_num(hi, d); p = d; while (*p) m[k++] = *p++; } }
    p = lo == 1 && hi == 1 ? " input" : " inputs"; while (*p) m[k++] = *p++;
    m[k] = 0;
    return rt_err(vm, line, m, 0, 0);
}
static int need_str(ser_vm *vm, val *a, int i, int line, const char *fname) {
    if (a[i].t == V_STR) return 0;
    return rt_err(vm, line, fname, "() needs text, not ", type_name(a[i]));
}
static int need_list(ser_vm *vm, val *a, int i, int line, const char *fname) {
    if (a[i].t == V_LIST) return 0;
    return rt_err(vm, line, fname, "() needs a list, not ", type_name(a[i]));
}
static u32 rnd(ser_vm *vm) { vm->rng ^= vm->rng << 13; vm->rng ^= vm->rng >> 17; vm->rng ^= vm->rng << 5; return vm->rng; }

static int call_builtin(ser_vm *vm, int b, int argc, int line, val *out) {
    val *a = vm->stack + vm->sp - argc;
    const char *nm = builtin_names[b];
    double x[6] = { 0, 0, 0, 0, 0, 0 };
    *out = mk_nil();
    switch (b) {
    case B_PRINT: {
        struct sb s = { 0, 0, 0, vm, 0 };
        for (int i = 0; i < argc; i++) { if (i) sb_add(&s, " ", 1); sb_val(&s, a[i], 0, 0); }
        if (vm->h.print) vm->h.print(vm->h.ctx, s.p ? s.p : "");
        vm_free(vm, s.p);
        return 0; }
    case B_WINDOW: {
        if (nargs_ok(vm, argc, 1, 3, line, nm)) return -1;
        val t; if (to_text(vm, a[0], &t, line)) return -1;
        struct sstr *ts = t.o; u32 n = ts->len < 63 ? ts->len : 63;
        mcpy(vm->title, ts->s, n); vm->title[n] = 0;
        int w = vm->w, h = vm->hgt;
        if (argc >= 2 && arg_num(vm, a, 1, line, nm, &x[1])) return -1;
        if (argc >= 3 && arg_num(vm, a, 2, line, nm, &x[2])) return -1;
        if (argc >= 2) w = (int)x[1];
        if (argc >= 3) h = (int)x[2];
        if (set_canvas(vm, w, h)) return rt_err(vm, line, "out of memory for a window that big", 0, 0);
        return 0; }
    case B_CLEAR:
        if (nargs_ok(vm, argc, 0, 1, line, nm)) return -1;
        if (argc && arg_num(vm, a, 0, line, nm, &x[0])) return -1;
        fill_rect(vm, 0, 0, vm->w, vm->hgt, argc ? (u32)x[0] : 0xFFFFFF); vm->dirty = 1;
        return 0;
    case B_RECT: case B_BOX:
        if (nargs_ok(vm, argc, 5, 5, line, nm)) return -1;
        for (int i = 0; i < 5; i++) if (arg_num(vm, a, i, line, nm, &x[i])) return -1;
        if (b == B_RECT) fill_rect(vm, (int)x[0], (int)x[1], (int)x[2], (int)x[3], (u32)x[4]);
        else {
            int X = (int)x[0], Y = (int)x[1], W = (int)x[2], H = (int)x[3]; u32 c = (u32)x[4];
            fill_rect(vm, X, Y, W, 1, c); fill_rect(vm, X, Y + H - 1, W, 1, c);
            fill_rect(vm, X, Y, 1, H, c); fill_rect(vm, X + W - 1, Y, 1, H, c);
        }
        vm->dirty = 1;
        return 0;
    case B_CIRCLE: case B_RING:
        if (nargs_ok(vm, argc, 4, 4, line, nm)) return -1;
        for (int i = 0; i < 4; i++) if (arg_num(vm, a, i, line, nm, &x[i])) return -1;
        draw_circle(vm, (int)x[0], (int)x[1], (int)x[2], (u32)x[3], b == B_CIRCLE); vm->dirty = 1;
        return 0;
    case B_LINE:
        if (nargs_ok(vm, argc, 5, 5, line, nm)) return -1;
        for (int i = 0; i < 5; i++) if (arg_num(vm, a, i, line, nm, &x[i])) return -1;
        draw_line(vm, (int)x[0], (int)x[1], (int)x[2], (int)x[3], (u32)x[4]); vm->dirty = 1;
        return 0;
    case B_PIXEL:
        if (nargs_ok(vm, argc, 3, 3, line, nm)) return -1;
        for (int i = 0; i < 3; i++) if (arg_num(vm, a, i, line, nm, &x[i])) return -1;
        px_set(vm, (int)x[0], (int)x[1], (u32)x[2]); vm->dirty = 1;
        return 0;
    case B_TEXT: {
        if (nargs_ok(vm, argc, 3, 5, line, nm)) return -1;
        if (arg_num(vm, a, 0, line, nm, &x[0]) || arg_num(vm, a, 1, line, nm, &x[1])) return -1;
        x[3] = 0; x[4] = 1;
        if (argc >= 4 && arg_num(vm, a, 3, line, nm, &x[3])) return -1;
        if (argc >= 5 && arg_num(vm, a, 4, line, nm, &x[4])) return -1;
        val t; if (to_text(vm, a[2], &t, line)) return -1;
        int sc = (int)x[4]; if (sc < 1) sc = 1; if (sc > 16) sc = 16;
        draw_text(vm, (int)x[0], (int)x[1], ((struct sstr *)t.o)->s, ((struct sstr *)t.o)->len, (u32)x[3], sc); vm->dirty = 1;
        return 0; }
    case B_TEXTWIDTH: {
        if (nargs_ok(vm, argc, 1, 2, line, nm)) return -1;
        x[1] = 1; if (argc == 2 && arg_num(vm, a, 1, line, nm, &x[1])) return -1;
        val t; if (to_text(vm, a[0], &t, line)) return -1;
        *out = mk_num((double)((struct sstr *)t.o)->len * 8 * (x[1] < 1 ? 1 : (int)x[1]));
        return 0; }
    case B_RGB:
        if (nargs_ok(vm, argc, 3, 3, line, nm)) return -1;
        for (int i = 0; i < 3; i++) { if (arg_num(vm, a, i, line, nm, &x[i])) return -1; if (x[i] < 0) x[i] = 0; if (x[i] > 255) x[i] = 255; }
        *out = mk_num((double)(((u32)x[0] << 16) | ((u32)x[1] << 8) | (u32)x[2]));
        return 0;
    case B_BEEP:
        if (nargs_ok(vm, argc, 1, 2, line, nm)) return -1;
        x[1] = 150;
        if (arg_num(vm, a, 0, line, nm, &x[0]) || (argc == 2 && arg_num(vm, a, 1, line, nm, &x[1]))) return -1;
        if (vm->h.beep && x[0] >= 20 && x[0] <= 20000 && x[1] > 0) vm->h.beep(vm->h.ctx, (int)x[0], x[1] > 5000 ? 5000 : (int)x[1]);
        return 0;
    case B_RANDOM: {
        if (nargs_ok(vm, argc, 0, 2, line, nm)) return -1;
        if (argc == 0) { *out = mk_num((double)(rnd(vm) >> 8) / 16777216.0); return 0; }
        if (arg_num(vm, a, 0, line, nm, &x[0])) return -1;
        if (argc == 1) { x[1] = x[0]; x[0] = 1; } else if (arg_num(vm, a, 1, line, nm, &x[1])) return -1;
        double lo = s_floor(x[0]), hi = s_floor(x[1]);
        if (hi < lo) { double t = lo; lo = hi; hi = t; }
        double span = hi - lo + 1;
        *out = mk_num(lo + s_floor((double)rnd(vm) / 4294967296.0 * span));
        return 0; }
    case B_LEN:
        if (nargs_ok(vm, argc, 1, 1, line, nm)) return -1;
        if (a[0].t == V_STR) *out = mk_num(((struct sstr *)a[0].o)->len);
        else if (a[0].t == V_LIST) *out = mk_num(((struct slist *)a[0].o)->n);
        else return rt_err(vm, line, "len() needs text or a list, not ", type_name(a[0]), "");
        return 0;
    case B_STR:
        if (nargs_ok(vm, argc, 1, 1, line, nm)) return -1;
        return to_text(vm, a[0], out, line);
    case B_NUM: {
        if (nargs_ok(vm, argc, 1, 1, line, nm)) return -1;
        if (a[0].t == V_NUM) { *out = a[0]; return 0; }
        if (a[0].t != V_STR) return 0;
        const char *s = ((struct sstr *)a[0].o)->s;
        while (*s == ' ') s++;
        int neg = 0; if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
        if (!is_digit(*s) && !(*s == '.' && is_digit(s[1]))) return 0;          /* not a number: nil */
        double v = 0; while (is_digit(*s)) v = v * 10 + (*s++ - '0');
        if (*s == '.') { s++; double f = 0.1; while (is_digit(*s)) { v += (*s++ - '0') * f; f /= 10; } }
        while (*s == ' ') s++;
        if (*s) return 0;
        *out = mk_num(neg ? -v : v);
        return 0; }
    case B_INT: case B_ROUND: case B_ABS: case B_SQRT: case B_SIN: case B_COS:
        if (nargs_ok(vm, argc, 1, 1, line, nm) || arg_num(vm, a, 0, line, nm, &x[0])) return -1;
        if (b == B_INT) { double f = s_floor(s_fabs(x[0])); *out = mk_num(x[0] < 0 ? -f : f); }
        else if (b == B_ROUND) *out = mk_num(s_floor(x[0] + 0.5));
        else if (b == B_ABS) *out = mk_num(s_fabs(x[0]));
        else if (b == B_SQRT) { if (x[0] < 0) return rt_err(vm, line, "sqrt() of a negative number", 0, 0); *out = mk_num(s_sqrt(x[0])); }
        else if (b == B_SIN) *out = mk_num(s_sin_deg(x[0]));
        else *out = mk_num(s_sin_deg(x[0] + 90));
        return 0;
    case B_MIN: case B_MAX: {
        if (argc == 1 && a[0].t == V_LIST) {
            struct slist *l = a[0].o;
            if (!l->n) return 0;
            val best = l->v[0];
            for (u32 i = 1; i < l->n; i++) {
                if (l->v[i].t != V_NUM || best.t != V_NUM) return rt_err(vm, line, nm, "() needs a list of numbers", 0);
                if (b == B_MIN ? l->v[i].n < best.n : l->v[i].n > best.n) best = l->v[i];
            }
            *out = best;
            return 0;
        }
        if (nargs_ok(vm, argc, 2, 99, line, nm)) return -1;
        double best = 0;
        for (int i = 0; i < argc; i++) { double v; if (arg_num(vm, a, i, line, nm, &v)) return -1; if (!i || (b == B_MIN ? v < best : v > best)) best = v; }
        *out = mk_num(best);
        return 0; }
    case B_PUSH: case B_INSERT: {
        if (nargs_ok(vm, argc, b == B_PUSH ? 2 : 3, b == B_PUSH ? 2 : 3, line, nm) || need_list(vm, a, 0, line, nm)) return -1;
        struct slist *l = a[0].o;
        u32 at = l->n;
        if (b == B_INSERT) {
            if (a[1].t != V_NUM) return rt_err(vm, line, "insert() needs a position number", 0, 0);
            double d = s_floor(a[1].n); if (d < 0) d = 0; if (d > l->n) d = l->n;
            at = (u32)d;
        }
        if (!list_grow(vm, l, l->n + 1)) return rt_err(vm, line, "out of memory", 0, 0);
        for (u32 i = l->n; i > at; i--) l->v[i] = l->v[i - 1];
        l->v[at] = a[b == B_PUSH ? 1 : 2]; l->n++;
        return 0; }
    case B_POP: case B_REMOVE: {
        if (nargs_ok(vm, argc, 1, b == B_POP ? 1 : 2, line, nm) || need_list(vm, a, 0, line, nm)) return -1;
        struct slist *l = a[0].o;
        if (!l->n) { if (b == B_POP) return 0; return rt_err(vm, line, "remove() on an empty list", 0, 0); }
        u32 at = l->n - 1;
        if (b == B_REMOVE && argc == 2 && index_of(vm, a[1], l->n, line, &at)) return -1;
        *out = l->v[at];
        for (u32 i = at; i + 1 < l->n; i++) l->v[i] = l->v[i + 1];
        l->n--;
        return 0; }
    case B_CONTAINS: case B_FIND: {
        if (nargs_ok(vm, argc, 2, 2, line, nm)) return -1;
        int found = -1;
        if (a[0].t == V_LIST) { struct slist *l = a[0].o; for (u32 i = 0; i < l->n; i++) if (equal(l->v[i], a[1])) { found = (int)i; break; } }
        else if (a[0].t == V_STR) {
            if (need_str(vm, a, 1, line, nm)) return -1;
            struct sstr *h = a[0].o, *nd = a[1].o;
            for (u32 i = 0; i + nd->len <= h->len; i++) { u32 k = 0; while (k < nd->len && h->s[i + k] == nd->s[k]) k++; if (k == nd->len) { found = (int)i; break; } }
        } else return rt_err(vm, line, nm, "() needs a list or text first", 0);
        *out = b == B_FIND ? mk_num(found) : mk_bool(found >= 0);
        return 0; }
    case B_JOIN: {
        if (nargs_ok(vm, argc, 1, 2, line, nm) || need_list(vm, a, 0, line, nm)) return -1;
        val sep = mk_nil();
        if (argc == 2) { if (need_str(vm, a, 1, line, nm)) return -1; sep = a[1]; }
        struct sb s = { 0, 0, 0, vm, 0 };
        struct slist *l = a[0].o;
        for (u32 i = 0; i < l->n; i++) {
            if (i && sep.t == V_STR) sb_add(&s, ((struct sstr *)sep.o)->s, ((struct sstr *)sep.o)->len);
            sb_val(&s, l->v[i], 0, 0);
        }
        *out = mk_str_val(vm, s.p ? s.p : "", s.n);
        vm_free(vm, s.p);
        return 0; }
    case B_SPLIT: {
        if (nargs_ok(vm, argc, 1, 2, line, nm) || need_str(vm, a, 0, line, nm)) return -1;
        if (argc == 2 && need_str(vm, a, 1, line, nm)) return -1;
        struct sstr *s = a[0].o, *sep = argc == 2 ? a[1].o : 0;
        struct slist *l = new_list(vm, 8);
        if (!l || push(vm, mk_obj(V_LIST, l), line)) return rt_err(vm, line, "out of memory", 0, 0);
        u32 start = 0, i = 0;
        while (i <= s->len) {
            int at_sep = 0; u32 skip = 1;
            if (i == s->len) at_sep = 1;
            else if (sep && sep->len) { u32 k = 0; while (k < sep->len && i + k < s->len && s->s[i + k] == sep->s[k]) k++; if (k == sep->len) { at_sep = 1; skip = sep->len; } }
            else if (!sep && (s->s[i] == ' ' || s->s[i] == '\n')) at_sep = 1;
            if (at_sep) {
                if (sep || i > start) {
                    if (!list_grow(vm, l, l->n + 1)) return rt_err(vm, line, "out of memory", 0, 0);
                    val piece = mk_str_val(vm, s->s + start, i - start);
                    l->v[l->n++] = piece;
                }
                i += skip; start = i;
                if (i > s->len) break;
            } else i++;
        }
        vm->sp--;
        *out = mk_obj(V_LIST, l);
        return 0; }
    case B_UPPER: case B_LOWER: {
        if (nargs_ok(vm, argc, 1, 1, line, nm) || need_str(vm, a, 0, line, nm)) return -1;
        struct sstr *s = a[0].o;
        val r = mk_str_val(vm, s->s, s->len);
        if (r.t != V_STR) return rt_err(vm, line, "out of memory", 0, 0);
        char *p = ((struct sstr *)r.o)->s;
        for (u32 i = 0; i < s->len; i++) {
            if (b == B_UPPER && p[i] >= 'a' && p[i] <= 'z') p[i] -= 32;
            if (b == B_LOWER && p[i] >= 'A' && p[i] <= 'Z') p[i] += 32;
        }
        *out = r;
        return 0; }
    case B_SLICE: {
        if (nargs_ok(vm, argc, 2, 3, line, nm) || arg_num(vm, a, 1, line, nm, &x[1])) return -1;
        u32 n = a[0].t == V_STR ? ((struct sstr *)a[0].o)->len : a[0].t == V_LIST ? ((struct slist *)a[0].o)->n : 0;
        if (a[0].t != V_STR && a[0].t != V_LIST) return rt_err(vm, line, "slice() needs text or a list", 0, 0);
        x[2] = n; if (argc == 3 && arg_num(vm, a, 2, line, nm, &x[2])) return -1;
        double s0 = s_floor(x[1]), e0 = s_floor(x[2]);
        if (s0 < 0) s0 += n; if (e0 < 0) e0 += n;
        if (s0 < 0) s0 = 0; if (e0 > n) e0 = n; if (e0 < s0) e0 = s0;
        u32 st = (u32)s0, en = (u32)e0;
        if (a[0].t == V_STR) { *out = mk_str_val(vm, ((struct sstr *)a[0].o)->s + st, en - st); return 0; }
        struct slist *l = new_list(vm, en - st);
        if (!l) return rt_err(vm, line, "out of memory", 0, 0);
        mcpy(l->v, ((struct slist *)a[0].o)->v + st, (en - st) * (u32)sizeof(val)); l->n = en - st;
        *out = mk_obj(V_LIST, l);
        return 0; }
    case B_LIST: {
        if (nargs_ok(vm, argc, 0, 2, line, nm)) return -1;
        if (argc >= 1 && arg_num(vm, a, 0, line, nm, &x[0])) return -1;
        if (x[0] < 0 || x[0] > 4000000) return rt_err(vm, line, "list() size must be 0 to 4000000", 0, 0);
        u32 n = (u32)x[0];
        struct slist *l = new_list(vm, n);
        if (!l) return rt_err(vm, line, "out of memory", 0, 0);
        for (u32 i = 0; i < n; i++) l->v[i] = argc == 2 ? a[1] : mk_num(0);
        l->n = n;
        *out = mk_obj(V_LIST, l);
        return 0; }
    case B_TIME: *out = mk_num(vm->h.ms ? vm->h.ms(vm->h.ctx) : 0); return 0;
    case B_HOUR: case B_MINUTE: case B_SECOND: case B_DAY: case B_MONTH: case B_YEAR: {
        int t[6] = { 2026, 1, 1, 0, 0, 0 };
        if (vm->h.clock) vm->h.clock(vm->h.ctx, &t[0], &t[1], &t[2], &t[3], &t[4], &t[5]);
        static const int which[] = { 3, 4, 5, 2, 1, 0 };
        *out = mk_num(t[which[b - B_HOUR]]);
        return 0; }
    case B_MOUSEX: *out = mk_num(vm->mx); return 0;
    case B_MOUSEY: *out = mk_num(vm->my); return 0;
    case B_MOUSEDOWN: *out = mk_bool(vm->mdown); return 0;
    case B_SAVE: {
        if (nargs_ok(vm, argc, 2, 2, line, nm) || need_str(vm, a, 0, line, nm)) return -1;
        val t; if (to_text(vm, a[1], &t, line)) return -1;
        int ok = vm->h.save && vm->h.save(vm->h.ctx, ((struct sstr *)a[0].o)->s, ((struct sstr *)t.o)->s, ((struct sstr *)t.o)->len);
        *out = mk_bool(ok);
        return 0; }
    case B_LOAD: {
        if (nargs_ok(vm, argc, 1, 1, line, nm) || need_str(vm, a, 0, line, nm)) return -1;
        unsigned len = 0;
        char *d = vm->h.load ? vm->h.load(vm->h.ctx, ((struct sstr *)a[0].o)->s, &len) : 0;
        if (!d) return 0;
        *out = mk_str_val(vm, d, len);
        vm_free(vm, d);
        return 0; }
    case B_WIDTH: *out = mk_num(vm->w); return 0;
    case B_HEIGHT: *out = mk_num(vm->hgt); return 0;
    case B_QUIT: vm->quit = 1; if (vm->h.quit) vm->h.quit(vm->h.ctx); return 0;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the outside                                                         */
ser_vm *ser_new(const struct ser_host *host) {
    ser_vm *vm = host->alloc(host->ctx, sizeof *vm);
    if (!vm) return 0;
    vm->h = *host;
    vm->rng = 0x9E3779B9u ^ (host->ms ? host->ms(host->ctx) * 2654435761u : 1);
    if (!vm->rng) vm->rng = 1;
    vm->ev_start = vm->ev_tick = vm->ev_draw = vm->ev_click = vm->ev_release = vm->ev_move = vm->ev_key = -1;
    mcpy(vm->title, "Serenity app", 13);
    vm->w = 400; vm->hgt = 300;
    return vm;
}
void ser_free(ser_vm *vm) {
    if (!vm) return;
    struct gch *o = vm->heap;
    while (o) { struct gch *n = o->next; if (o->type == V_LIST) vm_free(vm, ((struct slist *)o)->v); vm_free(vm, o); o = n; }
    for (int i = 0; i < vm->nblocks; i++) vm_free(vm, vm->blocks[i]);
    vm_free(vm, vm->blocks); vm_free(vm, vm->toks); vm_free(vm, vm->fns);
    vm_free(vm, vm->gname); vm_free(vm, vm->glen); vm_free(vm, vm->gval);
    vm_free(vm, vm->px);
    vm->h.free(vm->h.ctx, vm);
}
const char *ser_error(ser_vm *vm) { return vm->err; }
int ser_error_line(ser_vm *vm) { return vm->err_line; }
unsigned *ser_pixels(ser_vm *vm) { return vm->px; }
int ser_width(ser_vm *vm) { return vm->w; }
int ser_height(ser_vm *vm) { return vm->hgt; }
const char *ser_title(ser_vm *vm) { return vm->title; }
int ser_dirty(ser_vm *vm) { int d = vm->dirty; vm->dirty = 0; return d; }
int ser_quit_asked(ser_vm *vm) { return vm->quit; }
void ser_mouse(ser_vm *vm, int x, int y, int down) { vm->mx = x; vm->my = y; vm->mdown = down; }

int ser_word_kind(const char *w, int len) {
    for (int k = 1; k < (int)(sizeof keywords / sizeof keywords[0]); k++) if (neq(w, len, keywords[k])) return 1;
    if (builtin_find(w, len) >= 0) return 2;
    for (int i = 0; i < NCOLOURS; i++) if (neq(w, len, colours[i].name)) return 2;
    return 0;
}

static int find_event(ser_vm *vm, const char *name) {
    for (int i = 0; i < vm->nfn; i++)
        if (vm->fns[i].nlen > 3 && vm->fns[i].name[2] == ':' && vm->fns[i].name[0] == 'o' && neq(vm->fns[i].name + 3, vm->fns[i].nlen - 3, name)) return i;
    return -1;
}
int ser_load(ser_vm *vm, const char *src) {
    vm->src = src;
    vm->err[0] = 0; vm->err_line = 0;
    for (int i = 0; i < NCOLOURS; i++) {
        int g = global_add(vm, colours[i].name, (int)slen(colours[i].name));
        if (g < 0) return fail(vm, 0, "out of memory", 0, 0, 0);
        vm->gval[g] = mk_num(colours[i].rgb);
    }
    if (lex(vm)) return -1;
    vm->pos = 0;
    vm->top = stmts(vm, 1);
    if (vm->err[0]) return -1;
    if (collect(vm, vm->top) < 0) return -1;
    if (resolve_list(vm, vm->top) < 0) return -1;
    static const char *const evn[] = { "start", "tick", "draw", "click", "release", "move", "key" };
    int *evs[] = { &vm->ev_start, &vm->ev_tick, &vm->ev_draw, &vm->ev_click, &vm->ev_release, &vm->ev_move, &vm->ev_key };
    static const int want[] = { 0, 0, 0, 2, 2, 2, 1 };
    for (int i = 0; i < 7; i++) {
        *evs[i] = find_event(vm, evn[i]);
        if (*evs[i] >= 0 && vm->fns[*evs[i]].nparams != want[i]) {
            static const char *const how[] = { "on start", "on tick", "on draw", "on click(x, y)", "on release(x, y)", "on move(x, y)", "on key(k)" };
            return fail(vm, vm->fns[*evs[i]].line, "write this event as: ", how[i], (int)slen(how[i]), "");
        }
    }
    for (int i = 0; i < vm->nfn; i++)
        if (vm->fns[i].name[2] == ':' && vm->fns[i].name[0] == 'o') {
            int known = 0; for (int k = 0; k < 7; k++) if (*evs[k] == i) known = 1;
            if (!known) return fail(vm, vm->fns[i].line, "there is no event called '", vm->fns[i].name + 3, vm->fns[i].nlen - 3, "' (try start, tick, draw, click, release, move or key)");
        }
    if (set_canvas(vm, vm->w, vm->hgt)) return fail(vm, 0, "out of memory", 0, 0, 0);
    vm->steps = 0; vm->t0 = vm->h.ms ? vm->h.ms(vm->h.ctx) : 0;
    vm->sp = vm->base = vm->depth = 0;
    int r = exec_list(vm, vm->top);
    vm->sp = 0;
    if (r == R_ERR) return -1;
    if (r == R_BREAK || r == R_CONT) return fail(vm, 0, "break or continue outside a loop", 0, 0, 0);
    gc(vm);
    return 0;
}

static int run_event(ser_vm *vm, int fi, int argc) {
    if (vm->err[0]) return -1;
    if (fi < 0) { vm->sp = 0; return 0; }
    vm->steps = 0; vm->t0 = vm->h.ms ? vm->h.ms(vm->h.ctx) : 0;
    vm->base = 0; vm->depth = 0;
    val out;
    int r = call_fn(vm, fi, argc, vm->fns[fi].line, &out);
    vm->sp = 0;
    if (vm->made > GC_EVERY / 8) gc(vm);
    return r;
}
int ser_has(ser_vm *vm, const char *event) { return find_event(vm, event) >= 0; }
int ser_event(ser_vm *vm, const char *event) {
    int fi = seq(event, "tick") ? vm->ev_tick : seq(event, "draw") ? vm->ev_draw : seq(event, "start") ? vm->ev_start : -1;
    return run_event(vm, fi, 0);
}
int ser_event_xy(ser_vm *vm, const char *event, int x, int y) {
    int fi = seq(event, "click") ? vm->ev_click : seq(event, "release") ? vm->ev_release : seq(event, "move") ? vm->ev_move : -1;
    vm->mx = x; vm->my = y;
    if (fi < 0) return vm->err[0] ? -1 : 0;
    vm->sp = 0;
    vm->stack[vm->sp++] = mk_num(x);
    vm->stack[vm->sp++] = mk_num(y);
    return run_event(vm, fi, 2);
}
int ser_event_key(ser_vm *vm, const char *key) {
    if (vm->ev_key < 0) return vm->err[0] ? -1 : 0;
    vm->sp = 0;
    val k = mk_str_val(vm, key, slen(key));
    vm->stack[vm->sp++] = k;
    return run_event(vm, vm->ev_key, 1);
}
