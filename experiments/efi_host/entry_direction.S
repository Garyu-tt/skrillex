.intel_syntax noprefix
.text
sub rsp,48
lea rdi,[rsp+4]
mov dword ptr [rsp],0x55667788
mov dword ptr [rsp+36],0x12345678
mov eax,0x89abcdef
mov ecx,8
rep stosd
test rcx,rcx
jne fail
lea rdx,[rsp+36]
cmp rdi,rdx
jne fail
cmp dword ptr [rsp],0x55667788
jne fail
cmp dword ptr [rsp+36],0x12345678
jne fail
.irp offset,4,8,12,16,20,24,28,32
cmp dword ptr [rsp+\offset],0x89abcdef
jne fail
.endr
xor eax,eax
jmp finish
fail: mov eax,1
finish: add rsp,48
ret
