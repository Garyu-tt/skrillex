/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "guest.h"
#include "skrillex/x64_cpuid.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <unistd.h>

#define SYSTEM_BYTES (UINT64_C(16) << 20)
#define STACK_BYTES (UINT64_C(8) << 20)
#define SYS_GDT 0x0000u
#define SYS_STUB 0x1000u
#define SYS_PML4 0x2000u
#define SYS_PDPT 0x3000u     /* user */
#define SYS_PDPT_K 0x4000u   /* supervisor mapping of the system area */
#define SYS_PD_K 0x5000u
#define SYS_PT_K 0x6000u
#define SYS_PD 0x10000u      /* one per GiB */
#define SYS_PT 0x80000u      /* one per 2 MiB */
#define MAX_GUEST (UINT64_C(4) << 30)
/* The supervisor pages sit at 512 GiB, outside any user address. */
#define KERNEL_BASE (UINT64_C(1) << 39)

static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

static uint8_t *pte(Guest *g, uint64_t address) {
    return g->system + SYS_PT + (address >> 12) * 8;
}

#ifdef SKR_DIRECT_MEMORY
static void host_protect(Guest *g, uint64_t address, uint64_t length, int rights) {
    if (length && mprotect(g->ram + address, length, rights) && errno != EACCES) abort();
}
#define GUEST_UNMAPPED_RIGHTS PROT_NONE
#else
#define GUEST_UNMAPPED_RIGHTS (PROT_READ | PROT_WRITE)
#endif

void guest_set_prot(Guest *g, uint64_t address, uint64_t length, unsigned prot) {
    ++g->mapping_generation;
    for (uint64_t a = address; a < address + length; a += GUEST_PAGE) {
        g->prot[a >> 12] = (uint8_t)prot;
        uint64_t entry = 0;
        if (prot & (GUEST_R | GUEST_W | GUEST_X))
            entry = a | 1u | 4u | (prot & GUEST_W ? 2u : 0) |
                    (prot & GUEST_SHARED ? 0x200u : 0) | /* software bit: translator */
                    (prot & GUEST_X ? 0 : UINT64_C(1) << 63);
        put64(pte(g, a), entry);
    }
#ifdef SKR_DIRECT_MEMORY
    /* A shared file mapping the host may only read keeps refusing writes. */
    host_protect(g, address, length, !(prot & (GUEST_R | GUEST_W | GUEST_X)) ? PROT_NONE
                 : prot & GUEST_W ? PROT_READ | PROT_WRITE : PROT_READ);
#endif
}

int guest_range_free(const Guest *g, uint64_t address, uint64_t length) {
    if (!length || address >= g->size || length > g->size - address) return 0;
    for (uint64_t a = address; a < address + length; a += GUEST_PAGE)
        if (g->prot[a >> 12]) return 0;
    return 1;
}

uint64_t guest_find(Guest *g, uint64_t length) {
    if (!length || length > g->mmap_top - g->mmap_low) return 0;
    uint64_t run = 0;
    for (uint64_t a = g->mmap_top; a > g->mmap_low; a -= GUEST_PAGE) {
        run = g->prot[(a - GUEST_PAGE) >> 12] ? 0 : run + GUEST_PAGE;
        if (run == length) return a - GUEST_PAGE;
    }
    return 0;
}

void *guest_ptr(const Guest *g, uint64_t address, uint64_t length, unsigned need) {
    if (address >= g->size || length > g->size - address) return NULL;
    if (length)
        for (uint64_t page = address >> 12; page <= (address + length - 1) >> 12; ++page)
            if ((g->prot[page] & need) != need) return NULL;
    return g->ram + address;
}

const char *guest_string(const Guest *g, uint64_t address) {
    for (uint64_t a = address; a < g->size;) {
        const uint64_t end = (a | (GUEST_PAGE - 1)) + 1;
        if (!(g->prot[a >> 12] & GUEST_R)) return NULL;
        if (memchr(g->ram + a, 0, end - a)) return (const char *)g->ram + address;
        a = end;
    }
    return NULL;
}

int guest_init(Guest *g, uint64_t size) {
    if (size < (UINT64_C(256) << 20) || size > MAX_GUEST || (size & ((UINT64_C(2) << 20) - 1)))
        return 0;
    g->size = size;
    g->system_size = SYSTEM_BYTES;
#ifdef SKR_DIRECT_MEMORY
    const uint64_t reserved = GUEST_DIRECT_SPAN;
#else
    const uint64_t reserved = size;
#endif
    g->ram = mmap(NULL, reserved, GUEST_UNMAPPED_RIGHTS,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    g->system = mmap(NULL, SYSTEM_BYTES, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    g->prot = calloc(size >> 12, 1);
    if (g->ram == MAP_FAILED || g->system == MAP_FAILED || !g->prot) return 0;

    /* Null, unused, kernel code (16), kernel data (24), user data (32), user code (40). */
    put64(g->system + SYS_GDT + 16, UINT64_C(0x00209a0000000000));
    put64(g->system + SYS_GDT + 24, UINT64_C(0x0000920000000000));
    put64(g->system + SYS_GDT + 32, UINT64_C(0x0000f20000000000));
    put64(g->system + SYS_GDT + 40, UINT64_C(0x0020fa0000000000));
    g->system[SYS_STUB] = 0xf4; /* SYSCALL lands on HLT: back to the host. */

    const uint64_t base = size; /* physical address of the system area */
    put64(g->system + SYS_PML4, (base + SYS_PDPT) | 7u);
    put64(g->system + SYS_PML4 + 8, (base + SYS_PDPT_K) | 3u);
    put64(g->system + SYS_PDPT_K, (base + SYS_PD_K) | 3u);
    put64(g->system + SYS_PD_K, (base + SYS_PT_K) | 3u);
    put64(g->system + SYS_PT_K, (base + SYS_GDT) | 3u);
    put64(g->system + SYS_PT_K + 8, (base + SYS_STUB) | 1u);
    for (uint64_t gib = 0; gib < (size + (UINT64_C(1) << 30) - 1) >> 30; ++gib)
        put64(g->system + SYS_PDPT + gib * 8, (base + SYS_PD + gib * 4096) | 7u);
    for (uint64_t i = 0; i < size >> 21; ++i)
        put64(g->system + SYS_PD + i * 8, (base + SYS_PT + i * 4096) | 7u);

    g->paging = (SkrX64MmuConfig){.cr3 = base + SYS_PML4, .physical_address_bits = 36,
        .write_protect = 1, .nx_enabled = 1, .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE,
        .cr0_extra_flags = SKR_X64_CR0_MP};
    return 1;
}

void guest_reset(Guest *g) {
    void *p = mmap(g->ram, g->size, GUEST_UNMAPPED_RIGHTS,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
    if (p == MAP_FAILED) abort();
    ++g->mapping_generation;
    memset(g->system + SYS_PT, 0, (g->size >> 12) * 8);
    memset(g->prot, 0, g->size >> 12);
}

const char *guest_path(const Guest *g, const char *path, char *buffer, size_t size) {
    if (!g->root || path[0] != '/') return path;
    if ((size_t)snprintf(buffer, size, "%s%s", g->root, path) >= size) return path;
    return access(buffer, F_OK) ? path : buffer;
}

typedef struct Image {
    uint64_t entry, phdr, base, end;
    unsigned phnum;
    char interpreter[4096];
} Image;

/* Map one ET_EXEC or ET_DYN x86-64 file. Returns 0 or a negative errno. */
static int load_elf(Guest *g, const char *path, uint64_t dyn_base, Image *out) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    Elf64_Ehdr h;
    Elf64_Phdr p[64];
    int rc = -ENOEXEC;
    if (pread(fd, &h, sizeof h, 0) != sizeof h || memcmp(h.e_ident, ELFMAG, SELFMAG) ||
        h.e_ident[EI_CLASS] != ELFCLASS64 || h.e_machine != EM_X86_64 ||
        (h.e_type != ET_EXEC && h.e_type != ET_DYN) || h.e_phentsize != sizeof p[0] ||
        !h.e_phnum || h.e_phnum > 64 ||
        pread(fd, p, h.e_phnum * sizeof p[0], (off_t)h.e_phoff) !=
            (ssize_t)(h.e_phnum * sizeof p[0]))
        goto done;
    uint64_t low = UINT64_MAX, high = 0;
    for (unsigned i = 0; i < h.e_phnum; ++i)
        if (p[i].p_type == PT_LOAD && p[i].p_memsz) {
            if (p[i].p_filesz > p[i].p_memsz || p[i].p_vaddr >= g->size ||
                p[i].p_memsz > g->size - p[i].p_vaddr ||
                ((p[i].p_vaddr ^ p[i].p_offset) & (GUEST_PAGE - 1))) goto done;
            if ((p[i].p_vaddr & ~(GUEST_PAGE - 1)) < low) low = p[i].p_vaddr & ~(GUEST_PAGE - 1);
            if (p[i].p_vaddr + p[i].p_memsz > high) high = p[i].p_vaddr + p[i].p_memsz;
        }
    if (low >= high) goto done;
    high = (high + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    const uint64_t bias = h.e_type == ET_DYN ? dyn_base - low : 0;
    if (low + bias < 0x10000 || high + bias > g->mmap_top ||
        !guest_range_free(g, low + bias, high - low)) { rc = -ENOMEM; goto done; }
    *out = (Image){.entry = h.e_entry + bias, .base = low + bias, .end = high + bias,
                   .phnum = h.e_phnum};
    for (unsigned i = 0; i < h.e_phnum; ++i) {
        if (p[i].p_type == PT_INTERP) {
            if (!p[i].p_filesz || p[i].p_filesz > sizeof out->interpreter ||
                pread(fd, out->interpreter, p[i].p_filesz, (off_t)p[i].p_offset) !=
                    (ssize_t)p[i].p_filesz || out->interpreter[p[i].p_filesz - 1]) goto done;
        }
        if (p[i].p_type != PT_LOAD || !p[i].p_memsz) continue;
        const uint64_t address = p[i].p_vaddr + bias;
        const uint64_t first = address & ~(GUEST_PAGE - 1);
        const uint64_t last = (address + p[i].p_memsz + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
#ifdef SKR_DIRECT_MEMORY
        host_protect(g, first, last - first, PROT_READ | PROT_WRITE); /* until set below */
#endif
        if (p[i].p_filesz &&
            pread(fd, g->ram + address, p[i].p_filesz, (off_t)p[i].p_offset) !=
                (ssize_t)p[i].p_filesz) goto done;
        const unsigned prot = GUEST_MAPPED | (p[i].p_flags & PF_R ? GUEST_R : 0) |
            (p[i].p_flags & PF_W ? GUEST_W : 0) | (p[i].p_flags & PF_X ? GUEST_X : 0);
        /* Segments may share a page: it gets the union of their rights. */
        for (uint64_t a = first; a < last; a += GUEST_PAGE)
            guest_set_prot(g, a, GUEST_PAGE, prot | g->prot[a >> 12]);
        if (h.e_phoff >= p[i].p_offset && h.e_phoff < p[i].p_offset + p[i].p_filesz)
            out->phdr = address + (h.e_phoff - p[i].p_offset);
    }
    rc = 0;
done:
    close(fd);
    return rc;
}

/* Build the address space and initial stack of a new program. argv and envp
 * are host pointers that must not point into guest memory. */
int guest_load(Guest *g, const char *path, char *const argv[], char *const envp[]) {
    g->mmap_low = UINT64_C(0x10000000);
    g->mmap_top = g->size - STACK_BYTES - (UINT64_C(1) << 20);
    guest_reset(g);
    Image program, interpreter = {0};
    char host[4096], host_interp[4096];
    int rc = load_elf(g, guest_path(g, path, host, sizeof host),
                      UINT64_C(0x08000000), &program);
    if (rc) return rc;
    if (program.interpreter[0]) {
        rc = load_elf(g, guest_path(g, program.interpreter, host_interp, sizeof host_interp),
                      g->mmap_top - (UINT64_C(64) << 20), &interpreter);
        if (rc) return rc;
    }
    /* /proc/self/exe is absolute, as seen from inside the guest root. */
    char *real = realpath(guest_path(g, path, host, sizeof host), NULL);
    if (real) {
        const size_t prefix = g->root ? strlen(g->root) : 0;
        const char *inside = prefix && !strncmp(real, g->root, prefix) && real[prefix] == '/'
                                 ? real + prefix : real;
        snprintf(g->exe, sizeof g->exe, "%s", inside);
        free(real);
    } else {
        snprintf(g->exe, sizeof g->exe, "%s", path);
    }
    g->brk_base = g->brk_end = program.end;
    g->brk_limit = program.end < g->mmap_low ? g->mmap_low : program.end + (UINT64_C(128) << 20);
    if (g->brk_limit > g->mmap_top) g->brk_limit = g->mmap_top;
    /* Keep later allocations above the program break. */
    if (g->mmap_low < g->brk_limit) g->mmap_low = g->brk_limit;

    const uint64_t top = g->size - GUEST_PAGE;
    guest_set_prot(g, top - STACK_BYTES, STACK_BYTES, GUEST_MAPPED | GUEST_R | GUEST_W);
    uint64_t sp = top;
    size_t argc = 0, envc = 0, bytes = 0;
    for (; argv[argc]; ++argc) bytes += strlen(argv[argc]) + 1;
    for (; envp[envc]; ++envc) bytes += strlen(envp[envc]) + 1;
    if (bytes + (argc + envc) * 8 > STACK_BYTES / 4) return -E2BIG;

    uint64_t *pointers = malloc((argc + envc + 2) * sizeof *pointers);
    if (!pointers) return -ENOMEM;
    size_t n = 0;
    for (size_t i = 0; i < argc + envc; ++i) {
        const char *s = i < argc ? argv[i] : envp[i - argc];
        const size_t length = strlen(s) + 1;
        sp -= length;
        memcpy(g->ram + sp, s, length);
        if (i == argc) pointers[n++] = 0;
        pointers[n++] = sp;
    }
    if (!envc) pointers[n++] = 0;
    pointers[n++] = 0;

    sp -= strlen(path) + 1;
    const uint64_t execfn = sp;
    memcpy(g->ram + sp, path, strlen(path) + 1);
    sp -= 16;
    const uint64_t random = sp;
    if (getrandom(g->ram + sp, 16, 0) != 16) { free(pointers); return -EIO; }
    sp -= 16;
    const uint64_t platform = sp;
    memcpy(g->ram + sp, "x86_64", 7);

    const uint64_t auxv[] = {
        AT_PHDR, program.phdr, AT_PHENT, sizeof(Elf64_Phdr), AT_PHNUM, program.phnum,
        AT_PAGESZ, GUEST_PAGE, AT_BASE, interpreter.base, AT_FLAGS, 0,
        AT_ENTRY, program.entry, AT_UID, getuid(), AT_EUID, geteuid(),
        AT_GID, getgid(), AT_EGID, getegid(), AT_SECURE, 0, AT_CLKTCK, 100,
        AT_HWCAP, skr_x64_cpuid(&g->paging, 1, 0).edx, AT_RANDOM, random, AT_EXECFN, execfn,
        AT_PLATFORM, platform, AT_NULL, 0};
    const size_t words = 1 + n + sizeof auxv / 8;
    sp = (sp - words * 8) & ~UINT64_C(15);
    put64(g->ram + sp, argc);
    memcpy(g->ram + sp + 8, pointers, n * 8);
    memcpy(g->ram + sp + 8 + n * 8, auxv, sizeof auxv);
    free(pointers);

    *g->state = (SkrX64SystemState){
        .rip = program.interpreter[0] ? interpreter.entry : program.entry,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = 40 | 3, .ss = 32 | 3, .segments_loaded = 1,
        .gdtr_base = KERNEL_BASE, .gdtr_limit = 47, .gdtr_loaded = 1,
        .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE | SKR_X64_CR4_OSFXSR |
               SKR_X64_CR4_OSXMMEXCPT,
        .cr4_loaded = 1,
        .syscall = {.star = (UINT64_C(16) << 32) | (UINT64_C(24) << 48),
                    .lstar = KERNEL_BASE + SYS_STUB, .sce = 1,
                    .fmask = SKR_X64_INTERRUPT_RFLAGS_IF | 0x400},
    };
    g->state->registers[4] = sp;
    guest_self->clear_child_tid = 0; /* a new program has registered none */
    return 0;
}
