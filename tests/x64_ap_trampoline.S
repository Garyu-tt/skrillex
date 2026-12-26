/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Trampoline for x64_ap_boot_regression.c, modelled on Linux
 * arch/x86/realmode/rm/trampoline_64.S and verify_cpu.S. It is linked at 0 and
 * runs at PA. Regenerate the byte array in the test after a change:
 *   as --64 -o t.o x64_ap_trampoline.S
 *   ld -Ttext 0 --oformat binary -o t.bin t.o && od -An -v -tx1 t.bin
 */
.equ PA, 0x8000
.text
.code16
start:
    cli
    wbinvd
    mov %cs, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
0:  lock btsl $0, lock_word
    jnc 1f
2:  pause
    testl $1, lock_word
    jnz 2b
    jmp 0b
1:  movl $0xa5a5a5a5, status
    movl $stack_end, %esp
    call verify
    testl %eax, %eax
    jnz stop
    lidtl idt
    lgdtl gdt
    movw $0x18, %dx
    movl $0x00000033, %eax
    movl %eax, %cr0
    ljmpl $0x08, $PA+start32
stop:
    hlt
    jmp stop

verify:
    pushf
    pushl $0
    popfl
    pushfl
    popl %eax
    movl %eax, %ecx
    xorl $0x200000, %eax
    pushl %eax
    popfl
    pushfl
    popl %eax
    xorl %eax, %ecx
    testl $0x200000, %ecx
    jz no_long
    xorl %eax, %eax
    cpuid
    cmpl $1, %eax
    jb no_long
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb no_long
    movl $0x80000001, %eax
    cpuid
    btl $29, %edx
    jnc no_long
    movl $1, %eax
    cpuid
    shrl $24, %ebx
    movl %ebx, apic_seen
    andl $0x00000160, %edx
    cmpl $0x00000160, %edx
    jne no_long
    movl $0xc0000080, %ecx
    rdmsr
    popf
    xorl %eax, %eax
    retw
no_long:
    popf
    movl $1, %eax
    retw

.code32
start32:
    movl %edx, %ss
    addl $PA, %esp
    movl %edx, %ds
    movl %edx, %es
    movl %edx, %fs
    movl %edx, %gs
    movl PA+cr4_value, %eax
    movl %eax, %cr4
    movl $0x1000, %eax
    movl %eax, %cr3
    movl $0xc0000080, %ecx
    rdmsr
    cmpl PA+efer_value, %eax
    jne 3f
    cmpl PA+efer_value+4, %edx
    je 4f
3:  movl PA+efer_value, %eax
    movl PA+efer_value+4, %edx
    wrmsr
4:  movl $0x80050033, %eax
    movl %eax, %cr0
    ljmpl $0x10, $PA+start64

.code64
start64:
    jmpq *entry(%rip)

.balign 8
table:
    .quad 0
    .quad 0x00cf9b000000ffff   /* 0x08: 32-bit code */
    .quad 0x00af9b000000ffff   /* 0x10: 64-bit code */
    .quad 0x00cf93000000ffff   /* 0x18: data */
gdt:
    .word gdt - table - 1
    .long PA + table
idt:
    .word 0
    .long 0
cr4_value: .long 0x20
efer_value: .quad 0x901
entry: .quad 0x123456
lock_word: .long 0
status: .long 0
apic_seen: .long 0
.balign 16
    .skip 64
stack_end:
