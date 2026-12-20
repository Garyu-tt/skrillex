/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Synthetic-only diagnostic witness. No persistent VM image API.
 * This TU imports replay_system.c to reuse its private ReplayBus and ports()
 * unchanged. Never link a second replay_system.o with this test.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "replay_system.c"
#include "linux_direct_sha256.h"
#include "skrillex/virtio_split.h"

#if !defined(SKR_DIAGNOSTIC_TRACK_OS_XMM) || !defined(SKR_X64_SYSTEM_CANONICAL_PAIR)
#error This fixture requires the diagnostic paired profile
#endif
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#define ENGINE SKR_X64_RUN_NATIVE
#else
#define ENGINE SKR_X64_RUN_REFERENCE
#endif
_Static_assert(sizeof(unsigned) == 4 && sizeof(size_t) == 8, "fixture ABI");
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"rejected line %d: %s\n",__LINE__,#x); exit(2); } } while (0)
enum { RAM = 2*1024*1024, ENTRY = 0x10000, DATA = 0x20000, LIMIT = 9000,
       FIRST = 8192, SECOND = 8196, MAX_CALLS = 4,
       PERM = SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE };
_Static_assert(FIRST == SKR_LINUX_REPLAY_SLICE, "slice size changed");

/* No stock code or inputs. Single two-MiB identity page with a fixed GDT. */
static const uint8_t program[] = {
    0xb8,'A',0,0,0, 0xba,0xf8,3,0,0, 0xee,       /* TX A */
    0xba,0xff,3,0,0, 0xb8,'B',0,0,0, 0xee,       /* UART scratch B */
    0x0f,0x20,0xe0, 0x0d,0,2,0,0, 0x0f,0x22,0xe0, /* CR4.OSFXSR */
    0xbf,0,0,2,0, 0xb8,18,0,0,0, 0x89,0x07,    /* [EDI] = 18 */
    0x66,0x0f,0x6e,0xc8,                         /* MOVD XMM1,EAX */
    0xb9,0xa5,0x0a,0,0,                          /* ECX=2725 */
    0xff,0xc3, 0xff,0xc9, 0x75,0xfa,             /* INC EBX; DEC ECX; JNZ */
    0xb8,0x34,0,0,0, 0xe6,0x43, 0xb8,100,0,0,0, /* 8192 retired */
    0xe6,0x40, 0xb8,0,0,0,0,                     /* PIT low byte only */
    0x81,0xfb,0xa5,0x0a,0,0, 0xfb,               /* CMP EBX,2725; STI */
    0x75,0x18, 0xfa, 0xe6,0x40,                  /* JNE failure; CLI; PIT high */
    0xec, 0xba,0xf8,3,0,0, 0xee, 0xec, 0xee,    /* scratch -> TX B, RX -> TX C */
    0x8b,0x07, 0x01,0xd8, 0x89,0x47,4,           /* [EDI+4]=[EDI]+EBX */
    0x66,0x0f,0x7e,0xce, 0xf4,                  /* MOVD ESI,XMM1; HLT */
    0x0f,0x0b                                    /* failure: UD2 */
};

typedef struct State {
    SkrMachine machine;
    uint8_t *ram;
    ReplayDevices d;
    SkrX64SystemState cpu;
    uint64_t retired, calls;
    unsigned phase;
    uint8_t transcript[4], length;
    unsigned emitted_here;
    SkrX64RunStatus status;
} State;

static int output(void *opaque, uint8_t byte) {
    State *s = opaque;
    if (s->length >= sizeof s->transcript) return 0;
    s->transcript[s->length++] = byte;
    ++s->emitted_here;
    return 1;
}

static void bind_new(State *s, int manual) {
    memset(s, 0, sizeof *s);
    s->ram = calloc(1, RAM);
    CHECK(s->ram && skr_machine_map_ram(&s->machine, 0, s->ram, RAM, PERM) == SKR_MACHINE_OK);
    CHECK(replay_devices_init(&s->d, output, s));
    if (manual) CHECK(skr_x64_lapic_map(&s->d.lapic, &s->machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
}

static void store64(State *s, uint64_t addr, uint64_t value) {
    CHECK(skr_machine_write_le(&s->machine, addr, 8, value) == SKR_MACHINE_OK);
}

static void initial_guest(State *s) {
    store64(s, 0x70000, 0x71003);
    store64(s, 0x71000, 0x72003);
    store64(s, 0x72000, 0x83);
    store64(s, 0x73010, UINT64_C(0x00af9b000000ffff));
    store64(s, 0x73018, UINT64_C(0x00cf93000000ffff));
    memcpy(s->ram+ENTRY, program, sizeof program);
    CHECK(skr_x64_uart16550_receive(&s->d.uart, 'C'));
    s->cpu = (SkrX64SystemState) {
        .registers = {[4] = SKR_LINUX_DIRECT16_STACK, [6] = SKR_LINUX_DIRECT16_BOOT_PARAMS},
        .rip = ENTRY, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
}

static void binding_check(const State *s) {
    CHECK(s->machine.region_count == 2 && s->machine.regions[0].ram == s->ram &&
          s->machine.regions[1].context == &s->d.lapic && s->d.lapic.mapped == 1);
    CHECK(s->d.opaque == s && s->d.transmit == output &&
          s->d.uart.tx_data == &s->d.tx && s->d.uart.tx_capacity == 1 && !s->d.uart.tx_length &&
          s->d.uart.irq_context == &s->d.pic && s->d.uart.set_irq == com1_irq &&
          s->d.rtc.pic == &s->d.pic);
}

/* Independent oracle. The stock adapter has no import path or clock phase
 * output. With no host clock, waits, or idle advance here the expected phase
 * is retired % 8. The split path captures actual phase at commit instead. */
static void oracle(State *s, uint64_t limit) {
    ReplayConfig config = {.entry = ENTRY, .budget = limit, .max_calls = MAX_CALLS,
                           .mode = ENGINE, .profile16 = 1};
    ReplayExecution x;
    CHECK(replay_execute(&s->machine, &s->d, &config, &x));
    CHECK(!x.accounting_fault && !x.idle.ticks && !x.clock_error && !x.host_clock_waits);
    s->cpu = x.state;
    s->retired = x.retired;
    s->calls = x.calls;
    s->status = x.status;
    s->phase = (unsigned)(x.retired % SKR_LD16_CYCLES_PER_TICK);
}

/* Restricted to a single low-half, deterministic, non-idling fixture. A
 * boundary exists only on return, after successful accounting/device sync. */
static void execute(State *s, uint64_t stop) {
    const SkrX64MmuConfig pg = replay_paging(1);
    const SkrX64InterruptSource src = skr_x64_pic8259_source(&s->d.pic);
    CHECK(stop <= LIMIT && stop > s->retired);
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheSession session = {0};
    CHECK(skr_x64_fixed_session_begin(&session));
#endif
    while (s->retired < stop) {
        CHECK(s->calls < MAX_CALLS);
        uint64_t slice = stop-s->retired;
        if (slice > SKR_LINUX_REPLAY_SLICE) slice = SKR_LINUX_REPLAY_SLICE;
        SkrX64RunResult r = {0};
        ReplayBus bus = {.devices=&s->d, .result=&r, .slice=slice,
            .clock = {.pit=&s->d.pit,.pic=&s->d.pic,.rtc=&s->d.rtc,
                      .uart=&s->d.uart,.phase=s->phase,.divided=1}};
        const SkrX64SystemConfig config = {.canonical_pair=1,
            .idt={.cs=16,.ss=24,.gdtr_base=SKR_LINUX_DIRECT16_GDT,.gdtr_limit=31,.gdtr_loaded=1},
            .lapic=&s->d.lapic,.port_io=ports,.port_io_context=&bus,.interrupt_source=&src};
        ++s->calls;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        s->status = skr_x64_fixed_session_run(&session, &s->machine, &pg, &config,
                                               0, UINT64_C(1)<<47, &s->cpu, slice, &r);
#else
        s->status = skr_x64_run_system(&s->machine, &pg, &config, 0, UINT64_C(1)<<47,
                                       &s->cpu, slice, ENGINE, &r);
#endif
        CHECK(skr_linux_replay_commit_slice(&bus.clock, &s->retired, LIMIT, slice, &r));
        s->phase = bus.clock.phase;
        if (s->status == SKR_X64_RUN_HALTED) break;
        CHECK(s->status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == slice);
    }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    CHECK(skr_x64_fixed_session_end(&session));
#endif
}

/* Canonical fields, no structure padding, pointers, host handles, executable
 * translations or transient bus/result state. The code only imports the two
 * fixed synthetic examples. Trust comes from independent compiled-in seals. */
typedef struct Wire {
    uint8_t *p;
    size_t i, n;
    int load;
} Wire;
static uint64_t number(Wire *w, uint64_t value, size_t width) {
    CHECK(width <= 8 && w->n-w->i >= width);
    uint64_t out = 0;
    for (size_t j=0; j<width; ++j) {
        if (!w->load) w->p[w->i] = (uint8_t)(value >> (8*j));
        out |= (uint64_t)w->p[w->i++] << (8*j);
    }
    return out;
}
static void bytes(Wire *w, void *b, size_t size) {
    CHECK(w->n-w->i >= size);
    if (w->load) memcpy(b, w->p+w->i, size);
    else memcpy(w->p+w->i, b, size);
    w->i += size;
}
#define FIX(val,n) CHECK(number(w,(val),(n)) == (val))
#define FIELD(x) do { (x) = number(w,(x),sizeof(x)); } while (0)
#define EACH(x) do { for (size_t i=0;i<sizeof(x)/sizeof((x)[0]);++i) FIELD((x)[i]); } while (0)
#define BYTES(x) bytes(w,(x),sizeof(x))
static void cpu_fields(Wire *w, SkrX64SystemState *c) {
#define F(x) FIELD(c->x)
    EACH(c->registers); F(rip); F(rflags); F(defined_flags); F(interrupt_shadow); F(halted);
    F(idtr_base); F(idtr_limit); F(idtr_loaded); F(cr2); F(page_fault_return_rsp);
    F(page_fault_active); F(page_fault_no_progress); F(cr3); F(cr3_loaded);
    F(gdtr_base); F(gdtr_limit); F(gdtr_loaded); F(cs); F(ss); F(segments_loaded);
    F(tr.base); F(tr.limit); F(tr.selector);
    F(syscall.star); F(syscall.lstar); F(syscall.fmask); F(syscall.sce); F(syscall.cstar);
    F(syscall.sysenter_cs); F(syscall.sysenter_esp); F(syscall.sysenter_eip);
    F(segment_bases.fs); F(segment_bases.gs); F(segment_bases.kernel_gs);
    F(write_protect); F(nx_enabled); F(mmu_controls_loaded);
    F(es); F(ds); F(fs); F(gs); F(supervisor_data_segments); F(cr4); F(cr4_loaded); F(cr0_extra_flags);
    EACH(c->debug.address); F(debug.status); F(debug.control);
    F(x87.control); F(x87.status); F(x87.tag); F(x87.initialized);
    F(x87.ip_offset); F(x87.ip_selector_opcode); F(x87.operand_offset); F(x87.operand_selector);
    BYTES(c->x87.physical_registers); F(tsc);
    F(fx.ip_high); F(fx.operand_high); F(fx.mxcsr); F(fx.initialized); BYTES(c->fx.xmm);
#undef F
}

static void chip(Wire *w, SkrX64Pic8259Chip *p) {
    FIELD(p->irr); FIELD(p->isr); FIELD(p->imr); FIELD(p->vector_base); FIELD(p->lowest_priority);
    FIELD(p->init_step); FIELD(p->expect_icw4); FIELD(p->single); FIELD(p->auto_eoi); FIELD(p->read_isr);
}
static void device_fields(Wire *w, ReplayDevices *d) {
#define F(x) FIELD(d->x)
    F(tx); F(pci.address); EACH(d->lapic.irr); EACH(d->lapic.isr); F(lapic.tpr); F(lapic.svr);
    F(lapic.base_msr); /* mapped and MMIO mapping recreated in bind_new */
    chip(w,&d->pic.master); chip(w,&d->pic.slave);
    F(pic.line_level); F(pic.elcr); F(pic.accepted);
#define CHANNEL(p) do { F(p.reload); F(p.counter); F(p.write_latch); F(p.read_latch); \
    F(p.access_mode); F(p.mode); F(p.write_phase); F(p.read_phase); F(p.latch_phase); \
    F(p.latch_valid); F(p.status_latch); F(p.status_valid); F(p.null_count); F(p.armed); F(p.output); \
} while (0)
    CHANNEL(pit); CHANNEL(pit.channel2); F(pit.channel2.gate); F(pit.speaker); F(pit.expirations);
#undef CHANNEL
    BYTES(d->rtc.ram); F(rtc.index); F(rtc.nmi_disabled); F(rtc.phase);
    F(uart.ier); F(uart.lcr); F(uart.mcr); F(uart.scr); F(uart.dll); F(uart.dlm); F(uart.fcr);
    F(uart.tx_total); F(uart.tx_dropped); F(uart.msr); F(uart.msr_delta); BYTES(d->uart.rx_fifo);
    F(uart.rx_head); F(uart.rx_ready); F(uart.rx_idle); F(uart.rx_overrun);
    F(uart.thre_pending); F(uart.irq_level);
#undef F
}

static void transfer(Wire *w, State *s) {
    FIX(UINT64_C(0x315550434b52534b),8); FIX(1,4); FIX(16,4);
    FIX(0,8); FIX(RAM,4); FIX(PERM,4); FIX(SKR_X64_LAPIC_BASE,8);
    FIX(SKR_LD16_CYCLES_PER_TICK,4); FIX(LIMIT,8); FIX(MAX_CALLS,4);
    /* Offset 56 is host loop call count. All other bytes compare exactly. */
    FIELD(s->calls); FIELD(s->retired); FIELD(s->phase);
    FIELD(s->length); BYTES(s->transcript);
    cpu_fields(w, &s->cpu); device_fields(w, &s->d);
    bytes(w, s->ram, RAM);
}

static void seal(const Wire *w, char hex[65]) {
    uint32_t words[8];
    sha256(w->p, w->i, words);
    for (int i=0; i<8; ++i) snprintf(hex+8*i,9,"%08" PRIx32, words[i]);
}

static void restore(State *s, Wire *w) {
    w->load = 1;
    w->n = fread(w->p, 1, w->n, stdin);
    CHECK(feof(stdin) && !ferror(stdin));
    w->i = w->n;
    char hash[65]; seal(w,hash);
    CHECK(!strcmp(hash,"2a9a05b80d0d267c7945c20a1528e75231f9a0320ddf6dad4c7e5f79306754f9") ||
          !strcmp(hash,"d8bc298e482ed7cf8eb2755cfd35433a9f6f518de2210578eb2be12b3dc48206"));
    w->i = 0;
    transfer(w,s);
    CHECK(w->n == w->i && s->retired == s->cpu.tsc && s->phase == s->retired%8 &&
          (s->retired == FIRST || s->retired == SECOND) && s->length == 1 &&
          !s->cpu.halted && !memcmp(s->ram+ENTRY,program,sizeof program));
    binding_check(s);
    w->load = 0;
}

static void ring_reset(void) {
    uint8_t mem[512] = {0};
    SkrMachine m = {0};
    CHECK(skr_machine_map_ram(&m, 0, mem, sizeof mem, SKR_MACHINE_READ|SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    SkrVirtioSplitLayout l = {.descriptors=0,.available=128,.used=256,.size=4};
    SkrVirtioSplit q = {.machine=&m,.layout=l,.completed=3};
    mem[256]=1; mem[258]=3;
    CHECK(skr_virtio_split_init(&q,&m,l) == SKR_VIRTIO_SPLIT_OK);
    CHECK(!mem[256] && !mem[258] && !q.completed);
    puts("{\"used_flags_before\":1,\"used_index_before\":3,\"cursor_before\":3,"
         "\"used_flags_after\":0,\"used_index_after\":0,\"cursor_after\":0}");
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    const char *mode = argv[1];
    if (!strcmp(mode, "ring-reset")) { ring_reset(); return 0; }
    State s;
    Wire w = {.p=malloc(RAM+8192), .n=RAM+8192}; CHECK(w.p);
    const int stock = !strncmp(mode,"oracle",6);
    bind_new(&s,!stock);
    const int load = !strncmp(mode,"resume",6);
    if (load) {
        restore(&s,&w);
        /* Deliberate omissions exercise sensitivity against the same oracle. */
        if (!strcmp(mode,"resume-no-phase")) s.phase=0;
        else if (!strcmp(mode,"resume-no-scratch")) s.d.uart.scr=0;
        else if (!strcmp(mode,"resume-no-ram-word")) s.ram[DATA]=0;
        else if (!strcmp(mode,"resume-no-xmm")) memset(s.cpu.fx.xmm,0,sizeof s.cpu.fx.xmm);
        else if (!strcmp(mode,"resume-no-pit-latch")) s.d.pit.write_latch=80;
        else CHECK(!strcmp(mode,"resume"));
    } else initial_guest(&s);
    uint64_t stop = LIMIT;
    if (!strcmp(mode,"oracle-first") || !strcmp(mode,"pause-first")) stop = FIRST;
    else if (!strcmp(mode,"oracle-second") || !strcmp(mode,"pause-second")) stop = SECOND;
    else CHECK(load || !strcmp(mode,"oracle"));
    if (stock) oracle(&s,stop); else execute(&s,stop);
    binding_check(&s);
    CHECK(s.retired <= stop && s.calls <= MAX_CALLS);
    CHECK((stop==LIMIT && s.status==SKR_X64_RUN_HALTED) ||
          (stop!=LIMIT && s.status==SKR_X64_RUN_BUDGET_EXHAUSTED && s.retired==stop));
    w.i=0; transfer(&w,&s);
    char hash[65]; seal(&w,hash);
    fprintf(stderr, "{\"sha256\":\"%s\",\"bytes\":%zu,\"cpu_bytes\":%zu,\"devices_bytes\":%zu,"
            "\"retired\":%" PRIu64 ",\"calls\":%" PRIu64 ",\"rip\":%" PRIu64 ","
            "\"tsc\":%" PRIu64 ",\"phase\":%u,\"halted\":%u,\"shadow\":%u,"
            "\"pit_write_phase\":%u,\"pit_latch\":%u,\"pit_counter\":%u,\"rtc_phase\":%u,"
            "\"scratch\":%u,\"rx_ready\":%u,\"tx_total\":%" PRIu64 ",\"new_output\":%u,"
            "\"xmm1\":%u,\"esi\":%" PRIu64 ",\"result\":%u}\n",
            hash,w.i,sizeof s.cpu,sizeof s.d,s.retired,s.calls,s.cpu.rip,s.cpu.tsc,s.phase,
            s.cpu.halted,s.cpu.interrupt_shadow,s.d.pit.write_phase,s.d.pit.write_latch,
            s.d.pit.counter,s.d.rtc.phase,s.d.uart.scr,s.d.uart.rx_ready,s.d.uart.tx_total,
            s.emitted_here,s.cpu.fx.xmm[1][0],s.cpu.registers[6],
            (unsigned)s.ram[DATA+4]+256u*s.ram[DATA+5]);
    CHECK(fwrite(w.p,1,w.i,stdout)==w.i && !fflush(stdout));
    free(s.ram); free(w.p);
    return 0;
}
