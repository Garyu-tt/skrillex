<hardware.isra.0>:
    34a0:	41 54                	push   %r12
    34a2:	49 89 fa             	mov    %rdi,%r10
    34a5:	49 89 cb             	mov    %rcx,%r11
    34a8:	55                   	push   %rbp
    34a9:	53                   	push   %rbx
    34aa:	31 db                	xor    %ebx,%ebx
    34ac:	48 81 ec 10 06 00 00 	sub    $0x610,%rsp
    34b3:	48 8b ac 24 38 06 00 00 	mov    0x638(%rsp),%rbp
    34bb:	44 8b a4 24 40 06 00 00 	mov    0x640(%rsp),%r12d
    34c3:	83 fe 02             	cmp    $0x2,%esi
    34c6:	74 0f                	je     34d7 <hardware.isra.0+0x37>
    34c8:	48 bd 21 10 fb ea d9 c8 b7 a6 	movabs $0xa6b7c8d9eafb1021,%rbp
    34d2:	bb 03 00 00 00       	mov    $0x3,%ebx
    34d7:	31 c0                	xor    %eax,%eax
    34d9:	b9 40 00 00 00       	mov    $0x40,%ecx
    34de:	48 89 6c 24 08       	mov    %rbp,0x8(%rsp)
    34e3:	48 8d bc 24 10 02 00 00 	lea    0x210(%rsp),%rdi
    34eb:	f3 48 ab             	rep stos %rax,%es:(%rdi)
    34ee:	b8 80 1f 00 00       	mov    $0x1f80,%eax
    34f3:	66 44 89 a4 24 10 02 00 00 	mov    %r12w,0x210(%rsp)
    34fc:	66 89 84 24 28 02 00 00 	mov    %ax,0x228(%rsp)
    3504:	0f b7 84 24 30 06 00 00 	movzwl 0x630(%rsp),%eax
    350c:	c6 84 24 13 02 00 00 02 	movb   $0x2,0x213(%rsp)
    3514:	88 9c 24 14 02 00 00 	mov    %bl,0x214(%rsp)
    351b:	4c 89 9c 24 30 02 00 00 	mov    %r11,0x230(%rsp)
    3523:	66 44 89 84 24 38 02 00 00 	mov    %r8w,0x238(%rsp)
    352c:	4c 89 8c 24 40 02 00 00 	mov    %r9,0x240(%rsp)
    3534:	66 89 84 24 48 02 00 00 	mov    %ax,0x248(%rsp)
    353c:	85 f6                	test   %esi,%esi
    353e:	75 20                	jne    3560 <hardware.isra.0+0xc0>
    3540:	83 fa 05             	cmp    $0x5,%edx
    3543:	0f 87 b6 dc ff ff    	ja     11ff <hardware.isra.0.cold>
    3549:	48 8d 0d f0 67 00 00 	lea    0x67f0(%rip),%rcx        # 9d40 <_IO_stdin_used+0xd40>
    3550:	89 d2                	mov    %edx,%edx
    3552:	48 63 04 91          	movslq (%rcx,%rdx,4),%rax
    3556:	48 01 c8             	add    %rcx,%rax
    3559:	ff e0                	jmp    *%rax
    355b:	0f 1f 44 00 00       	nopl   0x0(%rax,%rax,1)
    3560:	83 fe 01             	cmp    $0x1,%esi
    3563:	74 2b                	je     3590 <hardware.isra.0+0xf0>
    3565:	83 fe 02             	cmp    $0x2,%esi
    3568:	0f 84 e2 01 00 00    	je     3750 <hardware.isra.0+0x2b0>
    356e:	83 fa 04             	cmp    $0x4,%edx
    3571:	0f 87 88 dc ff ff    	ja     11ff <hardware.isra.0.cold>
    3577:	48 8d 0d da 67 00 00 	lea    0x67da(%rip),%rcx        # 9d58 <_IO_stdin_used+0xd58>
    357e:	89 d2                	mov    %edx,%edx
    3580:	48 63 04 91          	movslq (%rcx,%rdx,4),%rax
    3584:	48 01 c8             	add    %rcx,%rax
    3587:	ff e0                	jmp    *%rax
    3589:	0f 1f 80 00 00 00 00 	nopl   0x0(%rax)
    3590:	85 d2                	test   %edx,%edx
    3592:	0f 84 d3 01 00 00    	je     376b <hardware.isra.0+0x2cb>
    3598:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    359e:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    35a7:	dd e1                	fucom  %st(1)
    35a9:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    35b2:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    35b8:	0f b6 84 24 32 04 00 00 	movzbl 0x432(%rsp),%eax
    35c0:	0f b6 94 24 31 04 00 00 	movzbl 0x431(%rsp),%edx
    35c8:	48 c1 e0 10          	shl    $0x10,%rax
    35cc:	48 c1 e2 08          	shl    $0x8,%rdx
    35d0:	48 09 d0             	or     %rdx,%rax
    35d3:	0f b6 94 24 30 04 00 00 	movzbl 0x430(%rsp),%edx
    35db:	48 09 d0             	or     %rdx,%rax
    35de:	0f b6 94 24 33 04 00 00 	movzbl 0x433(%rsp),%edx
    35e6:	48 c1 e2 18          	shl    $0x18,%rdx
    35ea:	48 09 d0             	or     %rdx,%rax
    35ed:	0f b6 94 24 34 04 00 00 	movzbl 0x434(%rsp),%edx
    35f5:	48 c1 e2 20          	shl    $0x20,%rdx
    35f9:	48 09 c2             	or     %rax,%rdx
    35fc:	0f b6 84 24 35 04 00 00 	movzbl 0x435(%rsp),%eax
    3604:	48 c1 e0 28          	shl    $0x28,%rax
    3608:	48 09 d0             	or     %rdx,%rax
    360b:	0f b6 94 24 36 04 00 00 	movzbl 0x436(%rsp),%edx
    3613:	48 c1 e2 30          	shl    $0x30,%rdx
    3617:	48 09 c2             	or     %rax,%rdx
    361a:	0f b6 84 24 37 04 00 00 	movzbl 0x437(%rsp),%eax
    3622:	48 c1 e0 38          	shl    $0x38,%rax
    3626:	48 09 d0             	or     %rdx,%rax
    3629:	49 89 02             	mov    %rax,(%r10)
    362c:	0f b7 84 24 38 04 00 00 	movzwl 0x438(%rsp),%eax
    3634:	66 41 89 42 08       	mov    %ax,0x8(%r10)
    3639:	48 8b 44 24 08       	mov    0x8(%rsp),%rax
    363e:	49 89 42 10          	mov    %rax,0x10(%r10)
    3642:	0f b7 84 24 12 04 00 00 	movzwl 0x412(%rsp),%eax
    364a:	66 41 89 42 18       	mov    %ax,0x18(%r10)
    364f:	0f b6 84 24 14 04 00 00 	movzbl 0x414(%rsp),%eax
    3657:	41 88 42 1a          	mov    %al,0x1a(%r10)
    365b:	48 81 c4 10 06 00 00 	add    $0x610,%rsp
    3662:	4c 89 d0             	mov    %r10,%rax
    3665:	5b                   	pop    %rbx
    3666:	5d                   	pop    %rbp
    3667:	41 5c                	pop    %r12
    3669:	c3                   	ret
    366a:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3670:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3679:	d9 fc                	frndint
    367b:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3684:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    368a:	e9 29 ff ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    368f:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3695:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    369e:	d8 e1                	fsub   %st(1),%st
    36a0:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    36a9:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    36af:	e9 04 ff ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    36b4:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    36ba:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    36c3:	d8 c9                	fmul   %st(1),%st
    36c5:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    36ce:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    36d4:	e9 df fe ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    36d9:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    36df:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    36e8:	d8 f1                	fdiv   %st(1),%st
    36ea:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    36f3:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    36f9:	e9 ba fe ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    36fe:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3704:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    370d:	d9 fa                	fsqrt
    370f:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3718:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    371e:	e9 95 fe ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    3723:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3729:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3732:	d8 c1                	fadd   %st(1),%st
    3734:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    373d:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3743:	e9 70 fe ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    3748:	0f 1f 84 00 00 00 00 00 	nopl   0x0(%rax,%rax,1)
    3750:	83 fa 04             	cmp    $0x4,%edx
    3753:	0f 87 a6 da ff ff    	ja     11ff <hardware.isra.0.cold>
    3759:	48 8d 0d 0c 66 00 00 	lea    0x660c(%rip),%rcx        # 9d6c <_IO_stdin_used+0xd6c>
    3760:	89 d2                	mov    %edx,%edx
    3762:	48 63 04 91          	movslq (%rcx,%rdx,4),%rax
    3766:	48 01 c8             	add    %rcx,%rax
    3769:	ff e0                	jmp    *%rax
    376b:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3771:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    377a:	d8 d1                	fcom   %st(1)
    377c:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3785:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    378b:	e9 28 fe ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    3790:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3796:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    379f:	db 5c 24 08          	fistpl 0x8(%rsp)
    37a3:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    37ac:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    37b2:	e9 01 fe ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    37b7:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    37bd:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    37c6:	df 7c 24 08          	fistpll 0x8(%rsp)
    37ca:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    37d3:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    37d9:	e9 da fd ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    37de:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    37e4:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    37ed:	d9 5c 24 08          	fstps  0x8(%rsp)
    37f1:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    37fa:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3800:	e9 b3 fd ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    3805:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    380b:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3814:	dd 5c 24 08          	fstpl  0x8(%rsp)
    3818:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3821:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3827:	e9 8c fd ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    382c:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3832:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    383b:	df 5c 24 08          	fistps 0x8(%rsp)
    383f:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3848:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    384e:	e9 65 fd ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    3853:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3859:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3862:	db 44 24 08          	fildl  0x8(%rsp)
    3866:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    386f:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3875:	e9 3e fd ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    387a:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3880:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3889:	df 44 24 08          	filds  0x8(%rsp)
    388d:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3896:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    389c:	e9 17 fd ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    38a1:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    38a7:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    38b0:	dd 44 24 08          	fldl   0x8(%rsp)
    38b4:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    38bd:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    38c3:	e9 f0 fc ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    38c8:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    38ce:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    38d7:	d9 44 24 08          	flds   0x8(%rsp)
    38db:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    38e4:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    38ea:	e9 c9 fc ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    38ef:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    38f5:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    38fe:	df 6c 24 08          	fildll 0x8(%rsp)
    3902:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    390b:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3911:	e9 a2 fc ff ff       	jmp    35b8 <hardware.isra.0+0x118>
    3916:	66 2e 0f 1f 84 00 00 00 00 00 	cs nopw 0x0(%rax,%rax,1)
