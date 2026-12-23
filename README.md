# RealTime World — GTA San Andreas Android AML mod

ARM64 AML plugin source for GTA:SA Android 2.10.

## Features
- Synchronizes the GTA clock to Android's local device time on every clock-update hook, correcting scripted time overrides such as Wanted/Busted respawns on the next game clock update.
- Adds a `RealTime World` settings tab through SA Utils, accessible from the game's Settings screen from both the main menu and pause menu.
- Provides persistent `Enable`, `Sync Time`, and `Sync Weather` ON/OFF toggles (all default to ON).
- Fetches current weather from Open-Meteo and maps it to GTA:SA weather.
- Refines weather mapping using current precipitation, cloud cover, and wind speed; it updates GTA weather when the mapped in-game condition changes even if the broad WMO weather code stays the same.
- Checks for weather changes every 15 minutes on a background worker; only changed weather is applied on the game thread, keeping network I/O out of the frame hook.
- Stores the last successfully fetched weather code in AML persistent storage for offline fallback.
- Does not require GTA:SA location permission: Device mode estimates location from the public IP address; Location Preset mode reads coordinates from the INI.

## Sync modes and location presets
The settings tab provides:
- Sync Mode: Device or Location Preset.
- Active Location Preset: one of 10 slots.
- Plugin Enabled, Sync Time, and Sync Weather.
- Preset names, coordinates, SyncMode, and ActivePreset are read from and persisted to the plugin INI.

Device mode uses Android local time and estimates the weather location from the public IP address using ipapi.co. This is a permission-free approximation; mobile carrier routing, VPNs, and proxies can report a different city or region than the phone's actual position. It is not GPS.

Location Preset mode uses the selected preset's coordinates for weather and Open-Meteo's returned UTC offset for local clock time. Configure the plugin INI like this (the remaining preset sections follow the same pattern):
```ini
[Settings]
SyncMode = DEVICE
ActivePreset = 1

[Preset1]
Name = Jakarta
Latitude = -6.20880
Longitude = 106.84560

[Preset2]
Name = Tokyo
Latitude = 35.67620
Longitude = 139.65030

[Preset3]
Name = Preset 3
Latitude = 0
Longitude = 0
```
Set `SyncMode` to `DEVICE` or `LOCATION_PRESET`. Each `Preset1` through `Preset10` section supports a custom `Name`, `Latitude`, and `Longitude`. Preset names appear in the SA Utils selector. Coordinates must be valid and not both zero before selecting a preset. The first two defaults are Jakarta and Tokyo.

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


Build revision: adds Device (public-IP approximate geolocation) and Location Preset sync modes, a 10-slot active preset selector, and preset timezone offset from Open-Meteo. Requires runtime validation on device.


## Additional reliability features
- INI validation repairs an unknown SyncMode to DEVICE and an invalid ActivePreset to slot 1. Empty or invalid preset coordinates are reported in the AML log and are not used for location-based synchronization.
- Startup diagnostics report the active mode, preset, enabled synchronization systems, and active preset coordinate validity.
- Weather cache entries now include the last successful application timestamp. Cache loading validates the weather-code range and reports cache age; entries older than seven days remain fallback-only and are clearly reported in logs.


## Weather intensity mapping
The current Open-Meteo response includes WMO weather code, precipitation, cloud cover, and 10 m wind speed. These measurements refine the plugin's existing verified GTA weather IDs: clear (5), cloudy (8), rain (13), thunderstorm (18), and fog (19). The mapping is intentionally conservative and approximate; snow is represented by the cloudy fallback because a reliable snow-specific GTA weather mapping has not been validated for this target binary. The plugin compares the mapped GTA weather state, not only the WMO code, so meaningful intensity changes can trigger an update.
