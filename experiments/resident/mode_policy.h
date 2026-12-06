/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_MODE_POLICY_H
#define SKR_RESIDENT_LAB_MODE_POLICY_H
#include <stdint.h>
/* Experimental #346 internal policy, NOT a wire ABI or hardware probe.
 * The caller must establish these facts from trusted, current evidence.
 * Native bypass never depends on Skrillex. A refused resident request does
 * not silently switch guest architecture or authorize a launch. */
enum skr_lab_mode { SKR_LAB_NATIVE=0, SKR_LAB_ENHANCED=1, SKR_LAB_CROSS_ISA=2 };
enum skr_lab_decision { SKR_LAB_REFUSE=0, SKR_LAB_BYPASS=1, SKR_LAB_CANDIDATE=2 };
enum skr_lab_evidence {
    SKR_LAB_HANDOFF=1u<<0, SKR_LAB_ISOLATION=1u<<1, SKR_LAB_RECOVERY=1u<<2,
    SKR_LAB_BUDGET=1u<<3, SKR_LAB_NATIVE_ABI=1u<<4, SKR_LAB_EL2=1u<<5,
    SKR_LAB_TRANSLATOR=1u<<6, SKR_LAB_GUEST_ABI=1u<<7
};
static inline enum skr_lab_decision skr_lab_mode_policy(uint32_t requested,
    uint32_t approved_profile_mode, uint32_t evidence)
{
    if (requested==SKR_LAB_NATIVE) return SKR_LAB_BYPASS;
    if (requested!=SKR_LAB_ENHANCED && requested!=SKR_LAB_CROSS_ISA) return SKR_LAB_REFUSE;
    if (requested!=approved_profile_mode || (evidence & ~UINT32_C(255))) return SKR_LAB_REFUSE;
    uint32_t required=SKR_LAB_HANDOFF|SKR_LAB_ISOLATION|SKR_LAB_RECOVERY|SKR_LAB_BUDGET;
    required |= requested==SKR_LAB_ENHANCED ? SKR_LAB_NATIVE_ABI :
        SKR_LAB_EL2|SKR_LAB_TRANSLATOR|SKR_LAB_GUEST_ABI;
    return (evidence & required)==required ? SKR_LAB_CANDIDATE : SKR_LAB_REFUSE;
}
#endif
