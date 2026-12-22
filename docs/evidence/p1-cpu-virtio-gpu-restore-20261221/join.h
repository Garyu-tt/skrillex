/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef JOIN_H
#define JOIN_H
#include "skrillex/machine.h"
#include "skrillex/x64_pic8259.h"
#include <stddef.h>
#include <stdint.h>
enum { GRAPH_BYTES=131285, MARK=0x5ca11ab1, GRAPH_OPS=27 };
#define DMA_GPA UINT64_C(0x200000000)
#define GPU_VA UINT32_C(0x203000)
#define MARK_VA UINT32_C(0x610000)
size_t instructions(uint8_t *p, unsigned steps);
void attach_graphics(SkrMachine *, SkrX64Pic8259 *, const uint8_t *, unsigned);
void check_graphics(SkrMachine *, SkrX64Pic8259 *, uint8_t *, unsigned, int);
void close_graphics(SkrMachine *, int);
#endif
