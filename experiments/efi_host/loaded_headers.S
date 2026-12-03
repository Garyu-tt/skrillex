/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
mov rbx,[rdx+96]
sub rsp,72
mov r9,rcx
lea rdx,[rip+guid]
lea r8,[rsp+56]
mov qword ptr [rsp+32],0
mov dword ptr [rsp+40],2
call [rbx+0x118]
test rax,rax
jne finish
mov rsi,[rsp+56]
cmp dword ptr [rsi],0x1000
jne fail
cmp qword ptr [rsi+16],0x5000
jne fail
cmp qword ptr [rsi+24],0
jne fail
cmp qword ptr [rsi+64],0x10000
jne fail
mov rdi,[rsi+64]
mov eax,[rdi+60]
cmp dword ptr [rdi+rax],0x4550
jne fail
cmp word ptr [rdi],0x5a4d
jne fail
.ifdef WRITE_HEADER
mov [rdi],eax
.endif
.ifdef ENTER_HEADER
jmp rdi
.endif
.ifdef ABOVE_HEADER
mov eax,[rdi+512]
.endif
cmp qword ptr [rsi+72],0x2000
jne fail
cmp dword ptr [rsi+80],1
jne fail
cmp dword ptr [rsi+84],2
jne fail
lea rdx,[rip+guid+1]
call [rbx+0x118]
mov rdi,0x8000000000000003
cmp rax,rdi
jne fail
cmp qword ptr [rsp+56],0
jne fail
mov qword ptr [rsp+56],13
mov dword ptr [rsp+40],0
call [rbx+0x118]
dec rdi
cmp rax,rdi
jne fail
cmp qword ptr [rsp+56],13
jne fail
xor eax,eax
jmp finish
fail: mov eax,1
finish: add rsp,72
ret
guid: .byte 0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b,0
