/* QEMU-only 64 KiB ROM. Page tables and stack occupy zero-initialized guest RAM. */
.code16
start:
    cli
    lgdt %cs:gdtptr
    mov %cr0,%eax
    or $1,%al
    mov %eax,%cr0
    ljmpl $8,$0xf0000+protected
.code32
protected:
    mov $16,%eax
    mov %eax,%ds
    mov %eax,%ss
    mov $1,%eax
    cpuid
    mov %edx,0x5000
    movl $0x2023,0x1000
    movl $0x3023,0x2000
    movl $0xe3,0x3000
    mov $0x1000,%eax
    mov %eax,%cr3
    mov $0x20,%eax
    .ifdef ENABLE_MCE
    or $0x40,%eax
    .endif
    mov %eax,%cr4
    mov $0xc0000080,%ecx
    rdmsr
    or $0x100,%eax
    wrmsr
    mov %cr0,%eax
    bts $31,%eax
    mov %eax,%cr0
    ljmpl $24,$0xf0000+long_entry
.code64
long_entry:
    mov $0x8000,%esp
    lidt idtptr(%rip)
    hlt
resume:
    jmp resume
handler:
    mov %rsp,%rbx
    .ifdef BANK_READBACK
    mov $0x17a,%ecx
    rdmsr
    mov %eax,0x5010
    mov %edx,0x5014
    mov $0x401,%ecx
    rdmsr
    mov %eax,0x5018
    mov %edx,0x501c
    .endif
    mov $0x4d434531,%eax
    hlt
    jmp .
.balign 8
gdt:
    .quad 0,0xcf9b000000ffff,0xcf93000000ffff,0xaf9b000000ffff
gdtptr:
    .word 31
    .long 0xf0000+gdt
idt:
    .space 18*16
    .word handler,24
    .byte 0,0x8e
    .word 0xf
    .long 0,0
idtptr:
    .word 19*16-1
    .quad 0xf0000+idt
.org 0xfff0
.code16
    ljmp $0xf000,$start
.org 0xffff
    .byte 0
