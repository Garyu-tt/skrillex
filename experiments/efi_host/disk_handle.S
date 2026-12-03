/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
mov r12,rcx
mov rbx,[rdx+96]
sub rsp,600
.macro locate guid
lea rdx,[rip+\guid]
call do_locate
.endm
.macro open guid, handle
mov rcx,\handle
lea rdx,[rip+\guid]
lea r8,[rsp+72]
call do_open
.endm
locate block
test rax,rax
jne fail
cmp qword ptr [rsp+56],1
jne fail
mov rcx,[rsp+64]
mov r13,[rcx]
call [rbx+72]
test rax,rax
jne fail
locate path
test rax,rax
jne fail
mov rcx,[rsp+64]
cmp [rcx],r13
jne fail
call [rbx+72]
test rax,rax
jne fail
open path,r13
test rax,rax
jne fail
mov rdi,[rsp+72]
cmp dword ptr [rdi],0x00140401
jne fail
cmp dword ptr [rdi+20],0x0004ff7f
jne fail
open block,r13
test rax,rax
jne fail
mov rcx,[rsp+72]
mov rax,[rcx+8]
mov edx,[rax]
mov r8d,3
mov r9d,512
lea rdi,[rsp+80]
mov [rsp+32],rdi
call [rcx+24]
test rax,rax
jne fail
cmp dword ptr [rdi],0x21524b53
jne fail
cmp byte ptr [rdi+4],10
jne fail
open block,123
mov rdi,0x8000000000000002
cmp rax,rdi
jne fail
open unknown,r13
inc rdi
cmp rax,rdi
jne fail
locate unknown
add rdi,11
cmp rax,rdi
jne fail
xor eax,eax
jmp done
fail: mov eax,1
done: add rsp,600
ret
do_locate:
mov ecx,2
xor r8d,r8d
lea r9,[rsp+64]
lea rax,[rsp+72]
mov [rsp+40],rax
jmp [rbx+0x138]
do_open:
mov r9,r12
mov qword ptr [rsp+40],0
mov qword ptr [rsp+48],2
jmp [rbx+0x118]
block: .byte 0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
path: .byte 0x91,0x6e,0x57,0x09,0x3f,0x6d,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
unknown: .zero 16
