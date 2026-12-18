<hardware.constprop.0.isra.0>:
    3020:	41 54                	push   %r12
    3022:	41 89 f3             	mov    %esi,%r11d
    3025:	49 89 fa             	mov    %rdi,%r10
    3028:	48 89 ce             	mov    %rcx,%rsi
    302b:	49 bc 21 10 fb ea d9 c8 b7 a6 	movabs $0xa6b7c8d9eafb1021,%r12
    3035:	55                   	push   %rbp
    3036:	bd 03 00 00 00       	mov    $0x3,%ebp
    303b:	53                   	push   %rbx
    303c:	48 81 ec 10 06 00 00 	sub    $0x610,%rsp
    3043:	8b 9c 24 38 06 00 00 	mov    0x638(%rsp),%ebx
    304a:	41 83 fb 02          	cmp    $0x2,%r11d
    304e:	75 05                	jne    3055 <hardware.constprop.0.isra.0+0x35>
    3050:	45 31 e4             	xor    %r12d,%r12d
    3053:	31 ed                	xor    %ebp,%ebp
    3055:	31 c0                	xor    %eax,%eax
    3057:	b9 40 00 00 00       	mov    $0x40,%ecx
    305c:	4c 89 64 24 08       	mov    %r12,0x8(%rsp)
    3061:	48 8d bc 24 10 02 00 00 	lea    0x210(%rsp),%rdi
    3069:	f3 48 ab             	rep stos %rax,%es:(%rdi)
    306c:	b8 80 1f 00 00       	mov    $0x1f80,%eax
    3071:	66 89 9c 24 10 02 00 00 	mov    %bx,0x210(%rsp)
    3079:	66 89 84 24 28 02 00 00 	mov    %ax,0x228(%rsp)
    3081:	0f b7 84 24 30 06 00 00 	movzwl 0x630(%rsp),%eax
    3089:	c6 84 24 13 02 00 00 02 	movb   $0x2,0x213(%rsp)
    3091:	40 88 ac 24 14 02 00 00 	mov    %bpl,0x214(%rsp)
    3099:	48 89 b4 24 30 02 00 00 	mov    %rsi,0x230(%rsp)
    30a1:	66 44 89 84 24 38 02 00 00 	mov    %r8w,0x238(%rsp)
    30aa:	4c 89 8c 24 40 02 00 00 	mov    %r9,0x240(%rsp)
    30b2:	66 89 84 24 48 02 00 00 	mov    %ax,0x248(%rsp)
    30ba:	45 85 db             	test   %r11d,%r11d
    30bd:	75 21                	jne    30e0 <hardware.constprop.0.isra.0+0xc0>
    30bf:	83 fa 05             	cmp    $0x5,%edx
    30c2:	0f 87 32 e1 ff ff    	ja     11fa <hardware.constprop.0.isra.0.cold>
    30c8:	48 8d 0d 31 6c 00 00 	lea    0x6c31(%rip),%rcx        # 9d00 <_IO_stdin_used+0xd00>
    30cf:	89 d2                	mov    %edx,%edx
    30d1:	48 63 04 91          	movslq (%rcx,%rdx,4),%rax
    30d5:	48 01 c8             	add    %rcx,%rax
    30d8:	ff e0                	jmp    *%rax
    30da:	66 0f 1f 44 00 00    	nopw   0x0(%rax,%rax,1)
    30e0:	41 83 fb 01          	cmp    $0x1,%r11d
    30e4:	74 2a                	je     3110 <hardware.constprop.0.isra.0+0xf0>
    30e6:	41 83 fb 02          	cmp    $0x2,%r11d
    30ea:	0f 84 e0 01 00 00    	je     32d0 <hardware.constprop.0.isra.0+0x2b0>
    30f0:	83 fa 04             	cmp    $0x4,%edx
    30f3:	0f 87 01 e1 ff ff    	ja     11fa <hardware.constprop.0.isra.0.cold>
    30f9:	48 8d 0d 18 6c 00 00 	lea    0x6c18(%rip),%rcx        # 9d18 <_IO_stdin_used+0xd18>
    3100:	89 d2                	mov    %edx,%edx
    3102:	48 63 04 91          	movslq (%rcx,%rdx,4),%rax
    3106:	48 01 c8             	add    %rcx,%rax
    3109:	ff e0                	jmp    *%rax
    310b:	0f 1f 44 00 00       	nopl   0x0(%rax,%rax,1)
    3110:	85 d2                	test   %edx,%edx
    3112:	0f 84 d3 01 00 00    	je     32eb <hardware.constprop.0.isra.0+0x2cb>
    3118:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    311e:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3127:	dd e1                	fucom  %st(1)
    3129:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3132:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3138:	0f b6 84 24 32 04 00 00 	movzbl 0x432(%rsp),%eax
    3140:	0f b6 94 24 31 04 00 00 	movzbl 0x431(%rsp),%edx
    3148:	48 c1 e0 10          	shl    $0x10,%rax
    314c:	48 c1 e2 08          	shl    $0x8,%rdx
    3150:	48 09 d0             	or     %rdx,%rax
    3153:	0f b6 94 24 30 04 00 00 	movzbl 0x430(%rsp),%edx
    315b:	48 09 d0             	or     %rdx,%rax
    315e:	0f b6 94 24 33 04 00 00 	movzbl 0x433(%rsp),%edx
    3166:	48 c1 e2 18          	shl    $0x18,%rdx
    316a:	48 09 d0             	or     %rdx,%rax
    316d:	0f b6 94 24 34 04 00 00 	movzbl 0x434(%rsp),%edx
    3175:	48 c1 e2 20          	shl    $0x20,%rdx
    3179:	48 09 c2             	or     %rax,%rdx
    317c:	0f b6 84 24 35 04 00 00 	movzbl 0x435(%rsp),%eax
    3184:	48 c1 e0 28          	shl    $0x28,%rax
    3188:	48 09 d0             	or     %rdx,%rax
    318b:	0f b6 94 24 36 04 00 00 	movzbl 0x436(%rsp),%edx
    3193:	48 c1 e2 30          	shl    $0x30,%rdx
    3197:	48 09 c2             	or     %rax,%rdx
    319a:	0f b6 84 24 37 04 00 00 	movzbl 0x437(%rsp),%eax
    31a2:	48 c1 e0 38          	shl    $0x38,%rax
    31a6:	48 09 d0             	or     %rdx,%rax
    31a9:	49 89 02             	mov    %rax,(%r10)
    31ac:	0f b7 84 24 38 04 00 00 	movzwl 0x438(%rsp),%eax
    31b4:	66 41 89 42 08       	mov    %ax,0x8(%r10)
    31b9:	48 8b 44 24 08       	mov    0x8(%rsp),%rax
    31be:	49 89 42 10          	mov    %rax,0x10(%r10)
    31c2:	0f b7 84 24 12 04 00 00 	movzwl 0x412(%rsp),%eax
    31ca:	66 41 89 42 18       	mov    %ax,0x18(%r10)
    31cf:	0f b6 84 24 14 04 00 00 	movzbl 0x414(%rsp),%eax
    31d7:	41 88 42 1a          	mov    %al,0x1a(%r10)
    31db:	48 81 c4 10 06 00 00 	add    $0x610,%rsp
    31e2:	4c 89 d0             	mov    %r10,%rax
    31e5:	5b                   	pop    %rbx
    31e6:	5d                   	pop    %rbp
    31e7:	41 5c                	pop    %r12
    31e9:	c3                   	ret
    31ea:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    31f0:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    31f9:	d9 fc                	frndint
    31fb:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3204:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    320a:	e9 29 ff ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    320f:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3215:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    321e:	d8 e1                	fsub   %st(1),%st
    3220:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3229:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    322f:	e9 04 ff ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3234:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    323a:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3243:	d8 c9                	fmul   %st(1),%st
    3245:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    324e:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3254:	e9 df fe ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3259:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    325f:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3268:	d8 f1                	fdiv   %st(1),%st
    326a:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3273:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3279:	e9 ba fe ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    327e:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3284:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    328d:	d9 fa                	fsqrt
    328f:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3298:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    329e:	e9 95 fe ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    32a3:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    32a9:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    32b2:	d8 c1                	fadd   %st(1),%st
    32b4:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    32bd:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    32c3:	e9 70 fe ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    32c8:	0f 1f 84 00 00 00 00 00 	nopl   0x0(%rax,%rax,1)
    32d0:	83 fa 04             	cmp    $0x4,%edx
    32d3:	0f 87 21 df ff ff    	ja     11fa <hardware.constprop.0.isra.0.cold>
    32d9:	48 8d 0d 4c 6a 00 00 	lea    0x6a4c(%rip),%rcx        # 9d2c <_IO_stdin_used+0xd2c>
    32e0:	89 d2                	mov    %edx,%edx
    32e2:	48 63 04 91          	movslq (%rcx,%rdx,4),%rax
    32e6:	48 01 c8             	add    %rcx,%rax
    32e9:	ff e0                	jmp    *%rax
    32eb:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    32f1:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    32fa:	d8 d1                	fcom   %st(1)
    32fc:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3305:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    330b:	e9 28 fe ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3310:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3316:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    331f:	db 5c 24 08          	fistpl 0x8(%rsp)
    3323:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    332c:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3332:	e9 01 fe ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3337:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    333d:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3346:	df 7c 24 08          	fistpll 0x8(%rsp)
    334a:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3353:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3359:	e9 da fd ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    335e:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3364:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    336d:	d9 5c 24 08          	fstps  0x8(%rsp)
    3371:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    337a:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3380:	e9 b3 fd ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3385:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    338b:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3394:	dd 5c 24 08          	fstpl  0x8(%rsp)
    3398:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    33a1:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    33a7:	e9 8c fd ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    33ac:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    33b2:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    33bb:	df 5c 24 08          	fistps 0x8(%rsp)
    33bf:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    33c8:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    33ce:	e9 65 fd ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    33d3:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    33d9:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    33e2:	db 44 24 08          	fildl  0x8(%rsp)
    33e6:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    33ef:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    33f5:	e9 3e fd ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    33fa:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3400:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3409:	df 44 24 08          	filds  0x8(%rsp)
    340d:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3416:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    341c:	e9 17 fd ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3421:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3427:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3430:	dd 44 24 08          	fldl   0x8(%rsp)
    3434:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    343d:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3443:	e9 f0 fc ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3448:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    344e:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    3457:	d9 44 24 08          	flds   0x8(%rsp)
    345b:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    3464:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    346a:	e9 c9 fc ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    346f:	48 0f ae 44 24 10    	fxsave64 0x10(%rsp)
    3475:	48 0f ae 8c 24 10 02 00 00 	fxrstor64 0x210(%rsp)
    347e:	df 6c 24 08          	fildll 0x8(%rsp)
    3482:	48 0f ae 84 24 10 04 00 00 	fxsave64 0x410(%rsp)
    348b:	48 0f ae 4c 24 10    	fxrstor64 0x10(%rsp)
    3491:	e9 a2 fc ff ff       	jmp    3138 <hardware.constprop.0.isra.0+0x118>
    3496:	66 2e 0f 1f 84 00 00 00 00 00 	cs nopw 0x0(%rax,%rax,1)
