build/cx8-controls/stock-gate/stock-isa: build/cx8-controls/stock-gate/x64_stock_isa_gate_regression.c $(SYSTEM_MATRIX)
	$(CC) $(CPPFLAGS) -Itests $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"
