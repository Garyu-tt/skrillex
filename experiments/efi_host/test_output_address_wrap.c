/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-only regression (from repository root):
 * cc -Iinclude -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
 *   experiments/efi_host/test_output_address_wrap.c source/machine.c \
 *   -Wl,--gc-sections -o /tmp/skr-output-wrap
 * /tmp/skr-output-wrap
 */
#define main skr_efi_host_entry
#include "main.c"
#undef main
#include <assert.h>

int main(void) {
    const uint64_t error = (UINT64_C(1) << 63) | 7;
    uint8_t low[] = {0,0}, high[] = {'X',0,'Y',0}, prefix[] = {'P',0,0,0};
    SkrMachine ram = {0};
    TextOutput out = {0};
    assert(skr_machine_map_ram(&ram,0,low,sizeof low,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&ram,2,prefix,sizeof prefix,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&ram,UINT64_MAX-3,high,sizeof high,SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(output_string(&out,&ram,CON_OUT,2) == 0 && out.used == 1 && out.units[0] == 'P');
    /* Without the increment guard, the wrapped low-address NUL would commit XY. */
    assert(output_string(&out,&ram,CON_OUT,UINT64_MAX-3) == error);
    assert(out.used == 1 && out.units[0] == 'P');
    /* An actual NUL in the last aligned unit is legal. */
    high[2] = 0;
    assert(output_string(&out,&ram,CON_OUT,UINT64_MAX-3) == 0);
    assert(out.used == 2 && out.units[0] == 'P' && out.units[1] == 'X');
    assert(output_string(&out,&ram,CON_OUT,UINT64_MAX-1) == 0 && out.used == 2);
    high[2] = 'Z';
    assert(output_string(&out,&ram,CON_OUT,UINT64_MAX-1) == error && out.used == 2);
    assert(out.units[0] == 'P' && out.units[1] == 'X');
    return 0;
}
