; interrupts.asm - Kesme giris noktalari.
; Her vektor icin kucuk bir "kapi" (stub) uretiriz. Kapi, vektor numarasini
; yigina koyar ve ortak koda atlar. Ortak kod tum yazmaclari kaydeder,
; C'deki isr_dispatch() fonksiyonunu cagirir, sonra yazmaclari geri yukler.

bits 64
section .text
extern isr_dispatch
extern isr_after_switch

; Yigin duzeni (isr_common'a girerken):
;   [rsp+0]  vektor      [rsp+8]  hata kodu
;   [rsp+16] RIP         [rsp+24] CS        [rsp+32] RFLAGS ...
; CS'nin en dusuk 2 biti, kesmenin hangi halkadan geldigini soyler (3 = kullanici).

isr_common:
    ; Kullanici modundan geldiysek GS'yi cekirdeginkiyle degistir (swapgs).
    test qword [rsp+24], 3
    jz .from_kernel
    swapgs
.from_kernel:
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
    call isr_after_switch   ; artik yeni gorevin yigindayiz: eski gorevi kuyruga koy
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
    ; Kullanici moduna donuyorsak GS'yi geri degistir.
    test qword [rsp+24], 3
    jz .to_kernel
    swapgs
.to_kernel:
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
