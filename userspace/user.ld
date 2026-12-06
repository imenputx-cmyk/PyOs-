/* user.ld - Kullanici programlarinin bellekteki yerlesimi.
 * Programlar adres alaninin alt yarisinda, 4 MiB'den baslar. */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

PHDRS {
    text   PT_LOAD FLAGS(5);   /* oku + calistir */
    rodata PT_LOAD FLAGS(4);   /* sadece oku */
    data   PT_LOAD FLAGS(6);   /* oku + yaz */
}

SECTIONS {
    . = 0x400000;
    .text   : { *(.text .text.*) } :text
    . = ALIGN(4096);
    .rodata : { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    .data   : { *(.data .data.*) } :data
    .bss    : { *(.bss .bss.*) *(COMMON) } :data
    /DISCARD/ : { *(.eh_frame*) *(.note .note.*) *(.comment) }
}
