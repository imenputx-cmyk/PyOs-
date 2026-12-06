; interrupts.asm - Kesme giris noktalari.
; Her vektor icin kucuk bir "kapi" (stub) uretiriz. Kapi, vektor numarasini
; yigina koyar ve ortak koda atlar. Ortak kod tum yazmaclari kaydeder,
; C'deki isr_dispatch() fonksiyonunu cagirir, sonra yazmaclari geri yukler.

bits 64
section .text
extern isr_dispatch

isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    cld
    mov rdi, rsp            ; 1. arguman: struct regs *
    call isr_dispatch
    mov rsp, rax            ; isleyici farkli bir gorevin yazmaclarini dondurebilir
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16             ; vektor + hata kodu
    iretq

; Islemci bazi istisnalarda kendisi bir hata kodu koyar; digerlerinde 0 koyariz
; ki yigin her zaman ayni sekilde gorunsun.
%assign i 0
%rep 256
isr_stub_%+i:
%if i == 8 || i == 10 || i == 11 || i == 12 || i == 13 || i == 14 || i == 17 || i == 21 || i == 29 || i == 30
    push i
%else
    push 0
    push i
%endif
    jmp isr_common
%assign i i+1
%endrep

section .rodata
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 256
    dq isr_stub_%+i
%assign i i+1
%endrep

section .note.GNU-stack noalloc noexec nowrite progbits
