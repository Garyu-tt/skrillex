# Opt-in fixed native cache

The default Native V4 image and its pinned hash are unchanged. Build the
separate candidate with:

    sh tools/exoboot/build_linux_direct_runtime.sh build/linux-direct-runtime-native-fixed-cache cache-native-fixed

This variant uses 128 fixed slots of 64 KiB occupying the existing 8 MiB
executable arena. It requires the borrowed native backend and an exclusive
atomic lease. Metadata resides in static storage, not on the runner stack.
Ordinary calls start with empty metadata. The Linux direct runner opens an
explicit session, retains its exclusive lease across budget-limited calls,
and clears the cache on session close. A second owner or concurrent call
is refused; lifecycle operations must be serialized by the session owner.
No heap ownership or persistent on-disk translation state is added.
Entries match the current fetched executable bytes, guest PC, system
decode mode and compatible instruction budget. Fresh MMU permission and
A/D checks remain mandatory. A slot becomes reusable only after a successful
full D/I-cache synchronization and invocation. On unchanged hits on the
same PE, the private backend validates the entire code span and issues ISB
without repeating D/I maintenance. A different PE forces full maintenance.
The freestanding caller must not migrate during a native invocation or
modify the arena outside the exclusive lease. The hosted test adapter
models one PE; the different-PE branch is exercised with a synthetic ID.
Concurrent native runs fail before touching the arena; reference runs
remain available. The ordinary-call lease is released on runner exit, including rejections
after acquisition. A session releases its lifetime lease at explicit end. This is not a recovery mechanism for fatal
host exceptions or forced termination.

Run the hosted AArch64 regressions with:

    sh tests/check_x64_native_fixed_cache.sh

Optionally append the exact pinned kernel and initramfs paths for a full
ELF4 replay with stack and allocation auditing. The report must match the
original Native V4 report byte for byte. This is not a full Linux boot.
The fixed-cache image is not approved by Exoboot's existing asset pin;
do not deploy it as the current Native V4 image. Physical Tegra cache
coherency and SMPEN behavior still require separate hardware qualification.

## R28: diagnostic per-call instrumentation

Build the hosted regression with `SKR_FIXED_PROFILE_FLAGS=-DSKR_X64_NATIVE_PROFILE=1 sh tests/check_x64_native_fixed_cache.sh`. The macro is an opt-in diagnostic C ABI and must be identical in all translation units. Per-call results expose native-path hit/miss attempts, successful emitter outputs and bytes, replaced occupied slots, actual full cache-maintenance calls and same-PE ISB calls, plus the published slot count and resident code bytes under the exclusive lease. A rejected lease or a reference call has available=0. Gauges are not cumulative. Slot capacity remains 128 x 64 KiB. This hosted per-call interface does not provide hardware timing or firmware transport. Existing production runtime variants and report ABI are unchanged; the instrumented hosted results are not a Tegra qualification.

## Separate timed candidate

The ELF4 workflow also builds `cache-native-timed` as an independent
AArch64 bare-metal diagnostic image. It measures lift, emit, cache
synchronization, and translated execution separately. The ARM counter
ticks include instrumentation overhead; they are not wall time or CPU
utilization. Reversed timestamps or saturating counters invalidate the
timing totals.

CI uploads this image as `native-timed-unqualified`. A successful build
and matching hashes do not qualify it on Switch, authorize firmware
deployment, or demonstrate a GRUB or Linux boot. The ordinary Native V4
and Fixed128 builds retain their separate artifacts.
