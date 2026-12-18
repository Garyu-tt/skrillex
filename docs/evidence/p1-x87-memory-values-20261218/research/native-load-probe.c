#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint8_t b[10]; } Raw;
typedef struct { _Alignas(16) uint8_t b[512]; } Fx;
typedef struct { uint8_t b[28]; } Env;
static unsigned u16(const uint8_t *p) {return p[0]|(unsigned)p[1]<<8;}
static void put(uint8_t *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(v>>(i*8));}
static void one(const char *name,uint64_t raw,unsigned width,unsigned cw,unsigned full) {
    Raw input;put(input.b,raw,8);input.b[8]=input.b[9]=0;
    Fx saved,initial={0},result;Env env;
    put(initial.b,cw,2);put(initial.b+2,0x4700,2);initial.b[4]=full?255:0;
    put(initial.b+24,0x1f80,4);
    for(unsigned i=0;i<8;++i){put(initial.b+32+16*i,UINT64_C(0x8000000000000000),8);put(initial.b+40+16*i,0x3fff,2);}
#define LOAD(instruction) __asm__ volatile("fxsave64 %[saved]; fxrstor64 %[initial]; " instruction " %[input]; fxsave64 %[result]; fnstenv %[env]; fxrstor64 %[saved]" \
        :[saved]"=m"(saved),[result]"=m"(result),[env]"=m"(env) \
        :[initial]"m"(initial),[input]"m"(input):"memory")
    if(width==4)LOAD("flds");else LOAD("fldl");
#undef LOAD
    printf("fld%u %s cw=%04x full=%u sw=%04x tag=%04x out=",8*width,name,cw,full,u16(result.b+2),u16(env.b+8));
    for(unsigned i=0;i<10;++i)printf("%02x",result.b[32+i]);printf(" fop=%04x\n",u16(result.b+6));
}
int main(void) {
    const struct {const char *name;uint64_t v32,v64;} values[]={
        {"+zero",0,0},{"-zero",0x80000000,UINT64_C(0x8000000000000000)},
        {"one",0x3f800000,UINT64_C(0x3ff0000000000000)},
        {"qnan",0x7fc12345,UINT64_C(0x7ff8123456789abc)},
        {"snan",0x7f800001,UINT64_C(0x7ff0000000000001)},
        {"-snan",0xff812345,UINT64_C(0xfff0123456789abc)},
        {"min-denormal",1,1},{"max-denormal",0x7fffff,UINT64_C(0xfffffffffffff)},
        {"min-normal",0x800000,UINT64_C(0x10000000000000)},
        {"inf",0x7f800000,UINT64_C(0x7ff0000000000000)}};
    for(unsigned i=0;i<sizeof values/sizeof values[0];++i)for(unsigned w=4;w<=8;w+=4)
        for(unsigned masks=0;masks<4;++masks)for(unsigned full=0;full<2;++full)
            one(values[i].name,w==4?values[i].v32:values[i].v64,w,0x37f^masks,full);
    return 0;
}
