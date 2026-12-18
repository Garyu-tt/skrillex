# SPDX-License-Identifier: GPL-3.0-or-later
CLOCK_TSC_TEST = tests/x64_tsc_clock_regression.c $(X64_TEST)

$(BUILD_DIR)/x64-tsc-clock: $(CLOCK_TSC_TEST) tests/x64_system_cpuid_regression.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(CLOCK_TSC_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-tsc-clock: $(CLOCK_TSC_TEST) tests/x64_system_cpuid_regression.c $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(CLOCK_TSC_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/replay-host-clock: tests/replay_host_clock.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-replay-host-clock-test: tools/linux/replay.c tests/replay_host_clock_fixture.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static \
		-Dclock_gettime=replay_host_clock_test_gettime -Dnanosleep=replay_host_clock_test_nanosleep \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/replay-service: tests/replay_service.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"
