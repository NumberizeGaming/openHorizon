/* openHorizon - the kernel's entry point and the startup log.
   The loader (boot/boot.asm) has already shown the first lines: where it
   started from, copying the kernel into memory, the checksum. This carries
   on below them. */
#include "oh.h"

struct bootinfo *g_boot;
extern char _kernel_end[];
u32 g_boot_ms;

void slog(const char *fmt, ...) {
    char buf[256];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    serial_puts(buf);
}

static void startup(void) {
    u32 t0 = time_ms();
    con_tag(TAG_OK);
    con_printf("32-bit protected mode: the kernel uses %u KB of memory, from 1 MB\n", ((u32)_kernel_end - 0x100000) / 1024);
    con_tag(TAG_OK);
    con_write("Interrupts and timer (100 Hz) ready\n");

    char v[16], b[52];
    cpu_info(v, b);
    con_tag(TAG_OK);
    con_printf("Processor: %s, about %u MHz\n", b[0] ? b : v, cpu_mhz());
    con_tag(TAG_OK);
    con_printf("Memory: %u MB, %u KB free\n", g_boot->mem_top >> 20, heap_total() / 1024);

    fs_init();
    disk_init();
    drives_refresh();
    for (int i = 0; i < disk_count(); i++) {
        struct disk *d = disk_get(i);
        char sz[24] = "";
        if (d->sectors && d->sectors < (1ull << 40)) size_str(d->sectors * d->sector, sz);
        con_tag(TAG_OK);
        con_printf("%s: %s%s%s\n", d->name, sz[0] ? sz : "size not reported", d->iface[0] ? ", " : "", d->iface);
    }
    if (!disk_count()) { con_tag(TAG_DASH); con_write("No drives found\n"); }

    input_init();
    con_tag(TAG_OK); con_write("Keyboard ready\n");

    g_boot_ms = time_ms() - t0;
    con_tag(TAG_OK);
    con_printf("%s %s %s edition started\n", OS_NAME, OS_VERSION, OS_EDITION);
}

void kmain(struct bootinfo *bi) {
    g_boot = bi;
    uptr heap_start = ((uptr)_kernel_end + 0xFFF) & ~(uptr)0xFFF;
    uptr heap_end = bi->mem_top;
    if (heap_end > 0xF0000000) heap_end = 0xF0000000;
    heap_init(heap_start, heap_end);
    arch_init();
    con_init((int)bi->text_row);
    serial_puts(OS_NAME " " OS_VERSION " " OS_EDITION " kernel started\n");
    startup();
#ifdef OH_CLI
    intro_text();                            /* the CLI edition: the animation, then the shell */
    shell_run();
#else
    cmd_gui("");                             /* the GUI edition: the animation, then the desktop */
    if (gui_failed()) { con_write("\nStarting the command line instead.\n"); shell_run(); }
    con_write("Turning off...\n");
    sys_shutdown();
#endif
}
