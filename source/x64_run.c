/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_run.h"

#include "skrillex/block_cache.h"
#include "skrillex/x64_cpuid.h"
#ifndef SKR_X64_REFERENCE_ONLY
#include "skrillex/aarch64_emit.h"
#ifndef SKR_X64_NATIVE_BORROWED
#include "skrillex/usir_opt.h"
#endif
#endif
#ifdef SKR_X64_FLAG_FORWARD
#include "skrillex/usir_opt.h"
#endif
#include "x64_profile.h"
#include "x64_lift_internal.h"
#include "x64_mmu_internal.h"
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
#include "skrillex/x86_softfloat.h"
#endif
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
#include "x64_x87_arithmetic.h"
#include "x64_x87_register.h"
#endif
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "skrillex/x87_fx64_image.h"
#include "x64_mmx_alu.h"
#include "x64_sse_integer.h"

#include "x64_x87_values.h"
#include <stdatomic.h>
#endif

#if !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_NATIVE_BORROWED)
#include <stdlib.h>
#endif
#include <string.h>
#ifdef SKR_X64_DISK_CACHE
#if defined(SKR_X64_REFERENCE_ONLY)
#error SKR_X64_DISK_CACHE holds native code and needs a native build
#endif
#include "x64_disk_cache_internal.h"
#endif

#ifndef SKR_X64_CACHE_ENTRIES
#define SKR_X64_CACHE_ENTRIES 64
#endif

#ifdef SKR_X64_REFERENCE_BORROWED
#if SKR_X64_CACHE_ENTRIES != 0
#error SKR_X64_REFERENCE_BORROWED requires SKR_X64_CACHE_ENTRIES=0
#endif
#ifndef SKR_X64_REFERENCE_INSTRUCTION_CAPACITY
#define SKR_X64_REFERENCE_INSTRUCTION_CAPACITY 1024
#endif
#ifndef SKR_X64_REFERENCE_VALUE_CAPACITY
#define SKR_X64_REFERENCE_VALUE_CAPACITY 4096
#endif
#endif

#ifdef SKR_X64_REFERENCE_ONLY
#ifndef SKR_X64_REFERENCE_BORROWED
#error SKR_X64_REFERENCE_ONLY requires SKR_X64_REFERENCE_BORROWED
#endif
#if SKR_X64_CACHE_ENTRIES != 0
#error SKR_X64_REFERENCE_ONLY requires SKR_X64_CACHE_ENTRIES=0
#endif
#endif

#ifdef SKR_X64_NATIVE_BORROWED
#ifdef SKR_X64_REFERENCE_ONLY
#error SKR_X64_NATIVE_BORROWED is incompatible with SKR_X64_REFERENCE_ONLY
#endif
#ifndef SKR_X64_REFERENCE_BORROWED
#error SKR_X64_NATIVE_BORROWED requires SKR_X64_REFERENCE_BORROWED
#endif
#if SKR_X64_CACHE_ENTRIES != 0
#error SKR_X64_NATIVE_BORROWED requires SKR_X64_CACHE_ENTRIES=0
#endif
#ifndef SKR_USIR_NO_HEAP
#error SKR_X64_NATIVE_BORROWED requires SKR_USIR_NO_HEAP
#endif
#ifndef SKR_BLOCK_CACHE_NO_HEAP
#error SKR_X64_NATIVE_BORROWED requires SKR_BLOCK_CACHE_NO_HEAP
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL
#error SKR_X64_NATIVE_BORROWED requires SKR_NATIVE_CODE_BARE_METAL
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL_BASE
#error SKR_NATIVE_CODE_BARE_METAL_BASE is required by SKR_X64_NATIVE_BORROWED
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL_BYTES
#error SKR_NATIVE_CODE_BARE_METAL_BYTES is required by SKR_X64_NATIVE_BORROWED
#endif
#ifndef SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT
#error SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT is required by SKR_X64_NATIVE_BORROWED
#endif
#if SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT < 4 || \
    (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT & \
     (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1)) != 0
#error SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT must be a power of two at least 4
#endif
#endif

#if defined(SKR_X64_FIXED_CACHE_4WAY) && !defined(SKR_X64_FIXED_CACHE_DENSE)
#error four-way comparison requires the hosted dense cache
#endif
#if defined(SKR_X64_FIXED_CACHE_DENSE) && \
    (!defined(SKR_X64_NATIVE_FIXED_CACHE) || \
     (!defined(SKR_X64_FIXED_CACHE_2WAY) && !defined(SKR_X64_FIXED_CACHE_4WAY)) || \
     !defined(SKR_NATIVE_CODE_BARE_METAL_TEST))
#error dense fixed cache requires a hosted-test fixed associative profile
#endif

enum {
    X64_DECODE_WINDOW = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15,
    X64_CACHE_ENTRIES = SKR_X64_CACHE_ENTRIES,
    X64_CACHE_BYTES = 512 * 1024,
    X64_CODE_CAPACITY = 64 * 1024,
    X64_DESCRIPTOR_OPERAND_BYTES = 10,
    X64_STAGED_VALUE_BYTES = 16,
    X64_STRING_ITERATION_QUANTUM = 1024,
    X64_DATA_SEGMENT_MASK = (1u << SKR_X64_SEG_ES) | (1u << SKR_X64_SEG_DS) |
                           (1u << SKR_X64_SEG_FS) | (1u << SKR_X64_SEG_GS)
};

#ifdef SKR_X64_NATIVE_BORROWED
_Static_assert((size_t)(SKR_NATIVE_CODE_BARE_METAL_BYTES) >= X64_CODE_CAPACITY,
               "native emitter arena must hold one complete x64 block");
#endif

/* One thread per vCPU: the borrowed translation cache and the TLB are then
 * per thread. Freestanding images have no thread storage and leave this off. */
#ifdef SKR_X64_VCPU_THREADS
#define SKR_X64_VCPU_LOCAL _Thread_local
#else
#define SKR_X64_VCPU_LOCAL
#endif

static unsigned long sessions_begun; /* a new one starts with an empty ring */
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#ifndef SKR_X64_NATIVE_BORROWED
#error SKR_X64_NATIVE_FIXED_CACHE requires SKR_X64_NATIVE_BORROWED
#endif
#include "x64_native_fixed_cache.h"
#include "native_code_fixed_internal.h"
#ifdef SKR_X64_FIXED_CACHE_DENSE
#include "x64_native_fixed_cache_dense.h"
#else
_Static_assert(SKR_NATIVE_CODE_BARE_METAL_BYTES >=
    SKR_X64_FIXED_CACHE_SLOTS * X64_CODE_CAPACITY, "fixed cache arena too small");
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS == 128, "fixed cache geometry mismatch");
#endif
_Static_assert((int)X64_DECODE_WINDOW == (int)SKR_X64_FIXED_CACHE_WINDOW,
    "fixed cache decode window mismatch");
static SKR_X64_VCPU_LOCAL SkrX64FixedCacheLease borrowed_arena_busy;
#ifdef SKR_X64_FIXED_CACHE_DENSE
/* Kept privately so a caller-modified session.arena cannot redirect reset. */
static SKR_X64_VCPU_LOCAL uintptr_t borrowed_storage_base;
#else
static SKR_X64_VCPU_LOCAL SkrX64FixedCacheEntry borrowed_slots[SKR_X64_FIXED_CACHE_SLOTS];
#ifdef SKR_X64_FIXED_CACHE_2WAY
static SKR_X64_VCPU_LOCAL uint8_t borrowed_victim[SKR_X64_FIXED_CACHE_SETS];
#endif
#endif
static SKR_X64_VCPU_LOCAL SkrX64FixedCacheSession *borrowed_owner;

#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
#define FIXED_DIAG_INC(field) do { \
    if (mode == SKR_X64_RUN_NATIVE) \
        skr_x64_fixed_stats_add(&result->fixed_cache.field, 1, \
                                &result->fixed_cache.overflow); \
} while (0)
#else
#define FIXED_DIAG_INC(field) ((void)0)
#endif

int skr_x64_fixed_session_begin(SkrX64FixedCacheSession *session)
{
    if (!session || !skr_x64_fixed_cache_acquire(&borrowed_arena_busy))
        return 0;
    uintptr_t arena = (uintptr_t)(SKR_NATIVE_CODE_BARE_METAL_BASE);
    if (!arena || (arena & (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1u)) ||
        arena > UINTPTR_MAX - (size_t)SKR_NATIVE_CODE_BARE_METAL_BYTES) {
        skr_x64_fixed_cache_release(&borrowed_arena_busy);
        return 0;
    }
#ifdef SKR_X64_FIXED_CACHE_DENSE
    borrowed_storage_base = arena;
    skr_x64_dense_reset((uint8_t *)arena);
#else
    memset(borrowed_slots, 0, sizeof borrowed_slots);
#endif
    session->arena = arena;
    session->call.busy = 0;
    ++sessions_begun;
    __atomic_store_n(&borrowed_owner, session, __ATOMIC_RELEASE);
    return 1;
}

int skr_x64_fixed_session_end(SkrX64FixedCacheSession *session)
{
    if (!session || __atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != session ||
        !skr_x64_fixed_cache_acquire(&session->call))
        return 0;
    if (__atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != session) {
        skr_x64_fixed_cache_release(&session->call);
        return 0;
    }
#ifdef SKR_X64_DISK_CACHE
    skr_x64_disk_cache_flush();
#endif
#ifdef SKR_X64_FIXED_CACHE_DENSE
    skr_x64_dense_reset((uint8_t *)borrowed_storage_base);
    borrowed_storage_base = 0;
#else
    memset(borrowed_slots, 0, sizeof borrowed_slots);
#endif
    __atomic_store_n(&borrowed_owner, NULL, __ATOMIC_RELEASE);
    session->arena = 0;
    skr_x64_fixed_cache_release(&session->call);
    skr_x64_fixed_cache_release(&borrowed_arena_busy);
    return 1;
}
#endif

/* Software TLB: linear page -> physical page for one run call. An entry is
 * filled only by a walk that needed no A/D update, so a hit never has to set
 * a bit and can never fault.
 *
 * The interpreter it replaces walked the live tables on every access, and the
 * guest relies on that (verify_pte_remap), so stale entries are not allowed:
 * - every physical page a cached walk read is marked in `tables`, and every
 *   entry remembers the tables it was built from;
 * - no write entry ever maps a marked page (marking a new one drops those that
 *   do), so any guest store into a live table takes the walking path, records
 *   the stored range, sets `dirty` and disables lookups; at the next
 *   instruction boundary the entries built from the stored table slots go;
 * - exception delivery and descriptor updates store outside this path and set
 *   `dirty` themselves, which drops everything;
 * - INVLPG drops the addressed page; MOV to CR0/CR3/CR4 and an EFER.NXE change
 *   drop everything. */
#ifndef SKR_X64_TLB_ENTRIES
#define SKR_X64_TLB_ENTRIES 256u
#endif
#if SKR_X64_TLB_ENTRIES
_Static_assert(!(SKR_X64_TLB_ENTRIES & (SKR_X64_TLB_ENTRIES - 1u)), "TLB geometry");
/* One bit per physical page: exact up to 2 GiB; higher pages alias, which only
 * costs extra flushes. */
#define SKR_X64_TLB_TABLE_WORDS (1u << 13)
#define SKR_X64_TLB_WRITTEN 4u
#define SKR_X64_TLB_MARKED 256u
/* Read table for the inline hit path (aarch64_tlb_probe.h): host address is
 * linear address plus addend. Holds only ordinary RAM pages that also have a live
 * read entry, and is emptied whenever lookups are disabled, because emitted code
 * does not test `dirty`. Off until the run loop uses it. */
#ifndef SKR_X64_INLINE_MEMORY
#define SKR_X64_INLINE_MEMORY 0
#endif
typedef struct SkrX64Tlb {
#if SKR_X64_INLINE_MEMORY
    /* [1] serves CPL 3. The stored tag has no CPL bit: the table choice carries it. */
    struct { uint64_t tag, addend; } host_read[2][SKR_X64_TLB_ENTRIES];
    /* Same, for pages with a live write entry; never a page-table page. */
    struct { uint64_t tag, addend; } host_write[2][SKR_X64_TLB_ENTRIES];
#endif
    struct { uint64_t tag, physical; } entry[3][SKR_X64_TLB_ENTRIES];
    /* Host address of the page behind entry[SKR_X64_MMU_EXECUTE][slot], or
     * NULL when it is not plain executable RAM. Valid only under that tag. */
    const uint8_t *exec_page[SKR_X64_TLB_ENTRIES];
    uint64_t tables[SKR_X64_TLB_TABLE_WORDS];
    /* The words of `tables` that have a bit, so that emptying them does not
     * touch the rest. A count past the list means all of them. */
    uint16_t marked[SKR_X64_TLB_MARKED];
    unsigned marked_count;
    unsigned dirty;
    /* One bit per slot that may hold a tag, so that a new run clears those and
     * a new table page looks at those, not at all of them. A superset. */
    uint64_t filled[3][(SKR_X64_TLB_ENTRIES + 63) / 64];
    /* What each entry[][] was walked from, for precise invalidation. */
    struct { uint64_t table[4]; uint8_t levels, large; } source[3][SKR_X64_TLB_ENTRIES];
    /* Guest-physical ranges stored into marked pages since the last boundary;
     * `full` asks for everything to go instead. */
    struct { uint64_t begin, end; } written[SKR_X64_TLB_WRITTEN];
    unsigned written_count, full;
} SkrX64Tlb;
static void tlb_drop_host(SkrX64Tlb *tlb) {
#if SKR_X64_INLINE_MEMORY
    memset(tlb->host_read, 0, sizeof tlb->host_read);
    memset(tlb->host_write, 0, sizeof tlb->host_write);
#else
    (void)tlb;
#endif
}
static void tlb_flush(SkrX64Tlb *tlb) {
    if (tlb) {
        memset(tlb->entry, 0, sizeof tlb->entry);
        tlb_drop_host(tlb);
        tlb->dirty = tlb->full = tlb->written_count = 0;
    }
}
#if SKR_X64_INLINE_MEMORY && defined(SKR_X64_INLINE_MEMORY_CHECK)
static int tlb_is_table(const SkrX64Tlb *tlb, uint64_t page);
static void tlb_check_host(const SkrX64Tlb *tlb, const SkrMachine *machine) {
    for (size_t slot = 0; tlb && !tlb->dirty && slot < SKR_X64_TLB_ENTRIES; ++slot) {
        const uint8_t *page = NULL;
        if (!tlb->entry[SKR_X64_MMU_EXECUTE][slot].tag || !tlb->exec_page[slot]) continue;
        if (skr_machine_ram_span(machine, tlb->entry[SKR_X64_MMU_EXECUTE][slot].physical, 4096,
                                 SKR_MACHINE_EXECUTE, &page) != SKR_MACHINE_OK ||
            page != tlb->exec_page[slot])
            __builtin_trap();
    }
    for (size_t index = 0; tlb && index < 4 * SKR_X64_TLB_ENTRIES; ++index) {
        const unsigned user = (index / SKR_X64_TLB_ENTRIES) & 1u;
        const int writing = index >= 2 * SKR_X64_TLB_ENTRIES;
        const SkrX64MmuAccess access = writing ? SKR_X64_MMU_WRITE : SKR_X64_MMU_READ;
        const size_t slot = index & (SKR_X64_TLB_ENTRIES - 1u);
        const uint64_t tag = writing ? tlb->host_write[user][slot].tag
                                     : tlb->host_read[user][slot].tag;
        const uint64_t addend = writing ? tlb->host_write[user][slot].addend
                                        : tlb->host_read[user][slot].addend;
        if (!tag) continue;
        const uint8_t *page = NULL;
        if (tlb->dirty || (tag & UINT64_C(0xfff)) != 0xfff ||
            ((tag & ~UINT64_C(0xfff)) | (user ? 2u : 0u) | 1u) != tlb->entry[access][slot].tag ||
            (writing && tlb_is_table(tlb, tlb->entry[access][slot].physical >> 12)) ||
            skr_machine_ram_span(machine, tlb->entry[access][slot].physical, 4096,
                                 writing ? SKR_MACHINE_WRITE : SKR_MACHINE_READ,
                                 &page) != SKR_MACHINE_OK ||
            (uint64_t)(uintptr_t)page - (tag & ~UINT64_C(0xfff)) != addend)
            __builtin_trap();
    }
}
#endif
/* Every run starts here, so only what is read without a live tag is cleared:
 * the tags, the page-table marks and the pending state. exec_page[] and source[]
 * mean nothing until their entry's tag is set again. */
static void tlb_reset(SkrX64Tlb *tlb) {
    if (!tlb) return;
    for (unsigned access = 0; access < 3; ++access)
        for (unsigned word = 0; word < sizeof tlb->filled[0] / 8; ++word) {
            for (uint64_t bits = tlb->filled[access][word]; bits; bits &= bits - 1) {
                const size_t slot = word * 64u + (size_t)__builtin_ctzll(bits);
                tlb->entry[access][slot].tag = 0;
#if SKR_X64_INLINE_MEMORY
                if (access == SKR_X64_MMU_READ)
                    tlb->host_read[0][slot].tag = tlb->host_read[1][slot].tag = 0;
                if (access == SKR_X64_MMU_WRITE)
                    tlb->host_write[0][slot].tag = tlb->host_write[1][slot].tag = 0;
#endif
            }
            tlb->filled[access][word] = 0;
        }
    if (tlb->marked_count > SKR_X64_TLB_MARKED)
        memset(tlb->tables, 0, sizeof tlb->tables);
    else
        for (unsigned i = 0; i < tlb->marked_count; ++i) tlb->tables[tlb->marked[i]] = 0;
    tlb->marked_count = tlb->dirty = tlb->full = tlb->written_count = 0;
}
static void tlb_drop_slot(SkrX64Tlb *tlb, unsigned access, size_t slot) {
    tlb->entry[access][slot].tag = 0;
#if SKR_X64_INLINE_MEMORY
    /* A host entry only exists beside the C entry in the same slot. */
    if (access == SKR_X64_MMU_READ)
        tlb->host_read[0][slot].tag = tlb->host_read[1][slot].tag = 0;
    if (access == SKR_X64_MMU_WRITE)
        tlb->host_write[0][slot].tag = tlb->host_write[1][slot].tag = 0;
#endif
}
/* INVLPG: every slice of the 2 MiB region, and every slice of a large page in
 * the 1 GiB region, which covers whichever page size maps the address. */
static void tlb_invalidate_page(SkrX64Tlb *tlb, uint64_t linear) {
    for (unsigned access = 0; tlb && access < 3; ++access)
        for (size_t slot = 0; slot < SKR_X64_TLB_ENTRIES; ++slot) {
            const uint64_t tag = tlb->entry[access][slot].tag;
            const unsigned shift = tlb->source[access][slot].large ? 30 : 21;
            if (tag && tag >> shift == linear >> shift) tlb_drop_slot(tlb, access, slot);
        }
}
static int tlb_built_from(const SkrX64Tlb *tlb, unsigned access, size_t slot,
                          uint64_t begin, uint64_t end) {
    const uint64_t linear = tlb->entry[access][slot].tag;
    for (unsigned level = 0; level < tlb->source[access][slot].levels; ++level) {
        const uint64_t at = (tlb->source[access][slot].table[level] << 12) +
                            ((linear >> (39 - 9 * level)) & 0x1ff) * 8;
        if (at < end && at + 8 > begin) return 1;
    }
    return 0;
}
static void tlb_written(SkrX64Tlb *tlb, uint64_t begin, uint64_t end) {
    tlb->dirty = 1;
    if (tlb->written_count == SKR_X64_TLB_WRITTEN) {
        tlb->full = 1;
        return;
    }
    tlb->written[tlb->written_count].begin = begin;
    tlb->written[tlb->written_count++].end = end;
}
/* Instruction boundary: apply what the last instruction's stores invalidated. */
static void tlb_settle(SkrX64Tlb *tlb) {
    if (tlb->full) {
        tlb_flush(tlb);
        return;
    }
    for (unsigned access = 0; access < 3; ++access)
        for (size_t slot = 0; slot < SKR_X64_TLB_ENTRIES; ++slot) {
            if (!tlb->entry[access][slot].tag) continue;
            for (unsigned i = 0; i < tlb->written_count; ++i)
                if (tlb_built_from(tlb, access, slot, tlb->written[i].begin,
                                   tlb->written[i].end)) {
                    tlb_drop_slot(tlb, access, slot);
                    break;
                }
        }
    tlb->dirty = tlb->written_count = 0;
}
static void tlb_dirty(SkrX64Tlb *tlb) {
    if (tlb) {
        tlb->dirty = tlb->full = 1;
        tlb_drop_host(tlb);
    }
}
static int tlb_is_table(const SkrX64Tlb *tlb, uint64_t page) {
    return (tlb->tables[(page >> 6) & (SKR_X64_TLB_TABLE_WORDS - 1u)] >> (page & 63)) & 1;
}
static void tlb_fill(SkrX64Tlb *tlb, const SkrMachine *machine, const SkrX64MmuResult *walk,
                     SkrX64MmuAccess access,
                     size_t slot, uint64_t tag) {
    for (unsigned i = 0; i < walk->table_levels; ++i) {
        const uint64_t page = walk->table_pages[i];
        if (tlb_is_table(tlb, page)) continue;
        const uint16_t word = (uint16_t)((page >> 6) & (SKR_X64_TLB_TABLE_WORDS - 1u));
        if (!tlb->tables[word] && tlb->marked_count <= SKR_X64_TLB_MARKED) {
            if (tlb->marked_count < SKR_X64_TLB_MARKED) tlb->marked[tlb->marked_count] = word;
            ++tlb->marked_count;
        }
        tlb->tables[word] |= UINT64_C(1) << (page & 63);
        /* Write entries made before the page was known to be a table. */
        for (unsigned at = 0; at < sizeof tlb->filled[0] / 8; ++at)
            for (uint64_t bits = tlb->filled[SKR_X64_MMU_WRITE][at]; bits; bits &= bits - 1) {
                const size_t other = at * 64u + (size_t)__builtin_ctzll(bits);
                if (tlb->entry[SKR_X64_MMU_WRITE][other].tag &&
                    tlb_is_table(tlb, tlb->entry[SKR_X64_MMU_WRITE][other].physical >> 12))
                    tlb_drop_slot(tlb, SKR_X64_MMU_WRITE, other);
            }
    }
    if (access == SKR_X64_MMU_WRITE && tlb_is_table(tlb, walk->physical_address >> 12)) return;
    tlb->entry[access][slot].physical = walk->physical_address & ~UINT64_C(0xfff);
    tlb->entry[access][slot].tag = tag;
    tlb->filled[access][slot / 64] |= UINT64_C(1) << (slot % 64);
    for (unsigned i = 0; i < walk->table_levels; ++i)
        tlb->source[access][slot].table[i] = walk->table_pages[i];
    tlb->source[access][slot].levels = (uint8_t)walk->table_levels;
    tlb->source[access][slot].large = walk->page_size > 4096;
    if (access == SKR_X64_MMU_EXECUTE) {
        const uint8_t *host = NULL;
        tlb->exec_page[slot] =
            skr_machine_ram_span(machine, walk->physical_address & ~UINT64_C(0xfff), 4096,
                                 SKR_MACHINE_EXECUTE, &host) == SKR_MACHINE_OK ? host : NULL;
    }
#if SKR_X64_INLINE_MEMORY
    if (access == SKR_X64_MMU_READ || access == SKR_X64_MMU_WRITE) {
        const int writing = access == SKR_X64_MMU_WRITE;
        const uint8_t *page = NULL;
        const unsigned user = (unsigned)(tag >> 1) & 1u;
        const uint64_t host_tag =
            skr_machine_ram_span(machine, walk->physical_address & ~UINT64_C(0xfff), 4096,
                                 writing ? SKR_MACHINE_WRITE : SKR_MACHINE_READ,
                                 &page) == SKR_MACHINE_OK ? USIR_TLB_TAG(tag) : 0;
        const uint64_t addend = (uint64_t)(uintptr_t)page - (tag & ~UINT64_C(0xfff));
        /* The C entry just replaced may have belonged to the other CPL. */
        if (writing) {
            tlb->host_write[!user][slot].tag = 0;
            tlb->host_write[user][slot].addend = addend;
            tlb->host_write[user][slot].tag = host_tag;
        } else {
            tlb->host_read[!user][slot].tag = 0;
            tlb->host_read[user][slot].addend = addend;
            tlb->host_read[user][slot].tag = host_tag;
        }
    }
#endif
}
/* One static instance: the borrowed (production) build has no allocator, and
 * 76 KiB does not belong on its stack. A concurrent or re-entrant run simply
 * gets no TLB and walks. */
static SKR_X64_VCPU_LOCAL SkrX64Tlb tlb_storage;
static SKR_X64_VCPU_LOCAL unsigned char tlb_busy;
/* What the entries were walked under, when the host says when that changes. */
static struct {
    const uint64_t *generation;
    uint64_t value;
    const SkrMachine *machine;
    SkrX64MmuConfig paging;
    unsigned long session;
} tlb_under;
/* Inline exclusives: freestanding images link no libgcc atomic helpers. */
#if defined(__aarch64__)
__attribute__((noinline, target("no-outline-atomics")))
#endif
/* `kept`: the translations, and so what was linked under them, still hold. */
static SkrX64Tlb *tlb_acquire(const SkrMachine *machine, const SkrX64MmuConfig *paging,
                              const uint64_t *generation, int *kept) {
    *kept = 0;
    if (__atomic_exchange_n(&tlb_busy, 1, __ATOMIC_ACQUIRE)) return NULL;
    *kept = generation && generation == tlb_under.generation && *generation == tlb_under.value &&
            machine == tlb_under.machine && tlb_under.session == sessions_begun &&
            !memcmp(paging, &tlb_under.paging, sizeof *paging) &&
            !tlb_storage.dirty && !tlb_storage.full && !tlb_storage.written_count;
    if (!*kept) tlb_reset(&tlb_storage);
    tlb_under.generation = generation;
    if (generation) {
        tlb_under.value = *generation;
        tlb_under.machine = machine;
        memcpy(&tlb_under.paging, paging, sizeof *paging);
        tlb_under.session = sessions_begun;
    }
    return &tlb_storage;
}
static void tlb_release(SkrX64Tlb **tlb) {
    if (*tlb) __atomic_store_n(&tlb_busy, 0, __ATOMIC_RELEASE);
}
#define SKR_X64_TLB_DIRTY(space) tlb_dirty((space)->tlb)
#else
#define SKR_X64_TLB_DIRTY(space) ((void)0)
#endif

typedef struct AddressSpace {
    const SkrMachine *machine;
    const SkrX64MmuConfig *paging;
    unsigned cpl;
    int allow_mmio;
    const SkrX64SystemConfig *system;
    SkrX64SystemState *state;
    SkrX64MmuConfig *active_paging;
    const SkrX64MmuConfig *paging_capabilities;
#if SKR_X64_TLB_ENTRIES
    SkrX64Tlb *tlb;
#endif
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheSession *fixed_session;
#endif
} AddressSpace;

typedef struct SystemCpu {
    SkrX64InterruptConfig idt;
    SkrX64SyscallMsrs syscall;
    SkrX64DebugState debug;
    SkrX64X87Environment x87;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    struct SkrX64DiagnosticFx fx;
    size_t last_fp_fault_retirement;
#endif
    SkrX64SegmentBases segment_bases;
    uint16_t data_selectors[SKR_X64_SEG_GS + 1];
    unsigned supervisor_data_segments;
    uint64_t cr2;
    uint64_t page_fault_return_rsp;
    size_t last_page_fault_retirement;
    size_t last_divide_error_retirement;
    size_t last_general_protection_retirement;
    unsigned page_fault_active;
    unsigned interrupt_enabled;
    unsigned shadow;
    unsigned halted;
    unsigned resume_flag;
    unsigned id_flag;
    uint64_t tsc_base;
    unsigned clock_polls_remaining;
} SystemCpu;

#ifdef SKR_X64_XMM_FLOAT_BLOCKS
#ifndef __aarch64__
#error "SKR_X64_XMM_FLOAT_BLOCKS runs SSE arithmetic on the AArch64 FPU"
#endif
/* The exception flags of the SSE operations that blocks run natively stay in
 * FPSR until something can look at MXCSR: the interpreter or the caller.
 * Underflow is left out, because an operation that would raise it on x86 is
 * never completed natively. */
static inline void float_flags_clear(void) {
    __asm__ volatile("msr fpsr, %0" : : "r"(UINT64_C(0)));
}

static inline void float_flags_sync(SystemCpu *cpu) {
    uint64_t fpsr;
    __asm__ volatile("mrs %0, fpsr" : "=r"(fpsr));
    if (!(fpsr & 0x1fu)) return;
    /* IOC to IE, DZC to ZE, OFC to OE, IXC to PE. */
    cpu->fx.mxcsr |= (uint32_t)((fpsr & 1u) | (fpsr & 6u) << 1 | (fpsr & 0x10u) << 1);
    float_flags_clear();
}
#else
#define float_flags_clear() ((void)0)
#define float_flags_sync(cpu) ((void)(cpu))
#endif

typedef struct AccessFault {
    uint64_t linear;
    SkrMachineStatus backing;
    SkrX64MmuStatus paging;
    SkrX64MmuResult walk;
} AccessFault;

typedef struct RamPart {
    const uint8_t *source;
    uint8_t *destination;
    size_t offset;
    size_t size;
} RamPart;

typedef struct DataStage {
    /* Larger x87/FX images use separate buffers and the checked RAM parts. */
    uint8_t bytes[X64_STAGED_VALUE_BYTES];
    RamPart parts[2];
    size_t part_count;
    uint64_t mmio_address;
    int is_mmio;
    SkrX64MmuAdUpdates updates;
} DataStage;

_Static_assert(X64_STAGED_VALUE_BYTES >= X64_DESCRIPTOR_OPERAND_BYTES,
               "staged values must hold a descriptor operand");
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
_Static_assert(sizeof ((DataStage *)0)->bytes >= sizeof ((SkrX64SystemState *)0)->fx.xmm[0],
               "staged values must hold a complete XMM operand");
#endif

typedef enum DataAccess {
    DATA_READ,
    DATA_WRITE,
    DATA_READ_MODIFY_WRITE
} DataAccess;

static int canonical_span(uint64_t address, size_t size) {
    if (!size || size - 1 > UINT64_MAX - address) return 0;
    uint64_t last = address + (size - 1);
    return last <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

static uint64_t load_qword(const uint8_t *bytes) {
    uint64_t value = 0;
    for (unsigned byte = 0; byte < sizeof value; ++byte)
        value |= (uint64_t)bytes[byte] << (8 * byte);
    return value;
}

static size_t physical_span(const AddressSpace *space, uint64_t linear, size_t size,
                             SkrX64MmuAccess access, uint64_t *physical,
                             AccessFault *fault, SkrX64MmuAdUpdates *updates) {
    fault->linear = linear;
    *physical = linear;
    if (!space->paging) return size;
#if SKR_X64_TLB_ENTRIES
    uint64_t tag = 0;
    size_t slot = 0;
    const size_t staged = updates ? updates->count : 0;
    if (space->tlb && !space->tlb->dirty) {
        tag = (linear & ~UINT64_C(0xfff)) | (space->cpl == 3 ? 2u : 0u) | 1u;
        slot = (size_t)(linear >> 12) & (SKR_X64_TLB_ENTRIES - 1u);
        if (space->tlb->entry[access][slot].tag == tag) {
            *physical = space->tlb->entry[access][slot].physical | (linear & 0xfff);
            SKR_PROF(++skr_prof.tlb_hit);
            fault->paging = SKR_X64_MMU_OK;
            const size_t left = 4096 - (size_t)(linear & 0xfff);
            return left < size ? left : size;
        }
    }
#endif
    if (updates)
        fault->paging = skr_x64_mmu_stage_ad(space->machine, space->paging,
                                           linear, access, space->cpl,
                                           &fault->walk, updates);
    else
        fault->paging = skr_x64_mmu_probe(space->machine, space->paging, linear,
                                          access, space->cpl, &fault->walk);
    if (fault->paging != SKR_X64_MMU_OK) {
        fault->backing = fault->walk.machine_status;
        return 0;
    }
    *physical = fault->walk.physical_address;
#if SKR_X64_TLB_ENTRIES
    SKR_PROF(++skr_prof.tlb_miss);
    if (space->tlb) {
        if (!space->tlb->dirty && updates && updates->count == staged)
            tlb_fill(space->tlb, space->machine, &fault->walk, access, slot, tag);
    }
#endif
    uint64_t remaining = fault->walk.page_size -
                         (linear & (fault->walk.page_size - 1));
#if SKR_X64_TLB_ENTRIES
    if (space->tlb && access == SKR_X64_MMU_WRITE) {
        /* A large guest page may cover several marked pages. */
        const uint64_t begin = *physical,
                       end = begin + (remaining < size ? remaining : (uint64_t)size);
        for (uint64_t page = begin >> 12; page <= (end - 1) >> 12; ++page)
            if (tlb_is_table(space->tlb, page)) {
                tlb_written(space->tlb, begin, end);
                break;
            }
    }
#endif
    return remaining < size ? (size_t)remaining : size;
}

/* Guest memory order between vCPU threads: x86 keeps loads in order and stores
 * after what came before them; this host does not. */
#ifdef SKR_X64_VCPU_THREADS
#define GUEST_LOADED() __atomic_thread_fence(__ATOMIC_ACQUIRE)
#define GUEST_STORING() __atomic_thread_fence(__ATOMIC_RELEASE)
#else
#define GUEST_LOADED() ((void)0)
#define GUEST_STORING() ((void)0)
#endif

#if SKR_X64_INLINE_MEMORY
/* miss_handler for translated blocks: fill the TLB the way the one-instruction
 * path would and hand back the host address. Anything it cannot finish as plain
 * RAM (fault, MMIO, page crossing, page-table target) returns zero, and the block
 * leaves before the instruction so that path does it. */
static uint64_t inline_page(const AddressSpace *space, uint64_t linear, size_t bytes,
                            int writing) {
    if (!space->tlb || space->tlb->dirty || !space->paging || !space->machine ||
        (linear & 0xfff) + bytes > 0x1000u || !canonical_span(linear, bytes))
        return 0;
    const SkrX64MmuAccess access = writing ? SKR_X64_MMU_WRITE : SKR_X64_MMU_READ;
    uint64_t physical = 0;
    const uint8_t *page = NULL;
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        AccessFault fault = {0};
        SkrX64MmuAdUpdates updates = {0};
        if (!physical_span(space, linear, bytes, access, &physical, &fault, &updates)) return 0;
        if (space->tlb->dirty) return 0;
        /* Only plain RAM continues: A/D must stay as they were for a target the
         * one-instruction path may still refuse. */
        if (skr_machine_ram_span(space->machine, physical & ~UINT64_C(0xfff), 4096,
                                 writing ? SKR_MACHINE_WRITE : SKR_MACHINE_READ,
                                 &page) != SKR_MACHINE_OK)
            return 0;
        if (!updates.count) break;
        /* A load can still fault after reading (RET to a non-canonical address),
         * and that leaves A clear: the one-instruction path commits it. A store
         * sets A/D as the access itself would; the second walk then fills. */
        if (attempt || !writing) return 0;
        skr_x64_mmu_apply_ad(&updates);
    }
    return (uint64_t)(uintptr_t)page + (linear & 0xfff);
}

#ifdef SKR_X64_STRING_EXITS
/* The most one instruction moves here. Longer ones go to the interpreter, which
 * moves a page at a time and stops between them for what is waiting. */
#define STRING_EXIT_BYTES 4096u

/* REP STOS and REP MOVS left at the end of a block (usir.h). Pages are reached
 * as a translated access reaches them on a miss. Returns 1 with the instruction
 * finished, or 0 with the registers at a restart point, and then the block leaves
 * in front of it for the interpreter. */
static uint64_t string_exit(const AddressSpace *space, UsirMachine *machine, unsigned info) {
    const size_t width = info & 15u;
    const int copy = (info & USIR_DISPATCH_STRING_COPY) != 0;
    const uint64_t direction = UINT64_C(1) << USIR_FLAG_DIRECTION;
    uint64_t *registers = machine->registers;
    uint64_t count = registers[1];
    if (!space->system || (machine->flags & direction) ||
        !(machine->defined_flags & direction) || count > STRING_EXIT_BYTES / width)
        return 0;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    if (space->system->progress_observer) return 0;
#endif
    while (count) {
        const uint64_t to = registers[7], from = registers[6];
        size_t n = (size_t)(4096 - (to & 4095)) / width;
        if (copy && (size_t)(4096 - (from & 4095)) / width < n)
            n = (size_t)(4096 - (from & 4095)) / width;
        if (n > count) n = (size_t)count;
        if (!n) return 0; /* an element across two pages */
        const size_t bytes = n * width;
        const uint8_t *source = NULL;
        if (copy) {
            source = (const uint8_t *)(uintptr_t)inline_page(space, from, bytes, 0);
            if (!source) return 0;
        }
        uint8_t *target = (uint8_t *)(uintptr_t)inline_page(space, to, bytes, 1);
        if (!target) return 0;
        GUEST_STORING();
        if (!copy && width == 1) {
            memset(target, (int)(registers[0] & 255u), bytes);
        } else if (!copy && width == 8) {
            for (size_t at = 0; at < bytes; at += 8) memcpy(target + at, &registers[0], 8);
        } else if (!copy) {
            for (size_t at = 0; at < bytes; at += 4) memcpy(target + at, &registers[0], 4);
        } else if ((uintptr_t)target - (uintptr_t)source - 1u < bytes - 1u) {
            /* The copy reads what it has just written: element by element. */
            for (size_t at = 0; at < bytes; at += width) {
                uint64_t element = 0;
                memcpy(&element, source + at, width);
                memcpy(target + at, &element, width);
            }
        } else {
            memmove(target, source, bytes);
        }
        GUEST_LOADED();
        if (copy) registers[6] = from + bytes;
        registers[7] = to + bytes;
        registers[1] = count -= n;
    }
    return 1;
}
#endif

static uint64_t inline_tlb_miss(void *context, uint64_t linear, unsigned info) {
#ifdef SKR_X64_STRING_EXITS
    if (info & USIR_MISS_STRING)
        return string_exit(context, (UsirMachine *)(uintptr_t)linear, info);
#endif
    return inline_page(context, linear, info & 0xffu, info > 0xffu);
}
#endif

#ifdef SKR_X64_NATIVE_FIXED_CACHE
/* Executable bytes of a page the TLB already holds, without a walk or a region
 * search. NULL sends the caller to fetch_paged(), which reports faults. A hit
 * needs no accessed bit: an entry is only filled when none was outstanding. */
static const uint8_t *fetch_resident(const AddressSpace *space, uint64_t linear, size_t size) {
#if SKR_X64_TLB_ENTRIES
    const SkrX64Tlb *tlb = space->tlb;
    const size_t at = (size_t)(linear & 0xfff);
    if (!tlb || tlb->dirty || size > 4096 - at) return NULL;
    const uint64_t tag = (linear & ~UINT64_C(0xfff)) | (space->cpl == 3 ? 2u : 0u) | 1u;
    const size_t slot = (size_t)(linear >> 12) & (SKR_X64_TLB_ENTRIES - 1u);
    if (tlb->entry[SKR_X64_MMU_EXECUTE][slot].tag != tag || !tlb->exec_page[slot])
        return NULL;
    SKR_PROF(++skr_prof.tlb_hit);
    return tlb->exec_page[slot] + at;
#else
    (void)space;
    (void)linear;
    (void)size;
    return NULL;
#endif
}
#endif

static size_t fetch_paged(const AddressSpace *space, uint64_t start, size_t size,
                           uint8_t *code, AccessFault *fault) {
    size_t copied = 0;
    while (copied < size) {
        uint64_t physical;
        size_t span = physical_span(space, start + copied, size - copied,
                                     SKR_X64_MMU_EXECUTE, &physical, fault, NULL);
        if (!span) break;
        const uint8_t *source;
        SkrMachineStatus status = skr_machine_ram_span(
            space->machine, physical, span, SKR_MACHINE_EXECUTE, &source);
        if (status == SKR_MACHINE_OK) {
            memcpy(code + copied, source, span);
            copied += span;
            continue;
        }
        /* Preserve executable bytes before a physical mapping boundary. */
        for (size_t byte = 0; byte < span; ++byte) {
            status = skr_machine_ram_span(space->machine, physical + byte, 1,
                                          SKR_MACHINE_EXECUTE, &source);
            if (status != SKR_MACHINE_OK) {
                fault->linear = start + copied;
                fault->backing = status;
                return copied;
            }
            code[copied++] = *source;
        }
    }
    return copied;
}

static int stage_fetch_ad(const AddressSpace *space, uint64_t start, size_t size,
                          AccessFault *fault, SkrX64MmuAdUpdates *updates) {
    for (size_t offset = 0; offset < size;) {
        uint64_t physical;
        size_t span = physical_span(space, start + offset, size - offset,
                                     SKR_X64_MMU_EXECUTE, &physical, fault, updates);
        if (!span) return 0;
        offset += span;
    }
    return 1;
}

#ifdef SKR_X64_NATIVE_FIXED_CACHE
/* Walk once for a page the execute table does not hold. Nothing is committed: a
 * walk that would have to set an accessed bit fills nothing and returns NULL,
 * and the general path does it. */
static __attribute__((noinline, unused)) const uint8_t *refill_resident(
    const AddressSpace *space, uint64_t linear, size_t size) {
#if SKR_X64_TLB_ENTRIES
    if (space->tlb && !space->tlb->dirty && size <= 4096 - (size_t)(linear & 0xfff)) {
        AccessFault fault = {0};
        SkrX64MmuAdUpdates updates = {0};
        if (stage_fetch_ad(space, linear, size, &fault, &updates) && !updates.count)
            return fetch_resident(space, linear, size);
    }
#endif
    (void)space;
    (void)linear;
    (void)size;
    return NULL;
}

/* Whether the executable bytes at `pc` are `expected`, looked at in place. A
 * block may run into the next page; each page is looked up on its own. */
/* memcmp(a, b, size) == 0, without the call: blocks are a few words long. */
static inline __attribute__((unused)) int same_guest_bytes(const uint8_t *a,
                                                           const uint8_t *b, size_t size) {
    uint64_t x, y, difference = 0;
    if (size < 8) return !memcmp(a, b, size);
    for (size_t at = 0; at + 8 < size; at += 8) {
        memcpy(&x, a + at, 8);
        memcpy(&y, b + at, 8);
        difference |= x ^ y;
    }
    memcpy(&x, a + size - 8, 8);
    memcpy(&y, b + size - 8, 8);
    return !(difference | (x ^ y));
}

static inline __attribute__((unused)) int resident_matches(
    const AddressSpace *space, uint64_t pc, const uint8_t *expected, size_t size) {
    const size_t room = 4096 - (size_t)(pc & 0xfff);
    const size_t first = size < room ? size : room;
    const uint8_t *bytes = fetch_resident(space, pc, first);
    if (!bytes) bytes = refill_resident(space, pc, first);
    if (!bytes || !same_guest_bytes(expected, bytes, first)) return 0;
    if (size == first) return 1;
    bytes = fetch_resident(space, pc + first, size - first);
    if (!bytes) bytes = refill_resident(space, pc + first, size - first);
    return bytes && !memcmp(expected + first, bytes, size - first);
}
#endif

static int stage_data(const AddressSpace *space, uint64_t linear, size_t size,
                       DataAccess access, DataStage *stage, AccessFault *fault) {
    fault->linear = linear;
    if (!canonical_span(linear, size)) {
        fault->backing = SKR_MACHINE_RANGE;
        return 0;
    }
    if (!space->machine) {
        fault->backing = SKR_MACHINE_UNMAPPED;
        return 0;
    }
    for (size_t offset = 0; offset < size;) {
        uint64_t physical;
        size_t span = physical_span(space, linear + offset, size - offset,
                                     access == DATA_READ ? SKR_X64_MMU_READ : SKR_X64_MMU_WRITE,
                                     &physical, fault, &stage->updates);
        if (!span) return 0;
        RamPart part = {.offset = offset, .size = span};
        if (access != DATA_READ) {
            fault->backing = skr_machine_ram_write_span(space->machine, physical,
                                                         span, &part.destination);
            if (fault->backing != SKR_MACHINE_OK && access == DATA_READ_MODIFY_WRITE)
                return 0;
        }
        if (access != DATA_WRITE) {
            fault->backing = skr_machine_ram_span(space->machine, physical, span,
                                                   SKR_MACHINE_READ, &part.source);
        }
        if (fault->backing == SKR_MACHINE_NOT_RAM && access != DATA_READ_MODIFY_WRITE &&
            space->allow_mmio && span == size) {
            stage->is_mmio = 1;
            stage->mmio_address = physical;
            return 1;
        }
        if (fault->backing != SKR_MACHINE_OK) return 0;
        if (stage->part_count == sizeof stage->parts / sizeof stage->parts[0]) {
            fault->backing = SKR_MACHINE_RANGE;
            return 0;
        }
        stage->parts[stage->part_count++] = part;
        offset += span;
    }
    return 1;
}


static void copy_staged_data(DataStage *stage, int overlay_ad) {
    for (size_t part = 0; part < stage->part_count; ++part) {
        const RamPart *read = &stage->parts[part];
        uint8_t *copy = stage->bytes + read->offset;
        memcpy(copy, read->source, read->size);
        if (overlay_ad) skr_x64_mmu_overlay_ad(&stage->updates, read->source, copy, read->size);
    }
    GUEST_LOADED();
}

static void read_staged_data(DataStage *stage) {
    skr_x64_mmu_apply_ad(&stage->updates);
    copy_staged_data(stage, 0);
}

static void write_staged_data(const DataStage *stage) {
    skr_x64_mmu_apply_ad(&stage->updates);
    GUEST_STORING();
    for (size_t part = 0; part < stage->part_count; ++part) {
        const RamPart *write = &stage->parts[part];
        memcpy(write->destination, stage->bytes + write->offset, write->size);
    }
}

#ifdef SKR_X64_VCPU_THREADS
/* Commit a LOCK or XCHG destination only if it still holds what the
 * instruction read. Zero leaves memory alone and the instruction runs again.
 * An operand that crosses an aligned qword (a split lock) excludes only other
 * split locks. Guest RAM is page aligned. */
static int commit_atomic_data(const DataStage *stage, const uint8_t *prior, unsigned width) {
    static int split_lock; /* shared by every vCPU */
    typedef uint16_t __attribute__((may_alias)) Word16;
    typedef uint32_t __attribute__((may_alias)) Word32;
    typedef uint64_t __attribute__((may_alias)) Word64;
    skr_x64_mmu_apply_ad(&stage->updates);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint8_t *to = stage->parts[0].destination;
    const uintptr_t at = (uintptr_t)to;
    uint64_t old = 0, fresh = 0;
    memcpy(&old, prior, width);
    memcpy(&fresh, stage->bytes, width);
    int done = 0;
#define SKR_CAS(type) do { type expected = (type)old; \
        done = __atomic_compare_exchange_n((type *)at, &expected, (type)fresh, 0, \
                                           __ATOMIC_SEQ_CST, __ATOMIC_RELAXED); } while (0)
    if (stage->part_count == 1 && !(at & (width - 1u))) {
        if (width == 1) SKR_CAS(uint8_t);
        else if (width == 2) SKR_CAS(Word16);
        else if (width == 4) SKR_CAS(Word32);
        else SKR_CAS(Word64);
    } else if (stage->part_count == 1 && (at & 7u) + width <= 8u) {
        Word64 *word = (Word64 *)(at & ~(uintptr_t)7);
        const unsigned shift = (unsigned)(at & 7u) * 8u;
        const uint64_t mask = ((UINT64_C(1) << width * 8u) - 1u) << shift;
        uint64_t seen = __atomic_load_n(word, __ATOMIC_RELAXED);
        while (!done && (seen & mask) == old << shift)
            done = __atomic_compare_exchange_n(word, &seen, (seen & ~mask) | fresh << shift, 0,
                                               __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    } else {
        while (__atomic_exchange_n(&split_lock, 1, __ATOMIC_ACQUIRE)) {}
        done = 1;
        for (size_t part = 0; part < stage->part_count; ++part) {
            const RamPart *write = &stage->parts[part];
            done &= !memcmp(write->destination, prior + write->offset, write->size);
        }
        for (size_t part = 0; done && part < stage->part_count; ++part) {
            const RamPart *write = &stage->parts[part];
            memcpy(write->destination, stage->bytes + write->offset, write->size);
        }
        __atomic_store_n(&split_lock, 0, __ATOMIC_RELEASE);
    }
#undef SKR_CAS
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return done;
}
#endif

static SkrX64RunStatus report_access_fault(SkrX64RunResult *result,
                                             const AccessFault *fault,
                                             uint8_t width,
                                             SkrX64RunStatus fallback) {
    result->memory_address = fault->linear;
    result->memory_status = fault->backing;
    result->memory_width = width;
    result->mmu_status = fault->paging;
    result->mmu = fault->walk;
    result->ir_status = USIR_STATUS_MEMORY_FAULT;
    if (fault->paging == SKR_X64_MMU_PAGE_FAULT) return SKR_X64_RUN_PAGE_FAULT;
    if (fault->paging == SKR_X64_MMU_INVALID_CONFIG) return SKR_X64_RUN_INVALID_ARGUMENT;
    return fallback;
}

static SkrMachineStatus execute_mmio(const SkrMachine *machine,
                                      const SkrX64MemoryAccess *access,
                                      uint64_t address, UsirMachine *next) {
    if (access->is_store) {
        uint64_t value = access->is_immediate_store
            ? access->store_value : next->registers[access->data_register] >> access->register_shift;
        return skr_machine_write_le(machine, address, access->width, value);
    }
    uint64_t *reg = &next->registers[access->data_register];
    uint64_t value;
    SkrMachineStatus status = skr_machine_read_le(machine, address, access->width, &value);
    if (status != SKR_MACHINE_OK) return status;
    const unsigned destination_width = access->load_register_width
        ? access->load_register_width : access->width;
    if (access->load_sign_extend) {
        const uint64_t sign = UINT64_C(1) << (access->width * 8 - 1);
        value = (value ^ sign) - sign;
        if (destination_width < 8) value &= UINT64_MAX >> (64 - destination_width * 8);
    }
    if (destination_width < 4) {
        const uint64_t mask = (UINT64_C(1) << (destination_width * 8)) - 1;
        *reg = (*reg & ~(mask << access->register_shift)) | (value << access->register_shift);
    } else {
        *reg = value;
    }
    return SKR_MACHINE_OK;
}

static const uint8_t rflags_bits[USIR_FLAG_COUNT] = {
    [USIR_FLAG_CARRY] = 0, [USIR_FLAG_PARITY] = 2,
    [USIR_FLAG_AUXILIARY] = 4, [USIR_FLAG_ZERO] = 6,
    [USIR_FLAG_SIGN] = 7, [USIR_FLAG_OVERFLOW] = 11,
    [USIR_FLAG_DIRECTION] = 10
};

static uint64_t usir_flags_from_rflags(uint64_t rflags) {
    uint64_t flags = 0;
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
        flags |= ((rflags >> rflags_bits[flag]) & 1u) << flag;
    return flags;
}

static void import_rflags(UsirMachine *machine, uint64_t rflags, uint64_t defined) {
    machine->flags = usir_flags_from_rflags(rflags);
    machine->defined_flags = defined;
}

static uint64_t export_rflags(const UsirMachine *machine, const SystemCpu *cpu) {
    uint64_t rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    if (cpu->interrupt_enabled) rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
    if (cpu->resume_flag) rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
    if (cpu->id_flag) rflags |= SKR_X64_SYSTEM_RFLAGS_ID;
    /* Undefined USIR values get a deterministic zero in a concrete frame. */
    uint64_t defined = machine->flags & machine->defined_flags;
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
        rflags |= ((defined >> flag) & 1u) << rflags_bits[flag];
    return rflags;
}

static SkrX64InterruptState interrupt_state(const SkrX64RunResult *result,
                                             const SystemCpu *cpu) {
    return (SkrX64InterruptState){
        .rip = result->guest_pc, .rsp = result->machine.registers[4],
        .rflags = export_rflags(&result->machine, cpu), .cs = cpu->idt.cs, .ss = cpu->idt.ss
    };
}

static void publish_interrupt_state(const SkrX64InterruptState *arch,
                                    SkrX64RunResult *result, SystemCpu *cpu) {
    cpu->interrupt_enabled = (arch->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) != 0;
    cpu->resume_flag = (arch->rflags & SKR_X64_INTERRUPT_RFLAGS_RF) != 0;
    cpu->id_flag = (arch->rflags & SKR_X64_SYSTEM_RFLAGS_ID) != 0;
    cpu->idt.cs = arch->cs;
    cpu->idt.ss = arch->ss;
    cpu->shadow = 0;
    result->machine.registers[4] = arch->rsp;
    result->machine.next_pc = arch->rip;
    result->machine.exited = 1;
    result->machine.exception = 0;
    result->guest_pc = arch->rip;
}

static void invalidate_all_blocks(SkrBlockCache *cache, SkrX64RunResult *result) {
    ++result->cache_flushes;
    result->invalidated_blocks += skr_block_cache_entry_count(cache);
    skr_block_cache_clear(cache);
}

#if !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_NATIVE_BORROWED)
static void release_native_block(void *resource, void *context) {
    SkrNativeCodeStatus *failure = context;
    const SkrNativeCodeStatus status = skr_native_code_release(resource, NULL);
    if (*failure == SKR_NATIVE_CODE_OK) *failure = status;
}

static SkrNativeCodeStatus execute_cacheable_native(
    SkrBlockCache *cache, const SkrBlockCacheKey *key, const SkrX64LiftResult *lift,
    const uint8_t *code, size_t code_size, UsirMachine *next, SkrNativeCodeResult *execution,
    SkrNativeCodeStatus *cleanup_failure) {
    SkrNativeCode *prepared = NULL;
    SkrNativeCodeStatus status = skr_native_code_prepare_machine(code, code_size,
                                                                 &prepared, execution);
    if (status != SKR_NATIVE_CODE_OK) return status;

    const SkrBlockCacheResource resource = {
        .value = prepared,
        .bytes = execution->allocation_size,
        .release = release_native_block,
        .context = cleanup_failure
    };
    status = skr_native_code_execute_prepared_machine(prepared, next, execution);
    if (status == SKR_NATIVE_CODE_OK && execution->machine_status == USIR_STATUS_OK &&
        next->exited && !next->exception &&
        skr_block_cache_put_resource(cache, key, (const uint8_t *)lift,
                                     sizeof *lift, &resource) == SKR_BLOCK_CACHE_OK)
        return status;

    const SkrNativeCodeStatus cleanup = skr_native_code_release(prepared, NULL);
    return cleanup == SKR_NATIVE_CODE_OK ? status : cleanup;
}
#endif

#if !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_NATIVE_BORROWED)
static void release_reference_block(void *resource, void *context) {
    (void)context;
    usir_free_prepared(resource);
}

static UsirStatus execute_cacheable_reference(
    SkrBlockCache *cache, const SkrBlockCacheKey *key, const SkrX64LiftResult *lift,
    UsirProgram *program, UsirMachine *next) {
    UsirPreparedProgram *prepared = NULL;
    size_t bytes = 0;
    if (usir_prepare_execution(program, &prepared, &bytes) != USIR_STATUS_OK)
        return usir_execute(program, next, NULL);

    const SkrBlockCacheResource resource = {
        .value = prepared,
        .bytes = bytes,
        .release = release_reference_block
    };
    const UsirStatus status = usir_execute_prepared(prepared, next, NULL);
    if (status != USIR_STATUS_OK || !next->exited || next->exception ||
        skr_block_cache_put_resource(cache, key, (const uint8_t *)lift,
                                     sizeof *lift, &resource) != SKR_BLOCK_CACHE_OK)
        usir_free_prepared(prepared);
    return status;
}
#endif

static void commit_interrupt(const SkrX64InterruptState *arch, SystemCpu *cpu,
                             SkrBlockCache *cache, SkrX64RunResult *result) {
    publish_interrupt_state(arch, result, cpu);
    cpu->halted = 0;
    /* A stack frame can alias executable physical RAM or its PTEs. */
    invalidate_all_blocks(cache, result);
}

static int read_system_tsc(const AddressSpace *space, SystemCpu *cpu,
                           const SkrX64RunResult *result, uint64_t *value) {
    const SkrX64TscClock *clock = space->system->tsc_clock;
    if (!clock) {
        *value = cpu->tsc_base + result->instructions;
        return 1;
    }
    uint64_t sampled;
    if (!clock->read(clock->context, &sampled)) return 0;
    cpu->tsc_base = sampled;
    cpu->clock_polls_remaining = 256;
    *value = sampled;
    return 1;
}

static SkrX64RunStatus poll_interrupt(const AddressSpace *space, SystemCpu *cpu,
                                      SkrBlockCache *cache, SkrX64RunResult *result) {
    const SkrX64SystemConfig *system = space->system;
    if (system->tsc_clock) {
        uint64_t sampled;
        if (!cpu->clock_polls_remaining &&
            !read_system_tsc(space, cpu, result, &sampled))
            return SKR_X64_RUN_CLOCK_FAULT;
        --cpu->clock_polls_remaining;
    }
    if (system->route_interrupts)
        system->route_interrupts(system->route_context, system->lapic);

    uint8_t vector;
    if (!cpu->interrupt_enabled || cpu->shadow)
        return SKR_X64_RUN_OK;
    if (system->interrupt_source) {
        if (!system->interrupt_source->peek(system->interrupt_source->context, &vector))
            return SKR_X64_RUN_OK;
    } else if (!skr_x64_lapic_peek(system->lapic, &vector)) {
        return SKR_X64_RUN_OK;
    }

    SkrX64InterruptState arch = interrupt_state(result, cpu);
    result->interrupt_vector = vector;
    SKR_X64_TLB_DIRTY(space);
    result->interrupt_status = system->interrupt_source
        ? skr_x64_interrupt_enter_source(space->machine, space->paging, &cpu->idt,
                                         system->interrupt_source, vector,
                                         &arch, &result->interrupt)
        : skr_x64_interrupt_enter_pending(space->machine, space->paging, &cpu->idt,
                                          system->lapic, vector,
                                          &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    commit_interrupt(&arch, cpu, cache, result);
    ++result->interrupt_entries;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus deliver_page_fault(const AddressSpace *space, SystemCpu *cpu,
                                          SkrBlockCache *cache, SkrX64RunResult *result) {
    cpu->cr2 = result->mmu.linear_address;
    /* An entered handler may fault later or schedule another kernel context.
     * Bound only repeated delivery without guest instruction progress; the
     * outstanding frame address is not an architectural #PF disable bit. */
    if (cpu->last_page_fault_retirement == result->instructions)
        return SKR_X64_RUN_PAGE_FAULT;

    SkrX64InterruptState arch = interrupt_state(result, cpu);
    result->interrupt_vector = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR;
    SKR_X64_TLB_DIRTY(space);
    result->interrupt_status = skr_x64_interrupt_enter_page_fault(
        space->machine, space->paging, &cpu->idt, result->mmu.page_fault_error,
        &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    cpu->page_fault_active = 1;
    cpu->page_fault_return_rsp = arch.rsp + sizeof(uint64_t);
    cpu->last_page_fault_retirement = result->instructions;
    commit_interrupt(&arch, cpu, cache, result);
    result->stop_opcode = 0;
    result->ir_status = USIR_STATUS_OK;
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus deliver_general_protection(
    const AddressSpace *space, SystemCpu *cpu, SkrBlockCache *cache,
    SkrX64RunResult *result) {
    result->interrupt_vector = 13u;
    if (cpu->last_general_protection_retirement == result->instructions)
        return SKR_X64_RUN_INTERRUPT_FAULT;
    SkrX64InterruptState arch = interrupt_state(result, cpu);
    SKR_X64_TLB_DIRTY(space);
    result->interrupt_status = skr_x64_interrupt_enter_general_protection(
        space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;
    cpu->last_general_protection_retirement = result->instructions;
    commit_interrupt(&arch, cpu, cache, result);
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static SkrX64RunStatus handle_user_port_io(const AddressSpace *space, SystemCpu *cpu,
                                          SkrBlockCache *cache, SkrX64RunResult *result) {
    /* IOPL is fixed at zero. Only a provably absent I/O bitmap is admitted
     * here; an in-limit bitmap still requires unsupported user port rights.
     * LTR validates the 64-bit TSS and sets Busy. Use its cached TR rather
     * than re-reading a GDT descriptor that the guest may since have edited. */
    const SkrX64TaskRegister *tr = &cpu->idt.tr;
    const unsigned io_base_offset = 0x66u;
    if (!cpu->idt.gdtr_loaded || !(tr->selector & (uint16_t)~3u) ||
        (tr->selector & 4u) || tr->limit < io_base_offset + 1u ||
        tr->base > UINT64_MAX - io_base_offset ||
        !canonical_span(tr->base + io_base_offset, 2))
        return SKR_X64_RUN_PRIVILEGE_FAULT;

    AddressSpace supervisor = *space;
    supervisor.cpl = 0; /* TSS metadata is an implicit supervisor read. */
    supervisor.allow_mmio = 0;
    DataStage metadata = {0};
    AccessFault fault = {0};
    if (!stage_data(&supervisor, tr->base + io_base_offset, 2, DATA_READ, &metadata, &fault))
        return report_access_fault(result, &fault, 2, SKR_X64_RUN_MEMORY_FAULT);
    copy_staged_data(&metadata, 1);
    const unsigned io_base = metadata.bytes[0] | ((unsigned)metadata.bytes[1] << 8);
    /* The effective TSS limit is inclusive. Even io_base == limit leaves
     * no complete two-byte permission window, so all ports are denied. */
    if (io_base < tr->limit) return SKR_X64_RUN_PRIVILEGE_FAULT;
    skr_x64_mmu_apply_ad(&metadata.updates);
    return deliver_general_protection(space, cpu, cache, result);
}
#endif

static SkrX64RunStatus deliver_divide_error(const AddressSpace *space, SystemCpu *cpu,
                                            SkrBlockCache *cache, SkrX64RunResult *result) {
    result->interrupt_vector = SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR;
    if (cpu->last_divide_error_retirement == result->instructions)
        return SKR_X64_RUN_DIVIDE_FAULT;

    SkrX64InterruptState arch = interrupt_state(result, cpu);
    SKR_X64_TLB_DIRTY(space);
    result->interrupt_status = skr_x64_interrupt_enter_divide_error(
        space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    cpu->last_divide_error_retirement = result->instructions;
    commit_interrupt(&arch, cpu, cache, result);
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}

/* Effective address plus the FS/GS base the operand carries. */
static uint64_t segmented_address(const SystemCpu *cpu, const SkrX64MemoryAccess *access,
                                  const UsirMachine *machine) {
    uint64_t address = skr_x64_memory_address(access, machine);
    if (access->segment == SKR_X64_ADDRESS_FS) address += cpu->segment_bases.fs;
    else if (access->segment == SKR_X64_ADDRESS_GS) address += cpu->segment_bases.gs;
    return address;
}

static SkrX64RunStatus load_table_register(const AddressSpace *space,
                                          const SkrX64MemoryAccess *access,
                                          const SystemCpu *cpu,
                                          uint64_t *table_base, uint16_t *table_limit,
                                          SkrX64RunResult *result) {
    uint64_t address = segmented_address(cpu, access, &result->machine);
    DataStage stage = {0};
    AccessFault fault = {0};
    if (!stage_data(space, address, X64_DESCRIPTOR_OPERAND_BYTES, DATA_READ, &stage, &fault) ||
        stage.is_mmio)
        return report_access_fault(result, &fault, X64_DESCRIPTOR_OPERAND_BYTES,
                                    SKR_X64_RUN_MEMORY_FAULT);

    read_staged_data(&stage);
    uint64_t base = load_qword(stage.bytes + 2);
    if (!canonical_span(base, 1)) {
        result->memory_address = address;
        result->memory_width = X64_DESCRIPTOR_OPERAND_BYTES;
        result->memory_status = SKR_MACHINE_RANGE;
        return SKR_X64_RUN_EXECUTION_FAILED;
    }
    *table_base = base;
    *table_limit = (uint16_t)(stage.bytes[0] | ((uint16_t)stage.bytes[1] << 8));
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus store_gdtr(const AddressSpace *space, const SkrX64MemoryAccess *access,
                                 const SystemCpu *cpu, SkrBlockCache *cache,
                                 SkrX64RunResult *result) {
    uint64_t address = segmented_address(cpu, access, &result->machine);
    DataStage stage = {0};
    AccessFault fault = {0};
    if (!stage_data(space, address, X64_DESCRIPTOR_OPERAND_BYTES, DATA_WRITE, &stage, &fault) ||
        stage.is_mmio)
        return report_access_fault(result, &fault, X64_DESCRIPTOR_OPERAND_BYTES,
                                    SKR_X64_RUN_MEMORY_FAULT);

    stage.bytes[0] = (uint8_t)cpu->idt.gdtr_limit;
    stage.bytes[1] = (uint8_t)(cpu->idt.gdtr_limit >> 8);
    for (unsigned byte = 0; byte < sizeof cpu->idt.gdtr_base; ++byte)
        stage.bytes[2 + byte] = (uint8_t)(cpu->idt.gdtr_base >> (8 * byte));
    write_staged_data(&stage);
    invalidate_all_blocks(cache, result);
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus report_descriptor_fault(SkrX64RunResult *result) {
    if (result->interrupt_status != SKR_X64_INTERRUPT_PAGE_FAULT)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    AccessFault fault = {.linear = result->interrupt.linear_address,
                         .backing = result->interrupt.machine_status,
                         .paging = result->interrupt.mmu_status, .walk = result->interrupt.mmu};
    return report_access_fault(result, &fault, 1, SKR_X64_RUN_MEMORY_FAULT);
}

static SkrX64RunStatus bad_control_target(SkrX64RunResult *result, uint64_t target) {
    result->memory_address = target;
    result->memory_status = SKR_MACHINE_RANGE;
    return SKR_X64_RUN_EXECUTION_FAILED;
}

static int is_near_call(SkrX64SystemOpcode opcode) {
    return opcode == SKR_X64_SYSTEM_CALL_NEAR || opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER ||
           opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY;
}

static SkrX64RunStatus read_near_pointer(const AddressSpace *space,
                                        const SkrX64MemoryAccess *address,
                                        const SystemCpu *cpu,
                                        DataStage *stage, uint64_t *target,
                                        SkrX64RunResult *result) {
    const uint64_t linear = segmented_address(cpu, address, &result->machine);
    AccessFault fault = {0};
    result->memory_address = linear;
    result->memory_width = sizeof(uint64_t);
    if (!stage_data(space, linear, sizeof(uint64_t), DATA_READ, stage, &fault) || stage->is_mmio)
        return report_access_fault(result, &fault, sizeof(uint64_t), SKR_X64_RUN_MEMORY_FAULT);
    copy_staged_data(stage, 1);
    *target = load_qword(stage->bytes);
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus execute_memory_stack(const AddressSpace *space,
                                           const SkrX64SystemInstruction *instruction,
                                           const SystemCpu *cpu, SkrX64InterruptState *arch,
                                           SkrBlockCache *cache, SkrX64RunResult *result) {
    const unsigned width = instruction->operand16 ? 2u : 8u;
    const int pop = instruction->opcode == SKR_X64_SYSTEM_POP_MEMORY;
    const uint64_t next_rsp = pop ? arch->rsp + width : arch->rsp - width;
    UsirMachine address_state = result->machine;
    /* POP computes an RSP-based destination after increment, PUSH reads
       its source using the original RSP. Do not commit RSP until both pass. */
    if (pop) address_state.registers[4] = next_rsp;
    uint64_t operand = skr_x64_memory_address(&instruction->address, &address_state);
    if (instruction->source_segment == SKR_X64_ADDRESS_FS) operand += cpu->segment_bases.fs;
    if (instruction->source_segment == SKR_X64_ADDRESS_GS) operand += cpu->segment_bases.gs;
    const uint64_t read_address = pop ? arch->rsp : operand;
    const uint64_t write_address = pop ? operand : next_rsp;
    DataStage source = {0}, destination = {0};
    AccessFault fault = {0};
    AddressSpace ram = *space;
    ram.allow_mmio = 0;
    if (!stage_data(&ram, read_address, width, DATA_READ, &source, &fault) ||
        !stage_data(&ram, write_address, width, DATA_WRITE, &destination, &fault))
        return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);
    /* The operand can overlap the destination or its page tables. Both
       translations are checked before any architecturally visible write. */
    skr_x64_mmu_apply_ad(&source.updates);
    skr_x64_mmu_apply_ad(&destination.updates);
    copy_staged_data(&source, 0);
    memcpy(destination.bytes, source.bytes, width);
    write_staged_data(&destination);
    invalidate_all_blocks(cache, result);
    result->memory_address = write_address;
    result->memory_width = (uint8_t)width;
    arch->rsp = next_rsp;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus execute_near_stack(const AddressSpace *space,
                                         const SkrX64SystemInstruction *instruction,
                                         const SystemCpu *cpu,
                                         SkrX64InterruptState *arch, SkrBlockCache *cache,
                                         SkrX64RunResult *result) {
    const SkrX64SystemOpcode opcode = instruction->opcode;
    const int returning = opcode == SKR_X64_SYSTEM_RETURN_NEAR;
    const int pop_flags = opcode == SKR_X64_SYSTEM_POP_FLAGS;
    const int leave = opcode == SKR_X64_SYSTEM_LEAVE;
    const int push_flags = opcode == SKR_X64_SYSTEM_PUSH_FLAGS;
    const int pop = returning || pop_flags || leave || opcode == SKR_X64_SYSTEM_POP_REGISTER;
    const int call = is_near_call(opcode);
    const int call_memory = opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY;
    const uint64_t return_pc = arch->rip + instruction->length;
    uint64_t call_target = return_pc + instruction->immediate;
    DataStage target = {0};
    if (opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER) {
        call_target = result->machine.registers[instruction->register_index];
    } else if (call_memory) {
        /* An RSP-based operand uses the stack pointer before the push. */
        const SkrX64RunStatus status = read_near_pointer(space, &instruction->address, cpu, &target,
                                                         &call_target, result);
        if (status != SKR_X64_RUN_OK) return status;
    }
    if (call && !canonical_span(call_target, 1)) return bad_control_target(result, call_target);

    /* A 66 prefix selects a 16-bit stack slot; calls and returns keep 64 bits. */
    const unsigned width = !call && !returning && !pop_flags && instruction->operand16
        ? 2 : sizeof(uint64_t);
    const uint64_t stack_pointer = leave ? result->machine.registers[5] : arch->rsp;
    const uint64_t address = pop ? stack_pointer : stack_pointer - width;
    result->memory_address = address;
    result->memory_width = (uint8_t)width;
    DataStage stage = {0};
    AccessFault fault = {0};
    if (!stage_data(space, address, width, pop ? DATA_READ : DATA_WRITE,
                    &stage, &fault) || stage.is_mmio)
        return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);

    if (pop) {
        copy_staged_data(&stage, 1);
        const uint64_t value = load_qword(stage.bytes);
        if (returning && !canonical_span(value, 1)) return bad_control_target(result, value);
        if (pop_flags) {
            /* The supplied value may only enable modes represented by the runner. */
            uint64_t unavailable = UINT64_C(0x44100); /* AC, NT, TF. */
            if (space->cpl == 0) unavailable |= UINT64_C(3) << 12; /* IOPL */
            if (value & unavailable) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            uint64_t writable = SKR_X64_SYSTEM_RFLAGS_MASK & ~SKR_X64_INTERRUPT_RFLAGS_RF;
            if (space->cpl == 3) writable &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
            arch->rflags = (arch->rflags & ~writable) | (value & writable) |
                          SKR_X64_INTERRUPT_RFLAGS_FIXED;
            import_rflags(&result->machine, arch->rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        }
        skr_x64_mmu_apply_ad(&stage.updates);
        arch->rsp = address + width;
        if (returning) {
            arch->rip = value;
            arch->rsp += instruction->immediate; /* RET imm16 */
        }
        else if (leave)
            result->machine.registers[5] = width == 2
                ? (stack_pointer & ~UINT64_C(0xffff)) | (uint16_t)value : value;
        else if (!pop_flags) {
            uint64_t merged = value;
            if (width == 2) {
                const uint64_t old = instruction->register_index == 4
                    ? arch->rsp : result->machine.registers[instruction->register_index];
                merged = (old & ~UINT64_C(0xffff)) | (uint16_t)value;
            }
            if (instruction->register_index == 4)
                arch->rsp = merged;
            else
                result->machine.registers[instruction->register_index] = merged;
        }
    } else {
        uint64_t value = instruction->immediate;
        if (call) value = return_pc;
        else if (push_flags)
            /* The flags image excludes RF, VM, and reserved upper bits. */
            value = arch->rflags & UINT64_C(0x00fcffff);
        else if (opcode == SKR_X64_SYSTEM_PUSH_REGISTER)
            value = result->machine.registers[instruction->register_index];
        else if (opcode == SKR_X64_SYSTEM_PUSH_SEGMENT)
            value = cpu->data_selectors[instruction->segment_register];
        for (unsigned byte = 0; byte < width; ++byte)
            stage.bytes[byte] = (uint8_t)(value >> (byte * 8));
        /* Both operands have passed preflight, including when their RAM overlaps. */
        if (call_memory) skr_x64_mmu_apply_ad(&target.updates);
        write_staged_data(&stage);
        invalidate_all_blocks(cache, result);
        arch->rsp = address;
        if (call) arch->rip = call_target;
    }
    return SKR_X64_RUN_OK;
}

/* Every ModRM memory operand of a system-dispatched instruction goes through
 * here, so address size and FS/GS bases cannot be forgotten per opcode. */
static uint64_t system_address(const SystemCpu *cpu,
                               const SkrX64SystemInstruction *instruction,
                               const UsirMachine *machine) {
    uint64_t address = skr_x64_memory_address(&instruction->address, machine);
    if (instruction->address32) address = (uint32_t)address;
    if (instruction->source_segment == SKR_X64_ADDRESS_FS ||
        instruction->address.segment == SKR_X64_ADDRESS_FS)
        address += cpu->segment_bases.fs;
    else if (instruction->source_segment == SKR_X64_ADDRESS_GS ||
             instruction->address.segment == SKR_X64_ADDRESS_GS)
        address += cpu->segment_bases.gs;
    return address;
}

static SkrX64RunStatus load_segment(const AddressSpace *space,
                                   const SkrX64SystemInstruction *instruction,
                                   const SystemCpu *cpu, SkrX64InterruptState *arch,
                                   SkrBlockCache *cache, SkrX64RunResult *result) {
    uint16_t selector;
    uint64_t target = 0;
    int far_jump = instruction->opcode == SKR_X64_SYSTEM_JUMP_FAR;
    if (far_jump) {
        uint64_t address = system_address(cpu, instruction, &result->machine);
        DataStage stage = {0};
        AccessFault fault = {0};
        if (!stage_data(space, address, X64_DESCRIPTOR_OPERAND_BYTES, DATA_READ, &stage, &fault) ||
            stage.is_mmio)
            return report_access_fault(result, &fault, X64_DESCRIPTOR_OPERAND_BYTES,
                                       SKR_X64_RUN_MEMORY_FAULT);
        read_staged_data(&stage);
        target = load_qword(stage.bytes);
        selector = (uint16_t)(stage.bytes[8] | ((uint16_t)stage.bytes[9] << 8));
        if (!canonical_span(target, 1)) {
            result->interrupt_status = SKR_X64_INTERRUPT_INVALID_FRAME;
            result->interrupt = (SkrX64InterruptResult){.linear_address = target};
            return SKR_X64_RUN_INTERRUPT_FAULT;
        }
        SKR_X64_TLB_DIRTY(space);
        result->interrupt_status = skr_x64_interrupt_load_cs(
            space->machine, space->paging, &cpu->idt, selector, &result->interrupt);
    } else {
        selector = (uint16_t)result->machine.registers[instruction->register_index];
        SKR_X64_TLB_DIRTY(space);
        result->interrupt_status = skr_x64_interrupt_load_ss(
            space->machine, space->paging, &cpu->idt, selector, &result->interrupt);
    }

    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return report_descriptor_fault(result);

    if (far_jump) {
        arch->cs = selector;
        arch->rip = target;
    } else {
        arch->ss = selector;
    }
    /* A descriptor's Accessed bit may alias code or a page-table entry. */
    if (selector) invalidate_all_blocks(cache, result);
    return SKR_X64_RUN_OK;
}

static uint64_t *segment_base_msr(SkrX64SegmentBases *bases, uint32_t index) {
    switch (index) {
    case SKR_X64_MSR_FS_BASE: return &bases->fs;
    case SKR_X64_MSR_GS_BASE: return &bases->gs;
    case SKR_X64_MSR_KERNEL_GS_BASE: return &bases->kernel_gs;
    default: return NULL;
    }
}

static SkrX64SyscallStatus execute_msr(SystemCpu *cpu, const AddressSpace *space,
                                      int write, uint64_t registers[16]) {
    uint32_t index = (uint32_t)registers[1];
    uint64_t *base = segment_base_msr(&cpu->segment_bases, index);
    unsigned nx_enabled = space->paging->nx_enabled;
    if (index == SKR_X64_MSR_APIC_BASE) {
        SkrX64Lapic *lapic = space->system->lapic;
        uint64_t value;
        if (!skr_x64_lapic_read_base_msr(lapic, &value))
            return SKR_X64_SYSCALL_UNKNOWN_MSR;
        /* Never truncate a real mapping to the CPU's advertised address width. */
        if (value >> space->paging_capabilities->physical_address_bits)
            return SKR_X64_SYSCALL_INVALID_VALUE;
        if (write) {
            value = ((uint64_t)(uint32_t)registers[2] << 32) | (uint32_t)registers[0];
            return skr_x64_lapic_write_base_msr(lapic, value)
                ? SKR_X64_SYSCALL_OK : SKR_X64_SYSCALL_INVALID_VALUE;
        }
        registers[0] = (uint32_t)value;
        registers[2] = value >> 32;
        return SKR_X64_SYSCALL_OK;
    }
    if (write) {
        uint64_t value = ((uint64_t)(uint32_t)registers[2] << 32) | (uint32_t)registers[0];
        if (index == SKR_X64_MSR_EFER) {
            unsigned requested_nx = (value & SKR_X64_EFER_NXE) != 0;
            if (requested_nx && !space->paging_capabilities->nx_enabled)
                return SKR_X64_SYSCALL_INVALID_VALUE;
            /* The MSR helper validates the fixed long-mode bits and updates SCE. */
            SkrX64SyscallStatus status =
                skr_x64_syscall_write_msr(&cpu->syscall, requested_nx, index, value);
            if (status == SKR_X64_SYSCALL_OK)
                space->active_paging->nx_enabled = requested_nx;
            return status;
        }
        if (!base) return skr_x64_syscall_write_msr(&cpu->syscall, nx_enabled, index, value);
        if (!canonical_span(value, 1)) return SKR_X64_SYSCALL_INVALID_TARGET;
        *base = value;
        return SKR_X64_SYSCALL_OK;
    }

    uint64_t value;
    if (base) {
        value = *base;
    } else {
        SkrX64SyscallStatus status = skr_x64_syscall_read_msr(
            &cpu->syscall, nx_enabled, index, &value);
        if (status != SKR_X64_SYSCALL_OK) return status;
    }
    registers[0] = (uint32_t)value;
    registers[2] = value >> 32;
    return SKR_X64_SYSCALL_OK;
}

static uint64_t string_value(const uint8_t *bytes, unsigned width) {
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value |= (uint64_t)bytes[i] << (8*i);
    return value;
}

static void string_compare_flags(UsirMachine *machine, uint64_t left, uint64_t right, unsigned width) {
    const uint64_t mask = UINT64_MAX >> (64 - width*8);
    const uint64_t sign = UINT64_C(1) << (width*8 - 1);
    const uint64_t difference = (left - right) & mask;
    unsigned parity = 1;
    for (unsigned bit = 0; bit < 8; ++bit) parity ^= (unsigned)((difference >> bit) & 1u);
    const uint64_t flags =
        ((uint64_t)(left < right) << USIR_FLAG_CARRY) |
        ((uint64_t)parity << USIR_FLAG_PARITY) |
        ((uint64_t)(((left ^ right ^ difference) & 0x10u) != 0) << USIR_FLAG_AUXILIARY) |
        ((uint64_t)(difference == 0) << USIR_FLAG_ZERO) |
        ((uint64_t)((difference & sign) != 0) << USIR_FLAG_SIGN) |
        ((uint64_t)(((left ^ right) & (left ^ difference) & sign) != 0) << USIR_FLAG_OVERFLOW);
    const uint64_t direction = UINT64_C(1) << USIR_FLAG_DIRECTION;
    machine->flags = (machine->flags & direction) | flags;
    machine->defined_flags |= SKR_X64_SYSTEM_DEFINED_FLAGS & ~direction;
}

static int is_string_opcode(SkrX64SystemOpcode opcode) {
    return opcode == SKR_X64_SYSTEM_MOVE_STRING || opcode == SKR_X64_SYSTEM_STORE_STRING ||
           opcode == SKR_X64_SYSTEM_COMPARE_STRING || opcode == SKR_X64_SYSTEM_SCAN_STRING ||
           opcode == SKR_X64_SYSTEM_LOAD_STRING || opcode == SKR_X64_SYSTEM_XLAT;
}

#if SKR_X64_TLB_ENTRIES
/* Every table a TLB entry was built from is marked, and no write entry stays on
 * a marked page. So with all of a string chunk's translations in the TLB, its
 * destination cannot be one of the tables behind them and no walk is needed. */
static size_t tlb_slot_of(const AddressSpace *space, SkrX64MmuAccess access,
                          uint64_t linear) {
    const uint64_t tag = (linear & ~UINT64_C(0xfff)) | (space->cpl == 3 ? 2u : 0u) | 1u;
    const size_t slot = (size_t)(linear >> 12) & (SKR_X64_TLB_ENTRIES - 1u);
    return space->tlb->entry[access][slot].tag == tag ? slot : SKR_X64_TLB_ENTRIES;
}

static int string_tables_apart(const AddressSpace *space, uint64_t destination,
                               uint64_t pc, const uint64_t *source) {
    const SkrX64Tlb *tlb = space->tlb;
    if (!tlb || tlb->dirty) return 0;
    const size_t slot = tlb_slot_of(space, SKR_X64_MMU_WRITE, destination);
    if (slot == SKR_X64_TLB_ENTRIES ||
        tlb_is_table(tlb, tlb->entry[SKR_X64_MMU_WRITE][slot].physical >> 12))
        return 0;
    if (source && tlb_slot_of(space, SKR_X64_MMU_READ, *source) == SKR_X64_TLB_ENTRIES)
        return 0;
    if (tlb_slot_of(space, SKR_X64_MMU_EXECUTE, pc) != SKR_X64_TLB_ENTRIES) return 1;
    /* The fetch above only probed: enter it for the chunks that follow. */
    uint64_t physical;
    AccessFault fault = {0};
    SkrX64MmuAdUpdates updates = {0};
    return physical_span(space, pc, 1, SKR_X64_MMU_EXECUTE, &physical, &fault, &updates) &&
           !updates.count && tlb_slot_of(space, SKR_X64_MMU_EXECUTE, pc) != SKR_X64_TLB_ENTRIES &&
           !tlb->dirty &&
           tlb_slot_of(space, SKR_X64_MMU_WRITE, destination) != SKR_X64_TLB_ENTRIES;
}
#endif

/* One chunk is at most one string quantum and is atomic here: interrupts and
 * device routing are polled between chunks, as they are between iterations on
 * real fast-string hardware. Each operand stays inside one base page; no pointer survives the next outer loop. MOVS also
 * requires disjoint host backing, preserving element order for all aliases.
 * Unsafe windows fall back without publishing A/D bits or touching data. */
static size_t execute_string_page(const AddressSpace *space,
                                const SkrX64SystemInstruction *instruction,
                                const SystemCpu *cpu, SkrBlockCache *cache,
                                SkrX64RunResult *result, size_t limit) {
    const int copy = instruction->opcode == SKR_X64_SYSTEM_MOVE_STRING;
    if ((!copy && instruction->opcode != SKR_X64_SYSTEM_STORE_STRING) || !instruction->repeat ||
        !space->system)
        return 0;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    if (space->system->progress_observer) return 0;
#endif
    uint64_t *registers = result->machine.registers;
    const size_t width = instruction->width;
    const uint64_t address = registers[7];
    const size_t offset = (size_t)(address & 4095);
    if (width > 4096 - offset) return 0;
    const int backward = (result->machine.flags &
                          (UINT64_C(1) << USIR_FLAG_DIRECTION)) != 0;
    size_t count = backward ? offset / width + 1 : (4096 - offset) / width;
    uint64_t source_address = registers[6];
    if (copy) {
        if (instruction->source_segment == SKR_X64_ADDRESS_FS)
            source_address += cpu->segment_bases.fs;
        else if (instruction->source_segment == SKR_X64_ADDRESS_GS)
            source_address += cpu->segment_bases.gs;
        const size_t source_offset = (size_t)(source_address & 4095);
        if (width > 4096 - source_offset) return 0;
        const size_t source_count = backward ? source_offset / width + 1 :
                                               (4096 - source_offset) / width;
        if (count > source_count) count = source_count;
    }
    if (count > limit) count = limit;
    if (count > registers[1]) count = (size_t)registers[1];
    if (count < 2) return 0;
    const size_t bytes = count * width;
    const uint64_t low = backward ? address - (count - 1) * width : address;
    const uint64_t source_low = backward ? source_address - (count - 1) * width : source_address;
    AddressSpace ram = *space;
    ram.allow_mmio = 0;
    AccessFault fault = {0};
    const uint8_t *input = NULL;
    if (copy) {
        DataStage source = {0};
        if (!stage_data(&ram, source_low, bytes, DATA_READ, &source, &fault) ||
            source.part_count != 1 || source.updates.count)
            return 0;
        input = source.parts[0].source;
    }
    DataStage destination = {0};
    if (!stage_data(&ram, low, bytes, DATA_WRITE, &destination, &fault) ||
        destination.part_count != 1 || destination.updates.count)
        return 0;
    /* A/D updates can alias code or source data. The original element path
     * publishes any first update, in its original read-before-write order. */
    uint8_t *target = destination.parts[0].destination;
    if (copy) {
        const uintptr_t dst = (uintptr_t)target, src = (uintptr_t)input;
        if (dst <= src ? src - dst < bytes : dst - src < bytes) return 0;
    }
    const uint64_t pc = result->guest_pc;
    if (instruction->length > 4096 - (pc & 4095)) return 0;
    uint64_t physical;
    if (physical_span(space, pc, instruction->length, SKR_X64_MMU_EXECUTE,
                        &physical, &fault, NULL) != instruction->length)
        return 0;
    const uint8_t *code;
    if (skr_machine_ram_span(space->machine, physical, instruction->length,
                              SKR_MACHINE_EXECUTE, &code) != SKR_MACHINE_OK)
        return 0;
    const uintptr_t a = (uintptr_t)target, b = (uintptr_t)code;
    if (a <= b ? b - a < bytes : a - b < instruction->length) return 0;
    if (space->paging &&
#if SKR_X64_TLB_ENTRIES
        !string_tables_apart(space, low, pc, copy ? &source_low : NULL) &&
#endif
        (!skr_x64_mmu_tables_disjoint(space->machine, space->paging, low,
                                      SKR_X64_MMU_WRITE, space->cpl, target, bytes) ||
         !skr_x64_mmu_tables_disjoint(space->machine, space->paging, pc,
                                      SKR_X64_MMU_EXECUTE, space->cpl, target, bytes) ||
         (copy && !skr_x64_mmu_tables_disjoint(space->machine, space->paging, source_low,
                                      SKR_X64_MMU_READ, space->cpl, target, bytes))))
        return 0;

    if (copy) {
        memcpy(target, input, bytes);
        registers[6] += backward ? UINT64_C(0) - bytes : bytes;
    } else {
        uint8_t pattern[8];
        for (size_t byte = 0; byte < width; ++byte)
            pattern[byte] = (uint8_t)(registers[0] >> (8 * byte));
        if (width == 1) memset(target, pattern[0], bytes);
        else {
            memcpy(target, pattern, width);
            for (size_t filled = width; filled < bytes;) {
                const size_t remaining = bytes - filled;
                const size_t next = remaining < filled ? remaining : filled;
                memcpy(target + filled, target, next);
                filled += next;
            }
        }
    }
    registers[7] += backward ? UINT64_C(0) - bytes : bytes;
    registers[1] -= count;
    invalidate_all_blocks(cache, result);
    return count;
}

static SkrX64RunStatus execute_string_element(const AddressSpace *space,
                                             const SkrX64SystemInstruction *instruction,
                                             SystemCpu *cpu, SkrBlockCache *cache,
                                              SkrX64RunResult *result, int *again,
                                              size_t limit, size_t *unfinished) {
    uint64_t *registers = result->machine.registers;
    *again = 0;
    if (instruction->opcode == SKR_X64_SYSTEM_XLAT) {
        /* AL = seg:[RBX + AL]; no flags, one byte read. */
        uint64_t address = registers[3] + (uint8_t)registers[0];
        if (instruction->source_segment == SKR_X64_ADDRESS_FS) address += cpu->segment_bases.fs;
        else if (instruction->source_segment == SKR_X64_ADDRESS_GS) address += cpu->segment_bases.gs;
        AddressSpace table = *space;
        table.allow_mmio = 0;
        DataStage entry = {0};
        AccessFault miss = {0};
        if (!stage_data(&table, address, 1, DATA_READ, &entry, &miss))
            return report_access_fault(result, &miss, 1, SKR_X64_RUN_MEMORY_FAULT);
        skr_x64_mmu_apply_ad(&entry.updates);
        copy_staged_data(&entry, 0);
        registers[0] = (registers[0] & ~UINT64_C(0xff)) | entry.bytes[0];
        return SKR_X64_RUN_OK;
    }
    if (instruction->repeat && registers[1] == 0) return SKR_X64_RUN_OK;

    const uint64_t direction_flag = UINT64_C(1) << USIR_FLAG_DIRECTION;
    if (!(result->machine.defined_flags & direction_flag)) {
        result->ir_status = USIR_STATUS_UNDEFINED_VALUE;
        return SKR_X64_RUN_EXECUTION_FAILED;
    }

    GUEST_STORING();
    const size_t completed = execute_string_page(space, instruction, cpu, cache, result, limit);
    GUEST_LOADED();
    if (completed) {
        *again = registers[1] != 0;
        *unfinished = completed - !*again;
        return SKR_X64_RUN_OK;
    }

    const int copy = instruction->opcode == SKR_X64_SYSTEM_MOVE_STRING;
    const int compare = instruction->opcode == SKR_X64_SYSTEM_COMPARE_STRING;
    const int scan = instruction->opcode == SKR_X64_SYSTEM_SCAN_STRING;
    const int reads_source = copy || compare;
    uint64_t source_address = registers[6];
    if (instruction->source_segment == SKR_X64_ADDRESS_FS)
        source_address += cpu->segment_bases.fs;
    else if (instruction->source_segment == SKR_X64_ADDRESS_GS)
        source_address += cpu->segment_bases.gs;

    AddressSpace ram = *space;
    ram.allow_mmio = 0;
    DataStage source = {0}, destination = {0};
    AccessFault fault = {0};
    const uint8_t width = instruction->width;
    if (instruction->opcode == SKR_X64_SYSTEM_LOAD_STRING) {
        if (!stage_data(&ram, source_address, width, DATA_READ, &source, &fault))
            return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);
        skr_x64_mmu_apply_ad(&source.updates);
        copy_staged_data(&source, 0);
        const uint64_t value = string_value(source.bytes, width);
        /* 8/16-bit loads merge into RAX; 32-bit loads zero-extend. */
        if (width >= 4) registers[0] = value;
        else registers[0] = (registers[0] & ~(UINT64_MAX >> (64 - 8u * width))) | value;
        registers[6] += (result->machine.flags & direction_flag) ? UINT64_C(0) - width : width;
        if (instruction->repeat) --registers[1];
        *again = instruction->repeat && registers[1];
        *unfinished = *again != 0;
        return SKR_X64_RUN_OK;
    }
    if ((reads_source && !stage_data(&ram, source_address, width, DATA_READ, &source, &fault)) ||
        !stage_data(&ram, registers[7], width, compare || scan ? DATA_READ : DATA_WRITE, &destination, &fault))
        return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);

    if (compare || scan) {
        /* Both reads preflight before either A/D update; no dirty bits or data writes. */
        if (compare) skr_x64_mmu_apply_ad(&source.updates);
        skr_x64_mmu_apply_ad(&destination.updates);
        if (compare) copy_staged_data(&source, 0);
        copy_staged_data(&destination, 0);
        const uint64_t left = compare ? string_value(source.bytes, width) :
                                       registers[0] & (UINT64_MAX >> (64 - 8*width));
        const uint64_t right = string_value(destination.bytes, width);
        const uint64_t step = (result->machine.flags & direction_flag) ? UINT64_C(0) - width : width;
        if (compare) registers[6] += step;
        registers[7] += step;
        if (instruction->repeat) --registers[1];
        *again = instruction->repeat && registers[1] &&
                 ((instruction->repeat == 1) == (left == right));
        *unfinished = *again != 0;
        /* Preserve the incoming flags on an unfinished compare, including a
           later fault or work-quantum yield. Publish the terminating subtraction. */
        if (!*again) string_compare_flags(&result->machine, left, right, width);
        return SKR_X64_RUN_OK;
    }

    /* Commit one complete element before publishing the next restart state. */
    if (copy) {
        read_staged_data(&source);
        memcpy(destination.bytes, source.bytes, width);
    } else {
        for (unsigned byte = 0; byte < width; ++byte)
            destination.bytes[byte] = (uint8_t)(registers[0] >> (8u * byte));
    }
    write_staged_data(&destination);
    invalidate_all_blocks(cache, result);
    uint64_t step = (result->machine.flags & direction_flag) ? UINT64_C(0) - width : width;
    if (copy) registers[6] += step;
    registers[7] += step;
    if (instruction->repeat) --registers[1];
    *again = instruction->repeat && registers[1];
    *unfinished = *again != 0;
    return SKR_X64_RUN_OK;
}

/* F6/F7 group 3. Byte pairs use AH:AL, word writes preserve upper
 * bits, dword writes clear them. Commit only after the #DE checks. */
static void store_pair(UsirMachine *m, unsigned bits, uint64_t high, uint64_t low) {
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    if (bits == 8) {
        m->registers[0] = (m->registers[0] & ~UINT64_C(0xffff)) |
                          ((high & mask) << 8) | (low & mask);
        return;
    }
    const uint64_t preserve = bits == 16 ? ~mask : 0;
    m->registers[0] = (m->registers[0] & preserve) | (low & mask);
    m->registers[2] = (m->registers[2] & preserve) | (high & mask);
}

static uint64_t product_high(uint64_t a, uint64_t b) {
    const uint64_t al = (uint32_t)a, ah = a >> 32;
    const uint64_t bl = (uint32_t)b, bh = b >> 32;
    const uint64_t cross = ah * bl + ((al * bl) >> 32);
    return ah * bh + (cross >> 32) + ((al * bh + (uint32_t)cross) >> 32);
}

static void multiply_pair(UsirMachine *m, unsigned bits, uint64_t b, int is_signed) {
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    const uint64_t a = m->registers[0] & mask;
    const uint64_t low = a * b;
    uint64_t high = bits == 64 ? product_high(a, b) : low >> bits;
    if (is_signed && (a & sign)) high -= b;
    if (is_signed && (b & sign)) high -= a;
    high &= mask;
    store_pair(m, bits, high, low);
    const uint64_t overflow = (UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    m->flags &= ~overflow;
    if (high != (is_signed && (low & sign) ? mask : 0)) m->flags |= overflow;
    m->defined_flags = (m->defined_flags & (UINT64_C(1) << USIR_FLAG_DIRECTION)) | overflow;
}

static int divide_magnitude(uint64_t high, uint64_t low, uint64_t divisor,
                            uint64_t *q, uint64_t *r) {
    /* This also rejects a zero divisor without evaluating host division. */
    if (high >= divisor) return 0;

    uint64_t quotient;
    uint64_t remainder;
    if (!high) {
        quotient = low / divisor;
        remainder = low % divisor;
    } else {
        quotient = 0;
        remainder = high;
        for (unsigned bit = 64; bit; --bit) {
            /* Preserve the 65th remainder bit before the portable left shift. */
            const unsigned carry = (unsigned)(remainder >> 63);
            remainder = (remainder << 1) | ((low >> (bit - 1)) & 1u);
            quotient <<= 1;
            if (carry || remainder >= divisor) {
                remainder -= divisor;
                quotient |= 1;
            }
        }
    }
    *q = quotient;
    *r = remainder;
    return 1;
}

static int divide_pair(UsirMachine *m, unsigned bits, uint64_t divisor, int is_signed) {
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    uint64_t low = m->registers[0] & mask;
    uint64_t high = (bits == 8 ? m->registers[0] >> 8 : m->registers[2]) & mask;
    /* Work with magnitudes even for a minimum double-width dividend. */
    const int negative = is_signed && (high & sign);
    const int divisor_negative = is_signed && (divisor & sign);
    if (negative) {
        low = (UINT64_C(0) - low) & mask;
        high = (~high + (low == 0)) & mask;
    }
    if (divisor_negative) divisor = (UINT64_C(0) - divisor) & mask;
    if (bits < 64) {
        low |= high << bits;
        high = 0;
    }
    uint64_t q, r;
    if (!divide_magnitude(high, low, divisor, &q, &r)) return 0;
    const int quotient_negative = negative != divisor_negative;
    const uint64_t limit = is_signed ? (quotient_negative ? sign : sign - 1) : mask;
    if (q > limit) return 0;
    if (quotient_negative) q = UINT64_C(0) - q;
    if (negative) r = UINT64_C(0) - r;
    store_pair(m, bits, r, q);
    m->defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
    return 1;
}

#define DEBUG_STATUS_FIXED UINT32_C(0xffff0ff0)
#define DEBUG_STATUS_WRITABLE UINT32_C(0x0000e00f)
#define DEBUG_CONTROL_FIXED UINT32_C(0x00000400)
#define DEBUG_CONTROL_INACTIVE UINT32_C(0xffff0300)
#define DEBUG_CONTROL_ACTIVE UINT32_C(0x000020ff)

static int debug_move(SkrX64DebugState *debug, unsigned index, int write, uint64_t *reg) {
    /* The current CR4 profile keeps DE=0: DR4 and DR5 alias DR6 and DR7. */
    if (index == 4 || index == 5) index += 2;
    if (index < 4) {
        if (write) debug->address[index] = *reg;
        else *reg = debug->address[index];
    } else if (index == 6) {
        if (write) {
            if (*reg >> 32) return 0;
            debug->status = (uint32_t)*reg & DEBUG_STATUS_WRITABLE;
        } else *reg = debug->status | DEBUG_STATUS_FIXED;
    } else {
        if (write) {
            /* Do not silently accept modes that need #DB delivery. */
            if (*reg >> 32 || (*reg & DEBUG_CONTROL_ACTIVE)) return 0;
            debug->control = (uint32_t)*reg & DEBUG_CONTROL_INACTIVE;
        } else *reg = debug->control | DEBUG_CONTROL_FIXED;
    }
    return 1;
}

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static SkrX64SegmentRegister x87_memory_segment(const SkrX64SystemInstruction *instruction) {
    if (instruction->source_segment == SKR_X64_ADDRESS_FS) return SKR_X64_SEG_FS;
    if (instruction->source_segment == SKR_X64_ADDRESS_GS) return SKR_X64_SEG_GS;
    const unsigned base = instruction->address.base_register;
    /* R12/R13 share encoding fields with RSP/RBP, but default to DS. */
    return base == 4u || base == 5u ? SKR_X64_SEG_SS : SKR_X64_SEG_DS;
}

/* Normal addition with the x87 precision and rounding controls. */
static int x87_add_finite(uint8_t dst[10], const uint8_t src[10], uint16_t cw,
                          uint16_t *status) {
    uint64_t a = string_value(dst, 8), b = string_value(src, 8);
    unsigned x = (unsigned)string_value(dst + 8, 2);
    unsigned y = (unsigned)string_value(src + 8, 2);
    unsigned sign = x & 0x8000u, b_sign = y & 0x8000u;
    x &= 0x7fffu;
    y &= 0x7fffu;
    const unsigned za = x == 0 && a == 0;
    const unsigned zb = y == 0 && b == 0;
    const unsigned rc = (cw >> 10) & 3u;
    const unsigned round_down = rc == 1u;
    uint16_t flags = 0;
    uint64_t fraction = 0;
    unsigned sticky = 0;
    const unsigned pc = (cw >> 8) & 3u;
    if (pc == 1u) return 0; /* Reserved precision-control value. */
    const unsigned cut = pc == 0u ? 40u : pc == 2u ? 11u : 0u;
    const uint64_t step = UINT64_C(1) << cut;
    const uint64_t discarded = step - 1u;
    if ((!za && (!(a >> 63) || x == 0 || x == 0x7fff)) ||
        (!zb && (!(b >> 63) || y == 0 || y == 0x7fff))) return 0;
    if (za && zb) {
        if (sign != b_sign) sign = round_down ? 0x8000u : 0;
    } else if (za) {
        a = b; x = y; sign = b_sign;
    } else if (!zb) {
        if (x < y) {
            uint64_t tmp = a; a = b; b = tmp;
            unsigned t = x; x = y; y = t;
            t = sign; sign = b_sign; b_sign = t;
        }
        unsigned gap = x - y;
        fraction = (gap && gap <= 64u) ? b << (64u - gap) : 0;
        sticky = gap > 64u;
        const uint64_t aligned = gap < 64u ? b >> gap : 0;
        uint64_t integer;
        if (sign == b_sign) {
            integer = a + aligned;
            if (integer < a) {
                sticky |= fraction & 1u;
                fraction = (fraction >> 1) | ((integer & 1u) << 63);
                integer = (integer >> 1) | (UINT64_C(1) << 63);
                if (++x == 0x7fff) return 0;
            }
        } else if (sticky) {
            /* With gap > 64 the subtrahend is less than half of one
             * current-exponent ULP. Test the binade boundary separately:
             * the fraction to round there is exactly 1 - b/2^64 at gap 65
             * and strictly greater than one half thereafter. */
            if (a == (UINT64_C(1) << 63)) {
                if (--x == 0) return 0;
                integer = UINT64_MAX;
                fraction = gap == 65u ? UINT64_C(0) - b : UINT64_MAX;
                sticky = gap != 65u;
            } else {
                integer = a - 1u;
                fraction = UINT64_MAX;
            }
        } else if (a == aligned && !fraction) {
            x = 0;
            integer = 0;
            sign = round_down ? 0x8000u : 0;
        } else {
            if (a >= aligned) {
                integer = a - aligned - (fraction != 0);
                fraction = UINT64_C(0) - fraction;
            } else {
                /* This order is possible only with equal exponents. */
                integer = aligned - a;
                sign = b_sign;
            }
            while (!(integer >> 63)) {
                if (--x == 0) return 0;
                integer = (integer << 1) | (fraction >> 63);
                fraction <<= 1;
            }
        }
        a = integer;
    }
    if (cut) {
        sticky |= (fraction & discarded) != 0;
        fraction = ((a & discarded) << (64u - cut)) | (fraction >> cut);
        a &= ~discarded;
    }
    if (fraction || sticky) {
        if (!(cw & 0x0020u)) return 0;
        flags |= 0x0020u;
        const uint64_t halfway = UINT64_C(1) << 63;
        const unsigned increment =
            rc == 0u ? (fraction > halfway ||
                       (fraction == halfway && (sticky || (a & step)))) :
            rc == 1u ? sign != 0 : rc == 2u ? sign == 0 : 0;
        if (increment) {
            flags |= 0x0200u;
            a += step;
            if (!a) {
                a = halfway;
                if (++x == 0x7fff) return 0;
            }
        }
    }
    for (unsigned i = 0; i < 8; ++i) dst[i] = (uint8_t)(a >> (8u * i));
    dst[8] = (uint8_t)x;
    dst[9] = (uint8_t)((x | sign) >> 8);
    *status = (uint16_t)((*status & ~0x0200u) | flags);
    return 1;
}

static SkrX64RunStatus deliver_x87_fault(const AddressSpace *space, SystemCpu *cpu,
                                         SkrBlockCache *cache, SkrX64RunResult *result,
                                         unsigned vector) {
    result->interrupt_vector = vector;
    if (cpu->last_fp_fault_retirement == result->instructions)
        return SKR_X64_RUN_INTERRUPT_FAULT;
    SkrX64InterruptState arch = interrupt_state(result, cpu);
    SKR_X64_TLB_DIRTY(space);
    result->interrupt_status = skr_x64_interrupt_enter_x87_fault(
        space->machine, space->paging, &cpu->idt, vector, &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;
    cpu->last_fp_fault_retirement = result->instructions;
    commit_interrupt(&arch, cpu, cache, result);
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus deliver_simd_fault(const AddressSpace *space, SystemCpu *cpu,
                                          SkrBlockCache *cache, SkrX64RunResult *result,
                                          unsigned vector) {
    result->interrupt_vector = vector;
    if (cpu->last_fp_fault_retirement == result->instructions)
        return SKR_X64_RUN_INTERRUPT_FAULT;
    SkrX64InterruptState arch = interrupt_state(result, cpu);
    SKR_X64_TLB_DIRTY(space);
    result->interrupt_status = skr_x64_interrupt_enter_simd_fault(
        space->machine, space->paging, &cpu->idt, vector, &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;
    cpu->last_fp_fault_retirement = result->instructions;
    commit_interrupt(&arch, cpu, cache, result);
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}
#endif

/* SYSCALL from a user process whose system calls the host serves. */
static inline SkrX64RunStatus hosted_system_call(const AddressSpace *space, SystemCpu *cpu,
                                                 SkrX64RunResult *result, uint64_t next) {
    const uint64_t rflags = export_rflags(&result->machine, cpu);
    result->machine.registers[1] = next;
    result->machine.registers[11] = rflags & ~SKR_X64_INTERRUPT_RFLAGS_RF;
    cpu->resume_flag = (rflags & SKR_X64_INTERRUPT_RFLAGS_RF) != 0;
    cpu->shadow = 0;
    result->machine.next_pc = next;
    result->machine.exited = 1;
    result->machine.exception = 0;
    result->guest_pc = next;
    result->ir_status = USIR_STATUS_OK;
    ++result->syscall_entries;
    ++result->instructions;
    if (space->system->host_system_call &&
        space->system->host_system_call(space->system->host_context, result->machine.registers))
        return SKR_X64_RUN_OK;
    return SKR_X64_RUN_SYSTEM_CALL;
}

static int hosted_system_calls(const AddressSpace *space, const SystemCpu *cpu) {
    return space->system && space->system->host_syscalls && space->cpl == 3 && cpu->syscall.sce;
}

static SkrX64RunStatus execute_system(const AddressSpace *space,
                                      const SkrX64SystemInstruction *instruction,
                                      SystemCpu *cpu, SkrBlockCache *cache,
                                      SkrX64RunResult *result, size_t string_limit,
                                      size_t *unfinished_string_steps) {
    SkrX64SystemOpcode opcode = instruction->opcode;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    const int mmx = opcode == SKR_X64_SYSTEM_EMMS ||
                    opcode == SKR_X64_SYSTEM_MOVD_MMX_GPR ||
                    opcode == SKR_X64_SYSTEM_MOVD_GPR_MMX ||
                    opcode == SKR_X64_SYSTEM_MOVQ_MMX_REGISTER ||
                    opcode == SKR_X64_SYSTEM_MMX_LOAD_MEMORY ||
                    opcode == SKR_X64_SYSTEM_MMX_STORE_MEMORY ||
                    opcode == SKR_X64_SYSTEM_MMX_ALU_REGISTER ||
                    opcode == SKR_X64_SYSTEM_MMX_ALU_MEMORY ||
                    opcode == SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE ||
                    opcode == SKR_X64_SYSTEM_PMOVMSKB_MMX ||
                    opcode == SKR_X64_SYSTEM_MOVQ2DQ ||
                    opcode == SKR_X64_SYSTEM_MOVDQ2Q;
    const int sse_move = opcode == SKR_X64_SYSTEM_SSE_MOVE_REGISTER ||
                         opcode == SKR_X64_SYSTEM_SSE_MOVE_LOAD ||
                         opcode == SKR_X64_SYSTEM_SSE_MOVE_STORE;
    const int sse_integer = opcode == SKR_X64_SYSTEM_SSE_INTEGER_REGISTER ||
                            opcode == SKR_X64_SYSTEM_SSE_INTEGER_MEMORY ||
                            opcode == SKR_X64_SYSTEM_SSE_INTEGER_SHIFT_IMMEDIATE;
    const int sse_permute = opcode == SKR_X64_SYSTEM_SSE_PERMUTE_REGISTER ||
                            opcode == SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY;
#endif
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
    const int sse_float = opcode == SKR_X64_SYSTEM_SSE_FLOAT_REGISTER ||
                          opcode == SKR_X64_SYSTEM_SSE_FLOAT_MEMORY;
    const int sse_convert = opcode == SKR_X64_SYSTEM_SSE_CONVERT_REGISTER ||
                            opcode == SKR_X64_SYSTEM_SSE_CONVERT_MEMORY;
#endif
    const int near_jump = opcode == SKR_X64_SYSTEM_JUMP_NEAR_REGISTER ||
                          opcode == SKR_X64_SYSTEM_JUMP_NEAR_MEMORY;
    SkrX64InterruptState arch = interrupt_state(result, cpu);
    if (space->cpl != 0 &&
        (opcode == SKR_X64_SYSTEM_RDMSR || opcode == SKR_X64_SYSTEM_WRMSR))
        return deliver_general_protection(space, cpu, cache, result);
    if (space->cpl == 3) {
        switch (opcode) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        case SKR_X64_SYSTEM_PORT_IN:
        case SKR_X64_SYSTEM_PORT_OUT:
            return handle_user_port_io(space, cpu, cache, result);
        case SKR_X64_SYSTEM_READ_CR0:
        case SKR_X64_SYSTEM_READ_CR2:
        case SKR_X64_SYSTEM_READ_CR3:
        case SKR_X64_SYSTEM_READ_CR4:
        case SKR_X64_SYSTEM_WRITE_CR0:
        case SKR_X64_SYSTEM_WRITE_CR3:
        case SKR_X64_SYSTEM_WRITE_CR4:
        case SKR_X64_SYSTEM_INVLPG:
            /* Check privilege before reading/writing a control register or
             * evaluating INVLPG's address. Instruction fetch has completed;
             * the faulting instruction itself must not retire. */
            return deliver_general_protection(space, cpu, cache, result);
        case SKR_X64_SYSTEM_CLI:
        case SKR_X64_SYSTEM_STI:
        case SKR_X64_SYSTEM_HLT:
            /* This long-mode profile fixes IOPL=0 and does not admit PVI.
             * A forbidden user instruction faults before retirement; let
             * the original guest kernel handle it through its #GP gate. */
            return deliver_general_protection(space, cpu, cache, result);
#endif
        case SKR_X64_SYSTEM_READ_SEGMENT:
        case SKR_X64_SYSTEM_WRITE_DATA_SEGMENT:
        case SKR_X64_SYSTEM_STORE_SEGMENT_MEMORY:
        case SKR_X64_SYSTEM_LOAD_SEGMENT_MEMORY:
        case SKR_X64_SYSTEM_PUSH_SEGMENT:
        case SKR_X64_SYSTEM_POP_SEGMENT:
        case SKR_X64_SYSTEM_LAHF:
        case SKR_X64_SYSTEM_SAHF:
        case SKR_X64_SYSTEM_READ_TR:
        case SKR_X64_SYSTEM_SGDT:
        case SKR_X64_SYSTEM_PUSH_REGISTER:
        case SKR_X64_SYSTEM_PUSH_MEMORY:
        case SKR_X64_SYSTEM_POP_MEMORY:
        case SKR_X64_SYSTEM_POP_REGISTER:
        case SKR_X64_SYSTEM_POP_FLAGS:
        case SKR_X64_SYSTEM_LEAVE:
        case SKR_X64_SYSTEM_PUSH_FLAGS:
        case SKR_X64_SYSTEM_MULTIPLY:
        case SKR_X64_SYSTEM_DIVIDE:
        case SKR_X64_SYSTEM_PUSH_IMMEDIATE:
        case SKR_X64_SYSTEM_CALL_NEAR:
        case SKR_X64_SYSTEM_CALL_NEAR_REGISTER:
        case SKR_X64_SYSTEM_CALL_NEAR_MEMORY:
        case SKR_X64_SYSTEM_RETURN_NEAR:
        case SKR_X64_SYSTEM_JUMP_NEAR_REGISTER:
        case SKR_X64_SYSTEM_JUMP_NEAR_MEMORY:
        case SKR_X64_SYSTEM_MOVE_STRING:
        case SKR_X64_SYSTEM_STORE_STRING:
        case SKR_X64_SYSTEM_COMPARE_STRING:
        case SKR_X64_SYSTEM_SCAN_STRING:
        case SKR_X64_SYSTEM_LOAD_STRING:
        case SKR_X64_SYSTEM_XLAT:
        case SKR_X64_SYSTEM_SYSCALL:
        case SKR_X64_SYSTEM_CPUID:
        case SKR_X64_SYSTEM_RDTSC:
        case SKR_X64_SYSTEM_FNINIT:
        case SKR_X64_SYSTEM_FNCLEX:
        case SKR_X64_SYSTEM_FNSTSW_AX:
        case SKR_X64_SYSTEM_FNSTSW_MEMORY:
        case SKR_X64_SYSTEM_FNSTCW_MEMORY:
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        case SKR_X64_SYSTEM_CLFLUSH_MEMORY:
        case SKR_X64_SYSTEM_LFENCE:
        case SKR_X64_SYSTEM_MFENCE:
        case SKR_X64_SYSTEM_INT3:
        case SKR_X64_SYSTEM_FWAIT:
        case SKR_X64_SYSTEM_FLDCW_MEMORY:
        case SKR_X64_SYSTEM_FNSAVE_MEMORY:
        case SKR_X64_SYSTEM_FRSTOR_MEMORY:
        case SKR_X64_SYSTEM_FNSTENV_MEMORY:
        case SKR_X64_SYSTEM_FLDENV_MEMORY:
        case SKR_X64_SYSTEM_SSE_MOVE_REGISTER:
        case SKR_X64_SYSTEM_SSE_MOVE_LOAD:
        case SKR_X64_SYSTEM_SSE_MOVE_STORE:
        case SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD:
        case SKR_X64_SYSTEM_SSE_INTEGER_REGISTER:
        case SKR_X64_SYSTEM_SSE_INTEGER_MEMORY:
        case SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD:
        case SKR_X64_SYSTEM_SSE_INTEGER_SHIFT_IMMEDIATE:
        case SKR_X64_SYSTEM_SSE_PERMUTE_REGISTER:
        case SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY:
        case SKR_X64_SYSTEM_SSE_PERMUTE_LOCK_UD:
        case SKR_X64_SYSTEM_FLD1:
        case SKR_X64_SYSTEM_FLDZ:
        case SKR_X64_SYSTEM_FCHS:
        case SKR_X64_SYSTEM_FABS:
        case SKR_X64_SYSTEM_FXCH:
        case SKR_X64_SYSTEM_FLD_REGISTER:
        case SKR_X64_SYSTEM_FADD_REGISTER:
        case SKR_X64_SYSTEM_FST_REGISTER:
        case SKR_X64_SYSTEM_FSTP_REGISTER:
        case SKR_X64_SYSTEM_FLD_REAL_MEMORY:
        case SKR_X64_SYSTEM_FST_REAL_MEMORY:
        case SKR_X64_SYSTEM_FXSAVE_MEMORY:
        case SKR_X64_SYSTEM_FXRESTORE64_MEMORY:
        case SKR_X64_SYSTEM_FXRESTORE_MEMORY:
        case SKR_X64_SYSTEM_FXSAVE64_MEMORY:
        case SKR_X64_SYSTEM_LDMXCSR_MEMORY:
        case SKR_X64_SYSTEM_STMXCSR_MEMORY:
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
        case SKR_X64_SYSTEM_X87_ARITHMETIC:
        case SKR_X64_SYSTEM_X87_ARITHMETIC_LOCK_UD:
        case SKR_X64_SYSTEM_X87_CONVERSION:
        case SKR_X64_SYSTEM_X87_REGISTER:
        case SKR_X64_SYSTEM_X87_TRANSFORM:
#endif
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
        case SKR_X64_SYSTEM_SSE_FLOAT_REGISTER:
        case SKR_X64_SYSTEM_SSE_FLOAT_MEMORY:
        case SKR_X64_SYSTEM_SSE_FLOAT_LOCK_UD:
        case SKR_X64_SYSTEM_SSE_CONVERT_REGISTER:
        case SKR_X64_SYSTEM_SSE_CONVERT_MEMORY:
#endif
        case SKR_X64_SYSTEM_VERW_MEMORY:
        case SKR_X64_SYSTEM_FSTP_REAL_MEMORY:
        case SKR_X64_SYSTEM_MOVD_XMM_REGISTER:
        case SKR_X64_SYSTEM_MOVD_XMM_MEMORY:
        case SKR_X64_SYSTEM_PUNPCKLDQ_REGISTER:
        case SKR_X64_SYSTEM_MOVQ_XMM_REGISTER:
        case SKR_X64_SYSTEM_MOVQ_XMM_MEMORY:
        case SKR_X64_SYSTEM_PAND_REGISTER:
        case SKR_X64_SYSTEM_MOVQ_XMM_GPR:
        case SKR_X64_SYSTEM_PUNPCKLQDQ_REGISTER:
        case SKR_X64_SYSTEM_MOVUPS_XMM_STORE:
        case SKR_X64_SYSTEM_MOVDQU_XMM_MEMORY:
        case SKR_X64_SYSTEM_PUNPCKLBW_REGISTER:
        case SKR_X64_SYSTEM_PUNPCKLWD_REGISTER:
        case SKR_X64_SYSTEM_PSHUFD_REGISTER:
        case SKR_X64_SYSTEM_SHUFPS_REGISTER:
        case SKR_X64_SYSTEM_SHUFPD_REGISTER:
        case SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVD_GPR_XMM:
        case SKR_X64_SYSTEM_MOVQ_GPR_XMM:
        case SKR_X64_SYSTEM_MOVAPS_XMM_STORE:
        case SKR_X64_SYSTEM_MOVAPS_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVDQA_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVUPS_XMM_MEMORY:
        case SKR_X64_SYSTEM_PXOR_REGISTER:
        case SKR_X64_SYSTEM_XORPS_XMM_MEMORY:
        case SKR_X64_SYSTEM_ORPS_XMM_MEMORY:
        case SKR_X64_SYSTEM_PCMPEQB_REGISTER:
        case SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY:
        case SKR_X64_SYSTEM_PCMPEQD_REGISTER:
        case SKR_X64_SYSTEM_PADDQ_REGISTER:
        case SKR_X64_SYSTEM_PMOVMSKB_REGISTER:
        case SKR_X64_SYSTEM_MASKMOVDQU:
        case SKR_X64_SYSTEM_MOVLPD_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVHPD_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVHPS_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVLPS_XMM_MEMORY:
        case SKR_X64_SYSTEM_MOVHLPS_REGISTER:
        case SKR_X64_SYSTEM_MOVLHPS_REGISTER:
        case SKR_X64_SYSTEM_PSUBB_REGISTER:
        case SKR_X64_SYSTEM_PSLLDQ_REGISTER:
        case SKR_X64_SYSTEM_MOVDQA_REGISTER:
        case SKR_X64_SYSTEM_PSRLDQ_REGISTER:
        case SKR_X64_SYSTEM_PSLLD_REGISTER:
        case SKR_X64_SYSTEM_PSRLD_REGISTER:
        case SKR_X64_SYSTEM_PSLLQ_REGISTER:
        case SKR_X64_SYSTEM_PSRLQ_REGISTER:
        case SKR_X64_SYSTEM_POR_REGISTER:
        case SKR_X64_SYSTEM_MOVQ_XMM_STORE:
        case SKR_X64_SYSTEM_PMINUB_REGISTER:
        case SKR_X64_SYSTEM_PMINUB_XMM_MEMORY:
        case SKR_X64_SYSTEM_EMMS:
        case SKR_X64_SYSTEM_MOVD_MMX_GPR:
        case SKR_X64_SYSTEM_MOVD_GPR_MMX:
        case SKR_X64_SYSTEM_MOVQ_MMX_REGISTER:
        case SKR_X64_SYSTEM_MMX_LOAD_MEMORY:
        case SKR_X64_SYSTEM_MMX_STORE_MEMORY:
        case SKR_X64_SYSTEM_MMX_ALU_REGISTER:
        case SKR_X64_SYSTEM_MMX_ALU_MEMORY:
        case SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE:
        case SKR_X64_SYSTEM_PMOVMSKB_MMX:
        case SKR_X64_SYSTEM_MOVQ2DQ:
        case SKR_X64_SYSTEM_MOVDQ2Q:
#endif
            break;
        case SKR_X64_SYSTEM_IRETQ:
        case SKR_X64_SYSTEM_WRITE_SS:
        case SKR_X64_SYSTEM_JUMP_FAR:
        case SKR_X64_SYSTEM_RETURN_FAR:
            result->ir_status = USIR_STATUS_UNSUPPORTED;
            return SKR_X64_RUN_UNSUPPORTED_GUEST;
        default:
            return SKR_X64_RUN_PRIVILEGE_FAULT;
        }
    }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    const uint64_t fp_controls = space->paging ? space->paging->cr0_extra_flags : 0;
    if (opcode == SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD ||
        opcode == SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD ||
        opcode == SKR_X64_SYSTEM_SSE_PERMUTE_LOCK_UD)
        return deliver_simd_fault(space, cpu, cache, result, 6u);
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
    if (opcode == SKR_X64_SYSTEM_X87_ARITHMETIC_LOCK_UD)
        return deliver_simd_fault(space, cpu, cache, result, 6u);
#endif
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
    if (opcode == SKR_X64_SYSTEM_SSE_FLOAT_LOCK_UD)
        return deliver_simd_fault(space, cpu, cache, result, 6u);
#endif
    if (mmx) {
        /* MMX uses the x87 task state and does not require CR4.OSFXSR.
         * Architectural exception priority precedes all operand accesses. */
        if (instruction->invalid_mmx_lock || (fp_controls & SKR_X64_CR0_EM))
            return deliver_simd_fault(space, cpu, cache, result, 6u);
        if (fp_controls & SKR_X64_CR0_TS)
            return deliver_x87_fault(space, cpu, cache, result, 7u);
        if (cpu->x87.status & 0x80u)
            return deliver_x87_fault(space, cpu, cache, result, 16u);
    }
    if ((opcode >= SKR_X64_SYSTEM_MOVD_XMM_REGISTER && opcode <= SKR_X64_SYSTEM_MOVQ_XMM_STORE) ||
        opcode == SKR_X64_SYSTEM_MOVQ2DQ || opcode == SKR_X64_SYSTEM_MOVDQ2Q ||
        opcode == SKR_X64_SYSTEM_PMINUB_REGISTER || opcode == SKR_X64_SYSTEM_PMINUB_XMM_MEMORY ||
        opcode == SKR_X64_SYSTEM_MASKMOVDQU ||
        opcode == SKR_X64_SYSTEM_LDMXCSR_MEMORY || opcode == SKR_X64_SYSTEM_STMXCSR_MEMORY || sse_move || sse_integer || sse_permute
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
        || sse_float || sse_convert
#endif
        ) {
        /* #UD precedes #NM, and both precede operand translation or MMIO.
         * This diagnostic subset does not advertise complete SSE/SSE2. */
        if ((fp_controls & SKR_X64_CR0_EM) ||
            !(skr_x64_mmu_read_cr4(space->paging) & SKR_X64_CR4_OSFXSR))
            return deliver_simd_fault(space, cpu, cache, result, 6u);
        if (fp_controls & SKR_X64_CR0_TS)
            return deliver_simd_fault(space, cpu, cache, result, 7u);
    }
    if (opcode == SKR_X64_SYSTEM_FWAIT) {
        if ((fp_controls & (SKR_X64_CR0_MP | SKR_X64_CR0_TS)) ==
            (SKR_X64_CR0_MP | SKR_X64_CR0_TS))
            return deliver_x87_fault(space, cpu, cache, result, 7u);
    } else if (((opcode >= SKR_X64_SYSTEM_FNINIT && opcode <= SKR_X64_SYSTEM_FSTP_REAL_MEMORY) ||
                opcode == SKR_X64_SYSTEM_FXRESTORE_MEMORY ||
                opcode == SKR_X64_SYSTEM_FNSTENV_MEMORY ||
                opcode == SKR_X64_SYSTEM_FLDENV_MEMORY
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
                || opcode == SKR_X64_SYSTEM_X87_ARITHMETIC || opcode == SKR_X64_SYSTEM_X87_CONVERSION
                || opcode == SKR_X64_SYSTEM_X87_REGISTER
                || opcode == SKR_X64_SYSTEM_X87_TRANSFORM
#endif
                ) &&
               (fp_controls & (SKR_X64_CR0_EM | SKR_X64_CR0_TS))) {
        return deliver_x87_fault(space, cpu, cache, result, 7u);
    }
    if (opcode == SKR_X64_SYSTEM_INT3) {
        arch.rip += instruction->length;
        arch.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        result->interrupt_vector = 3u;
        SKR_X64_TLB_DIRTY(space);
        result->interrupt_status = skr_x64_interrupt_enter_breakpoint(
            space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
        if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
            return SKR_X64_RUN_INTERRUPT_FAULT;
        commit_interrupt(&arch, cpu, cache, result);
        cpu->shadow = 0;
        ++result->exception_entries;
        ++result->instructions;
        result->ir_status = USIR_STATUS_OK;
        return SKR_X64_RUN_OK;
    }
#endif
    if (opcode == SKR_X64_SYSTEM_SYSCALL && hosted_system_calls(space, cpu))
        return hosted_system_call(space, cpu, result, arch.rip + instruction->length);
    if (opcode == SKR_X64_SYSTEM_SYSCALL) {
        uint64_t *registers = result->machine.registers;
        result->syscall_status = skr_x64_syscall_enter(
            &cpu->syscall, arch.rip + instruction->length, arch.rflags,
            &arch, &registers[1], &registers[11]);
        if (result->syscall_status != SKR_X64_SYSCALL_OK)
            return SKR_X64_RUN_SYSCALL_FAULT;
        uint64_t defined = result->machine.defined_flags | usir_flags_from_rflags(cpu->syscall.fmask);
        import_rflags(&result->machine, arch.rflags, defined);
        invalidate_all_blocks(cache, result);
        ++result->syscall_entries;
    } else if (opcode == SKR_X64_SYSTEM_SYSRETQ) {
        const uint64_t *registers = result->machine.registers;
        result->syscall_status = skr_x64_syscall_return(
            &cpu->syscall, registers[1], registers[11], SKR_X64_SYSTEM_RFLAGS_MASK, &arch);
        if (result->syscall_status == SKR_X64_SYSCALL_OK && !cpu->idt.gdtr_loaded)
            result->syscall_status = SKR_X64_SYSCALL_INVALID_SELECTORS;
        if (result->syscall_status != SKR_X64_SYSCALL_OK)
            return SKR_X64_RUN_SYSCALL_FAULT;
        import_rflags(&result->machine, arch.rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        /* A validated SYSRETQ enters CPL3, ending the supervisor PF context.
         * The kernel may have scheduled another task while handling a fault;
         * the old entry-stack address cannot identify that task's return. */
        cpu->page_fault_active = 0;
        cpu->page_fault_return_rsp = 0;
        invalidate_all_blocks(cache, result);
        ++result->syscall_returns;
    } else if (opcode == SKR_X64_SYSTEM_IRETQ) {
        uint64_t frame = arch.rsp;
        SKR_X64_TLB_DIRTY(space);
        result->interrupt_status = skr_x64_interrupt_iretq(
            space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
        if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
            return SKR_X64_RUN_INTERRUPT_FAULT;
        if (arch.cs & 3u) {
            /* IRETQ to the outer ring clears unusable selectors without changing FS/GS bases. */
            for (unsigned segment = SKR_X64_SEG_ES; segment <= SKR_X64_SEG_GS; ++segment) {
                if (!(cpu->data_selectors[segment] >> 3) ||
                    (cpu->supervisor_data_segments & (1u << segment)))
                    cpu->data_selectors[segment] = 0;
            }
            cpu->supervisor_data_segments = 0;
        }
        if (cpu->idt.gdtr_loaded) {
            /* The descriptor accessed bit may alias code or a page-table entry. */
            invalidate_all_blocks(cache, result);
        }
        import_rflags(&result->machine, arch.rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        /* A validated outer return ends the supervisor PF context even when
         * the kernel moved the frame from an entry stack to a task stack.
         * Nested supervisor returns still require the original frame. */
        if (cpu->page_fault_active &&
            (frame == cpu->page_fault_return_rsp || (arch.cs & 3u) == 3u)) {
            cpu->page_fault_active = 0;
            cpu->page_fault_return_rsp = 0;
        }
        ++result->interrupt_returns;
    } else {
        if (opcode == SKR_X64_SYSTEM_RDMSR || opcode == SKR_X64_SYSTEM_WRMSR) {
            unsigned previous_nx = space->paging->nx_enabled;
            uint64_t *registers = result->machine.registers;
            if ((uint32_t)registers[1] == SKR_X64_MSR_TSC) {
                if (opcode == SKR_X64_SYSTEM_WRMSR) {
                    const uint64_t value = ((uint64_t)(uint32_t)registers[2] << 32) | (uint32_t)registers[0];
                    const SkrX64TscClock *clock = space->system->tsc_clock;
                    if (clock) {
                        if (!clock->write(clock->context, value)) return SKR_X64_RUN_CLOCK_FAULT;
                        cpu->tsc_base = value;
                        cpu->clock_polls_remaining = 0;
                    } else {
                        /* The retiring WRMSR is the first tick after the requested value. */
                        cpu->tsc_base = value - result->instructions;
                    }
                } else {
                    uint64_t value;
                    if (!read_system_tsc(space, cpu, result, &value)) return SKR_X64_RUN_CLOCK_FAULT;
                    registers[0] = (uint32_t)value;
                    registers[2] = value >> 32;
                }
                result->syscall_status = SKR_X64_SYSCALL_OK;
            } else {
                result->syscall_status = execute_msr(cpu, space,
                    opcode == SKR_X64_SYSTEM_WRMSR, registers);
            }
            if (result->syscall_status != SKR_X64_SYSCALL_OK)
                return deliver_general_protection(space, cpu, cache, result);
            if (space->paging->nx_enabled != previous_nx) {
                invalidate_all_blocks(cache, result);
#if SKR_X64_TLB_ENTRIES
                tlb_flush(space->tlb);
#endif
            }
        } else if (opcode == SKR_X64_SYSTEM_SWAPGS) {
            uint64_t previous_gs = cpu->segment_bases.gs;
            cpu->segment_bases.gs = cpu->segment_bases.kernel_gs;
            cpu->segment_bases.kernel_gs = previous_gs;
        } else if (opcode == SKR_X64_SYSTEM_CPUID) {
            uint64_t *registers = result->machine.registers;
            const uint64_t leaf = registers[0];
            SkrX64CpuidResult identity = skr_x64_cpuid(
                space->paging_capabilities, (uint32_t)leaf, (uint32_t)registers[1]);
            registers[0] = identity.eax;
            registers[3] = identity.ebx;
            registers[1] = identity.ecx;
            registers[2] = identity.edx;
            if ((uint32_t)leaf == 1 && space->system && space->system->advertise_apic)
                registers[2] |= UINT64_C(1) << 9;
#ifdef SKR_X64_VCPU_THREADS
            if ((uint32_t)leaf == 1 && space->system)
                registers[3] |= (uint64_t)space->system->apic_id << 24;
#endif
        } else if (opcode == SKR_X64_SYSTEM_RDTSC) {
            uint64_t value;
            if (!read_system_tsc(space, cpu, result, &value)) return SKR_X64_RUN_CLOCK_FAULT;
            result->machine.registers[0] = (uint32_t)value;
            result->machine.registers[2] = value >> 32;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        } else if (sse_permute) {
            const unsigned operation = instruction->repeat;
            const unsigned source_index = instruction->immediate & 15u;
            const unsigned destination = instruction->register_index;
            const unsigned select = (unsigned)(instruction->immediate >> 8);
            uint8_t source[16] = {0}, value[16];
            if (opcode == SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY) {
                const unsigned width = instruction->width;
                uint64_t address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = (uint8_t)width;
                if (width - 1u <= UINT64_MAX - address && !canonical_span(address, width))
                    return deliver_x87_fault(space, cpu, cache, result,
                        x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
                if (width == 16 && (address & 15u)) return deliver_simd_fault(space, cpu, cache, result, 13u);
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging, .cpl = space->cpl};
                DataStage stage = {0};AccessFault fault = {0};
                if (!stage_data(&checked, address, width, DATA_READ, &stage, &fault))
                    return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);
                read_staged_data(&stage);memcpy(source, stage.bytes, width);
            } else if (operation == SKR_X64_PERMUTE_INSERT_WORD) {
                source[0] = (uint8_t)result->machine.registers[source_index];
                source[1] = (uint8_t)(result->machine.registers[source_index] >> 8);
            } else {
                memcpy(source, cpu->fx.xmm[source_index], sizeof source);
            }
            if (operation == SKR_X64_PERMUTE_EXTRACT_WORD) {
                const unsigned at = 2u * (select & 7u);
                const uint64_t word = (uint64_t)source[at] | ((uint64_t)source[at + 1] << 8);
                result->machine.registers[destination] = word;
                if (destination == 4) arch.rsp = word;
            } else {
                if (operation == SKR_X64_PERMUTE_INSERT_WORD) {
                    memcpy(value, cpu->fx.xmm[destination], sizeof value);
                    memcpy(value + 2u * (select & 7u), source, 2);
                } else if (operation == SKR_X64_PERMUTE_PACKED_SINGLE) {
                    for (unsigned lane = 0; lane < 4; ++lane) {
                        const uint8_t *input = lane < 2 ? cpu->fx.xmm[destination] : source;
                        memcpy(value + 4u * lane, input + 4u * ((select >> (2u * lane)) & 3u), 4);
                    }
                } else {
                    const unsigned lane_bytes = operation == SKR_X64_PERMUTE_DWORDS ? 4 : 2;
                    const unsigned start = operation == SKR_X64_PERMUTE_HIGH_WORDS ? 8 : 0;
                    /* The unshuffled half comes from the source, not the old destination. */
                    memcpy(value, source, sizeof value);
                    for (unsigned lane = 0; lane < 4; ++lane)
                        memcpy(value + start + lane * lane_bytes,
                               source + start + ((select >> (2u * lane)) & 3u) * lane_bytes, lane_bytes);
                }
                memcpy(cpu->fx.xmm[destination], value, sizeof value);
            }
        } else if (sse_integer) {
            uint8_t source[16] = {0}, value[16];
            const unsigned operation = (unsigned)(instruction->immediate >> 8);
            if (opcode == SKR_X64_SYSTEM_SSE_INTEGER_SHIFT_IMMEDIATE) {
                source[0] = (uint8_t)instruction->immediate;
            } else if (opcode == SKR_X64_SYSTEM_SSE_INTEGER_MEMORY) {
                uint64_t address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = 16;
                if (15u <= UINT64_MAX - address && !canonical_span(address, 16))
                    return deliver_x87_fault(space, cpu, cache, result,
                        x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
                if (address & 15u) return deliver_simd_fault(space, cpu, cache, result, 13u);
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                              .cpl = space->cpl};
                DataStage stage = {0};AccessFault fault = {0};
                if (!stage_data(&checked, address, 16, DATA_READ, &stage, &fault))
                    return report_access_fault(result, &fault, 16, SKR_X64_RUN_MEMORY_FAULT);
                read_staged_data(&stage);memcpy(source, stage.bytes, sizeof source);
            } else {
                memcpy(source, cpu->fx.xmm[instruction->immediate & 15u], sizeof source);
            }
            const uint8_t *destination = cpu->fx.xmm[instruction->register_index];
            const uint64_t left[2] = {load_qword(destination), load_qword(destination + 8)};
            const uint64_t right[2] = {load_qword(source), load_qword(source + 8)};
            uint64_t packed[2];
            if (!skr_x64_sse_integer(operation, left, right, packed)) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            for (unsigned byte = 0; byte < sizeof value; ++byte)
                value[byte] = (uint8_t)(packed[byte / 8] >> (8u * (byte % 8)));
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (sse_move) {
            const unsigned width = instruction->width;
            uint8_t value[16] = {0};
            if (opcode == SKR_X64_SYSTEM_SSE_MOVE_REGISTER) {
                /* Scalar register moves merge the upper destination lanes;
                 * scalar memory loads instead clear all other XMM bits. */
                memcpy(value, cpu->fx.xmm[instruction->register_index], sizeof value);
                memcpy(value, cpu->fx.xmm[instruction->immediate], width);
            } else {
                const int store = opcode == SKR_X64_SYSTEM_SSE_MOVE_STORE;
                uint64_t address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = (uint8_t)width;
                if (width - 1u <= UINT64_MAX - address && !canonical_span(address, width))
                    return deliver_x87_fault(space, cpu, cache, result,
                        x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
                if (instruction->alignment && (address & (instruction->alignment - 1u)))
                    return deliver_simd_fault(space, cpu, cache, result, 13u);
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                              .cpl = space->cpl};
                DataStage stage = {0};AccessFault fault = {0};
                if (!stage_data(&checked, address, width, store ? DATA_WRITE : DATA_READ, &stage, &fault))
                    return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);
                if (store) {
                    /* MOVNTDQ's cache policy is a hint. This single-vCPU
                     * RAM backend uses the same completed store; guest
                     * SFENCE/MFENCE retain the conservative host barrier. */
                    const unsigned offset = width == 8 && instruction->immediate == 8 ? 8 : 0;
                    memcpy(stage.bytes, cpu->fx.xmm[instruction->register_index] + offset, width);
                    write_staged_data(&stage);invalidate_all_blocks(cache, result);
                } else {
                    read_staged_data(&stage);memcpy(value, stage.bytes, width);
                }
            }
            if (opcode != SKR_X64_SYSTEM_SSE_MOVE_STORE)
                memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
        } else if (sse_convert) {
            const uint32_t mxcsr = cpu->fx.mxcsr;
            if ((mxcsr & ~0xffffu)
#ifndef SKR_DIAGNOSTIC_SSE_UNMASKED
                || (mxcsr & 0x1f80u) != 0x1f80u
#endif
                ) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            const SkrX86FloatConversion conversion = (SkrX86FloatConversion)(instruction->immediate >> 8);
            const int packed = (instruction->immediate & 0x80u) != 0;
            const unsigned lane_count = packed ? 16u / (instruction->width > instruction->repeat ?
                instruction->width : instruction->repeat) : 1;
            const unsigned operand_bytes = instruction->width * lane_count;
            const int integer_source = !packed && conversion <= SKR_X86_CONVERT_I64_F64;
            const int integer_destination = !packed && conversion >= SKR_X86_CONVERT_F32_I32 &&
                                            conversion <= SKR_X86_CONVERT_TRUNC_F64_I64;
            const unsigned source_index = instruction->immediate & 15u;
            const unsigned destination = instruction->register_index;
            const int memory = opcode == SKR_X64_SYSTEM_SSE_CONVERT_MEMORY;
            DataStage stage = {0};
            uint8_t source[16] = {0}, value[16] = {0};
            if (!packed) memcpy(value, cpu->fx.xmm[destination], sizeof value);
            if (memory) {
                uint64_t address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = (uint8_t)operand_bytes;
                /* Preserve wrapped-span refusal. For admitted spans the
                 * mandatory SIMD alignment fault precedes #SS canonicality. */
                if (operand_bytes - 1u <= UINT64_MAX - address) {
                    if (operand_bytes == 16 && (address & 15u))
                        return deliver_simd_fault(space, cpu, cache, result, 13u);
                    if (!canonical_span(address, operand_bytes))
                        return deliver_x87_fault(space, cpu, cache, result,
                            x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
                }
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging, .cpl = space->cpl};
                AccessFault fault = {0};
                if (!stage_data(&checked, address, operand_bytes, DATA_READ, &stage, &fault))
                    return report_access_fault(result, &fault, (uint8_t)operand_bytes, SKR_X64_RUN_MEMORY_FAULT);
                copy_staged_data(&stage, 1);
                memcpy(source, stage.bytes, operand_bytes);
            } else if (integer_source) {
                for (unsigned byte = 0; byte < instruction->width; ++byte)
                    source[byte] = (uint8_t)(result->machine.registers[source_index] >> (8u * byte));
            } else {
                memcpy(source, cpu->fx.xmm[source_index], operand_bytes);
            }
            uint32_t exceptions = 0;
            for (unsigned lane = 0; lane < lane_count; ++lane) {
                uint64_t input = 0;
                for (unsigned byte = 0; byte < instruction->width; ++byte)
                    input |= (uint64_t)source[lane * instruction->width + byte] << (8u * byte);
                SkrX86FloatResult converted;
                if (skr_x86_float_convert(conversion, input, mxcsr, &converted) != SKR_X86_FLOAT_OK) {
                    result->ir_status = USIR_STATUS_UNSUPPORTED;
                    return SKR_X64_RUN_UNSUPPORTED_GUEST;
                }
                exceptions |= converted.exceptions;
                for (unsigned byte = 0; byte < instruction->repeat; ++byte)
                    value[lane * instruction->repeat + byte] = (uint8_t)(converted.bits >> (8u * byte));
            }
            if (memory) skr_x64_mmu_apply_ad(&stage.updates);
#ifdef SKR_DIAGNOSTIC_SSE_UNMASKED
            const uint32_t unmasked = exceptions & ~(mxcsr >> 7) & 0x3fu;
            if (unmasked & 7u) exceptions &= 7u;
            cpu->fx.mxcsr = mxcsr | exceptions;
            if (unmasked)
                return deliver_simd_fault(space, cpu, cache, result,
                    skr_x64_mmu_read_cr4(space->paging) & SKR_X64_CR4_OSXMMEXCPT ? 19u : 6u);
#else
            cpu->fx.mxcsr = mxcsr | exceptions;
#endif
            if (integer_destination) {
                const uint64_t integer = instruction->repeat == 4 ? (uint32_t)load_qword(value) : load_qword(value);
                result->machine.registers[destination] = integer;
                if (destination == 4) arch.rsp = integer;
            } else {
                memcpy(cpu->fx.xmm[destination], value, sizeof value);
            }
        } else if (sse_float) {
            /* Stage every arithmetic lane before committing the destination.
             * The masked profile refuses unmasked arithmetic except the
             * reciprocal operations, which cannot raise SIMD FP exceptions. */
            const uint32_t mxcsr = cpu->fx.mxcsr;
            const SkrX86FloatOperation operation =
                (SkrX86FloatOperation)(instruction->immediate >> 8);
            if ((mxcsr & ~0xffffu)
#ifndef SKR_DIAGNOSTIC_SSE_UNMASKED
                || ((mxcsr & 0x1f80u) != 0x1f80u &&
                    operation != SKR_X86_FLOAT_RECIPROCAL &&
                    operation != SKR_X86_FLOAT_RECIPROCAL_SQRT)
#endif
                ) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            const unsigned lane_bytes = instruction->width;
            const unsigned operand_bytes = instruction->repeat ? lane_bytes : 16;
            const int compare_flags = operation == SKR_X86_FLOAT_COMI || operation == SKR_X86_FLOAT_UCOMI;
            uint8_t source[16] = {0}, value[16];
            memcpy(value, cpu->fx.xmm[instruction->register_index], sizeof value);
            DataStage stage = {0};
            const int memory = opcode == SKR_X64_SYSTEM_SSE_FLOAT_MEMORY;
            if (memory) {
                uint64_t address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = (uint8_t)operand_bytes;
                /* As for conversions, check alignment before canonicality;
                 * neither fault may reach operand translation or SoftFloat. */
                if (operand_bytes - 1u <= UINT64_MAX - address) {
                    if (operand_bytes == 16 && (address & 15u))
                        return deliver_simd_fault(space, cpu, cache, result, 13u);
                    if (!canonical_span(address, operand_bytes))
                        return deliver_x87_fault(space, cpu, cache, result,
                            x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
                }
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                              .cpl = space->cpl};
                AccessFault fault = {0};
                if (!stage_data(&checked, address, operand_bytes, DATA_READ, &stage, &fault))
                    return report_access_fault(result, &fault, (uint8_t)operand_bytes,
                                               SKR_X64_RUN_MEMORY_FAULT);
                /* A guest operand may alias its page-table entry. Observe the
                 * staged A bits without writing them until all lanes succeed. */
                copy_staged_data(&stage, 1);
                memcpy(source, stage.bytes, operand_bytes);
            } else {
                memcpy(source, cpu->fx.xmm[instruction->immediate & 15u], sizeof source);
            }
            uint32_t exceptions = 0;
            for (unsigned offset = 0; offset < operand_bytes; offset += lane_bytes) {
                uint64_t left = 0, right = 0;
                for (unsigned byte = 0; byte < lane_bytes; ++byte) {
                    left |= (uint64_t)value[offset + byte] << (8u * byte);
                    right |= (uint64_t)source[offset + byte] << (8u * byte);
                }
                if (operation == SKR_X86_FLOAT_SQRT || operation == SKR_X86_FLOAT_RECIPROCAL ||
                    operation == SKR_X86_FLOAT_RECIPROCAL_SQRT) left = right;
                SkrX86FloatResult lane;
                const SkrX86FloatStatus status = lane_bytes == 4 ?
#ifdef SKR_DIAGNOSTIC_SSE_UNMASKED
                    skr_x86_float32_mxcsr(operation, (uint32_t)left, (uint32_t)right, mxcsr, &lane) :
                    skr_x86_float64_mxcsr(operation, left, right, mxcsr, &lane);
#else
                    skr_x86_float32_masked(operation, (uint32_t)left, (uint32_t)right, mxcsr, &lane) :
                    skr_x86_float64_masked(operation, left, right, mxcsr, &lane);
#endif
                if (status != SKR_X86_FLOAT_OK) {
                    result->ir_status = USIR_STATUS_UNSUPPORTED;
                    return SKR_X64_RUN_UNSUPPORTED_GUEST;
                }
                for (unsigned byte = 0; byte < lane_bytes; ++byte)
                    value[offset + byte] = (uint8_t)(lane.bits >> (8u * byte));
                exceptions |= lane.exceptions;
            }
            if (memory) skr_x64_mmu_apply_ad(&stage.updates);
#ifdef SKR_DIAGNOSTIC_SSE_UNMASKED
            const uint32_t unmasked = exceptions & ~(mxcsr >> 7) & 0x3fu;
            /* An unmasked pre-computation exception suppresses new post-
             * computation flags from every lane, including masked lanes.
             * Preserve old sticky flags and all XMM bytes on either fault. */
            if (unmasked & 7u) exceptions &= 7u;
            cpu->fx.mxcsr = mxcsr | exceptions;
            if (unmasked)
                return deliver_simd_fault(space, cpu, cache, result,
                    skr_x64_mmu_read_cr4(space->paging) & SKR_X64_CR4_OSXMMEXCPT ? 19u : 6u);
#else
            cpu->fx.mxcsr = mxcsr | exceptions;
#endif
            if (compare_flags) {
                arch.rflags = (arch.rflags & ~UINT64_C(0x8d5)) | (load_qword(value) & 0x45u);
                import_rflags(&result->machine, arch.rflags,
                    result->machine.defined_flags | usir_flags_from_rflags(UINT64_C(0x8d5)));
            } else {
                memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
            }
#endif
        } else if (mmx) {
            SkrX64X87Environment *fp = &cpu->x87;
            const unsigned width = instruction->width;
            const unsigned target = instruction->register_index;
            uint64_t value = 0;
            if (opcode == SKR_X64_SYSTEM_MMX_ALU_REGISTER) {
                value = load_qword(fp->physical_registers[instruction->immediate & 7u]);
            } else if (opcode == SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE) {
                value = instruction->immediate & 0xffu;
            } else if (opcode == SKR_X64_SYSTEM_MOVD_MMX_GPR) {
                value = result->machine.registers[instruction->immediate];
                if (width == 4) value = (uint32_t)value;
            } else if (opcode == SKR_X64_SYSTEM_MOVQ_MMX_REGISTER) {
                value = load_qword(fp->physical_registers[instruction->immediate]);
            } else if (opcode == SKR_X64_SYSTEM_PMOVMSKB_MMX) {
                for (unsigned byte = 0; byte < 8; ++byte)
                    value |= (uint64_t)(fp->physical_registers[instruction->immediate][byte] >> 7) << byte;
                result->machine.registers[target] = value;
                if (target == 4) arch.rsp = value;
            } else if (opcode == SKR_X64_SYSTEM_MOVDQ2Q) {
                value = load_qword(cpu->fx.xmm[instruction->immediate]);
            } else if (opcode == SKR_X64_SYSTEM_MOVQ2DQ) {
                uint8_t wide[16] = {0};
                memcpy(wide, fp->physical_registers[instruction->immediate], 8);
                memcpy(cpu->fx.xmm[target], wide, sizeof wide);
            } else if (opcode == SKR_X64_SYSTEM_MOVD_GPR_MMX) {
                value = load_qword(fp->physical_registers[target]);
                if (width == 4) value = (uint32_t)value;
                result->machine.registers[instruction->immediate] = value;
                if (instruction->immediate == 4) arch.rsp = value;
            } else if (opcode == SKR_X64_SYSTEM_MMX_LOAD_MEMORY ||
                       opcode == SKR_X64_SYSTEM_MMX_STORE_MEMORY ||
                       opcode == SKR_X64_SYSTEM_MMX_ALU_MEMORY) {
                const int store = opcode == SKR_X64_SYSTEM_MMX_STORE_MEMORY;
                uint64_t address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = (uint8_t)width;
                /* Effective-address wrapping precedes FS/GS addition. Check
                 * the whole linear span before operand page walks or MMIO. */
                /* The prepared memory layer still refuses 64-bit wrap. Do
                 * not misclassify that boundary as a noncanonical #GP/#SS. */
                if (width - 1u <= UINT64_MAX - address && !canonical_span(address, width))
                    return deliver_x87_fault(space, cpu, cache, result,
                        x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                              .cpl = space->cpl};
                DataStage stage = {0};
                AccessFault fault = {0};
                if (!stage_data(&checked, address, width, store ? DATA_WRITE : DATA_READ,
                                &stage, &fault))
                    return report_access_fault(result, &fault, (uint8_t)width,
                                               SKR_X64_RUN_MEMORY_FAULT);
                if (store) {
                    memcpy(stage.bytes, fp->physical_registers[target], width);
                    write_staged_data(&stage);
                    invalidate_all_blocks(cache, result);
                } else {
                    read_staged_data(&stage);
                    for (unsigned byte = 0; byte < width; ++byte)
                        value |= (uint64_t)stage.bytes[byte] << (8u * byte);
                }
            }
            if (opcode == SKR_X64_SYSTEM_MMX_ALU_REGISTER ||
                opcode == SKR_X64_SYSTEM_MMX_ALU_MEMORY ||
                opcode == SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE) {
                uint64_t next;
                if (!skr_x64_mmx_alu((unsigned)(instruction->immediate >> 8),
                                    load_qword(fp->physical_registers[target]), value, &next))
                    return SKR_X64_RUN_UNSUPPORTED_GUEST;
                value = next;
            }
            if (opcode == SKR_X64_SYSTEM_MMX_ALU_REGISTER ||
                opcode == SKR_X64_SYSTEM_MMX_ALU_MEMORY ||
                opcode == SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE ||
                opcode == SKR_X64_SYSTEM_MOVD_MMX_GPR ||
                opcode == SKR_X64_SYSTEM_MOVQ_MMX_REGISTER ||
                opcode == SKR_X64_SYSTEM_MOVDQ2Q ||
                opcode == SKR_X64_SYSTEM_MMX_LOAD_MEMORY) {
                for (unsigned byte = 0; byte < 8; ++byte)
                    fp->physical_registers[target][byte] = (uint8_t)(value >> (8u * byte));
                fp->physical_registers[target][8] = fp->physical_registers[target][9] = 0xff;
            }
            /* Commit the shared MMX/x87 protocol only after successful RAM
             * staging and access. Physical register selection ignores TOP. */
            fp->tag = opcode == SKR_X64_SYSTEM_EMMS ? 0xffff : 0;
            fp->status &= (uint16_t)~0x3800u;
        } else if (opcode == SKR_X64_SYSTEM_MOVD_XMM_REGISTER ||
                   opcode == SKR_X64_SYSTEM_MOVQ_XMM_GPR) {
            uint8_t value[16] = {0};
            const uint64_t low = result->machine.registers[instruction->immediate];
            const unsigned width = opcode == SKR_X64_SYSTEM_MOVQ_XMM_GPR ? 8 : 4;
            for (unsigned i = 0; i < width; ++i) value[i] = (uint8_t)(low >> (8u * i));
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_MOVQ_XMM_REGISTER) {
            uint8_t value[16] = {0};
            memcpy(value, cpu->fx.xmm[instruction->immediate], 8);
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_MOVQ_GPR_XMM ||
                   opcode == SKR_X64_SYSTEM_MOVD_GPR_XMM) {
            const uint64_t low = load_qword(cpu->fx.xmm[instruction->register_index]);
            /* A 32-bit GPR destination zero-extends to the full 64-bit register. */
            const uint64_t value = opcode == SKR_X64_SYSTEM_MOVD_GPR_XMM ? (uint32_t)low : low;
            result->machine.registers[instruction->immediate] = value;
            if (instruction->immediate == 4) arch.rsp = value;
        } else if (opcode == SKR_X64_SYSTEM_PAND_REGISTER) {
            for (unsigned i = 0; i < 16; ++i)
                cpu->fx.xmm[instruction->register_index][i] &= cpu->fx.xmm[instruction->immediate][i];
        } else if (opcode == SKR_X64_SYSTEM_PXOR_REGISTER) {
            for (unsigned i = 0; i < 16; ++i)
                cpu->fx.xmm[instruction->register_index][i] ^= cpu->fx.xmm[instruction->immediate][i];
        } else if (opcode == SKR_X64_SYSTEM_POR_REGISTER) {
            for (unsigned i = 0; i < 16; ++i)
                cpu->fx.xmm[instruction->register_index][i] |= cpu->fx.xmm[instruction->immediate][i];
        } else if (opcode == SKR_X64_SYSTEM_MOVDQA_REGISTER) {
            uint8_t value[16];
            memcpy(value, cpu->fx.xmm[instruction->immediate], sizeof value);
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_MOVHLPS_REGISTER ||
                   opcode == SKR_X64_SYSTEM_MOVLHPS_REGISTER) {
            /* Opposite halves never overlap, including when src == dst. */
            const unsigned dst = opcode == SKR_X64_SYSTEM_MOVLHPS_REGISTER ? 8u : 0u;
            memcpy(cpu->fx.xmm[instruction->register_index] + dst,
                   cpu->fx.xmm[instruction->immediate] + (8u - dst), 8);
        } else if (opcode == SKR_X64_SYSTEM_PMINUB_REGISTER) {
            uint8_t *destination = cpu->fx.xmm[instruction->register_index];
            const uint8_t *source = cpu->fx.xmm[instruction->immediate];
            for (unsigned i = 0; i < 16; ++i)
                if (source[i] < destination[i]) destination[i] = source[i];
        } else if (opcode == SKR_X64_SYSTEM_PCMPEQB_REGISTER) {
            for (unsigned i = 0; i < 16; ++i)
                cpu->fx.xmm[instruction->register_index][i] =
                    cpu->fx.xmm[instruction->register_index][i] == cpu->fx.xmm[instruction->immediate][i] ? 0xff : 0;
        } else if (opcode == SKR_X64_SYSTEM_PCMPEQD_REGISTER) {
            uint8_t value[16];
            const uint8_t *destination = cpu->fx.xmm[instruction->register_index];
            const uint8_t *source = cpu->fx.xmm[instruction->immediate];
            for (unsigned at = 0; at < sizeof value; at += 4)
                memset(value + at, memcmp(destination + at, source + at, 4) == 0 ? 0xff : 0, 4);
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_PADDQ_REGISTER) {
            uint8_t value[16];
            for (unsigned at = 0; at < sizeof value; at += 8) {
                /* Unsigned addition wraps separately in each 64-bit lane. */
                const uint64_t sum = load_qword(cpu->fx.xmm[instruction->register_index] + at) +
                                     load_qword(cpu->fx.xmm[instruction->immediate] + at);
                for (unsigned i = 0; i < 8; ++i) value[at + i] = (uint8_t)(sum >> (8u * i));
            }
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_PMOVMSKB_REGISTER) {
            const unsigned width = instruction->width ? instruction->width : 1;
            uint32_t mask = 0;
            for (unsigned i = 0; i < 16u / width; ++i)
                mask |= (uint32_t)(cpu->fx.xmm[instruction->immediate][(i + 1u) * width - 1u] >> 7) << i;
            result->machine.registers[instruction->register_index] = mask;
            if (instruction->register_index == 4) arch.rsp = mask;
        } else if (opcode == SKR_X64_SYSTEM_MASKMOVDQU) {
            const uint8_t *data = cpu->fx.xmm[instruction->register_index];
            const uint8_t *mask = cpu->fx.xmm[instruction->immediate];
            unsigned selected = 0;
            for (unsigned i = 0; i < 16; ++i) selected |= mask[i] >> 7;
            /* With no byte selected nothing is read, written or faulted on. */
            if (selected) {
                const uint64_t address = result->machine.registers[7];
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                              .cpl = space->cpl};
                DataStage stage = {0};
                AccessFault fault = {0};
                result->memory_address = address;
                result->memory_width = 16;
                if (!stage_data(&checked, address, 16, DATA_READ_MODIFY_WRITE, &stage, &fault))
                    return report_access_fault(result, &fault, 16, SKR_X64_RUN_MEMORY_FAULT);
                read_staged_data(&stage);
                for (unsigned i = 0; i < 16; ++i)
                    if (mask[i] & 0x80u) stage.bytes[i] = data[i];
                write_staged_data(&stage);
                invalidate_all_blocks(cache, result);
            }
        } else if (opcode == SKR_X64_SYSTEM_PSUBB_REGISTER) {
            for (unsigned i = 0; i < 16; ++i)
                cpu->fx.xmm[instruction->register_index][i] = (uint8_t)
                    (cpu->fx.xmm[instruction->register_index][i] - cpu->fx.xmm[instruction->immediate][i]);
        } else if (opcode == SKR_X64_SYSTEM_PSLLD_REGISTER || opcode == SKR_X64_SYSTEM_PSRLD_REGISTER) {
            uint8_t value[16] = {0};
            const unsigned count = (unsigned)instruction->immediate;
            if (count < 32) {
                for (unsigned at = 0; at < sizeof value; at += 4) {
                    uint32_t word = 0;
                    for (unsigned i = 0; i < 4; ++i)
                        word |= (uint32_t)cpu->fx.xmm[instruction->register_index][at + i] << (8u * i);
                    word = opcode == SKR_X64_SYSTEM_PSLLD_REGISTER ? word << count : word >> count;
                    for (unsigned i = 0; i < 4; ++i) value[at + i] = (uint8_t)(word >> (8u * i));
                }
            }
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_PSLLQ_REGISTER || opcode == SKR_X64_SYSTEM_PSRLQ_REGISTER) {
            uint8_t value[16] = {0};
            const unsigned count = (unsigned)instruction->immediate;
            if (count < 64) {
                for (unsigned at = 0; at < sizeof value; at += 8) {
                    uint64_t word = load_qword(cpu->fx.xmm[instruction->register_index] + at);
                    word = opcode == SKR_X64_SYSTEM_PSLLQ_REGISTER ? word << count : word >> count;
                    for (unsigned i = 0; i < 8; ++i) value[at + i] = (uint8_t)(word >> (8u * i));
                }
            }
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_PSLLDQ_REGISTER || opcode == SKR_X64_SYSTEM_PSRLDQ_REGISTER) {
            uint8_t value[16] = {0};
            const unsigned count = (unsigned)instruction->immediate;
            if (count < sizeof value) {
                const unsigned left = opcode == SKR_X64_SYSTEM_PSLLDQ_REGISTER;
                memcpy(value + (left ? count : 0),
                       cpu->fx.xmm[instruction->register_index] + (left ? 0 : count), sizeof value - count);
            }
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_SHUFPD_REGISTER) {
            uint8_t value[16];
            const unsigned select = (unsigned)(instruction->immediate >> 8);
            /* Read both old operands before committing, including dst == src.
             * Only imm8[1:0] selects lanes; the remaining six bits are ignored.
             * Copy payload bytes without host floating-point operations. */
            memcpy(value, cpu->fx.xmm[instruction->register_index] + 8 * (select & 1u), 8);
            memcpy(value + 8, cpu->fx.xmm[instruction->immediate & 15u] +
                   8 * ((select >> 1) & 1u), 8);
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_PSHUFD_REGISTER || opcode == SKR_X64_SYSTEM_SHUFPS_REGISTER) {
            uint8_t value[16];
            const uint8_t *source = cpu->fx.xmm[instruction->immediate & 15u];
            const unsigned select = (unsigned)(instruction->immediate >> 8);
            for (unsigned lane = 0; lane < 4; ++lane) {
                const uint8_t *input = opcode == SKR_X64_SYSTEM_SHUFPS_REGISTER && lane < 2 ?
                                       cpu->fx.xmm[instruction->register_index] : source;
                memcpy(value + 4 * lane, input + 4 * ((select >> (2 * lane)) & 3u), 4);
            }
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_PUNPCKLBW_REGISTER ||
                   opcode == SKR_X64_SYSTEM_PUNPCKLWD_REGISTER ||
                   opcode == SKR_X64_SYSTEM_PUNPCKLDQ_REGISTER ||
                   opcode == SKR_X64_SYSTEM_PUNPCKLQDQ_REGISTER) {
            uint8_t value[16];
            const uint8_t *destination = cpu->fx.xmm[instruction->register_index];
            const uint8_t *source = cpu->fx.xmm[instruction->immediate];
            /* Read both old low halves before writing, including dst == src. */
            const unsigned width = opcode == SKR_X64_SYSTEM_PUNPCKLBW_REGISTER ? 1 :
                                   opcode == SKR_X64_SYSTEM_PUNPCKLWD_REGISTER ? 2 :
                                   opcode == SKR_X64_SYSTEM_PUNPCKLDQ_REGISTER ? 4 : 8;
            for (unsigned at = 0; at < 8; at += width) {
                memcpy(value + 2 * at, destination + at, width);
                memcpy(value + 2 * at + width, source + at, width);
            }
            memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
        } else if (opcode == SKR_X64_SYSTEM_MOVD_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVQ_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVDQU_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVDQA_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVAPS_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_PMINUB_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_XORPS_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_ORPS_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVUPS_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVLPD_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVHPD_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVHPS_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVLPS_XMM_MEMORY ||
                   opcode == SKR_X64_SYSTEM_MOVAPS_XMM_STORE ||
                   opcode == SKR_X64_SYSTEM_MOVUPS_XMM_STORE ||
                   opcode == SKR_X64_SYSTEM_MOVQ_XMM_STORE) {
            const int store = opcode == SKR_X64_SYSTEM_MOVQ_XMM_STORE ||
                              opcode == SKR_X64_SYSTEM_MOVUPS_XMM_STORE ||
                              opcode == SKR_X64_SYSTEM_MOVAPS_XMM_STORE;
            const uint8_t width = opcode == SKR_X64_SYSTEM_MOVD_XMM_MEMORY ? 4 :
                                  (opcode == SKR_X64_SYSTEM_MOVUPS_XMM_STORE ||
                                   opcode == SKR_X64_SYSTEM_MOVAPS_XMM_STORE ||
                                   opcode == SKR_X64_SYSTEM_MOVDQA_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_MOVAPS_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_PMINUB_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_XORPS_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_ORPS_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_MOVUPS_XMM_MEMORY ||
                                   opcode == SKR_X64_SYSTEM_MOVDQU_XMM_MEMORY) ? sizeof cpu->fx.xmm[0] : 8;
            const uint64_t address = system_address(cpu, instruction, &result->machine);
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                          .cpl = space->cpl};
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = width;
            /* Keep the established fail-closed policy for noncanonical
             * operands, including implicit SS bases. Add only alignment #GP. */
            if ((opcode == SKR_X64_SYSTEM_MOVAPS_XMM_STORE ||
                 opcode == SKR_X64_SYSTEM_MOVAPS_XMM_MEMORY ||
                 opcode == SKR_X64_SYSTEM_MOVDQA_XMM_MEMORY ||
                 opcode == SKR_X64_SYSTEM_XORPS_XMM_MEMORY ||
                 opcode == SKR_X64_SYSTEM_ORPS_XMM_MEMORY ||
                 opcode == SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY ||
                 opcode == SKR_X64_SYSTEM_PMINUB_XMM_MEMORY ||
                 opcode == SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY) &&
                canonical_span(address, width) && (address & 15u))
                return deliver_simd_fault(space, cpu, cache, result, 13u);
            if (!stage_data(&checked, address, width, store ? DATA_WRITE : DATA_READ, &stage, &fault))
                return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);
            if (store) {
                memcpy(stage.bytes, cpu->fx.xmm[instruction->register_index], width);
                write_staged_data(&stage);
                invalidate_all_blocks(cache, result);
            } else {
                uint8_t value[16] = {0};
                const int high_half = opcode == SKR_X64_SYSTEM_MOVHPD_XMM_MEMORY ||
                                      opcode == SKR_X64_SYSTEM_MOVHPS_XMM_MEMORY;
                if (opcode == SKR_X64_SYSTEM_MOVLPD_XMM_MEMORY ||
                    opcode == SKR_X64_SYSTEM_MOVLPS_XMM_MEMORY || high_half)
                    memcpy(value, cpu->fx.xmm[instruction->register_index], sizeof value);
                read_staged_data(&stage);
                if (opcode == SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY) {
                    const unsigned select = (unsigned)(instruction->immediate >> 8);
                    memcpy(value, cpu->fx.xmm[instruction->register_index] + 8 * (select & 1u), 8);
                    memcpy(value + 8, stage.bytes + 8 * ((select >> 1) & 1u), 8);
                } else if (opcode == SKR_X64_SYSTEM_PMINUB_XMM_MEMORY) {
                    for (unsigned i = 0; i < sizeof value; ++i) {
                        const uint8_t old = cpu->fx.xmm[instruction->register_index][i];
                        value[i] = old < stage.bytes[i] ? old : stage.bytes[i];
                    }
                } else if (opcode == SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY) {
                    for (unsigned i = 0; i < sizeof value; ++i)
                        value[i] = cpu->fx.xmm[instruction->register_index][i] == stage.bytes[i] ? 0xff : 0;
                } else if (opcode == SKR_X64_SYSTEM_XORPS_XMM_MEMORY) {
                    for (unsigned i = 0; i < sizeof value; ++i)
                        value[i] = cpu->fx.xmm[instruction->register_index][i] ^ stage.bytes[i];
                } else if (opcode == SKR_X64_SYSTEM_ORPS_XMM_MEMORY) {
                    for (unsigned i = 0; i < sizeof value; ++i)
                        value[i] = cpu->fx.xmm[instruction->register_index][i] | stage.bytes[i];
                } else {
                    memcpy(value + (high_half ? 8 : 0), stage.bytes, width);
                }
                memcpy(cpu->fx.xmm[instruction->register_index], value, sizeof value);
            }
        } else if (opcode == SKR_X64_SYSTEM_FNINIT) {
            /* Initialize metadata without erasing payloads of newly empty registers. */
            uint8_t payload[8][10];
            memcpy(payload, cpu->x87.physical_registers, sizeof payload);
            cpu->x87 = (SkrX64X87Environment){.control = 0x037f, .tag = 0xffff, .initialized = 1};
            memcpy(cpu->x87.physical_registers, payload, sizeof payload);
            cpu->fx.ip_high = cpu->fx.operand_high = 0;
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
        } else if (opcode == SKR_X64_SYSTEM_X87_TRANSFORM) {
            SkrX64X87Environment *x87 = &cpu->x87;
            if (x87->status & 0x80u)
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            const unsigned modrm = (unsigned)instruction->immediate & 0xffu;
            const unsigned extract = modrm == 0xf4u;
            const unsigned remainder = modrm == 0xf5u || modrm == 0xf8u;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned other = (top + 1u) & 7u, destination = (top + 7u) & 7u;
            const unsigned top_empty = ((x87->tag >> (2u * top)) & 3u) == 3u;
            const unsigned other_empty = ((x87->tag >> (2u * other)) & 3u) == 3u;
            const unsigned full = ((x87->tag >> (2u * destination)) & 3u) != 3u;
            const unsigned stack_fault = top_empty || (extract ? full : other_empty);
            const SkrX87Ext80 indefinite = {UINT64_C(0xc000000000000000),0xffff};
            SkrX87Ext80Result numeric = {indefinite, 1, 0};
            SkrX87ExtractResult separated = {indefinite, indefinite, 1};
            SkrX87RemainderResult reduced = {indefinite, 1, 0, 0, 0};
            if (!stack_fault) {
                const SkrX87Ext80 value = skr_x87_raw80(x87->physical_registers[top]);
                const SkrX87FloatStatus status = extract ? skr_x87_ext80_extract(value, x87->control, &separated) :
                    remainder ? skr_x87_ext80_remainder(value, skr_x87_raw80(x87->physical_registers[other]),
                        x87->control, modrm == 0xf5u, &reduced) : skr_x87_ext80_calculate(SKR_X87_SCALE, value,
                        skr_x87_raw80(x87->physical_registers[other]), x87->control, &numeric);
                if (status != SKR_X87_OK) return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            const SkrX87ArithmeticDecision decision = skr_x87_arithmetic_decide(
                extract ? separated.exceptions : remainder ? reduced.exceptions : numeric.exceptions,
                extract || remainder ? 0u : numeric.rounded_up, x87->control);
            const unsigned c1 = stack_fault ? extract && full && !top_empty : decision.rounded_up;
            x87->status = (uint16_t)((x87->status & ~(remainder ? 0x0600u : 0x0200u)) | decision.exceptions |
                                     (stack_fault ? 0x40u : 0u) | (c1 << 9));
            if (decision.exceptions & ~x87->control & 0x3fu) x87->status |= 0x8080u;
            if (decision.commit) {
                skr_x87_set_register(x87, top, extract ? separated.exponent : remainder ? reduced.value : numeric.value);
                if (remainder && reduced.condition_codes_valid) {
                    const unsigned q = reduced.quotient_mod8;
                    const unsigned cc = reduced.partial ? 0x0400u :
                        ((q & 1u) << 9) | ((q & 2u) << 13) | ((q & 4u) << 6);
                    x87->status = (uint16_t)((x87->status & ~0x4700u) | cc);
                }
                if (extract) {
                    skr_x87_set_register(x87, destination, separated.significand);
                    x87->status = (uint16_t)((x87->status & ~0x3800u) | (destination << 11));
                }
            }
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = (uint32_t)(instruction->immediate << 16) | arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_X87_REGISTER) {
            if (cpu->x87.status & 0x80u)
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            if (!skr_x87_register_execute(&cpu->x87, (unsigned)instruction->immediate,
                    result->machine.flags, result->machine.defined_flags))
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            cpu->x87.ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            cpu->x87.ip_selector_opcode = (uint32_t)(instruction->immediate << 16) | arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_X87_CONVERSION) {
            SkrX64X87Environment *x87 = &cpu->x87;
            if (x87->status & 0x80u)
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            if ((x87->control & 0x0300u) == 0x0100u)
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            const unsigned primary = 0xd8u | ((unsigned)(instruction->immediate >> 8) & 7u);
            const unsigned group = ((unsigned)instruction->immediate >> 3) & 7u;
            const unsigned load = group == 0u || group == 5u;
            const unsigned real = primary == 0xd9u || primary == 0xddu;
            const unsigned pop = !load && (group == 3u || group == 7u);
            const unsigned width = instruction->width;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned slot = load ? (top + 7u) & 7u : top;
            const unsigned stack_fault = (((x87->tag >> (2u * slot)) & 3u) == 3u) != load;
            const SkrX64SegmentRegister segment = x87_memory_segment(instruction);
            uint64_t address = system_address(cpu, instruction, &result->machine);
            result->memory_address = address;
            result->memory_width = width;
            if (!canonical_span(address, width))
                return deliver_x87_fault(space, cpu, cache, result,
                                         segment == SKR_X64_SEG_SS ? 12u : 13u);
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                          .cpl = space->cpl};
            DataStage stage = {0}; AccessFault fault = {0};
            if (!stage_data(&checked, address, width, load ? DATA_READ : DATA_WRITE, &stage, &fault))
                return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);
            const SkrX87Format format = real ? (width == 4 ? SKR_X87_BINARY32 : SKR_X87_BINARY64) :
                width == 2 ? SKR_X87_SIGNED16 : width == 4 ? SKR_X87_SIGNED32 : SKR_X87_SIGNED64;
            SkrX87Ext80Result wide = {{UINT64_C(0xc000000000000000), 0xffff}, 1, 0};
            SkrX87BitsResult narrow = {real ? (width == 4 ? UINT64_C(0xffc00000) : UINT64_C(0xfff8000000000000)) :
                                            UINT64_C(1) << (width * 8u - 1u), 1, 0};
            if (load) {
                copy_staged_data(&stage, 1);
                if (!stack_fault && skr_x87_ext80_from_bits(format, string_value(stage.bytes, width),
                        x87->control, &wide) != SKR_X87_OK)
                    return SKR_X64_RUN_UNSUPPORTED_GUEST;
            } else if (!stack_fault && skr_x87_ext80_to_bits(format,
                    skr_x87_raw80(x87->physical_registers[top]), x87->control, &narrow) != SKR_X87_OK)
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            unsigned raised = load ? wide.exceptions : narrow.exceptions;
            if (raised & 1u) raised = 1u;
            else if (raised & 4u) raised = 4u;
            else if (raised & ~x87->control & 2u) raised = 2u;
            else if (!load && (raised & ~x87->control & 0x18u)) raised &= ~0x20u;
            const unsigned blocked = (raised & ~x87->control & (load ? 1u : 0x1fu)) != 0;
            const unsigned rounded = stack_fault ? load : blocked ? 0u : load ? wide.rounded_up : narrow.rounded_up;
            x87->status = (uint16_t)((x87->status & ~0x0200u) | raised | (rounded << 9) |
                                     (stack_fault ? 0x40u : 0));
            if (raised & ~x87->control & 0x3fu) x87->status |= 0x8080u;
            if (load) skr_x64_mmu_apply_ad(&stage.updates);
            if (!blocked) {
                if (load) {
                    skr_x87_write80(x87->physical_registers[slot], wide.value);
                    x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * slot))) |
                        (skr_fx64_tag(x87->physical_registers[slot]) << (2u * slot)));
                    x87->status = (uint16_t)((x87->status & ~0x3800u) | (slot << 11));
                } else {
                    for (unsigned i = 0; i < width; ++i) stage.bytes[i] = (uint8_t)(narrow.bits >> (8u * i));
                    write_staged_data(&stage);
                    invalidate_all_blocks(cache, result);
                    if (pop) {
                        x87->tag |= (uint16_t)(3u << (2u * top));
                        x87->status = (uint16_t)((x87->status & ~0x3800u) | (((top + 1u) & 7u) << 11));
                    }
                }
            }
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = (uint32_t)(instruction->immediate << 16) | arch.cs;
            x87->operand_offset = (uint32_t)address;
            cpu->fx.operand_high = (uint32_t)(address >> 32);
            x87->operand_selector = segment == SKR_X64_SEG_SS ? arch.ss : cpu->data_selectors[segment];
        } else if (opcode == SKR_X64_SYSTEM_X87_ARITHMETIC) {
            SkrX64X87Environment *x87 = &cpu->x87;
            if (x87->status & 0x80u)
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            /* The numerical API deliberately refuses reserved PC=01. This
             * does not invent an x86 exception or consume an operand read. */
            if ((x87->control & 0x0300u) == 0x0100u)
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            const unsigned primary = 0xd8u | ((unsigned)(instruction->immediate >> 8) & 7u);
            const unsigned modrm = (unsigned)instruction->immediate & 0xffu;
            const unsigned group = (modrm >> 3) & 7u, memory = instruction->width != 0;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned other = (top + (modrm & 7u)) & 7u;
            const unsigned unary = primary == 0xd9u;
            const unsigned flags_compare = !memory && (primary == 0xdbu || primary == 0xdfu);
            const unsigned test_zero = unary && modrm == 0xe4u;
            const unsigned compare = memory || primary == 0xd8u ? group == 2u || group == 3u :
                                     primary == 0xddu || primary == 0xdau || modrm == 0xd9u ||
                                     flags_compare || test_zero;
            const unsigned quiet = !memory && (primary == 0xddu || primary == 0xdau ||
                                               (flags_compare && group == 5u));
            unsigned pops = memory || primary == 0xd8u ? group == 3u :
                            primary == 0xddu ? group == 5u : primary == 0xdeu || primary == 0xdfu;
            if (!memory && (primary == 0xdau || (primary == 0xdeu && modrm == 0xd9u))) pops = 2;
            const unsigned destination = !memory && !unary && !compare && primary != 0xd8u ? other : top;
            const unsigned empty = ((x87->tag >> (2u * top)) & 3u) == 3u ||
                (!memory && !unary && ((x87->tag >> (2u * other)) & 3u) == 3u);
            SkrX87Ext80 a = skr_x87_raw80(x87->physical_registers[top]);
            SkrX87Ext80 b = skr_x87_raw80(x87->physical_registers[other]);
            if (test_zero) b = (SkrX87Ext80){0, 0};
            unsigned memory_denormal = 0;
            uint64_t address = 0;
            SkrX64SegmentRegister segment = SKR_X64_SEG_DS;
            DataStage stage = {0};
            if (memory) {
                segment = x87_memory_segment(instruction);
                address = system_address(cpu, instruction, &result->machine);
                result->memory_address = address;
                result->memory_width = instruction->width;
                if (!canonical_span(address, instruction->width))
                    return deliver_x87_fault(space, cpu, cache, result,
                                             segment == SKR_X64_SEG_SS ? 12u : 13u);
                const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                              .cpl = space->cpl};
                AccessFault fault = {0};
                if (!stage_data(&checked, address, instruction->width, DATA_READ, &stage, &fault))
                    return report_access_fault(result, &fault, instruction->width, SKR_X64_RUN_MEMORY_FAULT);
                copy_staged_data(&stage, 1);
                const uint64_t bits = string_value(stage.bytes, instruction->width);
                if (primary == 0xdau || primary == 0xdeu) {
                    SkrX87Ext80Result converted;
                    if (skr_x87_ext80_from_bits(primary == 0xdau ? SKR_X87_SIGNED32 : SKR_X87_SIGNED16,
                            bits, x87->control, &converted) != SKR_X87_OK)
                        return SKR_X64_RUN_UNSUPPORTED_GUEST;
                    b = converted.value;
                } else b = skr_x87_arithmetic_real(bits, instruction->width, &memory_denormal);
            }
            SkrX87Ext80Result numeric = {{UINT64_C(0xc000000000000000), 0xffff}, 1, 0};
            SkrX87CompareResult comparison = {2, 1};
            if (!empty) {
                if (compare) {
                    if (skr_x87_ext80_compare(a, b, x87->control, quiet, &comparison) != SKR_X87_OK)
                        return SKR_X64_RUN_UNSUPPORTED_GUEST;
                } else {
                    SkrX87Operation operation = unary ? (modrm == 0xfcu ? SKR_X87_ROUND_TO_INT : SKR_X87_SQRT) :
                        group == 0u ? SKR_X87_ADD :
                        group == 1u ? SKR_X87_MULTIPLY : group < 6u ? SKR_X87_SUBTRACT : SKR_X87_DIVIDE;
                    /* DC/DE register destinations are ST(i). Their /4 and /6
                     * encodings reverse that destination/source order. */
                    if (destination != top) { SkrX87Ext80 swap = a; a = b; b = swap; }
                    const unsigned reverse = !memory && primary != 0xd8u ? group == 4u || group == 6u :
                                             group == 5u || group == 7u;
                    if (!unary && reverse) { SkrX87Ext80 swap = a; a = b; b = swap; }
                    if (skr_x87_ext80_calculate(operation, a, b, x87->control, &numeric) != SKR_X87_OK)
                        return SKR_X64_RUN_UNSUPPORTED_GUEST;
                }
            }
            unsigned raised = compare ? comparison.exceptions : numeric.exceptions;
            /* NaN/unsupported and divide-by-zero processing precede source
             * denormal handling. A quiet NaN may consume the operand without
             * the numerical backend raising IE, so preserve that distinction. */
            if (!empty && memory_denormal && !(raised & 5u) &&
                !skr_x87_arithmetic_nan(a) && !skr_x87_arithmetic_nan(b)) raised |= 2u;
            const SkrX87ArithmeticDecision decision = skr_x87_arithmetic_decide(
                raised, compare ? 0u : numeric.rounded_up, x87->control);
            if (memory) skr_x64_mmu_apply_ad(&stage.updates);
            /* FCOMI/FUCOMI preserve C1 on measured x86-64 hardware for
             * non-stack-fault operations; their comparison lives in EFLAGS. */
            const unsigned c1_mask = flags_compare && !empty ? 0u : 0x0200u;
            x87->status = (uint16_t)((x87->status & ~c1_mask) | decision.exceptions |
                                     (empty ? 0x40u : 0u) | (decision.rounded_up << 9));
            if (decision.exceptions & ~x87->control & 0x3fu) x87->status |= 0x8080u;
            if (flags_compare) {
                const uint64_t cleared = (UINT64_C(1) << USIR_FLAG_OVERFLOW) |
                    (UINT64_C(1) << USIR_FLAG_SIGN) | (UINT64_C(1) << USIR_FLAG_AUXILIARY);
                result->machine.flags &= ~cleared;
                result->machine.defined_flags |= cleared;
                /* An unmasked denormal sets DE/ES but still compares. Only
                 * an unmasked invalid operand suppresses CF/PF/ZF. */
                if (!(decision.exceptions & ~x87->control & 1u)) {
                    const uint64_t cf = UINT64_C(1) << USIR_FLAG_CARRY;
                    const uint64_t pf = UINT64_C(1) << USIR_FLAG_PARITY;
                    const uint64_t zf = UINT64_C(1) << USIR_FLAG_ZERO;
                    const uint64_t flags = comparison.relation < 0 ? cf : comparison.relation == 0 ? zf :
                                           comparison.relation == 1 ? 0 : cf | pf | zf;
                    result->machine.flags = (result->machine.flags & ~(cf | pf | zf)) | flags;
                    result->machine.defined_flags |= cf | pf | zf;
                }
            }
            if (decision.commit) {
                if (compare && !flags_compare) {
                    const unsigned cc = comparison.relation < 0 ? 0x0100u : comparison.relation == 0 ? 0x4000u :
                                        comparison.relation == 1 ? 0u : 0x4500u;
                    x87->status = (uint16_t)((x87->status & ~0x4500u) | cc);
                } else if (!compare) {
                    skr_x87_write80(x87->physical_registers[destination], numeric.value);
                    x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * destination))) |
                        (skr_fx64_tag(x87->physical_registers[destination]) << (2u * destination)));
                }
                for (unsigned i = 0; i < pops; ++i) x87->tag |= (uint16_t)(3u << (2u * ((top + i) & 7u)));
                x87->status = (uint16_t)((x87->status & ~0x3800u) | (((top + pops) & 7u) << 11));
            }
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = (uint32_t)(instruction->immediate << 16) | arch.cs;
            if (memory) {
                x87->operand_offset = (uint32_t)address;
                cpu->fx.operand_high = (uint32_t)(address >> 32);
                x87->operand_selector = segment == SKR_X64_SEG_SS ? arch.ss : cpu->data_selectors[segment];
            }
#endif
        } else if (opcode == SKR_X64_SYSTEM_FLD_REAL_MEMORY) {
            SkrX64X87Environment *x87 = &cpu->x87;
            if (x87->status & 0x80u)
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned slot = (top + 7u) & 7u;
            const unsigned width = instruction->width;
            const SkrX64SegmentRegister segment = x87_memory_segment(instruction);
            uint64_t address = system_address(cpu, instruction, &result->machine);
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                          .cpl = space->cpl};
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = (uint8_t)width;
            if (!canonical_span(address, width))
                return deliver_x87_fault(space, cpu, cache, result,
                                         segment == SKR_X64_SEG_SS ? 12u : 13u);
            if (!stage_data(&checked, address, width, DATA_READ, &stage, &fault))
                return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);
            copy_staged_data(&stage, 1);
            /* Operand access precedes stack/value exceptions. A stack overflow
             * suppresses denormal/SNaN classification of the fetched operand. */
            const unsigned overflow = ((x87->tag >> (2u * slot)) & 3u) != 3u;
            uint8_t payload[10];
            unsigned raised;
            if (overflow) {
                skr_x87_indefinite(payload);
                raised = 0x41u; /* IE | SF */
            } else {
                raised = skr_x87_expand_memory(payload, stage.bytes, width);
            }
            skr_x64_mmu_apply_ad(&stage.updates);
            x87->status = (uint16_t)((x87->status & ~0x0200u) | raised | (overflow ? 0x0200u : 0));
            if (raised & ~x87->control & 0x3fu) x87->status |= 0x8080u;
            /* Unmasked invalid suppresses the push; unmasked denormal still
             * pushes the exact normalized value and leaves a pending #MF. */
            if (!(raised & 1u) || (x87->control & 1u)) {
                memcpy(x87->physical_registers[slot], payload, 10);
                x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * slot))) |
                                     (skr_fx64_tag(payload) << (2u * slot)));
                x87->status = (uint16_t)((x87->status & ~0x3800u) | (slot << 11));
            }
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = (uint32_t)(instruction->immediate << 16) | arch.cs;
            x87->operand_offset = (uint32_t)address;
            cpu->fx.operand_high = (uint32_t)(address >> 32);
            x87->operand_selector = segment == SKR_X64_SEG_SS ? arch.ss : cpu->data_selectors[segment];
        } else if (opcode == SKR_X64_SYSTEM_FST_REAL_MEMORY || opcode == SKR_X64_SYSTEM_FSTP_REAL_MEMORY) {
            SkrX64X87Environment *x87 = &cpu->x87;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned width = instruction->width;
            if (x87->status & 0x80u)
                return width == 10 ? deliver_x87_fault(space, cpu, cache, result, 16u) :
                                     SKR_X64_RUN_UNSUPPORTED_GUEST;
            const unsigned empty = ((x87->tag >> (2u * top)) & 3u) == 3u;
            if (width != 10 && empty) return SKR_X64_RUN_UNSUPPORTED_GUEST;
            const SkrX64SegmentRegister segment = x87_memory_segment(instruction);
            uint64_t address = system_address(cpu, instruction, &result->machine);
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                                          .cpl = space->cpl};
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = (uint8_t)width;
            if (width == 10 && !canonical_span(address, width))
                return deliver_x87_fault(space, cpu, cache, result,
                                         segment == SKR_X64_SEG_SS ? 12u : 13u);
            if (!stage_data(&checked, address, width, DATA_WRITE, &stage, &fault))
                return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);
            if (width == 10) {
                /* An unmasked empty-stack store changes exception metadata,
                 * but neither memory nor TOP/tag/payload. A masked underflow
                 * stores indefinite and pops; all nonempty payloads copy raw. */
                x87->status &= (uint16_t)~0x0200u;
                if (empty) x87->status |= 0x41u;
                if (empty && !(x87->control & 1u)) {
                    x87->status |= 0x8080u;
                } else {
                    if (empty) skr_x87_indefinite(stage.bytes);
                    else memcpy(stage.bytes, x87->physical_registers[top], 10);
                    write_staged_data(&stage);
                    invalidate_all_blocks(cache, result);
                    x87->tag |= (uint16_t)(3u << (2u * top));
                    x87->status = (uint16_t)((x87->status & ~0x3800u) | (((top + 1u) & 7u) << 11));
                }
            } else {
                const uint8_t *payload = x87->physical_registers[top];
                uint64_t significand = 0;
                for (unsigned j = 0; j < 8; ++j) significand |= (uint64_t)payload[j] << (8u*j);
                const unsigned se = (unsigned)payload[8] | (unsigned)payload[9] << 8;
                const unsigned ext_exp = se & 0x7fffu;
                const unsigned frac_bits = width == 4 ? 23u : 52u;
                const unsigned exp_max = width == 4 ? 255u : 2047u;
                uint64_t raw = (uint64_t)(se >> 15) << (width*8u - 1u);
                if (ext_exp == 0x7fffu && significand == UINT64_C(0x8000000000000000)) {
                    raw |= (uint64_t)exp_max << frac_bits;
                } else if (ext_exp || significand) {
                    /* Exact normal stores only: no synthesis of rounding or exceptions. */
                    const int e = (int)ext_exp - 16383 + (int)(exp_max >> 1);
                    const unsigned shift = 63u - frac_bits;
                    if (!ext_exp || ext_exp == 0x7fffu || !(significand >> 63) ||
                        e <= 0 || e >= (int)exp_max || (significand & ((UINT64_C(1) << shift) - 1u)))
                        return SKR_X64_RUN_UNSUPPORTED_GUEST;
                    raw |= (uint64_t)(unsigned)e << frac_bits;
                    raw |= (significand >> shift) & ((UINT64_C(1) << frac_bits) - 1u);
                }
                for (unsigned j = 0; j < width; ++j) stage.bytes[j] = (uint8_t)(raw >> (8u*j));
                write_staged_data(&stage);
                invalidate_all_blocks(cache, result);
                x87->status &= (uint16_t)~0x0200u;
                if (opcode == SKR_X64_SYSTEM_FSTP_REAL_MEMORY) {
                    x87->tag |= (uint16_t)(3u << (top*2u));
                    x87->status = (uint16_t)((x87->status & ~0x3800u) | (((top + 1u) & 7u) << 11));
                }
            }
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = (uint32_t)(instruction->immediate << 16) | arch.cs;
            x87->operand_offset = (uint32_t)address;
            cpu->fx.operand_high = (uint32_t)(address >> 32);
            x87->operand_selector = width == 10 && segment == SKR_X64_SEG_SS ? arch.ss :
                                   cpu->data_selectors[width == 10 ? segment : SKR_X64_SEG_DS];
        } else if (opcode == SKR_X64_SYSTEM_FST_REGISTER || opcode == SKR_X64_SYSTEM_FSTP_REGISTER) {
            SkrX64X87Environment *x87 = &cpu->x87;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned destination = (top + (instruction->immediate & 7u)) & 7u;
            const unsigned top_tag = (x87->tag >> (2u * top)) & 3u;
            if ((x87->status & 0x80u) || top_tag == 3u)
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            if (destination != top) {
                memcpy(x87->physical_registers[destination], x87->physical_registers[top], 10u);
                x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * destination))) |
                                     (top_tag << (2u * destination)));
            }
            x87->status &= (uint16_t)~0x0200u;
            if (opcode == SKR_X64_SYSTEM_FSTP_REGISTER) {
                x87->tag |= (uint16_t)(3u << (2u * top));
                x87->status = (uint16_t)((x87->status & ~0x3800u) | (((top + 1u) & 7u) << 11));
            }
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = ((UINT32_C(0x500) | (uint32_t)instruction->immediate) << 16) |
                                      arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_FADD_REGISTER) {
            SkrX64X87Environment *x87 = &cpu->x87;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned other = (top + (instruction->immediate & 7u)) & 7u;
            if ((x87->status & 0x80u) ||
                ((x87->tag >> (2u * top)) & 2u) || ((x87->tag >> (2u * other)) & 2u) ||
                !x87_add_finite(x87->physical_registers[top], x87->physical_registers[other], x87->control, &x87->status))
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            const unsigned zero = string_value(x87->physical_registers[top], 8) == 0;
            x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * top))) | (zero << (2u * top)));
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = ((uint32_t)instruction->immediate << 16) | arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_FLD_REGISTER) {
            SkrX64X87Environment *x87 = &cpu->x87;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned source = (top + (instruction->immediate & 7u)) & 7u;
            const unsigned destination = (top + 7u) & 7u;
            const unsigned source_tag = (x87->tag >> (2u * source)) & 3u;
            const unsigned dest_tag = (x87->tag >> (2u * destination)) & 3u;
            if ((x87->status & 0x80u) || source_tag == 3u || dest_tag != 3u)
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            memcpy(x87->physical_registers[destination], x87->physical_registers[source], 10u);
            x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * destination))) |
                                 (source_tag << (2u * destination)));
            x87->status = (uint16_t)((x87->status & ~0x3a00u) | (destination << 11));
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = ((UINT32_C(0x100) | (uint32_t)instruction->immediate) << 16) |
                                      arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_FXCH) {
            SkrX64X87Environment *x87 = &cpu->x87;
            const unsigned top = (x87->status >> 11) & 7u;
            const unsigned other = (top + (instruction->immediate & 7u)) & 7u;
            const unsigned top_tag = (x87->tag >> (2u * top)) & 3u;
            const unsigned other_tag = (x87->tag >> (2u * other)) & 3u;
            if ((x87->status & 0x80u) || top_tag == 3u || other_tag == 3u)
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            if (top != other) {
                uint8_t tmp[10];
                memcpy(tmp, x87->physical_registers[top], sizeof(tmp));
                memcpy(x87->physical_registers[top], x87->physical_registers[other], sizeof(tmp));
                memcpy(x87->physical_registers[other], tmp, sizeof(tmp));
                x87->tag = (uint16_t)((x87->tag & ~((3u << (2u * top)) | (3u << (2u * other)))) |
                                     (other_tag << (2u * top)) | (top_tag << (2u * other)));
            }
            x87->status &= (uint16_t)~0x0200u;
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = ((UINT32_C(0x100) | (uint32_t)instruction->immediate) << 16) |
                                      arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_FLD1 || opcode == SKR_X64_SYSTEM_FLDZ ||
                   opcode == SKR_X64_SYSTEM_FCHS || opcode == SKR_X64_SYSTEM_FABS) {
            SkrX64X87Environment *x87 = &cpu->x87;
            const unsigned top = (x87->status >> 11) & 7u;
            /* Delivering guest x87 exceptions is outside this scoped profile. */
            if (x87->status & 0x80u) return SKR_X64_RUN_UNSUPPORTED_GUEST;
            const unsigned push = opcode == SKR_X64_SYSTEM_FLD1 || opcode == SKR_X64_SYSTEM_FLDZ;
            const unsigned slot = push ? (top + 7u) & 7u : top;
            const unsigned tag = (x87->tag >> (2u * slot)) & 3u;
            if ((tag != 3u) == push) return SKR_X64_RUN_UNSUPPORTED_GUEST;
            uint8_t *payload = x87->physical_registers[slot];
            if (push) {
                memset(payload, 0, 10u);
                if (opcode == SKR_X64_SYSTEM_FLD1) {
                    payload[7] = 0x80; payload[8] = 0xff; payload[9] = 0x3f;
                }
                x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * slot))) |
                            ((opcode == SKR_X64_SYSTEM_FLDZ ? 1u : 0u) << (2u * slot)));
                x87->status = (uint16_t)((x87->status & ~0x3800u) | (slot << 11));
            } else if (opcode == SKR_X64_SYSTEM_FCHS) {
                payload[9] ^= 0x80u;
            } else {
                payload[9] &= 0x7fu;
            }
            x87->status &= (uint16_t)~0x0200u; /* C1 clears on successful forms. */
            x87->ip_offset = (uint32_t)arch.rip;
            cpu->fx.ip_high = (uint32_t)(arch.rip >> 32);
            x87->ip_selector_opcode = ((UINT32_C(0x100) | (uint32_t)instruction->immediate) << 16) |
                                       arch.cs;
        } else if (opcode == SKR_X64_SYSTEM_VERW_MEMORY) {
            const uint64_t linear=system_address(cpu, instruction, &result->machine);
            const AddressSpace operand_space={.machine=space->machine,.paging=space->paging,.cpl=space->cpl};
            DataStage operand={0};
            AccessFault fault={0};
            result->memory_address=linear;
            result->memory_width=2;
            if (!stage_data(&operand_space,linear,2,DATA_READ,&operand,&fault))
                return report_access_fault(result,&fault,2,SKR_X64_RUN_MEMORY_FAULT);
            copy_staged_data(&operand,1);
            const unsigned selector=(unsigned)skr_x87_legacy_read_le(operand.bytes,2);
            if (selector&4u) return SKR_X64_RUN_UNSUPPORTED_GUEST; /* LDT not modeled. */
            const unsigned offset=selector&0xfff8u;
            unsigned writable=0;
            DataStage table={0};
            if (offset && cpu->idt.gdtr_loaded && offset+7u<=cpu->idt.gdtr_limit &&
                cpu->idt.gdtr_base<=UINT64_MAX-offset) {
                const AddressSpace desc_space={.machine=space->machine,.paging=space->paging,.cpl=0};
                if (!stage_data(&desc_space,cpu->idt.gdtr_base+offset,8,DATA_READ,&table,&fault))
                    return report_access_fault(result,&fault,2,SKR_X64_RUN_MEMORY_FAULT);
                copy_staged_data(&table,1);
                const unsigned access=table.bytes[5];
                const unsigned dpl=(access>>5)&3u;
                writable=(access&0x1au)==0x12u && dpl>=(arch.cs&3u) && dpl>=(selector&3u);
            }
            skr_x64_mmu_apply_ad(&operand.updates);
            skr_x64_mmu_apply_ad(&table.updates);
            const uint64_t zf=UINT64_C(1)<<USIR_FLAG_ZERO;
            result->machine.flags=(result->machine.flags&~zf)|(writable?zf:0);
            result->machine.defined_flags|=zf;
            /* Architectural writability check only; the emulator does not
             * advertise an x86 host microarchitectural MD_CLEAR facility. */
        } else if (opcode == SKR_X64_SYSTEM_CLFLUSH_MEMORY) {
            /* No cache is modelled; the line access still faults like a load. */
            DataStage line = {0};
            AccessFault miss = {0};
            const uint64_t address = system_address(cpu, instruction, &result->machine);
            if (!stage_data(space, address, 1, DATA_READ, &line, &miss))
                return report_access_fault(result, &miss, 1, SKR_X64_RUN_MEMORY_FAULT);
            skr_x64_mmu_apply_ad(&line.updates);
            atomic_thread_fence(memory_order_seq_cst);
        } else if (opcode == SKR_X64_SYSTEM_LFENCE || opcode == SKR_X64_SYSTEM_MFENCE) {
            /* A system boundary drains guest work in the single-vCPU runner.
             * Use a stronger host fence rather than relying on host ordering. */
            atomic_thread_fence(memory_order_seq_cst);
        } else if (opcode == SKR_X64_SYSTEM_FWAIT) {
            if (cpu->x87.status & 0x80u)
                return deliver_x87_fault(space, cpu, cache, result, 16u);
        } else if (opcode == SKR_X64_SYSTEM_FNCLEX) {
            cpu->x87.status &= (uint16_t)~0x80ffu;
        } else if (opcode == SKR_X64_SYSTEM_FNSTSW_AX) {
            result->machine.registers[0] = (result->machine.registers[0] & ~UINT64_C(0xffff)) |
                                           cpu->x87.status;
        } else if (opcode == SKR_X64_SYSTEM_LDMXCSR_MEMORY ||
                   opcode == SKR_X64_SYSTEM_STMXCSR_MEMORY) {
            const int load = opcode == SKR_X64_SYSTEM_LDMXCSR_MEMORY;
            const uint64_t address = system_address(cpu, instruction, &result->machine);
            const AddressSpace checked = {.machine=space->machine,.paging=space->paging,.cpl=space->cpl};
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = 4;
            if (!stage_data(&checked,address,4,load?DATA_READ:DATA_WRITE,&stage,&fault))
                return report_access_fault(result,&fault,4,SKR_X64_RUN_MEMORY_FAULT);
            if (load) {
                /* The image's A/D aliases are visible, but neither PTEs nor
                 * architectural state commit before reserved-bit validation. */
                copy_staged_data(&stage,1);
                const uint32_t next = (uint32_t)string_value(stage.bytes,4);
                if (next & ~SKR_X64_MXCSR_MASK)
                    return deliver_simd_fault(space,cpu,cache,result,13u);
                skr_x64_mmu_apply_ad(&stage.updates);
                cpu->fx.mxcsr = next;
            } else {
                skr_x87_legacy_write_le(stage.bytes,cpu->fx.mxcsr & SKR_X64_MXCSR_MASK,4);
                write_staged_data(&stage);
                invalidate_all_blocks(cache,result);
            }
        } else if (opcode == SKR_X64_SYSTEM_FXRESTORE64_MEMORY ||
                   opcode == SKR_X64_SYSTEM_FXRESTORE_MEMORY ||
                   opcode == SKR_X64_SYSTEM_FXSAVE64_MEMORY) {
            const int restore = opcode != SKR_X64_SYSTEM_FXSAVE64_MEMORY;
            const int legacy = opcode == SKR_X64_SYSTEM_FXRESTORE_MEMORY;
            const uint64_t addr = system_address(cpu, instruction, &result->machine);
            result->memory_address = addr;
            if (!(skr_x64_mmu_read_cr4(space->paging) & SKR_X64_CR4_OSFXSR))
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            if (addr & 15u)
                return deliver_simd_fault(space,cpu,cache,result,13u);
            const AddressSpace checked = {.machine=space->machine,.paging=space->paging,.cpl=space->cpl};
            uint8_t image[SKR_X87_FX64_AREA] = {0};
            DataStage stage = {0};
            AccessFault fault = {0};
            if (!stage_data(&checked,addr,sizeof image,restore?DATA_READ:DATA_WRITE,&stage,&fault))
                return report_access_fault(result,&fault,0,SKR_X64_RUN_MEMORY_FAULT);
            const uint32_t mxcsr_mask=SKR_X64_MXCSR_MASK;
            SkrX64X87Environment *fp=&cpu->x87;
            if (restore) {
                for (size_t i=0;i<stage.part_count;++i) {
                    const RamPart *part=&stage.parts[i];
                    memcpy(image+part->offset,part->source,part->size);
                    skr_x64_mmu_overlay_ad(&stage.updates,part->source,image+part->offset,part->size);
                }
                SkrX87Fx64Image next;
                if (!skr_fx64_decode(&next,image,sizeof image,mxcsr_mask))
                    return deliver_simd_fault(space,cpu,cache,result,13u);
                /* FXRSTOR normalizes FCW reserved bits and derives ES/B from
                 * the restored exception masks/flags without raising #MF. */
                next.control=(uint16_t)((next.control & 0x1f3fu) | 0x0040u);
                next.status &= (uint16_t)~0x8080u;
                if (next.status & ~next.control & 0x003fu) next.status |= 0x8080u;
                skr_x64_mmu_apply_ad(&stage.updates);
                fp->control=next.control; fp->status=next.status; fp->tag=next.tag;
                fp->ip_offset=(uint32_t)next.ip; fp->operand_offset=(uint32_t)next.operand;
                fp->ip_selector_opcode=(uint32_t)next.opcode<<16;
                fp->operand_selector=0;
                cpu->fx.ip_high=legacy?0:(uint32_t)(next.ip>>32);
                cpu->fx.operand_high=legacy?0:(uint32_t)(next.operand>>32);
                if (legacy) {
                    fp->ip_selector_opcode |= skr_x87_legacy_read_le(image+12,2);
                    fp->operand_selector=(uint16_t)skr_x87_legacy_read_le(image+20,2);
                }
                cpu->fx.mxcsr=next.mxcsr;
                memcpy(fp->physical_registers,next.st,sizeof next.st);
                memcpy(cpu->fx.xmm,next.xmm,sizeof next.xmm);
            } else {
                SkrX87Fx64Image prior = {.control=fp->control,.status=fp->status,.tag=fp->tag,
                    .opcode=(uint16_t)(fp->ip_selector_opcode>>16),
                    .ip=((uint64_t)cpu->fx.ip_high<<32)|fp->ip_offset,
                    .operand=((uint64_t)cpu->fx.operand_high<<32)|fp->operand_offset,.mxcsr=cpu->fx.mxcsr};
                memcpy(prior.st,fp->physical_registers,sizeof prior.st);
                memcpy(prior.xmm,cpu->fx.xmm,sizeof prior.xmm);
                skr_fx64_encode(image,&prior,mxcsr_mask);
                skr_x64_mmu_apply_ad(&stage.updates);
                for (size_t i=0;i<stage.part_count;++i) {
                    const RamPart *part=&stage.parts[i];
                    if (part->offset>=SKR_X87_FX64_DEFINED) break;
                    const size_t defined=SKR_X87_FX64_DEFINED-part->offset;
                    memcpy(part->destination,image+part->offset,part->size<defined?part->size:defined);
                }
                invalidate_all_blocks(cache,result);
            }
        } else if (opcode == SKR_X64_SYSTEM_FXSAVE_MEMORY) {
            /* Save the guest x87 and SIMD context with legacy 32-bit pointers. */
            const uint64_t address = system_address(cpu, instruction, &result->machine);
            if (!(skr_x64_mmu_read_cr4(space->paging) & SKR_X64_CR4_OSFXSR) || (address & 15u))
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                .cpl = space->cpl};
            enum { DEFINED_BYTES = 416 };
            uint8_t image[DEFINED_BYTES] = {0};
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            if (!stage_data(&checked, address, sizeof image, DATA_WRITE, &stage, &fault) || stage.is_mmio)
                return report_access_fault(result, &fault, 0, SKR_X64_RUN_MEMORY_FAULT);
            const SkrX64X87Environment *x87 = &cpu->x87;
            skr_x87_legacy_write_le(image, x87->control, 2);
            skr_x87_legacy_write_le(image+2, x87->status, 2);
            for (unsigned i = 0; i < 8; ++i)
                if (((x87->tag >> (i*2u)) & 3u) != 3u) image[4] |= (uint8_t)(1u << i);
            skr_x87_legacy_write_le(image+6, (x87->ip_selector_opcode >> 16) & 0x7ffu, 2);
            skr_x87_legacy_write_le(image+8, x87->ip_offset, 4);
            skr_x87_legacy_write_le(image+12, x87->ip_selector_opcode & 0xffffu, 2);
            skr_x87_legacy_write_le(image+16, x87->operand_offset, 4);
            skr_x87_legacy_write_le(image+20, x87->operand_selector, 2);
            skr_x87_legacy_write_le(image+24, cpu->fx.mxcsr, 4);
            memcpy(image+160,cpu->fx.xmm,sizeof cpu->fx.xmm);
            skr_x87_legacy_write_le(image+28, SKR_X64_MXCSR_MASK, 4);
            const unsigned top = (x87->status >> 11) & 7u;
            for (unsigned i = 0; i < 8; ++i)
                memcpy(image+32+16u*i, x87->physical_registers[(top+i)&7u], 10u);
            skr_x64_mmu_apply_ad(&stage.updates);
            for (size_t i = 0; i < stage.part_count; ++i) {
                const RamPart *part = &stage.parts[i];
                memcpy(part->destination, image+part->offset, part->size);
            }
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_FNSAVE_MEMORY || opcode == SKR_X64_SYSTEM_FRSTOR_MEMORY ||
                   opcode == SKR_X64_SYSTEM_FNSTENV_MEMORY || opcode == SKR_X64_SYSTEM_FLDENV_MEMORY) {
            const unsigned save = opcode == SKR_X64_SYSTEM_FNSAVE_MEMORY ||
                                  opcode == SKR_X64_SYSTEM_FNSTENV_MEMORY;
            const unsigned environment_only = opcode == SKR_X64_SYSTEM_FNSTENV_MEMORY ||
                                              opcode == SKR_X64_SYSTEM_FLDENV_MEMORY;
            const uint8_t width = environment_only ? 28u : SKR_X87_LEGACY_STATE_BYTES;
            /* Restores are waiting instructions. A saved pending exception is
             * loaded successfully and delivered only by the next waiting op. */
            if (!save && (cpu->x87.status & 0x80u))
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            uint64_t address = system_address(cpu, instruction, &result->machine);
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                .cpl = space->cpl};
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = width;
            if (width - 1u <= UINT64_MAX - address && !canonical_span(address, width))
                return deliver_x87_fault(space, cpu, cache, result,
                    x87_memory_segment(instruction) == SKR_X64_SEG_SS ? 12u : 13u);
            if (!stage_data(&checked, address, width, save ? DATA_WRITE : DATA_READ, &stage, &fault))
                return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);
            uint8_t bytes[SKR_X87_LEGACY_STATE_BYTES] = {0};
            if (save) {
                SkrX87LegacyState legacy = {.control = cpu->x87.control, .status = cpu->x87.status,
                    .ip_offset = cpu->x87.ip_offset,
                    .ip_selector_opcode = cpu->x87.ip_selector_opcode,
                    .operand_offset = cpu->x87.operand_offset, .operand_selector = cpu->x87.operand_selector};
                /* MMX marks every slot occupied, including payloads whose
                 * exponent is FFFF. A legacy save reconstructs the full
                 * valid/zero/special tags from each occupied 80-bit value. */
                for (unsigned slot = 0; slot < 8; ++slot) {
                    const unsigned tag = ((cpu->x87.tag >> (2u * slot)) & 3u) == 3u ? 3u :
                        skr_fx64_tag(cpu->x87.physical_registers[slot]);
                    legacy.tag |= (uint16_t)(tag << (2u * slot));
                }
                memcpy(legacy.physical_registers, cpu->x87.physical_registers,
                       sizeof legacy.physical_registers);
                if (!skr_x87_legacy_encode(bytes, sizeof bytes, &legacy)) return SKR_X64_RUN_INVALID_PC;
                skr_x64_mmu_apply_ad(&stage.updates);
                for (size_t i = 0; i < stage.part_count; ++i) {
                    const RamPart *part = &stage.parts[i];
                    memcpy(part->destination, bytes + part->offset, part->size);
                }
                if (environment_only) {
                    cpu->x87.control |= 0x003fu;
                    cpu->x87.status &= (uint16_t)~0x8080u;
                } else {
                    cpu->x87.control = 0x037f;
                    cpu->x87.status = 0;
                    cpu->x87.tag = 0xffff;
                    cpu->x87.ip_offset = cpu->x87.ip_selector_opcode = cpu->x87.operand_offset = 0;
                    cpu->x87.operand_selector = 0;
                    cpu->fx.ip_high = cpu->fx.operand_high = 0;
                }
                invalidate_all_blocks(cache, result);
            } else {
                for (size_t i = 0; i < stage.part_count; ++i) {
                    const RamPart *part = &stage.parts[i];
                    uint8_t *out = bytes + part->offset;
                    memcpy(out, part->source, part->size);
                    skr_x64_mmu_overlay_ad(&stage.updates, part->source, out, part->size);
                }
                SkrX87LegacyState legacy;
                if (!skr_x87_legacy_decode(&legacy, bytes, sizeof bytes))
                    return SKR_X64_RUN_INVALID_PC;
                legacy.control = (uint16_t)((legacy.control & 0x1f3fu) | 0x0040u);
                legacy.status &= (uint16_t)~0x8080u;
                if (legacy.status & ~legacy.control & 0x003fu) legacy.status |= 0x8080u;
                skr_x64_mmu_apply_ad(&stage.updates);
                cpu->x87.control = legacy.control;
                cpu->x87.status = legacy.status;
                cpu->x87.tag = legacy.tag;
                cpu->x87.ip_offset = legacy.ip_offset;
                cpu->x87.ip_selector_opcode = legacy.ip_selector_opcode;
                cpu->x87.operand_offset = legacy.operand_offset;
                cpu->x87.operand_selector = legacy.operand_selector;
                cpu->fx.ip_high = cpu->fx.operand_high = 0;
                if (!environment_only)
                    memcpy(cpu->x87.physical_registers, legacy.physical_registers,
                           sizeof legacy.physical_registers);
            }
        } else if (opcode == SKR_X64_SYSTEM_FNSTSW_MEMORY || opcode == SKR_X64_SYSTEM_FNSTCW_MEMORY ||
                   opcode == SKR_X64_SYSTEM_FLDCW_MEMORY) {
            const unsigned load = opcode == SKR_X64_SYSTEM_FLDCW_MEMORY;
            if (load && (cpu->x87.status & 0x80u))
                return deliver_x87_fault(space, cpu, cache, result, 16u);
            uint64_t address = system_address(cpu, instruction, &result->machine);
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = 2;
            const AddressSpace checked = {.machine = space->machine, .paging = space->paging,
                .cpl = space->cpl};
            if (!stage_data(load ? &checked : space, address, 2, load ? DATA_READ : DATA_WRITE,
                            &stage, &fault) || stage.is_mmio)
                return report_access_fault(result, &fault, 2, SKR_X64_RUN_MEMORY_FAULT);
            if (load) {
                read_staged_data(&stage);
                const uint16_t cw = (uint16_t)((string_value(stage.bytes, 2) & 0x1f3fu) | 0x0040u);
                cpu->x87.control = cw;
                cpu->x87.status &= (uint16_t)~0x8080u;
                if (cpu->x87.status & ~cw & 0x003fu) cpu->x87.status |= 0x8080u;
            } else {
                const uint16_t word = opcode == SKR_X64_SYSTEM_FNSTSW_MEMORY ? cpu->x87.status : cpu->x87.control;
                stage.bytes[0] = (uint8_t)word;
                stage.bytes[1] = (uint8_t)(word >> 8);
                write_staged_data(&stage);
                invalidate_all_blocks(cache, result);
            }
#else
        } else if (opcode == SKR_X64_SYSTEM_FNINIT) {
            cpu->x87 = (SkrX64X87Environment){.control = 0x037f, .tag = 0xffff, .initialized = 1};
        } else if (opcode == SKR_X64_SYSTEM_FNCLEX) {
            cpu->x87.status &= (uint16_t)~0x80ffu;
        } else if (opcode == SKR_X64_SYSTEM_FNSTSW_AX) {
            result->machine.registers[0] = (result->machine.registers[0] & ~UINT64_C(0xffff)) |
                                           cpu->x87.status;
        } else if (opcode == SKR_X64_SYSTEM_FNSTSW_MEMORY || opcode == SKR_X64_SYSTEM_FNSTCW_MEMORY) {
            uint64_t address = system_address(cpu, instruction, &result->machine);
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = 2;
            if (!stage_data(space, address, 2, DATA_WRITE, &stage, &fault) || stage.is_mmio)
                return report_access_fault(result, &fault, 2, SKR_X64_RUN_MEMORY_FAULT);
            const uint16_t word = opcode == SKR_X64_SYSTEM_FNSTSW_MEMORY ? cpu->x87.status : cpu->x87.control;
            stage.bytes[0] = (uint8_t)word;
            stage.bytes[1] = (uint8_t)(word >> 8);
            write_staged_data(&stage);
            invalidate_all_blocks(cache, result);
#endif
        } else if (opcode == SKR_X64_SYSTEM_PORT_IN || opcode == SKR_X64_SYSTEM_PORT_OUT) {
            uint64_t *registers = result->machine.registers;
            const unsigned write = opcode == SKR_X64_SYSTEM_PORT_OUT;
            const unsigned width = instruction->width;
            const uint64_t mask = UINT32_MAX >> (32u - width * 8u);
            const uint16_t port = (uint16_t)(instruction->port_from_dx
                ? registers[2] : instruction->immediate);
            uint32_t value = write ? (uint32_t)(registers[0] & mask) : 0;
            result->port_io_port = port;
            result->port_io_width = instruction->width;
            result->port_io_status = space->system->port_io
                ? space->system->port_io(space->system->port_io_context, port, width, write, &value)
                : SKR_MACHINE_UNMAPPED;
            if (result->port_io_status != SKR_MACHINE_OK) return SKR_X64_RUN_PORT_IO_FAULT;
            if (!write) {
                const uint64_t retained = width == 4 ? 0 : registers[0] & ~mask;
                registers[0] = retained | (value & mask);
            }
            ++result->port_io_accesses;
        } else if (opcode == SKR_X64_SYSTEM_INVLPG) {
            uint64_t address = system_address(cpu, instruction, &result->machine);
            if (canonical_span(address, 1)) {
#if SKR_X64_TLB_ENTRIES
                tlb_invalidate_page(space->tlb, address);
#endif
                invalidate_all_blocks(cache, result);
            }
        } else if (opcode == SKR_X64_SYSTEM_LIDT || opcode == SKR_X64_SYSTEM_LGDT) {
            uint64_t base = 0;
            uint16_t limit = 0;
            SkrX64RunStatus status = load_table_register(space, &instruction->address, cpu,
                                                          &base, &limit, result);
            if (status != SKR_X64_RUN_OK) return status;
            if (opcode == SKR_X64_SYSTEM_LGDT) {
                cpu->idt.gdtr_base = base;
                cpu->idt.gdtr_limit = limit;
                cpu->idt.gdtr_loaded = 1;
            } else {
                cpu->idt.idtr_base = base;
                cpu->idt.limit = limit;
            }
        } else if (opcode == SKR_X64_SYSTEM_SGDT) {
            SkrX64RunStatus status = store_gdtr(space, &instruction->address, cpu, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_RETURN_FAR) {
            SKR_X64_TLB_DIRTY(space);
            result->interrupt_status = skr_x64_interrupt_retfq(
                space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
            if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
                return report_descriptor_fault(result);
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_PUSH_MEMORY || opcode == SKR_X64_SYSTEM_POP_MEMORY) {
            SkrX64RunStatus status = execute_memory_stack(space, instruction, cpu, &arch, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_PUSH_REGISTER || opcode == SKR_X64_SYSTEM_POP_REGISTER ||
                   opcode == SKR_X64_SYSTEM_PUSH_IMMEDIATE || opcode == SKR_X64_SYSTEM_PUSH_FLAGS ||
                   opcode == SKR_X64_SYSTEM_PUSH_SEGMENT ||
                   is_near_call(opcode) || opcode == SKR_X64_SYSTEM_RETURN_NEAR ||
                   opcode == SKR_X64_SYSTEM_POP_FLAGS || opcode == SKR_X64_SYSTEM_LEAVE) {
            SkrX64RunStatus status = execute_near_stack(space, instruction, cpu, &arch, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_MULTIPLY || opcode == SKR_X64_SYSTEM_DIVIDE) {
            const unsigned width = instruction->width, bits = width * 8u;
            uint64_t operand = 0;
            if (instruction->address.width) {
                uint64_t address = system_address(cpu, instruction, &result->machine);
                DataStage stage = {0};
                AccessFault fault = {0};
                result->memory_address = address;
                result->memory_width = width;
                if (!stage_data(space, address, width, DATA_READ, &stage, &fault) || stage.is_mmio)
                    return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);
                /* Checked reads precede #DE. */
                read_staged_data(&stage);
                for (unsigned byte = 0; byte < width; ++byte)
                    operand |= (uint64_t)stage.bytes[byte] << (8u * byte);
            } else {
                operand = result->machine.registers[instruction->register_index];
                operand = (operand >> instruction->address.register_shift) & (UINT64_MAX >> (64 - bits));
            }
            if (opcode == SKR_X64_SYSTEM_MULTIPLY)
                multiply_pair(&result->machine, bits, operand, instruction->signed_operand);
            else if (!divide_pair(&result->machine, bits, operand, instruction->signed_operand))
                return deliver_divide_error(space, cpu, cache, result);
        } else if (near_jump) {
            uint64_t target;
            DataStage pointer = {0};
            if (opcode == SKR_X64_SYSTEM_JUMP_NEAR_MEMORY) {
                const SkrX64RunStatus status = read_near_pointer(space, &instruction->address, cpu, &pointer,
                                                                &target, result);
                if (status != SKR_X64_RUN_OK) return status;
            } else {
                target = result->machine.registers[instruction->register_index];
            }
            if (!canonical_span(target, 1)) return bad_control_target(result, target);
            skr_x64_mmu_apply_ad(&pointer.updates);
            arch.rip = target;
        } else if (is_string_opcode(opcode)) {
            int again;
            SkrX64RunStatus status = execute_string_element(space, instruction, cpu, cache,
                result, &again, string_limit, unfinished_string_steps);
            if (status != SKR_X64_RUN_OK) return status;
            result->ir_status = USIR_STATUS_OK;
            if (again) return SKR_X64_RUN_OK;
        } else if (opcode == SKR_X64_SYSTEM_WRITE_SS || opcode == SKR_X64_SYSTEM_JUMP_FAR) {
            SkrX64RunStatus status = load_segment(space, instruction, cpu, &arch, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_LAHF) {
            const uint64_t status = (export_rflags(&result->machine, cpu) & 0xd5u) | 2u;
            result->machine.registers[0] =
                (result->machine.registers[0] & ~UINT64_C(0xff00)) | (status << 8);
        } else if (opcode == SKR_X64_SYSTEM_SAHF) {
            const uint64_t status = (result->machine.registers[0] >> 8) & 0xd5u;
            const uint64_t mask = usir_flags_from_rflags(0xd5u);
            result->machine.flags =
                (result->machine.flags & ~mask) | usir_flags_from_rflags(status);
            result->machine.defined_flags |= mask;
        } else if (opcode == SKR_X64_SYSTEM_STORE_SEGMENT_MEMORY) {
            const SkrX64SegmentRegister segment = instruction->segment_register;
            const uint16_t selector = segment == SKR_X64_SEG_CS ? arch.cs
                                     : segment == SKR_X64_SEG_SS ? arch.ss
                                                               : cpu->data_selectors[segment];
            const uint64_t address = segmented_address(cpu, &instruction->address, &result->machine);
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = 2;
            if (!stage_data(space, address, 2, DATA_WRITE, &stage, &fault) || stage.is_mmio)
                return report_access_fault(result, &fault, 2, SKR_X64_RUN_MEMORY_FAULT);
            stage.bytes[0] = (uint8_t)selector;
            stage.bytes[1] = (uint8_t)(selector >> 8);
            write_staged_data(&stage);
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_WRITE_DATA_SEGMENT ||
                   opcode == SKR_X64_SYSTEM_LOAD_SEGMENT_MEMORY ||
                   opcode == SKR_X64_SYSTEM_POP_SEGMENT) {
            uint16_t selector = (uint16_t)result->machine.registers[instruction->register_index];
            const SkrX64SegmentRegister segment = instruction->segment_register;
            if (opcode == SKR_X64_SYSTEM_LOAD_SEGMENT_MEMORY) {
                const uint64_t address =
                    segmented_address(cpu, &instruction->address, &result->machine);
                DataStage stage = {0};
                AccessFault fault = {0};
                result->memory_address = address;
                result->memory_width = 2;
                if (!stage_data(space, address, 2, DATA_READ, &stage, &fault) || stage.is_mmio)
                    return report_access_fault(result, &fault, 2, SKR_X64_RUN_MEMORY_FAULT);
                copy_staged_data(&stage, 1);
                selector = (uint16_t)(stage.bytes[0] | ((unsigned)stage.bytes[1] << 8));
                skr_x64_mmu_apply_ad(&stage.updates);
            }
            const unsigned slot = instruction->operand16 ? 2u : 8u;
            if (opcode == SKR_X64_SYSTEM_POP_SEGMENT) {
                DataStage stage = {0};
                AccessFault fault = {0};
                result->memory_address = arch.rsp;
                result->memory_width = (uint8_t)slot;
                if (!stage_data(space, arch.rsp, slot, DATA_READ, &stage, &fault) || stage.is_mmio)
                    return report_access_fault(result, &fault, (uint8_t)slot, SKR_X64_RUN_MEMORY_FAULT);
                copy_staged_data(&stage, 1);
                selector = (uint16_t)(stage.bytes[0] | ((unsigned)stage.bytes[1] << 8));
                skr_x64_mmu_apply_ad(&stage.updates);
            }
            SkrX64DataDescriptor descriptor;
            SKR_X64_TLB_DIRTY(space);
            result->interrupt_status = skr_x64_interrupt_load_data_segment(
                space->machine, space->paging, &cpu->idt, selector, &descriptor, &result->interrupt);
            if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
                return report_descriptor_fault(result);
            if (opcode == SKR_X64_SYSTEM_POP_SEGMENT) arch.rsp += slot;
            cpu->data_selectors[segment] = selector;
            cpu->supervisor_data_segments &= ~(1u << segment);
            cpu->supervisor_data_segments |= descriptor.supervisor_only << segment;
            if (segment == SKR_X64_SEG_FS) cpu->segment_bases.fs = descriptor.base;
            if (segment == SKR_X64_SEG_GS) cpu->segment_bases.gs = descriptor.base;
            /* A descriptor's Accessed bit may alias code or a page-table entry. */
            if (selector >> 3) invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_LOAD_LDTR) {
            const uint16_t selector = (uint16_t)result->machine.registers[instruction->register_index];
            /* This profile never loads an LDT. A null GDT selector keeps it invalid
             * and must not read the descriptor table. Non-null loads are unsupported. */
            if (selector & ~3u) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
        } else if (opcode == SKR_X64_SYSTEM_LOAD_TR) {
            uint16_t selector = (uint16_t)result->machine.registers[instruction->register_index];
            SkrX64TaskRegister tr;
            SKR_X64_TLB_DIRTY(space);
            result->interrupt_status = skr_x64_interrupt_load_tr(
                space->machine, space->paging, &cpu->idt, selector, &tr, &result->interrupt);
            if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
                return report_descriptor_fault(result);
            cpu->idt.tr = tr;
            /* The descriptor's Busy bit may alias executable RAM or a page-table entry. */
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_READ_TR) {
            uint64_t *destination = &result->machine.registers[instruction->register_index];
            uint64_t upper = instruction->operand16 ? *destination & ~UINT64_C(0xffff) : 0;
            *destination = upper | cpu->idt.tr.selector;
            if (instruction->register_index == 4) arch.rsp = *destination;
        } else if (opcode == SKR_X64_SYSTEM_READ_SEGMENT) {
            const SkrX64SegmentRegister segment = instruction->segment_register;
            const uint16_t selector = segment == SKR_X64_SEG_CS ? arch.cs
                                     : segment == SKR_X64_SEG_SS ? arch.ss
                                                               : cpu->data_selectors[segment];
            uint64_t *destination = &result->machine.registers[instruction->register_index];
            uint64_t upper = instruction->operand16 ? *destination & ~UINT64_C(0xffff) : 0;
            *destination = upper | selector;
            if (instruction->register_index == 4) arch.rsp = *destination;
        } else if (opcode == SKR_X64_SYSTEM_READ_DR || opcode == SKR_X64_SYSTEM_WRITE_DR) {
            uint64_t *reg = &result->machine.registers[instruction->register_index];
            if (!debug_move(&cpu->debug, instruction->debug_register,
                            opcode == SKR_X64_SYSTEM_WRITE_DR, reg)) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            if (opcode == SKR_X64_SYSTEM_READ_DR && instruction->register_index == 4)
                arch.rsp = *reg;
        } else if (opcode == SKR_X64_SYSTEM_READ_CR0 ||
                   opcode == SKR_X64_SYSTEM_READ_CR2 || opcode == SKR_X64_SYSTEM_READ_CR3 ||
                   opcode == SKR_X64_SYSTEM_READ_CR4) {
            uint64_t value = space->paging->cr3;
            if (opcode == SKR_X64_SYSTEM_READ_CR0) value = skr_x64_mmu_read_cr0(space->paging);
            else if (opcode == SKR_X64_SYSTEM_READ_CR2) value = cpu->cr2;
            else if (opcode == SKR_X64_SYSTEM_READ_CR4) value = skr_x64_mmu_read_cr4(space->paging);
            result->machine.registers[instruction->register_index] = value;
            if (instruction->register_index == 4) arch.rsp = value;
            result->machine.defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
        } else if (opcode == SKR_X64_SYSTEM_WRITE_CR0 || opcode == SKR_X64_SYSTEM_WRITE_CR3 ||
                   opcode == SKR_X64_SYSTEM_WRITE_CR4) {
            uint64_t value = result->machine.registers[instruction->register_index];
            if (opcode == SKR_X64_SYSTEM_WRITE_CR0)
                result->mmu_status = skr_x64_mmu_load_cr0(space->active_paging, value);
            else if (opcode == SKR_X64_SYSTEM_WRITE_CR3)
                result->mmu_status = skr_x64_mmu_load_cr3(space->active_paging, value);
            else
                result->mmu_status = skr_x64_mmu_load_cr4(space->active_paging, value);
            if (result->mmu_status != SKR_X64_MMU_OK)
                return SKR_X64_RUN_EXECUTION_FAILED;
            result->machine.defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
            invalidate_all_blocks(cache, result);
#if SKR_X64_TLB_ENTRIES
            tlb_reset(space->tlb);
#endif
            if (opcode == SKR_X64_SYSTEM_WRITE_CR3) ++result->cr3_writes;
        }
        if (opcode != SKR_X64_SYSTEM_JUMP_FAR && opcode != SKR_X64_SYSTEM_RETURN_FAR &&
            !is_near_call(opcode) && opcode != SKR_X64_SYSTEM_RETURN_NEAR && !near_jump)
            arch.rip += instruction->length;
        arch.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        if (opcode == SKR_X64_SYSTEM_STI)
            arch.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
        else if (opcode == SKR_X64_SYSTEM_CLI)
            arch.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
    }

    unsigned shadow = !cpu->shadow && (opcode == SKR_X64_SYSTEM_WRITE_SS ||
                       (opcode == SKR_X64_SYSTEM_STI && !cpu->interrupt_enabled));
    publish_interrupt_state(&arch, result, cpu);
    cpu->shadow = shadow;
    cpu->halted = opcode == SKR_X64_SYSTEM_HLT;
    result->ir_status = USIR_STATUS_OK;
    ++result->instructions;
    return SKR_X64_RUN_OK;
}

#if SKR_X64_INLINE_MEMORY
/* The interpreter's ordinary stack instructions and near indirect transfers that
 * translated code can open a block with. */
static int opens_block(const SkrX64SystemInstruction *instruction, const uint8_t *bytes,
                       size_t size, uint64_t pc, size_t limit) {
    switch (instruction->opcode) {
    case SKR_X64_SYSTEM_CALL_NEAR_MEMORY:
    case SKR_X64_SYSTEM_JUMP_NEAR_MEMORY:
        /* The lifter takes these as candidates only, which needs room for a
         * second instruction, and does not add segment bases to them. */
        return limit > 1 && instruction->address.segment == SKR_X64_ADDRESS_FLAT;
    case SKR_X64_SYSTEM_PUSH_REGISTER:
    case SKR_X64_SYSTEM_POP_REGISTER:
    case SKR_X64_SYSTEM_CALL_NEAR:
    case SKR_X64_SYSTEM_RETURN_NEAR:
    case SKR_X64_SYSTEM_LEAVE:
        return skr_x64_stack_access_length(bytes, size, pc) == instruction->length;
    default:
#ifdef SKR_X64_XMM_BLOCKS
        /* As the lifter: a block's first guest access needs a second slot. */
        return limit > 1 && skr_x64_xmm_liftable(instruction);
#else
        return 0;
#endif
    }
}
#endif

/* What a finished block retired: the side exit's count, if it took one. */
static inline size_t block_retired(const UsirMachine *machine, size_t whole) {
#if SKR_X64_INLINE_MEMORY
    if (machine->side_exit_retired == SKR_X64_FIRST_SITE) return 0;
    if (machine->side_exit_retired) return (size_t)machine->side_exit_retired;
#else
    (void)machine;
#endif
    return whole;
}

#if defined(SKR_X64_NATIVE_BORROWED) && defined(SKR_X64_NATIVE_FIXED_CACHE) && \
    (defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)) && \
    !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_PROFILE)
#define X64_SHORT_PATH 1
/* The common block on its own: a paged native hit whose bytes sit in a resident
 * executable page and which stages no memory operand. It does for that block
 * exactly what the general loop does, in a frame small enough for the compiler
 * to keep in registers. -1 means nothing was done and the general loop must
 * take the block; otherwise the value is the run status, OK for a retired one. */
/* SKR_X64_CHAIN_BLOCKS: after one block, go straight on to the next while it is
 * also a fast-path hit, instead of returning to the general loop. The value is
 * the most blocks run between two visits there, which is how late an interrupt
 * or a clock sample can be. Every block's guest bytes are still verified. */
#ifndef SKR_X64_CHAIN_BLOCKS
#define SKR_X64_CHAIN_BLOCKS 1
#endif
#ifndef SKR_X64_DIRECT_TRANSFERS
#define SKR_X64_DIRECT_TRANSFERS 1
#endif
#if SKR_X64_DIRECT_TRANSFERS && SKR_X64_INLINE_MEMORY && SKR_X64_TLB_ENTRIES
/* A block that begins with RET, JMP or CALL rel is that instruction alone and
 * needs no translated code: the kernel's return thunk is such a RET. Zero leaves
 * anything but a plain completion (a table miss, an unaligned stack, a
 * non-canonical target, bytes not resident) to the translated block, which
 * reports faults and fills the tables. */
static inline int run_direct_transfer(const AddressSpace *space, SkrX64RunResult *result,
                                      uint64_t pc) {
    const uint8_t *code = fetch_resident(space, pc, 1);
    if (!code) code = refill_resident(space, pc, 1);
    if (!code) return 0;
    uint8_t opcode = *code;
    uint64_t target;
    size_t length;
#if SKR_X64_CHAIN_BLOCKS > 1
    /* CALL and JMP through a register (FF /2 and /4, mod 11), with an optional
     * REX.B or NOTRACK prefix: how function pointers and jump tables leave. */
    const size_t prefix = opcode == 0x41 || opcode == 0x3e;
    if (opcode == 0xff || prefix) {
        length = 2 + prefix;
        if (!(code = fetch_resident(space, pc, length)) || code[prefix] != 0xff) return 0;
        const uint8_t modrm = code[prefix + 1];
        if ((modrm & 0xf8) != 0xd0 && (modrm & 0xf8) != 0xe0) return 0;
        target = result->machine.registers[(modrm & 7) + (code[0] == 0x41 ? 8 : 0)];
        opcode = (modrm & 0xf8) == 0xd0 ? 0xe8 : 0xe9;
    } else
#endif
    {
        if (opcode != 0xc3 && opcode != 0xe8 && opcode != 0xe9 && opcode != 0xeb) return 0;
        length = opcode == 0xc3 ? 1 : opcode == 0xeb ? 2 : 5;
        if (length > 1 && !(code = fetch_resident(space, pc, length))) return 0;
        target = pc + length;
        if (opcode == 0xeb) {
            target += (uint64_t)(int64_t)(int8_t)code[1];
        } else if (opcode != 0xc3) {
            uint32_t displacement;
            memcpy(&displacement, code + 1, sizeof displacement);
            target += (uint64_t)(int64_t)(int32_t)displacement;
        }
    }
    SkrX64Tlb *tlb = space->tlb;
    uint64_t *rsp = &result->machine.registers[4];
    if (opcode == 0xc3 || opcode == 0xe8) {
        const uint64_t address = opcode == 0xc3 ? *rsp : *rsp - 8;
        if (address & 7u) return 0;
        const size_t slot = (size_t)(address >> 12) & (SKR_X64_TLB_ENTRIES - 1u);
        const uint64_t tag = USIR_TLB_TAG(address);
        const unsigned user = space->cpl == 3;
        if (opcode == 0xc3) {
            if (tlb->host_read[user][slot].tag != tag) return 0;
            memcpy(&target, (const void *)(uintptr_t)(address + tlb->host_read[user][slot].addend),
                   sizeof target);
            GUEST_LOADED();
            if (!canonical_span(target, 1)) return 0;
            *rsp = address + 8;
        } else {
            if (!canonical_span(target, 1) || tlb->host_write[user][slot].tag != tag) return 0;
            const uint64_t pushed = pc + length;
            GUEST_STORING();
            memcpy((void *)(uintptr_t)(address + tlb->host_write[user][slot].addend), &pushed,
                   sizeof pushed);
            *rsp = address;
        }
    } else if (!canonical_span(target, 1)) {
        return 0;
    }
    result->machine.next_pc = target;
    result->guest_pc = target;
    ++result->instructions;
    ++result->native_blocks;
    return 1;
}
#endif

#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
/* Where generated exits may go without this dispatcher: blocks whose guest
 * bytes cannot change (a page the guest may not write, not shared with another
 * mapping) and which cannot fail part-way. One guest thread.
 *
 * The bytes and mappings change only between runs, so each run starts empty.
 * A translation is only overwritten by the ring coming round: one is linked
 * while younger than 3/4 of the ring, and the table is emptied before the head
 * has moved another 1/8, so a linked block is never older than 7/8. */
static struct { uint64_t pc, entry; } chain_table[USIR_CHAIN_ENTRIES];
static uint64_t chain_asked[256]; /* see chain_wants */
static uint16_t chain_used[USIR_CHAIN_ENTRIES / 4];
static size_t chain_count;
static uint64_t chain_head;
#define CHAIN_SPAN (1 << 16) /* instructions between visits to the dispatcher */

#ifdef SKR_X64_DIRECT_LINKS
/* A fixed-target exit branches straight to its target's code once the
 * dispatcher has seen it leave. Those branches are undone whenever the table is
 * emptied, under the same age rule. */
enum { CHAIN_LINKS = 1 << 15 };
static struct { uint32_t *site; uint32_t word; uint64_t position; } chain_linked[CHAIN_LINKS];
static size_t chain_linked_count;
static uint8_t *chain_ring;

static void chain_unlink_all(void) {
    if (!chain_linked_count) return;
    const uint64_t head = *skr_x64_packed_head(chain_ring);
    for (size_t i = 0; i < chain_linked_count; ++i) {
        /* A block the ring has reached again holds something else by now. */
        if (head - chain_linked[i].position >=
                SKR_X64_PACKED_RING_BYTES - 2u * SKR_X64_PACKED_BLOCK_BYTES ||
            *chain_linked[i].site != chain_linked[i].word)
            continue;
        *chain_linked[i].site = chain_linked[i].word >> 31 ? SKR_X64_UNLINKED_CALL
                                                           : SKR_X64_UNLINKED;
        SKR_X64_SYNC_CODE(chain_linked[i].site, 4);
    }
    chain_linked_count = 0;
}

/* site: an unlinked branch in the ring; entry: where it should go. */
static void chain_link(uint8_t *ring, uint64_t address, const uint8_t *entry) {
    uint32_t *const site = (uint32_t *)(uintptr_t)address;
    const size_t offset = (size_t)((const uint8_t *)site - ring);
    const uint64_t head = *skr_x64_packed_head(ring);
    if (chain_linked_count == CHAIN_LINKS || offset >= SKR_X64_PACKED_RING_BYTES ||
        offset > head || (*site != SKR_X64_UNLINKED && *site != SKR_X64_UNLINKED_CALL))
        return;
    /* A call's site stays a bl: bit 31 of the word says which it was. */
    const uint32_t word = (*site & UINT32_C(0x80000000)) | UINT32_C(0x14000000) |
                          ((uint32_t)((entry - (const uint8_t *)site) / 4) & 0x03ffffffu);
    chain_ring = ring;
    chain_linked[chain_linked_count].site = site;
    chain_linked[chain_linked_count].word = word;
    chain_linked[chain_linked_count].position = head - (head - offset) % SKR_X64_PACKED_RING_BYTES;
    ++chain_linked_count;
    *site = word;
    SKR_X64_SYNC_CODE(site, 4);
}
#endif

#ifdef SKR_X64_RETURN_CACHE
/* Recent guest calls, see UsirMachine.ret_sp: the address each returns to and
 * where in the calling block to go on. That code only says "continue at this
 * address", so an entry is good for as long as the block is in the code ring:
 * the ring is emptied with the chain table, under the same age rule. The empty
 * key is not canonical, so no return address equals it. */
static _Alignas(1024) struct { uint64_t key, host; } ret_ring[64];

static void ret_clear(void) {
    for (size_t i = 0; i < 64; ++i) ret_ring[i].key = UINT64_C(1) << 63;
}
#endif

static void chain_clear(void) {
#ifdef SKR_X64_DIRECT_LINKS
    chain_unlink_all();
#endif
    if (chain_count < sizeof chain_used / sizeof *chain_used) {
        for (size_t i = 0; i < chain_count; ++i)
            chain_table[chain_used[i]].pc = chain_table[chain_used[i]].entry = 0;
    } else {
        memset(chain_table, 0, sizeof chain_table); /* the list overflowed */
    }
    chain_count = 0;
    chain_table[0].pc = 1; /* hashes elsewhere, so no empty slot can match */
#ifdef SKR_X64_RETURN_CACHE
    ret_clear();
#endif
    memset(chain_asked, 0, sizeof chain_asked);
}

/* Whether the next chain to reach pc should find a block there and cannot yet.
 * The C shortcut for transfers leaves nothing behind to jump to, so taking it
 * would end every such chain at pc for as long as this lasts. A cached block is
 * run once, which links it; a missing one (only ever jumped to, it ages out of
 * the ring unused) is asked for once between two clearings of the table.
 * translating: the caller returns without a block, so one is made now. */
static inline int chain_wants(const SkrX64FixedCacheEntry *be, uint64_t pc,
                              int translating) {
    if (chain_table[(size_t)(pc ^ pc >> 12) & (USIR_CHAIN_ENTRIES - 1u)].pc == pc) return 0;
    if (be)
        return be->cannot_fail && !be->needs_defined && !be->has_access &&
               be->lift.end != SKR_X64_LIFT_RETURN;
    uint64_t *const asked = &chain_asked[(size_t)(pc ^ pc >> 8) & 255u];
    if (*asked == pc) return 0;
    /* Only the visit that leads to a translation uses the request up: one that
     * is part-way through a run goes back to the caller first. */
    if (translating) *asked = pc;
    return 1;
}

/* Called just before each execution that may follow links. */
static inline int64_t chain_arm(UsirMachine *machine, uint64_t head, size_t left) {
    if (head - chain_head > SKR_X64_PACKED_RING_BYTES / 8) {
        chain_clear();
        chain_head = head;
    }
    machine->chain_table = chain_table;
#ifdef SKR_X64_RETURN_CACHE
    if (!ret_ring[0].host && !ret_ring[0].key) ret_clear();
    /* Keep the position from run to run; a fresh machine has none. */
    if ((machine->ret_sp & ~UINT64_C(1023)) != (uint64_t)(uintptr_t)ret_ring)
        machine->ret_sp = (uint64_t)(uintptr_t)ret_ring;
#endif
    return machine->chain_left = (int64_t)(left < CHAIN_SPAN ? left : CHAIN_SPAN);
}

/* 4 KiB pages only, as the runtime builds them; bit 9 of the leaf marks a
 * shared mapping. Anything unexpected counts as changeable. */
static int chain_immutable(const AddressSpace *space, uint64_t linear, size_t size) {
    if (!space->paging || !space->machine || !size) return 0;
    for (uint64_t page = linear >> 12; page <= (linear + size - 1) >> 12; ++page) {
        uint64_t table = space->paging->cr3 & UINT64_C(0x000ffffffffff000), entry = 0;
        for (unsigned level = 0; level < 4; ++level) {
            const uint64_t index = (page >> (27 - 9 * level)) & 0x1ff;
            if (skr_machine_read_le(space->machine, table + index * 8, 8, &entry) !=
                    SKR_MACHINE_OK || !(entry & 1u) || (level < 3 && (entry & 0x80u)))
                return 0;
            table = entry & UINT64_C(0x000ffffffffff000);
        }
        if (entry & (2u | 0x200u)) return 0;
    }
    return 1;
}
#endif

#define SKR_X64_RESIDENT_SYSCALL (-2) /* left in front of a SYSCALL */
static __attribute__((noinline)) int run_resident_block(
    const AddressSpace *space, SkrX64RunResult *result, SkrX64FixedCacheEntry *slots,
    uint8_t *victim, uint8_t *scratch, uint64_t pc, size_t available, size_t limit,
    uint64_t code_start, size_t code_size, size_t instruction_budget,
    unsigned chain, int *stalled) {
    const int system = space->system != NULL;
    int taken = -1; /* What to report if the next block is not for this path. */
#ifdef SKR_X64_DIRECT_LINKS
    /* The unlinked branches the last block left by, waiting for its target. */
    uint64_t from_site = 0, from_elided = 0;
#endif
    for (;;) {
#ifdef SKR_X64_FIXED_CACHE_PACKED
    const uint64_t head = *skr_x64_packed_head(scratch);
#endif
    const size_t first = (skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS) *
                         SKR_X64_FIXED_CACHE_WAYS;
    unsigned way = 0;
    size_t size = 0;
    for (; way < SKR_X64_FIXED_CACHE_WAYS; ++way) {
#ifdef SKR_X64_FIXED_CACHE_PACKED
        /* Expire only the ways looked at, so that a hit in the first one does
         * not load the second. Every other user expires the whole set first. */
        skr_x64_packed_expire(slots + first + way, head);
#endif
        size = skr_x64_fixed_cache_prefix_size(slots + first + way, pc, available, limit, system);
        if (size) break;
    }
#if SKR_X64_DIRECT_TRANSFERS && SKR_X64_INLINE_MEMORY && SKR_X64_TLB_ENTRIES
    if (system && space->tlb && !space->tlb->dirty &&
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
        !chain_wants(size ? slots + first + way : NULL, pc, taken < 0) &&
#endif
#ifdef SKR_X64_DIRECT_LINKS
        !(from_site && size) && /* run it, so that the branch here can be linked */
#endif
        run_direct_transfer(space, result, pc)) {
        *stalled = 0;
        taken = SKR_X64_RUN_OK;
#ifdef SKR_X64_DIRECT_LINKS
        from_site = 0; /* it led to pc, not to where this goes on */
#endif
        goto advance;
    }
#endif
    if (!size) return taken;
    SkrX64FixedCacheEntry *be = slots + first + way;
    if (be->has_access || be->lift.end == SKR_X64_LIFT_RETURN ||
        (SKR_X64_CHAIN_BLOCKS <= 1 && be->lift.end == SKR_X64_LIFT_UNSUPPORTED))
        return taken;
    if (!resident_matches(space, pc, skr_x64_fixed_cache_bytes(be), size)) return taken;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    const SkrX64RunMode mode = SKR_X64_RUN_NATIVE;
    for (unsigned skipped = 0; skipped < way; ++skipped)
        skr_x64_fixed_cache_count_prefix_skip(&result->fixed_cache, slots + first + skipped,
                                              pc, available, limit, system);
#endif
    FIXED_DIAG_INC(prefix_probes);
    FIXED_DIAG_INC(prefix_matches);
    FIXED_DIAG_INC(lookups);
    FIXED_DIAG_INC(hit_prefix);

    /* The block runs on the live state, so it is copied once, not four times.
     * The copy is what a block that failed part-way is rolled back to; a block
     * with no failing path needs none. */
    const int rollback = !be->cannot_fail ||
        (result->machine.defined_flags & be->needs_defined) != be->needs_defined;
    UsirMachine before;
    if (rollback) before = result->machine;
    UsirMachine *const next = &result->machine;
#if SKR_X64_INLINE_MEMORY
    static const struct { uint64_t tag, addend; } no_load_table[SKR_X64_TLB_ENTRIES];
    next->load_table = space->tlb ? (const void *)space->tlb->host_read[space->cpl == 3]
                                  : (const void *)no_load_table;
    next->store_table = space->tlb ? (const void *)space->tlb->host_write[space->cpl == 3]
                                   : (const void *)no_load_table;
    next->side_exit_retired = 0;
    next->miss_context = (void *)space;
    next->miss_handler = inline_tlb_miss;
#endif
    SkrNativeCodeResult execution;
    uint8_t *slot;
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
    int64_t armed;
#endif
#ifdef SKR_X64_FIXED_CACHE_PACKED
    if (*skr_x64_packed_head(scratch) - be->code_pos >
            SKR_X64_PACKED_RING_BYTES - SKR_X64_PACKED_RING_BYTES / 4 &&
        be->uses >= 2) {
        slot = skr_x64_packed_promote(scratch, be);
        const uint64_t pe = skr_native_code_fixed_pe();
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
        armed = chain_arm(next, *skr_x64_packed_head(scratch),
                          instruction_budget - result->instructions);
#endif
#ifdef SKR_X64_DIRECT_LINKS
        from_site = 0; /* the block that moved may be the one they are in */
        next->link_site = next->link_elided = 0;
#endif
        result->native_status = skr_native_code_execute_machine(slot, be->code_size,
                                                                next, &execution);
        be->published_pe = pe;
    } else {
        slot = scratch + (size_t)(be->code_pos % SKR_X64_PACKED_RING_BYTES);
#ifdef SKR_AARCH64_STATIC_REGS
        const int rewritten = skr_x64_packed_optimize(slot, be);
#else
        const int rewritten = 0;
#endif
        if (be->uses != UINT32_MAX) ++be->uses;
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
        const uint64_t head_now = *skr_x64_packed_head(scratch);
        armed = chain_arm(next, head_now, instruction_budget - result->instructions);
        const size_t link = (size_t)(pc ^ pc >> 12) & (USIR_CHAIN_ENTRIES - 1u);
        /* Past `mov x17,x0`; bit 0 tells exits they may leave the flags unwritten. */
        const uint64_t entry = ((uintptr_t)slot + 4) | (be->overwrites_flags != 0);
        if ((chain_table[link].pc != pc || chain_table[link].entry != entry) &&
            be->cannot_fail && !be->needs_defined &&
            head_now - be->code_pos <= SKR_X64_PACKED_RING_BYTES / 4 * 3 &&
            chain_immutable(space, pc, size)) {
            if (!chain_table[link].entry &&
                chain_count < sizeof chain_used / sizeof *chain_used)
                chain_used[chain_count++] = (uint16_t)link;
            chain_table[link].pc = pc;
            chain_table[link].entry = entry;
        }
#endif
#ifdef SKR_X64_DIRECT_LINKS
        if (rewritten) from_site = 0; /* its own branches have moved */
        if (from_site && be->cannot_fail && !be->needs_defined &&
            head_now - be->code_pos <= SKR_X64_PACKED_RING_BYTES / 4 * 3 &&
            chain_immutable(space, pc, size))
            chain_link(scratch, be->overwrites_flags && from_elided ? from_elided : from_site,
                       slot + 4);
        from_site = 0;
        next->link_site = next->link_elided = 0;
#endif
#if SKR_X64_CHAIN_BLOCKS > 1 && defined(SKR_NATIVE_CODE_BARE_METAL_TEST) && \
    defined(__aarch64__)
        /* One coherent execution context and a slot this cache published: the
         * per-call checks of execute_fixed have nothing left to find. */
        if (!rewritten) {
#ifdef SKR_AARCH64_STATIC_REGS
            execution.machine_status = skr_aarch64_static_enter(next, slot);
#else
            execution.machine_status =
                ((UsirStatus (*)(UsirMachine *))(uintptr_t)slot)(next);
#endif
            execution.executed = 1;
            result->native_status =
                (unsigned)execution.machine_status > (unsigned)USIR_STATUS_NO_TERMINATOR
                    ? SKR_NATIVE_CODE_INVALID_RETURN : SKR_NATIVE_CODE_OK;
        } else {
            result->native_status = skr_native_code_execute_machine(slot, be->code_size,
                                                                    next, &execution);
        }
#else
        result->native_status =
            rewritten ? skr_native_code_execute_machine(slot, be->code_size, next, &execution)
                      : skr_native_code_execute_fixed_hit_in_place(
                            slot, be->code_size, be->published_pe, next, &execution);
#endif
    }
#else
#ifdef SKR_X64_FIXED_CACHE_DENSE
    slot = scratch + (size_t)(be - slots) * SKR_X64_FIXED_CACHE_SLOT_BYTES;
#else
    slot = scratch + (size_t)(be - slots) * X64_CODE_CAPACITY;
#endif
    result->native_status = skr_native_code_execute_fixed_hit_in_place(
        slot, be->code_size, be->published_pe, next, &execution);
#endif
    if (result->native_status == SKR_NATIVE_CODE_OK) {
        ++result->cache_hits;
        if (execution.executed) skr_x64_fixed_cache_touch(slots, victim, be);
    }
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
    /* Every exit taken, this block's and any it went on to, has counted. */
    const size_t chained = (size_t)(armed - next->chain_left);
    next->chain_left = 0; /* no other path may follow links */
#endif
#ifdef SKR_X64_DIRECT_LINKS
    from_site = next->link_site;
    from_elided = next->link_elided;
#endif
    result->ir_status = execution.machine_status;
    const int failed = result->native_status != SKR_NATIVE_CODE_OK ||
                       result->ir_status != USIR_STATUS_OK || !next->exited || next->exception;
    if (failed && rollback) result->machine = before;
    if (result->native_status == SKR_NATIVE_CODE_UNAVAILABLE)
        return SKR_X64_RUN_NATIVE_UNAVAILABLE;
    if (failed) {
        result->stop_opcode = be->lift.stop_opcode;
        return result->ir_status == USIR_STATUS_MEMORY_FAULT
                   ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_EXECUTION_FAILED;
    }
#if SKR_X64_INLINE_MEMORY
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
    const size_t retired = chained;
#else
    const size_t retired = block_retired(next, be->lift.instruction_count);
#endif
    next->load_table = NULL;
    next->store_table = NULL;
    next->miss_context = NULL;
    next->miss_handler = NULL;
    next->side_exit_retired = 0;
#else
    const size_t retired = block_retired(next, be->lift.instruction_count);
#endif
    *stalled = !retired;
    result->native_blocks += retired != 0; /* A block left before its first instruction ran none. */
    result->instructions += retired;
    result->guest_pc = next->next_pc;
    taken = SKR_X64_RUN_OK;
    if (!retired) return taken;
#ifdef SKR_X64_SYSCALL_EXIT
    if (next->system_exit) {
        next->system_exit = 0;
        return SKR_X64_RESIDENT_SYSCALL;
    }
#endif
#if SKR_X64_DIRECT_TRANSFERS && SKR_X64_INLINE_MEMORY && SKR_X64_TLB_ENTRIES
advance:
#endif
    if (!--chain || result->instructions >= instruction_budget) return taken;
    pc = result->guest_pc;
    if (pc < code_start || pc - code_start >= code_size) return taken;
    available = code_size - (size_t)(pc - code_start);
    if (available > X64_DECODE_WINDOW) available = X64_DECODE_WINDOW;
    limit = instruction_budget - result->instructions;
    if (limit > SKR_X64_MAX_BLOCK_INSTRUCTIONS) limit = SKR_X64_MAX_BLOCK_INSTRUCTIONS;
#if SKR_X64_TLB_ENTRIES
    if (space->tlb && space->tlb->dirty) return taken;
#endif
    }
}
#endif

/* What the system decoder said of instructions this run has interpreted. The
 * answer depends only on the bytes and pc, so matching bytes are enough, and a
 * pc known to be interpreted need not be looked for among the blocks first. */
enum { INTERPRETED_ENTRIES = 16 };
typedef struct Interpreted {
    uint64_t pc;
    uint8_t length;
    uint8_t bytes[15];
    SkrX64SystemInstruction decoded;
} Interpreted;

static SkrX64SystemInstruction recall_or_decode(const Interpreted *known,
                                                const uint8_t *bytes, size_t size,
                                                uint64_t pc) {
    if (known->length && known->pc == pc && size >= known->length &&
        !memcmp(known->bytes, bytes, known->length))
        return known->decoded;
    return skr_x64_decode_system(bytes, size, pc);
}

static SkrX64RunStatus run_code(const uint8_t *code, size_t code_size,
                                uint64_t code_start, uint64_t entry,
                                size_t instruction_budget, SkrX64RunMode mode,
                                const AddressSpace *mapping,
                                const uint64_t initial_registers[16],
                                SkrX64RunResult *result) {
    if (!result) return SKR_X64_RUN_INVALID_ARGUMENT;
    AddressSpace active_space = *mapping;
    const AddressSpace *space = &active_space;
    int kept = 0;
#if SKR_X64_TLB_ENTRIES
    /* Optional: without it every access simply walks. */
    __attribute__((cleanup(tlb_release))) SkrX64Tlb *tlb = NULL;
    if (active_space.paging)
        tlb = tlb_acquire(active_space.machine, active_space.paging,
                          active_space.system && active_space.system->host_syscalls
                              ? active_space.system->mapping_generation : NULL, &kept);
    active_space.tlb = tlb;
#endif
    *result = (SkrX64RunResult){.guest_pc = entry};
#if defined(SKR_X64_CHAIN_LINKS) && SKR_X64_CHAIN_BLOCKS > 1
    if (!kept) {
        chain_clear(); /* mappings and permissions may have changed */
        chain_head = 0;
    }
#endif
    (void)kept;
    if ((!code && !space->paging) || !canonical_span(code_start, code_size) ||
        !instruction_budget)
        return SKR_X64_RUN_INVALID_ARGUMENT;
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
    const int paired = space->system && space->system->canonical_pair;
    if (paired && (space->system->canonical_pair != 1 || !space->paging ||
                   code_size != (UINT64_C(1) << 47) ||
                   (code_start && code_start != UINT64_C(0xffff800000000000))))
        return SKR_X64_RUN_INVALID_ARGUMENT;
#endif
#ifdef SKR_X64_REFERENCE_ONLY
    if (mode != SKR_X64_RUN_REFERENCE) return SKR_X64_RUN_INVALID_ARGUMENT;
#else
    if (mode != SKR_X64_RUN_REFERENCE && mode != SKR_X64_RUN_NATIVE)
        return SKR_X64_RUN_INVALID_ARGUMENT;
    if (mode == SKR_X64_RUN_NATIVE) {
        const SkrNativeCodeCapability capability =
            skr_native_code_capability();
#ifdef SKR_X64_NATIVE_BORROWED
        if (capability !=
            SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE) {
#else
        if (capability == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
#endif
            result->native_status = SKR_NATIVE_CODE_UNAVAILABLE;
            return SKR_X64_RUN_NATIVE_UNAVAILABLE;
        }
    }
#endif

    UsirProgram program;
#ifdef SKR_X64_REFERENCE_BORROWED
    UsirInstruction reference_instructions[SKR_X64_REFERENCE_INSTRUCTION_CAPACITY];
    UsirType reference_types[SKR_X64_REFERENCE_VALUE_CAPACITY];
    uint64_t reference_values[SKR_X64_REFERENCE_VALUE_CAPACITY + 1];
    if (usir_program_init_borrowed(&program, reference_instructions,
            SKR_X64_REFERENCE_INSTRUCTION_CAPACITY, reference_types,
            SKR_X64_REFERENCE_VALUE_CAPACITY) != USIR_STATUS_OK)
        return SKR_X64_RUN_OUT_OF_MEMORY;
#else
    usir_program_init(&program);
#endif
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#ifdef SKR_X64_FIXED_CACHE_DENSE
    SkrX64FixedCacheEntry *borrowed = NULL;
    uint8_t *borrowed_victim = NULL;
#else
    SkrX64FixedCacheEntry *borrowed = borrowed_slots;
#endif
    int borrowed_lease = 0, session_call = 0;
#endif
#if defined(SKR_X64_REFERENCE_ONLY) || defined(SKR_X64_NATIVE_BORROWED)
    const int cache_ready = 0;
#else
    /* A one-instruction reference system call cannot reuse this call-local
     * cache. Keep the native and multi-instruction paths unchanged. */
    const int single_reference_step = space->system &&
        mode == SKR_X64_RUN_REFERENCE && instruction_budget == 1;
    const int cache_ready = !single_reference_step &&
        skr_block_cache_init(&cache, X64_CACHE_ENTRIES,
                             X64_CACHE_BYTES) == SKR_BLOCK_CACHE_OK;
#endif
    SkrNativeCodeStatus cache_cleanup = SKR_NATIVE_CODE_OK;
#ifndef SKR_X64_REFERENCE_ONLY
    uint8_t *scratch = NULL;
#endif
    SkrX64RunStatus status = SKR_X64_RUN_OK;
#ifndef SKR_X64_REFERENCE_ONLY
    if (mode == SKR_X64_RUN_NATIVE) {
#ifdef SKR_X64_NATIVE_BORROWED
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        if (space->fixed_session) {
            if (__atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != space->fixed_session ||
                !skr_x64_fixed_cache_acquire(&space->fixed_session->call)) {
                result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
                status = SKR_X64_RUN_EXECUTION_FAILED;
                goto done;
            }
            session_call = 1;
            if (__atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != space->fixed_session) {
                result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
                status = SKR_X64_RUN_EXECUTION_FAILED;
                goto done;
            }
        } else {
            if (!skr_x64_fixed_cache_acquire(&borrowed_arena_busy)) {
                result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
                status = SKR_X64_RUN_EXECUTION_FAILED;
                goto done;
            }
            borrowed_lease = 1;
#ifndef SKR_X64_FIXED_CACHE_DENSE
            memset(borrowed_slots, 0, sizeof borrowed_slots);
#endif
        }
#endif
        const uintptr_t arena =
            (uintptr_t)(SKR_NATIVE_CODE_BARE_METAL_BASE);
        if (!arena ||
            (arena & (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1u)) != 0 ||
#ifdef SKR_X64_NATIVE_FIXED_CACHE
            arena > UINTPTR_MAX - (size_t)(SKR_NATIVE_CODE_BARE_METAL_BYTES) ||
#ifdef SKR_X64_FIXED_CACHE_DENSE
            (space->fixed_session && arena != borrowed_storage_base) ||
#endif
            (space->fixed_session && arena != space->fixed_session->arena)) {
#else
            arena > UINTPTR_MAX - X64_CODE_CAPACITY) {
#endif
            result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
            status = SKR_X64_RUN_EXECUTION_FAILED;
            goto done;
        }
        scratch = (uint8_t *)arena;
#ifdef SKR_X64_FIXED_CACHE_DENSE
        borrowed = skr_x64_dense_entries(scratch);
        borrowed_victim = skr_x64_dense_victims(scratch);
        if (borrowed_lease) skr_x64_dense_reset(scratch);
#endif
#else
        scratch = malloc(X64_CODE_CAPACITY);
        if (!scratch || !cache_ready) {
            status = SKR_X64_RUN_OUT_OF_MEMORY;
            goto done;
        }
#endif
    }
#endif

    if (initial_registers)
        memcpy(result->machine.registers, initial_registers,
               16 * sizeof result->machine.registers[0]);
    result->machine.defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS;
    SystemCpu cpu = {.last_divide_error_retirement = SIZE_MAX,
                     .last_page_fault_retirement = SIZE_MAX,
                     .last_general_protection_retirement = SIZE_MAX};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    cpu.last_fp_fault_retirement = SIZE_MAX;
#endif
#ifdef SKR_X64_XMM_BLOCKS
    result->machine.xmm = &cpu.fx.xmm[0][0]; /* Cleared again before returning. */
    result->machine.mxcsr = &cpu.fx.mxcsr;
    float_flags_clear();
#endif
    if (space->state) {
        import_rflags(&result->machine, space->state->rflags, space->state->defined_flags);
        cpu.idt = space->system->idt;
        cpu.syscall = space->state->syscall;
        cpu.debug = space->state->debug;
        cpu.tsc_base = space->state->tsc;
        cpu.x87 = space->state->x87.initialized ? space->state->x87 :
            (SkrX64X87Environment){.control = 0x037f, .tag = 0xffff, .initialized = 1};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        cpu.fx = space->state->fx.initialized ? space->state->fx :
                 (struct SkrX64DiagnosticFx){.mxcsr = 0x1f80, .initialized = 1};
#endif
        cpu.segment_bases = space->state->segment_bases;
        cpu.data_selectors[SKR_X64_SEG_ES] = space->state->es;
        cpu.data_selectors[SKR_X64_SEG_DS] = space->state->ds;
        cpu.data_selectors[SKR_X64_SEG_FS] = space->state->fs;
        cpu.data_selectors[SKR_X64_SEG_GS] = space->state->gs;
        cpu.supervisor_data_segments = space->state->supervisor_data_segments;
        if (space->state->idtr_loaded) {
            cpu.idt.idtr_base = space->state->idtr_base;
            cpu.idt.limit = space->state->idtr_limit;
        }
        if (space->state->gdtr_loaded) {
            cpu.idt.gdtr_base = space->state->gdtr_base;
            cpu.idt.gdtr_limit = space->state->gdtr_limit;
            cpu.idt.gdtr_loaded = 1;
        }
        if (space->state->segments_loaded) {
            cpu.idt.cs = space->state->cs;
            cpu.idt.ss = space->state->ss;
        }
        if (space->state->tr.selector) cpu.idt.tr = space->state->tr;
        cpu.cr2 = space->state->cr2;
        cpu.page_fault_return_rsp = space->state->page_fault_return_rsp;
        cpu.page_fault_active = space->state->page_fault_active;
        if (space->state->page_fault_no_progress)
            cpu.last_page_fault_retirement = 0;
        cpu.interrupt_enabled =
            (space->state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) != 0;
        cpu.resume_flag = (space->state->rflags & SKR_X64_INTERRUPT_RFLAGS_RF) != 0;
        cpu.id_flag = (space->state->rflags & SKR_X64_SYSTEM_RFLAGS_ID) != 0;
        cpu.shadow = space->state->interrupt_shadow;
        cpu.halted = space->state->halted;
    }
    size_t pending_string_steps = 0;
    /* A block left before its first instruction: interpret that one. */
    uint64_t stalled_pc = 0;
    int stalled = 0;
    Interpreted interpreted[INTERPRETED_ENTRIES];
    for (unsigned i = 0; i < INTERPRETED_ENTRIES; ++i) interpreted[i].length = 0;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    size_t progress_loops = 0;
    SkrX64ProgressSchedule progress_schedule = {0};
#endif
    SKR_PROF_START(prof_run);
    while (result->instructions < instruction_budget) {
#ifdef SKR_LINUX_DIRECT_PROGRESS
        ++progress_loops;
        if (space->system && space->system->progress_observer &&
            skr_x64_progress_due(
                &progress_schedule, result->instructions, progress_loops,
                space->system->progress_instruction_interval,
                space->system->progress_loop_interval))
            space->system->progress_observer(
                space->system->progress_context, result, progress_loops);
#endif
        if (cache_cleanup != SKR_NATIVE_CODE_OK) {
            status = SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
        if (space->system) {
            status = poll_interrupt(space, &cpu, &cache, result);
            if (status != SKR_X64_RUN_OK) goto finish;
            if (cpu.halted) {
                status = SKR_X64_RUN_HALTED;
                goto finish;
            }
            active_space.cpl = cpu.idt.cs & 3u;
        }
#if SKR_X64_INLINE_MEMORY
        /* Only instructions that end a block change these. */
        result->machine.segment_base[0] = cpu.segment_bases.fs;
        result->machine.segment_base[1] = cpu.segment_bases.gs;
#endif
        uint64_t pc = result->guest_pc;
#if SKR_X64_TLB_ENTRIES
        if (space->tlb && space->tlb->dirty) tlb_settle(space->tlb);
#if SKR_X64_INLINE_MEMORY && defined(SKR_X64_INLINE_MEMORY_CHECK)
        tlb_check_host(space->tlb, space->machine);
#endif
#endif
        SKR_PROF_START(prof_fetch);
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
        /* Select the window before calculating the decode limit. Keep
         * the complete linear PC for fetch, translation and cache keys.
         * The hole between the windows fails the normal range check. */
        if (paired)
            code_start = pc >> 63 ? UINT64_C(0xffff800000000000) : 0;
#endif
        if (pc < code_start || pc - code_start >= code_size) {
            status = SKR_X64_RUN_INVALID_PC;
            goto finish;
        }
        size_t offset = (size_t)(pc - code_start);
        size_t available = code_size - offset;
        if (available > X64_DECODE_WINDOW) available = X64_DECODE_WINDOW;
        size_t remaining = instruction_budget - result->instructions;
        size_t limit = remaining < SKR_X64_MAX_BLOCK_INSTRUCTIONS
                           ? remaining : SKR_X64_MAX_BLOCK_INSTRUCTIONS;
        if (cpu.shadow) limit = 1;
        const int interpret_here = stalled && pc == stalled_pc;
        stalled = 0;
        (void)interpret_here; /* Only builds with a translated-block cache read it. */
        Interpreted *const known = &interpreted[(pc ^ pc >> 4) & (INTERPRETED_ENTRIES - 1u)];
#ifdef X64_SHORT_PATH
        const uint8_t *seen = known->length && known->pc == pc
                                  ? fetch_resident(space, pc, known->length) : NULL;
        if (space->paging && mode == SKR_X64_RUN_NATIVE && !interpret_here &&
            !(seen && !memcmp(seen, known->bytes, known->length))) {
            const int taken = run_resident_block(space, result, borrowed, borrowed_victim,
                                                 scratch, pc, available, limit,
                                                 code_start, code_size, instruction_budget,
                                                 cpu.shadow ? 1 : SKR_X64_CHAIN_BLOCKS,
                                                 &stalled);
#ifdef SKR_X64_SYSCALL_EXIT
            if (taken == SKR_X64_RESIDENT_SYSCALL) {
                cpu.shadow = 0;
                cpu.resume_flag = 0;
                /* Otherwise pc stays on the SYSCALL for the interpreter. */
                if (result->instructions < instruction_budget &&
                    hosted_system_calls(space, &cpu)) {
                    float_flags_sync(&cpu);
                    status = hosted_system_call(space, &cpu, result, result->guest_pc + 2);
                    if (status != SKR_X64_RUN_OK) goto finish;
                }
                continue;
            }
#endif
            if (taken >= 0) {
                if (taken != SKR_X64_RUN_OK) {
                    status = (SkrX64RunStatus)taken;
                    goto finish;
                }
                if (stalled) {
                    stalled_pc = result->guest_pc;
                } else {
                    cpu.shadow = 0;
                    cpu.resume_flag = 0;
                }
                continue;
            }
        }
#endif
        uint8_t fetched[X64_DECODE_WINDOW];
        AccessFault fetch_fault = {0};
        int fetch_short = 0;
        const uint8_t *guest_bytes;
        /* The bytes came from a resident executable page: no A bit is due. */
        int resident = 0;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        SkrX64FixedCacheEntry *prefix_entry = NULL;
#ifdef SKR_X64_FIXED_CACHE_PACKED
        /* Blocks whose code the ring has overwritten are empty from here on. */
        if (mode == SKR_X64_RUN_NATIVE)
            skr_x64_packed_expire_set(borrowed, pc, *skr_x64_packed_head(scratch));
#endif
        if (space->paging && mode == SKR_X64_RUN_NATIVE && !interpret_here) {
            size_t first = skr_x64_fixed_cache_index(pc);
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
            const unsigned ways = SKR_X64_FIXED_CACHE_WAYS;
            first = (first % SKR_X64_FIXED_CACHE_SETS) * ways;
#else
            const unsigned ways = 1;
#endif
            for (unsigned way = 0; way < ways; ++way) {
                SkrX64FixedCacheEntry *candidate = borrowed + first + way;
                size_t prefix_size = skr_x64_fixed_cache_prefix_size(candidate,
                    pc, available, limit, space->system != NULL);
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
                if (!prefix_size)
                    skr_x64_fixed_cache_count_prefix_skip(&result->fixed_cache,
                        candidate, pc, available, limit, space->system != NULL);
#endif
                if (!prefix_size) continue;
                /* This is still a fresh execute-permission-checked page walk,
                 * never a cached host pointer or a guest physical identity.
                 * Failed or changed prefixes fall back to the original fetch
                 * so partial-instruction and page-fault reporting stay intact. */
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
                const uint8_t *direct = fetch_resident(space, pc, prefix_size);
                FIXED_DIAG_INC(prefix_probes);
                const size_t prefix_copied = direct ? prefix_size
                    : fetch_paged(space, pc, prefix_size, fetched, &fetch_fault);
                const int prefix_equal = prefix_copied == prefix_size &&
                    !memcmp(skr_x64_fixed_cache_bytes(candidate),
                            direct ? direct : fetched, prefix_size);
                if (prefix_copied != prefix_size) FIXED_DIAG_INC(prefix_short);
                else if (!prefix_equal) FIXED_DIAG_INC(prefix_changed);
                else FIXED_DIAG_INC(prefix_matches);
                if (prefix_equal) {
#else
                const uint8_t *direct = fetch_resident(space, pc, prefix_size);
                if ((direct || fetch_paged(space, pc, prefix_size, fetched, &fetch_fault) == prefix_size) &&
                    !memcmp(skr_x64_fixed_cache_bytes(candidate),
                            direct ? direct : fetched, prefix_size)) {
#endif
                    if (direct) {
                        memcpy(fetched, direct, prefix_size);
                        resident = 1;
                    }
                    prefix_entry = candidate;
                    available = prefix_size;
                    break;
                }
            }
        }
#endif
        /* Set when the decision "system instruction or not" was already made. */
        SkrX64SystemInstruction probe = {0};
        int probed = 0;
        if (space->paging) {
            size_t copied = available;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
            if (!prefix_entry) {
                fetch_fault = (AccessFault){0};
#endif
                /* A system instruction is at most 15 bytes and is never
                 * cached, so it does not need the block-sized window. */
                const size_t first = space->system && available > 15 ? 15 : available;
                copied = fetch_paged(space, pc, first, fetched, &fetch_fault);
                if (space->system) {
                    probe = recall_or_decode(known, fetched, copied, pc);
                    probed = !probe.incomplete;
                    if (probed && probe.opcode != SKR_X64_SYSTEM_NONE
#if SKR_X64_INLINE_MEMORY
                        && !(mode == SKR_X64_RUN_NATIVE && !interpret_here &&
                             opens_block(&probe, fetched, copied, pc, limit))
#endif
                        )
                        available = first;
                    else if (copied == first && first < available)
                        copied += fetch_paged(space, pc + first, available - first,
                                              fetched + first, &fetch_fault);
                }
#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_DIAGNOSTIC_FIXED_CACHE)
                FIXED_DIAG_INC(full_fetches);
                if (copied < available) FIXED_DIAG_INC(full_fetch_short);
#endif
#ifdef SKR_X64_NATIVE_FIXED_CACHE
            }
#endif
            if (!copied) {
                status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
                goto memory_fault;
            }
            fetch_short = copied < available;
            available = copied;
            guest_bytes = fetched;
        } else {
            guest_bytes = code + offset;
        }
        /* Paged hits are matched against a fresh executable view, including aliases. */
        SkrBlockCacheKey key = {SKR_GUEST_ARCH_AMD64, 64, pc, guest_bytes, available};
        SkrBlockCacheView view = {0};
        int found = 0;
        SkrX64LiftResult lift;
        SkrX64SystemInstruction system_instruction = space->system
#ifdef SKR_X64_NATIVE_FIXED_CACHE
            && !prefix_entry
#endif
            ? (probed ? probe : recall_or_decode(known, guest_bytes, available, pc))
            : (SkrX64SystemInstruction){0};
#if SKR_X64_INLINE_MEMORY
        if (mode == SKR_X64_RUN_NATIVE && space->paging && !interpret_here &&
            opens_block(&system_instruction, guest_bytes, available, pc, limit))
            system_instruction = (SkrX64SystemInstruction){0};
#endif
        if (fetch_short && system_instruction.incomplete) {
            result->stop_opcode = guest_bytes[0];
            status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
            goto memory_fault;
        }
        int system_opcode = system_instruction.opcode != SKR_X64_SYSTEM_NONE;
        /* SYSCALL stays out: the short path has its own way through it. */
        if (system_opcode && !interpret_here &&
            system_instruction.opcode != SKR_X64_SYSTEM_SYSCALL &&
            !system_instruction.incomplete && system_instruction.length &&
            system_instruction.length <= sizeof known->bytes &&
            system_instruction.length <= available) {
            known->pc = pc;
            known->length = (uint8_t)system_instruction.length;
            memcpy(known->bytes, guest_bytes, system_instruction.length);
            known->decoded = system_instruction;
        }
        if (!system_opcode && cache_ready && !interpret_here &&
            skr_block_cache_lookup_prefix(&cache, &key, &view, &found) !=
                SKR_BLOCK_CACHE_OK) {
            status = SKR_X64_RUN_TRANSLATION_FAILED;
            goto finish;
        }
        if (found) {
            if (view.payload_size != sizeof lift || !view.resource) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            memcpy(&lift, view.payload, sizeof lift);
            if (lift.instruction_count > limit) found = 0;
        }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        SkrX64FixedCacheEntry *be = prefix_entry;
        int borrowed_hit = prefix_entry != NULL;
        if (!prefix_entry) {
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
            if (mode == SKR_X64_RUN_NATIVE && !system_opcode)
                be = skr_x64_fixed_cache_select(borrowed, borrowed_victim,
                    pc, guest_bytes, available, limit, space->system != NULL,
                    &borrowed_hit);
#else
            be = &borrowed[skr_x64_fixed_cache_index(pc)];
            borrowed_hit = mode == SKR_X64_RUN_NATIVE && !system_opcode &&
                skr_x64_fixed_cache_match(be, pc, guest_bytes, available, limit,
                                          space->system != NULL);
#endif
        }
        /* A block that opens with a memory access left before retiring anything:
         * take that one instruction alone, and let it replace the cached block
         * so a device register is not retried through it on every visit. */
        if (interpret_here) borrowed_hit = 0;
        if (borrowed_hit) lift = be->lift;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
        if (mode == SKR_X64_RUN_NATIVE && !system_opcode) {
            FIXED_DIAG_INC(lookups);
            if (borrowed_hit) {
                if (prefix_entry) FIXED_DIAG_INC(hit_prefix);
                else FIXED_DIAG_INC(hit_full);
            } else {
                FIXED_DIAG_INC(misses);
                skr_x64_fixed_cache_count_miss(&result->fixed_cache, be,
                    pc, available, limit, space->system != NULL);
            }
        }
#endif
#endif
        SKR_PROF_STOP(SKR_PROF_FETCH, prof_fetch);
#ifdef SKR_X64_DISK_CACHE
        const SkrX64DiskKey disk_key = {pc, guest_bytes, available, limit, space->system != NULL};
        const uint8_t *disk_code = NULL;
        size_t disk_size = 0;
        int disk_hit = 0;
#endif
        if (system_opcode) {
            lift = (SkrX64LiftResult){
                .bytes_consumed = system_instruction.length,
                .instruction_count = 1
            };
        } else if (!found
#ifdef SKR_X64_NATIVE_FIXED_CACHE
                   && !borrowed_hit
#endif
#ifdef SKR_X64_DISK_CACHE
                   /* RAM missed: the file is next, translation last. */
                   && !(mode == SKR_X64_RUN_NATIVE && !interpret_here &&
                        (disk_hit = skr_x64_disk_cache_lookup(&disk_key, &lift,
                                                              &disk_code, &disk_size)))
#endif
        ) {
#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_DIAGNOSTIC_FIXED_CACHE)
            FIXED_DIAG_INC(lift_attempts);
#endif
            SKR_PROF_START(prof_lift);
            /* 64 instructions can need more IR than the program holds
             * (xxhash in a guest kernel does). End such a block earlier;
             * the cache entry still answers for the requested limit. */
            for (size_t lift_limit = limit;; lift_limit /= 2) {
                result->ir_status = space->system
#if SKR_X64_INLINE_MEMORY
                    ? (mode == SKR_X64_RUN_NATIVE && space->paging && !interpret_here
                           ? skr_x64_lift_system_block_stack_first
                           : skr_x64_lift_system_block_guest_memory)(
                          key.source, key.source_size, pc, lift_limit, &program, &lift)
#else
                    ? skr_x64_lift_system_block(key.source, key.source_size, pc, lift_limit, &program, &lift)
#endif
                    : skr_x64_lift_block_limit(key.source, key.source_size, pc, lift_limit, &program, &lift);
                if ((result->ir_status != USIR_STATUS_INVALID_PROGRAM &&
                     result->ir_status != USIR_STATUS_OUT_OF_MEMORY) || lift_limit <= 1)
                    break;
            }
            SKR_PROF_STOP(SKR_PROF_LIFT, prof_lift);
            if (result->ir_status != USIR_STATUS_OK) {
#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_DIAGNOSTIC_FIXED_CACHE)
                FIXED_DIAG_INC(lift_failures);
#endif
                result->stop_opcode = lift.stop_opcode;
                if (fetch_short && lift.needs_more) {
                    status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
                    goto memory_fault;
                } else {
                    status = result->ir_status == USIR_STATUS_UNSUPPORTED
                                 ? SKR_X64_RUN_UNSUPPORTED_GUEST
                                 : SKR_X64_RUN_TRANSLATION_FAILED;
                }
                goto finish;
            }
            key.source_size = lift.bytes_consumed;
        }
#ifdef SKR_X64_DISK_CACHE
        if (disk_hit) {
            result->ir_status = USIR_STATUS_OK;
            key.source_size = lift.bytes_consumed;
        }
#endif
        if (!lift.instruction_count || !lift.bytes_consumed ||
            lift.bytes_consumed > available || lift.instruction_count > limit) {
            status = SKR_X64_RUN_TRANSLATION_FAILED;
            goto finish;
        }
        if (space->paging && !resident) {
            AccessFault update_fault = {0};
            SkrX64MmuAdUpdates updates = {0};
            if (!stage_fetch_ad(space, pc, lift.bytes_consumed, &update_fault, &updates)) {
                status = report_access_fault(result, &update_fault, 1, SKR_X64_RUN_INVALID_PC);
                goto memory_fault;
            }
            if (updates.count) {
#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD)
                /* A page-table alias can change an unconsumed tail byte.
                 * Preserve the full path's retry (and interrupt poll) in
                 * this rare case. Stage A bits only for consumed bytes. */
                if (prefix_entry && lift.end == SKR_X64_LIFT_MEMORY_BOUNDARY) {
                    size_t span = code_size - offset;
                    if (span > X64_DECODE_WINDOW) span = X64_DECODE_WINDOW;
                    if (span > available) {
                        size_t full = fetch_paged(space, pc, span, fetched, &update_fault);
                        if (full < available || memcmp(skr_x64_fixed_cache_bytes(prefix_entry), fetched, available))
                            continue;
                        available = full;
                    }
                }
#endif
                skr_x64_mmu_apply_ad(&updates);
#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_DIAGNOSTIC_FIXED_CACHE)
                FIXED_DIAG_INC(fetch_ad_commits);
#endif
                /* An executable alias of a page table can expose the new A bits. */
                uint8_t refreshed[X64_DECODE_WINDOW];
                if (fetch_paged(space, pc, available, refreshed, &update_fault) != available ||
                    memcmp(refreshed, fetched, available) != 0) {
#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_DIAGNOSTIC_FIXED_CACHE)
                    FIXED_DIAG_INC(fetch_ad_retries);
#endif
                    continue;
                }
            }
        }
        if (system_opcode) {
            result->stop_opcode = guest_bytes[0];
            size_t unfinished_string_steps = 0;
            SKR_PROF(++skr_prof.system_opcode[(unsigned)system_instruction.opcode & 511u]);
            SKR_PROF_START(prof_interp);
            float_flags_sync(&cpu);
            status = execute_system(space, &system_instruction, &cpu, &cache, result,
                X64_STRING_ITERATION_QUANTUM - pending_string_steps, &unfinished_string_steps);
            SKR_PROF_STOP(SKR_PROF_INTERP, prof_interp);
            if (status != SKR_X64_RUN_OK) goto memory_fault;
            result->stop_opcode = 0;
            pending_string_steps += unfinished_string_steps;
            /* Long REP instructions yield with their restart state even if none retired. */
            if (is_string_opcode(system_instruction.opcode) &&
                result->guest_pc == pc && pending_string_steps == X64_STRING_ITERATION_QUANTUM) {
                status = SKR_X64_RUN_BUDGET_EXHAUSTED;
                goto finish;
            }
            continue;
        }

        UsirMachine next = result->machine;
#if SKR_X64_INLINE_MEMORY
        /* Without a TLB every lookup misses; a dirty TLB has emptied its tables. */
        static const struct { uint64_t tag, addend; } no_load_table[SKR_X64_TLB_ENTRIES];
        next.load_table = space->tlb ? (const void *)space->tlb->host_read[space->cpl == 3]
                                     : (const void *)no_load_table;
        next.store_table = space->tlb ? (const void *)space->tlb->host_write[space->cpl == 3]
                                      : (const void *)no_load_table;
        next.side_exit_retired = 0;
        next.miss_context = (void *)space;
        next.miss_handler = inline_tlb_miss;
#endif
        DataStage stage = {0};
#ifdef SKR_X64_VCPU_THREADS
        uint8_t atomic_prior[8] = {0};
#endif
        const SkrX64MemoryAccess *access = &lift.memory_access;
        if (access->width) {
            if (lift.instruction_count != 1 ||
                lift.end != SKR_X64_LIFT_MEMORY_INSTRUCTION ||
                (access->width != 1 && access->width != 2 && access->width != 4 && access->width != 8) ||
                access->data_register >= 16 || access->segment > SKR_X64_ADDRESS_GS ||
                (access->register_shift && (access->width != 1 || access->register_shift != 8)) ||
                (access->is_read_only_alu && access->is_store) ||
                (access->load_sign_extend && !access->load_register_width) ||
                (access->load_register_width &&
                 (access->is_store || access->is_read_only_alu || access->register_shift ||
                  access->load_register_width <= access->width ||
                  (access->load_register_width != 2 && access->load_register_width != 4 &&
                   access->load_register_width != 8))) ||
                (access->is_read_modify_write && !access->is_store) ||
                (access->is_bit_string && (access->width == 1 ||
                                           (!access->is_read_modify_write && !access->is_read_only_alu)))) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            uint64_t effective = skr_x64_memory_address(access, &result->machine);
            uint64_t address = effective;
            if (access->segment == SKR_X64_ADDRESS_FS)
                address += cpu.segment_bases.fs;
            else if (access->segment == SKR_X64_ADDRESS_GS)
                address += cpu.segment_bases.gs;
            result->memory_address = address;
            result->memory_width = access->width;
            AccessFault data_fault = {0};
            DataAccess kind = access->is_read_modify_write ? DATA_READ_MODIFY_WRITE
                              : access->is_store ? DATA_WRITE : DATA_READ;
            SKR_PROF(
                const int form = access->is_bit_string ? 6 : access->is_read_only_alu ? 5
                    : access->is_read_modify_write ? 4 : access->is_immediate_store ? 3
                    : access->is_store ? 2 : access->load_register_width ? 1 : 0;
                const int log = access->width >= 8 ? 3 : access->width >= 4 ? 2 : access->width >= 2;
                ++skr_prof.mem_form[form][log][access->segment != SKR_X64_ADDRESS_FLAT]
                                   [access->base_register == 4 || access->base_register == 5];
                if ((address & 0xfffu) + access->width > 0x1000u) ++skr_prof.mem_cross);
            SKR_PROF_START(prof_data);
            const int staged_ok = stage_data(space, address, access->width, kind, &stage, &data_fault);
            SKR_PROF_STOP(SKR_PROF_DATA, prof_data);
            if (!staged_ok ||
                (stage.is_mmio && (access->is_read_only_alu || access->is_ram_only))) {
                result->stop_opcode = lift.stop_opcode;
                status = report_access_fault(result, &data_fault, access->width,
                                             SKR_X64_RUN_MEMORY_FAULT);
                goto memory_fault;
            }
            if (stage.is_mmio) {
                /* Complete translation before calling a device that may DMA into RAM. */
                skr_x64_mmu_apply_ad(&stage.updates);
                result->memory_status = execute_mmio(space->machine, access,
                                                      stage.mmio_address, &next);
                if (result->memory_status != SKR_MACHINE_OK) {
                    result->stop_opcode = lift.stop_opcode;
                    result->ir_status = USIR_STATUS_MEMORY_FAULT;
                    status = SKR_X64_RUN_MEMORY_FAULT;
                    goto finish;
                }
                /* A device may have changed RAM through DMA. */
                invalidate_all_blocks(&cache, result);
                next.exited = 1;
                next.exception = 0;
                next.next_pc = lift.fallthrough_pc;
                result->machine = next;
                result->guest_pc = next.next_pc;
                result->ir_status = USIR_STATUS_OK;
                ++result->instructions;
                ++result->mmio_accesses;
                cpu.shadow = 0;
                cpu.resume_flag = 0;
                continue;
            }
            if (kind == DATA_READ) read_staged_data(&stage);
            else if (kind == DATA_READ_MODIFY_WRITE) copy_staged_data(&stage, 1);
#ifdef SKR_X64_VCPU_THREADS
            if (access->is_read_modify_write == SKR_X64_MEMORY_ATOMIC)
                memcpy(atomic_prior, stage.bytes, access->width);
#endif
            next.memory = stage.bytes;
            /* Segmented and bit-string operands use a zero-based checked buffer. */
            next.memory_base = access->segment == SKR_X64_ADDRESS_FLAT && !access->is_bit_string
                                   ? effective : 0;
            next.memory_size = access->width;
        }
#ifndef SKR_X64_REFERENCE_ONLY
#ifndef SKR_X64_NATIVE_BORROWED
        const int cacheable = cache_ready && !interpret_here && lift.end != SKR_X64_LIFT_UNSUPPORTED &&
            (lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT ||
             limit == SKR_X64_MAX_BLOCK_INSTRUCTIONS);
#endif
        if (mode == SKR_X64_RUN_NATIVE) {
            SkrNativeCodeResult execution;
#ifdef SKR_X64_NATIVE_BORROWED
            if (found) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            SkrAarch64EmitResult emission = {0};
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#if defined(SKR_X64_FIXED_CACHE_PACKED)
            uint8_t *slot = scratch;
            uint64_t position = 0;
#elif defined(SKR_X64_FIXED_CACHE_DENSE)
            uint8_t *slot = scratch +
                (size_t)(be - borrowed) * SKR_X64_FIXED_CACHE_SLOT_BYTES;
#else
            uint8_t *slot = scratch + (size_t)(be - borrowed) * X64_CODE_CAPACITY;
#endif
            if (!borrowed_hit) {
                be->code_size = 0;
                SKR_PROF_START(prof_emit);
#ifdef SKR_X64_FIXED_CACHE_PACKED
                const size_t kept = skr_x64_fixed_cache_kept(&lift, available, limit);
#endif
#ifdef SKR_X64_DISK_CACHE
                if (disk_hit) {
#if defined(SKR_X64_FIXED_CACHE_PACKED)
                    if (!skr_x64_packed_place(scratch, disk_code, disk_size, guest_bytes, kept,
                                              &slot, &position)) {
#elif defined(SKR_X64_FIXED_CACHE_DENSE)
                    if (!skr_x64_dense_place(scratch, (size_t)(be - borrowed), disk_code,
                                             disk_size, &slot)) {
#else
                    if (disk_size > X64_CODE_CAPACITY) {
#endif
                        status = SKR_X64_RUN_TRANSLATION_FAILED;
                        goto finish;
                    }
#if !defined(SKR_X64_FIXED_CACHE_DENSE)
                    memcpy(slot, disk_code, disk_size);
#endif
                    emission = (SkrAarch64EmitResult){.code_size = disk_size};
                } else {
#endif
                usir_program_prune(&program);
#ifdef SKR_X64_FLAG_FORWARD
                if (skr_usir_forward_flags(&program, NULL) != USIR_STATUS_OK) {
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto finish;
                }
#ifdef SKR_X64_DEAD_STATE
                if (skr_usir_forward_registers(&program, NULL) != USIR_STATUS_OK ||
                    skr_usir_eliminate_dead_state(&program, NULL) != USIR_STATUS_OK ||
                    skr_usir_eliminate_dead_values(&program, NULL) != USIR_STATUS_OK) {
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto finish;
                }
#endif
#endif
                FIXED_DIAG_INC(emit_attempts);
#if defined(SKR_X64_FIXED_CACHE_PACKED)
                FIXED_DIAG_INC(emitter_calls);
                if (skr_x64_packed_emit(&program, scratch, guest_bytes, kept, &slot, &position,
                                        &emission) !=
                        SKR_AARCH64_EMIT_OK) {
#elif defined(SKR_X64_FIXED_CACHE_DENSE)
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
                if (skr_x64_dense_emit_observed(&program, scratch, (size_t)(be - borrowed),
                        &slot, &emission, &result->fixed_cache) != SKR_AARCH64_EMIT_OK) {
#else
                if (skr_x64_dense_emit(&program, scratch, (size_t)(be - borrowed),
                                       &slot, &emission) != SKR_AARCH64_EMIT_OK) {
#endif
#else
                FIXED_DIAG_INC(emitter_calls);
                if (skr_aarch64_emit_machine(&program, slot, X64_CODE_CAPACITY,
                                             &emission) != SKR_AARCH64_EMIT_OK) {
#endif
                    FIXED_DIAG_INC(emit_failures);
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto finish;
                }
                FIXED_DIAG_INC(emit_success);
#ifdef SKR_X64_DISK_CACHE
                skr_x64_disk_cache_store(&disk_key, &lift, slot, emission.code_size);
                }
#endif
                SKR_PROF(skr_prof_emitted(emission.code_size));
                SKR_PROF_STOP(SKR_PROF_EMIT, prof_emit);
                SKR_PROF(++skr_prof.end_kind[lift.end & 15];
                         skr_prof.end_instructions[lift.end & 15] += lift.instruction_count);
                const uint64_t pe = skr_native_code_fixed_pe();
                SKR_PROF_START(prof_exec_new);
                result->native_status = skr_native_code_execute_machine(
                    slot, emission.code_size, &next, &execution);
                SKR_PROF_STOP(SKR_PROF_EXEC, prof_exec_new);
#if defined(SKR_X64_FIXED_CACHE_DENSE) && !defined(SKR_X64_FIXED_CACHE_PACKED) && \
    defined(SKR_DIAGNOSTIC_FIXED_CACHE)
                if (emission.code_size > SKR_X64_FIXED_CACHE_SLOT_BYTES && execution.executed)
                    FIXED_DIAG_INC(overflow_executions);
#endif
                if (result->native_status == SKR_NATIVE_CODE_OK &&
#if defined(SKR_X64_FIXED_CACHE_DENSE) && !defined(SKR_X64_FIXED_CACHE_PACKED)
                    emission.code_size <= SKR_X64_FIXED_CACHE_SLOT_BYTES &&
#endif
                    execution.executed && pe == skr_native_code_fixed_pe()) {
                    skr_x64_fixed_cache_publish(be, pc, guest_bytes, available,
                        limit, space->system != NULL, &lift, emission.code_size);
                    be->published_pe = pe;
                    be->cannot_fail = emission.cannot_fail != 0;
                    be->needs_defined = (uint8_t)emission.needs_defined;
                    be->overwrites_flags = emission.overwrites_flags != 0;
#ifdef SKR_X64_FIXED_CACHE_PACKED
                    be->code_pos = position;
                    be->guest = slot + emission.code_size;
                    be->uses = 0;
#endif
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
                    if (be->code_size)
                        skr_x64_fixed_cache_touch(borrowed, borrowed_victim, be);
#endif
                }
            } else {
                SKR_PROF(++skr_prof.end_kind[lift.end & 15];
                         skr_prof.end_instructions[lift.end & 15] += lift.instruction_count);
                SKR_PROF_START(prof_exec);
#ifdef SKR_X64_FIXED_CACHE_PACKED
                /* A block in the oldest quarter that keeps being hit moves to
                 * the head instead of being overwritten. */
                if (*skr_x64_packed_head(scratch) - be->code_pos >
                        SKR_X64_PACKED_RING_BYTES - SKR_X64_PACKED_RING_BYTES / 4 &&
                    be->uses >= 2) {
                    slot = skr_x64_packed_promote(scratch, be);
                    SKR_PROF(++skr_prof.promotions);
                    const uint64_t pe = skr_native_code_fixed_pe();
                    result->native_status = skr_native_code_execute_machine(
                        slot, be->code_size, &next, &execution);
                    be->published_pe = pe;
                } else {
                    slot = scratch + (size_t)(be->code_pos % SKR_X64_PACKED_RING_BYTES);
                    if (be->uses != UINT32_MAX) ++be->uses;
#ifdef SKR_AARCH64_STATIC_REGS
                    if (skr_x64_packed_optimize(slot, be))
                        result->native_status = skr_native_code_execute_machine(
                            slot, be->code_size, &next, &execution);
                    else
#endif
                    result->native_status = skr_native_code_execute_fixed_hit(
                        slot, be->code_size, be->published_pe, &next, &execution);
                }
#else
                result->native_status = skr_native_code_execute_fixed_hit(
                    slot, be->code_size, be->published_pe, &next, &execution);
#endif
                SKR_PROF_STOP(SKR_PROF_EXEC, prof_exec);
                if (result->native_status == SKR_NATIVE_CODE_OK)
                    ++result->cache_hits;
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
                if (result->native_status == SKR_NATIVE_CODE_OK && execution.executed)
                    skr_x64_fixed_cache_touch(borrowed, borrowed_victim, be);
#endif
            }
#else
#ifdef SKR_X64_DISK_CACHE
            if (disk_hit) {
                if (disk_size > X64_CODE_CAPACITY) {
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto finish;
                }
                memcpy(scratch, disk_code, disk_size);
                emission = (SkrAarch64EmitResult){.code_size = disk_size};
            } else
#endif
            if (skr_aarch64_emit_machine(&program, scratch,
                                         X64_CODE_CAPACITY, &emission) !=
                    SKR_AARCH64_EMIT_OK) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
#ifdef SKR_X64_DISK_CACHE
            else skr_x64_disk_cache_store(&disk_key, &lift, scratch, emission.code_size);
#endif
            result->native_status = skr_native_code_execute_machine(
                scratch, emission.code_size, &next, &execution);
#endif
#else
            if (found) {
                result->native_status = skr_native_code_execute_prepared_machine(
                    view.resource, &next, &execution);
            } else {
                const uint8_t *native = scratch;
                size_t native_size = 0;
#ifdef SKR_X64_DISK_CACHE
                if (disk_hit) {
                    /* Copied into an RW mapping that is then made RX. */
                    native = disk_code;
                    native_size = disk_size;
                } else
#endif
                {
                    result->ir_status = skr_usir_fold_constants(&program, NULL);
                    if (result->ir_status == USIR_STATUS_OK) usir_program_prune(&program);
                    if (result->ir_status == USIR_STATUS_OK)
                        result->ir_status = skr_usir_eliminate_dead_values(&program, NULL);
                    SkrAarch64EmitResult emission = {0};
                    if (result->ir_status != USIR_STATUS_OK ||
                        skr_aarch64_emit_machine(&program, scratch,
                                                 X64_CODE_CAPACITY, &emission) !=
                            SKR_AARCH64_EMIT_OK) {
                        status = SKR_X64_RUN_TRANSLATION_FAILED;
                        goto finish;
                    }
                    native_size = emission.code_size;
#ifdef SKR_X64_DISK_CACHE
                    skr_x64_disk_cache_store(&disk_key, &lift, scratch, native_size);
#endif
                }
                if (cacheable) {
                    result->native_status = execute_cacheable_native(
                        &cache, &key, &lift, native, native_size, &next, &execution,
                        &cache_cleanup);
                } else {
                    result->native_status = skr_native_code_execute_machine(
                        native, native_size, &next, &execution);
                }
                if (result->native_status == SKR_NATIVE_CODE_ALLOCATION_FAILED &&
                    !execution.executed && (cacheable || skr_block_cache_entry_count(&cache))) {
                    invalidate_all_blocks(&cache, result);
                    if (cache_cleanup == SKR_NATIVE_CODE_OK)
                        result->native_status = skr_native_code_execute_machine(
                            native, native_size, &next, &execution);
                }
            }
#endif
            result->ir_status = execution.machine_status;
            if (result->native_status == SKR_NATIVE_CODE_UNAVAILABLE) {
                status = SKR_X64_RUN_NATIVE_UNAVAILABLE;
                goto finish;
            }
#ifdef SKR_X64_NATIVE_BORROWED
        } else {
            result->ir_status = usir_execute_with_scratch(
                &program, &next, NULL, reference_values,
                SKR_X64_REFERENCE_VALUE_CAPACITY + 1);
        }
#else
        } else if (found) {
            result->ir_status = usir_execute_prepared(view.resource, &next, NULL);
        } else if (cacheable) {
            result->ir_status = execute_cacheable_reference(&cache, &key, &lift, &program, &next);
        } else {
#ifdef SKR_X64_REFERENCE_BORROWED
            result->ir_status = usir_execute_with_scratch(
                &program, &next, NULL, reference_values,
                SKR_X64_REFERENCE_VALUE_CAPACITY + 1);
#else
            result->ir_status = usir_execute(&program, &next, NULL);
#endif
        }
#endif
#else
        result->ir_status = usir_execute_with_scratch(
            &program, &next, NULL, reference_values,
            SKR_X64_REFERENCE_VALUE_CAPACITY + 1);
#endif
        if (cache_cleanup != SKR_NATIVE_CODE_OK) {
            status = SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
        if (result->native_status != SKR_NATIVE_CODE_OK ||
            result->ir_status != USIR_STATUS_OK || !next.exited || next.exception) {
            result->stop_opcode = lift.stop_opcode;
            status = result->ir_status == USIR_STATUS_MEMORY_FAULT
                         ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
        if (found) ++result->cache_hits;
        if (access->is_store) {
#ifdef SKR_X64_VCPU_THREADS
            /* Nothing has retired: registers and flags stay as they were. */
            if (access->is_read_modify_write == SKR_X64_MEMORY_ATOMIC) {
                if (!commit_atomic_data(&stage, atomic_prior, access->width)) continue;
            } else
#endif
            write_staged_data(&stage);
            if (cache_ready && !space->paging) {
                size_t invalidated = 0;
                (void)skr_block_cache_invalidate_write(&cache, result->memory_address,
                                                       access->width, &invalidated);
                result->invalidated_blocks += invalidated;
            }
        }
        next.memory = NULL;
        next.memory_base = 0;
        next.memory_size = 0;
#if SKR_X64_INLINE_MEMORY
        const size_t retired = block_retired(&next, lift.instruction_count);
        next.load_table = NULL;
        next.store_table = NULL;
        next.miss_context = NULL;
        next.miss_handler = NULL;
        next.side_exit_retired = 0;
#else
        const size_t retired = lift.instruction_count;
#endif
#ifndef SKR_X64_REFERENCE_ONLY
        if (mode == SKR_X64_RUN_NATIVE) result->native_blocks += retired != 0;
#endif
        result->machine = next;
        result->instructions += retired;
        result->guest_pc = next.next_pc;
        if (!retired) {
            stalled = 1;
            stalled_pc = pc;
            continue;
        }
        cpu.shadow = 0;
        cpu.resume_flag = 0;
#ifdef SKR_X64_SYSCALL_EXIT
        if (result->machine.system_exit) {
            result->machine.system_exit = 0;
            if (result->instructions < instruction_budget && hosted_system_calls(space, &cpu)) {
                float_flags_sync(&cpu);
                status = hosted_system_call(space, &cpu, result, result->guest_pc + 2);
                if (status != SKR_X64_RUN_OK) goto finish;
            }
            continue;
        }
#endif
        if (lift.end == SKR_X64_LIFT_RETURN) goto finish;
        if (result->instructions == instruction_budget) break;
        if (lift.end == SKR_X64_LIFT_UNSUPPORTED) {
            if (space->system) continue;
            result->stop_opcode = lift.stop_opcode;
            status = fetch_short && lift.needs_more
                         ? report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC)
                         : SKR_X64_RUN_UNSUPPORTED_GUEST;
            goto finish;
        }
        continue;

memory_fault:
        if (!space->system || status != SKR_X64_RUN_PAGE_FAULT) goto finish;
        status = deliver_page_fault(space, &cpu, &cache, result);
        if (status != SKR_X64_RUN_OK) goto finish;
    }
    status = cpu.halted ? SKR_X64_RUN_HALTED : SKR_X64_RUN_BUDGET_EXHAUSTED;

finish:
#ifdef SKR_X64_XMM_BLOCKS
    float_flags_sync(&cpu);
    result->machine.xmm = NULL;
    result->machine.mxcsr = NULL;
#endif
    SKR_PROF_STOP(SKR_PROF_RUN, prof_run);
    if (space->state) {
        if (space->system->tsc_clock && status != SKR_X64_RUN_CLOCK_FAULT) {
            uint64_t sampled;
            if (!read_system_tsc(space, &cpu, result, &sampled))
                status = SKR_X64_RUN_CLOCK_FAULT;
        }
        memcpy(space->state->registers, result->machine.registers,
               sizeof space->state->registers);
        space->state->rip = result->guest_pc;
        space->state->rflags = export_rflags(&result->machine, &cpu);
        space->state->defined_flags = result->machine.defined_flags;
        space->state->interrupt_shadow = cpu.shadow;
        space->state->halted = cpu.halted;
        space->state->idtr_base = cpu.idt.idtr_base;
        space->state->idtr_limit = cpu.idt.limit;
        space->state->idtr_loaded = 1;
        space->state->cr2 = cpu.cr2;
        space->state->page_fault_return_rsp = cpu.page_fault_return_rsp;
        space->state->page_fault_active = cpu.page_fault_active;
        space->state->page_fault_no_progress = cpu.page_fault_active &&
            cpu.last_page_fault_retirement != SIZE_MAX &&
            cpu.last_page_fault_retirement == result->instructions;
        space->state->cr3 = space->paging->cr3;
        space->state->cr3_loaded = 1;
        space->state->cr4 = skr_x64_mmu_read_cr4(space->paging);
        space->state->cr4_loaded = 1;
        space->state->gdtr_base = cpu.idt.gdtr_base;
        space->state->gdtr_limit = cpu.idt.gdtr_limit;
        space->state->gdtr_loaded = cpu.idt.gdtr_loaded;
        space->state->cs = cpu.idt.cs;
        space->state->ss = cpu.idt.ss;
        space->state->segments_loaded = 1;
        space->state->tr = cpu.idt.tr;
        space->state->syscall = cpu.syscall;
        space->state->debug = cpu.debug;
        space->state->x87 = cpu.x87;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        space->state->fx = cpu.fx;
#endif
        space->state->tsc = space->system->tsc_clock ? cpu.tsc_base :
                            cpu.tsc_base + result->instructions;
        space->state->segment_bases = cpu.segment_bases;
        space->state->es = cpu.data_selectors[SKR_X64_SEG_ES];
        space->state->ds = cpu.data_selectors[SKR_X64_SEG_DS];
        space->state->fs = cpu.data_selectors[SKR_X64_SEG_FS];
        space->state->gs = cpu.data_selectors[SKR_X64_SEG_GS];
        space->state->supervisor_data_segments = cpu.supervisor_data_segments;
        space->state->write_protect = space->paging->write_protect;
        space->state->cr0_extra_flags = space->paging->cr0_extra_flags;
        space->state->nx_enabled = space->paging->nx_enabled;
        space->state->mmu_controls_loaded = 1;
    }
#ifndef SKR_X64_REFERENCE_ONLY
done:
#endif
    skr_block_cache_destroy(&cache);
    if (cache_cleanup != SKR_NATIVE_CODE_OK) {
        result->native_status = cache_cleanup;
        if (status == SKR_X64_RUN_OK || status == SKR_X64_RUN_BUDGET_EXHAUSTED ||
            status == SKR_X64_RUN_HALTED)
            status = SKR_X64_RUN_EXECUTION_FAILED;
    }
    usir_program_free(&program);
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    if (session_call)
        skr_x64_fixed_cache_release(&space->fixed_session->call);
    if (borrowed_lease)
        skr_x64_fixed_cache_release(&borrowed_arena_busy);
#endif
#ifndef SKR_X64_REFERENCE_ONLY
#ifndef SKR_X64_NATIVE_BORROWED
    free(scratch);
#endif
#endif
    return status;
}

SkrX64RunStatus skr_x64_run_code(const uint8_t *code, size_t code_size,
                                 uint64_t code_start, uint64_t entry,
                                 size_t instruction_budget, SkrX64RunMode mode,
                                 SkrX64RunResult *result) {
    const AddressSpace space = {0};
    return run_code(code, code_size, code_start, entry, instruction_budget, mode,
                    &space, NULL, result);
}

static SkrX64RunStatus run_machine(const SkrMachine *machine,
                                   uint64_t code_start, size_t code_size,
                                   uint64_t entry,
                                   const uint64_t initial_registers[16],
                                   size_t instruction_budget, SkrX64RunMode mode,
                                   int allow_mmio, SkrX64RunResult *result) {
    if (!result || !machine) return SKR_X64_RUN_INVALID_ARGUMENT;
    const uint8_t *code;
    SkrMachineStatus span = skr_machine_ram_span(
        machine, code_start, code_size, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE, &code);
    if (span != SKR_MACHINE_OK) {
        *result = (SkrX64RunResult){.guest_pc = entry, .memory_status = span};
        return SKR_X64_RUN_INVALID_PC;
    }
    const AddressSpace space = {.machine = machine, .allow_mmio = allow_mmio};
    return run_code(code, code_size, code_start, entry, instruction_budget, mode,
                    &space, initial_registers, result);
}

SkrX64RunStatus skr_x64_run_machine(const SkrMachine *machine,
                                    uint64_t code_start, size_t code_size,
                                    uint64_t entry,
                                    const uint64_t initial_registers[16],
                                    size_t instruction_budget, SkrX64RunMode mode,
                                    SkrX64RunResult *result) {
    return run_machine(machine, code_start, code_size, entry, initial_registers,
                       instruction_budget, mode, 0, result);
}

SkrX64RunStatus skr_x64_run_machine_io(const SkrMachine *machine,
                                       uint64_t code_start, size_t code_size,
                                       uint64_t entry,
                                       const uint64_t initial_registers[16],
                                       size_t instruction_budget, SkrX64RunMode mode,
                                       SkrX64RunResult *result) {
    return run_machine(machine, code_start, code_size, entry, initial_registers,
                       instruction_budget, mode, 1, result);
}

SkrX64RunStatus skr_x64_run_machine_paged(const SkrMachine *machine,
                                          const SkrX64MmuConfig *paging,
                                          unsigned cpl, uint64_t code_start,
                                          size_t code_size, uint64_t entry,
                                          const uint64_t initial_registers[16],
                                          size_t instruction_budget, SkrX64RunMode mode,
                                          SkrX64RunResult *result) {
    if (!machine || !paging || cpl > 3) {
        if (result) *result = (SkrX64RunResult){.guest_pc = entry};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    const AddressSpace space = {.machine = machine, .paging = paging, .cpl = cpl,
                                .allow_mmio = 1};
    return run_code(NULL, code_size, code_start, entry, instruction_budget, mode,
                    &space, initial_registers, result);
}

#ifdef SKR_X64_NATIVE_FIXED_CACHE
static SkrX64RunStatus run_system_impl(SkrX64FixedCacheSession *fixed_session,
                                       const SkrMachine *machine,
#else
SkrX64RunStatus skr_x64_run_system(const SkrMachine *machine,
#endif
                                  const SkrX64MmuConfig *paging,
                                  const SkrX64SystemConfig *system,
                                  uint64_t code_start, size_t code_size,
                                  SkrX64SystemState *state,
                                  size_t instruction_budget, SkrX64RunMode mode,
                                  SkrX64RunResult *result) {
    const int source_valid = system && system->interrupt_source &&
                             system->interrupt_source->peek &&
                             system->interrupt_source->accept;
    const int lapic_valid = system && system->lapic && system->lapic->mapped;
    if (!machine || !paging || !system ||
        (system->interrupt_source ? !source_valid : !lapic_valid) ||
        (system->tsc_clock && (!system->tsc_clock->read || !system->tsc_clock->write)) ||
        !state || !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_FIXED) ||
        (state->rflags & ~SKR_X64_SYSTEM_RFLAGS_MASK) ||
        (state->defined_flags & ~SKR_X64_SYSTEM_DEFINED_FLAGS) ||
        (state->supervisor_data_segments & ~(unsigned)X64_DATA_SEGMENT_MASK) ||
        state->idtr_loaded > 1 || state->cr3_loaded > 1 || state->page_fault_active > 1 ||
        state->page_fault_no_progress > 1 ||
        (state->page_fault_no_progress && !state->page_fault_active) ||
        state->gdtr_loaded > 1 || system->idt.gdtr_loaded > 1 || state->segments_loaded > 1 ||
        (state->gdtr_loaded && !canonical_span(state->gdtr_base, 1)) ||
        (!state->gdtr_loaded && system->idt.gdtr_loaded &&
         !canonical_span(system->idt.gdtr_base, 1)) ||
        (state->page_fault_active && !canonical_span(state->page_fault_return_rsp, 1)) ||
        state->interrupt_shadow > 1 || state->halted > 1 || state->syscall.sce > 1 ||
        state->mmu_controls_loaded > 1 || state->cr4_loaded > 1 ||
        (state->debug.status & ~DEBUG_STATUS_WRITABLE) ||
        (state->debug.control & ~DEBUG_CONTROL_INACTIVE) ||
        (state->mmu_controls_loaded && (state->write_protect > 1 || state->nx_enabled > 1 ||
                                       (state->nx_enabled && !paging->nx_enabled))) ||
        !canonical_span(state->segment_bases.fs, 1) ||
        !canonical_span(state->segment_bases.gs, 1) ||
        !canonical_span(state->segment_bases.kernel_gs, 1) ||
        (state->interrupt_shadow && state->halted)) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state ? state->rip : 0};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    const SkrX64TaskRegister *tr = state->tr.selector ? &state->tr : &system->idt.tr;
    const uint16_t cs = state->segments_loaded ? state->cs : system->idt.cs;
    const uint16_t ss = state->segments_loaded ? state->ss : system->idt.ss;
    const unsigned cpl = cs & 3u;
    if ((tr->selector && (!(tr->selector >> 3) || (tr->selector & 4u) ||
                          !canonical_span(tr->base, 1))) ||
        (cpl != 0 && cpl != 3) ||
        (cpl == 3 && ((!state->gdtr_loaded && !system->idt.gdtr_loaded) ||
                      !(cs >> 3) || !(ss >> 3) || ((cs | ss) & 4u) || (ss & 3u) != 3u ||
                      state->halted || state->interrupt_shadow))) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state->rip};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    SkrX64MmuConfig active = *paging;
    active.write_protect = state->mmu_controls_loaded ? state->write_protect : !!paging->write_protect;
    if (state->mmu_controls_loaded) active.cr0_extra_flags = state->cr0_extra_flags;
    active.nx_enabled = state->mmu_controls_loaded ? state->nx_enabled : !!paging->nx_enabled;
    uint64_t cr3 = state->cr3_loaded ? state->cr3 : paging->cr3;
    uint64_t cr4 = state->cr4_loaded ? state->cr4 : skr_x64_mmu_read_cr4(paging);
    SkrX64MmuStatus mmu_status = (active.cr0_extra_flags & ~SKR_X64_CR0_EXTRA_FLAGS)
        ? SKR_X64_MMU_INVALID_CONFIG : skr_x64_mmu_load_cr4(&active, cr4);
    if (mmu_status == SKR_X64_MMU_OK)
        mmu_status = skr_x64_mmu_load_cr3(&active, cr3);
    if (mmu_status != SKR_X64_MMU_OK) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state->rip, .mmu_status = mmu_status};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    SkrX64SystemConfig bounded = *system;
    bounded.idt.rflags_mask = SKR_X64_SYSTEM_RFLAGS_MASK;
    const AddressSpace space = {.machine = machine, .paging = &active, .allow_mmio = 1,
                                .system = &bounded, .state = state, .active_paging = &active,
                                .paging_capabilities = paging
#ifdef SKR_X64_NATIVE_FIXED_CACHE
                                , .fixed_session = fixed_session
#endif
                                };
    return run_code(NULL, code_size, code_start, state->rip, instruction_budget, mode,
                    &space, state->registers, result);
}

#ifdef SKR_X64_NATIVE_FIXED_CACHE
SkrX64RunStatus skr_x64_run_system(const SkrMachine *machine,
    const SkrX64MmuConfig *paging, const SkrX64SystemConfig *system,
    uint64_t code_start, size_t code_size, SkrX64SystemState *state,
    size_t budget, SkrX64RunMode mode, SkrX64RunResult *result)
{
    return run_system_impl(NULL, machine, paging, system, code_start,
        code_size, state, budget, mode, result);
}

SkrX64RunStatus skr_x64_fixed_session_run(SkrX64FixedCacheSession *session,
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64SystemConfig *system, uint64_t code_start, size_t code_size,
    SkrX64SystemState *state, size_t budget, SkrX64RunResult *result)
{
    if (!session) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state ? state->rip : 0};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    return run_system_impl(session, machine, paging, system, code_start,
        code_size, state, budget, SKR_X64_RUN_NATIVE, result);
}
#endif

const char *skr_x64_run_status_name(SkrX64RunStatus status) {
    static const char *const names[] = {
        "ok", "invalid argument", "native execution unavailable", "out of memory",
        "guest PC outside executable code", "unsupported guest instruction",
        "guest instruction budget exhausted", "translation failed", "execution failed",
        "guest memory fault", "guest page fault", "guest interrupt or segment fault",
        "guest halted until an eligible interrupt", "guest privilege fault",
        "guest system call or MSR fault", "guest divide error recurred without retirement",
        "guest port I/O fault", "host clock failure", "guest system call"
    };
    return (unsigned)status < sizeof names / sizeof names[0] ? names[status]
                                                              : "unknown";
}
