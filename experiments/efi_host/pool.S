/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
mov rbx,[rdx+96]
sub rsp,56
mov ecx,2
mov edx,24
lea r8,[rsp+40]
call [rbx+64]
test rax,rax
jne fail
mov rsi,[rsp+40]
cmp rsi,0x8000
jne fail
mov dword ptr [rsi],0x1234
mov dword ptr [rsi+20],0x9876
mov ecx,2
mov edx,24
lea r8,[rsp+40]
call [rbx+64]
mov rdi,0x8000000000000009
cmp rax,rdi
jne fail
cmp [rsp+40],rsi
jne fail
lea rcx,[rsi+8]
call [rbx+72]
mov rdi,0x8000000000000002
cmp rax,rdi
jne fail
mov rcx,rsi
mov edx,1
call [rbx+48]
mov rdi,0x800000000000000e
cmp rax,rdi
jne fail
cmp dword ptr [rsi],0x1234
jne fail
cmp dword ptr [rsi+20],0x9876
jne fail
mov rcx,rsi
call [rbx+72]
test rax,rax
jne fail
mov rcx,rsi
call [rbx+72]
mov rdi,0x8000000000000002
cmp rax,rdi
jne fail
xor eax,eax
jmp done
fail: mov eax,1
done: add rsp,56
ret
