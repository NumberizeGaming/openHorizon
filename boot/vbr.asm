; =====================================================================
;  HorizonOS 2.0 - the Sakura boot sector (sector 0 of a HorizonOS partition)
;
;  A FAT32 boot sector: the Sakura Installer fills in the BPB (offsets
;  0x0B-0x59). The BIOS, or a boot menu, loads it to 0000:7C00. It moves
;  itself to 0000:0600, then loads the HorizonOS hard-disk loader (boot.asm
;  built with -DHDD: 8 sectors at sector 32 of the partition) to 7C00 and
;  starts it with DL = the drive and EBX = where the partition starts.
;  The partition start comes from the BPB's "hidden sectors" (0x1C).
;
;  Build: nasm -f bin vbr.asm   (openHorizon: -DLOADER_COUNT=12 -DOPENHORIZON)
; =====================================================================
bits 16
org 0x0600

LOADER_AT       equ 32                  ; partition sector of the loader
%ifndef LOADER_COUNT
%define LOADER_COUNT 8                  ; openHorizon's loader is 12 (-DLOADER_COUNT=12)
%endif

        jmp     short code
        nop
        db      "SAKURA  "              ; OEM name
        times 0x5A - ($ - $$) db 0      ; the BPB (written by the installer)

code:   cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7C00
        sti
        cld
        mov     si, 0x7C00              ; move out of the way of the loader
        mov     di, 0x0600
        mov     cx, 256
        rep     movsw
        jmp     0x0000:moved
moved:  mov     [drive], dl
        mov     eax, [0x0600 + 0x1C]    ; hidden sectors = partition start
        add     eax, LOADER_AT
        mov     [dap_lba], eax
        mov     di, 3
.try:   mov     si, dap
        mov     ah, 0x42
        mov     dl, [drive]
        int     0x13
        jnc     .ok
        xor     ah, ah
        mov     dl, [drive]
        int     0x13
        dec     di
        jnz     .try
        mov     si, msg_err
.p:     lodsb
        test    al, al
        jz      .h
        mov     ah, 0x0E
        mov     bx, 7
        int     0x10
        jmp     .p
.h:     cli
        hlt
        jmp     .h
.ok:    cmp     dword [0x7C02], "SKRA"  ; is it really the HorizonOS loader?
        jne     .bad
        mov     ebx, [0x0600 + 0x1C]
        mov     dl, [drive]
        jmp     0x0000:0x7C00
.bad:   mov     si, msg_bad
        jmp     .p

drive:          db 0x80
dap:            db 0x10, 0
                dw LOADER_COUNT
                dw 0x7C00, 0
dap_lba:        dd 0, 0
%ifdef OPENHORIZON
msg_err:        db 13, 10, "openHorizon: can't read this disk.", 0
msg_bad:        db 13, 10, "openHorizon isn't on this partition any more.", 0
%else
msg_err:        db 13, 10, "HorizonOS: can't read this disk.", 0
msg_bad:        db 13, 10, "HorizonOS isn't on this partition any more.", 0
%endif

        times 510 - ($ - $$) db 0
        dw      0xAA55
