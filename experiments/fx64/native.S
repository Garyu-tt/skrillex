/* SysV x86-64. Preserve the caller's floating-point environment. */
.text
.globl roundtrip
.type roundtrip,@function
roundtrip:
    fxsave64 (%rdx)
    fxrstor64 (%rdi)
    fxsave64 (%rsi)
    fxrstor64 (%rdx)
    ret
.section .note.GNU-stack,"",@progbits
