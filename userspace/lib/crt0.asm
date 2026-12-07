; crt0.asm - Her programin gercek baslangic noktasi (_start).
; Cekirdek programi buradan baslatir: rdi = argc, rsi = argv, rdx = envp.
; Bunlari oldugu gibi main(argc, argv, envp)'ye veririz, donen degerle cikariz.
bits 64
section .text
global _start
extern main
extern _exit_with
extern environ

_start:
    xor rbp, rbp            ; yigin izleme icin "en dis cerceve" isareti
    mov [rel environ], rdx
    call main               ; yigin cekirdek tarafindan 16 bayta hizali verildi
    mov rdi, rax
    call _exit_with
.hang:
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
