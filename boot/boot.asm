; ============================================================
; migOS - Bootloader Stage 1 (MBR 512 bytes)
; Carrega Stage 2 (LBA 1..8, 4 KB) em 0x0000:0x7E00 e salta
; ============================================================

BITS 16
ORG 0x7C00

STAGE2_LOAD_ADDR equ 0x7E00
STAGE2_SECTORS   equ 8

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    mov [boot_drive], dl
    sti

    mov si, msg_boot
    call print_str

    ; Verifica extensoes LBA (INT 13h AH=41h)
    mov ah, 0x41
    mov bx, 0x55AA
    mov dl, [boot_drive]
    int 0x13
    jc disk_err
    cmp bx, 0xAA55
    jne disk_err

    ; Le Stage 2 (8 setores a partir do LBA 1) para 0x0000:0x7E00
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc disk_err

    ; Passa boot_drive em DL e salta para Stage 2
    mov dl, [boot_drive]
    jmp 0x0000:STAGE2_LOAD_ADDR

disk_err:
    mov si, msg_err
    call print_str
.halt:
    cli
    hlt
    jmp .halt

print_str:
.loop:
    lodsb
    test al, al
    jz .done
    mov ah, 0x0E
    int 0x10
    jmp .loop
.done:
    ret

boot_drive: db 0
msg_boot:   db "migOS Stage1...", 0
msg_err:    db " Disk Err!", 13, 10, 0

align 4
dap:
    db 0x10                 ; Tamanho do DAP
    db 0                    ; Reservado
    dw STAGE2_SECTORS       ; 8 setores (4 KB)
    dw STAGE2_LOAD_ADDR     ; Offset destino (0x7E00)
    dw 0x0000               ; Segmento destino (0x0000)
    dd 1                    ; LBA inicial = 1
    dd 0                    ; LBA high dword

times 510 - ($ - $$) db 0
dw 0xAA55
