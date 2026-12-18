/* openHorizon - drives: disks (what's on them), format (a fresh FAT32 drive)
   and install (Sakura, in text: puts openHorizon on a hard-disk partition).

   An installed partition is an ordinary FAT32 drive with openHorizon in its
   reserved sectors:
     sector 0        the Sakura boot sector (boot/vbr.asm) with the FAT32 BPB
     sectors 1, 6, 7 FAT32's FSInfo and backup boot sector
     sectors 32-43   the loader (boot/boot.asm built with -DHDD)
     sectors 48-     the kernel, copied from the CD it started from
     sector 4096-    the FATs, then your files
   The disk's first sectors get the Sakura boot menu (boot/mbr.asm). */
#include "oh.h"

extern const u8 g_sakura_mbr[], g_sakura_mbr_end[];
extern const u8 g_sakura_vbr[], g_sakura_loader[];

#define LOADER_AT  32u
#define LOADER_N   12u
#define KERNEL_AT  48u
#define RESERVED   4096u                      /* 2 MB: room for openHorizon to grow */
#define MIN_INSTALL (64u * 2048u)             /* 64 MB */
#define MIN_FAT32  (40u * 2048u)              /* below this FAT32 has too few clusters */
#define CHUNK      64u

#define C_ERR  A(LRED, BLACK)
#define C_OK   A(LGREEN, BLACK)
#define C_DIM  A(DGRAY, BLACK)
#define C_HEAD A(YELLOW, BLACK)
#define C_KEY  A(LCYAN, BLACK)
#define C_PINK A(LMAGENTA, BLACK)

static const char *type_name(u8 t) {
    switch (t) {
    case 0x07: return "NTFS (Windows)";
    case 0x27: return "Windows recovery";
    case 0x83: return "Linux";
    case 0x82: return "Linux swap";
    case 0x0B: case 0x0C: return "FAT32";
    case 0x06: case 0x0E: case 0x04: return "FAT16";
    case 0x01: return "FAT12";
    case 0x05: case 0x0F: return "extended";
    case 0xEE: return "GPT";
    }
    return "other";
}
static void sz(u64 sectors, char *out) { size_str(sectors * 512, out); }

/* the hard disks we may write to: not CDs, 512-byte sectors */
static int writable_disks(struct disk **out, int max) {
    int n = 0;
    for (int i = 0; i < disk_count() && n < max; i++) {
        struct disk *d = disk_get(i);
        if (d && !d->cd && !d->ram && d->sector == 512 && d->sectors) out[n++] = d;
    }
    return n;
}

/* ---------------------------------------------------------------- disks */
void cmd_disks(const char *a) {
    (void)a;
    struct disk *ds[8]; int n = writable_disks(ds, 8);
    for (int i = 0; i < disk_count(); i++) { struct disk *d = disk_get(i); if (d && d->cd) { con_cprintf(C_DIM, "  CD     %s (read-only)\n", d->name); } }
    if (!n) { con_cprintf(C_DIM, "  No hard disks or USB drives.\n"); return; }
    for (int i = 0; i < n; i++) {
        struct disk *d = ds[i];
        char s[24]; sz(d->sectors, s);
        con_cprintf(C_HEAD, "  Disk %d", i + 1);
        con_printf("  %s, %s%s%s\n", d->name, s, d->model[0] ? ", " : "", d->model);
        u8 b[512];
        if (!disk_read(d, 0, 1, b)) { con_cprintf(C_ERR, "         can't be read\n"); continue; }
        if (fat_probe(b)) { con_cprintf(C_DIM, "         one FAT drive, no partition table\n"); continue; }
        if (b[510] != 0x55 || b[511] != 0xAA) { con_cprintf(C_DIM, "         empty: no partition table\n"); continue; }
        if (b[446 + 4] == 0xEE) { con_cprintf(C_DIM, "         GPT partitions (openHorizon reads FAT ones)\n"); continue; }
        for (int k = 0; k < 4; k++) {
            u8 *e = b + 446 + k * 16;
            if (!e[4]) continue;
            sz(*(u32 *)(e + 12), s);
            con_printf("         %d: %-16s %10s%s\n", k + 1, type_name(e[4]), s, e[0] & 0x80 ? "  (starts the PC)" : "");
        }
    }
}

/* ---------------------------------------------------------------- FAT32 */
struct fat32 { u32 start, size, spc, fatsz, rsvd; };

static void plan(struct fat32 *f, u32 start, u32 size, u32 rsvd) {
    f->start = start; f->size = size; f->rsvd = rsvd;
    f->spc = size <= 532480u ? 1 : size <= 16777216u ? 8 : size <= 33554432u ? 16 : size <= 67108864u ? 32 : 64;
    u32 t1 = size - rsvd, t2 = (256 * f->spc + 2) / 2;
    f->fatsz = (t1 + t2 - 1) / t2;
}

static void bar(u32 done, u32 total) {
    int w = 40, fill = total ? (int)((u64)done * w / total) : w;
    con_write("\r  [");
    u8 old = g_attr; g_attr = A(LMAGENTA, BLACK);
    for (int i = 0; i < w; i++) con_putc(i < fill ? (char)0xDB : (char)0xB0);
    g_attr = old;
    con_printf("] %3u%%", total ? (u32)((u64)done * 100 / total) : 100);
}

/* write a FAT32 file system; boot = the boot sector to start from (its BPB is filled in) */
static bool fat32_write(struct disk *d, const struct fat32 *f, const u8 *boot, const char *label, bool show) {
    u8 *zero = kzalloc(CHUNK * 512);
    if (!zero) { con_cprintf(C_ERR, "Not enough memory.\n"); return false; }
    u32 total = 2 * f->fatsz + f->spc, done = 0;
    bool ok = true;
    for (u32 s = 0; s < 40 && ok; s += 8) ok = disk_write(d, f->start + s, 8, zero);   /* the boot area */
    for (u32 s = 0; s < total && ok; ) {
        u32 n = MIN(CHUNK, total - s);
        ok = disk_write(d, f->start + f->rsvd + s, n, zero);
        s += n; done = s;
        if (show && (s % (CHUNK * 32) == 0 || s == total)) bar(done, total);
    }
    if (show) con_putc('\n');
    u8 b[512];
    if (ok) {
        memset(b, 0, 512);
        *(u32 *)b = 0x0FFFFFF8; *(u32 *)(b + 4) = 0x0FFFFFFF; *(u32 *)(b + 8) = 0x0FFFFFFF;
        ok = disk_write(d, f->start + f->rsvd, 1, b) && disk_write(d, f->start + f->rsvd + f->fatsz, 1, b);
    }
    if (ok) {
        memcpy(b, boot, 512);
        *(u16 *)(b + 0x0B) = 512; b[0x0D] = (u8)f->spc; *(u16 *)(b + 0x0E) = (u16)f->rsvd; b[0x10] = 2;
        *(u16 *)(b + 0x11) = 0; *(u16 *)(b + 0x13) = 0; b[0x15] = 0xF8; *(u16 *)(b + 0x16) = 0;
        *(u16 *)(b + 0x18) = 63; *(u16 *)(b + 0x1A) = 255; *(u32 *)(b + 0x1C) = f->start; *(u32 *)(b + 0x20) = f->size;
        *(u32 *)(b + 0x24) = f->fatsz; *(u16 *)(b + 0x28) = 0; *(u16 *)(b + 0x2A) = 0; *(u32 *)(b + 0x2C) = 2;
        *(u16 *)(b + 0x30) = 1; *(u16 *)(b + 0x32) = 6; memset(b + 0x34, 0, 12);
        b[0x40] = 0x80; b[0x41] = 0; b[0x42] = 0x29; *(u32 *)(b + 0x43) = time_ms() * 2246822519u + 2026;
        char lab[12]; memset(lab, ' ', 11); lab[11] = 0;
        for (int i = 0; i < 11 && label[i]; i++) lab[i] = (char)toupper(label[i]);
        memcpy(b + 0x47, lab, 11); memcpy(b + 0x52, "FAT32   ", 8);
        b[510] = 0x55; b[511] = 0xAA;
        ok = disk_write(d, f->start, 1, b) && disk_write(d, f->start + 6, 1, b);
    }
    if (ok) {
        memset(b, 0, 512);
        *(u32 *)b = 0x41615252; *(u32 *)(b + 484) = 0x61417272;
        *(u32 *)(b + 488) = 0xFFFFFFFF; *(u32 *)(b + 492) = 3; *(u32 *)(b + 508) = 0xAA550000;
        ok = disk_write(d, f->start + 1, 1, b) && disk_write(d, f->start + 7, 1, b);
    }
    kfree(zero);
    if (!ok) con_cprintf(C_ERR, "The drive wouldn't let openHorizon write to it.\n");
    return ok;
}

/* a plain boot sector for drives that aren't for starting the PC */
static const u8 *plain_boot(void) {
    static u8 b[512];
    memset(b, 0, 512);
    b[0] = 0xEB; b[1] = 0x58; b[2] = 0x90; memcpy(b + 3, "OPENHZN ", 8);
    static const u8 code[] = { 0xFA, 0xF4, 0xEB, 0xFD };                 /* cli; hlt; jmp $-1 */
    memcpy(b + 0x5A, code, sizeof code);
    return b;
}

/* point a drive letter's folder at the new file system */
static void remount(struct fnode *root, struct disk *d, u32 lba, const char *label) {
    struct fsvol *nv = fat_mount(d, lba);
    if (!nv) return;
    struct fsvol *old = root->vol;
    for (int i = 0; i < 8; i++) if (d->vols[i] == old) d->vols[i] = nv;
    old->readonly = true;
    root->vol = nv; nv->root = root;
    root->child = NULL; root->loaded = false; root->clus = 0; root->disk_size = nv->rootsize;
    char name[64]; snprintf(name, sizeof name, "Disk %s (FAT32)", label);
    strlcpy(root->name, name, sizeof root->name);
}

/* format C: [label] */
void cmd_format(const char *a) {
    char drv[8] = "", label[16] = "";
    while (*a == ' ') a++;
    int i = 0; while (*a && *a != ' ' && i < 7) drv[i++] = *a++; drv[i] = 0;
    while (*a == ' ') a++;
    i = 0; while (*a && i < 11) { label[i++] = *a == ' ' ? '_' : *a; a++; } label[i] = 0;
    if (!label[0]) strcpy(label, "OPENHORIZON");
    if (strlen(drv) != 2 || drv[1] != ':' || !isalpha(drv[0])) { con_cprintf(C_ERR, "usage: format C: [label]   (type drives to see the letters)\n"); return; }
    char L = (char)toupper(drv[0]);
    if (L == 'R') { con_cprintf(C_ERR, "format: R: is the RAM disk; del what you don't want instead\n"); return; }
    struct fnode *root = NULL, *dr = fs_drives_dir();
    for (struct fnode *v = dr ? dr->child : NULL; v; v = v->next) if (v->vol && drive_letter(v) == L) root = v;
    if (!root) { con_cprintf(C_ERR, "format: there is no drive %c:\n", L); return; }
    struct fsvol *v = root->vol;
    struct disk *d = v->disk;
    if (v->kind != 1) { con_cprintf(C_ERR, "format: %c: is a CD\n", L); return; }   /* 1: FAT */
    if (d->cd || d->sector != 512) { con_cprintf(C_ERR, "format: %c: can't be written to\n", L); return; }
    /* how big is it? its partition table entry, or the whole disk */
    u32 start = (u32)v->lba0, size = 0;
    u8 b[512];
    if (start && disk_read(d, 0, 1, b) && b[510] == 0x55)
        for (int k = 0; k < 4; k++) if (*(u32 *)(b + 446 + k * 16 + 8) == start) size = *(u32 *)(b + 446 + k * 16 + 12);
    if (!start) size = d->sectors > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)d->sectors;
    if (!size) { con_cprintf(C_ERR, "format: can't tell how big %c: is\n", L); return; }
    if (size < MIN_FAT32) { con_cprintf(C_ERR, "format: %c: is too small for FAT32 (it needs 40 MB)\n", L); return; }
    char s[24]; sz(size, s);
    con_cprintf(C_HEAD, "Format %c: (%s, %s) as FAT32, called %s.\n", L, root->name, s, label);
    if (!con_ask("Everything on it will be erased. Go ahead?")) return;
    struct fat32 f; plan(&f, start, size, 32);
    if (!fat32_write(d, &f, plain_boot(), label, true)) return;
    if (start) {                                              /* it's FAT32 now: say so in the table */
        if (disk_read(d, 0, 1, b)) {
            for (int k = 0; k < 4; k++) if (*(u32 *)(b + 446 + k * 16 + 8) == start) b[446 + k * 16 + 4] = 0x0C;
            disk_write(d, 0, 1, b);
        }
    }
    remount(root, d, start, label);
    con_cprintf(C_OK, "Done: %c: is an empty FAT32 drive.\n", L);
}

/* ---------------------------------------------------------------- install */
struct place { int kind, slot; u32 start, size; };
enum { K_PART, K_FREE, K_WHOLE };

static int ask_number(const char *q, int max) {
    char line[16];
    for (;;) {
        con_readline(q, line, sizeof line);
        if (!line[0] || line[0] == 'q' || line[0] == 'Q') return 0;
        int n = atoi(line);
        if (n >= 1 && n <= max) return n;
        con_cprintf(C_ERR, "Type a number from 1 to %d, or Enter to stop.\n", max);
    }
}

/* the kernel that's running, read back from the CD (or the partition) it came from */
static u8 *read_kernel(u32 *ksec) {
    u32 bytes = g_boot->kernel_size;
    *ksec = (bytes + 511) / 512;
    u8 *k = kmalloc(*ksec * 512 + 2048);
    if (!k) return NULL;
    for (int i = 0; i < disk_count(); i++) {
        struct disk *d = disk_get(i);
        if (d && d->cd && disk_read(d, 27, (bytes + 2047) / 2048, k)) return k;   /* loader at 24, 3 sectors */
    }
    for (int i = 0; i < disk_count(); i++) {
        struct disk *d = disk_get(i);
        u8 b[512], v[512];
        if (!d || d->cd || d->sector != 512 || d->bios != (u8)g_boot->boot_drive || !disk_read(d, 0, 1, b)) continue;
        for (int p = 0; p < 4; p++) {
            u32 st = *(u32 *)(b + 446 + p * 16 + 8);
            if (st && disk_read(d, st, 1, v) && !memcmp(v + 3, "SAKURA  ", 8) && disk_read(d, st + KERNEL_AT, *ksec, k)) return k;
        }
    }
    kfree(k);
    return NULL;
}

void cmd_install(const char *a) {
    (void)a;
    con_cprintf(C_PINK, "\n  * . * Sakura * . *\n");
    con_cprintf(C_HEAD, "  Install %s %s on a hard disk\n\n", OS_NAME, OS_VERSION);
    struct disk *ds[8]; int nd = writable_disks(ds, 8);
    if (!nd) { con_cprintf(C_ERR, "There's no hard disk to install on.\n"); return; }
    for (int i = 0; i < nd; i++) { char s[24]; sz(ds[i]->sectors, s); con_printf("  %d. %s, %s\n", i + 1, ds[i]->name, s); }
    int pick = ask_number("Which disk? (Enter stops) ", nd);
    if (!pick) return;
    struct disk *d = ds[pick - 1];
    u8 b[512];
    if (!disk_read(d, 0, 1, b)) { con_cprintf(C_ERR, "That disk can't be read.\n"); return; }
    u32 total = d->sectors > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)d->sectors;
    bool table = b[510] == 0x55 && b[511] == 0xAA && !fat_probe(b);
    if (table && b[446 + 4] == 0xEE) { con_cprintf(C_ERR, "That disk uses GPT. Sakura installs on MBR disks only.\n"); return; }
    struct place pl[8]; int np = 0;
    char s[24];
    if (table) {
        u32 us[4], ue[4]; int nu = 0, freeslot = -1;
        for (int k = 0; k < 4; k++) {
            u8 *e = b + 446 + k * 16;
            u32 st = *(u32 *)(e + 8), n = *(u32 *)(e + 12);
            if (!e[4] || !n) { if (freeslot < 0) freeslot = k; continue; }
            us[nu] = st; ue[nu] = st + n; nu++;
            if (e[4] == 0x05 || e[4] == 0x0F || n < MIN_INSTALL) continue;
            sz(n, s);
            pl[np] = (struct place){ K_PART, k, st, n };
            con_printf("  %d. Partition %d: %s, %s  (erase it)\n", ++np, k + 1, type_name(e[4]), s);
        }
        if (freeslot >= 0) {
            for (int i = 0; i < nu; i++) for (int k = i + 1; k < nu; k++)
                if (us[k] < us[i]) { u32 t1 = us[i], t2 = ue[i]; us[i] = us[k]; ue[i] = ue[k]; us[k] = t1; ue[k] = t2; }
            u32 pos = 2048;
            for (int i = 0; i <= nu && np < 7; i++) {
                u32 end = i < nu ? us[i] : total;
                if (end > pos && end - pos >= MIN_INSTALL) {
                    sz(end - pos, s);
                    pl[np] = (struct place){ K_FREE, freeslot, pos, end - pos };
                    con_printf("  %d. Free space: %s  (a new partition)\n", ++np, s);
                }
                if (i < nu && ue[i] > pos) pos = (ue[i] + 2047) / 2048 * 2048;
            }
        }
    }
    sz(total - 2048, s);
    pl[np] = (struct place){ K_WHOLE, 0, 2048, total - 2048 };
    con_printf("  %d. The whole disk: %s  (%s)\n", ++np, s, table ? "erase every partition" : "it's empty");
    pick = ask_number("Where? (Enter stops) ", np);
    if (!pick) return;
    struct place *p = &pl[pick - 1];
    sz(p->size, s);
    con_cprintf(C_HEAD, "\nopenHorizon goes on a new %s FAT32 drive called OPENHORIZON.\n", s);
    if (p->kind != K_FREE) {
        con_cprintf(C_ERR, p->kind == K_WHOLE ? "Everything on this disk will be erased.\n" : "Everything on that partition will be erased.\n");
        char line[16];
        con_readline("Type ERASE to go ahead: ", line, sizeof line);
        if (strcmp(line, "ERASE")) { con_cprintf(C_DIM, "Stopped. Nothing was changed.\n"); return; }
    } else if (!con_ask("Go ahead?")) return;
    bool menu = con_ask("Add the Sakura boot menu (pick a system when the PC starts)?");

    con_cprintf(C_DIM, "Reading openHorizon from the CD...\n");
    u32 ksec;
    u8 *kern = read_kernel(&ksec);
    if (!kern) { con_cprintf(C_ERR, "Can't find the CD openHorizon started from.\n"); return; }
    if (KERNEL_AT + ksec > RESERVED) { con_cprintf(C_ERR, "openHorizon is too big for its room.\n"); kfree(kern); return; }

    /* the partition table */
    con_cprintf(C_DIM, "Writing the partition table...\n");
    int slot = p->slot;
    bool fresh = p->kind == K_WHOLE || !table;
    if (fresh) { memset(b, 0, 512); *(u32 *)(b + 440) = time_ms() * 2654435761u | 1; slot = 0; }
    for (int k = 0; k < 4; k++) b[446 + k * 16] = 0;
    u8 *e = b + 446 + slot * 16;
    e[0] = 0x80; e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF; e[4] = 0x0C; e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
    *(u32 *)(e + 8) = p->start; *(u32 *)(e + 12) = p->size;
    b[510] = 0x55; b[511] = 0xAA;
    if (fresh) memcpy(b, g_sakura_mbr, 440);
    if (!disk_write(d, 0, 1, b)) { con_cprintf(C_ERR, "The disk wouldn't let openHorizon write to it.\n"); kfree(kern); return; }

    con_cprintf(C_DIM, "Making the FAT32 drive...\n");
    struct fat32 f; plan(&f, p->start, p->size, RESERVED);
    if (!fat32_write(d, &f, g_sakura_vbr, "OPENHORIZON", true)) { kfree(kern); return; }

    con_cprintf(C_DIM, "Copying openHorizon...\n");
    u8 *l = kmalloc(LOADER_N * 512);
    bool ok = l != NULL;
    if (ok) {
        memcpy(l, g_sakura_loader, LOADER_N * 512);
        ok = !memcmp(l + 2, "SKRA", 4);
        if (ok) { *(u16 *)(l + 6) = (u16)ksec; ok = disk_write(d, p->start + LOADER_AT, LOADER_N, l); }
        kfree(l);
    }
    for (u32 k = 0; k < ksec && ok; ) {
        u32 n = MIN(CHUNK, ksec - k);
        ok = disk_write(d, p->start + KERNEL_AT + k, n, kern + k * 512);
        k += n; bar(k, ksec);
    }
    con_putc('\n');
    con_cprintf(C_DIM, "Checking the copy...\n");
    u8 *chk = ok ? kmalloc(CHUNK * 512) : NULL;
    for (u32 k = 0; k < ksec && ok && chk; ) {
        u32 n = MIN(CHUNK, ksec - k);
        ok = disk_read(d, p->start + KERNEL_AT + k, n, chk) && !memcmp(chk, kern + k * 512, n * 512);
        k += n;
    }
    kfree(chk); kfree(kern);
    if (!ok) { con_cprintf(C_ERR, "Writing openHorizon failed, or the copy doesn't match. The disk may be failing.\n"); return; }

    if (menu || fresh) {
        u32 first = 0xFFFFFFFF, mlen = (u32)(g_sakura_mbr_end - g_sakura_mbr);
        if (disk_read(d, 0, 1, b))
            for (int k = 0; k < 4; k++) { u32 st = *(u32 *)(b + 446 + k * 16 + 8); if (b[446 + k * 16 + 4] && st && st < first) first = st; }
        if (first >= mlen / 512) {
            u8 *m = kmalloc(mlen);
            if (m) {
                memcpy(m, g_sakura_mbr, mlen);
                for (u32 i = 512; i + 5 <= mlen; i++) if (!memcmp(m + i, "HZPT", 4)) { m[i + 4] = (u8)slot; break; }
                memcpy(m + 440, b + 440, 72);                 /* the disk's signature and table */
                ok = disk_write(d, 0, mlen / 512, m);
                kfree(m);
            }
        }
    }
    for (int k = 0; k < 8; k++) if (d->vols[k]) d->vols[k]->readonly = true;   /* out of date now */
    con_cprintf(C_OK, "\nopenHorizon is installed!");
    con_write(" Take out the CD and type ");
    con_cprintf(C_KEY, "reboot");
    con_write(".\n");
}
