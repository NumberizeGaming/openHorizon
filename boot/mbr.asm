; =====================================================================
;  HorizonOS 2.0 - the Sakura boot menu (the disk's master boot record)
;
;  Sector 0 (the first 440 bytes only: the disk signature and the
;  partition table stay as they are) moves itself to 0000:0600 and loads
;  the menu, sectors 1-6 of the disk, to 0000:0800.
;
;  The menu lists the partitions it can start:
;    - HorizonOS (the installer writes which one into horizon_part)
;    - Microsoft OS: a partition whose boot sector starts Windows' boot
;      manager, the file bootmgr (or NTLDR, the one before it)
;    - Linux, and other partitions by their type
;  Up, Down and Enter pick one, or 1-4; after 5 seconds it starts HorizonOS.
;  It loads that partition's boot sector to 7C00 and jumps to it with
;  DL = the drive and DS:SI = its partition table entry, as PC boot
;  sectors expect.
;
;  Build: nasm -f bin mbr.asm   (512 + 3072 bytes; -DOPENHORIZON for openHorizon)
; =====================================================================
bits 16
org 0x0600

TABLE           equ 0x0600 + 446
MENU            equ 0x0800
MENU_SECTORS    equ 6
PEEK            equ 0x2000              ; where partitions' boot sectors are read to look at them

; ---- colours (bright backgrounds are switched on)
C_SCREEN        equ 0x57                ; grey on purple
C_BAR           equ 0xDF                ; white on pink
C_BOX           equ 0xF0                ; black on white
C_BORDER        equ 0xFD                ; pink on white
C_HEAD          equ 0xF5                ; purple on white
C_SEL           equ 0xDF                ; white on pink
C_DIM           equ 0xF8                ; grey on white
C_SHADOW        equ 0x05                ; (a darker purple)
C_HINT          equ 0x5F                ; white on purple
C_COUNT         equ 0x5D                ; pink on purple

BOX_X           equ 18
BOX_Y           equ 6
BOX_W           equ 44
BOX_H           equ 13

; ------------------------------------------------------------ sector 0
        cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7C00
        sti
        cld
        mov     si, 0x7C00
        mov     di, 0x0600
        mov     cx, 256
        rep     movsw
        jmp     0x0000:go
go:     mov     [drive], dl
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
        mov     si, msg_read
        call    tty
.h:     cli
        hlt
        jmp     .h
.ok:    jmp     menu

tty:    lodsb                           ; SI = message, plain BIOS text
        test    al, al
        jz      .d
        mov     ah, 0x0E
        mov     bx, 7
        int     0x10
        jmp     tty
.d:     ret

drive:          db 0x80
dap:            db 0x10, 0
                dw MENU_SECTORS
                dw MENU, 0
                dd 1, 0
msg_read:       db "Sakura: can't read the boot menu.", 0

        times 440 - ($ - $$) db 0       ; disk signature and partition table follow
        times 510 - ($ - $$) db 0
        dw      0xAA55

; ------------------------------------------------------------ sectors 1-6: the menu
menu:
        mov     ax, 0x0003              ; 80x25 colour text, cleared
        int     0x10
        mov     ax, 0x1003              ; bright backgrounds, not blinking text
        xor     bx, bx
        int     0x10
        mov     ah, 0x01                ; no blinking cursor
        mov     cx, 0x2000
        int     0x10

        ; which partitions can we offer, and what are they?
        xor     bx, bx                  ; table index
.scan:  mov     si, bx
        shl     si, 4
        mov     al, [TABLE + si + 4]    ; type
        test    al, al
        jz      .next
        cmp     al, 0x05                ; extended partitions hold others: skip
        je      .next
        cmp     al, 0x0F
        je      .next
        cmp     al, 0x85
        je      .next
        movzx   di, byte [count]
        mov     [list + di], bl
        call    identify                ; -> kinds[di]
        inc     byte [count]
.next:  inc     bx
        cmp     bx, 4
        jb      .scan

        ; start on HorizonOS, or else the active partition, or else the first
        mov     byte [sel], 0
        xor     di, di
        movzx   cx, byte [count]
.def:   cmp     di, cx
        jae     .go
        mov     bl, [list + di]
        cmp     bl, [horizon_part]
        je      .found
        movzx   si, bl
        shl     si, 4
        test    byte [TABLE + si], 0x80
        jz      .defn
        mov     ax, di
        mov     [sel], al
.defn:  inc     di
        jmp     .def
.found: mov     ax, di
        mov     [sel], al
.go:    mov     eax, [0x046C]           ; BIOS ticks (18.2 a second)
        mov     [t0], eax
        mov     byte [waiting], 1
        mov     ax, 0xB800
        mov     es, ax

.draw:  call    draw
.wait:  mov     ah, 0x01                ; a key?
        int     0x16
        jnz     .key
        cmp     byte [waiting], 0
        je      .wait
        mov     eax, [0x046C]
        sub     eax, [t0]
        cmp     eax, 91                 ; 5 seconds
        jae     boot_sel
        mov     ecx, 91
        sub     ecx, eax
        imul    ecx, 10
        mov     eax, ecx
        xor     edx, edx
        mov     ecx, 182
        div     ecx
        inc     ax                      ; seconds left, 1-5
        cmp     al, [secs]
        je      .wait
        mov     [secs], al
        call    draw
        jmp     .wait
.key:   xor     ah, ah
        int     0x16
        mov     byte [waiting], 0       ; any key stops the countdown
        cmp     ah, 0x48                ; Up
        jne     .k1
        cmp     byte [sel], 0
        je      .draw
        dec     byte [sel]
        jmp     .draw
.k1:    cmp     ah, 0x50                ; Down
        jne     .k2
        mov     al, [sel]
        inc     al
        cmp     al, [count]
        jae     .draw
        mov     [sel], al
        jmp     .draw
.k2:    cmp     al, 13                  ; Enter
        je      boot_sel
        sub     al, '1'                 ; 1-4
        cmp     al, [count]
        jae     .draw
        mov     [sel], al
        jmp     boot_sel

; ---- what is partition BL (list slot DI)? HorizonOS, a Microsoft OS, Linux...
identify:
        pusha
        mov     byte [kinds + di], K_OTHER
        cmp     bl, [horizon_part]
        jne     .notus
        mov     byte [kinds + di], K_HOS
        jmp     .d
.notus: movzx   si, bl
        shl     si, 4
        mov     al, [TABLE + si + 4]
        mov     ah, K_LINUX
        cmp     al, 0x83
        je      .set
        mov     ah, K_FAT
        cmp     al, 0x0B
        je      .set
        cmp     al, 0x0C
        je      .set
        cmp     al, 0x0E
        je      .set
        cmp     al, 0x06
        je      .set
        mov     ah, K_NTFS
        cmp     al, 0x07
        je      .set
        mov     ah, K_OTHER
.set:   mov     [kinds + di], ah
        ; does its boot sector start Windows' boot manager (bootmgr) or NTLDR?
        mov     eax, [TABLE + si + 8]
        mov     [pdap_lba], eax
        push    di
        mov     si, pdap
        mov     ah, 0x42
        mov     dl, [drive]
        int     0x13
        pop     di
        jc      .d
        cmp     word [PEEK + 510], 0xAA55
        jne     .d
        mov     si, s_bootmgr
        call    seek
        jc      .ms
        mov     si, s_ntldr
        call    seek
        jnc     .d
.ms:    mov     byte [kinds + di], K_MS
.d:     popa
        ret

; carry set if the 512 bytes at PEEK hold the string at SI (upper case, 7 or 5 letters, 0-ended)
seek:   pusha
        xor     bx, bx
.at:    cmp     bx, 512 - 8
        jae     .no
        push    si
        lea     di, [PEEK + bx]
.c:     mov     al, [si]
        test    al, al
        jz      .yes
        cmp     al, [di]
        jne     .n
        inc     si
        inc     di
        jmp     .c
.n:     pop     si
        inc     bx
        jmp     .at
.yes:   pop     si
        popa
        stc
        ret
.no:    popa
        clc
        ret

; ---- start the chosen partition
boot_sel:
        cmp     byte [count], 0
        je      menu.draw
        movzx   di, byte [sel]
        movzx   si, byte [list + di]
        shl     si, 4
        add     si, TABLE
        mov     [entry], si
        mov     eax, [si + 8]
        mov     [bdap_lba], eax
        mov     si, bdap
        mov     ah, 0x42
        mov     dl, [drive]
        int     0x13
        jc      .fail
        cmp     word [0x7DFE], 0xAA55
        jne     .fail
        mov     ax, 0x0003
        int     0x10
        mov     si, [entry]
        mov     dl, [drive]
        jmp     0x0000:0x7C00
.fail:  mov     byte [failed], 1
        mov     byte [waiting], 0
        jmp     menu.draw

; ---- the screen
; put SI (a message) at row DH, column DL, colour BL
puts:   pusha
        movzx   ax, dh
        imul    ax, 160
        movzx   di, dl
        shl     di, 1
        add     di, ax
.l:     lodsb
        test    al, al
        jz      .d
        mov     ah, bl
        stosw
        jmp     .l
.d:     popa
        ret

; CX characters AL in colour BL at row DH, column DL
rep_at: pusha
        push    ax
        movzx   ax, dh
        imul    ax, 160
        movzx   di, dl
        shl     di, 1
        add     di, ax
        pop     ax
        mov     ah, bl
        rep     stosw
        popa
        ret

; SI centred in the box, at row DH
centre: pusha
        push    si
        xor     cx, cx
.n:     lodsb
        test    al, al
        jz      .e
        inc     cx
        jmp     .n
.e:     pop     si
        mov     dl, BOX_X + BOX_W / 2
        shr     cx, 1
        sub     dl, cl
        call    puts
        popa
        ret

draw:   pusha
        ; the screen, with a bar on top
        mov     dx, 0x0000
        mov     al, ' '
        mov     bl, C_SCREEN
        mov     cx, 2000
        call    rep_at
        mov     bl, C_BAR
        mov     cx, 80
        call    rep_at
        mov     si, s_bar
        mov     dx, 0x0002
        call    puts
        mov     si, s_bar2
        mov     dx, 0x003D
        call    puts
        ; the box, its shadow and its border
        mov     dh, BOX_Y + 1
.sh:    mov     dl, BOX_X + 2
        mov     bl, C_SHADOW
        mov     al, ' '
        mov     cx, BOX_W
        call    rep_at
        inc     dh
        cmp     dh, BOX_Y + BOX_H + 1
        jb      .sh
        mov     dh, BOX_Y
.bx:    mov     dl, BOX_X
        mov     bl, C_BOX
        mov     al, ' '
        mov     cx, BOX_W
        call    rep_at
        inc     dh
        cmp     dh, BOX_Y + BOX_H
        jb      .bx
        mov     bl, C_BORDER
        mov     dh, BOX_Y
        mov     dl, BOX_X
        mov     al, 0xC9                ; the double line around it
        mov     cx, 1
        call    rep_at
        mov     dl, BOX_X + 1
        mov     al, 0xCD
        mov     cx, BOX_W - 2
        call    rep_at
        mov     dl, BOX_X + BOX_W - 1
        mov     al, 0xBB
        mov     cx, 1
        call    rep_at
        mov     dh, BOX_Y + BOX_H - 1
        mov     dl, BOX_X
        mov     al, 0xC8
        call    rep_at
        mov     dl, BOX_X + 1
        mov     al, 0xCD
        mov     cx, BOX_W - 2
        call    rep_at
        mov     dl, BOX_X + BOX_W - 1
        mov     al, 0xBC
        mov     cx, 1
        call    rep_at
        mov     dh, BOX_Y + 1
.sd:    mov     dl, BOX_X
        mov     al, 0xBA
        call    rep_at
        mov     dl, BOX_X + BOX_W - 1
        call    rep_at
        inc     dh
        cmp     dh, BOX_Y + BOX_H - 1
        jb      .sd
        mov     si, s_title             ; in the top border
        mov     bl, C_HEAD
        mov     dh, BOX_Y
        call    centre
        mov     si, s_sub
        mov     bl, C_DIM
        mov     dh, BOX_Y + 2
        call    centre
        ; the systems
        xor     cx, cx
.e:     cmp     cl, [count]
        jae     .none
        mov     dh, cl
        shl     dh, 1
        add     dh, BOX_Y + 4
        push    cx
        mov     dl, BOX_X + 3
        mov     bl, C_BOX
        cmp     cl, [sel]
        jne     .row
        mov     bl, C_SEL
.row:   mov     al, ' '
        mov     cx, BOX_W - 6
        call    rep_at
        pop     cx
        mov     al, cl
        add     al, '1'
        mov     [s_num], al
        mov     si, s_num
        add     dl, 2
        call    puts
        add     dl, 5
        mov     di, cx
        movzx   si, byte [kinds + di]
        shl     si, 1
        mov     si, [names + si]
        call    puts
        cmp     cl, [sel]
        jne     .nx
        mov     si, s_arrow
        mov     dl, BOX_X + BOX_W - 7
        call    puts
.nx:    inc     cx
        jmp     .e
.none:  cmp     byte [count], 0
        jne     .foot
        mov     si, s_none
        mov     bl, C_BOX
        mov     dh, BOX_Y + 5
        call    centre
.foot:  cmp     byte [failed], 0
        je      .f1
        mov     si, s_fail
        mov     bl, C_BORDER
        mov     dh, BOX_Y + BOX_H - 2
        call    centre
.f1:    mov     si, s_keys
        mov     bl, C_HINT
        mov     dx, 0x1616
        call    puts
        cmp     byte [waiting], 0
        je      .f3
        mov     al, [secs]
        add     al, '0'
        mov     [s_count + 15], al
        mov     si, s_count
        mov     bl, C_COUNT
        mov     dx, 0x141B
        call    puts
.f3:    popa
        ret

K_HOS           equ 0
K_MS            equ 1
K_NTFS          equ 2
K_LINUX         equ 3
K_FAT           equ 4
K_OTHER         equ 5
names:          dw n_hos, n_ms, n_ntfs, n_lin, n_fat, n_other

                db "HZPT"               ; the installer looks for this...
horizon_part:   db 0xFF                 ; ...and writes HorizonOS's partition (0-3) here
count:          db 0
sel:            db 0
secs:           db 5
waiting:        db 0
failed:         db 0
entry:          dw 0
t0:             dd 0
list:           db 0, 0, 0, 0
kinds:          db 0, 0, 0, 0
bdap:           db 0x10, 0
                dw 1
                dw 0x7C00, 0
bdap_lba:       dd 0, 0
pdap:           db 0x10, 0
                dw 1
                dw PEEK, 0
pdap_lba:       dd 0, 0
s_bar:          db 0x04, " Sakura boot menu", 0
%ifdef OPENHORIZON
s_bar2:         db "openHorizon 1.2   ", 0x04, 0
%else
s_bar2:         db "HorizonOS 2.0 ", 0x04, 0
%endif
s_title:        db " ", 0x04, " Start a system ", 0x04, " ", 0
s_sub:          db "Which one would you like to use today?", 0
s_num:          db "1.", 0
s_arrow:        db 0x10, 0
s_keys:         db 0x18, " ", 0x19, " pick   Enter starts   1-4 start one", 0
s_count:        db "Starting it in 5 seconds...", 0
s_none:         db "There's nothing here to start.", 0
s_fail:         db "That one can't start by itself.", 0
s_bootmgr:      db "BOOTMGR", 0
s_ntldr:        db "NTLDR", 0
%ifdef OPENHORIZON
n_hos:          db "openHorizon", 0
%else
n_hos:          db "HorizonOS", 0
%endif
n_ms:           db "Microsoft OS (Windows)", 0
n_ntfs:         db "NTFS partition", 0
n_lin:          db "Linux", 0
n_fat:          db "FAT partition", 0
n_other:        db "Other system", 0

        times 512 + MENU_SECTORS * 512 - ($ - $$) db 0
