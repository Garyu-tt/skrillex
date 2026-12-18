/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-cx8-proshka-20261218-v1/stock-default: /mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-cx8-proshka-20261218-v1/stock/x64_stock_isa_gate_regression.c $(SYSTEM_MATRIX)
	$(CROSS_CC) $(CPPFLAGS) -Itests $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) -o "$@"
/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-cx8-proshka-20261218-v1/stock-diagnostic: /mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-cx8-proshka-20261218-v1/stock/x64_stock_isa_gate_regression.c $(SYSTEM_MATRIX)
	$(CROSS_CC) $(CPPFLAGS) -Itests $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -static -UNDEBUG $< $(X64_TEST) -o "$@"
