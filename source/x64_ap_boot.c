/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_ap_boot.h"

#include <string.h>

#include "skrillex/x64_apic_bus.h"
#include "skrillex/x64_cpuid.h"
#include "skrillex/x64_syscall.h"

enum { ES, CS, SS, DS, FS, GS };
enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum { OP_ADD, OP_OR, OP_ADC, OP_SBB, OP_AND, OP_SUB, OP_XOR, OP_CMP };

#define FLAG_CF (1u << 0)
#define FLAG_FIXED (1u << 1)
#define FLAG_PF (1u << 2)
#define FLAG_AF (1u << 4)
#define FLAG_ZF (1u << 6)
#define FLAG_SF (1u << 7)
#define FLAG_IF (1u << 9)
#define FLAG_DF (1u << 10)
#define FLAG_OF (1u << 11)
#define FLAG_ID (1u << 21)
#define FLAG_ARITHMETIC (FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF | FLAG_OF)
#define FLAG_WRITABLE (FLAG_ARITHMETIC | FLAG_IF | FLAG_DF | FLAG_ID)
#define CR0_PG_BIT SKR_X64_CR0_PG
#define CR0_AFTER_INIT UINT64_C(0x60000010)
#define EFER_WRITABLE (SKR_X64_EFER_SCE | SKR_X64_EFER_LME | SKR_X64_EFER_NXE)

typedef struct Insn {
    SkrX64ApBoot *ap;
    uint32_t next; /* EIP of the next byte to fetch. */
    unsigned operand, address; /* Sizes in bytes: 2 or 4. */
    int segment; /* Override, or -1. */
    int rep, fault;
} Insn;

typedef struct Modrm {
    unsigned reg, rm, mod;
    int segment;
    uint32_t offset;
} Modrm;

static uint32_t mask_of(unsigned size) {
    return size >= 4 ? UINT32_MAX : (UINT32_C(1) << (size * 8)) - 1;
}

static int translate(const SkrX64ApBoot *ap, uint64_t linear, SkrX64MmuAccess access,
                     uint64_t *physical) {
    linear &= UINT32_MAX;
    if (!(ap->cr0 & CR0_PG_BIT)) {
        *physical = linear;
        return 1;
    }
    SkrX64MmuConfig config = ap->features;
    config.cr3 = ap->cr3;
    config.cr4 = ap->cr4;
    config.write_protect = !!(ap->cr0 & SKR_X64_CR0_WP);
    config.nx_enabled = !!(ap->efer & SKR_X64_EFER_NXE);
    config.cr0_extra_flags = 0;
    SkrX64MmuResult result;
    if (skr_x64_mmu_probe(ap->machine, &config, linear, access, 0, &result) != SKR_X64_MMU_OK)
        return 0;
    *physical = result.physical_address;
    return 1;
}

static uint32_t load(Insn *in, uint64_t linear, unsigned size) {
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i) {
        uint64_t physical, byte = 0;
        if (!translate(in->ap, linear + i, SKR_X64_MMU_READ, &physical) ||
            skr_machine_read_le(in->ap->machine, physical, 1, &byte) != SKR_MACHINE_OK) {
            in->fault = 1;
            return 0;
        }
        value |= (uint32_t)byte << (8 * i);
    }
    return value;
}

/* Replace expected with desired at a naturally aligned address. Returns 1 on
 * success, 0 when another processor changed the value, and marks a fault for
 * memory that is not plain RAM. Every read-modify-write goes through here, so
 * LOCK needs no separate path. */
static int exchange_memory(Insn *in, uint64_t linear, unsigned size, uint32_t expected,
                           uint32_t desired) {
    uint64_t physical;
    uint8_t *bytes;
    if ((linear & (size - 1)) ||
        !translate(in->ap, linear, SKR_X64_MMU_WRITE, &physical) ||
        skr_machine_ram_write_span(in->ap->machine, physical, size, &bytes) != SKR_MACHINE_OK ||
        ((uintptr_t)bytes & (size - 1))) {
        in->fault = 1;
        return 1;
    }
    if (size == 4) {
        uint32_t old = expected;
        return __atomic_compare_exchange_n((uint32_t *)(void *)bytes, &old, desired, 0,
                                           __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    if (size == 2) {
        uint16_t old = (uint16_t)expected;
        return __atomic_compare_exchange_n((uint16_t *)(void *)bytes, &old, (uint16_t)desired, 0,
                                           __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    uint8_t old = (uint8_t)expected;
    return __atomic_compare_exchange_n(bytes, &old, (uint8_t)desired, 0,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

static void store(Insn *in, uint64_t linear, unsigned size, uint32_t value) {
    for (unsigned i = 0; i < size; ++i) {
        uint64_t physical;
        if (!translate(in->ap, linear + i, SKR_X64_MMU_WRITE, &physical) ||
            skr_machine_write_le(in->ap->machine, physical, 1, (value >> (8 * i)) & 0xff) !=
                SKR_MACHINE_OK) {
            in->fault = 1;
            return;
        }
    }
}

static uint32_t fetch(Insn *in, unsigned size) {
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i) {
        const uint64_t linear = in->ap->segments[CS].base + in->next;
        uint64_t physical;
        uint8_t byte = 0;
        if (!translate(in->ap, linear, SKR_X64_MMU_EXECUTE, &physical) ||
            skr_machine_fetch(in->ap->machine, physical, &byte, 1) != SKR_MACHINE_OK) {
            in->fault = 1;
            return 0;
        }
        value |= (uint32_t)byte << (8 * i);
        ++in->next;
        if (!in->ap->segments[CS].big) in->next &= 0xffff;
    }
    return value;
}

static int32_t fetch_signed(Insn *in, unsigned size) {
    const uint32_t value = fetch(in, size);
    if (size == 1) return (int8_t)value;
    if (size == 2) return (int16_t)value;
    return (int32_t)value;
}

static uint32_t get_register(const SkrX64ApBoot *ap, unsigned index, unsigned size) {
    if (size == 1)
        return (ap->registers[index & 3] >> (index & 4 ? 8 : 0)) & 0xff;
    return ap->registers[index] & mask_of(size);
}

static void set_register(SkrX64ApBoot *ap, unsigned index, unsigned size, uint32_t value) {
    if (size == 1) {
        const unsigned shift = index & 4 ? 8 : 0;
        uint32_t *target = &ap->registers[index & 3];
        *target = (*target & ~(UINT32_C(0xff) << shift)) | ((value & 0xff) << shift);
        return;
    }
    ap->registers[index] = (ap->registers[index] & ~mask_of(size)) | (value & mask_of(size));
}

static Modrm decode_modrm(Insn *in) {
    const uint32_t byte = fetch(in, 1);
    Modrm m = {.reg = (byte >> 3) & 7, .rm = byte & 7, .mod = byte >> 6, .segment = DS};
    if (m.mod == 3) return m;
    const uint32_t *r = in->ap->registers;
    if (in->address == 2) {
        static const int8_t first[8] = {EBX, EBX, EBP, EBP, ESI, EDI, EBP, EBX};
        static const int8_t second[8] = {ESI, EDI, ESI, EDI, -1, -1, -1, -1};
        if (m.mod == 0 && m.rm == 6) {
            m.offset = fetch(in, 2);
        } else {
            m.offset = r[first[m.rm]] + (second[m.rm] >= 0 ? r[second[m.rm]] : 0);
            if (first[m.rm] == EBP) m.segment = SS;
            if (m.mod == 1) m.offset += (uint32_t)fetch_signed(in, 1);
            if (m.mod == 2) m.offset += fetch(in, 2);
        }
        m.offset &= 0xffff;
    } else {
        unsigned base = m.rm;
        if (base == ESP) {
            const uint32_t sib = fetch(in, 1);
            const unsigned index = (sib >> 3) & 7;
            base = sib & 7;
            if (index != ESP) m.offset = r[index] << (sib >> 6);
        }
        if (base == EBP && m.mod == 0) {
            m.offset += fetch(in, 4);
        } else {
            m.offset += r[base];
            if (base == EBP || base == ESP) m.segment = SS;
        }
        if (m.mod == 1) m.offset += (uint32_t)fetch_signed(in, 1);
        if (m.mod == 2) m.offset += fetch(in, 4);
    }
    if (in->segment >= 0) m.segment = in->segment;
    return m;
}

static uint64_t linear_of(const Insn *in, const Modrm *m) {
    return (in->ap->segments[m->segment].base + m->offset) & UINT32_MAX;
}

static uint32_t read_operand(Insn *in, const Modrm *m, unsigned size) {
    if (m->mod == 3) return get_register(in->ap, m->rm, size);
    return load(in, linear_of(in, m), size);
}

static void write_operand(Insn *in, const Modrm *m, unsigned size, uint32_t value) {
    if (m->mod == 3) set_register(in->ap, m->rm, size, value);
    else store(in, linear_of(in, m), size, value);
}

/* Commit a read-modify-write; 0 asks the caller to repeat the operation. */
static int commit_operand(Insn *in, const Modrm *m, unsigned size, uint32_t before,
                          uint32_t after) {
    if (m->mod == 3) {
        set_register(in->ap, m->rm, size, after);
        return 1;
    }
    return exchange_memory(in, linear_of(in, m), size, before, after);
}

static uint32_t result_flags(uint32_t value, unsigned size) {
    uint32_t flags = 0;
    value &= mask_of(size);
    if (!value) flags |= FLAG_ZF;
    if (value >> (size * 8 - 1)) flags |= FLAG_SF;
    if (!__builtin_parity(value & 0xff)) flags |= FLAG_PF;
    return flags;
}

static uint32_t alu(SkrX64ApBoot *ap, unsigned operation, uint32_t a, uint32_t b, unsigned size) {
    const uint32_t mask = mask_of(size), sign = UINT32_C(1) << (size * 8 - 1);
    const unsigned carry = (operation == OP_ADC || operation == OP_SBB) && (ap->eflags & FLAG_CF);
    uint32_t value, flags = 0;
    a &= mask;
    b &= mask;
    switch (operation) {
    case OP_ADD:
    case OP_ADC: {
        const uint64_t sum = (uint64_t)a + b + carry;
        value = (uint32_t)sum & mask;
        if (sum > mask) flags |= FLAG_CF;
        if (~(a ^ b) & (a ^ value) & sign) flags |= FLAG_OF;
        flags |= (a ^ b ^ value) & FLAG_AF;
        break;
    }
    case OP_SUB:
    case OP_SBB:
    case OP_CMP:
        value = (a - b - carry) & mask;
        if ((uint64_t)a < (uint64_t)b + carry) flags |= FLAG_CF;
        if ((a ^ b) & (a ^ value) & sign) flags |= FLAG_OF;
        flags |= (a ^ b ^ value) & FLAG_AF;
        break;
    case OP_OR: value = a | b; break;
    case OP_AND: value = a & b; break;
    default: value = a ^ b; break;
    }
    ap->eflags = (ap->eflags & ~FLAG_ARITHMETIC) | flags | result_flags(value, size);
    return value;
}

static void alu_operand(Insn *in, unsigned operation, const Modrm *m, uint32_t source,
                        unsigned size) {
    for (;;) {
        const uint32_t before = read_operand(in, m, size);
        if (in->fault) return;
        const uint32_t saved = in->ap->eflags;
        const uint32_t after = alu(in->ap, operation, before, source, size);
        if (operation == OP_CMP || commit_operand(in, m, size, before, after)) return;
        in->ap->eflags = saved;
    }
}

/* INC and DEC keep CF. */
static void step_operand(Insn *in, int decrement, const Modrm *m, unsigned size) {
    const uint32_t carry = in->ap->eflags & FLAG_CF;
    alu_operand(in, decrement ? OP_SUB : OP_ADD, m, 1, size);
    in->ap->eflags = (in->ap->eflags & ~FLAG_CF) | carry;
}

static void shift_operand(Insn *in, const Modrm *m, unsigned count, unsigned size) {
    const uint32_t value = read_operand(in, m, size);
    const unsigned bits = size * 8;
    count &= 31;
    if (in->fault || !count) return;
    uint32_t result, carry;
    if (m->reg == 4 || m->reg == 6) {
        result = count < bits ? (value << count) & mask_of(size) : 0;
        carry = count <= bits ? (value >> (bits - count)) & 1 : 0;
    } else if (m->reg == 5) {
        result = count < bits ? value >> count : 0;
        carry = count <= bits ? (value >> (count - 1)) & 1 : 0;
    } else if (m->reg == 7) {
        const int32_t wide = (int32_t)(value << (32 - bits)) >> (32 - bits);
        result = (uint32_t)(wide >> count) & mask_of(size);
        carry = (uint32_t)(wide >> (count - 1)) & 1;
    } else {
        in->fault = 1; /* Rotates are not used by start-up code. */
        return;
    }
    uint32_t flags = result_flags(result, size) | (carry ? FLAG_CF : 0);
    const uint32_t top = result >> (bits - 1);
    if (m->reg == 4 || m->reg == 6) flags |= (top ^ carry) ? FLAG_OF : 0;
    if (m->reg == 5) flags |= (value >> (bits - 1)) ? FLAG_OF : 0;
    in->ap->eflags = (in->ap->eflags & ~FLAG_ARITHMETIC) | flags;
    write_operand(in, m, size, result);
}

/* BT, BTS, BTR and BTC (kind 0..3). A register index addresses beyond the
 * operand, as on hardware. */
static void bit_test(Insn *in, unsigned kind, Modrm m, uint32_t index, int immediate,
                     unsigned size) {
    const unsigned bits = size * 8;
    if (m.mod != 3 && !immediate) {
        const int32_t wide = size == 2 ? (int16_t)index : (int32_t)index;
        m.offset += (uint32_t)((wide >> (size == 2 ? 4 : 5)) * (int32_t)size);
        if (in->address == 2) m.offset &= 0xffff;
    }
    const uint32_t bit = UINT32_C(1) << (index & (bits - 1));
    for (;;) {
        const uint32_t before = read_operand(in, &m, size);
        if (in->fault) return;
        in->ap->eflags = (in->ap->eflags & ~FLAG_CF) | (before & bit ? FLAG_CF : 0);
        if (!kind) return;
        const uint32_t after = kind == 1 ? before | bit : kind == 2 ? before & ~bit : before ^ bit;
        if (commit_operand(in, &m, size, before, after)) return;
    }
}

static int condition(uint32_t flags, unsigned code) {
    const int sign = !!(flags & FLAG_SF), overflow = !!(flags & FLAG_OF);
    int value;
    switch (code >> 1) {
    case 0: value = overflow; break;
    case 1: value = !!(flags & FLAG_CF); break;
    case 2: value = !!(flags & FLAG_ZF); break;
    case 3: value = !!(flags & (FLAG_CF | FLAG_ZF)); break;
    case 4: value = sign; break;
    case 5: value = !!(flags & FLAG_PF); break;
    case 6: value = sign != overflow; break;
    default: value = (flags & FLAG_ZF) || sign != overflow; break;
    }
    return code & 1 ? !value : value;
}

static void jump_near(Insn *in, uint32_t target) {
    in->next = in->operand == 2 ? target & 0xffff : target;
}

static void push(Insn *in, uint32_t value) {
    SkrX64ApBoot *ap = in->ap;
    const unsigned width = ap->segments[SS].big ? 4 : 2;
    const uint32_t pointer = (ap->registers[ESP] - in->operand) & mask_of(width);
    store(in, ap->segments[SS].base + pointer, in->operand, value);
    set_register(ap, ESP, width, pointer);
}

static uint32_t pop(Insn *in) {
    SkrX64ApBoot *ap = in->ap;
    const unsigned width = ap->segments[SS].big ? 4 : 2;
    const uint32_t pointer = ap->registers[ESP] & mask_of(width);
    const uint32_t value = load(in, ap->segments[SS].base + pointer, in->operand);
    set_register(ap, ESP, width, pointer + in->operand);
    return value;
}

static int read_descriptor(Insn *in, uint16_t selector, uint32_t *low, uint32_t *high) {
    const SkrX64ApBoot *ap = in->ap;
    const uint32_t offset = selector & ~7u;
    if ((selector & 4) || !offset || offset + 7 > ap->gdt_limit) {
        in->fault = 1;
        return 0;
    }
    *low = load(in, ap->gdt_base + offset, 4);
    *high = load(in, ap->gdt_base + offset + 4, 4);
    if (!(*high & 0x8000) || !(*high & 0x1000)) in->fault = 1; /* Present, code or data. */
    return !in->fault;
}

static uint64_t descriptor_base(uint32_t low, uint32_t high) {
    return (low >> 16) | ((high & 0xff) << 16) | (high & 0xff000000u);
}

static void load_segment(Insn *in, unsigned index, uint16_t selector) {
    SkrX64ApSegment *segment = &in->ap->segments[index];
    if (!(in->ap->cr0 & SKR_X64_CR0_PE)) {
        segment->selector = selector;
        segment->base = (uint64_t)selector << 4;
        return;
    }
    if (!(selector & ~3u) && index != CS && index != SS) {
        *segment = (SkrX64ApSegment){.selector = selector};
        return;
    }
    uint32_t low, high;
    if (!read_descriptor(in, selector, &low, &high)) return;
    *segment = (SkrX64ApSegment){.selector = selector, .base = descriptor_base(low, high),
                                 .big = !!(high & (1u << 22))};
}

static void jump_far(Insn *in, uint16_t selector, uint32_t offset) {
    SkrX64ApBoot *ap = in->ap;
    if (!(ap->cr0 & SKR_X64_CR0_PE)) {
        load_segment(in, CS, selector);
        ap->segments[CS].big = 0;
        jump_near(in, offset);
        return;
    }
    uint32_t low, high;
    if (!read_descriptor(in, selector, &low, &high)) return;
    if (!(high & 0x0800)) { /* Not a code segment. */
        in->fault = 1;
        return;
    }
    ap->segments[CS] = (SkrX64ApSegment){.selector = selector, .base = descriptor_base(low, high),
                                         .big = !!(high & (1u << 22))};
    if ((high & (1u << 21)) && (ap->efer & SKR_X64_EFER_LMA)) {
        ap->segments[CS].base = 0;
        ap->segments[CS].big = 1;
        in->next = offset;
        ap->status = SKR_X64_AP_LONG_MODE;
        return;
    }
    jump_near(in, offset);
}

static void write_control(Insn *in, unsigned index, uint32_t value) {
    SkrX64ApBoot *ap = in->ap;
    if (index == 0) {
        if ((value & CR0_PG_BIT) && (ap->efer & SKR_X64_EFER_LME)) {
            if (!(value & SKR_X64_CR0_PE) || !(ap->cr4 & SKR_X64_CR4_PAE)) in->fault = 1;
            else ap->efer |= SKR_X64_EFER_LMA;
        } else {
            ap->efer &= ~SKR_X64_EFER_LMA;
        }
        ap->cr0 = value | SKR_X64_CR0_ET;
    } else if (index == 3) {
        ap->cr3 = value & ~UINT32_C(0xfff);
    } else if (index == 4) {
        ap->cr4 = value;
    } else {
        in->fault = 1;
    }
}

static void read_msr(Insn *in) {
    SkrX64ApBoot *ap = in->ap;
    uint64_t value = 0;
    switch (ap->registers[ECX]) {
    case 0x1b: /* IA32_APIC_BASE */
        value = SKR_X64_LAPIC_BASE | SKR_X64_APIC_BASE_GLOBAL_ENABLE |
                (ap->apic_id ? 0 : SKR_X64_APIC_BASE_BSP);
        break;
    case 0x1a0: break; /* IA32_MISC_ENABLE: nothing to report. */
    case 0xc0000080: value = ap->efer; break;
    default: in->fault = 1; return;
    }
    ap->registers[EAX] = (uint32_t)value;
    ap->registers[EDX] = (uint32_t)(value >> 32);
}

static void write_msr(Insn *in) {
    SkrX64ApBoot *ap = in->ap;
    const uint64_t value = ((uint64_t)ap->registers[EDX] << 32) | ap->registers[EAX];
    if (ap->registers[ECX] == 0x1a0) return;
    if (ap->registers[ECX] != 0xc0000080 || (value & ~(EFER_WRITABLE | SKR_X64_EFER_LMA))) {
        in->fault = 1;
        return;
    }
    ap->efer = (value & EFER_WRITABLE) | (ap->efer & SKR_X64_EFER_LMA);
}

static void cpu_identification(SkrX64ApBoot *ap) {
    const uint32_t leaf = ap->registers[EAX];
    SkrX64CpuidResult id = skr_x64_cpuid(&ap->features, leaf, ap->registers[ECX]);
    if (leaf == 1) {
        id.ebx |= ap->apic_id << 24;
        id.edx |= 1u << 9; /* The local APIC. */
    }
    ap->registers[EAX] = id.eax;
    ap->registers[EBX] = id.ebx;
    ap->registers[ECX] = id.ecx;
    ap->registers[EDX] = id.edx;
}

static void two_byte(Insn *in) {
    SkrX64ApBoot *ap = in->ap;
    const uint32_t opcode = fetch(in, 1);
    const unsigned size = in->operand;
    if (opcode >= 0x80 && opcode <= 0x8f) {
        const int32_t relative = fetch_signed(in, size);
        if (condition(ap->eflags, opcode & 15)) jump_near(in, in->next + (uint32_t)relative);
        return;
    }
    switch (opcode) {
    case 0x01: {
        const Modrm m = decode_modrm(in);
        if (m.mod == 3 || (m.reg != 2 && m.reg != 3)) break;
        const uint64_t at = linear_of(in, &m);
        const uint16_t limit = (uint16_t)load(in, at, 2);
        uint32_t base = load(in, at + 2, 4);
        if (size == 2) base &= 0xffffff;
        if (m.reg == 2) ap->gdt_base = base, ap->gdt_limit = limit;
        else ap->idt_base = base, ap->idt_limit = limit;
        return;
    }
    case 0x08: /* INVD */
    case 0x09: /* WBINVD */
        return;
    case 0x1f:
        (void)decode_modrm(in);
        return;
    case 0x20:
    case 0x22: {
        const Modrm m = decode_modrm(in);
        if (opcode == 0x22) {
            write_control(in, m.reg, ap->registers[m.rm]);
        } else if (m.reg == 0 || m.reg == 3 || m.reg == 4) {
            ap->registers[m.rm] = (uint32_t)(m.reg == 0 ? ap->cr0 : m.reg == 3 ? ap->cr3 : ap->cr4);
        } else {
            in->fault = 1;
        }
        return;
    }
    case 0x30: write_msr(in); return;
    case 0x31: /* RDTSC: start-up code only needs a value that advances. */
        ap->registers[EAX] = (uint32_t)ap->steps;
        ap->registers[EDX] = (uint32_t)(ap->steps >> 32);
        return;
    case 0x32: read_msr(in); return;
    case 0xa2: cpu_identification(ap); return;
    case 0xa3: case 0xab: case 0xb3: case 0xbb: {
        const Modrm m = decode_modrm(in);
        bit_test(in, (opcode >> 3) & 3, m, get_register(ap, m.reg, size), 0, size);
        return;
    }
    case 0xba: {
        const Modrm m = decode_modrm(in);
        const uint32_t index = fetch(in, 1);
        if (m.reg < 4) break;
        bit_test(in, m.reg - 4, m, index, 1, size);
        return;
    }
    case 0xae: { /* LFENCE, MFENCE, SFENCE. */
        const Modrm m = decode_modrm(in);
        if (m.mod != 3 || m.reg < 5) break;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return;
    }
    case 0xb6: case 0xb7: case 0xbe: case 0xbf: {
        const Modrm m = decode_modrm(in);
        const unsigned from = opcode & 1 ? 2 : 1;
        uint32_t value = read_operand(in, &m, from);
        if (opcode >= 0xbe) value = from == 1 ? (uint32_t)(int8_t)value : (uint32_t)(int16_t)value;
        set_register(ap, m.reg, size, value);
        return;
    }
    default: break;
    }
    in->fault = 1;
}

static void execute(Insn *in) {
    SkrX64ApBoot *ap = in->ap;
    uint32_t opcode;
    for (;;) {
        opcode = fetch(in, 1);
        if (in->fault) return;
        if (opcode == 0x66) in->operand = ap->segments[CS].big ? 2 : 4;
        else if (opcode == 0x67) in->address = ap->segments[CS].big ? 2 : 4;
        else if (opcode == 0x26) in->segment = ES;
        else if (opcode == 0x2e) in->segment = CS;
        else if (opcode == 0x36) in->segment = SS;
        else if (opcode == 0x3e) in->segment = DS;
        else if (opcode == 0x64) in->segment = FS;
        else if (opcode == 0x65) in->segment = GS;
        else if (opcode == 0xf3) in->rep = 1;
        else if (opcode != 0xf0) break; /* LOCK: every RMW is atomic already. */
        if (((in->next - ap->eip) & 0xffff) > 14) {
            in->fault = 1;
            return;
        }
    }
    const unsigned size = opcode & 1 ? in->operand : 1;
    if (opcode < 0x40 && (opcode & 7) < 6) {
        const unsigned operation = opcode >> 3;
        if ((opcode & 7) < 4) {
            const Modrm m = decode_modrm(in);
            if (opcode & 2) {
                const uint32_t source = read_operand(in, &m, size);
                const uint32_t value = alu(ap, operation, get_register(ap, m.reg, size),
                                           source, size);
                if (operation != OP_CMP) set_register(ap, m.reg, size, value);
            } else {
                alu_operand(in, operation, &m, get_register(ap, m.reg, size), size);
            }
        } else {
            const Modrm accumulator = {.mod = 3, .rm = EAX};
            alu_operand(in, operation, &accumulator, fetch(in, size), size);
        }
        return;
    }
    if (opcode >= 0x40 && opcode <= 0x4f) {
        const Modrm m = {.mod = 3, .rm = opcode & 7};
        step_operand(in, opcode >= 0x48, &m, in->operand);
        return;
    }
    if (opcode >= 0x50 && opcode <= 0x57) {
        push(in, get_register(ap, opcode & 7, in->operand));
        return;
    }
    if (opcode >= 0x58 && opcode <= 0x5f) {
        const uint32_t value = pop(in);
        set_register(ap, opcode & 7, in->operand, value);
        return;
    }
    if (opcode >= 0x70 && opcode <= 0x7f) {
        const int32_t relative = fetch_signed(in, 1);
        if (condition(ap->eflags, opcode & 15)) jump_near(in, in->next + (uint32_t)relative);
        return;
    }
    if (opcode >= 0xb0 && opcode <= 0xbf) {
        const unsigned width = opcode < 0xb8 ? 1 : in->operand;
        set_register(ap, opcode & 7, width, fetch(in, width));
        return;
    }
    switch (opcode) {
    case 0x0f: two_byte(in); return;
    case 0x68: push(in, fetch(in, in->operand)); return;
    case 0x6a: push(in, (uint32_t)fetch_signed(in, 1)); return;
    case 0x80: case 0x81: case 0x83: {
        const Modrm m = decode_modrm(in);
        const unsigned width = opcode == 0x80 ? 1 : in->operand;
        const uint32_t source = opcode == 0x81 ? fetch(in, width) : (uint32_t)fetch_signed(in, 1);
        alu_operand(in, m.reg, &m, source, width);
        return;
    }
    case 0x84: case 0x85: {
        const Modrm m = decode_modrm(in);
        (void)alu(ap, OP_AND, read_operand(in, &m, size), get_register(ap, m.reg, size), size);
        return;
    }
    case 0x86: case 0x87: {
        const Modrm m = decode_modrm(in);
        const uint32_t source = get_register(ap, m.reg, size);
        uint32_t before;
        do before = read_operand(in, &m, size);
        while (!in->fault && !commit_operand(in, &m, size, before, source));
        set_register(ap, m.reg, size, before);
        return;
    }
    case 0x88: case 0x89: {
        const Modrm m = decode_modrm(in);
        write_operand(in, &m, size, get_register(ap, m.reg, size));
        return;
    }
    case 0x8a: case 0x8b: {
        const Modrm m = decode_modrm(in);
        set_register(ap, m.reg, size, read_operand(in, &m, size));
        return;
    }
    case 0x8c: {
        const Modrm m = decode_modrm(in);
        if (m.reg > GS) break;
        write_operand(in, &m, m.mod == 3 ? in->operand : 2, ap->segments[m.reg].selector);
        return;
    }
    case 0x8d: {
        const Modrm m = decode_modrm(in);
        if (m.mod == 3) break;
        set_register(ap, m.reg, in->operand, m.offset);
        return;
    }
    case 0x8e: {
        const Modrm m = decode_modrm(in);
        if (m.reg > GS || m.reg == CS) break;
        load_segment(in, m.reg, (uint16_t)read_operand(in, &m, 2));
        return;
    }
    case 0x90: /* NOP, or PAUSE with the REP prefix. */
        if (in->rep) ap->status = SKR_X64_AP_PAUSED;
        return;
    case 0x9c: push(in, ap->eflags); return;
    case 0x9d: {
        const uint32_t writable = FLAG_WRITABLE & mask_of(in->operand);
        ap->eflags = (ap->eflags & ~writable) | (pop(in) & writable) | FLAG_FIXED;
        return;
    }
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: {
        const unsigned segment = in->segment >= 0 ? (unsigned)in->segment : DS;
        const uint64_t at = ap->segments[segment].base + fetch(in, in->address);
        if (opcode & 2) store(in, at, size, get_register(ap, EAX, size));
        else set_register(ap, EAX, size, load(in, at, size));
        return;
    }
    case 0xa8: case 0xa9:
        (void)alu(ap, OP_AND, get_register(ap, EAX, size), fetch(in, size), size);
        return;
    case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        const Modrm m = decode_modrm(in);
        const unsigned count = opcode < 0xd0 ? fetch(in, 1) :
            opcode < 0xd2 ? 1 : get_register(ap, ECX, 1);
        shift_operand(in, &m, count, size);
        return;
    }
    case 0xc3: jump_near(in, pop(in)); return;
    case 0xc6: case 0xc7: {
        const Modrm m = decode_modrm(in);
        if (m.reg) break;
        write_operand(in, &m, size, fetch(in, size));
        return;
    }
    case 0xe8: {
        const int32_t relative = fetch_signed(in, in->operand);
        push(in, in->next);
        jump_near(in, in->next + (uint32_t)relative);
        return;
    }
    case 0xe9: {
        const int32_t relative = fetch_signed(in, in->operand);
        jump_near(in, in->next + (uint32_t)relative);
        return;
    }
    case 0xea: {
        const uint32_t offset = fetch(in, in->operand);
        const uint16_t selector = (uint16_t)fetch(in, 2);
        if (!in->fault) jump_far(in, selector, offset);
        return;
    }
    case 0xeb: {
        const int32_t relative = fetch_signed(in, 1);
        jump_near(in, in->next + (uint32_t)relative);
        return;
    }
    case 0xf4: ap->status = SKR_X64_AP_HALTED; return;
    case 0xf5: ap->eflags ^= FLAG_CF; return;
    case 0xf8: ap->eflags &= ~FLAG_CF; return;
    case 0xf9: ap->eflags |= FLAG_CF; return;
    case 0xfa: ap->eflags &= ~FLAG_IF; return;
    case 0xfc: ap->eflags &= ~FLAG_DF; return;
    case 0xfd: ap->eflags |= FLAG_DF; return;
    case 0xf6: case 0xf7: {
        const Modrm m = decode_modrm(in);
        if (m.reg == 0) {
            const uint32_t value = read_operand(in, &m, size);
            (void)alu(ap, OP_AND, value, fetch(in, size), size);
        } else if (m.reg == 2) {
            write_operand(in, &m, size, ~read_operand(in, &m, size));
        } else if (m.reg == 3) {
            const uint32_t value = read_operand(in, &m, size);
            write_operand(in, &m, size, alu(ap, OP_SUB, 0, value, size));
        } else {
            break;
        }
        return;
    }
    case 0xfe: case 0xff: {
        const Modrm m = decode_modrm(in);
        if (m.reg < 2) {
            step_operand(in, (int)m.reg, &m, size);
        } else if (opcode == 0xff && (m.reg == 2 || m.reg == 4)) {
            const uint32_t target = read_operand(in, &m, in->operand);
            if (m.reg == 2) push(in, in->next);
            jump_near(in, target);
        } else if (opcode == 0xff && m.reg == 6) {
            push(in, read_operand(in, &m, in->operand));
        } else {
            break;
        }
        return;
    }
    default: break;
    }
    in->fault = 1;
}

void skr_x64_ap_boot_reset(SkrX64ApBoot *ap, const SkrMachine *machine,
                           const SkrX64MmuConfig *features, uint32_t apic_id,
                           uint64_t start_address) {
    memset(ap, 0, sizeof *ap);
    ap->machine = machine;
    ap->features = *features;
    ap->apic_id = apic_id;
    ap->eflags = FLAG_FIXED;
    ap->cr0 = CR0_AFTER_INIT;
    ap->registers[EDX] = 6u << 8; /* The CPUID signature, as after INIT. */
    ap->segments[CS].selector = (uint16_t)(start_address >> 4);
    ap->segments[CS].base = start_address;
    ap->gdt_limit = ap->idt_limit = 0xffff;
}

SkrX64ApStatus skr_x64_ap_boot_run(SkrX64ApBoot *ap, uint64_t max_steps) {
    if (ap->status == SKR_X64_AP_PAUSED) ap->status = SKR_X64_AP_RUNNING;
    for (uint64_t step = 0; step < max_steps && ap->status == SKR_X64_AP_RUNNING; ++step) {
        const unsigned size = ap->segments[CS].big ? 4 : 2;
        Insn in = {.ap = ap, .next = ap->eip, .operand = size, .address = size, .segment = -1};
        const SkrX64ApBoot before = *ap;
        execute(&in);
        if (in.fault) {
            *ap = before;
            ap->fault_address = ap->segments[CS].base + ap->eip;
            ap->status = SKR_X64_AP_FAULT;
            break;
        }
        ap->eip = in.next;
        ++ap->steps;
    }
    return ap->status;
}

int skr_x64_ap_boot_state(const SkrX64ApBoot *ap, SkrX64SystemState *state) {
    if (ap->status != SKR_X64_AP_LONG_MODE) return 0;
    memset(state, 0, sizeof *state);
    for (unsigned i = 0; i < 8; ++i) state->registers[i] = ap->registers[i];
    state->rip = ap->eip;
    state->rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    state->defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS;
    state->cr3 = ap->cr3;
    state->cr3_loaded = 1;
    state->cr4 = ap->cr4;
    state->cr4_loaded = 1;
    state->write_protect = !!(ap->cr0 & SKR_X64_CR0_WP);
    state->nx_enabled = !!(ap->efer & SKR_X64_EFER_NXE);
    state->cr0_extra_flags = ap->cr0 & SKR_X64_CR0_EXTRA_FLAGS;
    state->mmu_controls_loaded = 1;
    state->syscall.sce = !!(ap->efer & SKR_X64_EFER_SCE);
    state->gdtr_base = ap->gdt_base;
    state->gdtr_limit = ap->gdt_limit;
    state->gdtr_loaded = 1;
    state->idtr_base = ap->idt_base;
    state->idtr_limit = ap->idt_limit;
    state->idtr_loaded = 1;
    state->es = ap->segments[ES].selector;
    state->cs = ap->segments[CS].selector;
    state->ss = ap->segments[SS].selector;
    state->ds = ap->segments[DS].selector;
    state->fs = ap->segments[FS].selector;
    state->gs = ap->segments[GS].selector;
    state->segments_loaded = 1;
    return 1;
}
