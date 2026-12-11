/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Exhaust the documented filename alphabet and length, checking that the
 * receiver writes only the validated string and its terminator. */
static void path_matrix(void)
{
    static const char root[]="skrillex/machines/";
    static const char alphabet[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    const size_t prefix=sizeof root-1;
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE]="SKRHAND1";
    char guarded[SKR_EXOBOOT_PATH_CAP+2], expected[sizeof guarded];
    slot[8]=1;
    for(size_t len=0;len<=61;++len){
        memset(slot+16,0,128);
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'A',len);
        memcpy(slot+16+prefix+len,".ini",4);
        slot[12]=(uint8_t)(prefix+len+4);
        memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
        int ok=len>=1&&len<=60;
        if(ok)memcpy(expected+1,slot+16,(size_t)slot[12]+1);
        assert(skr_exoboot_machine_path(slot,sizeof slot,guarded+1)==ok);
        assert(!memcmp(guarded,expected,sizeof guarded));
    }
    uint8_t original[sizeof slot];
    for(size_t len=1;len<=60;++len)
    for(size_t pos=0;pos<len;++pos)for(unsigned c=0;c<256;++c){
        memset(slot+16,0,128);memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'A',len);memcpy(slot+16+prefix+len,".ini",4);
        slot[12]=(uint8_t)(prefix+len+4);slot[16+prefix+pos]=(uint8_t)c;
        memcpy(original,slot,sizeof slot);
        memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
        int ok=memchr(alphabet,(int)c,sizeof alphabet-1)!=NULL;
        if(ok)memcpy(expected+1,slot+16,(size_t)slot[12]+1);
        assert(skr_exoboot_machine_path(slot,sizeof slot,guarded+1)==ok);
        assert(!memcmp(guarded,expected,sizeof guarded));
        assert(!memcmp(slot,original,sizeof slot));
    }
    memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
    assert(!skr_exoboot_machine_path(NULL,sizeof slot,guarded+1));
    assert(!skr_exoboot_machine_path(slot,sizeof slot,NULL));
    assert(!skr_exoboot_machine_path(slot,SIZE_MAX,guarded+1));
    assert(!memcmp(guarded,expected,sizeof guarded));
}
static void header_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t len=1;len<=60;++len){
        uint8_t slot[SKR_EXOBOOT_SLOT_SIZE]="SKRHAND1", original[sizeof slot];
        char guarded[SKR_EXOBOOT_PATH_CAP+2], expected[sizeof guarded];
        const size_t n=prefix+len+4;
        slot[8]=1;slot[12]=(uint8_t)n;
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'A',len);
        memcpy(slot+16+prefix+len,".ini",4);
        for(size_t pos=0;pos<16;++pos){
            uint8_t saved=slot[pos];
            for(unsigned c=0;c<256;++c){
                slot[pos]=(uint8_t)c;
                memcpy(original,slot,sizeof slot);
                memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
                const int ok=c==saved;
                if(ok)memcpy(expected+1,slot+16,n+1);
                assert(skr_exoboot_machine_path(slot,sizeof slot,guarded+1)==ok);
                assert(!memcmp(guarded,expected,sizeof guarded));
                assert(!memcmp(slot,original,sizeof slot));
            }
            slot[pos]=saved;
        }
    }
}
/* Across all legal name lengths, every fixed path byte and every zero padding
 * byte must be checked, with no input or output mutation on refusal. */
static void fixed_path_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t len=1;len<=60;++len){
        uint8_t slot[SKR_EXOBOOT_SLOT_SIZE]="SKRHAND1", original[sizeof slot];
        char guarded[SKR_EXOBOOT_PATH_CAP+2], expected[sizeof guarded];
        const size_t n=prefix+len+4;
        slot[8]=1;slot[12]=(uint8_t)n;
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'A',len);
        memcpy(slot+16+prefix+len,".ini",4);
        for(size_t pos=0;pos<SKR_EXOBOOT_PATH_CAP;++pos){
            if(pos>=prefix&&pos<prefix+len)continue;
            uint8_t saved=slot[16+pos];
            for(unsigned c=0;c<256;++c){
                slot[16+pos]=(uint8_t)c;
                memcpy(original,slot,sizeof slot);
                memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
                int ok=c==saved;
                if(ok)memcpy(expected+1,slot+16,n+1);
                assert(skr_exoboot_machine_path(slot,sizeof slot,guarded+1)==ok);
                assert(!memcmp(guarded,expected,sizeof guarded));
                assert(!memcmp(slot,original,sizeof slot));
            }
            slot[16+pos]=saved;
        }
    }
}
/* Cross the on-wire length byte with every valid filename length. Also
 * exercise every supplied span from 0 through 2 slots, including oversized
 * buffers that really are readable. A refusal must not poison a valid retry. */
static void length_span_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t len=1;len<=60;++len){
        uint8_t slot[2*SKR_EXOBOOT_SLOT_SIZE]="SKRHAND1", original[sizeof slot];
        char guarded[SKR_EXOBOOT_PATH_CAP+2], expected[sizeof guarded];
        const size_t n=prefix+len+4;
        slot[8]=1;slot[12]=(uint8_t)n;
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'Z',len);
        memcpy(slot+16+prefix+len,".ini",4);
        for(unsigned declared=0;declared<256;++declared){
            slot[12]=(uint8_t)declared;
            memcpy(original,slot,sizeof slot);
            memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
            const int ok=declared==n;
            if(ok)memcpy(expected+1,slot+16,n+1);
            assert(skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,guarded+1)==ok);
            assert(!memcmp(guarded,expected,sizeof guarded));
            assert(!memcmp(slot,original,sizeof slot));
        }
        slot[12]=(uint8_t)n;
        memcpy(original,slot,sizeof slot);
        for(size_t size=0;size<=sizeof slot;++size){
            memset(guarded,0x5a,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
            const int ok=size==SKR_EXOBOOT_SLOT_SIZE;
            if(ok)memcpy(expected+1,slot+16,n+1);
            assert(skr_exoboot_machine_path(slot,size,guarded+1)==ok);
            assert(!memcmp(guarded,expected,sizeof guarded));
            assert(!memcmp(slot,original,sizeof slot));
            /* Reuse the same destination immediately, without clearing it. */
            memcpy(expected+1,slot+16,n+1);
            assert(skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,guarded+1));
            assert(!memcmp(guarded,expected,sizeof guarded));
            assert(!memcmp(slot,original,sizeof slot));
        }
    }
}
/* Unlike the span matrix's large backing buffer, these objects end at the
 * supplied span. ASan catches even read-only access beyond a short input. */
static void short_object_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t len=1;len<=60;++len){
        uint8_t full[SKR_EXOBOOT_SLOT_SIZE]="SKRHAND1";
        const size_t path_len=prefix+len+4;
        full[8]=1;full[12]=(uint8_t)path_len;
        memcpy(full+16,root,prefix);
        memset(full+16+prefix,'Q',len);
        memcpy(full+16+prefix+len,".ini",4);
        for(size_t n=0;n<sizeof full;++n){
            uint8_t *storage=malloc(n?n:1);
            char *out=malloc(SKR_EXOBOOT_PATH_CAP);
            char expected[SKR_EXOBOOT_PATH_CAP];
            assert(storage&&out);
            /* A non-null one-past pointer represents the zero-length span. */
            uint8_t *short_slot=storage+(n==0);
            if(n)memcpy(short_slot,full,n);
            memset(out,0xa5,SKR_EXOBOOT_PATH_CAP);
            memset(expected,0xa5,sizeof expected);
            assert(!skr_exoboot_machine_path(short_slot,n,out));
            assert(!memcmp(out,expected,sizeof expected));
            if(n)assert(!memcmp(short_slot,full,n));
            free(storage);
            memcpy(expected,full+16,path_len+1);
            assert(skr_exoboot_machine_path(full,sizeof full,out));
            assert(!memcmp(out,expected,sizeof expected));
            free(out);
        }
    }
}
/* Allocate precisely the documented input/output capacities. The previous
 * in-object canaries cannot expose read-only overrun of either buffer to ASan. */
static void exact_object_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t len=1;len<=60;++len){
        uint8_t *slot=calloc(SKR_EXOBOOT_SLOT_SIZE,1);
        char *out=malloc(SKR_EXOBOOT_PATH_CAP);
        uint8_t original[SKR_EXOBOOT_SLOT_SIZE];
        char expected[SKR_EXOBOOT_PATH_CAP];
        assert(slot&&out);
        memcpy(slot,"SKRHAND1",8);slot[8]=1;
        const size_t n=prefix+len+4;
        slot[12]=(uint8_t)n;
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'Q',len);
        memcpy(slot+16+prefix+len,".ini",4);
        /* A late invalid padding byte must not publish even a partial path. */
        slot[SKR_EXOBOOT_SLOT_SIZE-1]=1;
        memcpy(original,slot,sizeof original);
        memset(out,0xa5,SKR_EXOBOOT_PATH_CAP);
        memset(expected,0xa5,sizeof expected);
        assert(!skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,out));
        assert(!memcmp(slot,original,sizeof original));
        assert(!memcmp(out,expected,sizeof expected));
        slot[SKR_EXOBOOT_SLOT_SIZE-1]=0;
        original[SKR_EXOBOOT_SLOT_SIZE-1]=0;
        memcpy(expected,original+16,n+1);
        assert(skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,out));
        assert(!memcmp(slot,original,sizeof original));
        assert(!memcmp(out,expected,sizeof expected));
        free(out);free(slot);
    }
}
/* Reuse a previously populated destination across different path lengths.
 * Failure must retain the old path and success may write only the new string. */
static void reused_path_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t first=1;first<=60;++first)for(size_t second=1;second<=60;++second){
        uint8_t slot[SKR_EXOBOOT_SLOT_SIZE]="SKRHAND1", original[sizeof slot];
        char guarded[SKR_EXOBOOT_PATH_CAP+2], expected[sizeof guarded];
        slot[8]=1;slot[12]=(uint8_t)(prefix+first+4);
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'A',first);
        memcpy(slot+16+prefix+first,".ini",4);
        memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
        memcpy(expected+1,slot+16,(size_t)slot[12]+1);
        memcpy(original,slot,sizeof slot);
        assert(skr_exoboot_machine_path(slot,sizeof slot,guarded+1));
        assert(!memcmp(guarded,expected,sizeof guarded));
        assert(!memcmp(slot,original,sizeof slot));
        memset(slot+16,0,SKR_EXOBOOT_PATH_CAP);
        slot[12]=(uint8_t)(prefix+second+4);
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'B',second);
        memcpy(slot+16+prefix+second,".ini",4);
        slot[sizeof slot-1]=1;
        memcpy(original,slot,sizeof slot);
        assert(!skr_exoboot_machine_path(slot,sizeof slot,guarded+1));
        assert(!memcmp(guarded,expected,sizeof guarded));
        assert(!memcmp(slot,original,sizeof slot));
        slot[sizeof slot-1]=0;original[sizeof original-1]=0;
        memcpy(expected+1,slot+16,(size_t)slot[12]+1);
        assert(skr_exoboot_machine_path(slot,sizeof slot,guarded+1));
        assert(!memcmp(guarded,expected,sizeof guarded));
        assert(!memcmp(slot,original,sizeof slot));
    }
}
/* The wire slot and writable destination have byte alignment only. Exercise
 * every independent residue modulo eight, including refusal and retry. */
static void alignment_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t len=1;len<=60;++len)
    for(size_t in=0;in<8;++in)for(size_t out=0;out<8;++out){
        _Alignas(8) uint8_t storage[SKR_EXOBOOT_SLOT_SIZE+16], original[sizeof storage];
        _Alignas(8) char guarded[SKR_EXOBOOT_PATH_CAP+16], expected[sizeof guarded];
        uint8_t *slot=storage+8+in;
        char *path=guarded+8+out;
        const size_t n=prefix+len+4;
        memset(storage,0x6b,sizeof storage);memset(slot,0,SKR_EXOBOOT_SLOT_SIZE);
        memcpy(slot,"SKRHAND1",8);slot[8]=1;slot[12]=(uint8_t)n;
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'R',len);
        memcpy(slot+16+prefix+len,".ini",4);
        memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
        slot[SKR_EXOBOOT_SLOT_SIZE-1]=1;
        memcpy(original,storage,sizeof storage);
        assert(!skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,path));
        assert(!memcmp(storage,original,sizeof storage));
        assert(!memcmp(guarded,expected,sizeof guarded));
        slot[SKR_EXOBOOT_SLOT_SIZE-1]=0;
        memcpy(original,storage,sizeof storage);
        memcpy(expected+8+out,slot+16,n+1);
        assert(skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,path));
        assert(!memcmp(storage,original,sizeof storage));
        assert(!memcmp(guarded,expected,sizeof guarded));
    }
}
/* Adjacent wire objects are not a single slot. A valid or corrupt neighbor
 * must not affect decoding of the selected exact span. */
static void adjacent_slot_matrix(void)
{
    static const char root[]="skrillex/machines/";
    const size_t prefix=sizeof root-1;
    for(size_t first=1;first<=60;++first)for(size_t second=1;second<=60;++second){
        uint8_t slots[2*SKR_EXOBOOT_SLOT_SIZE]={0}, original[sizeof slots];
        char guarded[SKR_EXOBOOT_PATH_CAP+2], expected[sizeof guarded];
        const size_t lengths[]={first,second};
        for(size_t k=0;k<2;++k){
            uint8_t *slot=slots+k*SKR_EXOBOOT_SLOT_SIZE;
            memcpy(slot,"SKRHAND1",8);slot[8]=1;
            slot[12]=(uint8_t)(prefix+lengths[k]+4);
            memcpy(slot+16,root,prefix);
            memset(slot+16+prefix,k?'Z':'A',lengths[k]);
            memcpy(slot+16+prefix+lengths[k],".ini",4);
        }
        memset(guarded,0xa5,sizeof guarded);memcpy(expected,guarded,sizeof guarded);
        memcpy(original,slots,sizeof slots);
        assert(!skr_exoboot_machine_path(slots,sizeof slots,guarded+1));
        assert(!memcmp(guarded,expected,sizeof guarded));
        assert(!memcmp(slots,original,sizeof slots));
        for(size_t k=0;k<2;++k){
            uint8_t *slot=slots+k*SKR_EXOBOOT_SLOT_SIZE;
            uint8_t *neighbor=slots+(1-k)*SKR_EXOBOOT_SLOT_SIZE;
            for(unsigned corrupt=0;corrupt<2;++corrupt){
                neighbor[SKR_EXOBOOT_SLOT_SIZE-1]=(uint8_t)corrupt;
                memcpy(original,slots,sizeof slots);
                memcpy(expected+1,slot+16,(size_t)slot[12]+1);
                assert(skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,guarded+1));
                assert(!memcmp(guarded,expected,sizeof guarded));
                assert(!memcmp(slots,original,sizeof slots));
                if(corrupt){
                    assert(!skr_exoboot_machine_path(neighbor,SKR_EXOBOOT_SLOT_SIZE,guarded+1));
                    assert(!memcmp(guarded,expected,sizeof guarded));
                    assert(!memcmp(slots,original,sizeof slots));
                }
            }
            neighbor[SKR_EXOBOOT_SLOT_SIZE-1]=0;
        }
    }
}
int main(void)
{
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE] = "SKRHAND1";
    slot[8]=1;
    char out[SKR_EXOBOOT_PATH_CAP];
    memset(out,0xa5,sizeof out);
    char original[sizeof out];
    memcpy(original,out,sizeof out);
    assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
    assert(!memcmp(out,original,sizeof out));
    const char *name="skrillex/machines/arch-01.ini";
    slot[12]=(uint8_t)strlen(name);
    memcpy(slot+16,name,strlen(name));
    assert(skr_exoboot_machine_path(slot,sizeof slot,out));
    assert(!strcmp(out,name));
    memcpy(original,out,sizeof out);
    for(size_t n=0;n<sizeof slot;++n) {
        assert(!skr_exoboot_machine_path(slot,n,out));
        assert(!memcmp(out,original,sizeof out));
    }
    /* Every header byte and every trailing reserved byte must be checked. */
    for(size_t i=0;i<16;++i) {
        uint8_t saved=slot[i];
        slot[i]=0xff;
        assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!memcmp(out,original,sizeof out));
        slot[i]=saved;
    }
    for(size_t i=16+strlen(name);i<sizeof slot;++i) {
        slot[i]=1;
        assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!memcmp(out,original,sizeof out));
        slot[i]=0;
    }
    const char *bad[]={"skrillex/machines/../arch.ini","skrillex/machines/.ini",
                       "skrillex/machines/a/b.ini","skrillex/machines/a.iso","/arch.ini"};
    for(size_t i=0;i<sizeof bad/sizeof bad[0];++i) {
        memset(slot+16,0,128);
        slot[12]=(uint8_t)strlen(bad[i]);
        memcpy(slot+16,bad[i],slot[12]);
        assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!memcmp(out,original,sizeof out));
    }
    path_matrix();
    header_matrix();
    fixed_path_matrix();
    length_span_matrix();
    short_object_matrix();
    exact_object_matrix();
    reused_path_matrix();
    alignment_matrix();
    adjacent_slot_matrix();
    puts("Exoboot V1 receiver: PASS");
    return 0;
}
