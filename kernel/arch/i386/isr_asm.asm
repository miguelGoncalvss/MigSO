[bits 32]
section .text

extern _isr_handler_c
extern _keyboard_handler_c
extern _timer_handler_c
extern _mouse_handler_c
extern _e1000_handler_c

%macro ISR_NOERRCODE 1
global _isr%1
global isr%1
_isr%1:
isr%1:
    push dword 0    ; Dummy error code
    push dword %1   ; Numero da interrupcao
    jmp isr_common_stub
%endmacro

%macro ISR_ERRCODE 1
global _isr%1
global isr%1
_isr%1:
isr%1:
    push dword %1   ; Numero da interrupcao (CPU ja empurrou o erro)
    jmp isr_common_stub
%endmacro

; 0 a 31: Excecoes da CPU
ISR_NOERRCODE 0
ISR_NOERRCODE 1
ISR_NOERRCODE 2
ISR_NOERRCODE 3
ISR_NOERRCODE 4
ISR_NOERRCODE 5
ISR_NOERRCODE 6
ISR_NOERRCODE 7
ISR_ERRCODE   8
ISR_NOERRCODE 9
ISR_ERRCODE   10
ISR_ERRCODE   11
ISR_ERRCODE   12
ISR_ERRCODE   13
ISR_ERRCODE   14
ISR_NOERRCODE 15
ISR_NOERRCODE 16
ISR_ERRCODE   17
ISR_NOERRCODE 18
ISR_NOERRCODE 19
ISR_NOERRCODE 20
ISR_ERRCODE   21
ISR_NOERRCODE 22
ISR_NOERRCODE 23
ISR_NOERRCODE 24
ISR_NOERRCODE 25
ISR_NOERRCODE 26
ISR_NOERRCODE 27
ISR_NOERRCODE 28
ISR_ERRCODE   29
ISR_ERRCODE   30
ISR_NOERRCODE 31

isr_common_stub:
    pusha               ; Salva registradores gerais (eax, ecx, edx, ebx, esp, ebp, esi, edi)

    mov ax, ds
    push eax            ; Salva o descriptor de segmento de dados

    mov ax, 0x10        ; Carrega segmento de dados do kernel
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push esp            ; Passa ponteiro da struct registers_t para a funcao C
    call _isr_handler_c
    mov esp, eax        ; Atualiza ESP caso o tratador tenha trocado de tarefa (ex: SegFault em Ring 3)

    pop eax             ; Restaura segmento original
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa                ; Restaura registradores gerais
    add esp, 8          ; Remove codigo de erro e numero da interrupcao
    iret

; ============================================================
; ISR do Timer PIT (IRQ 0 / Vetor 32 - Scheduler Preemptivo)
; ============================================================
global _timer_isr_wrapper
global timer_isr_wrapper

_timer_isr_wrapper:
timer_isr_wrapper:
    push dword 0        ; Dummy error code
    push dword 32       ; Vetor 32 (IRQ 0)
    pusha

    mov ax, ds
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push esp
    call _timer_handler_c
    mov esp, eax        ; Efetua a troca atomica de contexto (novo ESP retornado pelo escalonador)

    pop eax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa
    add esp, 8
    iret

; ============================================================
; ISR do Teclado (IRQ 1 / Vetor 33)
; ============================================================
global _keyboard_isr_wrapper
global keyboard_isr_wrapper

_keyboard_isr_wrapper:
keyboard_isr_wrapper:
    pusha

    mov ax, ds
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    call _keyboard_handler_c

    pop eax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa
    iret

; ============================================================
; ISR do Mouse PS/2 (IRQ 12 / Vetor 44)
; ============================================================
global _mouse_isr_wrapper
global mouse_isr_wrapper

_mouse_isr_wrapper:
mouse_isr_wrapper:
    pusha

    mov ax, ds
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    call _mouse_handler_c

    pop eax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa
    iret

; ============================================================
; ISR da Placa de Rede e1000 (IRQ definida pelo PCI)
; ============================================================
global _e1000_isr_wrapper
global e1000_isr_wrapper

_e1000_isr_wrapper:
e1000_isr_wrapper:
    pusha

    mov ax, ds
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    call _e1000_handler_c

    pop eax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa
    iret

; ============================================================
; ISR das Syscalls (Vetor 128 / 0x80 - Ring 3 -> Ring 0)
; ============================================================
global _syscall_isr_wrapper
global syscall_isr_wrapper
extern _syscall_handler_c

_syscall_isr_wrapper:
syscall_isr_wrapper:
    push dword 0        ; Dummy error code
    push dword 128      ; Vetor 128 (0x80)
    pusha

    mov ax, ds
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push esp
    call _syscall_handler_c
    mov esp, eax        ; Troca de pilha caso a syscall tenha suspendido a thread (ex: sys_yield/sys_exit)

    pop eax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa
    add esp, 8
    iret

; ============================================================
; ISR de Yield Cooperativo / Troca de Contexto (Vetor 48 / 0x30)
; Nao incrementa timer_ticks nem envia EOI espurio ao PIC!
; ============================================================
global _yield_isr_wrapper
global yield_isr_wrapper
extern _yield_handler_c

_yield_isr_wrapper:
yield_isr_wrapper:
    push dword 0        ; Dummy error code
    push dword 48       ; Vetor 48 (0x30)
    pusha

    mov ax, ds
    push eax

    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push esp
    call _yield_handler_c
    mov esp, eax        ; Troca atomica de contexto

    pop eax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    popa
    add esp, 8
    iret
