/* SPDX-License-Identifier: GPL-3.0-or-later */
.intel_syntax noprefix
.text
mov rbx,[rdx+96]
sub rsp,184
/* Confirm the six free pages and initial map key. */
call get_map
test rax,rax
jne fail
cmp dword ptr [rsp+96],7
jne fail
cmp qword ptr [rsp+120],6
jne fail
cmp qword ptr [rsp+64],1
jne fail
/* The highest byte of page six is one byte past the supplied ceiling. */
mov qword ptr [rsp+48],0xdffe
mov r8d,6
call allocate
call check_error
cmp qword ptr [rsp+48],0xdffe
jne fail
mov eax,0xffffffff
mov [rsp+48],rax
mov r8d,7
call allocate
call check_error
call get_map
test rax,rax
jne fail
cmp qword ptr [rsp+64],1
jne fail
cmp dword ptr [rsp+96],7
jne fail
cmp qword ptr [rsp+120],6
jne fail
mov qword ptr [rsp+48],0xdfff
mov r8d,6
call allocate
test rax,rax
jne fail
mov rdi,[rsp+48]
cmp rdi,0x8000
jne fail
mov ecx,6
touch_page:
mov [rdi+4092],ecx
cmp [rdi+4092],ecx
jne fail
add rdi,4096
sub ecx,1
jne touch_page
call get_map
test rax,rax
jne fail
cmp qword ptr [rsp+64],2
jne fail
cmp dword ptr [rsp+96],2
jne fail
cmp qword ptr [rsp+104],0x8000
jne fail
cmp qword ptr [rsp+120],6
jne fail
xor eax,eax
finish:
add rsp,184
ret
fail:
mov eax,1
jmp finish
allocate:
mov ecx,1
mov edx,2
lea r9,[rsp+56]
jmp [rbx+40]
get_map:
mov qword ptr [rsp+64],40
lea rcx,[rsp+64]
lea rdx,[rsp+104]
lea r8,[rsp+72]
lea r9,[rsp+80]
lea rax,[rsp+88]
mov [rsp+40],rax
jmp [rbx+56]
check_error:
mov rdx,0x8000000000000009
cmp rax,rdx
je error_ok
add rsp,8
jmp fail
error_ok:
ret
