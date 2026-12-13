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

Experimental two-way mode is selected only with
`SKR_X64_FIXED_CACHE_2WAY=1`. It divides the same 128 slots into 64 sets
with two ways, checks both full identities before replacement, prefers an
empty way, and otherwise replaces the least recently used way. Only a
successful publication or invocation updates the 64-byte replacement
state. Empty metadata at session start makes old replacement bits
irrelevant. Reference calls and system opcodes do not inspect the ways.
The default direct-map binary remains subject to its existing hash pin.

Build the experimental candidate into a separate directory:

    CPPFLAGS=-DSKR_X64_FIXED_CACHE_2WAY=1 sh tools/exoboot/build_linux_direct_runtime.sh build/linux-direct-runtime-native-fixed-2way cache-native-fixed

Run two-way hosted regressions (optionally with pinned replay arguments):

    FIXED_CACHE_ASSOC=1 sh tests/check_x64_native_fixed_cache.sh

The conflict test compares the exact same three-PC trace in both modes.
The two-way binary is not an Exoboot-approved asset and has no measured
EL3 performance or hardware qualification yet.

Run the hosted AArch64 regressions with:

    sh tests/check_x64_native_fixed_cache.sh

Optionally append the exact pinned kernel and initramfs paths for a full
ELF4 replay with stack and allocation auditing. The report must match the
original Native V4 report byte for byte. This is not a full Linux boot.
The fixed-cache image is not approved by Exoboot's existing asset pin;
do not deploy it as the current Native V4 image. Physical Tegra cache
coherency and SMPEN behavior still require separate hardware qualification.
