# RealTime World — GTA San Andreas Android AML mod

ARM64 AML plugin source for GTA:SA Android 2.10.

## Features
- Synchronizes the GTA clock as soon as the verified startup path can safely call the game clock setter, then reasserts it on every ClockUpdate hook. Device mode uses Android local time. In Location Preset mode, a matching cached/API timezone takes priority; until it is ready (including first launch or an empty preset), Android local time is used as a temporary fallback so the clock is not left unsynchronized. Once the preset timezone becomes available, the game-thread clock updates switch to it automatically. Scripted time overrides are corrected on the next game clock update.
- Registers a `RealTime World` settings tab through SA Utils. The exact menu entry point depends on the installed SA Utils build and is not hardcoded by this plugin.
- Provides persistent `Enable`, `Sync Time`, and `Sync Weather` ON/OFF toggles (all default to ON).
- Fetches current weather from Open-Meteo and maps it to GTA:SA weather.
- Refines weather mapping using current precipitation and cloud cover; wind speed is retained as telemetry but is deliberately not used alone to infer rain or thunderstorms. GTA weather updates only when the mapped in-game condition changes, even if the broad WMO code stays the same.
- Checks for weather changes on a configurable 5, 15, 30, or 60-minute interval using a background worker; only changed weather is applied on the game thread, keeping network I/O out of the frame hook.
- Uses GTA's native `FORCE_WEATHER` opcode (01B5) on the game thread when the mapped target changes. This lets `CWeather::Update` perform its built-in interpolation; the plugin does not call `FORCE_WEATHER_NOW` (01B6), inject intermediate IDs, or add graphics/rendering hooks.
- Stores the last successfully fetched weather code in AML persistent storage for offline fallback.
- Caches validated current-weather telemetry and location-tagged weather results for offline startup fallback.
- Does not require GTA:SA location permission: Device mode estimates location from the public IP address; Location Preset mode reads coordinates from the INI.

## Sync modes and location presets
The settings tab provides:
- Sync Mode: Device or Location Preset.
- Active Location Preset: one of 10 slots.
- Plugin Enabled, Sync Time, and Sync Weather.
- Preset names, coordinates, SyncMode, and ActivePreset are read from and persisted to the plugin INI.

Device mode uses Android local time and estimates the weather location from the public IP address using ipapi.co. This is a permission-free approximation; mobile carrier routing, VPNs, and proxies can report a different city or region than the phone's actual position. It is not GPS.

Location Preset mode uses the selected preset's coordinates for weather and Open-Meteo's returned UTC offset for local clock time. If the selected preset is empty or its timezone is not available yet, clock sync temporarily falls back to Android local time; this does not change the selected mode or preset. Once a valid preset offset is restored or fetched, subsequent game-thread clock updates use that offset. Weather still requires valid preset coordinates. Configure the plugin INI like this (the remaining preset sections follow the same pattern):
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
Set `SyncMode` to `DEVICE` or `LOCATION_PRESET`. Each `Preset1` through `Preset10` section supports a custom `Name`, `Latitude`, and `Longitude`. Preset names appear in the SA Utils selector. Coordinates must be valid and not both zero before selecting a preset. The first two default presets are example locations named `Jakarta` and `Tokyo`; the remaining presets are named `Preset 3` through `Preset 10`. These are editable examples, not automatic location detection.

## Compatibility and limitations
- ARM64 only (`arm64-v8a`), targeting the GTA:SA Android 2.10 ARM64 build used to define the RVAs.
- Compatibility is not guaranteed for other game revisions, modified `libGTASA.so` binaries, or arbitrary combinations of AML plugins. The fixed game-function RVAs are build-specific; runtime testing on the exact installed APK is required.
- Requires AML 1.2.3 or newer (the plugin uses `GetInternalPath`, introduced in AML 1.2.3).
- Requires SA Utils 1.5.1.0 or newer for the in-game settings tab.
- Game function RVAs are specific to that exact `libGTASA.so`; other game builds may not be compatible.
- Weather is checked online at startup and at the selected 5/15/30/60-minute interval while enabled. Failed requests use bounded retry delays (1, 2, 4, then 5 minutes maximum) before returning to the selected refresh interval. If the reported weather changes, it is queued and applied on the game thread. The last successful values are cached and used offline; offline mode cannot detect new real-world changes.
- Weather target changes use GTA's own weather interpolation. The timing and visual result remain controlled by the game's weather clock and timecycle; weather application is disabled if the required ClockUpdate hook could not be installed. The plugin does not alter SkyGfx shaders, post-processing, fog rendering, bloom, or other graphics pipelines.
- Forecast, sunrise/sunset, astronomy, HUD, and graphics features are not part of the current plugin scope.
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
- Weather cache loading validates the weather-code range and reports cache age. Current-weather cache is accepted for startup fallback only when no older than 24 hours. A coordinate-matched preset timezone cache up to seven days old is treated as validated; older matching offsets are used provisionally for immediate startup clock sync and refreshed online in the background to correct DST or timezone-rule changes. Future timestamps, invalid offsets, or coordinate mismatches are rejected.


## Weather intensity mapping
The current Open-Meteo response includes WMO weather code, precipitation, cloud cover, and 10 m wind speed. The mapping now uses semantic GTA SA weather IDs: sunny (1), cloudy (4), rainy (8), and foggy (9). GTA SA has no native snow weather preset, so snow is represented by cloudy. Thunderstorm WMO codes map to the native rainy state, whose game weather logic can produce lightning; there is no separate generic thunderstorm preset. These are regional timecycle presets, so the visual palette is approximate outside their original regions. The plugin compares the mapped GTA weather target, not only the WMO code, so equivalent conditions do not trigger duplicate commands.


## Network efficiency and offline behavior
- Normal weather refresh uses one compact Open-Meteo current-condition response containing only WMO weather code, precipitation, cloud cover, wind speed, and the preset timezone offset. Daily forecast and unused meteorological fields are not requested.
- When Location Preset mode has Sync Weather disabled but Sync Time enabled, a small timezone-only Open-Meteo request is used. No second timezone provider is queried.
- Device-mode public-IP coordinates are cached for 24 hours. A matching cache up to seven days old may be used provisionally if geolocation providers fail. This remains an approximate carrier/VPN-aware public-IP location, not GPS.
- Weather cache is location-tagged and accepted for offline startup fallback only when no older than 24 hours. Preset cache is coordinate-matched; Device cache must match its saved public-IP coordinate. Recent pre-v0.19.2 Device cache entries without coordinate tags are accepted provisionally for one migration window, with an explicit log warning.
- Failed requests use a bounded retry schedule of 1, 2, 4, then 5 minutes maximum, with small jitter. A successful request resets the backoff. No separate connectivity probe is sent.
- The pinned AML interface exposes whether file downloads are enabled and the configured download timeout, but no network-connectivity callback. Therefore an internet return is picked up by the next scheduled retry; an immediate refresh at the exact instant connectivity returns cannot be guaranteed without adding a separate Android connectivity integration.
- Offline or failed API requests do not issue a replacement weather command. The current GTA weather is left alone; a recent valid cache may be queued on startup.



## Reliability audit updates
- Invalid or non-numeric `wttr.in` fallback weather codes are rejected instead of being interpreted as clear weather.
- Logger initialization checks that the AML logger interface is available before setting its tag.
- Standard algorithm utilities are included explicitly rather than relying on transitive SDK includes.
- Location Preset mode restores each preset's last successful UTC offset from AML persistent storage while offline. Offsets are stored separately per preset and accepted as authoritative for up to seven days; older coordinate-matched entries are used provisionally for startup and refreshed online to account for possible timezone/DST rule changes.
- Weather requests capture the selected mode and preset before network access. Responses are discarded if the user changes location mode or preset while a request is in flight, preventing weather or timezone data from one location being applied to another.
- Disabling the plugin or weather synchronization clears queued weather updates so an old result cannot be applied after synchronization is disabled.


## Per-preset weather cache and file diagnostics
- Location Preset mode stores the last successful WMO weather code and its precipitation, cloud-cover, wind and timestamp values separately for each of the 10 presets. Switching presets therefore cannot reuse another preset's weather cache.
- Device mode continues to use its existing shared cache. A preset with no saved weather data waits for a successful fetch instead of borrowing data from a different location.
- File diagnostics are controlled by `[Settings] LogEnabled` (default `1`). When enabled, `realtimeworld.log` is automatically created when the plugin finishes loading. The plugin checks the unprotected layout under `GetInternalPath()/Android_unprotected/data/com.rockstargames.gtasa/files`, then the standard `GetAndroidDataPath()` location, and finally private app storage. A candidate is accepted only after its directory is created/verified and the log file is successfully opened for append. The selected, verified full file path is written automatically to `[Settings] LogPath`. When `LogEnabled = 0`, the plugin still discovers and records a writable destination using a temporary probe file, but it does not create or write `realtimeworld.log`; `LogPath` remains the discovered destination (or `unavailable` if none can be verified). The active log rotates after 1 MiB to `realtimeworld.log.old`. AML's own logger remains available independently.
- Weather mapping keeps drizzle, heavier rain, snow fallback, and thunderstorm handling conservative. Unknown WMO values are rejected rather than treated as clear weather.


## Version 0.5 reliability audit
- In-flight synchronization results are discarded if Enable, Sync Time, or Sync Weather settings change while a provider request is running. This prevents an older request from re-queuing weather after synchronization was disabled and re-enabled.
- Log wording distinguishes the current-condition weather cache from the separate daily forecast weather code; these WMO values can legitimately differ because they describe different time ranges.
- Build success verifies the ARM64 binary and AML exports only. Runtime stability, game-function RVA behavior, and interactions with other mods still require testing on the exact GTA:SA 2.10 ARM64 installation.



## Version 0.6 visual mapping and network compatibility audit
- Weather mapping distinguishes WMO 1 (mainly clear), WMO 2 (partly cloudy), and WMO 3 (overcast) using current cloud-cover telemetry instead of mapping all three to GTA cloudy.
- Missing cloud-cover telemetry uses a conservative neutral default so an absent field is not silently interpreted as zero cloud.
- JSON numeric readers now reject malformed numeric prefixes and non-finite values instead of accepting partial values from invalid provider payloads.
- The plugin checks AML's file-download setting before starting a network sync and logs the effective AML download timeout. The timeout is supplied by ModLoaderCore.ini and applies to AML DownloadFileToData requests; the plugin does not override it.
- This update replaces the earlier incorrect weather-ID mapping with semantic GTA SA IDs and uses the game's `FORCE_WEATHER` script opcode for native interpolation. It does not add shader hooks, custom rendering, or a new fixed game-function RVA.
- The scheduler still starts from OnAllModsLoaded; the source does not claim a guaranteed exact main-menu callback. The worker remains detached because AML's unload callback is documented as not guaranteed; safe runtime unload and arbitrary third-party hook coexistence cannot be guaranteed.
- Build and ELF checks do not replace on-device testing on the exact GTA:SA Android 2.10 ARM64 APK.

## Version 0.8 compatibility and weather stability audit

## Version 0.9 native weather transition audit
- Corrects the previous mapping: IDs 5, 8, 13, 18, and 19 were not generic clear/cloudy/rain/thunder/fog values. They are specific regional timecycle presets (including sunny SF, rainy SF, extra-sunny countryside, sunny desert, and desert sandstorm).
- Uses GTA opcode 01B5 (`FORCE_WEATHER`) so `CWeather::Update` performs its normal weather transition. The immediate opcode 01B6 is no longer called by RealTime World.
- Uses semantic IDs 1 (sunny LA), 4 (cloudy LA), 8 (rainy SF), and 9 (foggy SF). Snow falls back to cloudy because GTA SA has no native snow preset.
- Weather palettes are regional; the mapped visual palette is therefore approximate outside its original region. The plugin does not continuously reassert weather, which reduces fighting with other weather controllers but means another mod can subsequently override the target.
- Removes the 25-second staged weather sequence. A validated weather result now produces at most one native gradual-weather command on the existing game-thread hook; duplicate mapped targets are skipped.
- No intermediate weather IDs are injected. The game owns interpolation between its current and target weather. Device weather cache persistence is performed by the background worker, not the per-frame game hook.
- Does not install graphics hooks, replace shaders, modify timecycle files, or change SkyGfx rendering. The plugin remains limited to clock synchronization, weather mapping/application, network retrieval, and cached telemetry.
- Resets the plugin's remembered weather state when weather sync is disabled or the active sync mode/preset changes, so a later re-enable or location switch can apply its first valid result.
- This design reduces overlap with graphics mods, but cannot guarantee compatibility with another plugin that also forces GTA weather or hooks the same game functions. Conflicting weather controllers should not be enabled simultaneously.
- Version 0.9 routes weather changes through GTA opcode 01B5 (`FORCE_WEATHER`), not 01B6 (`FORCE_WEATHER_NOW`). The engine's own weather update/interpolation logic handles the transition. This must still be verified in-game on the exact GTA:SA Android 2.10 ARM64 installation.


## Version 0.10 weather stability and compatibility audit
- Adds cloud-cover hysteresis for clear/partly-cloudy/overcast transitions. Different enter/leave thresholds reduce rapid clear/cloudy target oscillation when live cloud-cover values fluctuate near a boundary.
- Maps very light drizzle to the cloudy native profile and stronger drizzle to the rainy native profile using current precipitation. GTA SA has no separate light-drizzle visual preset, so this remains an approximation rather than a custom rain-intensity renderer.
- Renames the internal weather readiness state to reflect that the plugin uses the verified SA Utils script-command interface, not a direct ForceWeatherNow function.
- Rejects malformed JSON whitespace consistently in the scoped current-object numeric reader.
- Guards worker-thread creation failures so resource exhaustion is logged and does not leave the worker marked as started.
- Persists device-mode precipitation, cloud-cover, and wind telemetry with the cached WMO code so offline startup uses the same weather refinement inputs as the last successful online fetch; older cache entries fall back to conservative defaults.
- Keeps the rendering boundary unchanged: no SkyGfx hooks, shader writes, timecycle-file edits, or post-processing modifications are introduced. The same native weather command path is used whether SkyGfx is present or absent.
- The worker remains process-lifetime/detached because the current AML integration does not provide a verified safe unload lifecycle in this source. Runtime unload is not supported or claimed.
- Hook coexistence with arbitrary plugins cannot be guaranteed: another plugin may hook ClockUpdate, change the game clock, or issue competing weather commands. This release avoids adding more game/rendering hooks but does not claim universal conflict prevention.
- Hysteresis state uses RealTime World's last requested native weather target; it cannot detect an independent weather override performed later by another plugin.
- Build/ELF/export checks do not replace runtime testing on the exact installed GTA:SA Android 2.10 ARM64 APK, with and without the user's graphics-mod stack.


## Version 0.11 weather handoff reliability
- Weather is mapped to its final native GTA weather target once, using the telemetry from the same validated provider response or location-matched cache. The game-thread hook now consumes that target directly instead of re-mapping a WMO code against mutable shared telemetry.
- Startup/cache and live-fetch diagnostics identify the source mode, active preset, coordinates, WMO code, and mapped GTA target. This makes it possible to distinguish preset weather from Device-mode weather in logs.
- The native weather command log now states that the command was submitted; it does not claim the game confirmed the visible weather change because SA Utils' ScriptCommand return is documented only as a possibly returned script value, not an execution-success status.
- No rendering hooks, shader edits, timecycle file edits, or SkyGfx-specific dependencies were added. Weather and clock synchronization remain separate from graphics rendering.
- Build verification does not establish runtime behavior on a particular device or compatibility with every third-party weather/timecycle plugin.

## Version 0.12 current-weather accuracy and mapping audit
- Keeps current-condition WMO as the only input that selects the in-game weather. Daily forecast WMO and precipitation probability remain informational diagnostics and never trigger or predict an in-game change.
- Expands native mapping coverage for freezing rain, freezing drizzle, thunderstorms, hail variants, snow, fog, rain showers, and all supported ordinary rain intensities. Unsupported WMO values remain rejected rather than being treated as clear.
- Adds precipitation-aware hysteresis to drizzle mapping so borderline telemetry does not rapidly switch between cloudy and rainy. Clear/cloudy hysteresis remains in place.
- Validates current precipitation, cloud-cover, and wind telemetry before storing it. Impossible values reject the response; missing optional telemetry is logged and receives conservative defaults.
- Logs the validated current WMO and telemetry separately from the daily forecast. Wind is retained as diagnostic context only: GTA:SA has no distinct native wind-driven weather preset, so no fake wind visuals are generated.
- Retains the last known-good cache with a 24-hour maximum age, bounded retry/backoff, and generation checks for mode/preset changes. A failed or invalid live response does not overwrite the valid cache.
- Native GTA weather remains broad-profile mapping through opcode 01B5 (FORCE_WEATHER); GTA's own interpolation remains responsible for transitions. No render hooks, shader edits, timecycle file changes, or SkyGfx integration were added.
- Build verification does not establish in-game runtime behavior; test on the exact GTA:SA Android 2.10 ARM64 installation is still required.


## Version 0.16 — stability, validation, and compatibility audit
- Extracts WMO-to-native-weather mapping into a standalone, deterministic header with host-side unit tests. CI checks every supported weather family, drizzle entry/release thresholds, cloud hysteresis, unsupported WMO rejection, and invalid telemetry before building the Android library.
- Rejects unsupported current WMO values before they can be cached or used to choose an in-game weather target. Unknown codes never silently become clear weather.
- Validates cached preset precipitation, cloud cover, and wind values instead of silently clamping corrupted cache values. Cache timestamps that are missing, in the future, or older than 24 hours are rejected.
- Uses a local cache snapshot when mapping startup fallback weather. Cache restoration no longer writes into shared live telemetry atomics while the network worker may be updating them, preventing mixed telemetry from influencing a weather decision.
- Runs auxiliary forecast/astronomy cache updates only after the current WMO and current telemetry have passed validation.
- Keeps the game integration limited to the existing verified GTA SA 2.10 ARM64 clock hook and native 01B5 weather command on the game thread. No render hooks, shader edits, timecycle modifications, or graphics-mod-specific integration are introduced.
- The AML SDK documents its unload callback as not guaranteed. Therefore the network worker remains process-lifetime/detached; this release does not claim safe hot-unload. Users should restart the game to unload/update the plugin.
- Build compatibility checks are still limited to the exact supported GTA SA Android 2.10 ARM64 binary and pinned AML/SA Utils interfaces. No universal compatibility guarantee is possible for plugins that independently hook ClockUpdate or force native weather.

- v0.16 removes the unused lunar-phase calculations and cache writes; the plugin remains focused on real-time clock and native weather synchronization.


## Version 0.17 clock-startup fix

- For Location Preset mode with clock synchronization enabled, the worker now resolves the active preset's timezone before starting the larger weather refresh. This allows the game-thread clock hook to apply the real local time as soon as a valid timezone response is available, without waiting for weather parsing or a weather-provider fallback.
- The small Open-Meteo timezone-only request is attempted first, followed by TimeAPI.io if needed. If both fail, weather refresh continues and the existing retry scheduler retries the missing timezone later.
- Removed a redundant serial TimeAPI retry from the weather-download failure branch. This avoids stacking another full network timeout after the timezone providers have already been attempted.
- No artificial startup delay was added. First sync still depends on the first successful timezone lookup (or a valid coordinate-matched cached offset); network/provider latency cannot be eliminated.
- ClockUpdate RVA, native 01B5 weather command, detached AML worker, ARM64 target, and library filename remain unchanged.

- Drizzle mapping is more responsive: WMO 51 uses a 0.05 mm entry / 0.02 mm release threshold, while WMO 53 and 55 map directly to Rainy because they explicitly represent moderate/dense drizzle. This avoids incorrectly downgrading moderate drizzle to Cloudy when Open-Meteo reports a small hourly precipitation amount.


## Version 0.18 — immediate preset clock startup
- Reuses a coordinate-matched saved timezone offset immediately, even when it is older than seven days, instead of making the game clock wait for a network lookup on every later launch.
- Offsets older than seven days are provisional only. A background lookup still runs and replaces the provisional value when a current provider response is available, covering DST and timezone-rule changes.
- An offset is never borrowed from a different preset or different coordinates. If a preset has never had a matching timezone cache, the first accurate sync still depends on the first successful timezone lookup; exact location time cannot be derived reliably from coordinates alone without timezone data.
- The TimeAPI fallback now rejects responses if the active preset or location generation changed while the request was in flight.
- No artificial startup delay, ClockUpdate RVA change, weather opcode change, render hook, or graphics-pipeline modification was introduced.


## v0.19 early clock fallback
- The startup clock sync now has a device-local-time fallback in Location Preset mode when the active preset has no matching timezone cache yet, including a first install or an empty preset.
- The fallback does not rewrite SyncMode, ActivePreset, or preset coordinates. A valid selected-preset offset automatically takes priority as soon as it becomes available.
- The existing verified ClockUpdate hook remains the recurring game-thread synchronization path. No speculative Main Menu/render hook or background-thread game-function call was added.
- Device mode continues to use Android local time directly. Location Preset weather still requires valid coordinates; an empty preset is not treated as a weather location.
- Main Menu timing still depends on when AML's OnAllModsLoaded callback and the game's verified clock path execute on the target installation. The build cannot prove the exact menu frame timing without device runtime testing.


## Version 0.19.1 — timezone API diagnostics and patch audit
- Adds explicit timezone lookup lifecycle logs for Open-Meteo and TimeAPI.io: request started, transport failure, invalid/missing offset, successful validated offset, cache write submission, and whether the result became active for the currently selected preset.
- Prevents the Open-Meteo timezone-only path from logging a successful acquisition when a response was received but could not be activated because the active preset or location generation changed.
- Keeps the existing first-run behavior: a preset with no valid timezone cache temporarily uses Android device-local time; once a validated preset offset is obtained, ClockUpdate switches to that preset offset. Empty presets do not block clock fallback and are not treated as valid weather locations.
- Keeps the fixed GTA SA 2.10 ARM64 ClockUpdate RVA, native weather opcode 01B5, worker-thread boundary, and library filename unchanged.
- This patch improves diagnostics and stale-response reporting; it does not add a new Main Menu hook or guarantee a specific menu-frame synchronization time. Build checks are not a substitute for device runtime testing.


## Version 0.19.2 — low-data network and handoff stability
- Removes forecast, sunrise/sunset, astronomy, and unused current-metric retrieval from the live weather path. Weather sync now requests only current WMO, precipitation, cloud cover, and wind speed; preset timezone is read from the same response.
- Uses one timezone-only Open-Meteo request only when preset clock sync is enabled without weather sync. The TimeAPI.io serial fallback and wttr.in weather fallback are removed to avoid extra provider requests and stacked timeouts; failed requests preserve the last known GTA weather.
- Caches Device-mode public-IP coordinates for 24 hours, allows a matching cache up to seven days old as an offline fallback, and tags Device weather cache with the coordinate identity so it cannot silently be reused for a different saved location.
- Batches related AML MLS cache reads/writes under one plugin mutex and packs weather target plus location generation into one atomic handoff, preventing a target/generation mismatch between the worker and game thread.
- Caps network retry backoff at five minutes. The pinned AML API has no network-connectivity callback, so reconnection is detected by the next scheduled retry rather than a guaranteed instant event-triggered refresh. No extra ping/probe request is sent.
- Adds a complete file-log session header with date, weekday, and 24-hour local time. The existing ClockUpdate RVA, native weather opcode 01B5, Device default, preset defaults, and graphics boundary remain unchanged.
- CI still verifies the ARM64 ELF and AML exports; this does not replace runtime testing on the target phone/game build.
\n\n## Version 0.19.5 — settings callback validation\n- Validates SA Utils callback values for Plugin Enabled, Sync Time, Sync Weather, Sync Mode, and Active Location Preset before mutating runtime state. Unexpected values are rejected and logged instead of being allowed to create invalid modes or preset indices.\n- Keeps the existing game-thread boundary, fixed GTA SA 2.10 ARM64 RVAs, native weather opcode 01B5, detached worker, cache formats, and graphics boundary unchanged.\n- Corrects the GitHub Actions artifact label to match the plugin metadata version.\n- Host-side mapping/retry tests and ARM64 ELF/export verification remain the CI checks; runtime compatibility still requires testing on the target device.\n

## Version 0.19.6 — source-aware diagnostics and callback validation
- Clock-source diagnostics now log every actual transition between Android device-local time, preset-mode device-time fallback, and the active preset UTC offset. This fixes the previous process-wide one-shot flags that could hide later source changes after switching presets or sync mode.
- Current-weather requests log elapsed transport/validation time. A transport failure is reported as such; no HTTP status is fabricated because the pinned AML download API exposes only a success/failure result.
- Weather mapping diagnostics explicitly record the validated WMO-to-GTA target with the telemetry used for the decision.
- The Weather Refresh Interval callback now rejects out-of-range indices instead of silently substituting 15 minutes.
- The fixed ClockUpdate RVA, native 01B5 weather command, detached worker, cache schema, device default, preset defaults, and graphics boundary remain unchanged.
- CI host tests and ARM64 ELF/export checks do not replace runtime testing on the target GTA SA Android 2.10 ARM64 installation.
