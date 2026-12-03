/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_FX_GP32_H
#define SKR_FX_GP32_H
#include "step.h"

/* Same-CPL0 interrupt gate, flat accessed 32-bit CS and flat writable SS
 * with B=1 already loaded. No stack switch or recursive fault delivery. */
typedef struct {
    Fx32Cpu cpu;
    uint32_t esp, flags, idt, gdt;
    uint16_t cs, idt_limit, gdt_limit;
} Gp32Cpu;
enum Gp32Result { GP32_RETIRED, GP32_ENTERED, GP32_STOPPED };
static inline enum Gp32Result gp32_enter(Gp32Cpu *s,const SkrMachine *bus,unsigned vector) {
    if ((vector!=13 && vector!=19) || (s->flags&(1u<<17))) return GP32_STOPPED;
    const uint8_t *gate,*desc,*entry;
    unsigned offset=vector*8;
    if (s->idt_limit<offset+7 || s->idt>UINT32_MAX-offset-7 ||
        skr_machine_ram_span(bus,s->idt+offset,8,SKR_MACHINE_READ,&gate)) return GP32_STOPPED;
    unsigned selector=fx_field(gate+2,2);
    if (!selector || selector!=s->cs || (selector&7) || gate[4] || gate[5]!=0x8e ||
        selector+7u>s->gdt_limit || s->gdt>UINT32_MAX-selector-7 ||
        skr_machine_ram_span(bus,s->gdt+selector,8,SKR_MACHINE_READ,&desc)) return GP32_STOPPED;
    static const uint8_t flat_code[]={0xff,0xff,0,0,0,0x9b,0xcf,0};
    uint32_t target=fx_field(gate,2)|(fx_field(gate+6,2)<<16);
    if (memcmp(desc,flat_code,8) ||
        skr_machine_ram_span(bus,target,1,SKR_MACHINE_EXECUTE,&entry)) return GP32_STOPPED;
    uint8_t *frame;
    unsigned bytes=vector==13 ? 16 : 12;
    if (s->esp<bytes || skr_machine_ram_write_span(bus,s->esp-bytes,bytes,&frame)) return GP32_STOPPED;
    if (vector==13) { fx_put(frame,4,0); frame+=4; }
    fx_put(frame,4,s->cpu.eip);
    fx_put(frame+4,4,s->cs);
    fx_put(frame+8,4,s->flags|(1u<<16)); /* RF in fault return image. */
    s->flags &= ~((1u<<16)|(1u<<14)|(1u<<9)|(1u<<8));
    s->esp-=bytes;
    s->cpu.eip=target;
    return GP32_ENTERED;
}
static inline enum Gp32Result gp32_step(Gp32Cpu *s,const SkrMachine *bus) {
    enum FxStop reason=fx32_step(&s->cpu,bus);
    if (reason==FX_DONE) return GP32_RETIRED;
    return reason==FX_GP ? gp32_enter(s,bus,13) : GP32_STOPPED;
}
#endif
