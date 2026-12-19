/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-cx8-proshka-20261218-v1/fixed-cx8: tests/x64_cmpxchg8b_regression.c $(SYSTEM_MATRIX) $(LD16_FIXED)
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -static -pthread -Wl,--gc-sections -UNDEBUG $< tests/x64_native_fixed_cache_arena.c $(X64_NATIVE_BORROWED_TEST) source/native_code.c -o "$@"
