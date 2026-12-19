/workspace/scratch/36b210e80f6e/skrillex-cx8/build/cx8-controls/baseline-final-01/baseline: /workspace/scratch/36b210e80f6e/skrillex-cx8/tests/x64_cmpxchg8b_regression.c $(SYSTEM_MATRIX)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) -o "$@"
