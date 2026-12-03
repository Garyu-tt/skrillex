/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
/* Stack: sector scratch at 64, FAT at 576, guarded output at 1096. */
sub rsp,1640
mov rbx,[rdx+96]
lea rcx,[rip+guid]
xor edx,edx
lea r8,[rsp+48]
call [rbx+0x140]
test rax,rax
jne fail
mov rbx,[rsp+48]
.macro sector
mov rcx,rbx
mov rax,[rbx+8]
mov edx,[rax]
mov r9d,512
mov [rsp+32],rdi
call [rbx+24]
test rax,rax
jne fail
.endm
lea rdi,[rsp+64]
mov r8d,2
sector
cmp dword ptr [rdi],0x49414843
jne fail
cmp dword ptr [rdi+4],0x2020204e
jne fail
cmp dword ptr [rdi+8],0x21545854
jne fail
movzx r12d,word ptr [rdi+26]
mov r13d,[rdi+28]
cmp r12d,2
jne fail
cmp r13d,517
jne fail
lea rdi,[rsp+576]
mov r8d,1
sector
lea r14,[rsp+1096]
mov byte ptr [r14-1],0x55
mov byte ptr [r14+r13],0x66
cluster:
lea r8d,[r12+1] /* first data sector 3, first cluster 2 */
lea rdi,[rsp+64]
sector
mov ecx,512
cmp r13d,ecx
jae copy
mov ecx,r13d
copy:
sub r13d,ecx
mov rsi,rdi
copy_words:
cmp ecx,8
jb copy_tail
mov rax,[rsi]
mov [r14],rax
add rsi,8
add r14,8
sub ecx,8
jmp copy_words
copy_tail:
test ecx,ecx
jz next_cluster
mov al,[rsi]
mov [r14],al
inc rsi
inc r14
dec ecx
jmp copy_tail
next_cluster:
mov eax,r12d
shr eax,1
add eax,r12d
movzx eax,word ptr [rsp+rax+576]
test r12b,1
jz even
shr eax,4
even:
and eax,0xfff
test r13d,r13d
jz eof
cmp eax,5
jne fail
mov r12d,eax
jmp cluster
eof:
cmp eax,0xff8
jb fail
lea rdi,[rsp+1096]
lea rax,[rdi+517]
cmp r14,rax
jne fail
cmp byte ptr [rdi-1],0x55
jne fail
cmp byte ptr [rdi+517],0x66
jne fail
cmp byte ptr [rdi],65
jne fail
mov ecx,510
check_zero:
inc rdi
cmp byte ptr [rdi],0
jne fail
dec ecx
jne check_zero
cmp byte ptr [rdi+1],90
jne fail
cmp dword ptr [rdi+2],0x4c494154
jne fail
cmp byte ptr [rdi+6],33
jne fail
xor eax,eax
jmp done
fail: mov eax,1
done: add rsp,1640
ret
guid: .byte 0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
