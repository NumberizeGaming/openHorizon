/* HorizonOS application SDK - the .hzapp format and the app API, version 1.

   A .hzapp file is one program that runs on both HorizonOS (32-bit) and
   ParadiseOS (64-bit). Layout (all numbers little-endian):

     struct hzapp_header            what the app is, plus up to 4 code images
     code image for i386            optional
     code image for x86_64          optional
     icon                           optional, 32x32 pixels, 0xAARRGGBB

   A code image is the app's code and data linked at address 0, followed by
   a list of 32-bit offsets ("relocations"): places that hold an address
   inside the image. The loader copies the image into memory, adds the load
   address to each of those places, clears the bss after it and calls
   entry(api). Nothing else is linked in: the app reaches the system only
   through the function table it is given, so an app built today keeps
   working on later versions (functions are only ever added at the end).

   Build an app with mkhzapp (see hos/sdk/README.txt):
       zig cc -target x86-freestanding ... -Wl,-q -T app.ld -o app32.elf app.c
       mkhzapp -name "My app" -i386 app32.elf -x86_64 app64.elf -o MyApp.hzapp
*/
#ifndef HZAPP_H
#define HZAPP_H

#define HZAPP_MAGIC   "HZAPP1\r\n"          /* 8 bytes; \r\n catches broken text-mode copies */
#define HZAPP_API_VERSION 1
#define HZAPP_ARCH_I386   1
#define HZAPP_ARCH_X86_64 2

typedef unsigned int hz_u32;

struct hzapp_image {
    hz_u32 arch;                            /* HZAPP_ARCH_* */
    hz_u32 offset, size;                    /* code+data in the file */
    hz_u32 bss;                             /* zeroed bytes after it */
    hz_u32 entry;                           /* offset of the entry function */
    hz_u32 reloc_offset, reloc_count;       /* u32 offsets in the image to fix up; 32-bit image: 4-byte fields, 64-bit: 8-byte */
};
struct hzapp_header {
    char   magic[8];                        /* HZAPP_MAGIC */
    hz_u32 header_size;                     /* sizeof(struct hzapp_header) */
    hz_u32 api_version;                     /* lowest API version the app needs */
    hz_u32 flags;                           /* none yet: 0 */
    hz_u32 file_size;                       /* whole file */
    hz_u32 checksum;                        /* CRC-32 of the file with this field set to 0 */
    hz_u32 icon_offset;                     /* 0: no icon */
    hz_u32 image_count;
    struct hzapp_image images[4];
    char   name[32];                        /* shown in the title bar and the Apps folder */
    char   author[32];
    char   version[16];
    char   description[96];
};

/* ---- the API: what an app can use ------------------------------------- */
typedef struct hz_window hz_window;          /* opaque */
typedef hz_u32 hz_color;                     /* 0xRRGGBB */
#define HZ_RGB(r, g, b) ((hz_color)(((r) << 16) | ((g) << 8) | (b)))

enum { HZ_MOUSE_DOWN, HZ_MOUSE_UP, HZ_MOUSE_MOVE, HZ_WHEEL_UP, HZ_WHEEL_DOWN, HZ_RIGHT_DOWN, HZ_DOUBLE_CLICK };
enum { HZ_KEY_ESC = 27, HZ_KEY_BACKSPACE = 8, HZ_KEY_TAB = 9, HZ_KEY_ENTER = 10,
       HZ_KEY_UP = 0x100, HZ_KEY_DOWN, HZ_KEY_LEFT, HZ_KEY_RIGHT, HZ_KEY_HOME, HZ_KEY_END,
       HZ_KEY_PGUP, HZ_KEY_PGDN, HZ_KEY_DELETE };
enum { HZ_SQUARE, HZ_SAW, HZ_NOISE, HZ_TRIANGLE };

struct hz_handlers {
    void (*paint)(hz_window *w);                                      /* draw everything */
    void (*key)(hz_window *w, int key, int mods);                     /* mods: 1 shift, 2 ctrl, 4 alt */
    void (*mouse)(hz_window *w, int x, int y, int buttons, int kind); /* client coordinates */
    void (*tick)(hz_window *w);                                       /* ~100 times a second */
    void (*close)(hz_window *w);                                      /* free your things here */
};

struct hz_api {
    hz_u32 version;                         /* HZAPP_API_VERSION of the running system */
    hz_u32 size;                            /* sizeof(struct hz_api) on the running system */
    const char *os_name;                    /* "HorizonOS" or "ParadiseOS" */
    /* windows */
    hz_window *(*window_open)(const char *title, int width, int height, const struct hz_handlers *handlers, void *data);
    void  (*window_close)(hz_window *w);
    void *(*window_data)(hz_window *w);
    void  (*window_size)(hz_window *w, int *width, int *height);
    void  (*window_title)(hz_window *w, const char *title);
    void  (*redraw)(void);                                            /* ask for paint() soon */
    void  (*message)(const char *title, const char *text);            /* a message box */
    void  (*notify)(const char *text);                                /* a bubble by the clock */
    /* drawing, in the window's client coordinates */
    void  (*fill)(hz_window *w, int x, int y, int width, int height, hz_color c);
    void  (*rect)(hz_window *w, int x, int y, int width, int height, hz_color c);
    void  (*line)(hz_window *w, int x0, int y0, int x1, int y1, hz_color c);
    void  (*circle)(hz_window *w, int cx, int cy, int r, hz_color c, int filled);
    void  (*text)(hz_window *w, int x, int y, const char *s, hz_color c, int scale);   /* 8x16 font times scale */
    int   (*text_width)(const char *s, int scale);
    void  (*button)(hz_window *w, int x, int y, int width, int height, const char *label, int pressed);
    void  (*pixels)(hz_window *w, int x, int y, int width, int height, const hz_u32 *px, int pitch);
    hz_color (*accent)(void);
    /* memory and text */
    void *(*alloc)(hz_u32 n);                                         /* zeroed */
    void  (*free)(void *p);
    int   (*format)(char *buf, int size, const char *fmt, ...);       /* like snprintf: %d %u %x %s %c */
    /* time and randomness */
    hz_u32 (*ms)(void);                                               /* since boot */
    void  (*clock)(int *year, int *month, int *day, int *hour, int *min, int *sec);
    hz_u32 (*random)(void);
    /* files: paths like /Documents/notes.txt or /Drives/USB drive (FAT32)/a.txt */
    int   (*file_read)(const char *path, void **data, hz_u32 *size);   /* 1 ok; free *data with free() */
    int   (*file_write)(const char *path, const void *data, hz_u32 size);   /* creates or replaces */
    int   (*file_exists)(const char *path);                           /* 0 no, 1 file, 2 folder */
    int   (*folder_list)(const char *path, int index, char *name, int size);  /* name of the index-th entry; 0 when past the end */
    /* sound */
    void  (*tone)(hz_u32 hz, hz_u32 ms, int wave, hz_u32 delay_ms);
    /* images: decode BMP/PNG/JPEG into 0xAARRGGBB pixels; free() them */
    hz_u32 *(*image_decode)(const void *data, hz_u32 size, int *width, int *height);
    /* other apps */
    void  (*open_path)(const char *path);   /* open a file or folder as if double-clicked in Files */
};

/* the app's entry point; return 0 if it opened a window and wants to keep running */
typedef int (*hz_entry_fn)(const struct hz_api *api);

#ifdef HZAPP_APP
/* convenience for app source: the API pointer, set by HZ_MAIN */
extern const struct hz_api *hz;
#define HZ_MAIN \
    const struct hz_api *hz; \
    static int hz_app_main(void); \
    int hz_entry(const struct hz_api *api) { hz = api; return hz_app_main(); } \
    static int hz_app_main(void)
#endif

#endif
