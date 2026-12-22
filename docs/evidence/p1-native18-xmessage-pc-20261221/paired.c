/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC-only simulation. The time stamp is an event number, never a clock. */
#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>

enum { SLOTS=1536, WAYS=2, BANK=SLOTS/WAYS, FOUR=SLOTS/4, POLICIES=6 };
typedef struct { uint64_t pc, at; } Entry;
static Entry rows[POLICIES][SLOTS];
static uint64_t misses[POLICIES], probes[POLICIES], saved[POLICIES], lost[POLICIES];
static const char *names[]={"stock2","mixed2","stock4","mixed4","skew","reverse"};
static uint64_t mixed(uint64_t x)
{
    x=(x^(x>>33))*UINT64_C(0xff51afd7ed558ccd);
    x=(x^(x>>33))*UINT64_C(0xc4ceb9fe1a85ec53);
    return x^(x>>33);
}
static unsigned consult(unsigned p, uint64_t pc, uint64_t tick, uint64_t a, uint64_t b)
{
    unsigned width=(p==2 || p==3) ? 4 : 2;
    unsigned base=(p&1 ? b : a)%(SLOTS/width)*width;
    Entry *oldest=NULL;
    for (unsigned w=0; w<width; ++w) {
        unsigned slot=base+w;
        if (p>=4)
            slot=w*BANK+(((p==4)==(w==0) ? a : b)%BANK);
        Entry *e=&rows[p][slot];
        probes[p]++;
        if (e->at && e->pc==pc) {
            e->at=tick;
            return 0;
        }
        if (!oldest || e->at<oldest->at) oldest=e;
    }
    *oldest=(Entry){pc,tick};
    misses[p]++;
    return 1;
}
int main(void)
{
    uint64_t tick=0;
    for (;;) {
        unsigned char bytes[8];
        size_t n=fread(bytes,1,8,stdin);
        if (!n && feof(stdin) && !ferror(stdin)) break;
        if (n!=8 || ++tick>10000000) return 2;
        uint64_t pc=0;
        for (unsigned i=0;i<8;i++) pc|=(uint64_t)bytes[i]<<(8*i);
        uint64_t a=(pc>>1)^(pc>>7), b=mixed(pc);
        unsigned ref=consult(0,pc,tick,a,b);
        for (unsigned p=1;p<POLICIES;p++) {
            unsigned miss=consult(p,pc,tick,a,b);
            saved[p]+=ref && !miss;
            lost[p]+=!ref && miss;
        }
    }
    if (!tick) return 2;
    printf("{\"entries\":%" PRIu64 ",\"policies\":{",tick);
    for (unsigned p=0;p<POLICIES;p++) {
        if (misses[p]+saved[p]!=misses[0]+lost[p]) return 3;
        printf("%s\"%s\":{\"misses\":%" PRIu64 ",\"tag_checks\":%" PRIu64
               ",\"saved\":%" PRIu64 ",\"lost\":%" PRIu64 "}",
               p?",":"",names[p],misses[p],probes[p],saved[p],lost[p]);
    }
    puts("}}");
    return ferror(stdout)!=0;
}
