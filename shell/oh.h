/* openHorizon - the console, the shell and startup. */
#ifndef OH_H
#define OH_H
#include "kernel.h"

/* VGA text colours: attribute = background << 4 | foreground */
enum { BLACK, BLUE, GREEN, CYAN, RED, MAGENTA, BROWN, GRAY, DGRAY, LBLUE, LGREEN, LCYAN, LRED, LMAGENTA, YELLOW, WHITE };
#define A(fg, bg) ((u8)((bg) << 4 | (fg)))

/* ---- console.c: 80x25 VGA text with scrollback, the keyboard, a line editor ---- */
extern u8 g_attr;                         /* colour for new text */
void con_init(int start_row);
void con_putc(char c);
void con_write(const char *s);
void con_printf(const char *fmt, ...);
void con_cprintf(u8 attr, const char *fmt, ...);   /* in a colour, then back */
void con_clear(void);
void con_newline_if_needed(void);
void con_tag(int kind);                   /* [  OK  ] [  --  ] */
enum { TAG_OK, TAG_DASH };
typedef void (*complete_fn)(char *buf, int *len, int size);
extern complete_fn g_complete;            /* Tab in con_readline */
int  key_get(int *mods);                  /* waits for a key */
int  key_peek(int *mods);                 /* 0 if no key */
int  con_readline(const char *prompt, char *buf, int size);
bool con_ask(const char *question);       /* y / n */

/* ---- console.c, more ---- */
void con_redraw(void);                    /* repaint from the scrollback */
int  con_history(int i, const char **s);  /* the i-th command typed; returns how many */

/* ---- shell.c ---- */
void shell_run(void);
char drive_letter(struct fnode *volroot);
void drives_refresh(void);
struct fnode *sh_resolve(const char *path);           /* "C:\\docs\\a.txt" -> its node */
bool sh_abs_path(const char *in, char *out, int size); /* ... -> "/Drives/.../a.txt" */
void sh_dos(struct fnode *n, char *out, int size);     /* a node -> "C:\\docs\\a.txt" */
void sh_run(char *line);                             /* run one command line */

/* ---- edit.c ---- */
void edit_file(const char *path, const char *shown);

/* ---- install.c: disks, format, install ---- */
void cmd_disks(const char *a);
void cmd_format(const char *a);
void cmd_install(const char *a);

/* ---- gui.c: the desktop (GUI edition) ---- */
void cmd_gui(const char *a);
bool gui_failed(void);                    /* the desktop could not start */
void beep(u32 hz, u32 ms);                /* beep.c */

/* ---- intro.c: the startup animation (an orb rises from the water) ---- */
void intro_text(void);                    /* CLI edition: in the text screen */
void intro_gfx(u32 *bb, u32 *fb, int w, int h, int pitch, const u8 *font);   /* GUI edition */

/* ---- startup.c ---- */
extern u32 g_boot_ms;                     /* how long startup took */

#endif
