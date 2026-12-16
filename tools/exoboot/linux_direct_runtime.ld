/* SPDX-License-Identifier: GPL-3.0-or-later */
ENTRY(_start)

SECTIONS {
    . = 0;
    .entry : { KEEP(*(.entry)) }
    ASSERT(SIZEOF(.entry) <= 0x1000, "entry overlaps mailbox")

    . = 0x2000;
    .vectors : { KEEP(*(.vectors)) }
    ASSERT(SIZEOF(.vectors) == 0x800,
           "AArch64 vector table must be 2 KiB")

    . = 0x4000;
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) *(.got*) }
    .rela.dyn : {
        HIDDEN(__rela_start = .);
        *(.rela.dyn)
        HIDDEN(__rela_end = .);
    }
    ASSERT(SIZEOF(.rela.dyn) == 0,
           "runtime must not need dynamic relocation")

    . = ALIGN(16);
    HIDDEN(__bss_start = .);
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
    ASSERT(__bss_start >= 0x2000, "runtime state overlaps entry or mailbox")
    . = ALIGN(16);
    HIDDEN(__bss_end = .);
    HIDDEN(__runtime_end = .);
    ASSERT(__runtime_end <= 0x100000,
           "runtime code/data overlaps the bounded stack guard")

    /* Force objcopy output to the exact slot size. */
    . = 0x1fffff;
    .image_end : { BYTE(0) }
    ASSERT(. == 0x200000, "runtime raw image is not exactly 2 MiB")

    /DISCARD/ : {
        *(.eh_frame*) *(.note*) *(.comment*) *(.interp)
    }
}
