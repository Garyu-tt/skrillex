Initial development attempts, preserved before the reviewed source freeze.

The first build found compiler diagnostics in the new test harness; the second build and first native run passed 31,873 checks. The final source adds 640 reserved-MXCSR negative controls for 32,513 checks. The 20,480-case native corpus is unchanged.

The first host metadata command `lscpu` failed because this sandbox does not expose `/sys/devices/system/cpu/possible`; its stderr is retained. The first object-comparison run selected moving `HEAD` after the source commit. That comparison was superseded by `host/parity-commands.json`, which reconstructs the explicit pre-change commit `7d9a40acf1982c1d6649082636af077f31c84d47`. Only the pinned comparison supports the object-identity claim.
