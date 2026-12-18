/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone build configuration for the byte-preserved Bochs SoftFloat subset. */
#ifndef SKR_X86_SOFTFLOAT_CONFIG_H
#define SKR_X86_SOFTFLOAT_CONFIG_H
#include <stdint.h>
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define BX_LITTLE_ENDIAN 1
#elif !defined(__BYTE_ORDER__)
#error "SoftFloat requires an explicit compiler byte order"
#endif
#define BX_CPP_INLINE inline
#define BX_CONST64(value) UINT64_C(value)
/* Use portable integer primitives; no host floating point, TLS or intrinsics. */
#define BX_HAVE_INT128 0
#define BX_HAVE___BUILTIN_CLZ 0
#define SOFTFLOAT_FAST_INT64 1
#define SOFTFLOAT_FAST_DIV32TO16 1
#define SOFTFLOAT_FAST_DIV64TO32 1
#endif
