// SPDX-License-Identifier: GPL-3.0-or-later
/* SSE integer operations, shuffles, shifts by a constant, half-register moves
 * and packed memory operands in code hot enough to be translated. Every result
 * bit and MXCSR must be the processor's. With an argument naming a case, its
 * inputs and outputs are printed. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint64_t value[2];
    uint32_t mxcsr;
} Out;

typedef void Case(const uint64_t *x, const uint64_t *y, const uint32_t *csr, Out *o);

#define RUN(name, body)                                                           \
    static __attribute__((noinline)) void name(const uint64_t *x, const uint64_t *y, \
                                               const uint32_t *csr, Out *o) {     \
        __asm__ volatile("ldmxcsr (%[c])\n\t"                                     \
                         "movdqu (%[x]),%%xmm0\n\t"                               \
                         "movdqu (%[y]),%%xmm1\n\t"                               \
                         "jmp 1f\n1:\n\t" body "\n\t"                             \
                         "jmp 2f\n2:\n\t"                                         \
                         "movdqu %%xmm0,(%[o])\n\t"                               \
                         "stmxcsr 16(%[o])"                                       \
                         :: [c] "r"(csr), [x] "r"(x), [y] "r"(y), [o] "r"(o)      \
                         : "xmm0", "xmm1", "xmm2", "xmm9", "xmm12", "cc", "memory"); \
    }

RUN(c0, "paddb %%xmm1,%%xmm0")
RUN(c1, "paddb (%[y]),%%xmm0")
RUN(c2, "paddb %%xmm0,%%xmm0")
RUN(c3, "paddw %%xmm1,%%xmm0")
RUN(c4, "paddw (%[y]),%%xmm0")
RUN(c5, "paddw %%xmm0,%%xmm0")
RUN(c6, "paddd %%xmm1,%%xmm0")
RUN(c7, "paddd (%[y]),%%xmm0")
RUN(c8, "paddd %%xmm0,%%xmm0")
RUN(c9, "paddq %%xmm1,%%xmm0")
RUN(c10, "paddq (%[y]),%%xmm0")
RUN(c11, "paddq %%xmm0,%%xmm0")
RUN(c12, "psubb %%xmm1,%%xmm0")
RUN(c13, "psubb (%[y]),%%xmm0")
RUN(c14, "psubb %%xmm0,%%xmm0")
RUN(c15, "psubw %%xmm1,%%xmm0")
RUN(c16, "psubw (%[y]),%%xmm0")
RUN(c17, "psubw %%xmm0,%%xmm0")
RUN(c18, "psubd %%xmm1,%%xmm0")
RUN(c19, "psubd (%[y]),%%xmm0")
RUN(c20, "psubd %%xmm0,%%xmm0")
RUN(c21, "psubq %%xmm1,%%xmm0")
RUN(c22, "psubq (%[y]),%%xmm0")
RUN(c23, "psubq %%xmm0,%%xmm0")
RUN(c24, "pand %%xmm1,%%xmm0")
RUN(c25, "pand (%[y]),%%xmm0")
RUN(c26, "pand %%xmm0,%%xmm0")
RUN(c27, "pandn %%xmm1,%%xmm0")
RUN(c28, "pandn (%[y]),%%xmm0")
RUN(c29, "pandn %%xmm0,%%xmm0")
RUN(c30, "por %%xmm1,%%xmm0")
RUN(c31, "por (%[y]),%%xmm0")
RUN(c32, "por %%xmm0,%%xmm0")
RUN(c33, "pxor %%xmm1,%%xmm0")
RUN(c34, "pxor (%[y]),%%xmm0")
RUN(c35, "pxor %%xmm0,%%xmm0")
RUN(c36, "andps %%xmm1,%%xmm0")
RUN(c37, "andps (%[y]),%%xmm0")
RUN(c38, "andps %%xmm0,%%xmm0")
RUN(c39, "andnps %%xmm1,%%xmm0")
RUN(c40, "andnps (%[y]),%%xmm0")
RUN(c41, "andnps %%xmm0,%%xmm0")
RUN(c42, "orps %%xmm1,%%xmm0")
RUN(c43, "orps (%[y]),%%xmm0")
RUN(c44, "orps %%xmm0,%%xmm0")
RUN(c45, "xorps %%xmm1,%%xmm0")
RUN(c46, "xorps (%[y]),%%xmm0")
RUN(c47, "xorps %%xmm0,%%xmm0")
RUN(c48, "andpd %%xmm1,%%xmm0")
RUN(c49, "andpd (%[y]),%%xmm0")
RUN(c50, "andpd %%xmm0,%%xmm0")
RUN(c51, "orpd %%xmm1,%%xmm0")
RUN(c52, "orpd (%[y]),%%xmm0")
RUN(c53, "orpd %%xmm0,%%xmm0")
RUN(c54, "xorpd %%xmm1,%%xmm0")
RUN(c55, "xorpd (%[y]),%%xmm0")
RUN(c56, "xorpd %%xmm0,%%xmm0")
RUN(c57, "pcmpeqb %%xmm1,%%xmm0")
RUN(c58, "pcmpeqb (%[y]),%%xmm0")
RUN(c59, "pcmpeqb %%xmm0,%%xmm0")
RUN(c60, "pcmpeqw %%xmm1,%%xmm0")
RUN(c61, "pcmpeqw (%[y]),%%xmm0")
RUN(c62, "pcmpeqw %%xmm0,%%xmm0")
RUN(c63, "pcmpeqd %%xmm1,%%xmm0")
RUN(c64, "pcmpeqd (%[y]),%%xmm0")
RUN(c65, "pcmpeqd %%xmm0,%%xmm0")
RUN(c66, "pcmpgtb %%xmm1,%%xmm0")
RUN(c67, "pcmpgtb (%[y]),%%xmm0")
RUN(c68, "pcmpgtb %%xmm0,%%xmm0")
RUN(c69, "pcmpgtw %%xmm1,%%xmm0")
RUN(c70, "pcmpgtw (%[y]),%%xmm0")
RUN(c71, "pcmpgtw %%xmm0,%%xmm0")
RUN(c72, "pcmpgtd %%xmm1,%%xmm0")
RUN(c73, "pcmpgtd (%[y]),%%xmm0")
RUN(c74, "pcmpgtd %%xmm0,%%xmm0")
RUN(c75, "pminub %%xmm1,%%xmm0")
RUN(c76, "pminub (%[y]),%%xmm0")
RUN(c77, "pminub %%xmm0,%%xmm0")
RUN(c78, "pmaxub %%xmm1,%%xmm0")
RUN(c79, "pmaxub (%[y]),%%xmm0")
RUN(c80, "pmaxub %%xmm0,%%xmm0")
RUN(c81, "pminsw %%xmm1,%%xmm0")
RUN(c82, "pminsw (%[y]),%%xmm0")
RUN(c83, "pminsw %%xmm0,%%xmm0")
RUN(c84, "pmaxsw %%xmm1,%%xmm0")
RUN(c85, "pmaxsw (%[y]),%%xmm0")
RUN(c86, "pmaxsw %%xmm0,%%xmm0")
RUN(c87, "pavgb %%xmm1,%%xmm0")
RUN(c88, "pavgb (%[y]),%%xmm0")
RUN(c89, "pavgb %%xmm0,%%xmm0")
RUN(c90, "pavgw %%xmm1,%%xmm0")
RUN(c91, "pavgw (%[y]),%%xmm0")
RUN(c92, "pavgw %%xmm0,%%xmm0")
RUN(c93, "pmullw %%xmm1,%%xmm0")
RUN(c94, "pmullw (%[y]),%%xmm0")
RUN(c95, "pmullw %%xmm0,%%xmm0")
RUN(c96, "pmulhw %%xmm1,%%xmm0")
RUN(c97, "pmulhw (%[y]),%%xmm0")
RUN(c98, "pmulhw %%xmm0,%%xmm0")
RUN(c99, "pmulhuw %%xmm1,%%xmm0")
RUN(c100, "pmulhuw (%[y]),%%xmm0")
RUN(c101, "pmulhuw %%xmm0,%%xmm0")
RUN(c102, "pmuludq %%xmm1,%%xmm0")
RUN(c103, "pmuludq (%[y]),%%xmm0")
RUN(c104, "pmuludq %%xmm0,%%xmm0")
RUN(c105, "pmaddwd %%xmm1,%%xmm0")
RUN(c106, "pmaddwd (%[y]),%%xmm0")
RUN(c107, "pmaddwd %%xmm0,%%xmm0")
RUN(c108, "paddsb %%xmm1,%%xmm0")
RUN(c109, "paddsb (%[y]),%%xmm0")
RUN(c110, "paddsb %%xmm0,%%xmm0")
RUN(c111, "paddsw %%xmm1,%%xmm0")
RUN(c112, "paddsw (%[y]),%%xmm0")
RUN(c113, "paddsw %%xmm0,%%xmm0")
RUN(c114, "paddusb %%xmm1,%%xmm0")
RUN(c115, "paddusb (%[y]),%%xmm0")
RUN(c116, "paddusb %%xmm0,%%xmm0")
RUN(c117, "paddusw %%xmm1,%%xmm0")
RUN(c118, "paddusw (%[y]),%%xmm0")
RUN(c119, "paddusw %%xmm0,%%xmm0")
RUN(c120, "psubsb %%xmm1,%%xmm0")
RUN(c121, "psubsb (%[y]),%%xmm0")
RUN(c122, "psubsb %%xmm0,%%xmm0")
RUN(c123, "psubsw %%xmm1,%%xmm0")
RUN(c124, "psubsw (%[y]),%%xmm0")
RUN(c125, "psubsw %%xmm0,%%xmm0")
RUN(c126, "psubusb %%xmm1,%%xmm0")
RUN(c127, "psubusb (%[y]),%%xmm0")
RUN(c128, "psubusb %%xmm0,%%xmm0")
RUN(c129, "psubusw %%xmm1,%%xmm0")
RUN(c130, "psubusw (%[y]),%%xmm0")
RUN(c131, "psubusw %%xmm0,%%xmm0")
RUN(c132, "packsswb %%xmm1,%%xmm0")
RUN(c133, "packsswb (%[y]),%%xmm0")
RUN(c134, "packsswb %%xmm0,%%xmm0")
RUN(c135, "packuswb %%xmm1,%%xmm0")
RUN(c136, "packuswb (%[y]),%%xmm0")
RUN(c137, "packuswb %%xmm0,%%xmm0")
RUN(c138, "packssdw %%xmm1,%%xmm0")
RUN(c139, "packssdw (%[y]),%%xmm0")
RUN(c140, "packssdw %%xmm0,%%xmm0")
RUN(c141, "punpcklbw %%xmm1,%%xmm0")
RUN(c142, "punpcklbw (%[y]),%%xmm0")
RUN(c143, "punpcklbw %%xmm0,%%xmm0")
RUN(c144, "punpcklwd %%xmm1,%%xmm0")
RUN(c145, "punpcklwd (%[y]),%%xmm0")
RUN(c146, "punpcklwd %%xmm0,%%xmm0")
RUN(c147, "punpckldq %%xmm1,%%xmm0")
RUN(c148, "punpckldq (%[y]),%%xmm0")
RUN(c149, "punpckldq %%xmm0,%%xmm0")
RUN(c150, "punpcklqdq %%xmm1,%%xmm0")
RUN(c151, "punpcklqdq (%[y]),%%xmm0")
RUN(c152, "punpcklqdq %%xmm0,%%xmm0")
RUN(c153, "punpckhbw %%xmm1,%%xmm0")
RUN(c154, "punpckhbw (%[y]),%%xmm0")
RUN(c155, "punpckhbw %%xmm0,%%xmm0")
RUN(c156, "punpckhwd %%xmm1,%%xmm0")
RUN(c157, "punpckhwd (%[y]),%%xmm0")
RUN(c158, "punpckhwd %%xmm0,%%xmm0")
RUN(c159, "punpckhdq %%xmm1,%%xmm0")
RUN(c160, "punpckhdq (%[y]),%%xmm0")
RUN(c161, "punpckhdq %%xmm0,%%xmm0")
RUN(c162, "punpckhqdq %%xmm1,%%xmm0")
RUN(c163, "punpckhqdq (%[y]),%%xmm0")
RUN(c164, "punpckhqdq %%xmm0,%%xmm0")
RUN(c165, "unpcklps %%xmm1,%%xmm0")
RUN(c166, "unpcklps (%[y]),%%xmm0")
RUN(c167, "unpcklps %%xmm0,%%xmm0")
RUN(c168, "unpckhps %%xmm1,%%xmm0")
RUN(c169, "unpckhps (%[y]),%%xmm0")
RUN(c170, "unpckhps %%xmm0,%%xmm0")
RUN(c171, "unpcklpd %%xmm1,%%xmm0")
RUN(c172, "unpcklpd (%[y]),%%xmm0")
RUN(c173, "unpcklpd %%xmm0,%%xmm0")
RUN(c174, "unpckhpd %%xmm1,%%xmm0")
RUN(c175, "unpckhpd (%[y]),%%xmm0")
RUN(c176, "unpckhpd %%xmm0,%%xmm0")
RUN(c177, "psadbw %%xmm1,%%xmm0")
RUN(c178, "psadbw (%[y]),%%xmm0")
RUN(c179, "psadbw %%xmm0,%%xmm0")
RUN(c180, "addps %%xmm1,%%xmm0")
RUN(c181, "addps (%[y]),%%xmm0")
RUN(c182, "addps %%xmm0,%%xmm0")
RUN(c183, "addpd %%xmm1,%%xmm0")
RUN(c184, "addpd (%[y]),%%xmm0")
RUN(c185, "addpd %%xmm0,%%xmm0")
RUN(c186, "subps %%xmm1,%%xmm0")
RUN(c187, "subps (%[y]),%%xmm0")
RUN(c188, "subps %%xmm0,%%xmm0")
RUN(c189, "subpd %%xmm1,%%xmm0")
RUN(c190, "subpd (%[y]),%%xmm0")
RUN(c191, "subpd %%xmm0,%%xmm0")
RUN(c192, "mulps %%xmm1,%%xmm0")
RUN(c193, "mulps (%[y]),%%xmm0")
RUN(c194, "mulps %%xmm0,%%xmm0")
RUN(c195, "mulpd %%xmm1,%%xmm0")
RUN(c196, "mulpd (%[y]),%%xmm0")
RUN(c197, "mulpd %%xmm0,%%xmm0")
RUN(c198, "divps %%xmm1,%%xmm0")
RUN(c199, "divps (%[y]),%%xmm0")
RUN(c200, "divps %%xmm0,%%xmm0")
RUN(c201, "divpd %%xmm1,%%xmm0")
RUN(c202, "divpd (%[y]),%%xmm0")
RUN(c203, "divpd %%xmm0,%%xmm0")
RUN(c204, "minps %%xmm1,%%xmm0")
RUN(c205, "minps (%[y]),%%xmm0")
RUN(c206, "minps %%xmm0,%%xmm0")
RUN(c207, "minpd %%xmm1,%%xmm0")
RUN(c208, "minpd (%[y]),%%xmm0")
RUN(c209, "minpd %%xmm0,%%xmm0")
RUN(c210, "maxps %%xmm1,%%xmm0")
RUN(c211, "maxps (%[y]),%%xmm0")
RUN(c212, "maxps %%xmm0,%%xmm0")
RUN(c213, "maxpd %%xmm1,%%xmm0")
RUN(c214, "maxpd (%[y]),%%xmm0")
RUN(c215, "maxpd %%xmm0,%%xmm0")
RUN(c216, "sqrtps %%xmm1,%%xmm0")
RUN(c217, "sqrtps (%[y]),%%xmm0")
RUN(c218, "sqrtps %%xmm0,%%xmm0")
RUN(c219, "sqrtpd %%xmm1,%%xmm0")
RUN(c220, "sqrtpd (%[y]),%%xmm0")
RUN(c221, "sqrtpd %%xmm0,%%xmm0")
RUN(c222, "psllw $0,%%xmm0")
RUN(c223, "psllw $1,%%xmm0")
RUN(c224, "psllw $7,%%xmm0")
RUN(c225, "psllw $15,%%xmm0")
RUN(c226, "psllw $16,%%xmm0")
RUN(c227, "psllw $17,%%xmm0")
RUN(c228, "psllw $31,%%xmm0")
RUN(c229, "psllw $32,%%xmm0")
RUN(c230, "psllw $33,%%xmm0")
RUN(c231, "psllw $63,%%xmm0")
RUN(c232, "psllw $64,%%xmm0")
RUN(c233, "psllw $127,%%xmm0")
RUN(c234, "psllw $255,%%xmm0")
RUN(c235, "pslld $0,%%xmm0")
RUN(c236, "pslld $1,%%xmm0")
RUN(c237, "pslld $7,%%xmm0")
RUN(c238, "pslld $15,%%xmm0")
RUN(c239, "pslld $16,%%xmm0")
RUN(c240, "pslld $17,%%xmm0")
RUN(c241, "pslld $31,%%xmm0")
RUN(c242, "pslld $32,%%xmm0")
RUN(c243, "pslld $33,%%xmm0")
RUN(c244, "pslld $63,%%xmm0")
RUN(c245, "pslld $64,%%xmm0")
RUN(c246, "pslld $127,%%xmm0")
RUN(c247, "pslld $255,%%xmm0")
RUN(c248, "psllq $0,%%xmm0")
RUN(c249, "psllq $1,%%xmm0")
RUN(c250, "psllq $7,%%xmm0")
RUN(c251, "psllq $15,%%xmm0")
RUN(c252, "psllq $16,%%xmm0")
RUN(c253, "psllq $17,%%xmm0")
RUN(c254, "psllq $31,%%xmm0")
RUN(c255, "psllq $32,%%xmm0")
RUN(c256, "psllq $33,%%xmm0")
RUN(c257, "psllq $63,%%xmm0")
RUN(c258, "psllq $64,%%xmm0")
RUN(c259, "psllq $127,%%xmm0")
RUN(c260, "psllq $255,%%xmm0")
RUN(c261, "psrlw $0,%%xmm0")
RUN(c262, "psrlw $1,%%xmm0")
RUN(c263, "psrlw $7,%%xmm0")
RUN(c264, "psrlw $15,%%xmm0")
RUN(c265, "psrlw $16,%%xmm0")
RUN(c266, "psrlw $17,%%xmm0")
RUN(c267, "psrlw $31,%%xmm0")
RUN(c268, "psrlw $32,%%xmm0")
RUN(c269, "psrlw $33,%%xmm0")
RUN(c270, "psrlw $63,%%xmm0")
RUN(c271, "psrlw $64,%%xmm0")
RUN(c272, "psrlw $127,%%xmm0")
RUN(c273, "psrlw $255,%%xmm0")
RUN(c274, "psrld $0,%%xmm0")
RUN(c275, "psrld $1,%%xmm0")
RUN(c276, "psrld $7,%%xmm0")
RUN(c277, "psrld $15,%%xmm0")
RUN(c278, "psrld $16,%%xmm0")
RUN(c279, "psrld $17,%%xmm0")
RUN(c280, "psrld $31,%%xmm0")
RUN(c281, "psrld $32,%%xmm0")
RUN(c282, "psrld $33,%%xmm0")
RUN(c283, "psrld $63,%%xmm0")
RUN(c284, "psrld $64,%%xmm0")
RUN(c285, "psrld $127,%%xmm0")
RUN(c286, "psrld $255,%%xmm0")
RUN(c287, "psrlq $0,%%xmm0")
RUN(c288, "psrlq $1,%%xmm0")
RUN(c289, "psrlq $7,%%xmm0")
RUN(c290, "psrlq $15,%%xmm0")
RUN(c291, "psrlq $16,%%xmm0")
RUN(c292, "psrlq $17,%%xmm0")
RUN(c293, "psrlq $31,%%xmm0")
RUN(c294, "psrlq $32,%%xmm0")
RUN(c295, "psrlq $33,%%xmm0")
RUN(c296, "psrlq $63,%%xmm0")
RUN(c297, "psrlq $64,%%xmm0")
RUN(c298, "psrlq $127,%%xmm0")
RUN(c299, "psrlq $255,%%xmm0")
RUN(c300, "psraw $0,%%xmm0")
RUN(c301, "psraw $1,%%xmm0")
RUN(c302, "psraw $7,%%xmm0")
RUN(c303, "psraw $15,%%xmm0")
RUN(c304, "psraw $16,%%xmm0")
RUN(c305, "psraw $17,%%xmm0")
RUN(c306, "psraw $31,%%xmm0")
RUN(c307, "psraw $32,%%xmm0")
RUN(c308, "psraw $33,%%xmm0")
RUN(c309, "psraw $63,%%xmm0")
RUN(c310, "psraw $64,%%xmm0")
RUN(c311, "psraw $127,%%xmm0")
RUN(c312, "psraw $255,%%xmm0")
RUN(c313, "psrad $0,%%xmm0")
RUN(c314, "psrad $1,%%xmm0")
RUN(c315, "psrad $7,%%xmm0")
RUN(c316, "psrad $15,%%xmm0")
RUN(c317, "psrad $16,%%xmm0")
RUN(c318, "psrad $17,%%xmm0")
RUN(c319, "psrad $31,%%xmm0")
RUN(c320, "psrad $32,%%xmm0")
RUN(c321, "psrad $33,%%xmm0")
RUN(c322, "psrad $63,%%xmm0")
RUN(c323, "psrad $64,%%xmm0")
RUN(c324, "psrad $127,%%xmm0")
RUN(c325, "psrad $255,%%xmm0")
RUN(c326, "pslldq $0,%%xmm0")
RUN(c327, "pslldq $1,%%xmm0")
RUN(c328, "pslldq $7,%%xmm0")
RUN(c329, "pslldq $15,%%xmm0")
RUN(c330, "pslldq $16,%%xmm0")
RUN(c331, "pslldq $17,%%xmm0")
RUN(c332, "pslldq $31,%%xmm0")
RUN(c333, "pslldq $32,%%xmm0")
RUN(c334, "pslldq $33,%%xmm0")
RUN(c335, "pslldq $63,%%xmm0")
RUN(c336, "pslldq $64,%%xmm0")
RUN(c337, "pslldq $127,%%xmm0")
RUN(c338, "pslldq $255,%%xmm0")
RUN(c339, "psrldq $0,%%xmm0")
RUN(c340, "psrldq $1,%%xmm0")
RUN(c341, "psrldq $7,%%xmm0")
RUN(c342, "psrldq $15,%%xmm0")
RUN(c343, "psrldq $16,%%xmm0")
RUN(c344, "psrldq $17,%%xmm0")
RUN(c345, "psrldq $31,%%xmm0")
RUN(c346, "psrldq $32,%%xmm0")
RUN(c347, "psrldq $33,%%xmm0")
RUN(c348, "psrldq $63,%%xmm0")
RUN(c349, "psrldq $64,%%xmm0")
RUN(c350, "psrldq $127,%%xmm0")
RUN(c351, "psrldq $255,%%xmm0")
RUN(c352, "pshufd $0,%%xmm1,%%xmm0")
RUN(c353, "pshufd $0,(%[y]),%%xmm0")
RUN(c354, "pshufd $0,%%xmm0,%%xmm0")
RUN(c355, "shufps $0,%%xmm1,%%xmm0")
RUN(c356, "shufps $0,(%[y]),%%xmm0")
RUN(c357, "shufps $0,%%xmm0,%%xmm0")
RUN(c358, "pshuflw $0,%%xmm1,%%xmm0")
RUN(c359, "pshuflw $0,(%[y]),%%xmm0")
RUN(c360, "pshuflw $0,%%xmm0,%%xmm0")
RUN(c361, "pshufhw $0,%%xmm1,%%xmm0")
RUN(c362, "pshufhw $0,(%[y]),%%xmm0")
RUN(c363, "pshufhw $0,%%xmm0,%%xmm0")
RUN(c364, "pshufd $27,%%xmm1,%%xmm0")
RUN(c365, "pshufd $27,(%[y]),%%xmm0")
RUN(c366, "pshufd $27,%%xmm0,%%xmm0")
RUN(c367, "shufps $27,%%xmm1,%%xmm0")
RUN(c368, "shufps $27,(%[y]),%%xmm0")
RUN(c369, "shufps $27,%%xmm0,%%xmm0")
RUN(c370, "pshuflw $27,%%xmm1,%%xmm0")
RUN(c371, "pshuflw $27,(%[y]),%%xmm0")
RUN(c372, "pshuflw $27,%%xmm0,%%xmm0")
RUN(c373, "pshufhw $27,%%xmm1,%%xmm0")
RUN(c374, "pshufhw $27,(%[y]),%%xmm0")
RUN(c375, "pshufhw $27,%%xmm0,%%xmm0")
RUN(c376, "pshufd $78,%%xmm1,%%xmm0")
RUN(c377, "pshufd $78,(%[y]),%%xmm0")
RUN(c378, "pshufd $78,%%xmm0,%%xmm0")
RUN(c379, "shufps $78,%%xmm1,%%xmm0")
RUN(c380, "shufps $78,(%[y]),%%xmm0")
RUN(c381, "shufps $78,%%xmm0,%%xmm0")
RUN(c382, "pshuflw $78,%%xmm1,%%xmm0")
RUN(c383, "pshuflw $78,(%[y]),%%xmm0")
RUN(c384, "pshuflw $78,%%xmm0,%%xmm0")
RUN(c385, "pshufhw $78,%%xmm1,%%xmm0")
RUN(c386, "pshufhw $78,(%[y]),%%xmm0")
RUN(c387, "pshufhw $78,%%xmm0,%%xmm0")
RUN(c388, "pshufd $147,%%xmm1,%%xmm0")
RUN(c389, "pshufd $147,(%[y]),%%xmm0")
RUN(c390, "pshufd $147,%%xmm0,%%xmm0")
RUN(c391, "shufps $147,%%xmm1,%%xmm0")
RUN(c392, "shufps $147,(%[y]),%%xmm0")
RUN(c393, "shufps $147,%%xmm0,%%xmm0")
RUN(c394, "pshuflw $147,%%xmm1,%%xmm0")
RUN(c395, "pshuflw $147,(%[y]),%%xmm0")
RUN(c396, "pshuflw $147,%%xmm0,%%xmm0")
RUN(c397, "pshufhw $147,%%xmm1,%%xmm0")
RUN(c398, "pshufhw $147,(%[y]),%%xmm0")
RUN(c399, "pshufhw $147,%%xmm0,%%xmm0")
RUN(c400, "pshufd $228,%%xmm1,%%xmm0")
RUN(c401, "pshufd $228,(%[y]),%%xmm0")
RUN(c402, "pshufd $228,%%xmm0,%%xmm0")
RUN(c403, "shufps $228,%%xmm1,%%xmm0")
RUN(c404, "shufps $228,(%[y]),%%xmm0")
RUN(c405, "shufps $228,%%xmm0,%%xmm0")
RUN(c406, "pshuflw $228,%%xmm1,%%xmm0")
RUN(c407, "pshuflw $228,(%[y]),%%xmm0")
RUN(c408, "pshuflw $228,%%xmm0,%%xmm0")
RUN(c409, "pshufhw $228,%%xmm1,%%xmm0")
RUN(c410, "pshufhw $228,(%[y]),%%xmm0")
RUN(c411, "pshufhw $228,%%xmm0,%%xmm0")
RUN(c412, "pshufd $255,%%xmm1,%%xmm0")
RUN(c413, "pshufd $255,(%[y]),%%xmm0")
RUN(c414, "pshufd $255,%%xmm0,%%xmm0")
RUN(c415, "shufps $255,%%xmm1,%%xmm0")
RUN(c416, "shufps $255,(%[y]),%%xmm0")
RUN(c417, "shufps $255,%%xmm0,%%xmm0")
RUN(c418, "pshuflw $255,%%xmm1,%%xmm0")
RUN(c419, "pshuflw $255,(%[y]),%%xmm0")
RUN(c420, "pshuflw $255,%%xmm0,%%xmm0")
RUN(c421, "pshufhw $255,%%xmm1,%%xmm0")
RUN(c422, "pshufhw $255,(%[y]),%%xmm0")
RUN(c423, "pshufhw $255,%%xmm0,%%xmm0")
RUN(c424, "shufpd $0,%%xmm1,%%xmm0")
RUN(c425, "shufpd $0,(%[y]),%%xmm0")
RUN(c426, "shufpd $0,%%xmm0,%%xmm0")
RUN(c427, "shufpd $1,%%xmm1,%%xmm0")
RUN(c428, "shufpd $1,(%[y]),%%xmm0")
RUN(c429, "shufpd $1,%%xmm0,%%xmm0")
RUN(c430, "shufpd $2,%%xmm1,%%xmm0")
RUN(c431, "shufpd $2,(%[y]),%%xmm0")
RUN(c432, "shufpd $2,%%xmm0,%%xmm0")
RUN(c433, "shufpd $3,%%xmm1,%%xmm0")
RUN(c434, "shufpd $3,(%[y]),%%xmm0")
RUN(c435, "shufpd $3,%%xmm0,%%xmm0")
RUN(c436, "movlhps %%xmm1,%%xmm0")
RUN(c437, "movhlps %%xmm1,%%xmm0")
RUN(c438, "movlpd (%[y]),%%xmm0")
RUN(c439, "movlpd 3(%[y]),%%xmm0")
RUN(c440, "movhpd (%[y]),%%xmm0")
RUN(c441, "movhpd 3(%[y]),%%xmm0")
RUN(c442, "movlps (%[y]),%%xmm0")
RUN(c443, "movlps 3(%[y]),%%xmm0")
RUN(c444, "movhps (%[y]),%%xmm0")
RUN(c445, "movhps 3(%[y]),%%xmm0")
RUN(c446, "movdqa %%xmm1,%%xmm9\n\t movdqa %%xmm0,%%xmm12\n\t paddd %%xmm9,%%xmm12\n\t shufps $0x39,%%xmm9,%%xmm12\n\t punpckhbw %%xmm9,%%xmm12\n\t movdqa %%xmm12,%%xmm0")
RUN(c447, "movaps (%[y]),%%xmm2\n\t shufps $0x55,%%xmm2,%%xmm2\n\t mulps (%[y]),%%xmm2\n\t addps %%xmm2,%%xmm0\n\t unpcklpd %%xmm1,%%xmm0\n\t mulpd (%[y]),%%xmm0")

static const struct {
    const char *name;
    Case *run;
} cases[] = {
    {"paddb reg", c0},
    {"paddb mem", c1},
    {"paddb self", c2},
    {"paddw reg", c3},
    {"paddw mem", c4},
    {"paddw self", c5},
    {"paddd reg", c6},
    {"paddd mem", c7},
    {"paddd self", c8},
    {"paddq reg", c9},
    {"paddq mem", c10},
    {"paddq self", c11},
    {"psubb reg", c12},
    {"psubb mem", c13},
    {"psubb self", c14},
    {"psubw reg", c15},
    {"psubw mem", c16},
    {"psubw self", c17},
    {"psubd reg", c18},
    {"psubd mem", c19},
    {"psubd self", c20},
    {"psubq reg", c21},
    {"psubq mem", c22},
    {"psubq self", c23},
    {"pand reg", c24},
    {"pand mem", c25},
    {"pand self", c26},
    {"pandn reg", c27},
    {"pandn mem", c28},
    {"pandn self", c29},
    {"por reg", c30},
    {"por mem", c31},
    {"por self", c32},
    {"pxor reg", c33},
    {"pxor mem", c34},
    {"pxor self", c35},
    {"andps reg", c36},
    {"andps mem", c37},
    {"andps self", c38},
    {"andnps reg", c39},
    {"andnps mem", c40},
    {"andnps self", c41},
    {"orps reg", c42},
    {"orps mem", c43},
    {"orps self", c44},
    {"xorps reg", c45},
    {"xorps mem", c46},
    {"xorps self", c47},
    {"andpd reg", c48},
    {"andpd mem", c49},
    {"andpd self", c50},
    {"orpd reg", c51},
    {"orpd mem", c52},
    {"orpd self", c53},
    {"xorpd reg", c54},
    {"xorpd mem", c55},
    {"xorpd self", c56},
    {"pcmpeqb reg", c57},
    {"pcmpeqb mem", c58},
    {"pcmpeqb self", c59},
    {"pcmpeqw reg", c60},
    {"pcmpeqw mem", c61},
    {"pcmpeqw self", c62},
    {"pcmpeqd reg", c63},
    {"pcmpeqd mem", c64},
    {"pcmpeqd self", c65},
    {"pcmpgtb reg", c66},
    {"pcmpgtb mem", c67},
    {"pcmpgtb self", c68},
    {"pcmpgtw reg", c69},
    {"pcmpgtw mem", c70},
    {"pcmpgtw self", c71},
    {"pcmpgtd reg", c72},
    {"pcmpgtd mem", c73},
    {"pcmpgtd self", c74},
    {"pminub reg", c75},
    {"pminub mem", c76},
    {"pminub self", c77},
    {"pmaxub reg", c78},
    {"pmaxub mem", c79},
    {"pmaxub self", c80},
    {"pminsw reg", c81},
    {"pminsw mem", c82},
    {"pminsw self", c83},
    {"pmaxsw reg", c84},
    {"pmaxsw mem", c85},
    {"pmaxsw self", c86},
    {"pavgb reg", c87},
    {"pavgb mem", c88},
    {"pavgb self", c89},
    {"pavgw reg", c90},
    {"pavgw mem", c91},
    {"pavgw self", c92},
    {"pmullw reg", c93},
    {"pmullw mem", c94},
    {"pmullw self", c95},
    {"pmulhw reg", c96},
    {"pmulhw mem", c97},
    {"pmulhw self", c98},
    {"pmulhuw reg", c99},
    {"pmulhuw mem", c100},
    {"pmulhuw self", c101},
    {"pmuludq reg", c102},
    {"pmuludq mem", c103},
    {"pmuludq self", c104},
    {"pmaddwd reg", c105},
    {"pmaddwd mem", c106},
    {"pmaddwd self", c107},
    {"paddsb reg", c108},
    {"paddsb mem", c109},
    {"paddsb self", c110},
    {"paddsw reg", c111},
    {"paddsw mem", c112},
    {"paddsw self", c113},
    {"paddusb reg", c114},
    {"paddusb mem", c115},
    {"paddusb self", c116},
    {"paddusw reg", c117},
    {"paddusw mem", c118},
    {"paddusw self", c119},
    {"psubsb reg", c120},
    {"psubsb mem", c121},
    {"psubsb self", c122},
    {"psubsw reg", c123},
    {"psubsw mem", c124},
    {"psubsw self", c125},
    {"psubusb reg", c126},
    {"psubusb mem", c127},
    {"psubusb self", c128},
    {"psubusw reg", c129},
    {"psubusw mem", c130},
    {"psubusw self", c131},
    {"packsswb reg", c132},
    {"packsswb mem", c133},
    {"packsswb self", c134},
    {"packuswb reg", c135},
    {"packuswb mem", c136},
    {"packuswb self", c137},
    {"packssdw reg", c138},
    {"packssdw mem", c139},
    {"packssdw self", c140},
    {"punpcklbw reg", c141},
    {"punpcklbw mem", c142},
    {"punpcklbw self", c143},
    {"punpcklwd reg", c144},
    {"punpcklwd mem", c145},
    {"punpcklwd self", c146},
    {"punpckldq reg", c147},
    {"punpckldq mem", c148},
    {"punpckldq self", c149},
    {"punpcklqdq reg", c150},
    {"punpcklqdq mem", c151},
    {"punpcklqdq self", c152},
    {"punpckhbw reg", c153},
    {"punpckhbw mem", c154},
    {"punpckhbw self", c155},
    {"punpckhwd reg", c156},
    {"punpckhwd mem", c157},
    {"punpckhwd self", c158},
    {"punpckhdq reg", c159},
    {"punpckhdq mem", c160},
    {"punpckhdq self", c161},
    {"punpckhqdq reg", c162},
    {"punpckhqdq mem", c163},
    {"punpckhqdq self", c164},
    {"unpcklps reg", c165},
    {"unpcklps mem", c166},
    {"unpcklps self", c167},
    {"unpckhps reg", c168},
    {"unpckhps mem", c169},
    {"unpckhps self", c170},
    {"unpcklpd reg", c171},
    {"unpcklpd mem", c172},
    {"unpcklpd self", c173},
    {"unpckhpd reg", c174},
    {"unpckhpd mem", c175},
    {"unpckhpd self", c176},
    {"psadbw reg", c177},
    {"psadbw mem", c178},
    {"psadbw self", c179},
    {"addps reg", c180},
    {"addps mem", c181},
    {"addps self", c182},
    {"addpd reg", c183},
    {"addpd mem", c184},
    {"addpd self", c185},
    {"subps reg", c186},
    {"subps mem", c187},
    {"subps self", c188},
    {"subpd reg", c189},
    {"subpd mem", c190},
    {"subpd self", c191},
    {"mulps reg", c192},
    {"mulps mem", c193},
    {"mulps self", c194},
    {"mulpd reg", c195},
    {"mulpd mem", c196},
    {"mulpd self", c197},
    {"divps reg", c198},
    {"divps mem", c199},
    {"divps self", c200},
    {"divpd reg", c201},
    {"divpd mem", c202},
    {"divpd self", c203},
    {"minps reg", c204},
    {"minps mem", c205},
    {"minps self", c206},
    {"minpd reg", c207},
    {"minpd mem", c208},
    {"minpd self", c209},
    {"maxps reg", c210},
    {"maxps mem", c211},
    {"maxps self", c212},
    {"maxpd reg", c213},
    {"maxpd mem", c214},
    {"maxpd self", c215},
    {"sqrtps reg", c216},
    {"sqrtps mem", c217},
    {"sqrtps self", c218},
    {"sqrtpd reg", c219},
    {"sqrtpd mem", c220},
    {"sqrtpd self", c221},
    {"psllw 0", c222},
    {"psllw 1", c223},
    {"psllw 7", c224},
    {"psllw 15", c225},
    {"psllw 16", c226},
    {"psllw 17", c227},
    {"psllw 31", c228},
    {"psllw 32", c229},
    {"psllw 33", c230},
    {"psllw 63", c231},
    {"psllw 64", c232},
    {"psllw 127", c233},
    {"psllw 255", c234},
    {"pslld 0", c235},
    {"pslld 1", c236},
    {"pslld 7", c237},
    {"pslld 15", c238},
    {"pslld 16", c239},
    {"pslld 17", c240},
    {"pslld 31", c241},
    {"pslld 32", c242},
    {"pslld 33", c243},
    {"pslld 63", c244},
    {"pslld 64", c245},
    {"pslld 127", c246},
    {"pslld 255", c247},
    {"psllq 0", c248},
    {"psllq 1", c249},
    {"psllq 7", c250},
    {"psllq 15", c251},
    {"psllq 16", c252},
    {"psllq 17", c253},
    {"psllq 31", c254},
    {"psllq 32", c255},
    {"psllq 33", c256},
    {"psllq 63", c257},
    {"psllq 64", c258},
    {"psllq 127", c259},
    {"psllq 255", c260},
    {"psrlw 0", c261},
    {"psrlw 1", c262},
    {"psrlw 7", c263},
    {"psrlw 15", c264},
    {"psrlw 16", c265},
    {"psrlw 17", c266},
    {"psrlw 31", c267},
    {"psrlw 32", c268},
    {"psrlw 33", c269},
    {"psrlw 63", c270},
    {"psrlw 64", c271},
    {"psrlw 127", c272},
    {"psrlw 255", c273},
    {"psrld 0", c274},
    {"psrld 1", c275},
    {"psrld 7", c276},
    {"psrld 15", c277},
    {"psrld 16", c278},
    {"psrld 17", c279},
    {"psrld 31", c280},
    {"psrld 32", c281},
    {"psrld 33", c282},
    {"psrld 63", c283},
    {"psrld 64", c284},
    {"psrld 127", c285},
    {"psrld 255", c286},
    {"psrlq 0", c287},
    {"psrlq 1", c288},
    {"psrlq 7", c289},
    {"psrlq 15", c290},
    {"psrlq 16", c291},
    {"psrlq 17", c292},
    {"psrlq 31", c293},
    {"psrlq 32", c294},
    {"psrlq 33", c295},
    {"psrlq 63", c296},
    {"psrlq 64", c297},
    {"psrlq 127", c298},
    {"psrlq 255", c299},
    {"psraw 0", c300},
    {"psraw 1", c301},
    {"psraw 7", c302},
    {"psraw 15", c303},
    {"psraw 16", c304},
    {"psraw 17", c305},
    {"psraw 31", c306},
    {"psraw 32", c307},
    {"psraw 33", c308},
    {"psraw 63", c309},
    {"psraw 64", c310},
    {"psraw 127", c311},
    {"psraw 255", c312},
    {"psrad 0", c313},
    {"psrad 1", c314},
    {"psrad 7", c315},
    {"psrad 15", c316},
    {"psrad 16", c317},
    {"psrad 17", c318},
    {"psrad 31", c319},
    {"psrad 32", c320},
    {"psrad 33", c321},
    {"psrad 63", c322},
    {"psrad 64", c323},
    {"psrad 127", c324},
    {"psrad 255", c325},
    {"pslldq 0", c326},
    {"pslldq 1", c327},
    {"pslldq 7", c328},
    {"pslldq 15", c329},
    {"pslldq 16", c330},
    {"pslldq 17", c331},
    {"pslldq 31", c332},
    {"pslldq 32", c333},
    {"pslldq 33", c334},
    {"pslldq 63", c335},
    {"pslldq 64", c336},
    {"pslldq 127", c337},
    {"pslldq 255", c338},
    {"psrldq 0", c339},
    {"psrldq 1", c340},
    {"psrldq 7", c341},
    {"psrldq 15", c342},
    {"psrldq 16", c343},
    {"psrldq 17", c344},
    {"psrldq 31", c345},
    {"psrldq 32", c346},
    {"psrldq 33", c347},
    {"psrldq 63", c348},
    {"psrldq 64", c349},
    {"psrldq 127", c350},
    {"psrldq 255", c351},
    {"pshufd 00 reg", c352},
    {"pshufd 00 mem", c353},
    {"pshufd 00 self", c354},
    {"shufps 00 reg", c355},
    {"shufps 00 mem", c356},
    {"shufps 00 self", c357},
    {"pshuflw 00 reg", c358},
    {"pshuflw 00 mem", c359},
    {"pshuflw 00 self", c360},
    {"pshufhw 00 reg", c361},
    {"pshufhw 00 mem", c362},
    {"pshufhw 00 self", c363},
    {"pshufd 1b reg", c364},
    {"pshufd 1b mem", c365},
    {"pshufd 1b self", c366},
    {"shufps 1b reg", c367},
    {"shufps 1b mem", c368},
    {"shufps 1b self", c369},
    {"pshuflw 1b reg", c370},
    {"pshuflw 1b mem", c371},
    {"pshuflw 1b self", c372},
    {"pshufhw 1b reg", c373},
    {"pshufhw 1b mem", c374},
    {"pshufhw 1b self", c375},
    {"pshufd 4e reg", c376},
    {"pshufd 4e mem", c377},
    {"pshufd 4e self", c378},
    {"shufps 4e reg", c379},
    {"shufps 4e mem", c380},
    {"shufps 4e self", c381},
    {"pshuflw 4e reg", c382},
    {"pshuflw 4e mem", c383},
    {"pshuflw 4e self", c384},
    {"pshufhw 4e reg", c385},
    {"pshufhw 4e mem", c386},
    {"pshufhw 4e self", c387},
    {"pshufd 93 reg", c388},
    {"pshufd 93 mem", c389},
    {"pshufd 93 self", c390},
    {"shufps 93 reg", c391},
    {"shufps 93 mem", c392},
    {"shufps 93 self", c393},
    {"pshuflw 93 reg", c394},
    {"pshuflw 93 mem", c395},
    {"pshuflw 93 self", c396},
    {"pshufhw 93 reg", c397},
    {"pshufhw 93 mem", c398},
    {"pshufhw 93 self", c399},
    {"pshufd e4 reg", c400},
    {"pshufd e4 mem", c401},
    {"pshufd e4 self", c402},
    {"shufps e4 reg", c403},
    {"shufps e4 mem", c404},
    {"shufps e4 self", c405},
    {"pshuflw e4 reg", c406},
    {"pshuflw e4 mem", c407},
    {"pshuflw e4 self", c408},
    {"pshufhw e4 reg", c409},
    {"pshufhw e4 mem", c410},
    {"pshufhw e4 self", c411},
    {"pshufd ff reg", c412},
    {"pshufd ff mem", c413},
    {"pshufd ff self", c414},
    {"shufps ff reg", c415},
    {"shufps ff mem", c416},
    {"shufps ff self", c417},
    {"pshuflw ff reg", c418},
    {"pshuflw ff mem", c419},
    {"pshuflw ff self", c420},
    {"pshufhw ff reg", c421},
    {"pshufhw ff mem", c422},
    {"pshufhw ff self", c423},
    {"shufpd 0 reg", c424},
    {"shufpd 0 mem", c425},
    {"shufpd 0 self", c426},
    {"shufpd 1 reg", c427},
    {"shufpd 1 mem", c428},
    {"shufpd 1 self", c429},
    {"shufpd 2 reg", c430},
    {"shufpd 2 mem", c431},
    {"shufpd 2 self", c432},
    {"shufpd 3 reg", c433},
    {"shufpd 3 mem", c434},
    {"shufpd 3 self", c435},
    {"movlhps", c436},
    {"movhlps", c437},
    {"movlpd", c438},
    {"movlpd unaligned", c439},
    {"movhpd", c440},
    {"movhpd unaligned", c441},
    {"movlps", c442},
    {"movlps unaligned", c443},
    {"movhps", c444},
    {"movhps unaligned", c445},
    {"high registers", c446},
    {"broadcast multiply", c447},
};

/* Single-precision values where packed float operations must leave a block. */
static const uint32_t singles[] = {
    0, 0x80000000, 0x3f800000, 0xbf800000, 0x40000000, 0x3f000000, 0x3dcccccd, 0x7f7fffff,
    0x00800000, 0x80800000, 0x007fffff, 0x00000001, 0x7f800000, 0xff800000, 0x7fc00001,
    0x7f800001, 0xffc00000, 0x1f800000, 0x20000000, 0x7e800000, 0x34000000,
};
static const uint8_t bytes[] = {0, 1, 2, 0x7e, 0x7f, 0x80, 0x81, 0xfe, 0xff};

static uint64_t state = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Random bits, boundary bytes, special singles, or ordinary doubles. */
static uint64_t pick(unsigned how) {
    uint64_t v = 0;
    switch (how) {
    case 0: return next();
    case 1:
        for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)bytes[next() % COUNT(bytes)] << (8 * i);
        return v;
    case 2:
        for (unsigned i = 0; i < 2; ++i) v |= (uint64_t)singles[next() % COUNT(singles)] << (32 * i);
        return v;
    case 3:
        return (0x3f000000u + (next() & 0x01ffffffu)) | (uint64_t)(0x3f000000u + (next() & 0x01ffffffu)) << 32;
    default:
        return 0x3fe0000000000000ull + (next() & 0x001fffffffffffffull);
    }
}

int main(int argc, char **argv) {
    static const uint32_t settings[] = {0x1f80, 0x1f80, 0x1f80, 0x1fbf, 0x3f80, 0x9fc0};
    static uint64_t x[2] __attribute__((aligned(16))), y[4] __attribute__((aligned(16)));
    for (unsigned c = 0; c < COUNT(cases); ++c) {
        if (argc > 1 && strcmp(argv[1], cases[c].name)) continue;
        uint64_t hash = 0xcbf29ce484222325ull;
        state = 0x9e3779b97f4a7c15ull + c;
        for (unsigned at = 0; at < 3000; ++at) {
            const unsigned how = (at >> 4) % 5;
            x[0] = pick(how);
            x[1] = pick(how);
            y[0] = pick(how);
            y[1] = pick(how);
            if (!(at & 7u)) y[0] = x[0]; /* equal lanes for the comparisons */
            const uint32_t csr = settings[(at >> 2) % COUNT(settings)];
            Out o = {{0, 0}, 0};
            cases[c].run(x, y, &csr, &o);
            const uint64_t words[3] = {o.value[0], o.value[1], o.mxcsr};
            for (unsigned i = 0; i < 3; ++i) hash = (hash ^ words[i]) * 0x100000001b3ull;
            if (argc > 1)
                printf("%u x=%016llx:%016llx y=%016llx:%016llx o=%016llx:%016llx csr=%x/%x\n", at,
                       (unsigned long long)x[1], (unsigned long long)x[0],
                       (unsigned long long)y[1], (unsigned long long)y[0],
                       (unsigned long long)o.value[1], (unsigned long long)o.value[0], csr, o.mxcsr);
        }
        printf("%s %016llx\n", cases[c].name, (unsigned long long)hash);
    }
    const uint32_t clean = 0x1f80;
    __asm__ volatile("ldmxcsr %0" :: "m"(clean));
    return 0;
}
