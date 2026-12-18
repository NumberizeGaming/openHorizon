/* Serenity 1.0 - the language of Serenity Studio.

   A small, friendly language for making apps: windows you draw in, with
   events for clicks, keys and time. The same interpreter runs on HorizonOS,
   on openHorizon and inside Serenity Studio for Windows, so it needs nothing from the
   system but the few things in struct ser_host. It has no C library calls.

   A program draws on a canvas (32-bit pixels, 0xRRGGBB). The host shows the
   canvas in a window and calls the events. Drawing is allowed anywhere: in
   "on draw", which the host calls after every event, or in any other event. */
#ifndef SERENITY_H
#define SERENITY_H

#define SER_VERSION "1.0"

struct ser_host {
    void *ctx;
    void *(*alloc)(void *ctx, unsigned bytes);            /* zeroed memory, or 0 */
    void  (*free)(void *ctx, void *p);
    void  (*print)(void *ctx, const char *text);          /* print(): one line, no newline */
    void  (*window)(void *ctx, const char *title, int w, int h);   /* the canvas changed size or title */
    void  (*beep)(void *ctx, int hz, int ms);
    unsigned (*ms)(void *ctx);                             /* a millisecond clock */
    void  (*clock)(void *ctx, int *year, int *month, int *day, int *hour, int *min, int *sec);
    int   (*save)(void *ctx, const char *name, const char *data, unsigned len);   /* 1 = saved */
    char *(*load)(void *ctx, const char *name, unsigned *len);  /* from alloc(), or 0 */
    void  (*quit)(void *ctx);
    const unsigned char *font;                             /* 8x16 bitmap font, 256 characters */
};

typedef struct ser_vm ser_vm;

ser_vm *ser_new(const struct ser_host *host);
void    ser_free(ser_vm *vm);
/* compile the program and run its top level (window(), var ...); 0 = fine */
int     ser_load(ser_vm *vm, const char *source);
/* the error after a failed load or event: "line 4: ..." (empty if none) */
const char *ser_error(ser_vm *vm);
int     ser_error_line(ser_vm *vm);

/* events: "start", "tick", "draw", "click" / "release" / "move" (x, y), "key" (name).
   Returns 0 when fine (also when the program has no such event), -1 on an error. */
int     ser_has(ser_vm *vm, const char *event);
int     ser_event(ser_vm *vm, const char *event);
int     ser_event_xy(ser_vm *vm, const char *event, int x, int y);
int     ser_event_key(ser_vm *vm, const char *key);
void    ser_mouse(ser_vm *vm, int x, int y, int down);      /* for mousex(), mousey(), mousedown() */
int     ser_quit_asked(ser_vm *vm);

/* the canvas */
unsigned *ser_pixels(ser_vm *vm);
int     ser_width(ser_vm *vm);
int     ser_height(ser_vm *vm);
const char *ser_title(ser_vm *vm);
int     ser_dirty(ser_vm *vm);          /* drawn on since the last call (and clears it) */

/* for an editor's colours: 1 keyword, 2 built-in function or colour name, 0 neither */
int     ser_word_kind(const char *word, int len);

#endif
