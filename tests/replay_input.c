/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "../tools/linux/replay_input.h"
#include "replay_input_fixture.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RAM UINT64_C(0x100000000)
typedef struct Fixture {
    SkrMachine machine;
    SkrX64Pic8259 pic;
    ReplayInput inputs[2];
    uint8_t ram[16384];
} Fixture;
static void put(uint8_t *p,unsigned width,uint64_t value){for(unsigned i=0;i<width;++i)p[i]=(uint8_t)(value>>(8*i));}
static uint64_t get(const uint8_t *p,unsigned width){uint64_t v=0;for(unsigned i=0;i<width;++i)v|=(uint64_t)p[i]<<(8*i);return v;}
static void reg(Fixture*f,unsigned i,unsigned offset,uint32_t value){assert(skr_machine_write_le(&f->machine,REPLAY_INPUT_BASE(i)+offset,4,value)==SKR_MACHINE_OK);}
static uint64_t read_reg(Fixture*f,unsigned i,unsigned offset){uint64_t v;assert(skr_machine_read_le(&f->machine,REPLAY_INPUT_BASE(i)+offset,4,&v)==SKR_MACHINE_OK);return v;}
static unsigned base(unsigned i){return i*8192;}
static void setup(Fixture*f,unsigned i){
    assert(read_reg(f,i,8)==18);
    reg(f,i,0x70,1);reg(f,i,0x70,3);reg(f,i,0x24,1);reg(f,i,0x20,1);reg(f,i,0x70,11);
    for(unsigned q=0;q<2;++q){
        unsigned off=base(i)+q*0x800;
        reg(f,i,0x30,q);reg(f,i,0x38,32);
        const unsigned r[]={0x80,0x90,0xa0};const uint64_t a[]={RAM+off,RAM+off+0x200,RAM+off+0x300};
        for(unsigned j=0;j<3;++j){reg(f,i,r[j],(uint32_t)a[j]);reg(f,i,r[j]+4,(uint32_t)(a[j]>>32));}
        reg(f,i,0x44,1);
    }
    reg(f,i,0x70,15);
}
static void buffers(Fixture*f,unsigned i,unsigned first,unsigned count){
    unsigned off=base(i);
    for(unsigned n=first;n<first+count;++n){
        unsigned d=n%32;uint8_t*p=f->ram+off+d*16;
        put(p,8,RAM+off+0x1000+d*8);put(p+8,4,8);put(p+12,2,2);put(p+14,2,0);
        put(f->ram+off+0x204+d*2,2,d);
    }
    put(f->ram+off+0x202,2,first+count);
}
static unsigned used(Fixture*f,unsigned i){return(unsigned)get(f->ram+base(i)+0x302,2);}
static void acknowledge(Fixture*f,unsigned i){reg(f,i,0x64,1);}
int main(void){
    FILE*log=tmpfile();assert(log);
    Fixture*f=calloc(1,sizeof(*f));assert(f);skr_x64_pic8259_init(&f->pic);
    assert(skr_machine_map_ram(&f->machine,RAM,f->ram,sizeof f->ram,SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    assert(!replay_input_attach(&f->inputs[0],&f->machine,&f->pic,2,TEST_INPUT0,log));
    assert(!input_test_open_calls);
    input_test_init_error=ENOTTY;
    assert(!replay_input_attach(&f->inputs[0],&f->machine,&f->pic,0,TEST_INPUT0,log)&&errno==ENOTTY);
    assert(fcntl(input_test_fd[0],F_GETFD)==-1&&errno==EBADF&&!f->inputs[0].opened&&f->machine.region_count==1);
    input_test_init_error=0;
    /* A mapping collision must close its fd and leave existing regions intact. */
    SkrMachine collision={0};uint8_t occupied[512]={0};
    assert(skr_machine_map_ram(&collision,REPLAY_INPUT_BASE(0),occupied,sizeof occupied,SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    assert(!replay_input_attach(&f->inputs[0],&collision,&f->pic,0,TEST_INPUT0,log));
    assert(fcntl(input_test_fd[0],F_GETFD)==-1&&errno==EBADF&&collision.region_count==1);
    assert(replay_input_attach(&f->inputs[0],&f->machine,&f->pic,0,TEST_INPUT0,log));
    assert(replay_input_attach(&f->inputs[1],&f->machine,&f->pic,1,TEST_INPUT1,log));
    assert(f->machine.region_count==3);
    for(unsigned i=0;i<2;++i){
        assert((fcntl(f->inputs[i].fd,F_GETFL)&(O_NONBLOCK|O_ACCMODE))==O_NONBLOCK);
        assert(fcntl(f->inputs[i].fd,F_GETFD)&FD_CLOEXEC);
        assert(!replay_input_attach(&f->inputs[i],&f->machine,&f->pic,i,i?TEST_INPUT1:TEST_INPUT0,log));
        setup(f,i);buffers(f,i,0,16);
    }
    assert(replay_input_service(f->inputs,2,0));
    assert(used(f,0)==4&&used(f,1)==3); /* Native current state + SYN per device. */
    assert(f->pic.line_level==((1u<<10)|(1u<<11))&&replay_input_irq_pending(f->inputs,2));
    acknowledge(f,0);assert(f->pic.line_level==(1u<<11));acknowledge(f,1);
    assert(!f->pic.line_level);
    const struct input_event touch[]={{.type=EV_KEY,.code=BTN_TOUCH,.value=1},{.type=EV_ABS,.code=ABS_X,.value=600},{.type=EV_SYN}};
    const struct input_event pad[]={{.type=EV_KEY,.code=BTN_SOUTH,.value=1},{.type=EV_ABS,.code=ABS_X,.value=-1234},{.type=EV_SYN}};
    input_test_events(0,touch,3);input_test_events(1,pad,3);
    assert(replay_input_service(f->inputs,2,0));
    assert(used(f,0)==7&&used(f,1)==6&&f->pic.line_level==((1u<<10)|(1u<<11)));
    for(unsigned i=0;i<2;++i){
        const struct input_event*want=i?pad:touch;unsigned start=i?3:4;
        for(unsigned e=0;e<3;++e){uint8_t*b=f->ram+base(i)+0x1000+(start+e)*8;
            assert(get(b,2)==want[e].type&&get(b+2,2)==want[e].code&&(int32_t)(uint32_t)get(b+4,4)==want[e].value);}
        acknowledge(f,i);
    }
    assert(replay_input_service(f->inputs,2,10)&&input_test_last_wait==10);
    unsigned polls=input_test_poll_calls;assert(replay_input_service(f->inputs,2,0)&&input_test_poll_calls==polls);
    input_test_poll_error=EINTR;assert(replay_input_service(f->inputs,2,10));input_test_poll_error=0;
    input_test_poll_hup=1;assert(!replay_input_service(f->inputs,2,10)&&errno==ENODEV);input_test_poll_hup=0;
    assert(!replay_input_service(f->inputs,3,0)&&errno==EINVAL);
    assert(!replay_input_service(f->inputs,2,11)&&errno==EINVAL);
    /* Guest reset forces a real backend snapshot, and never resets its peer. */
    const uint64_t peer=f->inputs[1].device.events_delivered;
    reg(f,0,0x70,0);memset(f->ram,0,8192);setup(f,0);buffers(f,0,0,16);
    assert(replay_input_service(f->inputs,2,10)&&used(f,0)==4&&f->inputs[0].evdev.syncs==1);
    assert(f->inputs[1].device.events_delivered==peer);
    assert(get(f->ram+0x1000,2)==EV_KEY&&get(f->ram+0x1004,4)==1);
    input_test_read_error=ENODEV;assert(!replay_input_service(f->inputs,2,0)&&errno==ENODEV);input_test_read_error=0;
    for(unsigned i=0;i<2;++i){int fd=f->inputs[i].fd;assert(replay_input_close(&f->inputs[i]));assert(fcntl(fd,F_GETFD)==-1&&errno==EBADF);assert(replay_input_close(&f->inputs[i]));}
    assert(!f->pic.line_level);
    rewind(log);char receipt[16384];size_t n=fread(receipt,1,sizeof(receipt)-1,log);receipt[n]=0;
    assert(strstr(receipt,"\"event\":\"input_native_capabilities\"")&&strstr(receipt,"\"product\":256")&&strstr(receipt,"\"product\":257"));
    assert(strstr(receipt,"device-id=18 mmio=f0004000 irq=10")&&strstr(receipt,"device-id=18 mmio=f0005000 irq=11"));
    assert(fclose(log)==0);free(f);input_test_cleanup();
    puts("Replay evdev: two native capability snapshots, independent MMIO queues/IRQ10+11, bounded poll, reset resync, failures and owned-fd cleanup PASS");
    return 0;
}
