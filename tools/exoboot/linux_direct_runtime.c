/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#ifdef SKR_X64_NATIVE_PROFILE
#include "skrillex/native_profile_bus.h"
_Static_assert(SKR_LD_PROFILE_OFFSET >= (SKR_LINUX_DIRECT_STOP_WORD+1)*4u,"profile overlaps legacy report");
_Static_assert(SKR_LD_PROFILE_OFFSET+SKR_LD_PROFILE_WORDS*4u<=0x1000u,"profile exceeds mailbox");
_Static_assert(SKR_LD_PROFILE_WORDS*4u==24u+SKR_PROFILE_WIRE_BYTES,"profile envelope size");
#endif
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
#include "linux_direct_cache_mmu.h"
#endif

#include <stddef.h>
#include <stdint.h>

enum {
    STACK_LEASE_OFFSET = 0x00100000,
    STACK_GUARD_END = 0x00101000,
    STACK_TOP_OFFSET = 0x001f0000,
    STACK_PATTERN = 0xa5,
    A57_CACHE_LINE_BYTES = 64
};

_Static_assert(SKR_LD_I_RESERVED_119 - SKR_LD_I_MAGIC + 1 ==
                   SKR_LINUX_DIRECT_INPUT_WORDS,
               "profile14 input word count");
_Static_assert(SKR_LINUX_DIRECT_REPORT_WORDS <= SKR_LINUX_DIRECT_INPUT_WORD,
               "profile14 report/input separation");
_Static_assert(SKR_LINUX_DIRECT_STOP_WORD * sizeof(uint32_t) < 0x1000,
               "profile14 mailbox fits before vectors");
_Static_assert(STACK_TOP_OFFSET - STACK_LEASE_OFFSET ==
                   SKR_LINUX_DIRECT_STACK_LEASE_BYTES,
               "profile14 stack lease");
_Static_assert(STACK_TOP_OFFSET - STACK_GUARD_END ==
                   SKR_LINUX_DIRECT_STACK_USABLE_BYTES,
               "profile14 usable stack");

void *memcpy(void *destination, const void *source, size_t size) {
    uint8_t *out = destination;
    const uint8_t *in = source;
    for (size_t i = 0; i < size; ++i) out[i] = in[i];
    return destination;
}

void *memset(void *destination, int value, size_t size) {
    uint8_t *out = destination;
    for (size_t i = 0; i < size; ++i) out[i] = (uint8_t)value;
    return destination;
}

void *memmove(void *destination, const void *source, size_t size) {
    uint8_t *out = destination;
    const uint8_t *in = source;
    if ((uintptr_t)out < (uintptr_t)in) return memcpy(out, in, size);
    while (size) {
        --size;
        out[size] = in[size];
    }
    return destination;
}

int memcmp(const void *left, const void *right, size_t size) {
    const uint8_t *a = left;
    const uint8_t *b = right;
    for (size_t i = 0; i < size; ++i) {
        if (a[i] != b[i]) return (int)a[i] - (int)b[i];
    }
    return 0;
}

static void barrier(void) {
    __asm__ volatile("dsb sy" ::: "memory");
}

static void clean_data_cache(const void *memory, size_t size) {
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
    /* The complete mailbox, including report, progress and STOP, occupies the
     * dedicated Normal Non-cacheable page. Before MMU enable the D-cache is
     * off; afterwards AttrIdx1 keeps these stores non-cacheable. A DSB is the
     * required publication boundary and DC maintenance is neither needed nor
     * appropriate for this mapping. */
    (void)memory;
    (void)size;
    barrier();
#else
    uintptr_t line = (uintptr_t)memory & ~(uintptr_t)(A57_CACHE_LINE_BYTES - 1);
    const uintptr_t end = (uintptr_t)memory + size;
    while (line < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(line) : "memory");
        line += A57_CACHE_LINE_BYTES;
    }
    barrier();
#endif
}

#ifdef SKR_X64_NATIVE_PROFILE
static void publish_profile(volatile uint32_t *mailbox,const uint8_t *profile,
                            const SkrLinuxDirectReport *report,uint32_t generation)
{
    uint32_t record[SKR_LD_PROFILE_WORDS]={SKR_LD_PROFILE_MAGIC,1,
        SKR_LD_PROFILE_WORDS,generation,report->words[SKR_LD_R_CRC32C]};
    for(unsigned i=0;i<SKR_PROFILE_WIRE_BYTES;++i)
        record[5+i/4]|=(uint32_t)profile[i]<<(8u*(i%4));
    if(record[5]!=SKR_PROFILE_MAGIC || !skr_linux_direct_report_passed(report))
        return;
    record[SKR_LD_PROFILE_WORDS-1]=skr_linux_direct_report_crc32c(record,SKR_LD_PROFILE_WORDS-1);
    volatile uint32_t *dst=mailbox+SKR_LD_PROFILE_OFFSET/4u;
    dst[0]=0;
    barrier();
    for(unsigned i=1;i<SKR_LD_PROFILE_WORDS;++i)dst[i]=record[i];
    barrier();
    dst[0]=record[0];
    clean_data_cache((const void *)dst,sizeof record);
}
#endif

static void publish_report(volatile uint32_t *mailbox,
                           const SkrLinuxDirectReport *report) {
    for (unsigned i = 1; i < SKR_LINUX_DIRECT_REPORT_WORDS; ++i)
        mailbox[i] = report->words[i];
    barrier();
    mailbox[SKR_LD_R_MAGIC] = report->words[SKR_LD_R_MAGIC];
    barrier();
}

static void publish_and_clean(volatile uint32_t *mailbox,
                              const SkrLinuxDirectReport *report) {
    publish_report(mailbox, report);
    clean_data_cache((const void *)mailbox,
                     (SKR_LD_RT_REPORT_CRC32C + 1) * sizeof(uint32_t));
}

static void publish_and_clean_stop(volatile uint32_t *mailbox) {
    volatile uint32_t *stop =
        skr_linux_direct_runtime_write_stop_word(mailbox);
    clean_data_cache((const void *)stop, sizeof *stop);
}

#ifdef SKR_LINUX_DIRECT_PROGRESS
typedef struct RuntimeProgress {
    volatile uint32_t *mailbox;
    uint32_t sequence;
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
    SkrStageClock timing;
    unsigned timing_ready;
#endif
} RuntimeProgress;

#ifdef SKR_X64_NATIVE_PROFILE_TIMED
_Static_assert(SKR_LD_TIMING_OFFSET>=SKR_LD_LIVE_OFFSET+SKR_LD_LIVE_WORDS*4u,"timing overlaps live");
_Static_assert(SKR_LD_TIMING_OFFSET+SKR_LD_TIMING_WORDS*4u<=0x1000u,"timing exceeds mailbox");
void skr_linux_direct_timing_observe(void *opaque,const SkrStageClock *timing)
{
    RuntimeProgress *p=opaque;
    if(p&&timing){p->timing=*timing;p->timing_ready=1;}
}
static void publish_timing(RuntimeProgress *p,const SkrLinuxDirectReport *report)
{
    if(!p->timing_ready||p->timing.invalid||!skr_linux_direct_report_passed(report))return;
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0":"=r"(hz));
    if(!hz||hz>UINT32_MAX)return;
    uint32_t r[SKR_LD_TIMING_WORDS]={0x31544c53u,1,SKR_LD_TIMING_WORDS,
        report->words[SKR_LD_R_GENERATION],report->words[SKR_LD_R_CRC32C],(uint32_t)hz,0,0};
    for(unsigned i=0;i<SKR_STAGE_COUNT;i++){
        r[8+4*i]=(uint32_t)p->timing.ticks[i];r[9+4*i]=(uint32_t)(p->timing.ticks[i]>>32);
        r[10+4*i]=(uint32_t)p->timing.samples[i];r[11+4*i]=(uint32_t)(p->timing.samples[i]>>32);
    }
    r[24]=skr_linux_direct_report_crc32c(r,24);
    volatile uint32_t *dst=p->mailbox+SKR_LD_TIMING_OFFSET/4u;
    dst[0]=0;barrier();
    for(unsigned i=1;i<SKR_LD_TIMING_WORDS;i++)dst[i]=r[i];
    barrier();dst[0]=r[0];barrier();
}
#endif

static void clear_progress(RuntimeProgress *context) {
    volatile uint32_t *journal =
        context->mailbox + SKR_LINUX_DIRECT_PROGRESS_WORD;
    for (unsigned i = 0; i < SKR_LINUX_DIRECT_PROGRESS_WORDS; ++i)
        journal[i] = 0;
    barrier();
    clean_data_cache((const void *)journal,
                     SKR_LINUX_DIRECT_PROGRESS_WORDS * sizeof(uint32_t));
}

#ifdef SKR_X64_NATIVE_PROFILE_LIVE
_Static_assert(SKR_LD_LIVE_OFFSET>=SKR_LD_PROFILE_OFFSET+SKR_LD_PROFILE_WORDS*4u,
               "live profile overlaps terminal receipt");
_Static_assert(SKR_LD_LIVE_OFFSET+SKR_LD_LIVE_WORDS*4u<=0x1000u,
               "live profile exceeds mailbox");
_Static_assert(SKR_LD_LIVE_WORDS==44u,"live profile wire size");
void skr_linux_direct_live_observe(void *opaque,const uint8_t *profile,
                                   size_t capacity,uint32_t generation)
{
    RuntimeProgress *context=opaque;
    if(!context || !profile || capacity!=SKR_PROFILE_WIRE_BYTES || generation!=1)
        return;
    volatile uint32_t *dst=context->mailbox+SKR_LD_LIVE_OFFSET/4u;
    uint32_t previous=dst[0];
    if((previous&1u)||previous>UINT32_MAX-2u)return;
    uint64_t ticks,frequency;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(ticks) :: "memory");
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if(!frequency||frequency>UINT32_MAX)return;
    uint32_t record[SKR_LD_LIVE_WORDS]={previous+2u,SKR_LD_LIVE_MAGIC,1,
        SKR_LD_LIVE_WORDS,generation,(uint32_t)ticks,(uint32_t)(ticks>>32),(uint32_t)frequency};
    for(unsigned i=0;i<SKR_PROFILE_WIRE_BYTES;i++)
        record[8+i/4]|=(uint32_t)profile[i]<<(8u*(i%4));
    record[43]=skr_linux_direct_report_crc32c(record,43);
    /* Dedicated Normal NC page. Reader must independently establish cache
     * visibility and observe two identical complete even-sequence records. */
    dst[0]=previous+1u;
    barrier();
    for(unsigned i=1;i<SKR_LD_LIVE_WORDS;i++)dst[i]=record[i];
    barrier();
    dst[0]=record[0];
    barrier();
}
#endif

static void publish_progress(void *opaque,
                             const SkrLinuxDirectProgress *progress) {
    RuntimeProgress *context = opaque;
    uint32_t record[SKR_LINUX_DIRECT_PROGRESS_WORDS];
    if (++context->sequence == 0) ++context->sequence;
    skr_linux_direct_progress_encode(record, context->sequence, progress);
    volatile uint32_t *journal =
        context->mailbox + SKR_LINUX_DIRECT_PROGRESS_WORD;

    /* Invalidate the record, publish the payload and CRC, then publish magic.
     * The host only consumes this line after checked CPU stop/invalidation. */
    journal[0] = 0;
    barrier();
    for (unsigned i = 1; i < SKR_LINUX_DIRECT_PROGRESS_WORDS; ++i)
        journal[i] = record[i];
    barrier();
    journal[0] = record[0];
    clean_data_cache((const void *)journal,
                     SKR_LINUX_DIRECT_PROGRESS_WORDS * sizeof(uint32_t));
}

static void publish_runtime_phase(RuntimeProgress *context, uint32_t phase,
                                  uint32_t status) {
    SkrLinuxDirectProgress progress = {
        .phase = phase,
        .runner_status = status
    };
    publish_progress(context, &progress);
}

#ifdef SKR_LINUX_DIRECT_CACHE_MMU
static void publish_cache_mmu_phase(
    RuntimeProgress *context, uint32_t phase,
    SkrLinuxDirectCacheMmuStatus status,
    const SkrLinuxDirectCacheMmuReadback *readback) {
    SkrLinuxDirectProgress progress;
    skr_linux_direct_cache_mmu_progress(
        phase, status, readback, &progress);
    publish_progress(context, &progress);
}
#endif

#ifndef SKR_LINUX_DIRECT_CACHE_MMU
static int enable_instruction_cache(uint32_t current_el) {
    uint64_t control = 0;
    uint64_t readback = 0;
    __asm__ volatile("ic iallu\n\tdsb sy\n\tisb" ::: "memory");
    switch (current_el) {
    case 4:
        __asm__ volatile("mrs %0, sctlr_el1" : "=r"(control));
        control |= UINT64_C(1) << 12;
        __asm__ volatile("msr sctlr_el1, %0\n\tisb" :: "r"(control) : "memory");
        __asm__ volatile("mrs %0, sctlr_el1" : "=r"(readback));
        break;
    case 8:
        __asm__ volatile("mrs %0, sctlr_el2" : "=r"(control));
        control |= UINT64_C(1) << 12;
        __asm__ volatile("msr sctlr_el2, %0\n\tisb" :: "r"(control) : "memory");
        __asm__ volatile("mrs %0, sctlr_el2" : "=r"(readback));
        break;
    case 12:
        __asm__ volatile("mrs %0, sctlr_el3" : "=r"(control));
        control |= UINT64_C(1) << 12;
        __asm__ volatile("msr sctlr_el3, %0\n\tisb" :: "r"(control) : "memory");
        __asm__ volatile("mrs %0, sctlr_el3" : "=r"(readback));
        break;
    default:
        return 0;
    }
    __asm__ volatile("isb" ::: "memory");
    return (readback & (UINT64_C(1) << 12)) != 0;
}
#endif

static void publish_rejected(volatile uint32_t *mailbox,
                             SkrLinuxDirectReport *report,
                             uint32_t runtime_state,
                             SkrLinuxDirectStatus status) {
    (void)skr_linux_direct_elf4(NULL, report);
    report->words[SKR_LD_R_STATUS] = (uint32_t)status;
    report->words[SKR_LD_R_STOP_REASON] = SKR_LINUX_DIRECT_STOP_NONE;
    report->words[SKR_LD_R_FLAGS] = 0;
    report->words[SKR_LD_R_CRC32C] = skr_linux_direct_report_crc32c(
        report->words, SKR_LINUX_DIRECT_REPORT_CRC_WORD);
    mailbox[SKR_LD_RT_STATE] = runtime_state;
    mailbox[SKR_LD_RT_STATUS] = (uint32_t)status;
    mailbox[SKR_LD_RT_REPORT_CRC32C] = report->words[SKR_LD_R_CRC32C];
    /* Preserve the last valid diagnostic phase on rejection.  A rejected
     * report can never satisfy the strict PASS predicate, and retaining the
     * journal is the only way to distinguish an entry/input/I-cache failure
     * in the checked post-stop snapshot. */
    publish_and_clean(mailbox, report);
    publish_and_clean_stop(mailbox);
}
#endif

void linux_direct_runtime_main(uint8_t *runtime) {
    volatile uint32_t *mailbox =
        (volatile uint32_t *)(runtime + SKR_LINUX_DIRECT_MAILBOX_OFFSET);
    SkrLinuxDirectReport report;
    SkrLinuxDirectInputs inputs;
    volatile uint32_t *stop = NULL;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    RuntimeProgress progress = {.mailbox = mailbox};
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
    SkrLinuxDirectCacheMmuReadback cache_mmu = {0};
#endif
    mailbox[SKR_LINUX_DIRECT_REPORT_WORDS] = 0;
    clear_progress(&progress);
    publish_runtime_phase(&progress,
                          SKR_LINUX_DIRECT_PROGRESS_RUNTIME_ENTRY, 0);
#endif

    mailbox[SKR_LD_RT_STACK_LEASE] = SKR_LINUX_DIRECT_STACK_LEASE_BYTES;
    mailbox[SKR_LD_RT_STACK_USABLE] = SKR_LINUX_DIRECT_STACK_USABLE_BYTES;
    if (!skr_linux_direct_runtime_decode_inputs(
            (uintptr_t)runtime, mailbox, &inputs, &stop) ||
        stop != mailbox + SKR_LINUX_DIRECT_STOP_WORD) {
#ifdef SKR_LINUX_DIRECT_PROGRESS
        publish_rejected(mailbox, &report,
                         SKR_LINUX_DIRECT_RUNTIME_INPUT_REJECTED,
                         SKR_LINUX_DIRECT_INVALID_ARGUMENT);
#else
        (void)skr_linux_direct_elf4(NULL, &report);
        mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_INPUT_REJECTED;
        mailbox[SKR_LD_RT_STATUS] = SKR_LINUX_DIRECT_INVALID_ARGUMENT;
        mailbox[SKR_LD_RT_REPORT_CRC32C] =
            report.words[SKR_LD_R_CRC32C];
        publish_and_clean(mailbox, &report);
        publish_and_clean_stop(mailbox);
#endif
        return;
    }

    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_INPUT_ACCEPTED;
    barrier();
#ifdef SKR_LINUX_DIRECT_PROGRESS
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
    publish_cache_mmu_phase(
        &progress, SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_BEGIN,
        SKR_LD_CACHE_MMU_OK, &cache_mmu);
    SkrLinuxDirectCacheMmuStatus cache_mmu_status =
        skr_linux_direct_cache_mmu_prepare(
            mailbox[SKR_LD_RT_CURRENT_EL], &cache_mmu);
    if (cache_mmu_status == SKR_LD_CACHE_MMU_OK)
        cache_mmu_status = skr_linux_direct_cache_mmu_enable(
            mailbox[SKR_LD_RT_CURRENT_EL], runtime, &inputs, &cache_mmu);
    if (cache_mmu_status != SKR_LD_CACHE_MMU_OK) {
        publish_cache_mmu_phase(
            &progress, SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_FAILED,
            cache_mmu_status, &cache_mmu);
        publish_rejected(mailbox, &report,
                         SKR_LINUX_DIRECT_RUNTIME_CACHE_MMU_REJECTED,
                         SKR_LINUX_DIRECT_MACHINE_REJECTED);
        return;
    }
    publish_runtime_phase(&progress,
                          SKR_LINUX_DIRECT_PROGRESS_ICACHE_READY, 1);
    publish_cache_mmu_phase(
        &progress, SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_READY,
        cache_mmu_status, &cache_mmu);
#else
    if (!enable_instruction_cache(mailbox[SKR_LD_RT_CURRENT_EL])) {
        publish_runtime_phase(&progress,
                              SKR_LINUX_DIRECT_PROGRESS_ICACHE_FAILED, 1);
        publish_rejected(mailbox, &report,
                         SKR_LINUX_DIRECT_RUNTIME_ICACHE_REJECTED,
                         SKR_LINUX_DIRECT_MACHINE_REJECTED);
        return;
    }
    publish_runtime_phase(&progress,
                          SKR_LINUX_DIRECT_PROGRESS_ICACHE_READY, 1);
#endif
#endif
    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_RUNNING;
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
    /* The mailbox page is Normal Non-cacheable after MMU enable. Publish the
     * timeout-visible state before entering the runner. */
    clean_data_cache(
        (const void *)(mailbox + SKR_LD_RT_STATE),
        (SKR_LD_RT_REPORT_CRC32C - SKR_LD_RT_STATE + 1) * sizeof(uint32_t));
#endif
#ifdef SKR_LINUX_DIRECT_PROGRESS
    publish_runtime_phase(&progress,
                          SKR_LINUX_DIRECT_PROGRESS_CALL_BOUNDARY, 0);
#ifdef SKR_X64_NATIVE_PROFILE
    uint8_t profile[SKR_PROFILE_WIRE_BYTES]={0};
    (void)skr_linux_direct_elf4_profile(&inputs,&report,publish_progress,&progress,
                                      profile,sizeof profile);
#else
    (void)skr_linux_direct_elf4_progress(
        &inputs, &report, publish_progress, &progress);
#endif
#else
    (void)skr_linux_direct_elf4(&inputs, &report);
#endif

    const uint8_t *lease = runtime + STACK_LEASE_OFFSET;
    const uint8_t *guard_end = runtime + STACK_GUARD_END;
    const uint8_t *stack_top = runtime + STACK_TOP_OFFSET;
    const uint8_t *first_changed = lease;
    while (first_changed < stack_top && *first_changed == STACK_PATTERN)
        ++first_changed;
    const size_t high_water = (size_t)(stack_top - first_changed);
    int guard_ok = 1;
    for (const uint8_t *p = lease; p < guard_end; ++p) {
        if (*p != STACK_PATTERN) guard_ok = 0;
    }
    mailbox[SKR_LD_RT_STACK_HIGH_WATER] = (uint32_t)high_water;
    mailbox[SKR_LD_RT_STACK_GUARD_OK] = (uint32_t)guard_ok;
    mailbox[SKR_LD_RT_ALLOCATION_CALLS] = 0;
    mailbox[SKR_LD_RT_STATUS] =
        skr_linux_direct_runtime_apply_stack_evidence(
            &report, guard_ok, high_water);
    mailbox[SKR_LD_RT_REPORT_CRC32C] = report.words[SKR_LD_R_CRC32C];
    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_REPORT_FINALIZED;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    clear_progress(&progress);
#endif
    publish_report(mailbox, &report);
#ifdef SKR_X64_NATIVE_PROFILE
    publish_profile(mailbox,profile,&report,inputs.generation);
#endif
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
    publish_timing(&progress,&report);
#endif

    /* Clean the complete immutable report before the host observes stop. */
    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_STOP_REQUESTED;
    clean_data_cache((const void *)mailbox,
                     (SKR_LD_RT_REPORT_CRC32C + 1) * sizeof(uint32_t));
    publish_and_clean_stop(mailbox);
}
