/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mode_policy.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    unsigned count=0;
    for (uint32_t mode=0;mode<4;mode++) for (uint32_t profile=0;profile<4;profile++)
        for (uint32_t evidence=0;evidence<512;evidence++) {
            enum skr_lab_decision expected=SKR_LAB_REFUSE;
            if (mode==0) expected=SKR_LAB_BYPASS;
            else if (mode==profile && evidence<256) {
                if (mode==1 && (evidence&31)==31) expected=SKR_LAB_CANDIDATE;
                if (mode==2 && (evidence&239)==239) expected=SKR_LAB_CANDIDATE;
            }
            assert(skr_lab_mode_policy(mode,profile,evidence)==expected);count++;
        }
    assert(skr_lab_mode_policy(UINT32_MAX,UINT32_MAX,UINT32_MAX)==SKR_LAB_REFUSE);count++;
    assert(skr_lab_mode_policy(0,UINT32_MAX,UINT32_MAX)==SKR_LAB_BYPASS);count++;
    assert(skr_lab_mode_policy(2,2,UINT32_MAX)==SKR_LAB_REFUSE);count++;
    printf("%u mode-policy cases PASS\n",count);
    return 0;
}
