/* openHorizon - Pops.

   Everything openHorizon does, while it is idle, working, or at any other
   time, is a Pop. A Pop is one small thing done:
     - a tick of the timer, or any other interrupt
     - waking up from a rest (idle)
     - looking for a key
     - writing a character to the text screen
     - drawing a frame of the desktop
     - reading or writing a disk
     - running a command
     - one step of a Serenity app
   The timer adds them up once a second. The usage command (and the Usage
   window on the desktop) show how many Pops happen per second. */
#include "kernel.h"

volatile u32 g_pops[POP_KINDS];
static u32 last[POP_KINDS];
static struct pop_stats st;

void pops_second(void) {
    u32 sum = 0;
    for (int k = 0; k < POP_KINDS; k++) {
        u32 now = g_pops[k];
        st.kind[k] = now - last[k];
        last[k] = now;
        sum += st.kind[k];
    }
    st.per_sec = sum;
    if (sum > st.peak) st.peak = sum;
    if (st.total + sum < st.total) st.total = 0xFFFFFFFF; else st.total += sum;
    st.seconds++;
    if (st.nhist < 60) st.hist[st.nhist++] = sum;
    else { for (int i = 1; i < 60; i++) st.hist[i - 1] = st.hist[i]; st.hist[59] = sum; }
}

const struct pop_stats *pops_stats(void) { return &st; }

u32 pops_average(void) {
    if (!st.nhist) return 0;
    u32 s = 0;
    for (int i = 0; i < st.nhist; i++) s += st.hist[i] / 8;       /* /8 so a minute of big numbers cannot overflow */
    return s * 8 / (u32)st.nhist;
}

const char *pop_name(int kind) {
    static const char *const names[POP_KINDS] = {
        "Timer ticks", "Interrupts", "Idle wake-ups", "Key checks", "Text written",
        "Screen frames", "Disk transfers", "Commands", "App steps"
    };
    return kind >= 0 && kind < POP_KINDS ? names[kind] : "?";
}
