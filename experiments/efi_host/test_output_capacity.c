/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone host regression, from the repository root:
 * cc -Iinclude -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
 *   experiments/efi_host/test_output_capacity.c source/machine.c \
 *   -Wl,--gc-sections -o /tmp/skr-output-capacity
 * /tmp/skr-output-capacity
 * Use section GC to discard the unused experimental runner entry point.
 */
#define main skr_efi_host_entry
#include "main.c"
#undef main
#include <assert.h>

int main(void) {
    const uint64_t error = (UINT64_C(1) << 63) | 7;
    uint8_t data[2 * (MAX_TEXT + 2)] = {0};
    for (size_t i = 0; i < MAX_TEXT + 1; ++i) data[2*i] = 'A';
    TextOutput out = {0};
    SkrMachine ram = {0};
    assert(skr_machine_map_ram(&ram,2,data,sizeof data,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    /* A 4097-unit input fails without committing a visible prefix. */
    assert(output_string(&out,&ram,CON_OUT,2) == error && out.used == 0);
    data[2*MAX_TEXT] = 0;
    /* Exactly 4096 units plus the terminator are allowed. */
    assert(output_string(&out,&ram,CON_OUT,2) == 0 && out.used == MAX_TEXT);
    assert(output_string(&out,&ram,CON_OUT,2) == error && out.used == MAX_TEXT);
    assert(output_string(&out,&ram,CON_OUT,2+2*MAX_TEXT) == 0 && out.used == MAX_TEXT);
    for (size_t i = 0; i < MAX_TEXT; ++i) assert(out.units[i] == 'A');

    /* Failed reads after a partial append must not commit the scratch tail. */
    out = (TextOutput){0};
    uint8_t prefix[] = {'P',0,0,0}, partial[] = {'X',0,'Y',0}, suffix[] = {'Q',0,0,0};
    ram = (SkrMachine){0};
    assert(skr_machine_map_ram(&ram,2,prefix,sizeof prefix,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&ram,16,partial,sizeof partial,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&ram,32,suffix,sizeof suffix,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(output_string(&out,&ram,CON_OUT,2) == 0 && out.used == 1);
    assert(output_string(&out,&ram,CON_OUT,16) == error && out.used == 1 && out.units[0] == 'P');
    assert(output_string(&out,&ram,CON_OUT,32) == 0 && out.used == 2);
    assert(out.units[0] == 'P' && out.units[1] == 'Q');
    print_text(&out);
    return 0;
}
