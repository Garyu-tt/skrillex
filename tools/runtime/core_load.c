/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Load the core image (core.h) into this process. It asks for nothing but
 * RELATIVE relocations; anything else means it is not such an image. */
#include "core.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define PAGE 4096u
#define MAX_SEGMENTS 16
#define MAX_IMAGE (16u * 1024u * 1024u)

static int read_at(int fd, void *to, size_t size, uint64_t offset) {
    return pread(fd, to, size, (off_t)offset) == (ssize_t)size;
}

static const char *load(int fd, uint8_t **base_out, uint64_t *entry_out) {
    Elf64_Ehdr h;
    Elf64_Phdr p[MAX_SEGMENTS];
    if (!read_at(fd, &h, sizeof h, 0) || memcmp(h.e_ident, ELFMAG, SELFMAG) ||
        h.e_ident[EI_CLASS] != ELFCLASS64 || h.e_type != ET_DYN || h.e_machine != EM_AARCH64 ||
        h.e_phentsize != sizeof p[0] || !h.e_phnum || h.e_phnum > MAX_SEGMENTS ||
        !read_at(fd, p, h.e_phnum * sizeof p[0], h.e_phoff))
        return "not an AArch64 position-independent image";
    uint64_t span = 0;
    for (unsigned i = 0; i < h.e_phnum; ++i) {
        if (p[i].p_type != PT_LOAD) continue;
        if (p[i].p_vaddr > MAX_IMAGE || p[i].p_memsz > MAX_IMAGE - p[i].p_vaddr ||
            p[i].p_filesz > p[i].p_memsz || (p[i].p_vaddr - p[i].p_offset) % PAGE ||
            ((p[i].p_flags & PF_W) && (p[i].p_flags & PF_X)))
            return "a segment is out of bounds or writable and executable";
        if (p[i].p_vaddr + p[i].p_memsz > span) span = p[i].p_vaddr + p[i].p_memsz;
    }
    if (!span || h.e_entry >= span) return "no code";
    span = (span + PAGE - 1) & ~(uint64_t)(PAGE - 1);
    uint8_t *base = mmap(NULL, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) return "cannot map the image";
    const Elf64_Phdr *dynamic = NULL;
    for (unsigned i = 0; i < h.e_phnum; ++i) {
        if (p[i].p_type == PT_DYNAMIC) dynamic = &p[i];
        if (p[i].p_type == PT_LOAD && !read_at(fd, base + p[i].p_vaddr, p[i].p_filesz, p[i].p_offset))
            return "the image is truncated";
    }
    uint64_t rela = 0, size = 0;
    if (dynamic) {
        if (dynamic->p_vaddr >= span || dynamic->p_memsz > span - dynamic->p_vaddr)
            return "bad dynamic section";
        const Elf64_Dyn *d = (const Elf64_Dyn *)(base + dynamic->p_vaddr);
        for (size_t i = 0; i < dynamic->p_memsz / sizeof *d && d[i].d_tag != DT_NULL; ++i) {
            if (d[i].d_tag == DT_RELA) rela = d[i].d_un.d_ptr;
            else if (d[i].d_tag == DT_RELASZ) size = d[i].d_un.d_val;
            else if (d[i].d_tag == DT_NEEDED || d[i].d_tag == DT_JMPREL || d[i].d_tag == DT_REL)
                return "the image wants a dynamic linker";
        }
    }
    if (rela > span || size > span - rela) return "bad relocation table";
    const Elf64_Rela *r = (const Elf64_Rela *)(base + rela);
    for (size_t i = 0; i < size / sizeof *r; ++i) {
        if (ELF64_R_TYPE(r[i].r_info) != R_AARCH64_RELATIVE || r[i].r_offset > span - 8)
            return "unexpected relocation";
        const uint64_t value = (uint64_t)(uintptr_t)base + (uint64_t)r[i].r_addend;
        memcpy(base + r[i].r_offset, &value, sizeof value);
    }
    for (unsigned i = 0; i < h.e_phnum; ++i) {
        if (p[i].p_type != PT_LOAD || (p[i].p_flags & PF_W)) continue;
        uint8_t *start = base + (p[i].p_vaddr & ~(uint64_t)(PAGE - 1));
        uint8_t *end = base + p[i].p_vaddr + p[i].p_memsz;
        if (p[i].p_flags & PF_X) __builtin___clear_cache((char *)start, (char *)end);
        if (mprotect(start, (size_t)(end - start),
                     PROT_READ | (p[i].p_flags & PF_X ? PROT_EXEC : 0)))
            return "cannot protect the image";
    }
    *base_out = base;
    *entry_out = h.e_entry;
    return NULL;
}

const SkrEngine *skr_core_load(const char *path, char *error, size_t error_size) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(error, error_size, "%s", strerror(errno));
        return NULL;
    }
    uint8_t *base = NULL;
    uint64_t entry = 0;
    const char *why = load(fd, &base, &entry);
    close(fd);
    if (why) {
        snprintf(error, error_size, "%s", why);
        return NULL;
    }
    const SkrCoreHost host = {
        .abi = SKR_CORE_HOST_ABI, .size = sizeof host, .arena_bytes = SKR_CORE_ARENA_BYTES,
        .arena = mmap(NULL, SKR_CORE_ARENA_BYTES, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)};
    if (host.arena == MAP_FAILED) {
        snprintf(error, error_size, "cannot map the code arena");
        return NULL;
    }
    const SkrEngine *engine = ((SkrCoreEntry)(uintptr_t)(base + entry))(&host);
    if (!engine) snprintf(error, error_size, "the image refused this host");
    return engine;
}
