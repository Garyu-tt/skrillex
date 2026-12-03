/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
mov r12,rcx
mov rbx,[rdx+96]
sub rsp,120
mov ecx,2
lea rdx,[rip+block]
xor r8d,r8d
lea r9,[rsp+56]
lea rax,[rsp+64]
mov [rsp+32],rax
call [rbx+0x138]
test rax,rax
jne fail
mov rcx,[rsp+64]
mov r13,[rcx]
call [rbx+72]
test rax,rax
jne fail
mov rcx,r13
lea rdx,[rip+fs_guid]
lea r8,[rsp+64]
mov r9,r12
mov qword ptr [rsp+32],0
mov dword ptr [rsp+40],2
call [rbx+0x118]
test rax,rax
jne fail
mov rcx,[rsp+64]
lea rdx,[rsp+72]
call [rcx+8]
test rax,rax
jne fail
mov r14,[rsp+72]
.macro open name,mode
lea r8,[rip+\name]
mov r9d,\mode
call do_open
.endm
open missing,1
mov rdi,0x800000000000000e
cmp rax,rdi
jne fail
open name,3
sub rdi,6
cmp rax,rdi
jne fail
open name,1
test rax,rax
jne fail
mov r15,[rsp+80]
.macro read count
mov eax,\count
call do_read
test rax,rax
jne fail
.endm
mov rcx,r15
lea rdx,[rsp+88]
mov qword ptr [rdx],1
lea r8,[rsp+96]
call [r15+40]
cmp rax,rdi
jne fail
read 2
cmp qword ptr [rsp+88],2
jne fail
cmp word ptr [rsp+96],0x4b53
jne fail
read 8
cmp qword ptr [rsp+88],3
jne fail
cmp word ptr [rsp+96],0x2152
jne fail
cmp byte ptr [rsp+98],10
jne fail
read 1
cmp qword ptr [rsp+88],0
jne fail
mov rcx,r15
call [r15+16]
test rax,rax
jne fail
mov rcx,r14
call [r14+16]
jmp done
fail: mov eax,1
done: add rsp,120
ret
do_open:
mov rcx,r14
lea rdx,[rsp+88]
mov qword ptr [rsp+40],0
jmp [r14+8]
do_read:
mov rcx,r15
lea rdx,[rsp+96]
mov [rdx],rax
lea r8,[rsp+104]
jmp [r15+32]
block: .byte 0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
fs_guid: .byte 0x22,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
name: .short 80,82,79,66,69,46,84,88,84,0
missing: .short 88,0
