/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
mov rbx,[rdx+96]
sub rsp,584
lea rcx,[rip+guid]
xor edx,edx
lea r8,[rsp+48]
call [rbx+0x140]
test rax,rax
jne finish
mov rbx,[rsp+48]
mov rsi,[rbx+8]
cmp dword ptr [rsi+12],512
jne fail
cmp qword ptr [rsi+24],7
jne fail
cmp byte ptr [rsi+7],1
jne fail
lea rdi,[rsp+64]
.macro transfer slot, lba, size, media_delta=0
mov rcx,rbx
mov edx,[rsi]
add edx,\media_delta
mov r8d,\lba
mov r9d,\size
mov [rsp+32],rdi
call [rbx+\slot]
.endm
transfer 24,0,512
test rax,rax
jne fail
cmp word ptr [rdi+510],0xaa55
jne fail
transfer 24,3,512
test rax,rax
jne fail
cmp dword ptr [rdi],0x21524b53
jne fail
cmp byte ptr [rdi+4],10
jne fail
transfer 32,3,512
mov r12,0x8000000000000008
cmp rax,r12
jne fail
transfer 24,7,1024
mov r12,0x8000000000000002
cmp rax,r12
jne fail
transfer 24,3,511
add r12,2
cmp rax,r12
jne fail
transfer 24,3,512,1
add r12,9
cmp rax,r12
jne fail
cmp dword ptr [rdi],0x21524b53
jne fail
xor eax,eax
finish:
add rsp,584
ret
fail:
mov eax,1
jmp finish
guid:
.byte 0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
