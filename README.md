# RealTime World — GTA San Andreas Android AML mod

ARM64 AML plugin source for GTA:SA Android 2.10.

## Features
- Synchronizes the GTA clock to Android's local device time on every clock-update hook, correcting scripted time overrides such as Wanted/Busted respawns on the next game clock update.
- Adds a `RealTime World` settings tab through SA Utils, accessible from the game's Settings screen from both the main menu and pause menu.
- Provides persistent `Enable`, `Sync Time`, and `Sync Weather` ON/OFF toggles (all default to ON).
- Fetches current weather from Open-Meteo and maps it to GTA:SA weather.
- Checks for weather changes every 15 minutes on a background worker; only changed weather is applied on the game thread, keeping network I/O out of the frame hook.
- Stores the last successfully fetched weather code in AML persistent storage for offline fallback.
- Does not require GTA:SA location permission: weather coordinates are read from the mod INI.

## Weather coordinates
The `Settings` section accepts:
```ini
[Settings]
Enabled = true
SyncClock = true
SyncWeather = true
Latitude = -6.2383
Longitude = 106.9756
```
The default coordinates are an approximate Bekasi city-center location. Change them to the desired location. The plugin no longer attempts to read GPS or request Android location permission.

## Compatibility and limitations
- ARM64 only (`arm64-v8a`), targeting the supplied GTA:SA Android 2.10 ARM64 binary.
- Requires SA Utils 1.4.0 or newer for the in-game settings tab.
- Game function RVAs are specific to that exact `libGTASA.so`; other game builds may not be compatible.
- Weather is checked online at startup and every 15 minutes while enabled. If the reported weather code changes, it is queued and applied on the game thread. The last successful code is cached and used offline; offline mode cannot detect new real-world changes.
- Weather code mapping to GTA:SA weather IDs is approximate.
- The clock correction change compiles for ARM64 but still requires on-device testing of Wanted/Busted respawns. No claim of runtime verification is made.

## Build
Build with Android NDK r27c and the AML SDK headers using the included GitHub Actions workflow.


Build revision: online weather is prioritized; cached weather is fallback only.

Build revision: add persistent SA Utils in-game toggles for Enable, Sync Time, and Sync Weather.
