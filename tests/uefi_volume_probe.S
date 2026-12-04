/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Guest Microsoft x64 ABI calls against the read-only fixture partition. */
.text
.global _start
_start:
    subq $0x258,%rsp
    movq 96(%rdx),%rax
    movq 152(%rax),%rax
    movq %rax,0x240(%rsp)
    leaq img_guid(%rip),%rdx
    leaq 0x230(%rsp),%r8
    call *%rax
    testq %rax,%rax
    jne fail
    movq 0x230(%rsp),%rax
    movq 24(%rax),%rcx
    testq %rcx,%rcx
    je fail
    movq %rcx,0x248(%rsp)
    leaq path_guid(%rip),%rdx
    leaq 0x230(%rsp),%r8
    call *0x240(%rsp)
    testq %rax,%rax
    jne fail
    movq 0x230(%rsp),%rax
    cmpl $0x002a0104,(%rax)
    jne fail
    movq 0x248(%rsp),%rcx
    leaq block_guid(%rip),%rdx
    leaq 0x230(%rsp),%r8
    call *0x240(%rsp)
    testq %rax,%rax
    jne fail
    movq 0x230(%rsp),%rcx
    movq 8(%rcx),%rax
    cmpw $0x0101,6(%rax) /* logical partition and read only */
    jne fail
    movl (%rax),%edx
    movl %edx,0x238(%rsp)
    xorq %r8,%r8 /* relative LBA 0 */
    movl $512,%r9d
    leaq 0x28(%rsp),%rax
    movq %rax,0x20(%rsp)
    call *24(%rcx)
    testq %rax,%rax
    jne fail
    cmpl $0x33544146,122(%rsp) /* FAT3 at boot-sector offset 82 */
    jne fail
    cmpw $0xaa55,550(%rsp)
    jne fail
    /* Rejected read must preserve the sentinel and completed sector. */
    movq 0x230(%rsp),%rcx
    movl 0x238(%rsp),%edx
    movabs $-1,%r8
    movl $512,%r9d
    call *24(%rcx)
    movabs $0x8000000000000002,%rdx
    cmpq %rdx,%rax
    jne fail
    cmpl $0x33544146,122(%rsp)
    jne fail
    movq 0x230(%rsp),%rcx
    call *32(%rcx)
    movabs $0x8000000000000008,%rdx
    cmpq %rdx,%rax
    jne fail
    xorq %rax,%rax
    jmp done
fail:
    movl $1,%eax
done:
    addq $0x258,%rsp
    ret
img_guid:
    .byte 0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b
path_guid:
    .byte 0x91,0x6e,0x57,0x09,0x3f,0x6d,0xd2,0x11,0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b
block_guid:
    .byte 0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b
