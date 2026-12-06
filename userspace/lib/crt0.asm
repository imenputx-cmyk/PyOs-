; crt0.asm - Her programin gercek baslangic noktasi (_start).
; Cekirdek programi buradan baslatir; biz main()'i cagirip donen degerle cikariz.
bits 64
section .text
global _start
extern main
extern _exit_with

_start:
    xor rbp, rbp            ; yigin izleme icin "en dis cerceve" isareti
    call main               ; yigin cekirdek tarafindan 16 bayta hizali verildi
    mov rdi, rax
    call _exit_with
.hang:
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
