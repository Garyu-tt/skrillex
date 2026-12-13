/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the production paging regression fixtures without changing the
 * owning-cache suite's entry point or expectations. */
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main

int main(void)
{
    verify_budget_after_cached_block(SKR_X64_RUN_NATIVE);
    verify_cross_page_instruction(SKR_X64_RUN_NATIVE);
    verify_ram_store_preserves_cache(SKR_X64_RUN_NATIVE);
    verify_code_write_alias_refetch(SKR_X64_RUN_NATIVE);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_REPLACE_FRAME);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_RESET_ACCESSED);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_DISABLE_EXECUTE);
    verify_executable_leaf_alias(SKR_X64_RUN_NATIVE);
    puts("Fixed native cache: eight paging regression groups PASS");
    return 0;
}
