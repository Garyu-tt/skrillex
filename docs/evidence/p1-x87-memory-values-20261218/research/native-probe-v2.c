#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <cpuid.h>
typedef struct { uint8_t b[10]; } Raw;
typedef struct { _Alignas(16) uint8_t b[512]; } Fx;
typedef struct { uint8_t b[28]; } Env;
static unsigned u16(const uint8_t *p) {return p[0]|(unsigned)p[1]<<8;}
static void put(uint8_t *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(v>>(i*8));}
static void one(const char *name,Raw input,unsigned cw,unsigned full,unsigned store) {
    Fx saved,initial={0},result;Env env;Raw output;memset(&output,0xa5,sizeof output);
    put(initial.b,cw,2);put(initial.b+2,0x4700,2);initial.b[4]=full?255:0;
    put(initial.b+24,0x1f80,4);
    for(unsigned i=0;i<8;++i)memcpy(initial.b+32+16*i,input.b,10);
    if(store)__asm__ volatile("fxsave64 %[saved]; fxrstor64 %[initial]; fstpt %[output]; fxsave64 %[result]; fnstenv %[env]; fxrstor64 %[saved]"
        :[saved]"=m"(saved),[output]"+m"(output),[result]"=m"(result),[env]"=m"(env)
        :[initial]"m"(initial):"memory");
    else __asm__ volatile("fxsave64 %[saved]; fxrstor64 %[initial]; fldt %[input]; fxsave64 %[result]; fnstenv %[env]; fxrstor64 %[saved]"
        :[saved]"=m"(saved),[result]"=m"(result),[env]"=m"(env)
        :[initial]"m"(initial),[input]"m"(input):"memory");
    printf("%s %s cw=%04x full=%u sw=%04x tag=%04x out=",store?"fst80":"fld80",name,cw,full,u16(result.b+2),u16(env.b+8));
    const uint8_t *p=store?output.b:result.b+32;for(unsigned i=0;i<10;++i)printf("%02x",p[i]);puts("");
}
int main(void) {
    unsigned a=0,b=0,c=0,d=0;__get_cpuid(0,&a,&b,&c,&d);char vendor[13];memcpy(vendor,&b,4);memcpy(vendor+4,&d,4);memcpy(vendor+8,&c,4);vendor[12]=0;printf("vendor=%s\n",vendor);
    const struct {const char *name;uint64_t sig;unsigned se;} values[]={
        {"+zero",0,0},{"-zero",0,0x8000},{"one",UINT64_C(0x8000000000000000),0x3fff},
        {"inf",UINT64_C(0x8000000000000000),0x7fff},{"qnan",UINT64_C(0xc123456789abcdef),0x7fff},
        {"snan",UINT64_C(0x8000000000000001),0x7fff},{"denormal",1,0},
        {"pseudo-denormal",UINT64_C(0x8000000000000001),0},
        {"unnormal",UINT64_C(0x0123456789abcdef),0x1234},{"pseudo-inf",0,0x7fff},
        {"pseudo-nan",1,0x7fff},{"normal-zero-sig",0,0x1234}};
    for(unsigned i=0;i<sizeof values/sizeof values[0];++i){Raw v;put(v.b,values[i].sig,8);put(v.b+8,values[i].se,2);
        for(unsigned im=0;im<2;++im)for(unsigned full=0;full<2;++full)for(unsigned store=0;store<2;++store)
            one(values[i].name,v,0x37f-im,full,store);
    }
    return 0;
}
