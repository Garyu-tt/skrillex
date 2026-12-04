/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
sub rsp,616
mov rbx,[rdx+96]
lea rcx,[rip+guid]
xor edx,edx
lea r8,[rsp+48]
call [rbx+0x140]
test rax,rax
jne fail
mov rbx,[rsp+48]
lea rdi,[rsp+64]
xor r8d,r8d
call sector
test rax,rax
jne fail
cmp word ptr [rdi+11],512
jne fail
cmp byte ptr [rdi+13],1
jne fail
cmp byte ptr [rdi+16],1
jne fail
cmp word ptr [rdi+17],16
jne fail
movzx r12d,word ptr [rdi+14]
movzx r13d,word ptr [rdi+22]
add r13d,r12d /* root LBA, one 512-byte directory sector */
mov r8d,r12d
call sector
test rax,rax
jne fail
/* BOOT starts at even cluster 2. The chain probe requires a
 * non-adjacent odd successor 5 and its end marker, not the single mode. */
movzx r12d,word ptr [rdi+3]
and r12d,0xfff
.ifdef SKR_REQUIRE_SUBDIR_CHAIN
cmp r12d,5
jne fail
movzx eax,word ptr [rdi+7]
shr eax,4
cmp eax,0xff8
jb fail
.else
cmp r12d,0xff8
jb fail
xor r12d,r12d
.endif
movzx eax,word ptr [rdi+6]
and eax,0xfff
cmp eax,0xff8
jb fail
mov r8d,r13d
call sector
test rax,rax
jne fail
lea rsi,[rip+boot]
call find_name
test rax,rax
je fail
cmp byte ptr [rax+11],0x10
jne fail
movzx r8d,word ptr [rax+26]
cmp r8d,2
jne fail
lea r8d,[r13+r8-1] /* root+1+(cluster-2) */
call sector
test rax,rax
jne fail
lea rsi,[rip+config]
call find_name
test rax,rax
.ifdef SKR_REQUIRE_SUBDIR_CHAIN
jne fail /* The intended match must reside on the linked cluster. */
.else
jne check_missing
.endif
test edx,edx /* A zero end marker differs from a full sector. */
jne fail
test r12d,r12d
je fail
lea r8d,[r13+r12-1]
call sector
test rax,rax
jne fail
check_missing:
mov r14,0x6655555555555577
mov [rsp+584],r14
lea rsi,[rip+missing]
call find_name
test rax,rax
jne fail
cmp [rsp+584],r14
jne fail
lea rsi,[rip+config]
call find_name
test rax,rax
je fail
cmp byte ptr [rax+11],0x21
jne fail
mov r15d,[rax+28]
cmp r15d,4
jne fail
movzx r8d,word ptr [rax+26]
cmp r8d,4
jne fail
lea r8d,[r13+r8-1]
call sector
test rax,rax
jne fail
xor ecx,ecx
copy:
mov al,[rdi+rcx]
mov [rsp+585+rcx],al
inc ecx
cmp ecx,r15d
jb copy
/* Guards, four file bytes, and untouched tail of the output buffer. */
mov rax,0x6655550a656e6f77
cmp [rsp+584],rax
jne fail
xor eax,eax
jmp done
fail: mov eax,1
done: add rsp,616
ret
/* Tail-call preserves the x64 home area; arg 5 lives at entry RSP+40. */
sector:
mov rcx,rbx
mov rax,[rbx+8]
mov edx,[rax]
mov r9d,512
mov [rsp+40],rdi
jmp [rbx+24]
/* One fixed directory sector, exact 11-byte short names, zero ends list. */
find_name:
mov rax,rdi
mov edx,16
entry:
cmp byte ptr [rax],0
je absent
xor ecx,ecx
compare:
mov r8b,[rax+rcx]
cmp r8b,[rsi+rcx]
jne advance
inc ecx
cmp ecx,11
jb compare
ret
advance:
add rax,32
dec edx
jne entry
absent:
xor eax,eax
ret
boot: .ascii "BOOT       "
config: .ascii "CONFIG  TXT"
missing: .ascii "MISSING TXT"
guid: .byte 0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
