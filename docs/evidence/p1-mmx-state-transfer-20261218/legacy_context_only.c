#define main full_paged_suite_not_run
#include "x64_paged_regression.c"
#undef main
int main(void) { verify_x87_legacy_context(SKR_X64_RUN_REFERENCE); if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)verify_x87_legacy_context(SKR_X64_RUN_NATIVE); return 0; }
