/* SPDX-License-Identifier: GPL-3.0-or-later */
/* All conversion operands address [RDX]. */
X87_CASE(0xdf, 0x02, 2, 0) /* FILD m16 */
X87_CASE(0xdb, 0x02, 4, 0) /* FILD m32 */
X87_CASE(0xdf, 0x2a, 8, 0) /* FILD m64 */
X87_CASE(0xdf, 0x12, 2, 0) /* FIST m16 */
X87_CASE(0xdf, 0x1a, 2, 0) /* FISTP m16 */
X87_CASE(0xdb, 0x12, 4, 0) /* FIST m32 */
X87_CASE(0xdb, 0x1a, 4, 0) /* FISTP m32 */
X87_CASE(0xdf, 0x3a, 8, 0) /* FISTP m64 */
X87_CASE(0xd9, 0x12, 4, 0) /* FST m32 */
X87_CASE(0xd9, 0x1a, 4, 0) /* FSTP m32 */
X87_CASE(0xdd, 0x12, 8, 0) /* FST m64 */
X87_CASE(0xdd, 0x1a, 8, 0) /* FSTP m64 */
