#ifndef SKRILLEX_FP_INTEGER_H
#define SKRILLEX_FP_INTEGER_H
#include <stdint.h>
#include <math.h>
/* Binary64 reference: valid conversions and masked invalid/precision status.
 * Unmasked exceptions stop without a write; deferred x87 traps are not modeled. */
static int fp_integer_result(double v,unsigned w,uint16_t control,uint16_t status,uint64_t *bits,uint16_t *next){
 if(w!=2&&w!=4&&w!=8)return 0;
 int invalid=!isfinite(v)||v< -0x1p63||v>=0x1p63;
 int64_t n=0;int inexact=0,up=0;
 if(!invalid){
  n=(int64_t)v;double frac=v-(double)n;int64_t truncated=n;
  unsigned rc=(control>>10)&3;
  double mag=frac<0?-frac:frac;
  if((rc==0&&(mag>0.5||(mag==0.5&&((uint64_t)n&1))))||(rc==1&&frac<0)||(rc==2&&frac>0))n+=frac<0?-1:1;
  inexact=frac!=0;up=n!=truncated;
  invalid=(w==2&&(n<INT16_MIN||n>INT16_MAX))||(w==4&&(n<INT32_MIN||n>INT32_MAX));
 }
 status&=(uint16_t)~0x200u;
 if(invalid){if(!(control&1))return 0;*bits=UINT64_C(1)<<(w*8-1);*next=status|1u;return 1;}
 if(inexact){if(!(control&0x20))return 0;status|=0x20u;if(up)status|=0x200u;}
 *bits=(uint64_t)n;*next=status;return 1;
}
#endif
