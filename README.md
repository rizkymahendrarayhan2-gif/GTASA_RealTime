# RealTime World — GTA San Andreas Android AML mod

Experimental AndroidModLoader source project for GTA:SA Android.

## Current source package
The repository contains:
- `main.cpp` — initial AML plugin source
- `Android.mk` — NDK shared-library build script
- `Application.mk` — ARM32 and ARM64 ABI targets
- `include/mod/HEADERS_REQUIRED.txt` — required AML SDK header note
- `.gitignore` — ignores generated build output

## Important status
This is experimental source, not a tested release binary. No .so is included.

- ARM64 function RVAs were identified from the supplied libGTASA64.so symbol table and must match the exact game build.
- ARM32 game-memory calls are intentionally disabled because the supplied 32-bit library is stripped and matching function addresses have not been verified.
- The current source performs one synchronization pass on mod load; it does not yet implement periodic updates.
- Location permission must already be granted to the GTA:SA host app.
- Weather mapping from Open-Meteo codes to GTA:SA weather IDs is approximate.

## Build
Install Android NDK and AML mod headers, then build with ndk-build using the included Android.mk and Application.mk.
