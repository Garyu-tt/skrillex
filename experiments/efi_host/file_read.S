/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
.ifdef ROOT_READ
.set FILE_INFO,1
.endif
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
.ifndef FILE_POSITION
open missing,1
mov rdi,0x800000000000000e
cmp rax,rdi
jne fail
open name,3
sub rdi,6
cmp rax,rdi
jne fail
.endif
open name,1
test rax,rax
jne fail
mov r15,[rsp+80]
.ifdef FILE_INFO
sub rsp,160
.ifdef ROOT_READ
mov rcx,r15
mov edx,2
call [r15+56]
test rax,rax
jne info_fail
mov ebp,2
.endif
mov qword ptr [rsp+40],0
xor r9d,r9d
call query_info
mov rdi,0x8000000000000005
cmp rax,rdi
jne info_fail
cmp qword ptr [rsp+40],100
jne info_fail
mov qword ptr [rsp+40],99
lea r9,[rsp+48]
mov byte ptr [r9],0x55
mov byte ptr [r9+100],0x66
call query_info
cmp rax,rdi
jne info_fail
cmp byte ptr [rsp+48],0x55
jne info_fail
cmp qword ptr [rsp+40],100
jne info_fail
read_full_info:
lea r9,[rsp+48]
call query_info
test rax,rax
jne info_fail
cmp qword ptr [rsp+40],100
jne info_fail
lea rsi,[rsp+48]
lea rdi,[rip+expected_info]
mov ecx,100
compare_info:
mov al,[rsi]
cmp al,[rdi]
jne info_fail
inc rsi
inc rdi
dec ecx
jne compare_info
cmp byte ptr [rsp+148],0x66
jne info_fail
.ifdef ROOT_READ
lea r9,[rsp+48]
call query_info
test rax,rax
jne info_fail
cmp qword ptr [rsp+40],0
jne info_fail
dec ebp
je check_child
mov rcx,r14
xor edx,edx
call [r14+56]
test rax,rax
jne info_fail
mov qword ptr [rsp+40],100
mov byte ptr [rsp+48],0
jmp read_full_info
check_child:
mov rcx,r15
lea rdx,[rsp+40]
call [r15+48]
test rax,rax
jne info_fail
cmp qword ptr [rsp+40],2
jne info_fail
.endif
add rsp,160
jmp close_file
info_fail:
add rsp,160
jmp fail
query_info:
.ifdef ROOT_READ
mov rcx,r14
lea rdx,[rsp+48]
mov r8,r9
jmp [r14+32]
.else
mov rcx,r15
lea rdx,[rip+info_guid]
lea r8,[rsp+48]
jmp [r15+64]
.endif
info_guid: .byte 0x92,0x6e,0x57,9,0x3f,0x6d,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
expected_info:
.quad 100,5,512
.macro timestamp month,day,hour,minute,second
.short 2024
.byte \month,\day,\hour,\minute,\second,0
.long 0
.short 0x07ff,0
.endm
timestamp 2,29,12,34,56
timestamp 3,1,0,0,0
timestamp 3,2,6,7,8
.quad 0x21
.short 80,82,79,66,69,46,84,88,84,0
.endif
.macro read count
mov eax,\count
call do_read
test rax,rax
jne fail
.endm
.ifdef FILE_POSITION
.macro position expected
mov rcx,r15
lea rdx,[rsp+104]
call [r15+48]
test rax,rax
jne fail
cmp qword ptr [rsp+104],\expected
jne fail
.endm
.macro seek offset
mov rcx,r15
mov rdx,\offset
call [r15+56]
test rax,rax
jne fail
.endm
position 0
read 3
position 3
seek 1
read 2
cmp qword ptr [rsp+88],2
jne fail
cmp word ptr [rsp+96],0x524b
jne fail
position 3
seek -2
mov eax,1
call do_read
mov rdi,0x8000000000000007
cmp rax,rdi
jne fail
seek -1
position 5
read 1
cmp qword ptr [rsp+88],0
jne fail
.else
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
.endif
close_file:
mov rcx,r15
call [r15+16]
test rax,rax
jne fail
.ifdef FILE_POSITION
mov rcx,r15
lea rdx,[rsp+104]
call [r15+48]
mov rdi,0x8000000000000002
cmp rax,rdi
jne fail
cmp qword ptr [rsp+104],5
jne fail
mov rcx,r15
xor edx,edx
call [r15+56]
cmp rax,rdi
jne fail
.endif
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
