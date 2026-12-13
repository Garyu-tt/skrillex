/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Compile source/preos_memory.c separately with -ffreestanding -fno-builtin
 * -Dmemcpy=skr_test_memcpy -Dmemset=skr_test_memset -Dmemcmp=skr_test_memcmp,
 * then link this test with that object. Keep libc's own symbols untouched. */
#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>

void *skr_test_memcpy(void *, const void *, size_t);
void *skr_test_memset(void *, int, size_t);
int skr_test_memcmp(const void *, const void *, size_t);

int main(void) {
    unsigned char src[32], dst[32];
    const int fills[] = {INT_MIN,-257,-1,0,1,127,128,255,256,INT_MAX};
    for (size_t s=0;s<=32;++s) for (size_t d=0;d<=32;++d)
        for (size_t n=0;n<=32-s && n<=32-d;++n) {
            for (size_t i=0;i<32;++i) {src[i]=(unsigned char)(241+17*i);dst[i]=0x5a;}
            assert(skr_test_memcpy(dst+d,src+s,n)==dst+d);
            for (size_t i=0;i<32;++i) {
                assert(dst[i]==(i>=d && i-d<n ? (unsigned char)(241+17*(s+i-d)) : 0x5a));
                assert(src[i]==(unsigned char)(241+17*i));
            }
            assert(skr_test_memcmp(dst+d,src+s,n)==0);
        }
    for (size_t d=0;d<=32;++d) for (size_t n=0;n<=32-d;++n)
        for (size_t v=0;v<sizeof fills/sizeof fills[0];++v) {
            for (size_t i=0;i<32;++i) dst[i]=0x5a;
            assert(skr_test_memset(dst+d,fills[v],n)==dst+d);
            for (size_t i=0;i<32;++i)
                assert(dst[i]==(i>=d && i-d<n ? (unsigned char)fills[v] : 0x5a));
        }
    /* Every unsigned-byte pair at each position. Later bytes have opposite
     * ordering, so returning the last rather than first difference fails. */
    for (size_t p=0;p<32;++p) for (unsigned a=0;a<256;++a)
        for (unsigned b=0;b<256;++b) {
            for (size_t i=0;i<32;++i) src[i]=dst[i]=0x81;
            src[p]=(unsigned char)a;dst[p]=(unsigned char)b;
            if (a!=b && p+1<32) {src[p+1]=a<b?255:0;dst[p+1]=a<b?0:255;}
            assert(skr_test_memcmp(src,dst,p)==0);
            int r=skr_test_memcmp(src,dst,32);
            assert((r>0)-(r<0)==(a>b)-(a<b));
        }
    puts("Pre-OS memory helper boundaries: PASS");
    return 0;
}
