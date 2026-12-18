/* Serenity Studio for Windows.

   Write Serenity apps on Windows. Run starts a modified openHorizon in its
   own window (openHorizon's desktop and Serenity, see ohhost.c) with your
   app open, the same way it runs on openHorizon itself. Export app makes a
   .hzapp that HorizonOS 2.0 opens like any other app. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include "serenity.h"
#include "hzapp.h"
#include "examples.h"

/* ---- from ohhost.c / gui.c (openHorizon, hosted) ---- */
void oh_init(void *heap, unsigned bytes, const unsigned char *font);
void oh_run(unsigned *pixels, int w, int h, const unsigned char *font, const char *name, const char *src, unsigned len);
void oh_vkey(int vk, int ch, int ctrl, int shift, int alt);
void ohg_mouse(int x, int y);
void ohg_button(_Bool down);
void ohg_wheel(int n);
_Bool ohg_turn(void);
_Bool ohg_leave(void);
void ohg_stop(void);
void *kzalloc(unsigned n);
void *kmalloc(unsigned n);
void kfree(void *p);
int snprintf(char *b, unsigned n, const char *f, ...);

#define APP_NAME   "Serenity Studio"
#define RUN_W      800
#define RUN_H      600
#define HEAD_H     52
#define OUT_H      150
#define STATUS_H   24
#define ID_EDIT    100
#define ID_OUT     101

enum { CMD_NEW = 1, CMD_OPEN, CMD_SAVE, CMD_SAVEAS, CMD_EXPORT, CMD_EXIT, CMD_RUN, CMD_STOP, CMD_GUIDE, CMD_ABOUT,
       CMD_EX0 = 50 };

static HINSTANCE inst;
static HWND hmain, hedit, hout, hrun;
static HFONT f_code, f_ui, f_head;
static HBRUSH br_head, br_out;
static char cur_path[MAX_PATH];
static int modified, loading;
static unsigned char font8x16[4096];
static int err_line;

static const COLORREF HEAD_BG = RGB(16, 92, 84), HEAD_FG = RGB(255, 255, 255), ACCENT = RGB(244, 190, 120);

/* ---------------------------------------------------------------- small helpers */
static unsigned slen(const char *s) { unsigned n = 0; while (s[n]) n++; return n; }
static void scpy(char *d, const char *s, unsigned n) { unsigned i = 0; if (!n) return; for (; s[i] && i < n - 1; i++) d[i] = s[i]; d[i] = 0; }
static const char *base_name(const char *p) { const char *b = p; for (; *p; p++) if (*p == '\\' || *p == '/') b = p + 1; return b; }

/* text for the EDIT controls wants \r\n */
static char *to_crlf(const char *s, unsigned n) {
    unsigned extra = 0;
    for (unsigned i = 0; i < n; i++) if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) extra++;
    char *o = kmalloc(n + extra + 1), *p = o;
    if (!o) return NULL;
    for (unsigned i = 0; i < n; i++) { if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) *p++ = '\r'; *p++ = s[i]; }
    *p = 0;
    return o;
}
/* and Serenity wants plain \n: the editor's text, newlines tidied */
static char *editor_text(unsigned *len) {
    int n = GetWindowTextLengthA(hedit);
    char *t = kmalloc(n + 2);
    if (!t) return NULL;
    GetWindowTextA(hedit, t, n + 1);
    char *w = t;
    for (char *r = t; *r; r++) if (*r != '\r') *w++ = *r;
    *w = 0;
    *len = (unsigned)(w - t);
    return t;
}

static void out_add(const char *line) {
    if (!hout) return;
    int n = GetWindowTextLengthA(hout);
    if (n > 60000) { SetWindowTextA(hout, ""); n = 0; }
    SendMessageA(hout, EM_SETSEL, n, n);
    char *c = to_crlf(line, slen(line));
    if (!c) return;
    SendMessageA(hout, EM_REPLACESEL, FALSE, (LPARAM)c);
    SendMessageA(hout, EM_REPLACESEL, FALSE, (LPARAM)"\r\n");
    kfree(c);
}

static void set_title(void) {
    char t[MAX_PATH + 64];
    snprintf(t, sizeof t, "%s%s - %s", cur_path[0] ? base_name(cur_path) : "Untitled.ser", modified ? " *" : "", APP_NAME);
    SetWindowTextA(hmain, t);
}

static void jump_to_line(int line) {
    if (line < 1) return;
    int start = (int)SendMessageA(hedit, EM_LINEINDEX, line - 1, 0);
    if (start < 0) return;
    int len = (int)SendMessageA(hedit, EM_LINELENGTH, start, 0);
    SendMessageA(hedit, EM_SETSEL, start, start + len);
    SendMessageA(hedit, EM_SCROLLCARET, 0, 0);
    SetFocus(hedit);
    if (hmain) { RECT cr; GetClientRect(hmain, &cr); cr.top = cr.bottom - STATUS_H; InvalidateRect(hmain, &cr, FALSE); }
}

/* "line 4: ..." at the start of an error, or 0 */
static int line_of(const char *e) {
    while (*e && *e != 'l') e++;
    if (e[0] != 'l' || e[1] != 'i' || e[2] != 'n' || e[3] != 'e' || e[4] != ' ') return 0;
    int n = 0;
    for (e += 5; *e >= '0' && *e <= '9'; e++) n = n * 10 + (*e - '0');
    return n;
}

/* ---------------------------------------------------------------- the font, from Windows */
/* openHorizon draws with an 8x16 bitmap font (on a real PC it comes from the
   BIOS). Here it is drawn once from Windows' own Consolas into a table. */
static void make_font(void) {
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), 8, -16, 1, 32, BI_RGB } };
    unsigned *px;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    HFONT f = CreateFontA(-13, 7, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          NONANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");
    HGDIOBJ ob = SelectObject(dc, bm), of = SelectObject(dc, f);
    SetBkColor(dc, RGB(0, 0, 0)); SetTextColor(dc, RGB(255, 255, 255));
    for (int ch = 0; ch < 256; ch++) {
        WCHAR w = (WCHAR)ch;
        if (ch == 0x18) w = 0x2191;                         /* the arrows openHorizon uses */
        else if (ch == 0x19) w = 0x2193;
        else if (ch < 32 || ch == 127) continue;
        else if (ch >= 128) { char a = (char)ch; MultiByteToWideChar(437, 0, &a, 1, &w, 1); }
        RECT r = { 0, 0, 8, 16 };
        ExtTextOutW(dc, 0, 1, ETO_OPAQUE, &r, &w, 1, NULL);
        GdiFlush();
        for (int y = 0; y < 16; y++) {
            unsigned char bits = 0;
            for (int x = 0; x < 8; x++) if ((px[y * 8 + x] & 0xFF) > 0x60) bits |= (unsigned char)(0x80 >> x);
            font8x16[ch * 16 + y] = bits;
        }
    }
    SelectObject(dc, of); SelectObject(dc, ob);
    DeleteObject(f); DeleteObject(bm); DeleteDC(dc);
}

/* ---------------------------------------------------------------- for ohhost.c */
unsigned host_ms(void) { return GetTickCount(); }
void host_clock(int *y, int *mo, int *d, int *h, int *mi, int *s, int *wd) {
    SYSTEMTIME t; GetLocalTime(&t);
    *y = t.wYear; *mo = t.wMonth; *d = t.wDay; *h = t.wHour; *mi = t.wMinute; *s = t.wSecond; *wd = t.wDayOfWeek;
}
static char print_buf[512]; static int print_len;
void host_print(const char *text) {                         /* serial_puts: lines may come in pieces */
    for (; *text; text++) {
        if (*text == '\n' || print_len == (int)sizeof print_buf - 1) {
            print_buf[print_len] = 0; print_len = 0;
            const char *msg = print_buf;
            if (!memcmp(msg, "serenity: ", 10)) {            /* an error in the running app */
                msg += 10;
                char m[600]; snprintf(m, sizeof m, "Error: %s", msg); out_add(m);
                err_line = line_of(msg);
                if (err_line) jump_to_line(err_line);
            } else out_add(msg);
            continue;
        }
        print_buf[print_len++] = *text;
    }
}
void host_beep(int hz, int ms) { Beep((DWORD)hz, (DWORD)ms); }

/* ---------------------------------------------------------------- the openHorizon window */
static HDC run_dc; static HBITMAP run_bm; static unsigned *run_px;

static LRESULT CALLBACK run_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE: {
        HDC wdc = GetDC(w);
        run_dc = CreateCompatibleDC(wdc);
        ReleaseDC(w, wdc);
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), RUN_W, -RUN_H, 1, 32, BI_RGB } };
        run_bm = CreateDIBSection(run_dc, &bi, DIB_RGB_COLORS, (void **)&run_px, NULL, 0);
        SelectObject(run_dc, run_bm);
        SetTimer(w, 1, 10, NULL);
        return 0;
    }
    case WM_TIMER:
        if (ohg_turn()) InvalidateRect(w, NULL, FALSE);
        if (ohg_leave()) DestroyWindow(w);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps);
        BitBlt(dc, 0, 0, RUN_W, RUN_H, run_dc, 0, 0, SRCCOPY);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: ohg_mouse((short)LOWORD(lp), (short)HIWORD(lp)); return 0;
    case WM_LBUTTONDOWN: SetCapture(w); ohg_mouse((short)LOWORD(lp), (short)HIWORD(lp)); ohg_button(1); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); ohg_mouse((short)LOWORD(lp), (short)HIWORD(lp)); ohg_button(0); return 0;
    case WM_MOUSEWHEEL: ohg_wheel(-(short)HIWORD(wp) / 120); return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        int ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
        if (wp == VK_F4 && alt) break;                       /* Alt+F4 closes the window */
        if (wp == VK_F5) { SendMessageA(hmain, WM_COMMAND, CMD_RUN, 0); return 0; }
        oh_vkey((int)wp, 0, ctrl, shift, alt);
        return 0;
    }
    case WM_CHAR:
        if (wp >= 32) oh_vkey(0, (int)wp, 0, 0, 0);
        return 0;
    case WM_DESTROY:
        KillTimer(w, 1);
        ohg_stop();
        DeleteDC(run_dc); DeleteObject(run_bm); run_dc = NULL;
        hrun = NULL;
        out_add("(the app was closed)");
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

/* ---------------------------------------------------------------- run, check, export */
static void *ck_alloc(void *c, unsigned n) { (void)c; return kzalloc(n); }
static void ck_free(void *c, void *p) { (void)c; kfree(p); }
static unsigned ck_ms(void *c) { (void)c; return GetTickCount(); }

/* compile it without running it: 0 if fine */
static int check(const char *src) {
    struct ser_host h = { NULL, ck_alloc, ck_free, NULL, NULL, NULL, ck_ms, NULL, NULL, NULL, NULL, font8x16 };
    ser_vm *vm = ser_new(&h);
    if (!vm) { out_add("Out of memory."); return -1; }
    int r = ser_load(vm, src);
    if (r) {
        char m[600]; snprintf(m, sizeof m, "Error: %s", ser_error(vm)); out_add(m);
        err_line = ser_error_line(vm);
        jump_to_line(err_line);
    }
    ser_free(vm);
    return r;
}

static void stop_app(void) { if (hrun) DestroyWindow(hrun); }

static void run_app(void) {
    unsigned len;
    char *src = editor_text(&len);
    if (!src) return;
    stop_app();
    err_line = 0;
    out_add("--- running in openHorizon ---");
    if (check(src)) { kfree(src); return; }
    char name[MAX_PATH];
    scpy(name, cur_path[0] ? base_name(cur_path) : "app.ser", sizeof name);
    RECT r = { 0, 0, RUN_W, RUN_H };
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, st, FALSE);
    char title[MAX_PATH + 32]; snprintf(title, sizeof title, "openHorizon - %s", name);
    RECT mr; GetWindowRect(hmain, &mr);
    hrun = CreateWindowA("OHRunner", title, st | WS_VISIBLE, mr.left + 60, mr.top + 40, r.right - r.left, r.bottom - r.top,
                         NULL, NULL, inst, NULL);
    oh_run(run_px, RUN_W, RUN_H, font8x16, name, src, len);
    kfree(src);
    InvalidateRect(hrun, NULL, FALSE);
}

/* the HorizonOS Serenity runtime, with the program put in its slots */
extern const unsigned char g_ser_runtime[], g_ser_runtime_end[];
#define SLOT_MARK "@@SERENITY-SCRIPT-SLOT@@"
#define SLOT_SIZE 65536
static unsigned crc32_of(const unsigned char *p, unsigned n) {
    unsigned c = 0xFFFFFFFF;
    for (unsigned i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320 & -(c & 1)); }
    return ~c;
}
static int ask_name(char *name, int size);
static int write_hzapp(const char *src, unsigned len, const char *name, const char *path);
static void export_app(void) {
    unsigned len;
    char *src = editor_text(&len);
    if (!src) return;
    if (check(src)) { out_add("Fix the error first, then export."); kfree(src); return; }
    char name[32] = "MyApp";
    if (cur_path[0]) { scpy(name, base_name(cur_path), sizeof name); for (char *d = name; *d; d++) if (*d == '.') { *d = 0; break; } }
    if (!ask_name(name, sizeof name)) { kfree(src); return; }
    char path[MAX_PATH]; snprintf(path, sizeof path, "%s.hzapp", name);
    OPENFILENAMEA of = { sizeof of };
    of.hwndOwner = hmain; of.lpstrFilter = "HorizonOS apps (*.hzapp)\0*.hzapp\0"; of.lpstrFile = path; of.nMaxFile = sizeof path;
    of.lpstrDefExt = "hzapp"; of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST; of.lpstrTitle = "Export for HorizonOS";
    if (GetSaveFileNameA(&of)) write_hzapp(src, len, name, path);
    kfree(src);
}
/* 1 if written; says how it went in the output panel */
static int write_hzapp(const char *src, unsigned len, const char *name, const char *path) {
    unsigned nl = slen(name), n = (unsigned)(g_ser_runtime_end - g_ser_runtime);
    if (nl + len + 8 > SLOT_SIZE) { out_add("This program is too long to export (64 KB at most)."); return 0; }
    unsigned char *img = kmalloc(n);
    if (!img) return 0;
    memcpy(img, g_ser_runtime, n);
    int slots = 0; unsigned ml = sizeof SLOT_MARK - 1;
    for (unsigned i = 0; i + SLOT_SIZE <= n; i++) {
        if (img[i] != '@' || memcmp(img + i, SLOT_MARK, ml)) continue;
        unsigned char *p = img + i;
        memset(p, 0, SLOT_SIZE);
        memcpy(p, "SRN1", 4); memcpy(p + 4, name, nl); memcpy(p + 5 + nl, src, len);
        slots++; i += SLOT_SIZE - 1;
    }
    struct hzapp_header *hd = (struct hzapp_header *)img;
    if (!slots) { out_add("The Serenity runtime is missing from this build."); kfree(img); return 0; }
    memset(hd->name, 0, sizeof hd->name); scpy(hd->name, name, sizeof hd->name);
    memset(hd->author, 0, sizeof hd->author); scpy(hd->author, "Made with Serenity Studio", sizeof hd->author);
    memset(hd->description, 0, sizeof hd->description); snprintf(hd->description, sizeof hd->description, "%s, made with Serenity Studio.", name);
    hd->checksum = 0; hd->checksum = crc32_of(img, n);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wr = 0;
    int ok = f != INVALID_HANDLE_VALUE && WriteFile(f, img, n, &wr, NULL) && wr == n;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    kfree(img);
    char m[MAX_PATH + 96];
    if (ok) snprintf(m, sizeof m, "Exported %s (%u KB). Copy it to HorizonOS 2.0 and double-click it in Files.", path, n / 1024);
    else snprintf(m, sizeof m, "Couldn't write %s", path);
    out_add(m);
    return ok;
}

/* ---------------------------------------------------------------- files */
static int confirm_discard(void) {
    if (!modified) return 1;
    char q[MAX_PATH + 64]; snprintf(q, sizeof q, "Save the changes to %s?", cur_path[0] ? base_name(cur_path) : "Untitled.ser");
    int a = MessageBoxA(hmain, q, APP_NAME, MB_YESNOCANCEL | MB_ICONQUESTION);
    if (a == IDCANCEL) return 0;
    if (a == IDYES) { SendMessageA(hmain, WM_COMMAND, CMD_SAVE, 0); return !modified; }
    return 1;
}
static void set_editor(const char *text, unsigned n) {
    char *c = to_crlf(text, n);
    loading = 1; SetWindowTextA(hedit, c ? c : ""); loading = 0;
    kfree(c);
    modified = 0; err_line = 0; set_title();
}
static int load_file(const char *path) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD n = GetFileSize(f, NULL), rd = 0;
    char *b = kmalloc(n + 1);
    int ok = b && ReadFile(f, b, n, &rd, NULL) && rd == n;
    CloseHandle(f);
    if (!ok) { kfree(b); return 0; }
    b[n] = 0;
    scpy(cur_path, path, sizeof cur_path);
    set_editor(b, n);
    kfree(b);
    return 1;
}
static int save_file(const char *path) {
    unsigned len; char *t = editor_text(&len);
    if (!t) return 0;
    char *c = to_crlf(t, len); kfree(t);
    if (!c) return 0;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wr = 0, n = slen(c);
    int ok = f != INVALID_HANDLE_VALUE && WriteFile(f, c, n, &wr, NULL) && wr == n;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    kfree(c);
    if (!ok) { MessageBoxA(hmain, "Couldn't save the file.", APP_NAME, MB_ICONERROR); return 0; }
    scpy(cur_path, path, sizeof cur_path);
    modified = 0; set_title();
    char m[MAX_PATH + 16]; snprintf(m, sizeof m, "Saved %s", path); out_add(m);
    return 1;
}
static int pick_file(char *path, int save) {
    OPENFILENAMEA of = { sizeof of };
    of.hwndOwner = hmain; of.lpstrFilter = "Serenity apps (*.ser)\0*.ser\0All files\0*.*\0"; of.lpstrFile = path; of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = "ser";
    if (save) { of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST; return GetSaveFileNameA(&of); }
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    return GetOpenFileNameA(&of);
}

/* ---------------------------------------------------------------- the name box (for Export) */
static char *nb_out; static int nb_size, nb_ok;
static LRESULT CALLBACK nb_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) { GetDlgItemTextA(w, 10, nb_out, nb_size); nb_ok = nb_out[0] != 0; DestroyWindow(w); }
        else if (LOWORD(wp) == IDCANCEL) DestroyWindow(w);
        return 0;
    case WM_CLOSE: DestroyWindow(w); return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}
static int ask_name(char *name, int size) {
    nb_out = name; nb_size = size; nb_ok = 0;
    RECT mr; GetWindowRect(hmain, &mr);
    HWND d = CreateWindowExA(WS_EX_DLGMODALFRAME, "OHNameBox", "Export app", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                             mr.left + 120, mr.top + 120, 380, 160, hmain, NULL, inst, NULL);
    HWND l = CreateWindowA("STATIC", "The app's name (shown in HorizonOS):", WS_CHILD | WS_VISIBLE, 16, 14, 340, 20, d, NULL, inst, NULL);
    HWND e = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", name, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 16, 38, 340, 24, d, (HMENU)10, inst, NULL);
    HWND ok = CreateWindowA("BUTTON", "Export", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 176, 78, 84, 28, d, (HMENU)IDOK, inst, NULL);
    HWND ca = CreateWindowA("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 270, 78, 84, 28, d, (HMENU)IDCANCEL, inst, NULL);
    SendMessageA(e, EM_LIMITTEXT, size - 1, 0);
    HWND cs[] = { l, e, ok, ca };
    for (int i = 0; i < 4; i++) SendMessageA(cs[i], WM_SETFONT, (WPARAM)f_ui, TRUE);
    SendMessageA(e, EM_SETSEL, 0, -1);
    SetFocus(e);
    EnableWindow(hmain, FALSE);
    MSG msg;
    while (IsWindow(d) && GetMessageA(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageA(d, &msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    }
    EnableWindow(hmain, TRUE);
    SetForegroundWindow(hmain);
    return nb_ok;
}

/* ---------------------------------------------------------------- the guide */
static void show_guide(void) {
    HWND g = CreateWindowA("OHGuide", "Serenity guide", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 700, 720, NULL, NULL, inst, NULL);
    HWND e = CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                             0, 0, 0, 0, g, (HMENU)1, inst, NULL);
    char *c = to_crlf(guide_text, slen(guide_text));
    SetWindowTextA(e, c); kfree(c);
    SendMessageA(e, WM_SETFONT, (WPARAM)f_code, TRUE);
    RECT r; GetClientRect(g, &r); MoveWindow(e, 0, 0, r.right, r.bottom, TRUE);
}
static LRESULT CALLBACK guide_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_SIZE) { HWND e = GetDlgItem(w, 1); if (e) MoveWindow(e, 0, 0, LOWORD(lp), HIWORD(lp), TRUE); return 0; }
    if (m == WM_CTLCOLORSTATIC) { SetBkColor((HDC)wp, RGB(255, 255, 255)); return (LRESULT)GetStockObject(WHITE_BRUSH); }
    return DefWindowProcA(w, m, wp, lp);
}

/* ---------------------------------------------------------------- the main window */
struct tbtn { const char *label; int cmd, w; };
static const struct tbtn tb[] = {
    { "#  Run", CMD_RUN, 84 }, { "Stop", CMD_STOP, 60 }, { "New", CMD_NEW, 56 }, { "Open", CMD_OPEN, 60 },
    { "Save", CMD_SAVE, 60 }, { "Export app", CMD_EXPORT, 92 }, { "Guide", CMD_GUIDE, 64 } };
#define NTB ((int)(sizeof tb / sizeof tb[0]))
static RECT tb_rect(int i) {
    int x = 248;
    for (int k = 0; k < i; k++) x += tb[k].w + 8 + (k == 1 || k == 4 ? 12 : 0);
    RECT r = { x, 11, x + tb[i].w, 11 + 30 };
    return r;
}
static int hot_btn = -1, down_btn = -1;

static void paint_head(HDC dc, int width) {
    RECT r = { 0, 0, width, HEAD_H };
    FillRect(dc, &r, br_head);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ of = SelectObject(dc, f_head);
    /* a small mark: three rising curves */
    HPEN pen = CreatePen(PS_SOLID, 3, ACCENT); HGDIOBJ op = SelectObject(dc, pen);
    for (int i = 0; i < 3; i++) Arc(dc, 14 + i * 6, 12 + i * 2, 46 - i * 6, 44 - i * 2, 46 - i * 6, 28, 14 + i * 6, 28);
    SelectObject(dc, op); DeleteObject(pen);
    SetTextColor(dc, HEAD_FG);
    TextOutA(dc, 56, 14, APP_NAME, slen(APP_NAME));
    SelectObject(dc, f_ui);
    for (int i = 0; i < NTB; i++) {
        RECT b = tb_rect(i);
        COLORREF bg = i == down_btn ? RGB(8, 60, 55) : i == hot_btn ? RGB(36, 122, 112) : i == 0 ? RGB(238, 170, 90) : RGB(24, 108, 99);
        HBRUSH br = CreateSolidBrush(bg); FillRect(dc, &b, br); DeleteObject(br);
        SetTextColor(dc, i == 0 ? RGB(40, 24, 8) : HEAD_FG);
        WCHAR wl[32]; int n = 0;
        for (const char *s = tb[i].label; *s && n < 31; s++) wl[n++] = (unsigned char)*s;
        if (i == 0) { wl[0] = 0x25B6; }
        DrawTextW(dc, wl, n, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(dc, of);
}
static void layout(void) {
    RECT r; GetClientRect(hmain, &r);
    MoveWindow(hedit, 0, HEAD_H, r.right, r.bottom - HEAD_H - OUT_H - STATUS_H, TRUE);
    MoveWindow(hout, 0, r.bottom - OUT_H - STATUS_H, r.right, OUT_H, TRUE);
    InvalidateRect(hmain, NULL, FALSE);
}
static void paint_status(HDC dc, RECT *cr) {
    RECT r = { 0, cr->bottom - STATUS_H, cr->right, cr->bottom };
    HBRUSH br = CreateSolidBrush(RGB(232, 238, 236)); FillRect(dc, &r, br); DeleteObject(br);
    DWORD s = 0; SendMessageA(hedit, EM_GETSEL, (WPARAM)&s, 0);
    int line = (int)SendMessageA(hedit, EM_LINEFROMCHAR, s, 0);
    int col = (int)s - (int)SendMessageA(hedit, EM_LINEINDEX, line, 0);
    char t[160];
    snprintf(t, sizeof t, "  Line %d, column %d     F5 runs your app in openHorizon     Serenity %s", line + 1, col + 1, SER_VERSION);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(60, 70, 68));
    HGDIOBJ of = SelectObject(dc, f_ui);
    r.top += 4;
    DrawTextA(dc, t, -1, &r, DT_LEFT | DT_SINGLELINE);
    SelectObject(dc, of);
}

static WNDPROC edit_orig;
static LRESULT CALLBACK edit_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_KEYDOWN && wp == VK_TAB) { SendMessageA(w, EM_REPLACESEL, TRUE, (LPARAM)"    "); return 0; }
    if (m == WM_CHAR && wp == '\t') return 0;
    if (m == WM_KEYDOWN && wp == VK_RETURN) {                  /* keep the indent */
        DWORD s = 0; SendMessageA(w, EM_GETSEL, (WPARAM)&s, 0);
        int line = (int)SendMessageA(w, EM_LINEFROMCHAR, s, 0);
        char buf[512]; *(WORD *)buf = sizeof buf - 1;
        int n = (int)SendMessageA(w, EM_GETLINE, line, (LPARAM)buf); buf[n] = 0;
        int ind = 0; while (buf[ind] == ' ' && ind < 60) ind++;
        int col = (int)s - (int)SendMessageA(w, EM_LINEINDEX, line, 0);
        if (ind > col) ind = col;
        /* one more step after a line that opens a block */
        int e = n; while (e > 0 && buf[e - 1] == ' ') e--;
        buf[e] = 0;
        const char *t = buf; while (*t == ' ') t++;
        int opens = (!memcmp(t, "on ", 3) || !memcmp(t, "func ", 5) || !memcmp(t, "while ", 6) || !memcmp(t, "for ", 4) ||
                     !memcmp(t, "repeat ", 7) || !memcmp(t, "else", 4) || !memcmp(t, "elif ", 5) ||
                     (!memcmp(t, "if ", 3) && e >= 4 && !memcmp(buf + e - 4, "then", 4))) && col >= e;
        char ins[80] = "\r\n"; int k = 2;
        for (int i = 0; i < ind + (opens ? 4 : 0) && k < 78; i++) ins[k++] = ' ';
        ins[k] = 0;
        SendMessageA(w, EM_REPLACESEL, TRUE, (LPARAM)ins);
        return 0;
    }
    if (m == WM_CHAR && (wp == '\r' || wp == '\n')) return 0;
    LRESULT r = CallWindowProcA(edit_orig, w, m, wp, lp);
    if (m == WM_KEYUP || m == WM_LBUTTONUP || m == WM_KEYDOWN) {
        RECT cr; GetClientRect(hmain, &cr); cr.top = cr.bottom - STATUS_H; InvalidateRect(hmain, &cr, FALSE);
    }
    return r;
}

static void load_example(int i) {
    if (!confirm_discard()) return;
    cur_path[0] = 0;
    set_editor(ex_code[i], slen(ex_code[i]));
    char m[80]; snprintf(m, sizeof m, "Example: %s. Press Run (F5)!", ex_names[i]); out_add(m);
}

static void command(int c) {
    char path[MAX_PATH];
    switch (c) {
    case CMD_NEW: if (confirm_discard()) { cur_path[0] = 0; set_editor("window(\"My app\", 400, 300)\n\non draw\n    clear(white)\n    text(20, 20, \"Hello!\", black, 2)\nend\n", 74); } break;
    case CMD_OPEN: if (confirm_discard()) { path[0] = 0; if (pick_file(path, 0) && !load_file(path)) MessageBoxA(hmain, "Couldn't open that file.", APP_NAME, MB_ICONERROR); } break;
    case CMD_SAVE: if (cur_path[0]) { save_file(cur_path); break; } /* fall through */
    case CMD_SAVEAS: scpy(path, cur_path[0] ? cur_path : "MyApp.ser", sizeof path); if (pick_file(path, 1)) save_file(path); break;
    case CMD_EXPORT: export_app(); break;
    case CMD_EXIT: SendMessageA(hmain, WM_CLOSE, 0, 0); break;
    case CMD_RUN: run_app(); break;
    case CMD_STOP: stop_app(); break;
    case CMD_GUIDE: show_guide(); break;
    case CMD_ABOUT:
        MessageBoxA(hmain, APP_NAME " for Windows\nSerenity " SER_VERSION "\n\nMake apps for HorizonOS. Run tries them in openHorizon,\n"
                    "the open-source base of HorizonOS, right here on Windows.\nExport app makes a .hzapp for HorizonOS 2.0.", APP_NAME, MB_ICONINFORMATION);
        break;
    default: if (c >= CMD_EX0 && c < CMD_EX0 + NEX) load_example(c - CMD_EX0);
    }
}

static HMENU make_menu(void) {
    HMENU bar = CreateMenu(), file = CreatePopupMenu(), run = CreatePopupMenu(), ex = CreatePopupMenu(), help = CreatePopupMenu();
    AppendMenuA(file, MF_STRING, CMD_NEW, "&New\tCtrl+N");
    AppendMenuA(file, MF_STRING, CMD_OPEN, "&Open...\tCtrl+O");
    AppendMenuA(file, MF_STRING, CMD_SAVE, "&Save\tCtrl+S");
    AppendMenuA(file, MF_STRING, CMD_SAVEAS, "Save &as...");
    AppendMenuA(file, MF_SEPARATOR, 0, NULL);
    AppendMenuA(file, MF_STRING, CMD_EXPORT, "&Export app for HorizonOS...");
    AppendMenuA(file, MF_SEPARATOR, 0, NULL);
    AppendMenuA(file, MF_STRING, CMD_EXIT, "E&xit");
    AppendMenuA(run, MF_STRING, CMD_RUN, "&Run in openHorizon\tF5");
    AppendMenuA(run, MF_STRING, CMD_STOP, "&Stop\tEsc");
    for (int i = 0; i < NEX; i++) AppendMenuA(ex, MF_STRING, CMD_EX0 + i, ex_names[i]);
    AppendMenuA(help, MF_STRING, CMD_GUIDE, "Serenity &guide\tF1");
    AppendMenuA(help, MF_STRING, CMD_ABOUT, "&About Serenity Studio");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)file, "&File");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)run, "&Run");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)ex, "E&xamples");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)help, "&Help");
    return bar;
}

static LRESULT CALLBACK main_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE:
        hedit = CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL |
                                ES_AUTOHSCROLL | ES_NOHIDESEL, 0, 0, 0, 0, w, (HMENU)ID_EDIT, inst, NULL);
        hout = CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                               0, 0, 0, 0, w, (HMENU)ID_OUT, inst, NULL);
        SendMessageA(hedit, WM_SETFONT, (WPARAM)f_code, TRUE);
        SendMessageA(hout, WM_SETFONT, (WPARAM)f_code, TRUE);
        SendMessageA(hedit, EM_SETLIMITTEXT, 0x100000, 0);
        SendMessageA(hedit, EM_SETMARGINS, EC_LEFTMARGIN, 10);
        SendMessageA(hout, EM_SETMARGINS, EC_LEFTMARGIN, 10);
        edit_orig = (WNDPROC)SetWindowLongPtrA(hedit, GWLP_WNDPROC, (LONG_PTR)edit_proc);
        return 0;
    case WM_SIZE: layout(); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps);
        RECT r; GetClientRect(w, &r);
        paint_head(dc, r.right);
        paint_status(dc, &r);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp), h = -1;
        for (int i = 0; i < NTB; i++) { RECT b = tb_rect(i); POINT p = { x, y }; if (PtInRect(&b, p)) h = i; }
        if (h != hot_btn) { hot_btn = h; RECT r = { 0, 0, 2000, HEAD_H }; InvalidateRect(w, &r, FALSE); }
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, w, 0 }; TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: hot_btn = -1; { RECT r = { 0, 0, 2000, HEAD_H }; InvalidateRect(w, &r, FALSE); } return 0;
    case WM_LBUTTONDOWN: down_btn = hot_btn; SetCapture(w); { RECT r = { 0, 0, 2000, HEAD_H }; InvalidateRect(w, &r, FALSE); } return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        int b = down_btn; down_btn = -1;
        RECT r = { 0, 0, 2000, HEAD_H }; InvalidateRect(w, &r, FALSE);
        if (b >= 0 && b == hot_btn) command(tb[b].cmd);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == hout) { SetBkColor((HDC)wp, RGB(246, 248, 247)); SetTextColor((HDC)wp, RGB(40, 50, 48)); return (LRESULT)br_out; }
        break;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_EDIT && HIWORD(wp) == EN_CHANGE) { if (!loading && !modified) { modified = 1; set_title(); } return 0; }
        command(LOWORD(wp));
        return 0;
    case WM_ACTIVATE: if (LOWORD(wp) != WA_INACTIVE) SetFocus(hedit); return 0;
    case WM_CLOSE: if (confirm_discard()) { stop_app(); DestroyWindow(w); } return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

/* the next word of a command line (quotes allowed) */
static char *cl_word(char *s, char *out, int size) {
    int n = 0;
    while (*s == ' ') s++;
    if (*s == '"') { s++; while (*s && *s != '"' && n < size - 1) out[n++] = *s++; if (*s) s++; }
    else while (*s && *s != ' ' && n < size - 1) out[n++] = *s++;
    out[n] = 0;
    return s;
}
static int export_cli(char *args) {
    char in[MAX_PATH], out[MAX_PATH], name[32];
    args = cl_word(args, in, sizeof in); args = cl_word(args, out, sizeof out); cl_word(args, name, sizeof name);
    if (!name[0]) { scpy(name, base_name(in), sizeof name); for (char *d = name; *d; d++) if (*d == '.') { *d = 0; break; } }
    HANDLE f = CreateFileA(in, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE || !out[0]) return 2;
    DWORD n = GetFileSize(f, NULL), rd = 0;
    char *b = kmalloc(n + 1);
    int ok = b && ReadFile(f, b, n, &rd, NULL) && rd == n;
    CloseHandle(f);
    if (!ok) return 2;
    unsigned len = 0;
    for (DWORD i = 0; i < n; i++) if (b[i] != '\r') b[len++] = b[i];
    b[len] = 0;
    if (check(b)) return 3;
    return write_hzapp(b, len, name, out) ? 0 : 4;
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev;
    inst = hi;
    void *heap = VirtualAlloc(NULL, 256u << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!heap) { MessageBoxA(NULL, "Not enough memory to start.", APP_NAME, MB_ICONERROR); return 1; }
    make_font();
    oh_init(heap, 256u << 20, font8x16);
    /* SerenityStudio.exe --export app.ser out.hzapp [Name]: export without opening a window (exit code 0 if it worked) */
    if (!memcmp(cmd, "--export ", 9)) return export_cli(cmd + 9);
    f_code = CreateFontA(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, "Consolas");
    f_ui = CreateFontA(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    f_head = CreateFontA(-21, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    br_head = CreateSolidBrush(HEAD_BG);
    br_out = CreateSolidBrush(RGB(246, 248, 247));
    HICON icon = LoadIconA(hi, MAKEINTRESOURCEA(1));
    if (!icon) icon = LoadIconA(NULL, (LPCSTR)IDI_APPLICATION);
    WNDCLASSA wc = { 0, main_proc, 0, 0, hi, icon, LoadCursorA(NULL, (LPCSTR)IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, "SerenityStudio" };
    RegisterClassA(&wc);
    WNDCLASSA rc = { CS_OWNDC, run_proc, 0, 0, hi, icon, LoadCursorA(NULL, (LPCSTR)IDC_ARROW), NULL, NULL, "OHRunner" };
    RegisterClassA(&rc);
    WNDCLASSA nc = { 0, nb_proc, 0, 0, hi, icon, LoadCursorA(NULL, (LPCSTR)IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1), NULL, "OHNameBox" };
    RegisterClassA(&nc);
    WNDCLASSA gc = { 0, guide_proc, 0, 0, hi, icon, LoadCursorA(NULL, (LPCSTR)IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, "OHGuide" };
    RegisterClassA(&gc);
    hmain = CreateWindowA("SerenityStudio", APP_NAME, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 760, NULL, make_menu(), hi, NULL);
    ACCEL acc[] = { { FVIRTKEY | FCONTROL, 'N', CMD_NEW }, { FVIRTKEY | FCONTROL, 'O', CMD_OPEN }, { FVIRTKEY | FCONTROL, 'S', CMD_SAVE },
                    { FVIRTKEY, VK_F5, CMD_RUN }, { FVIRTKEY | FCONTROL, 'R', CMD_RUN }, { FVIRTKEY, VK_ESCAPE, CMD_STOP },
                    { FVIRTKEY, VK_F1, CMD_GUIDE } };
    HACCEL ha = CreateAcceleratorTableA(acc, sizeof acc / sizeof acc[0]);
    /* a file given on the command line (or double-clicked) opens; else the Hello example */
    char path[MAX_PATH]; int n = 0;
    while (*cmd == ' ') cmd++;
    if (*cmd == '"') { cmd++; while (*cmd && *cmd != '"' && n < MAX_PATH - 1) path[n++] = *cmd++; }
    else while (*cmd && n < MAX_PATH - 1) path[n++] = *cmd++;
    path[n] = 0;
    if (!path[0] || !load_file(path)) { set_editor(ex_code[0], slen(ex_code[0])); out_add("Welcome to Serenity Studio! Press Run (F5) to try this app in openHorizon."); }
    ShowWindow(hmain, show);
    UpdateWindow(hmain);
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0)) {
        if (msg.hwnd == hmain || IsChild(hmain, msg.hwnd)) { if (TranslateAcceleratorA(hmain, ha, &msg)) continue; }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
