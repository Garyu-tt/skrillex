/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tiny freestanding PE EFI application for the bounded firmware probe. */
.text
.global _start
_start:
    subq $0x48,%rsp
    movq %rcx,0x28(%rsp)
    movq %rdx,0x30(%rsp)
    movq 96(%rdx),%rax
    movq 152(%rax),%rax
    movq %rax,0x38(%rsp)
    leaq guid(%rip),%rdx
    leaq 0x20(%rsp),%r8
    call *%rax
    testq %rax,%rax
    jne failed
    movq 0x20(%rsp),%rdx
    cmpl $0x1000,(%rdx)
    jne failed
    movq 0x30(%rsp),%rax
    cmpq %rax,16(%rdx)
    jne failed
    movq 64(%rdx),%rax
    cmpq $0x400000,%rax
    jne failed
    movq 72(%rdx),%rax
    testq %rax,%rax
    je failed
    movq 24(%rdx),%rax
    testq %rax,%rax
    jne failed
    movq $0x1234,0x20(%rsp)
    movq 0x28(%rsp),%rcx
    leaq wrong_guid(%rip),%rdx
    leaq 0x20(%rsp),%r8
    call *0x38(%rsp)
    movabs $0x8000000000000003,%rdx
    cmpq %rdx,%rax
    jne failed
    cmpq $0x1234,0x20(%rsp)
    jne failed
    xorq %rcx,%rcx
    leaq guid(%rip),%rdx
    leaq 0x20(%rsp),%r8
    call *0x38(%rsp)
    movabs $0x8000000000000002,%rdx
    cmpq %rdx,%rax
    jne failed
    cmpq $0x1234,0x20(%rsp)
    jne failed
    movq 0x28(%rsp),%rcx
    leaq guid(%rip),%rdx
    movq %rdx,%r8 /* a bad output in RX image must not change its GUID */
    call *0x38(%rsp)
    movabs $0x8000000000000002,%rdx
    cmpq %rdx,%rax
    jne failed
    xorq %rax,%rax
    jmp done
failed:
    movl $1,%eax
done:
    addq $0x48,%rsp
    ret
guid:
    .byte 0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b
wrong_guid:
    .zero 16
