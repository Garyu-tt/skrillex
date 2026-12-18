
/workspace/scratch/36b210e80f6e/skrillex-cet-rdssp/docs/evidence/p1-cet-rdssp-20261218/original-ld-neighborhood.bin:     file format binary


Disassembly of section .data:

0000000000026020 <.data>:
   26020:	18 4c 89 77          	sbb    %cl,0x77(%rcx,%rcx,4)
   26024:	20 4c 89 7f          	and    %cl,0x7f(%rcx,%rcx,4)
   26028:	28 48 8d             	sub    %cl,-0x73(%rax)
   2602b:	54                   	push   %rsp
   2602c:	24 08                	and    $0x8,%al
   2602e:	48 33 15 3b 1a 01 00 	xor    0x11a3b(%rip),%rdx        # 0x37a70
   26035:	48 c1 c2 11          	rol    $0x11,%rdx
   26039:	48 89 57 30          	mov    %rdx,0x30(%rdi)
   2603d:	48 8b 04 24          	mov    (%rsp),%rax
   26041:	90                   	nop
   26042:	48 33 05 27 1a 01 00 	xor    0x11a27(%rip),%rax        # 0x37a70
   26049:	48 c1 c0 11          	rol    $0x11,%rax
   2604d:	48 89 47 38          	mov    %rax,0x38(%rdi)
   26051:	31 c0                	xor    %eax,%eax
   26053:	f3 48 0f 1e c8       	rdsspq %rax
   26058:	48 89 47 58          	mov    %rax,0x58(%rdi)
   2605c:	31 c0                	xor    %eax,%eax
   2605e:	c3                   	ret
   2605f:	90                   	nop
   26060:	f3 0f 1e fa          	endbr64
   26064:	4c 8b 47 30          	mov    0x30(%rdi),%r8
   26068:	4c 8b 4f 08          	mov    0x8(%rdi),%r9
   2606c:	48 8b 57 38          	mov    0x38(%rdi),%rdx
   26070:	49 c1 c8 11          	ror    $0x11,%r8
   26074:	4c 33 05 f5 19 01 00 	xor    0x119f5(%rip),%r8        # 0x37a70
   2607b:	49 c1 c9 11          	ror    $0x11,%r9
   2607f:	4c                   	rex.WR
