/* Synthetic QEMU-only ROM. RAM addresses refer to isolated guest memory. */
.code16
start:
    cli
    lgdt %cs:gdt_ptr
    mov %cr0,%eax
    or $1,%al
    mov %eax,%cr0
    ljmpl $8,$0xf0000+protected
.code32
protected:
    mov $16,%eax
    mov %eax,%ds
    mov %eax,%ss
    mov $0x8000,%esp
    mov %cr4,%eax
    or $0x200,%eax
    mov %eax,%cr4
    movl $0x3f80,0x3018
    xor %eax,%eax
fill:
    mov %al,0x30a0(%eax)
    inc %eax
    cmp $128,%eax
    jne fill
    fxrstor 0x3000
    fninit
    fld1
    movl $-3,0x2000
    fildl 0x2000
    fxsave 0x3800
    fninit
    fxrstor 0x3800
    mov $464,%ecx
mark_tail:
    movb $0xa5,0x4000(%ecx)
    inc %ecx
    cmp $512,%ecx
    jne mark_tail
    fxsave 0x4000
    cmpl $0x3f80,0x4018
    jne done
    xor %eax,%eax
verify:
    cmp %al,0x40a0(%eax)
    jne done
    inc %eax
    cmp $128,%eax
    jne verify
    mov $'P',%al
    out %al,$0xe9
    xor %ecx,%ecx
dump_image:
    mov 0x4000(%ecx),%al
    out %al,$0xe9
    inc %ecx
    cmp $512,%ecx
    jne dump_image
bad_alignment:
    fxrstor 0x4001
    mov $'F',%al
    out %al,$0xe9
done:
    hlt
    jmp done
.balign 8
gdt:
.quad 0,0x00cf9b000000ffff,0x00cf93000000ffff
gdt_ptr:
.word 23
.long 0xf0000+gdt
.org 0xfff0
.code16
ljmp $0xf000,$start
.org 0xffff
.byte 0
