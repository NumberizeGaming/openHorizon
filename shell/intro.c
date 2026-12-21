/* openHorizon - the startup animation.

   An orb rises out of dark water into a sky that slowly brightens. A black
   bar at the bottom of the screen says "openHorizon" in the middle.
   Any key skips it.

   intro_gfx draws it in a VESA graphics mode (the GUI edition);
   intro_text draws it with half-block characters in the 80x25 text screen
   (the CLI edition, and the intro command). */
#include "oh.h"

static int isqrt(int n) {
    if (n <= 0) return 0;
    int x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}
static int tri(int i, int amp) {                  /* a triangle wave from -amp to amp, 64 steps round */
    i &= 63;
    int v = i < 16 ? i : i < 48 ? 32 - i : i - 64;
    return v * amp / 16;
}
static u32 mix(u32 a, u32 b, int t) {             /* t: 0..256 */
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int ar = a >> 16 & 255, ag = a >> 8 & 255, ab = a & 255;
    int br = b >> 16 & 255, bg = b >> 8 & 255, bl = b & 255;
    return (u32)((ar + ((br - ar) * t >> 8)) << 16 | (ag + ((bg - ag) * t >> 8)) << 8 | (ab + ((bl - ab) * t >> 8)));
}
static int rise(u32 t, u32 from, u32 len) {       /* how far up the orb is: 0..256, slowing as it arrives */
    int q = t <= from ? 0 : t >= from + len ? 256 : (int)((t - from) * 256 / len);
    int u = 256 - q;
    return 256 - u * u / 256 * u / 256;
}

/* ---------------------------------------------------------------- graphics */
#define GDUR 4200

static void g_text(u32 *bb, int W, const u8 *font, int x, int y, const char *s, u32 c) {
    for (; *s; s++, x += 8) {
        const u8 *g = font + (u8)*s * 16;
        for (int r = 0; r < 16; r++) for (int b = 0; b < 8; b++) if (g[r] & (0x80 >> b)) bb[(y + r) * W + x + b] = c;
    }
}

void intro_gfx(u32 *bb, u32 *fb, int W, int H, int pitch, const u8 *font) {
    int BH = MAX(32, H / 24);                     /* the black bar */
    int sea = H - BH;                             /* the water ends here */
    int y0 = sea * 62 / 100;                      /* the horizon */
    int R = H / 11;
    int cx = W / 2;
    int cy_from = y0 + R + 8, cy_to = y0 * 45 / 100;
    int RG = R * 4, RG2 = RG * RG, inv = (int)((256u << 16) / (u32)RG2);
    u32 t0 = time_ms(), last = 0;
    for (;;) {
        u32 t = time_ms() - t0;
        if (t >= GDUR || key_peek(NULL)) break;
        if (t && t - last < 28) { hlt(); pop(POP_IDLE); continue; }
        last = t;
        int e = rise(t, 500, 2800);               /* 0 = under the water, 256 = high up */
        int cy = cy_from + (cy_to - cy_from) * e / 256;

        /* the sky */
        for (int y = 0; y < y0; y++) {
            int tt = y * 256 / y0; tt = tt * tt / 256;
            u32 c = mix(mix(0x01030C, 0x1D3F72, e), mix(0x08142B, 0xF0A868, e * 7 / 8), tt);
            u32 *p = bb + y * W; for (int x = 0; x < W; x++) p[x] = c;
        }
        /* the glow round the orb, then the orb */
        int gs = 30 + e * 150 / 256;
        for (int y = MAX(cy - RG, 0); y < MIN(cy + RG, y0); y++) {
            int dy = y - cy, w2 = RG2 - dy * dy; if (w2 <= 0) continue;
            int hw = isqrt(w2);
            for (int x = MAX(cx - hw, 0); x < MIN(cx + hw, W); x++) {
                int dx = x - cx, w = (RG2 - dx * dx - dy * dy) * inv >> 16;
                w = w * w / 256 * gs / 256;
                bb[y * W + x] = mix(bb[y * W + x], 0xFFD9A0, w);
            }
        }
        for (int y = MAX(cy - R, 0); y < MIN(cy + R + 1, y0); y++) {
            int dy = y - cy, hw = isqrt(R * R - dy * dy);
            for (int x = cx - hw; x <= cx + hw; x++) {
                int d2 = (x - cx) * (x - cx) + dy * dy;
                bb[y * W + x] = mix(0xFFFFFF, 0xFFCF70, d2 * 256 / (R * R) * 3 / 4);
            }
        }
        /* the water */
        int wh = sea - y0;
        for (int y = y0; y < sea; y++) {
            int dd = y - y0;
            u32 base = mix(0x0F2C52, 0x040B18, dd * 256 / wh);
            base = mix(base, 0xB7855E, MAX(0, 30 - dd) * e / 130);
            u32 *p = bb + y * W; for (int x = 0; x < W; x++) p[x] = base;
            /* the orb's reflection, in broken strips */
            int rcy = 2 * y0 - cy, dy = y - rcy;
            int fade = 256 - dd * 190 / wh;
            if (e > 4 && dy > -R && dy < R && ((y + (int)t / 90) & 3) != 0) {
                int hw = isqrt(R * R - dy * dy), sh = tri(y * 5 + (int)t / 20, 4 + dd / 36);
                u32 c = mix(base, 0xFFE0A8, fade * 200 / 256);
                for (int x = cx + sh - hw; x <= cx + sh + hw; x++) if (x >= 0 && x < W) p[x] = c;
            }
            /* the path of light */
            if (e > 20 && ((y * 13 + (int)t / 50) % 7) < 3) {
                int half = R / 3 + ((y * 37 + (int)t / 70) % R) / 2 + dd / 14;
                int sh = tri(y * 3 + (int)t / 25, 5);
                u32 c = mix(base, 0xFFD9A0, fade * (60 + e / 3) / 256 / 2);
                for (int x = cx + sh - half; x <= cx + sh + half; x++) if (x >= 0 && x < W) p[x] = c;
            }
        }
        /* the horizon line */
        for (int x = 0; x < W; x++) bb[y0 * W + x] = mix(bb[y0 * W + x], 0xFFD9A0, e / 3 + 20 - MIN(ABS(x - cx) * 256 / W * 2, 20));
        /* ripples where the orb leaves the water */
        for (int i = 0; i < 3; i++) {
            int age = (int)t - 400 - i * 650;
            if (age < 0 || age >= 2400) continue;
            int rx = R + age * (W / 3) / 2400, ry = rx / 9 + 1, yc = y0 + ry + 6;
            int fd = 256 - age * 256 / 2400;
            for (int x = -rx; x <= rx; x++) {
                if (((x / 7) + i) % 5 == 0) continue;
                int yy = ry * isqrt(rx * rx - x * x) / rx;
                for (int s = -1; s <= 1; s += 2) {
                    int y = yc + s * yy, px = cx + x;
                    if (y < y0 + 1 || y >= sea || px < 0 || px >= W) continue;
                    bb[y * W + px] = mix(bb[y * W + px], 0xBFD8FF, fd * 110 / 256);
                }
            }
        }
        /* the black bar and its name */
        for (int y = sea; y < H; y++) { u32 *p = bb + y * W; for (int x = 0; x < W; x++) p[x] = 0; }
        g_text(bb, W, font, (W - 11 * 8) / 2, sea + (BH - 16) / 2, "openHorizon", 0xFFFFFF);

        /* to the screen, fading in at the start and out at the end */
        int br = t < 500 ? (int)(t * 256 / 500) : t > GDUR - 450 ? (int)((GDUR - t) * 256 / 450) : 256;
        for (int y = 0; y < H; y++) {
            u32 *s = bb + y * W, *d = fb + y * pitch;
            if (br >= 256) memcpy(d, s, (size_t)W * 4);
            else for (int x = 0; x < W; x++) {
                u32 c = s[x];
                d[x] = ((c & 0xFF00FF) * (u32)br >> 8 & 0xFF00FF) | ((c & 0x00FF00) * (u32)br >> 8 & 0x00FF00);
            }
        }
        pop(POP_DRAW);
    }
    for (int y = 0; y < H; y++) memset(fb + y * pitch, 0, (size_t)W * 4);
}

/* ---------------------------------------------------------------- text */
#define TDUR 3800
#define PW 80
#define HZ 29
#define TR 6
#define TCX 40

static u8 tpix(int x, int y, int e, int t) {
    int cy = HZ + TR + 3 + (HZ - 18 - (HZ + TR + 3)) * e / 256;
    int dx = x - TCX, dy = y - cy, d2 = dx * dx + dy * dy;
    if (y < HZ) {
        if (d2 <= TR * TR) return d2 * 4 > TR * TR * 3 ? YELLOW : WHITE;
        if (e > 50 && d2 <= (TR + 2) * (TR + 2)) return ((x + y) & 1) ? YELLOW : BROWN;
        if (e > 70 && d2 <= 4 * TR * TR && ((x + y) & 1)) return BROWN;
        int up = HZ - y;
        if (up < 6) return e < 50 ? BLUE : e > 200 && up < 3 ? LCYAN : LBLUE;
        if (up < 14) return e < 90 ? BLACK : BLUE;
        return e < 128 ? BLACK : BLUE;
    }
    if (y == HZ) return e > 60 ? LBLUE : BLUE;
    int dd = y - HZ;
    /* ripples */
    for (int i = 0; i < 3; i++) {
        int age = t - 400 - i * 650;
        if (age < 0 || age >= 2400) continue;
        int rx = TR + age * 30 / 2400, ry = rx / 6 + 1, yc = HZ + ry + 2;
        int u = dx * 256 / rx, v = (y - yc) * 256 / ry, r2 = (u * u + v * v) >> 8;
        if (r2 > 215 && r2 < 300 && ((x / 4 + i) % 4)) return age < 1400 ? LCYAN : CYAN;
    }
    int rcy = 2 * HZ - cy, ry = y - rcy;
    if (e > 4 && ry > -TR && ry < TR && ((y + t / 100) & 3)) {
        int hw = isqrt(TR * TR - ry * ry), sh = tri(y * 3 + t / 70, 4) / 4;
        if (ABS(dx - sh) <= hw) return e > 150 ? YELLOW : BROWN;
    }
    if (e > 20 && ABS(dx) <= 3 + dd / 5 && ((y * 7 + x * 3 + t / 90) % 5) == 0) return BROWN;
    return dd < 8 ? BLUE : (dd < 12 && ((x + y) & 1)) ? BLUE : BLACK;
}

void intro_text(void) {
    volatile u16 *vga = (volatile u16 *)0xB8000;
    inb(0x3DA); outb(0x3C0, 0x10); u8 mc = inb(0x3C1);        /* bright backgrounds instead of blinking */
    outb(0x3C0, mc & ~8); outb(0x3C0, 0x20);
    outb(0x3D4, 0x0A); outb(0x3D5, 0x20);                     /* no cursor */
    u32 t0 = time_ms(), last = 0;
    static const char name[] = "openHorizon";
    for (;;) {
        u32 t = time_ms() - t0;
        if (t >= TDUR || key_peek(NULL)) break;
        if (t && t - last < 45) { hlt(); pop(POP_IDLE); continue; }
        last = t;
        int e = rise(t, 500, 2500);
        for (int r = 0; r < 24; r++) for (int c = 0; c < PW; c++) {
            u8 a = tpix(c, 2 * r, e, (int)t), b = tpix(c, 2 * r + 1, e, (int)t);
            vga[r * PW + c] = a == b ? (u16)(' ' | (a << 4) << 8) : (u16)(0xDF | (a | b << 4) << 8);
        }
        for (int c = 0; c < PW; c++) vga[24 * PW + c] = (u16)(' ' | 0x00 << 8);
        for (int i = 0; i < 11; i++) vga[24 * PW + (PW - 11) / 2 + i] = (u16)((u8)name[i] | 0x0F << 8);
        pop(POP_DRAW);
    }
    inb(0x3DA); outb(0x3C0, 0x10); outb(0x3C0, mc | 8); outb(0x3C0, 0x20);
    outb(0x3D4, 0x0A); outb(0x3D5, 13);
    con_redraw();
}
