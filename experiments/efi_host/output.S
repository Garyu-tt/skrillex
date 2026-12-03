/* SPDX-License-Identifier: GPL-3.0-or-later */
.text
    push %rbx
    sub $32,%rsp
    mov 64(%rdx),%rbx
    mov %rbx,%rcx
    lea message(%rip),%rdx
    call *8(%rbx)
    test %rax,%rax
    jne done
    mov %rbx,%rcx
    xor %edx,%edx
    call *8(%rbx)
    movabs $0x8000000000000007,%rdx
    sub %rdx,%rax
done:
    add $32,%rsp
    pop %rbx
    ret
.balign 2
message:
    .short 72,105,27,91,13,10,0
