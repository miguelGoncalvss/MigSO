[bits 32]
section .text

extern _kernel_main
extern __bss_start
extern __bss_end

global __start
global _start

__start:
_start:
    ; EBX contem o ponteiro mig_boot_info_t (0x5000) vindo do Stage 2
    mov esp, 0x003FFFF0
    mov ebp, 0x003FFFF0

    push ebx            ; Preserva boot_info na pilha

    ; Limpa toda a secao BSS com zeros
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, __bss_start
    xor eax, eax
    cld
    rep stosb

    ; Chama kernel_main(mig_boot_info_t* boot_info) - argumento ja esta no topo da pilha!
    call _kernel_main

.hang:
    cli
    hlt
    jmp .hang
