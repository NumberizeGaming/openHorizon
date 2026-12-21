/* openHorizon - the PC speaker. */
#include "oh.h"

void beep(u32 hz, u32 ms) {
    if (!hz) return;
    u32 div = 1193182 / hz;
    outb(0x43, 0xB6); outb(0x42, div & 0xFF); outb(0x42, div >> 8);
    outb(0x61, inb(0x61) | 3);
    u32 t = time_ms(); while (time_ms() - t < ms) { hlt(); pop(POP_IDLE); }
    outb(0x61, inb(0x61) & ~3);
}
