; ============================================================
; migOS - Bootloader Stage 2 (16-bit Real Mode -> 32-bit PM)
; 1) Habilita A20
; 2) Coleta Mapa Real de Memoria Fisica (BIOS INT 15h E820)
; 3) Carrega o Kernel para 0x00100000 (1 MB+) via bounce buffer
; 4) Configura Video VESA VBE 2.0/3.0 LFB (1024x768 / 800x600 / 640x480 x 32bpp)
; 5) Entra em Protected Mode 32-bit e salta para 0x00100000
; ============================================================

BITS 16
ORG 0x7E00

BOOT_INFO_ADDR      equ 0x5000
BOOT_INFO_MAGIC     equ 0x4D494732
MAX_E820_ENTRIES    equ 48

VBE_INFO_BUF        equ 0x6000
VBE_MODE_BUF        equ 0x6200
VBE_EDID_BUF        equ 0x6400

BOOT_INFO_EDID_OFF  equ 1196            ; Offset de edid_valid / edid_width / edid_height em mig_boot_info_t

BOUNCE_SEG          equ 0x1000          ; 0x10000 linear (32 KB)
BOUNCE_LINEAR       equ 0x00010000
KERNEL_LOAD_ADDR    equ 0x00100000      ; Kernel carregado em 1 MB (sem teto de 640 KB!)
KERNEL_START_LBA    equ 9               ; Logo apos Stage 1 (LBA 0) + Stage 2 (LBA 1..8)
CHUNK_SECTORS       equ 64              ; 32 KB por leitura
TOTAL_CHUNKS        equ 15              ; 15 * 64 = 960 setores = 480 KB (antes do MIGFS em LBA 1025)

stage2_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    mov [s2_boot_drive], dl
    sti

    mov si, msg_s2
    call s2_print

    ; Zera a estrutura mig_boot_info_t (2 KB em 0x5000)
    mov di, BOOT_INFO_ADDR
    mov cx, 1024
    xor ax, ax
    rep stosw

    mov dword [BOOT_INFO_ADDR + 0], BOOT_INFO_MAGIC
    xor eax, eax
    mov al, [s2_boot_drive]
    mov [BOOT_INFO_ADDR + 4], eax
    mov dword [BOOT_INFO_ADDR + 8], (TOTAL_CHUNKS * CHUNK_SECTORS)

    ; 1. Habilita linha de endereco A20
    call enable_a20

    ; 2. Coleta Mapa de Memoria Fisica (E820)
    call detect_e820

    ; 3. Carrega Kernel do disco para 0x00100000 (1 MB)
    mov si, msg_load
    call s2_print
    call load_kernel_high

    ; 4. Procura e ativa modo VESA VBE LFB (1024x768x32 preferido)
    call setup_vbe

    ; 5. Transicao final para Protected Mode 32-bit
    cli
    xor ax, ax
    mov ds, ax
    lgdt [gdt_desc]

    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:pm32_final

; ============================================================
; HABILITAR A20 (BIOS INT 15h + Fast A20 Fallback)
; ============================================================
enable_a20:
    mov ax, 0x2401
    int 0x15
    in al, 0x92
    test al, 2
    jnz .done
    or al, 2
    and al, 0xFE
    out 0x92, al
.done:
    ret

; ============================================================
; DETECCAO DE MEMORIA FISICA REAL (BIOS INT 15h, EAX=0xE820)
; ============================================================
detect_e820:
    xor ebx, ebx
    mov di, BOOT_INFO_ADDR + 44     ; e820_entries[0]
    xor bp, bp                      ; contador de entradas

.loop:
    mov eax, 0xE820
    mov edx, 0x534D4150             ; 'SMAP'
    mov ecx, 24
    mov dword [di + 20], 1          ; ACPI 3.0 default valid
    int 0x15
    jc .done
    cmp eax, 0x534D4150
    jne .done

    ; Ignora entradas com length == 0
    mov eax, [di + 8]
    or eax, [di + 12]
    jz .skip

    inc bp
    add di, 24
    cmp bp, MAX_E820_ENTRIES
    jae .done

.skip:
    test ebx, ebx
    jnz .loop

.done:
    movzx eax, bp
    mov [BOOT_INFO_ADDR + 40], eax  ; e820_count
    ret

; ============================================================
; LEITURA DO KERNEL EM CHUNKS DE 32 KB -> COPIA PARA 0x100000+
; ============================================================
load_kernel_high:
    mov dword [cur_dest_addr], KERNEL_LOAD_ADDR
    mov dword [k_dap_lba], KERNEL_START_LBA
    mov word [chunks_left], TOTAL_CHUNKS

.chunk_loop:
    mov si, k_dap
    mov ah, 0x42
    mov dl, [s2_boot_drive]
    int 0x13
    jc .disk_fail

    ; Copia 32 KB de 0x00010000 para [cur_dest_addr] usando PM32 limpo
    call copy_chunk_to_high

    mov al, '.'
    mov ah, 0x0E
    int 0x10

    add dword [cur_dest_addr], (CHUNK_SECTORS * 512)
    add dword [k_dap_lba], CHUNK_SECTORS
    dec word [chunks_left]
    jnz .chunk_loop
    ret

.disk_fail:
    mov si, msg_kerr
    call s2_print
.hang:
    cli
    hlt
    jmp .hang

; Copia segura de 32 KB (8192 dwords) de BOUNCE_LINEAR para [cur_dest_addr]
copy_chunk_to_high:
    cli
    lgdt [gdt_desc]

    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:.in_pm32

BITS 32
.in_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax

    mov esi, BOUNCE_LINEAR
    mov edi, [cur_dest_addr]
    mov ecx, (CHUNK_SECTORS * 512) / 4
    cld
    rep movsd

    ; Retorna para 16-bit Protected Mode (seletor 0x18/0x20)
    jmp 0x18:.in_pm16

BITS 16
.in_pm16:
    mov ax, 0x20
    mov ds, ax
    mov es, ax

    mov eax, cr0
    and eax, 0xFFFFFFFE
    mov cr0, eax
    jmp 0x0000:.back_rm

.back_rm:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    sti
    ret

; ============================================================
; DETECCAO DE EDID DO MONITOR VIA VBE DDC (INT 10h AX=4F15h)
; ============================================================
read_vbe_edid:
    mov word [edid_valid], 0
    mov word [edid_w], 0
    mov word [edid_h], 0

    xor ax, ax
    mov es, ax
    mov di, VBE_EDID_BUF
    mov cx, 64
    rep stosw

    mov ax, 0x4F15
    mov bx, 0x0001                  ; BL=01h: Read EDID
    xor cx, cx                      ; Controller 0
    xor dx, dx                      ; Block 0
    xor bp, bp
    mov es, bp
    mov di, VBE_EDID_BUF
    int 0x10
    cmp ax, 0x004F
    jne .done

    ; Valida assinatura EDID 00 FF FF FF FF FF FF 00
    cmp dword [VBE_EDID_BUF + 0], 0xFFFFFF00
    jne .done
    cmp dword [VBE_EDID_BUF + 4], 0x00FFFFFF
    jne .done

    ; Preferred Detailed Timing Descriptor (bytes 54..71): pixel clock != 0
    cmp word [VBE_EDID_BUF + 54], 0
    je .done

    ; Horizontal active = byte[56] | ((byte[58] & 0xF0) << 4)
    xor ax, ax
    mov al, [VBE_EDID_BUF + 58]
    and ax, 0x00F0
    shl ax, 4
    xor bx, bx
    mov bl, [VBE_EDID_BUF + 56]
    or ax, bx

    ; Vertical active = byte[59] | ((byte[61] & 0xF0) << 4)
    xor dx, dx
    mov dl, [VBE_EDID_BUF + 61]
    and dx, 0x00F0
    shl dx, 4
    xor bx, bx
    mov bl, [VBE_EDID_BUF + 59]
    or dx, bx

    ; Faixa segura: 640..3840 x 480..2160
    cmp ax, 640
    jb .done
    cmp ax, 3840
    ja .done
    cmp dx, 480
    jb .done
    cmp dx, 2160
    ja .done

    mov word [edid_valid], 1
    mov [edid_w], ax
    mov [edid_h], dx

    mov dword [BOOT_INFO_ADDR + BOOT_INFO_EDID_OFF + 0], 1
    movzx eax, ax
    mov [BOOT_INFO_ADDR + BOOT_INFO_EDID_OFF + 4], eax
    movzx eax, dx
    mov [BOOT_INFO_ADDR + BOOT_INFO_EDID_OFF + 8], eax
.done:
    ret

; ============================================================
; DETECCAO E ATIVACAO VESA VBE 2.0/3.0 (LFB 32-bit Adaptativo)
; Prioridade: Resolucao nativa EDID 1:1 > mesmo aspect ratio > Widescreen > 1024x768
; ============================================================
setup_vbe:
    mov word [best_score], 0
    mov word [best_mode], 0

    call read_vbe_edid

    ; Prepara assinatura "VBE2" no buffer 0x6000
    xor ax, ax
    mov es, ax
    mov di, VBE_INFO_BUF
    mov cx, 256
    rep stosw
    mov dword [VBE_INFO_BUF], 0x32454256 ; "VBE2"

    mov ax, 0x4F00
    mov di, VBE_INFO_BUF
    int 0x10
    cmp ax, 0x004F
    jne .vbe_fail

    ; Carrega ponteiro far (offset:segment) para a lista de modos VBE
    mov ax, [VBE_INFO_BUF + 14]
    mov [vbe_list_off], ax
    mov ax, [VBE_INFO_BUF + 16]
    mov [vbe_list_seg], ax

.mode_loop:
    mov fs, [vbe_list_seg]
    mov si, [vbe_list_off]
    mov cx, [fs:si]
    cmp cx, 0xFFFF
    je .apply_best
    add word [vbe_list_off], 2
    mov [cur_mode], cx

    ; Consulta ModeInfoBlock em 0x6200
    xor ax, ax
    mov es, ax
    mov di, VBE_MODE_BUF
    mov ax, 0x4F01
    mov cx, [cur_mode]
    int 0x10
    cmp ax, 0x004F
    jne .mode_loop

    ; Verifica atributos: suportado (bit 0) + grafico (bit 4) + LFB (bit 7) = 0x91
    mov ax, [VBE_MODE_BUF + 0x00]
    and ax, 0x0091
    cmp ax, 0x0091
    jne .mode_loop

    ; Apenas 32 bpp Direct Color (memory_model == 6)
    cmp byte [VBE_MODE_BUF + 0x19], 32
    jne .mode_loop
    cmp byte [VBE_MODE_BUF + 0x1B], 6
    jne .mode_loop

    ; Framebuffer fisico valido?
    cmp dword [VBE_MODE_BUF + 0x28], 0
    je .mode_loop

    mov ax, [VBE_MODE_BUF + 0x12]   ; width
    mov bx, [VBE_MODE_BUF + 0x14]   ; height

    ; Limites seguros: 640x480 ate 2560x1600 (cabe em 16MB VRAM e Heap 32-bit)
    cmp ax, 640
    jb .mode_loop
    cmp bx, 480
    jb .mode_loop
    cmp ax, 2560
    ja .mode_loop
    cmp bx, 1600
    ja .mode_loop

    ; Se temos EDID do monitor, faz casamento exato ou por proporcao!
    cmp word [edid_valid], 1
    jne .no_edid_score

    ; Nao ultrapassa a resolucao nativa do monitor
    cmp ax, [edid_w]
    ja .mode_loop
    cmp bx, [edid_h]
    ja .mode_loop

    ; Casamento 1:1 com a resolucao nativa do monitor (score maximo 1000)
    cmp ax, [edid_w]
    jne .edid_aspect
    cmp bx, [edid_h]
    jne .edid_aspect
    mov dx, 1000
    jmp .eval_score

.edid_aspect:
    ; Verifica se o aspect ratio combina (|w*edid_h - h*edid_w| * 16 <= edid_w*edid_h)
    push eax
    push ebx
    push ecx
    movzx eax, ax
    movzx ecx, word [edid_h]
    imul eax, ecx                   ; eax = w * edid_h
    movzx ecx, bx
    movzx ebx, word [edid_w]
    imul ecx, ebx                   ; ecx = h * edid_w
    sub eax, ecx
    jns .abs_ok
    neg eax
.abs_ok:
    shl eax, 4                      ; diff * 16
    movzx ecx, word [edid_w]
    movzx ebx, word [edid_h]
    imul ecx, ebx                   ; edid_w * edid_h
    cmp eax, ecx
    pop ecx
    pop ebx
    pop eax
    ja .edid_diff_aspect

    ; Mesmo aspect ratio (ex: 16:9), prefere o maior modo <= nativo
    mov dx, ax
    shr dx, 4
    add dx, 500
    jmp .eval_score

.edid_diff_aspect:
    mov dx, ax
    shr dx, 4
    add dx, 100
    jmp .eval_score

.no_edid_score:
    ; Sem EDID no BIOS: tabela ranqueada com suporte a monitores Widescreen 16:9 / 16:10 e 4:3
    cmp ax, 1920
    jne .chk_1600
    cmp bx, 1080
    jne .chk_1600
    mov dx, 90
    jmp .eval_score

.chk_1600:
    cmp ax, 1600
    jne .chk_1440
    cmp bx, 900
    jne .chk_1440
    mov dx, 80
    jmp .eval_score

.chk_1440:
    cmp ax, 1440
    jne .chk_1366
    cmp bx, 900
    jne .chk_1366
    mov dx, 75
    jmp .eval_score

.chk_1366:
    cmp ax, 1366
    jne .chk_1280_800
    cmp bx, 768
    jne .chk_1280_800
    mov dx, 70
    jmp .eval_score

.chk_1280_800:
    cmp ax, 1280
    jne .chk_1280_720
    cmp bx, 800
    jne .chk_1280_720
    mov dx, 65
    jmp .eval_score

.chk_1280_720:
    cmp ax, 1280
    jne .chk_1280_1024
    cmp bx, 720
    jne .chk_1280_1024
    mov dx, 60
    jmp .eval_score

.chk_1280_1024:
    cmp ax, 1280
    jne .chk_1024
    cmp bx, 1024
    jne .chk_1024
    mov dx, 50
    jmp .eval_score

.chk_1024:
    cmp ax, 1024
    jne .chk_800
    cmp bx, 768
    jne .chk_800
    mov dx, 40
    jmp .eval_score

.chk_800:
    cmp ax, 800
    jne .chk_640
    cmp bx, 600
    jne .chk_640
    mov dx, 20
    jmp .eval_score

.chk_640:
    cmp ax, 640
    jne .mode_loop
    cmp bx, 480
    jne .mode_loop
    mov dx, 10

.eval_score:
    cmp dx, [best_score]
    jbe .mode_loop

    mov [best_score], dx
    mov cx, [cur_mode]
    mov [best_mode], cx
    movzx eax, word [VBE_MODE_BUF + 0x12]
    mov [best_w], eax
    movzx eax, word [VBE_MODE_BUF + 0x14]
    mov [best_h], eax
    movzx eax, word [VBE_MODE_BUF + 0x10]
    mov [best_pitch], eax
    mov eax, [VBE_MODE_BUF + 0x28]
    mov [best_fb], eax
    jmp .mode_loop

.apply_best:
    cmp word [best_score], 0
    je .vbe_fail

    ; Ativa modo VBE com bit 14 (Linear Framebuffer)
    mov ax, 0x4F02
    mov bx, [best_mode]
    or bx, 0x4000
    int 0x10
    cmp ax, 0x004F
    jne .vbe_fail

    ; Preenche mig_boot_info_t com dados reais do Framebuffer VBE
    mov dword [BOOT_INFO_ADDR + 12], 1
    mov eax, [best_fb]
    mov [BOOT_INFO_ADDR + 16], eax
    mov eax, [best_w]
    mov [BOOT_INFO_ADDR + 20], eax
    mov eax, [best_h]
    mov [BOOT_INFO_ADDR + 24], eax
    mov eax, [best_pitch]
    mov [BOOT_INFO_ADDR + 28], eax
    mov dword [BOOT_INFO_ADDR + 32], 32
    movzx eax, word [best_mode]
    mov [BOOT_INFO_ADDR + 36], eax
    ret

.vbe_fail:
    mov dword [BOOT_INFO_ADDR + 12], 0
    ret

; ============================================================
; AUXILIAR DE IMPRESSAO 16-BIT
; ============================================================
s2_print:
.lp:
    lodsb
    test al, al
    jz .dn
    mov ah, 0x0E
    int 0x10
    jmp .lp
.dn:
    ret

; ============================================================
; DADOS & GDT (32-bit Flat + 16-bit PM Return)
; ============================================================
s2_boot_drive:  db 0
chunks_left:    dw 0
cur_dest_addr:  dd 0
vbe_list_off:   dw 0
vbe_list_seg:   dw 0
cur_mode:       dw 0
best_score:     dw 0
best_mode:      dw 0
best_w:         dd 0
best_h:         dd 0
best_pitch:     dd 0
best_fb:        dd 0
edid_valid:     dw 0
edid_w:         dw 0
edid_h:         dw 0

msg_s2:         db " Stage2(E820+VBE)", 13, 10, 0
msg_load:       db "Carregando Kernel @1MB", 0
msg_kerr:       db " Erro LBA Kernel!", 13, 10, 0

align 4
k_dap:
    db 0x10
    db 0
    dw CHUNK_SECTORS
    dw 0x0000
    dw BOUNCE_SEG
k_dap_lba:
    dd KERNEL_START_LBA
    dd 0

align 8
gdt_start:
    dq 0x0000000000000000           ; 0x00: Null
    ; 0x08: 32-bit Code Flat 4GB
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0xCF, 0x00
    ; 0x10: 32-bit Data Flat 4GB
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0xCF, 0x00
    ; 0x18: 16-bit Code (para retorno seguro ao Real Mode)
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0x00, 0x00
    ; 0x20: 16-bit Data
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0x00, 0x00
gdt_end:

gdt_desc:
    dw gdt_end - gdt_start - 1
    dd gdt_start

; ============================================================
; ENTRADA FINAL EM 32-BIT PROTECTED MODE
; ============================================================
BITS 32
pm32_final:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    ; Pilha segura de Kernel (1 MB reservado: 0x00300000..0x003FFFF0)
    mov ebp, 0x003FFFF0
    mov esp, 0x003FFFF0

    ; Passa ponteiro de mig_boot_info_t em EBX e salta para o Kernel em 1 MB
    mov ebx, BOOT_INFO_ADDR
    jmp KERNEL_LOAD_ADDR

; Padding fixo de exatamente 8 setores (4096 bytes)
times 4096 - ($ - $$) db 0
