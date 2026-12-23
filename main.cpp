#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include "isautils.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstdint>
#include <atomic>
#include <chrono>
#include <thread>

MYMODCFG(net.gtasa.realtimeworld, RealTime World, 0.1, GTASA RealTime)
NEEDGAME(com.rockstargames.gtasa)

BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.2)
    ADD_DEPENDENCY_VER(net.rusjj.gtasa.utils, 1.4.0)
END_DEPLIST()

namespace {
constexpr const char* kSettings = "Settings";
uintptr_t g_game = 0;
std::atomic<bool> g_enabled{true}, g_syncClock{true}, g_syncWeather{true};
std::atomic<int> g_pendingWeather{-1};
std::atomic<int> g_lastWeatherCode{-1};
std::atomic<bool> g_weatherWorkerStarted{false};
std::chrono::steady_clock::time_point g_nextClockCorrection{};
ISAUtils* sautils = nullptr;

enum class ToggleSetting : intptr_t {
    Enable = 0,
    SyncClock = 1,
    SyncWeather = 2
};

const char* kOnOff[] = {
    "FEM_OFF",
    "FEM_ON"
};


#if defined(AML64)
// RVAs found in the supplied arm64 libGTASA.so symbol table.
// They are only valid for that exact game binary.
constexpr uintptr_t kSetGameClockRva = 0x04c1da0;
constexpr uintptr_t kForceWeatherNowRva = 0x06f24e8;
constexpr uintptr_t kClockUpdateRva = 0x04c20a4;
#endif
}

bool GetConfiguredCoordinates(double& lat, double& lon) {
    // GPS permission is deliberately not required. An AML .so cannot add
    // permissions to the host APK manifest, so coordinates come from the mod INI.
    // Default: approximate Bekasi city center; editable by the user.
    if (!cfg) return false;
    lat = static_cast<double>(cfg->GetFloat("Latitude", -6.2383f, kSettings));
    lon = static_cast<double>(cfg->GetFloat("Longitude", 106.9756f, kSettings));
    return lat >= -90.0 && lat <= 90.0 &&
           lon >= -180.0 && lon <= 180.0 &&
           !(lat == 0.0 && lon == 0.0);
}

int ReadWeatherCode(const char* json) {
    const char* p = json ? std::strstr(json, "\"weather_code\"") : nullptr;
    if (!p || !(p = std::strchr(p, ':'))) return -1;
    ++p;
    while (*p == ' ' || *p == '\t') ++p;
    return (*p >= '0' && *p <= '9') ? std::atoi(p) : -1;
}

short ToGtaWeather(int code) {
    if (code == 0) return 5;
    if (code >= 1 && code <= 3) return 8;
    if (code == 45 || code == 48) return 19;
    if (code >= 51 && code <= 67) return 13;
    if (code >= 71 && code <= 77) return 8;
    if (code >= 80 && code <= 82) return 13;
    if (code >= 95 && code <= 99) return 18;
    return 8;
}

bool GetAndroidLocalClock(uint8_t& hour, uint8_t& minute, uint8_t& day) {
    // Use the device's local timezone through the C runtime. This avoids JNI
    // calls on the game thread and gives a cheap clock read on every game tick.
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    if (now == static_cast<std::time_t>(-1) || !localtime_r(&now, &local))
        return false;
    if (local.tm_hour < 0 || local.tm_hour > 23 ||
        local.tm_min < 0 || local.tm_min > 59 ||
        local.tm_mday < 1 || local.tm_mday > 31)
        return false;
    hour = static_cast<uint8_t>(local.tm_hour);
    minute = static_cast<uint8_t>(local.tm_min);
    day = static_cast<uint8_t>(local.tm_mday);
    return true;
}

void SyncClock() {
#if defined(AML64)
    if (!g_enabled || !g_syncClock || !g_game) return;

    uint8_t hour = 0, minute = 0, day = 1;
    if (!GetAndroidLocalClock(hour, minute, day)) {
        logger->Error("Could not read local time from Android Calendar.");
        return;
    }

    // GTA scripts can overwrite the hour during Wanted/Busted respawn flows
    // without changing the real minute. Re-assert the device clock once per
    // second so those scripted time jumps are corrected promptly.
    // CClock::Update remains suppressed while sync is active.
    const auto steadyNow = std::chrono::steady_clock::now();
    if (steadyNow < g_nextClockCorrection) return;
    g_nextClockCorrection = steadyNow + std::chrono::seconds(1);

    using Fn = void (*)(uint8_t, uint8_t, uint8_t);
    auto setClock = reinterpret_cast<Fn>(g_game + kSetGameClockRva);
    setClock(hour, minute, day);
    logger->Info("Clock synchronized from Android local time: %02u:%02u (day %u).",
                 hour, minute, day);
#else
    if (g_syncClock) logger->Info("ARM32 clock sync skipped: function RVA is not verified.");
#endif
}

bool FetchWeatherCode(int& code) {
#if defined(AML64)
    double lat = 0.0, lon = 0.0;
    if (!GetConfiguredCoordinates(lat, lon)) {
        logger->Error("Invalid weather coordinates. Set Latitude and Longitude in the RealTime World INI.");
        return false;
    }
    char url[512], response[4096]{};
    std::snprintf(url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=weather_code",
        lat, lon);
    // Network I/O runs only on the dedicated worker, never in the game hook.
    if (!aml->DownloadFileToData(url, response, sizeof(response))) {
        logger->Info("Weather refresh failed; keeping the last cached weather.");
        return false;
    }
    code = ReadWeatherCode(response);
    if (code < 0) {
        logger->Info("Weather response could not be parsed; keeping the last cached weather.");
        return false;
    }
    return true;
#else
    return false;
#endif
}

void WeatherRefreshWorker() {
    constexpr auto kRefreshInterval = std::chrono::minutes(15);
    logger->Info("Weather auto-refresh worker started (15-minute interval).");
    for (;;) {
        if (g_enabled.load() && g_syncWeather.load()) {
            int code = -1;
            if (FetchWeatherCode(code)) {
                const int previous = g_lastWeatherCode.exchange(code);
                if (previous < 0 || ToGtaWeather(previous) != ToGtaWeather(code)) {
                    g_pendingWeather.store(code);
                    logger->Info("Real-world weather changed; new GTA weather queued (code %d).", code);
                } else {
                    logger->Info("Weather unchanged; no in-game update needed.");
                }
            }
        }
        std::this_thread::sleep_for(kRefreshInterval);
    }
}

void StartWeatherRefreshWorker() {
    bool expected = false;
    if (!g_weatherWorkerStarted.compare_exchange_strong(expected, true)) return;
    std::thread(WeatherRefreshWorker).detach();
}
DECL_HOOKv(ClockUpdate) {
#if defined(AML64)
    // Do not run the game's accelerated clock update while real-time sync is
    // active. The original update lets GTA advance independently and causes
    // the visible real-time/game-time minute flicker.
    if (!g_enabled || !g_syncClock || !g_game) {
        ClockUpdate();
    } else {
        SyncClock();
    }

    if (g_enabled && g_syncWeather) {
        const int code = g_pendingWeather.exchange(-1);
        if (code >= 0) {
            using Fn = void (*)(short);
            reinterpret_cast<Fn>(g_game + kForceWeatherNowRva)(ToGtaWeather(code));
            aml->MLSSetInt("cached_weather_code", code);
            aml->MLSSaveFile();
            logger->Info("Weather applied and cached (Open-Meteo code %d).", code);
        }
    }
#endif
}

void QueueCachedWeather() {
    if (!aml || !g_enabled || !g_syncWeather) return;
    int32_t cached = -1;
    if (aml->MLSGetInt("cached_weather_code", &cached) && cached >= 0) {
        g_lastWeatherCode.store(cached);
        g_pendingWeather.store(cached);
        logger->Info("Cached weather queued.");
    }
}

void OnToggleChanged(int oldValue, int newValue, void* data) {
    const auto setting = static_cast<ToggleSetting>(reinterpret_cast<intptr_t>(data));
    const bool enabled = (newValue != 0);

    switch (setting) {
        case ToggleSetting::Enable:
            g_enabled = enabled;
            aml->MLSSetInt("RTWEnabled", g_enabled ? 1 : 0);
            break;
        case ToggleSetting::SyncClock:
            g_syncClock = enabled;
            aml->MLSSetInt("RTWSyncClock", g_syncClock ? 1 : 0);
            g_nextClockCorrection = std::chrono::steady_clock::time_point{};
            break;
        case ToggleSetting::SyncWeather:
            g_syncWeather = enabled;
            aml->MLSSetInt("RTWSyncWeather", g_syncWeather ? 1 : 0);
            if (!g_syncWeather) g_pendingWeather.store(-1);
            break;
    }

    aml->MLSSaveFile();

    if (!g_enabled || !g_syncWeather) {
        g_pendingWeather.store(-1);
    } else if (setting == ToggleSetting::Enable ||
               setting == ToggleSetting::SyncWeather) {
        // Re-enabling weather applies the last cached value immediately.
        // A fresh online request is made on the next game launch.
        QueueCachedWeather();
        StartWeatherRefreshWorker();
    }

    if (g_enabled && g_syncClock) SyncClock();
}

ON_MOD_LOAD() {
    logger->SetTag("RealTime World");
    if (!aml) logger->Error("AML interface unavailable.");
}

extern "C" void OnAllModsLoaded() {
    logger->SetTag("RealTime World");
    if (!aml) { logger->Error("AML interface unavailable."); return; }

    g_game = aml->GetLib("libGTASA.so");
    if (!g_game) { logger->Error("libGTASA.so not found."); return; }

    g_enabled = cfg ? cfg->GetBool("Enabled", true, kSettings) : true;
    g_syncClock = cfg ? cfg->GetBool("SyncClock", true, kSettings) : true;
    g_syncWeather = cfg ? cfg->GetBool("SyncWeather", true, kSettings) : true;

    int32_t stored = 0;
    if (aml->MLSGetInt("RTWEnabled", &stored)) g_enabled = (stored != 0);
    if (aml->MLSGetInt("RTWSyncClock", &stored)) g_syncClock = (stored != 0);
    if (aml->MLSGetInt("RTWSyncWeather", &stored)) g_syncWeather = (stored != 0);

#if defined(AML64)
    sautils = reinterpret_cast<ISAUtils*>(GetInterface("SAUtils"));
    if (sautils) {
        const eTypeOfSettings tab = sautils->AddSettingsTab("RealTime World");
        sautils->AddClickableItem(tab, "Plugin Enabled", g_enabled ? 1 : 0,
            0, 1, kOnOff, OnToggleChanged,
            reinterpret_cast<void*>(static_cast<intptr_t>(ToggleSetting::Enable)));
        sautils->AddClickableItem(tab, "Sync Time", g_syncClock ? 1 : 0,
            0, 1, kOnOff, OnToggleChanged,
            reinterpret_cast<void*>(static_cast<intptr_t>(ToggleSetting::SyncClock)));
        sautils->AddClickableItem(tab, "Sync Weather", g_syncWeather ? 1 : 0,
            0, 1, kOnOff, OnToggleChanged,
            reinterpret_cast<void*>(static_cast<intptr_t>(ToggleSetting::SyncWeather)));
        logger->Info("SA Utils settings tab registered.");
    } else {
        logger->Error("SA Utils interface unavailable; in-game toggles were not registered.");
    }

    if (g_syncWeather && g_enabled) {
        // Apply cached weather immediately as fallback while the worker fetches online data.
        QueueCachedWeather();
        StartWeatherRefreshWorker();
    }

    HOOK(ClockUpdate, g_game + kClockUpdateRva);
    if (g_enabled && g_syncClock) SyncClock();
    logger->Info("Loaded. Toggle controls are available in Settings > RealTime World.");
#else
    logger->Error("This build only supports the verified ARM64 game binary.");
#endif
}
