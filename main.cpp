#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include "isautils.h"
#include "weather_mapping.h"
#include "network_policy.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <ctime>
#include <cstdint>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <mutex>
#include <condition_variable>
#include <random>
#include <sys/stat.h>
#include <thread>
#include <system_error>

MYMODCFG(net.gtasa.realtimeworld, RealTime World, 0.19.6, Rayy)
NEEDGAME(com.rockstargames.gtasa)

BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.2.3)
    ADD_DEPENDENCY_VER(net.rusjj.gtasa.utils, 1.5.1.0)
END_DEPLIST()

namespace {
std::mutex g_fileLogMutex;
std::mutex g_loggerMutex;
char g_fileLogPath[512] = {};
std::atomic<bool> g_fileLogEnabled{true};

bool EnsureDirectoryTree(const char* path) {
    if (!path || !path[0]) return false;
    char work[512]{};
    std::snprintf(work, sizeof(work), "%s", path);
    for (char* p = work + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(work, 0700) != 0) {
            struct stat st{};
            if (stat(work, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
        }
        *p = '/';
    }
    if (mkdir(work, 0700) != 0) {
        struct stat st{};
        if (stat(work, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    }
    return true;
}

bool TryInitFileLogAt(const char* base, const char* label, bool writeEnabled) {
    if (!base || !base[0]) return false;
    char dir[512]{};
    char path[512]{};
    if (std::snprintf(dir, sizeof(dir), "%s/RealTimeWorld", base) >= (int)sizeof(dir) ||
        std::snprintf(path, sizeof(path), "%s/realtimeworld.log", dir) >= (int)sizeof(path))
        return false;
    if (!EnsureDirectoryTree(dir)) return false;

    // When logging is off, probe directory write access with a temporary
    // marker, but do not create or append to realtimeworld.log.
    if (!writeEnabled) {
        char probePath[544]{};
        if (std::snprintf(probePath, sizeof(probePath), "%s.pathcheck", path) >=
            (int)sizeof(probePath)) return false;
        FILE* probe = std::fopen(probePath, "w");
        if (!probe) return false;
        std::fclose(probe);
        std::remove(probePath);
        std::snprintf(g_fileLogPath, sizeof(g_fileLogPath), "%s", path);
        return true;
    }

    FILE* f = std::fopen(path, "a");
    if (!f) return false;
    std::snprintf(g_fileLogPath, sizeof(g_fileLogPath), "%s", path);
    std::time_t now = std::time(nullptr);
    std::tm local{};
    char date[24] = "unavailable", clock[24] = "unavailable";
    const char* day = "unavailable";
    static const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    if (now != static_cast<std::time_t>(-1) && localtime_r(&now, &local)) {
        std::strftime(date, sizeof(date), "%Y-%m-%d", &local);
        std::strftime(clock, sizeof(clock), "%H:%M:%S", &local);
        if (local.tm_wday >= 0 && local.tm_wday <= 6) day = kDays[local.tm_wday];
    }
    std::fprintf(f,
        "==================================================\n"
        "RealTime World - Session Started\n"
        "Date       : %s\nDay        : %s\nTime       : %s (24-hour, device local)\n"
        "Log source : %s\n"
        "==================================================\n\n",
        date, day, clock, label);
    std::fclose(f);
    return true;
}

void InitFileLog(bool enabled) {
    std::lock_guard<std::mutex> lock(g_fileLogMutex);
    g_fileLogPath[0] = '\0';
    g_fileLogEnabled.store(enabled);
    if (!aml) return;

    // Unprotected builds keep the game's writable data tree outside Android/.
    // Prefer it only when the game's package directory already exists; do not
    // create an Android_unprotected tree on ordinary installations.
    const char* internal = aml->GetInternalPath();
    char unprotectedBase[512]{};
    bool hasUnprotectedRoot = false;
    if (internal && internal[0]) {
        const size_t n = std::strlen(internal);
        std::snprintf(unprotectedBase, sizeof(unprotectedBase),
                      "%s%sAndroid_unprotected/data/com.rockstargames.gtasa",
                      internal, (n && internal[n - 1] == '/') ? "" : "/");
        struct stat st{};
        hasUnprotectedRoot = stat(unprotectedBase, &st) == 0 && S_ISDIR(st.st_mode);
    }
    if (hasUnprotectedRoot) {
        char filesBase[544]{};
        std::snprintf(filesBase, sizeof(filesBase), "%s/files", unprotectedBase);
        if (TryInitFileLogAt(filesBase, "Android_unprotected", enabled)) return;
    }

    // Standard app-scoped Android/data location.
    if (TryInitFileLogAt(aml->GetAndroidDataPath(), "Android/data", enabled)) return;

    // If the unprotected package directory exists but files/ was not present
    // or could not be used, try the package root itself as a visible fallback.
    if (hasUnprotectedRoot &&
        TryInitFileLogAt(unprotectedBase, "Android_unprotected package root", enabled)) return;

    // Last-resort private app storage; this may not be visible in file managers.
    TryInitFileLogAt(aml->GetDataPath(), "private app storage", enabled);
}

void RTWWriteLog(const char* level,const char* fmt,va_list args){
    char msg[1024]{}; std::vsnprintf(msg,sizeof(msg),fmt,args);
    if (logger) {
        std::lock_guard<std::mutex> loggerLock(g_loggerMutex);
        if (std::strcmp(level, "ERROR") == 0) logger->Error("%s", msg);
        else logger->Info("%s", msg);
    }
    if (!g_fileLogEnabled.load()) return;
    std::lock_guard<std::mutex> lock(g_fileLogMutex);
    if(!g_fileLogPath[0])return;
    struct stat logStat{};
    if(stat(g_fileLogPath,&logStat)==0 && logStat.st_size>1024*1024){
        char oldPath[544];std::snprintf(oldPath,sizeof(oldPath),"%s.old",g_fileLogPath);
        std::remove(oldPath);std::rename(g_fileLogPath,oldPath);
    }
    FILE* f=std::fopen(g_fileLogPath,"a"); if(!f)return;
    std::time_t now=std::time(nullptr);std::tm tmv{};char stamp[32]="time-unavailable";
    if(now!=(std::time_t)-1&&localtime_r(&now,&tmv))std::strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%S",&tmv);
    std::fprintf(f,"[%s] [%s] %s\n",stamp,level,msg);std::fclose(f);
}
void RTWInfo(const char* fmt,...){va_list a;va_start(a,fmt);RTWWriteLog("INFO",fmt,a);va_end(a);}
void RTWError(const char* fmt,...){va_list a;va_start(a,fmt);RTWWriteLog("ERROR",fmt,a);va_end(a);}

 // AML's MLS store is shared by the plugin's worker, game hook and settings
 // callbacks. Serialize this plugin's own accesses to avoid self-races.
std::mutex g_mlsMutex;
bool RTWMLSGetInt(const char* key, int32_t* value) {
    std::lock_guard<std::mutex> lock(g_mlsMutex);
    return aml && aml->MLSGetInt(key, value);
}
void RTWMLSSetInt(const char* key, int32_t value) {
    std::lock_guard<std::mutex> lock(g_mlsMutex);
    if (aml) aml->MLSSetInt(key, value);
}
void RTWMLSSaveFile() {
    std::lock_guard<std::mutex> lock(g_mlsMutex);
    if (aml) aml->MLSSaveFile();
}
bool RTWMLSGetInts(const char* const* keys, int32_t* values, size_t count) {
    if (!keys || !values || !aml) return false;
    std::lock_guard<std::mutex> lock(g_mlsMutex);
    for (size_t i = 0; i < count; ++i)
        if (!aml->MLSGetInt(keys[i], &values[i])) return false;
    return true;
}
void RTWMLSSetIntsAndSave(const char* const* keys, const int32_t* values, size_t count) {
    if (!keys || !values || !aml) return;
    std::lock_guard<std::mutex> lock(g_mlsMutex);
    for (size_t i = 0; i < count; ++i) aml->MLSSetInt(keys[i], values[i]);
    aml->MLSSaveFile();
}
constexpr const char* kSettings = "Settings";
uintptr_t g_game = 0;
std::atomic<bool> g_enabled{true}, g_syncClock{true}, g_syncWeather{true};
constexpr uint64_t kNoPendingWeatherCommand = ~uint64_t{0};
std::atomic<uint64_t> g_pendingWeatherCommand{kNoPendingWeatherCommand};
void QueueWeatherCommand(unsigned int generation, int target) {
    if (target < 0 || target > 255) return;
    const uint64_t packed = (static_cast<uint64_t>(generation) << 32) | static_cast<uint32_t>(target);
    g_pendingWeatherCommand.store(packed, std::memory_order_release);
}
void ClearPendingWeatherCommand() {
    g_pendingWeatherCommand.store(kNoPendingWeatherCommand, std::memory_order_release);
}
void ClearPendingWeatherCommandIfMatches(unsigned int generation, int target) {
    const uint64_t packed = (static_cast<uint64_t>(generation) << 32) | static_cast<uint32_t>(target);
    uint64_t expected = packed;
    g_pendingWeatherCommand.compare_exchange_strong(expected, kNoPendingWeatherCommand,
        std::memory_order_acq_rel, std::memory_order_acquire);
}
std::atomic<int> g_lastClockLogStamp{-1};
// 0=device local, 1=preset using device fallback, 2=preset UTC offset active.
std::atomic<int> g_lastClockSource{-1};
std::atomic<int64_t> g_lastClockErrorLogMs{0};
std::atomic<int> g_lastWeatherCode{-1};
std::atomic<int> g_lastWeatherCommandTarget{-1};

std::atomic<int> g_weatherPrecipitationTenths{0};
std::atomic<int> g_weatherCloudCover{0};
std::atomic<int> g_weatherWindSpeed{0};
std::atomic<bool> g_weatherWorkerStarted{false};
std::atomic<bool> g_clockHookInstalled{false};
std::atomic<bool> g_allModsInitialized{false};
std::atomic<bool> g_weatherCommandReady{false};
std::atomic<bool> g_weatherRefreshRequested{false};
std::mutex g_refreshWaitMutex;
std::condition_variable g_refreshWaitCv;
std::atomic<int> g_syncMode{0}; // 0=DEVICE, 1=LOCATION_PRESET
std::atomic<int> g_activePreset{1};
std::atomic<int> g_weatherRefreshIntervalMinutes{15};
std::atomic<unsigned int> g_locationConfigGeneration{0};
// Invalidates in-flight sync work when the user changes sync enablement.
std::atomic<unsigned int> g_syncControlGeneration{0};
std::atomic<int> g_presetUtcOffset{0};
std::atomic<bool> g_presetTimezoneReady{false};
// A stale coordinate-matched offset may drive the first clock update while
// the worker refreshes it. It must not suppress the online refresh.
std::atomic<bool> g_presetTimezoneRefreshNeeded{false};
std::atomic<unsigned int> g_presetTimezoneGeneration{0};
std::atomic<int> g_presetTimezonePreset{0};
std::atomic<int64_t> g_lastDeviceGeoAttemptMs{0};
ISAUtils* sautils = nullptr;

// Wake the single scheduler immediately without polling every frame/second.
void RequestWeatherRefresh() {
    g_weatherRefreshRequested.store(true);
    g_refreshWaitCv.notify_one();
}

enum class ToggleSetting : intptr_t {
    Enable = 0,
    SyncClock = 1,
    SyncWeather = 2,
    SyncMode = 3,
    ActivePreset = 4,
    RefreshInterval = 5
};

// SA Utils keeps the switchesArray pointer for later menu rendering.
// These option arrays and their strings must therefore have static lifetime.
const char* kOnOff[] = {
    "FEM_OFF",
    "FEM_ON",
    nullptr
};
const char* kSyncModes[] = {
    "Device",
    "Location Preset",
    nullptr
};
const char* kRefreshIntervals[] = {
    "5 minutes",
    "15 minutes",
    "30 minutes",
    "60 minutes",
    nullptr
};
char g_presetNameStorage[10][64] = {};
const char* g_presetNames[10] = {};


#if defined(AML64)
// RVAs found in the supplied arm64 libGTASA.so symbol table.
// They are only valid for that exact game binary.
constexpr uintptr_t kSetGameClockRva = 0x04c1da0;
// GTA opcode 01B5 (FORCE_WEATHER): ask the game to transition naturally.
const SCRIPT_COMMAND g_forceWeatherCommand = {0x01B5, "i"};
constexpr uintptr_t kClockUpdateRva = 0x04c20a4;
#endif
}

bool ValidCoordinates(double lat, double lon) {
    return std::isfinite(lat) && std::isfinite(lon) &&
           lat >= -90.0 && lat <= 90.0 &&
           lon >= -180.0 && lon <= 180.0 &&
           !(lat == 0.0 && lon == 0.0);
}

bool GetPresetCoordinates(int preset, double& lat, double& lon);
void SavePresetWeatherCache(int preset, int code, int precip, int cloud, int wind,
                            double latitude, double longitude) {
    if (!aml || preset < 1 || preset > 10 || !rtw::IsSupportedWmoCode(code) ||
        precip < 0 || precip > 10000 || cloud < 0 || cloud > 100 ||
        wind < 0 || wind > 400 || !ValidCoordinates(latitude, longitude)) return;
    char storage[7][80]{};
    const char* suffixes[] = {"code", "precip", "cloud", "wind", "timestamp", "lat_e5", "lon_e5"};
    const char* keys[7];
    for (int i = 0; i < 7; ++i) {
        std::snprintf(storage[i], sizeof(storage[i]), "rtw_preset_weather_%s_%d", suffixes[i], preset);
        keys[i] = storage[i];
    }
    const int32_t values[7] = {code, precip, cloud, wind,
        static_cast<int32_t>(std::time(nullptr)),
        static_cast<int32_t>(std::lround(latitude * 100000.0)),
        static_cast<int32_t>(std::lround(longitude * 100000.0))};
    RTWMLSSetIntsAndSave(keys, values, 7);
    RTWInfo("Saved current-condition cache for preset %d (current WMO %d).", preset, code);
}
bool LoadPresetWeatherCache(int preset, double latitude, double longitude,
                            int& code, int& precip, int& cloud, int& wind, long long& age) {
    if (!aml || preset < 1 || preset > 10 || !ValidCoordinates(latitude, longitude)) return false;
    char storage[7][80]{};
    const char* suffixes[] = {"code", "precip", "cloud", "wind", "timestamp", "lat_e5", "lon_e5"};
    const char* keys[7];
    for (int i = 0; i < 7; ++i) {
        std::snprintf(storage[i], sizeof(storage[i]), "rtw_preset_weather_%s_%d", suffixes[i], preset);
        keys[i] = storage[i];
    }
    int32_t values[7]{};
    if (!RTWMLSGetInts(keys, values, 7) || !rtw::IsSupportedWmoCode(values[0]) ||
        values[1] < 0 || values[1] > 10000 || values[2] < 0 || values[2] > 100 ||
        values[3] < 0 || values[3] > 400 || values[4] <= 0 ||
        values[5] != static_cast<int32_t>(std::lround(latitude * 100000.0)) ||
        values[6] != static_cast<int32_t>(std::lround(longitude * 100000.0))) return false;
    const std::time_t now = std::time(nullptr);
    if (now == static_cast<std::time_t>(-1) || now < values[4]) return false;
    age = static_cast<long long>(now) - values[4];
    code = values[0]; precip = values[1]; cloud = values[2]; wind = values[3];
    return true;
}


void SaveConfigString(const char* key, const char* value, const char* section) {
    if (!cfg) return;
    ConfigEntry* entry = cfg->Bind(key, value, section);
    if (entry) {
        entry->SetString(value);
        delete entry;
        cfg->Save();
    }
}

void SaveConfigInt(const char* key, int value, const char* section) {
    if (!cfg) return;
    ConfigEntry* entry = cfg->Bind(key, value, section);
    if (entry) {
        entry->SetInt(value);
        delete entry;
        cfg->Save();
    }
}

void ValidateAndRecoverConfig() {
    if (!cfg) return;
    const char* mode = cfg->GetString("SyncMode", "DEVICE", kSettings);
    if (!mode || (std::strcmp(mode, "DEVICE") != 0 &&
                  std::strcmp(mode, "LOCATION_PRESET") != 0)) {
        RTWError("Invalid SyncMode in INI; recovering to DEVICE.");
        SaveConfigString("SyncMode", "DEVICE", kSettings);
        g_syncMode.store(0);
    }
    const int preset = cfg->GetInt("ActivePreset", 1, kSettings);
    if (preset < 1 || preset > 10) {
        RTWError("ActivePreset is outside 1..10; recovering to preset 1.");
        SaveConfigInt("ActivePreset", 1, kSettings);
        g_activePreset.store(1);
    }
    for (int i = 1; i <= 10; ++i) {
        double lat = 0.0, lon = 0.0;
        if (!GetPresetCoordinates(i, lat, lon))
            RTWInfo("Preset %d has invalid or empty coordinates; it will not be used until corrected.", i);
    }
}

bool GetPresetCoordinates(int preset, double& lat, double& lon) {
    if (!cfg || preset < 1 || preset > 10) return false;
    char section[16];
    std::snprintf(section, sizeof(section), "Preset%d", preset);
    const float defaultLat = preset == 1 ? -6.20880f :
                             (preset == 2 ? 35.67620f : 0.0f);
    const float defaultLon = preset == 1 ? 106.84560f :
                             (preset == 2 ? 139.65030f : 0.0f);
    lat = static_cast<double>(cfg->GetFloat("Latitude", defaultLat, section));
    lon = static_cast<double>(cfg->GetFloat("Longitude", defaultLon, section));
    return ValidCoordinates(lat, lon);
}

// Accept only a valid JSON value terminator after a parsed number. strtod alone
// accepts numeric prefixes such as "12garbage", which must not be treated as
// a valid provider response.
bool IsJsonNumberTerminator(const char* end) {
    if (!end) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    return *end == ',' || *end == '}' || *end == ']';
}

// Device mode uses public-IP geolocation as a permission-free fallback.
// It is approximate and may resolve to the carrier/VPN gateway, not the phone's GPS.
bool IsPresetTimezoneReadyForCurrentLocation() {
    return g_presetTimezoneReady.load() &&
           g_syncMode.load() == 1 &&
           g_presetTimezonePreset.load() == g_activePreset.load() &&
           g_presetTimezoneGeneration.load() == g_locationConfigGeneration.load();
}

bool RestorePresetTimezone(int preset) {
    g_presetTimezoneReady.store(false);
    g_presetTimezoneRefreshNeeded.store(false);
    if (!aml || preset < 1 || preset > 10) return false;

    double currentLat = 0.0, currentLon = 0.0;
    if (!GetPresetCoordinates(preset, currentLat, currentLon)) {
        RTWInfo("Preset %d has no valid coordinates; timezone cache cannot be used.", preset);
        return false;
    }

    char storage[4][80]{};
    const char* suffixes[] = {"utc_offset", "timezone_timestamp", "timezone_lat_e5", "timezone_lon_e5"};
    const char* keys[4];
    for (int i = 0; i < 4; ++i) {
        std::snprintf(storage[i], sizeof(storage[i]), "rtw_preset_%s_%d", suffixes[i], preset);
        keys[i] = storage[i];
    }
    int32_t values[4]{};
    if (!RTWMLSGetInts(keys, values, 4)) {
        g_presetTimezoneRefreshNeeded.store(true);
        RTWInfo("Preset %d has no complete coordinate-matched timezone cache; online lookup is required.", preset);
        return false;
    }
    const int32_t offset = values[0], timestamp = values[1];
    const int32_t cachedLatE5 = values[2], cachedLonE5 = values[3];
    if (offset < -43200 || offset > 50400 || timestamp <= 0 ||
        cachedLatE5 != static_cast<int32_t>(std::lround(currentLat * 100000.0)) ||
        cachedLonE5 != static_cast<int32_t>(std::lround(currentLon * 100000.0))) {
        g_presetTimezoneRefreshNeeded.store(true);
        RTWInfo("Preset %d has no coordinate-matched timezone cache; online lookup is required.", preset);
        return false;
    }

    const std::time_t now = std::time(nullptr);
    if (now < timestamp) {
        g_presetTimezoneRefreshNeeded.store(true);
        RTWInfo("Preset %d timezone cache timestamp is in the future; online lookup is required.", preset);
        return false;
    }
    const long long ageSeconds = static_cast<long long>(now) - timestamp;
    // Seven days remains the authoritative-cache window. Any older matching
    // cache is provisional: use it immediately, but refresh online to correct
    // possible DST or timezone-rule changes. A matching old offset is better
    // than forcing every launch to wait for the first successful lookup.

    g_presetUtcOffset.store(offset);
    g_presetTimezonePreset.store(preset);
    g_presetTimezoneGeneration.store(g_locationConfigGeneration.load());
    g_presetTimezoneReady.store(true);
    const bool stale = ageSeconds > 7LL * 86400LL;
    g_presetTimezoneRefreshNeeded.store(stale);
    RTWInfo("Preset %d timezone restored from %s cache (UTC offset %d seconds, age %lld days).",
            preset, stale ? "provisional" : "validated", offset, ageSeconds / 86400LL);
    return true;
}
void SaveDeviceCoordinatesCache(double latitude, double longitude) {
    if (!aml || !ValidCoordinates(latitude, longitude)) return;
    const char* keys[] = {"rtw_device_lat_e5", "rtw_device_lon_e5", "rtw_device_coordinates_timestamp"};
    const int32_t values[] = {
        static_cast<int32_t>(std::lround(latitude * 100000.0)),
        static_cast<int32_t>(std::lround(longitude * 100000.0)),
        static_cast<int32_t>(std::time(nullptr))};
    RTWMLSSetIntsAndSave(keys, values, 3);
}

bool GetDeviceCoordinates(double& lat, double& lon) {
    if (!aml) return false;
    const char* cacheKeys[] = {"rtw_device_lat_e5", "rtw_device_lon_e5", "rtw_device_coordinates_timestamp"};
    int32_t cache[3]{};
    bool cacheValid = RTWMLSGetInts(cacheKeys, cache, 3);
    const std::time_t now = std::time(nullptr);
    double cachedLat = cache[0] / 100000.0, cachedLon = cache[1] / 100000.0;
    long long age = -1;
    cacheValid = cacheValid && cache[2] > 0 && now != static_cast<std::time_t>(-1) &&
                 now >= cache[2] && ValidCoordinates(cachedLat, cachedLon);
    if (cacheValid) age = static_cast<long long>(now) - cache[2];
    constexpr long long kFreshSeconds = 86400LL;
    constexpr long long kOfflineMaximumSeconds = 7LL * 86400LL;
    if (cacheValid && age <= kFreshSeconds) {
        lat = cachedLat; lon = cachedLon;
        return true;
    }
    const int64_t steadyNow = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const int64_t previous = g_lastDeviceGeoAttemptMs.load();
    if (previous > 0 && steadyNow - previous < 300000) {
        if (cacheValid && age <= kOfflineMaximumSeconds) {
            lat = cachedLat; lon = cachedLon;
            return true;
        }
        return false;
    }
    g_lastDeviceGeoAttemptMs.store(steadyNow);
    if (!aml->IsFileDownloadsEnabled()) {
        if (cacheValid && age <= kOfflineMaximumSeconds) {
            lat = cachedLat; lon = cachedLon;
            RTWInfo("Device geolocation offline fallback: coordinate cache is %lld hours old.", age / 3600LL);
            return true;
        }
        RTWInfo("Device geolocation unavailable: downloads disabled and no usable coordinate cache exists.");
        return false;
    }
    auto parseCoordinates = [&](const char* response) -> bool {
        if (!response) return false;
        auto readNumber = [&](const char* key, double& output) -> bool {
            char token[48];
            std::snprintf(token, sizeof(token), "\"%s\"", key);
            const char* p = std::strstr(response, token);
            if (!p || !(p = std::strchr(p, ':'))) return false;
            ++p;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
            char* end = nullptr;
            output = std::strtod(p, &end);
            return end != p && std::isfinite(output) && IsJsonNumberTerminator(end);
        };
        return readNumber("latitude", lat) && readNumber("longitude", lon) &&
               ValidCoordinates(lat, lon);
    };
    char response[4096]{};
    if (aml->DownloadFileToData("https://ipapi.co/json/", response, sizeof(response)) &&
        parseCoordinates(response)) {
        SaveDeviceCoordinatesCache(lat, lon);
        RTWInfo("Device geolocation provider: ipapi.co; coordinates cached for 24 hours.");
        return true;
    }
    std::memset(response, 0, sizeof(response));
    if (aml->DownloadFileToData("https://ipwho.is/", response, sizeof(response)) &&
        parseCoordinates(response)) {
        SaveDeviceCoordinatesCache(lat, lon);
        RTWInfo("Device geolocation provider: ipwho.is fallback; coordinates cached for 24 hours.");
        return true;
    }
    if (cacheValid && age <= kOfflineMaximumSeconds) {
        lat = cachedLat; lon = cachedLon;
        RTWInfo("Device geolocation providers failed; using coordinate cache (%lld hours old).", age / 3600LL);
        return true;
    }
    RTWInfo("Both public-IP geolocation providers failed or returned invalid coordinates; no usable cache exists.");
    return false;
}

bool ReadJsonIntInObject(const char* json, const char* objectKey,
                         const char* key, int& value) {
    if (!json || !objectKey || !key) return false;
    char objectToken[80], token[64];
    std::snprintf(objectToken, sizeof(objectToken), "\"%s\"", objectKey);
    std::snprintf(token, sizeof(token), "\"%s\"", key);
    const char* object = std::strstr(json, objectToken);
    if (!object) return false;
    const char* begin = std::strchr(object, '{');
    if (!begin) return false;
    const char* endObject = std::strchr(begin, '}');
    if (!endObject) return false;
    const char* p = std::strstr(begin, token);
    if (!p || p >= endObject || !(p = std::strchr(p, ':')) || p >= endObject)
        return false;
    ++p;
    while (p < endObject && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (p >= endObject || (*p != '-' && (*p < '0' || *p > '9'))) return false;
    char* end = nullptr;
    const long parsed = std::strtol(p, &end, 10);
    if (end == p || end > endObject || parsed < -2147483647L - 1L ||
        parsed > 2147483647L) return false;
    if (end < endObject && *end != ',' && *end != '}' &&
        *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n')
        return false;
    value = static_cast<int>(parsed);
    return true;
}

int ReadWeatherCode(const char* json) {
    int code = -1;
    if (!ReadJsonIntInObject(json, "current", "weather_code", code) ||
        code < 0 || code > 99) return -1;
    return code;
}

bool ReadJsonDouble(const char* json, const char* key, double& value) {
    if (!json || !key) return false;
    char token[64];
    std::snprintf(token, sizeof(token), "\"%s\"", key);
    const char* p = std::strstr(json, token);
    if (!p || !(p = std::strchr(p, ':'))) return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    char* end = nullptr;
    const double parsed = std::strtod(p, &end);
    if (end == p || !std::isfinite(parsed) || !IsJsonNumberTerminator(end))
        return false;
    value = parsed;
    return true;
}

bool ReadJsonDoubleInObject(const char* json, const char* objectKey,
                            const char* key, double& value) {
    if (!json || !objectKey || !key) return false;
    char objectToken[80], token[64];
    std::snprintf(objectToken, sizeof(objectToken), "\"%s\"", objectKey);
    std::snprintf(token, sizeof(token), "\"%s\"", key);
    const char* object = std::strstr(json, objectToken);
    if (!object) return false;
    const char* begin = std::strchr(object, '{');
    if (!begin) return false;
    const char* endObject = std::strchr(begin, '}');
    if (!endObject) return false;
    const char* p = std::strstr(begin, token);
    if (!p || p >= endObject || !(p = std::strchr(p, ':')) || p >= endObject)
        return false;
    ++p;
    while (p < endObject && (*p == ' ' || *p == '\t' ||
           *p == '\r' || *p == '\n')) ++p;
    char* end = nullptr;
    const double parsed = std::strtod(p, &end);
    if (end == p || end > endObject || !std::isfinite(parsed) ||
        !IsJsonNumberTerminator(end)) return false;
    value = parsed;
    return true;
}

void SavePresetTimezoneOffset(int preset, int seconds,
                              unsigned int requestGeneration,
                              double latitude, double longitude) {
    if (!aml || preset < 1 || preset > 10 || seconds < -43200 || seconds > 50400 ||
        !ValidCoordinates(latitude, longitude)) return;
    char storage[4][80]{};
    const char* suffixes[] = {"utc_offset", "timezone_timestamp", "timezone_lat_e5", "timezone_lon_e5"};
    const char* keys[4];
    for (int i = 0; i < 4; ++i) {
        std::snprintf(storage[i], sizeof(storage[i]), "rtw_preset_%s_%d", suffixes[i], preset);
        keys[i] = storage[i];
    }
    const int32_t values[4] = {seconds, static_cast<int32_t>(std::time(nullptr)),
        static_cast<int32_t>(std::lround(latitude * 100000.0)),
        static_cast<int32_t>(std::lround(longitude * 100000.0))};
    RTWMLSSetIntsAndSave(keys, values, 4);
    RTWInfo("Preset %d timezone cache write submitted to AML storage (UTC offset %d seconds).", preset, seconds);
    const bool stillCurrent = requestGeneration == g_locationConfigGeneration.load() &&
        g_syncMode.load() == 1 && g_activePreset.load() == preset;
    if (!stillCurrent) {
        RTWInfo("Timezone result for preset %d cached but not activated because the active location changed.", preset);
        return;
    }
    g_presetUtcOffset.store(seconds);
    g_presetTimezonePreset.store(preset);
    g_presetTimezoneGeneration.store(requestGeneration);
    g_presetTimezoneReady.store(true);
    g_presetTimezoneRefreshNeeded.store(false);
    RTWInfo("Active preset %d timezone offset activated (%d seconds).", preset, seconds);
}

bool FetchOpenMeteoTimezoneOnly(int preset, double lat, double lon,
                                  unsigned int requestGeneration) {
    if (!aml || preset < 1 || preset > 10 || !ValidCoordinates(lat, lon))
        return false;
    char url[320], response[4096]{};
    std::snprintf(url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=weather_code&timezone=auto",
        lat, lon);
    RTWInfo("Timezone API request started: provider=Open-Meteo, preset=%d, coordinates=%.5f, %.5f.",
            preset, lat, lon);
    if (!aml->DownloadFileToData(url, response, sizeof(response))) {
        RTWError("Timezone API FAILED: provider=Open-Meteo, preset=%d (download/transport failure).",
                 preset);
        return false;
    }
    if (requestGeneration != g_locationConfigGeneration.load() ||
        g_syncMode.load() != 1 || g_activePreset.load() != preset) {
        RTWInfo("Discarding timezone-only response for an outdated preset.");
        return false;
    }
    double offsetValue = 0.0;
    if (!ReadJsonDouble(response, "utc_offset_seconds", offsetValue) ||
        !std::isfinite(offsetValue) || offsetValue < -43200.0 ||
        offsetValue > 50400.0) {
        RTWError("Timezone API INVALID: provider=Open-Meteo, preset=%d (missing, malformed, or out-of-range utc_offset_seconds).",
                 preset);
        return false;
    }
    const int seconds = static_cast<int>(offsetValue);
    SavePresetTimezoneOffset(preset, seconds, requestGeneration, lat, lon);
    if (!IsPresetTimezoneReadyForCurrentLocation()) {
        RTWInfo("Timezone API response received for preset %d but was not activated because the selected location changed.",
                preset);
        return false;
    }
    RTWInfo("Timezone API SUCCESS: provider=Open-Meteo, preset=%d, UTC offset=%+d seconds; preset cache updated.",
            preset, seconds);
    return true;
}

bool GetAndroidLocalClock(uint8_t& hour, uint8_t& minute, uint8_t& day) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    if (now == static_cast<std::time_t>(-1)) return false;
    if (g_syncMode.load() == 1 && IsPresetTimezoneReadyForCurrentLocation()) {
        // A validated or provisional coordinate-matched preset offset takes
        // priority. The game thread performs the actual clock write.
        const std::time_t presetLocal = now + g_presetUtcOffset.load();
        if (!gmtime_r(&presetLocal, &local)) return false;
    } else {
        // First launch, empty preset, or unavailable timezone API: do not leave
        // the GTA clock frozen at its default. Use Android's already-configured
        // local timezone as a temporary clock source. In Preset Mode this is
        // only a fallback; as soon as the selected preset offset is ready,
        // subsequent game-thread updates switch to that preset automatically.
        if (!localtime_r(&now, &local)) return false;
    }
    if (local.tm_hour < 0 || local.tm_hour > 23 ||
        local.tm_min < 0 || local.tm_min > 59 ||
        local.tm_mday < 1 || local.tm_mday > 31)
        return false;
    hour = static_cast<uint8_t>(local.tm_hour);
    minute = static_cast<uint8_t>(local.tm_min);
    day = static_cast<uint8_t>(local.tm_mday);
    return true;
}

bool SyncClock() {
#if defined(AML64)
    if (!g_enabled || !g_syncClock || !g_game || !g_clockHookInstalled.load()) return false;

    uint8_t hour = 0, minute = 0, day = 1;
    if (!GetAndroidLocalClock(hour, minute, day)) {
        // ClockUpdate can run every frame. Rate-limit diagnostics so a missing
        // preset timezone never turns a transient network issue into log I/O
        // and frame-time overhead on every hook invocation.
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const int64_t previousMs = g_lastClockErrorLogMs.load();
        if (previousMs == 0 || nowMs - previousMs >= 30000) {
            g_lastClockErrorLogMs.store(nowMs);
            if (g_syncMode.load() == 1)
                RTWInfo("Clock sync is waiting for a valid timezone offset for preset %d.",
                        g_activePreset.load());
            else
                RTWError("Could not read local time from Android Calendar.");
        }
        return false;
    }
    g_lastClockErrorLogMs.store(0);
    const bool presetMode = g_syncMode.load() == 1;
    const bool presetOffsetReady = presetMode && IsPresetTimezoneReadyForCurrentLocation();
    const int clockSource = !presetMode ? 0 : (presetOffsetReady ? 2 : 1);
    const int previousClockSource = g_lastClockSource.exchange(clockSource);
    if (previousClockSource != clockSource) {
        if (clockSource == 0) {
            RTWInfo("Clock source changed: Android device local timezone.");
        } else if (clockSource == 1) {
            RTWInfo("Clock source changed: Android device local-time fallback (preset %d timezone unavailable).",
                    g_activePreset.load());
        } else {
            RTWInfo("Clock source changed: active preset %d UTC offset %+d seconds.",
                    g_activePreset.load(), g_presetUtcOffset.load());
        }
    }

    // GTA scripts can overwrite the hour during Wanted/Busted respawn flows
    // without changing the real minute. Re-assert the device clock on EVERY
    // CClock::Update hook invocation. A one-second throttle still allowed a
    // scripted time jump to remain visible for up to a second and could miss
    // rapid reset sequences. This hook runs on the game thread; no I/O occurs
    // here. The original accelerated clock update stays suppressed while sync
    // is enabled, so GTA cannot advance the clock independently.
    using Fn = void (*)(uint8_t, uint8_t, uint8_t);
    auto setClock = reinterpret_cast<Fn>(g_game + kSetGameClockRva);
    setClock(hour, minute, day);
    const int clockStamp = static_cast<int>(day) * 1440 +
                           static_cast<int>(hour) * 60 + static_cast<int>(minute);
    if (g_lastClockLogStamp.exchange(clockStamp) != clockStamp) {
        RTWInfo("Clock synchronized: %02u:%02u (day %u).", hour, minute, day);
    }
    return true;
#else
    if (g_syncClock) RTWInfo("ARM32 clock sync skipped: function RVA is not verified.");
    return false;
#endif
}

bool FetchWeatherCode(int& code, double& outLatitude, double& outLongitude) {
#if defined(AML64)
    if (!aml || !aml->IsFileDownloadsEnabled()) {
        RTWInfo("Network sync skipped: AML file downloads are disabled; cached clock/weather fallback remains active.");
        return false;
    }
    const unsigned int requestGeneration = g_locationConfigGeneration.load();
    const int requestMode = g_syncMode.load();
    const int requestPreset = g_activePreset.load();
    double latitude = 0.0, longitude = 0.0;
    const bool coordinatesValid = requestMode == 0
        ? GetDeviceCoordinates(latitude, longitude)
        : GetPresetCoordinates(requestPreset, latitude, longitude);
    if (!coordinatesValid) {
        if (requestMode == 0)
            RTWInfo("Device weather lookup skipped: no valid public-IP coordinate or usable coordinate cache.");
        else
            RTWError("Preset %d has invalid coordinates. Check Latitude and Longitude in the RealTime World INI.", requestPreset);
        return false;
    }
    outLatitude = latitude;
    outLongitude = longitude;

    if (!g_syncWeather.load()) {
        if (requestMode == 1 && g_syncClock.load() &&
            (!IsPresetTimezoneReadyForCurrentLocation() || g_presetTimezoneRefreshNeeded.load()))
            return FetchOpenMeteoTimezoneOnly(requestPreset, latitude, longitude, requestGeneration);
        return false;
    }
    if (requestGeneration != g_locationConfigGeneration.load() ||
        requestMode != g_syncMode.load() ||
        (requestMode == 1 && requestPreset != g_activePreset.load())) {
        RTWInfo("Discarding weather request before network access because the active location changed.");
        return false;
    }

    char url[640], response[8192]{};
    std::snprintf(url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=weather_code,precipitation,cloud_cover,wind_speed_10m&timezone=auto",
        latitude, longitude);
    RTWInfo("Current-weather request started: provider=Open-Meteo, mode=%s, preset=%d.",
            requestMode == 1 ? "LOCATION_PRESET" : "DEVICE",
            requestMode == 1 ? requestPreset : 0);
    const auto requestStarted = std::chrono::steady_clock::now();
    if (!aml->DownloadFileToData(url, response, sizeof(response))) {
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - requestStarted).count();
        RTWError("Open-Meteo current-weather transport failed after %lld ms; retaining last known GTA weather.",
                 static_cast<long long>(elapsedMs));
        return false;
    }
    if (requestGeneration != g_locationConfigGeneration.load() ||
        requestMode != g_syncMode.load() ||
        (requestMode == 1 && requestPreset != g_activePreset.load())) {
        RTWInfo("Discarding current-weather response for an outdated mode/preset generation.");
        return false;
    }
    if (requestMode == 1) {
        double offsetValue = 0.0;
        if (ReadJsonDouble(response, "utc_offset_seconds", offsetValue) &&
            std::isfinite(offsetValue) && offsetValue >= -43200.0 && offsetValue <= 50400.0) {
            SavePresetTimezoneOffset(requestPreset, static_cast<int>(offsetValue),
                                     requestGeneration, latitude, longitude);
        } else if (g_syncClock.load()) {
            RTWInfo("Current-weather response has no valid timezone offset; preset clock remains on device-time fallback.");
        }
    }

    code = ReadWeatherCode(response);
    if (code < 0 || !rtw::IsSupportedWmoCode(code)) {
        RTWError("Open-Meteo current.weather_code is missing, invalid, or unsupported; retaining the last known GTA weather.");
        return false;
    }
    double precipitation = 0.0, cloudCover = 50.0, windSpeed = 0.0;
    const bool hasPrecipitation = ReadJsonDoubleInObject(response, "current", "precipitation", precipitation);
    const bool hasCloudCover = ReadJsonDoubleInObject(response, "current", "cloud_cover", cloudCover);
    const bool hasWindSpeed = ReadJsonDoubleInObject(response, "current", "wind_speed_10m", windSpeed);
    if ((hasPrecipitation && (precipitation < 0.0 || precipitation > 1000.0)) ||
        (hasCloudCover && (cloudCover < 0.0 || cloudCover > 100.0)) ||
        (hasWindSpeed && (windSpeed < 0.0 || windSpeed > 400.0))) {
        RTWError("Current weather telemetry rejected: precipitation/cloud/wind is outside validated ranges.");
        return false;
    }
    if (!hasPrecipitation || !hasCloudCover || !hasWindSpeed)
        RTWInfo("Current weather telemetry partial: missing fields use conservative defaults.");
    if (requestGeneration != g_locationConfigGeneration.load() ||
        requestMode != g_syncMode.load() ||
        (requestMode == 1 && requestPreset != g_activePreset.load())) {
        RTWInfo("Discarding validated weather because the active location changed before publication.");
        return false;
    }
    g_weatherPrecipitationTenths.store(static_cast<int>(std::lround(precipitation * 10.0)));
    g_weatherCloudCover.store(static_cast<int>(std::lround(cloudCover)));
    g_weatherWindSpeed.store(static_cast<int>(std::lround(windSpeed)));
    if (requestMode == 1)
        SavePresetWeatherCache(requestPreset, code, g_weatherPrecipitationTenths.load(),
            g_weatherCloudCover.load(), g_weatherWindSpeed.load(), latitude, longitude);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - requestStarted).count();
    RTWInfo("Current weather validated in %lld ms: WMO=%d, precipitation=%.1f mm, cloud=%d%%, wind=%.1f km/h.",
            static_cast<long long>(elapsedMs), code, precipitation,
            static_cast<int>(std::lround(cloudCover)), windSpeed);
    return true;
#else
    (void)code; (void)outLatitude; (void)outLongitude;
    return false;
#endif
}

void WeatherRefreshWorker() {
    int consecutiveFailures = 0;
    std::mt19937 jitter(static_cast<unsigned int>(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    auto nextRefresh = std::chrono::steady_clock::now(); // First fetch immediately.
    RTWInfo("Adaptive sync scheduler started; initial prefetch requested during AML initialization.");

    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_refreshWaitMutex);
            // Sleep until a scheduled refresh or an explicit settings/preset change.
            // This replaces the old one-second polling loop.
            g_refreshWaitCv.wait_until(lock, nextRefresh, [] {
                return g_weatherRefreshRequested.load();
            });
        }

        const bool requested = g_weatherRefreshRequested.exchange(false);
        const bool scheduleDue = std::chrono::steady_clock::now() >= nextRefresh;
        if (!requested && !scheduleDue) continue;

        const bool needWeather = g_syncWeather.load();
        const bool needPresetTimezone = g_syncMode.load() == 1 &&
            g_syncClock.load() &&
            (!IsPresetTimezoneReadyForCurrentLocation() ||
             g_presetTimezoneRefreshNeeded.load());
        bool attemptedFetch = false;
        bool fetchSucceeded = false;

        if (g_enabled.load() && (needWeather || needPresetTimezone)) {
            attemptedFetch = true;
            const unsigned int fetchGeneration = g_locationConfigGeneration.load();
            const int fetchMode = g_syncMode.load();
            const int fetchPreset = g_activePreset.load();
            int code = -1;
            double fetchLatitude = 0.0, fetchLongitude = 0.0;
            const unsigned int controlGeneration = g_syncControlGeneration.load();
            fetchSucceeded = FetchWeatherCode(code, fetchLatitude, fetchLongitude);

            // Settings can change while a provider request is blocked. Discard
            // its result even if the user toggled sync off and back on before
            // the request returned; otherwise stale work can be queued again.
            if (controlGeneration != g_syncControlGeneration.load() ||
                !g_enabled.load() || (needWeather && !g_syncWeather.load())) {
                RTWInfo("Discarding sync result because synchronization settings changed during the request.");
                fetchSucceeded = false;
            }

            // A preset/mode change can happen after response validation but before
            // queueing. Never apply results from an obsolete generation.
            if (fetchGeneration != g_locationConfigGeneration.load() ||
                fetchMode != g_syncMode.load() ||
                (fetchMode == 1 && fetchPreset != g_activePreset.load())) {
                RTWInfo("Discarding completed sync work for an outdated mode/preset generation.");
                fetchSucceeded = false;
            }

            if (fetchSucceeded && needWeather && g_syncWeather.load()) {
                g_lastWeatherCode.store(code);
                const short mappedWeather = rtw::ToGtaWeather(
                    code, g_weatherPrecipitationTenths.load() / 10.0,
                    g_weatherCloudCover.load(), g_weatherWindSpeed.load(),
                    g_lastWeatherCommandTarget.load());
                if (mappedWeather < 0) {
                    RTWError("Refusing unsupported WMO code %d.", code);
                } else {
                    // Persist device-mode cache on the worker, never from the
                    // per-frame game hook. Preset cache is saved by the fetch
                    // path with its own coordinate identity.
                    if (fetchMode == 0) {
                        const char* cacheKeys[] = {
                            "cached_weather_code", "cached_weather_timestamp",
                            "cached_weather_precip_tenths", "cached_weather_cloud_cover",
                            "cached_weather_wind_speed", "cached_weather_lat_e5",
                            "cached_weather_lon_e5"
                        };
                        const int32_t cacheValues[] = {
                            code, static_cast<int32_t>(std::time(nullptr)),
                            g_weatherPrecipitationTenths.load(), g_weatherCloudCover.load(),
                            g_weatherWindSpeed.load(),
                            static_cast<int32_t>(std::lround(fetchLatitude * 100000.0)),
                            static_cast<int32_t>(std::lround(fetchLongitude * 100000.0))
                        };
                        RTWMLSSetIntsAndSave(cacheKeys, cacheValues, 7);
                    }
                    if (g_lastWeatherCommandTarget.load() != mappedWeather) {
                        // Queue the final native GTA target, not the provider WMO
                        // code. The game thread must apply exactly the decision
                        // made from this request's location-specific telemetry.
                        QueueWeatherCommand(fetchGeneration, static_cast<int>(mappedWeather));
                        // Recheck after publishing: a preset/mode switch racing
                        // this store must never let an obsolete target reach the
                        // game thread.
                        if (fetchGeneration != g_locationConfigGeneration.load()) {
                            ClearPendingWeatherCommandIfMatches(
                                fetchGeneration, static_cast<int>(mappedWeather));
                            RTWInfo("Discarded weather target because location changed during queue publication.");
                        } else {
                            RTWInfo("Weather mapping: WMO %d -> GTA target %d; mode=%s, preset=%d, precipitation=%.1f mm, cloud=%d%%, wind=%d km/h.",
                                code, mappedWeather,
                                fetchMode == 1 ? "LOCATION_PRESET" : "DEVICE",
                                fetchMode == 1 ? fetchPreset : 0,
                                g_weatherPrecipitationTenths.load() / 10.0,
                                g_weatherCloudCover.load(), g_weatherWindSpeed.load());
                        }
                    } else {
                        RTWInfo("Mapped GTA weather unchanged at target %d; no in-game update needed.",
                                mappedWeather);
                    }
                }
            }
        }

        int intervalMinutes = g_weatherRefreshIntervalMinutes.load();
        if (intervalMinutes != 5 && intervalMinutes != 15 &&
            intervalMinutes != 30 && intervalMinutes != 60) intervalMinutes = 15;

        const bool presetTimezoneStillMissing =
            g_syncMode.load() == 1 && g_syncClock.load() &&
            (!IsPresetTimezoneReadyForCurrentLocation() ||
             g_presetTimezoneRefreshNeeded.load());

        int delaySeconds = intervalMinutes * 60;
        if (attemptedFetch && (!fetchSucceeded || presetTimezoneStillMissing)) {
            ++consecutiveFailures;
            // Exponential backoff capped at 15 minutes. Add small jitter so
            // repeated retries do not synchronize into a tight retry pattern.
            const int baseDelay = rtw::RetryDelaySeconds(static_cast<unsigned int>(consecutiveFailures));
            std::uniform_int_distribution<int> jitterPercent(-10, 10);
            delaySeconds = std::min(300, std::max(30, baseDelay +
                (baseDelay * jitterPercent(jitter)) / 100));
            if (presetTimezoneStillMissing && fetchSucceeded) {
                RTWInfo("Weather fetched but preset timezone is missing or provisional; refresh retry in about %d seconds.",
                        delaySeconds);
            } else {
                RTWInfo("Sync request failed; one retry is scheduled in about %d seconds (backoff capped at 5 minutes).",
                        delaySeconds);
            }
        } else if (fetchSucceeded) {
            consecutiveFailures = 0;
        }

        nextRefresh = std::chrono::steady_clock::now() +
                      std::chrono::seconds(delaySeconds);
    }
}

void StartWeatherRefreshWorker() {
    bool expected = false;
    if (!g_weatherWorkerStarted.compare_exchange_strong(expected, true)) return;
    try {
        std::thread(WeatherRefreshWorker).detach();
    } catch (const std::system_error& error) {
        g_weatherWorkerStarted.store(false);
        RTWError("Could not start weather worker thread: %s", error.what());
    } catch (...) {
        g_weatherWorkerStarted.store(false);
        RTWError("Could not start weather worker thread: unknown system error.");
    }
}
DECL_HOOKv(ClockUpdate) {
#if defined(AML64)
    // Keep the original clock progression whenever real-time correction is
    // unavailable. A successful SyncClock call suppresses the game's
    // accelerated clock update for this invocation.
    if (!g_enabled || !g_syncClock || !g_game || !SyncClock())
        ClockUpdate();

    // Apply one validated native weather state directly. No intermediate
    // weather IDs, rendering hooks, shader changes, or repeated frame updates.
    // This keeps this plugin out of graphics pipelines and reduces visible
    // weather flicker when used alongside visual mods.
    if (g_enabled && g_syncWeather) {
        // The worker/cache path already mapped this exact location's WMO and
        // telemetry to a native GTA target. Do not map it again here using
        // mutable global telemetry that may belong to a later refresh.
        const uint64_t packedWeather = g_pendingWeatherCommand.exchange(
            kNoPendingWeatherCommand, std::memory_order_acq_rel);
        if (packedWeather != kNoPendingWeatherCommand) {
            const int mappedWeather = static_cast<int>(static_cast<uint32_t>(packedWeather));
            const unsigned int queuedGeneration = static_cast<unsigned int>(packedWeather >> 32);
            if (queuedGeneration != g_locationConfigGeneration.load()) {
                RTWInfo("Discarded stale queued weather target %d from an old preset/mode generation.",
                        mappedWeather);
            } else if (!g_weatherCommandReady.load()) {
                RTWError("Weather target %d skipped: verified SA Utils native weather command interface is unavailable.",
                         mappedWeather);
            } else {
                const int previous = g_lastWeatherCommandTarget.load();
                if (previous != mappedWeather) {
                    if (!sautils || !g_weatherCommandReady.load()) {
                        RTWError("Native weather target %d skipped: SA Utils command interface is unavailable.",
                                 mappedWeather);
                    } else {
                        // 01B5 is GTA's FORCE_WEATHER opcode. This submits a
                        // native weather target; the plugin does not touch any
                        // rendering, shader, or timecycle-mod files.
                        sautils->ScriptCommand(&g_forceWeatherCommand, mappedWeather);
                        g_lastWeatherCommandTarget.store(mappedWeather);
                        RTWInfo("Native weather command submitted: GTA target=%d (previous plugin command target=%d).",
                                mappedWeather, previous);
                    }
                } else {
                    RTWInfo("Native weather target %d unchanged; duplicate command skipped.",
                            mappedWeather);
                }
            }
        }
    } else {
        // A later re-enable must not assume the old weather is still active;
        // another mod or the game may have changed it while sync was disabled.
        g_lastWeatherCommandTarget.store(-1);
    }
#endif
}

void QueueCachedWeather() {
    if (!aml || !g_enabled.load() || !g_syncWeather.load()) return;
    int cachedCode = -1, cachedPrecipTenths = 0, cachedCloudCover = 50, cachedWindSpeed = 0;
    long long age = -1;

    if (g_syncMode.load() == 1) {
        double latitude = 0.0, longitude = 0.0;
        const int preset = g_activePreset.load();
        if (!GetPresetCoordinates(preset, latitude, longitude) ||
            !LoadPresetWeatherCache(preset, latitude, longitude, cachedCode,
                cachedPrecipTenths, cachedCloudCover, cachedWindSpeed, age)) {
            RTWInfo("No valid location-matched weather cache for active preset %d.", preset);
            return;
        }
    } else {
        const char* keys[] = {
            "cached_weather_code", "cached_weather_timestamp",
            "cached_weather_precip_tenths", "cached_weather_cloud_cover",
            "cached_weather_wind_speed"
        };
        int32_t values[5]{};
        if (!RTWMLSGetInts(keys, values, 5)) {
            RTWInfo("No complete Device-mode weather cache is available.");
            return;
        }

        int32_t weatherLat = 0, weatherLon = 0;
        const bool hasWeatherLat = RTWMLSGetInt("cached_weather_lat_e5", &weatherLat);
        const bool hasWeatherLon = RTWMLSGetInt("cached_weather_lon_e5", &weatherLon);
        if (hasWeatherLat != hasWeatherLon) {
            RTWInfo("Device weather cache rejected: only one coordinate tag is present.");
            return;
        }
        if (hasWeatherLat) {
            const char* geoKeys[] = {
                "rtw_device_lat_e5", "rtw_device_lon_e5",
                "rtw_device_coordinates_timestamp"
            };
            int32_t geo[3]{};
            if (!RTWMLSGetInts(geoKeys, geo, 3) ||
                weatherLat != geo[0] || weatherLon != geo[1]) {
                RTWInfo("Device weather cache rejected: cached weather and device coordinates do not match.");
                return;
            }
            const std::time_t now = std::time(nullptr);
            if (now == static_cast<std::time_t>(-1) || geo[2] <= 0 ||
                geo[2] > now || static_cast<long long>(now) - geo[2] > 7LL * 86400LL) {
                RTWInfo("Device weather cache rejected: coordinate-cache timestamp is invalid or too old.");
                return;
            }
        } else {
            // v0.19.1 and earlier did not tag Device weather cache with its
            // public-IP coordinates. Keep a recent legacy cache usable offline,
            // but explicitly mark that its original location cannot be proven.
            RTWInfo("Using recent legacy Device weather cache without coordinate tags as provisional offline fallback.");
        }

        const std::time_t now = std::time(nullptr);
        if (now == static_cast<std::time_t>(-1) || values[1] <= 0 || values[1] > now) {
            RTWInfo("Device weather cache rejected: timestamp is invalid.");
            return;
        }
        if (!rtw::IsSupportedWmoCode(values[0]) ||
            values[2] < 0 || values[2] > 10000 ||
            values[3] < 0 || values[3] > 100 ||
            values[4] < 0 || values[4] > 400) {
            RTWError("Device weather cache rejected: WMO or telemetry is outside validated ranges.");
            return;
        }
        cachedCode = values[0];
        cachedPrecipTenths = values[2];
        cachedCloudCover = values[3];
        cachedWindSpeed = values[4];
        age = static_cast<long long>(now) - values[1];
    }

    if (age < 0 || age > 24LL * 3600LL) {
        RTWInfo("Weather cache rejected: timestamp unknown, in the future, or older than 24 hours (age %lld minutes).",
                age >= 0 ? age / 60 : -1LL);
        return;
    }
    const short mapped = rtw::ToGtaWeather(cachedCode, cachedPrecipTenths / 10.0,
        cachedCloudCover, cachedWindSpeed, g_lastWeatherCommandTarget.load());
    if (mapped < 0) {
        RTWInfo("Cached WMO %d has no supported GTA mapping; cache will not be queued.", cachedCode);
        return;
    }
    const unsigned int cacheGeneration = g_locationConfigGeneration.load();
    g_lastWeatherCode.store(cachedCode);
    QueueWeatherCommand(cacheGeneration, static_cast<int>(mapped));
    if (cacheGeneration != g_locationConfigGeneration.load()) {
        ClearPendingWeatherCommandIfMatches(cacheGeneration, static_cast<int>(mapped));
        RTWInfo("Discarded cached weather target because the active preset/mode changed during queue publication.");
        return;
    }
    RTWInfo("Fresh-enough cached weather queued: source=%s, preset=%d, WMO=%d, GTA target=%d, age=%lld minutes.",
            g_syncMode.load() == 1 ? "LOCATION_PRESET" : "DEVICE",
            g_syncMode.load() == 1 ? g_activePreset.load() : 0,
            cachedCode, mapped, age / 60);
}
void OnToggleChanged(int oldValue, int newValue, void* data) {
    (void)oldValue;
    const auto setting = static_cast<ToggleSetting>(reinterpret_cast<intptr_t>(data));

    // SA Utils callbacks are expected to return values within the ranges
    // registered by AddClickableItem. Reject unexpected values rather than
    // allowing an invalid mode/preset to poison worker state or cache keys.
    if ((setting == ToggleSetting::Enable ||
         setting == ToggleSetting::SyncClock ||
         setting == ToggleSetting::SyncWeather) &&
        newValue != 0 && newValue != 1) {
        RTWError("Rejected invalid toggle callback value %d for setting %d.",
                 newValue, static_cast<int>(setting));
        return;
    }
    if (setting == ToggleSetting::SyncMode && newValue != 0 && newValue != 1) {
        RTWError("Rejected invalid SyncMode callback value %d; expected 0 or 1.",
                 newValue);
        return;
    }
    if (setting == ToggleSetting::RefreshInterval &&
        (newValue < 0 || newValue > 3)) {
        RTWError("Rejected invalid Weather Refresh Interval callback index %d; expected 0..3.",
                 newValue);
        return;
    }
    if (setting == ToggleSetting::ActivePreset && (newValue < 0 || newValue > 9)) {
        RTWError("Rejected invalid ActivePreset callback index %d; expected 0..9.",
                 newValue);
        return;
    }

    const bool enabled = (newValue != 0);

    switch (setting) {
        case ToggleSetting::Enable:
            g_syncControlGeneration.fetch_add(1);
            g_enabled = enabled;
            RTWMLSSetInt("RTWEnabled", g_enabled ? 1 : 0);
            if (enabled) {
                // The worker may already be alive but sleeping until its next
                // scheduled refresh. Re-enabling must wake it immediately.
                RequestWeatherRefresh();
            }
            if (!enabled) {
                ClearPendingWeatherCommand();
                g_lastWeatherCommandTarget.store(-1);
            }
            break;
        case ToggleSetting::SyncClock:
            g_syncControlGeneration.fetch_add(1);
            g_syncClock = enabled;
            RTWMLSSetInt("RTWSyncClock", g_syncClock ? 1 : 0);
            if (enabled && g_syncMode.load() == 1) {
                // Restore the selected preset's valid cached offset first,
                // then request an immediate online refresh if it is stale/missing.
                g_presetTimezoneReady.store(false);
                RestorePresetTimezone(g_activePreset.load());
                RequestWeatherRefresh();
            }
            break;
        case ToggleSetting::SyncWeather:
            g_syncControlGeneration.fetch_add(1);
            g_syncWeather = enabled;
            RTWMLSSetInt("RTWSyncWeather", g_syncWeather ? 1 : 0);
            if (enabled) {
                // Do not wait for the previous refresh interval after enabling.
                RequestWeatherRefresh();
            }
            if (!g_syncWeather) {
                ClearPendingWeatherCommand();
                g_lastWeatherCommandTarget.store(-1);
            }
            break;
        case ToggleSetting::SyncMode: {
            ClearPendingWeatherCommand();
            g_lastWeatherCommandTarget.store(-1);
            g_syncMode.store(newValue);
            g_locationConfigGeneration.fetch_add(1);
            if (cfg) {
                ConfigEntry* entry = cfg->Bind("SyncMode", "DEVICE", kSettings);
                if (entry) {
                    entry->SetString(newValue == 1 ? "LOCATION_PRESET" : "DEVICE");
                    delete entry;
                    cfg->Save();
                }
            }
            g_presetTimezoneReady.store(false);
            if (newValue == 1 && g_syncClock.load())
                RestorePresetTimezone(g_activePreset.load());
            RequestWeatherRefresh();
            break;
        }
        case ToggleSetting::ActivePreset: {
            ClearPendingWeatherCommand();
            g_lastWeatherCommandTarget.store(-1);
            const int preset = newValue + 1;
            g_activePreset.store(preset);
            g_locationConfigGeneration.fetch_add(1);
            if (cfg) {
                ConfigEntry* entry = cfg->Bind("ActivePreset", 1, kSettings);
                if (entry) {
                    entry->SetInt(preset);
                    delete entry;
                    cfg->Save();
                }
            }
            g_presetTimezoneReady.store(false);
            if (g_syncMode.load() == 1 && g_syncClock.load())
                RestorePresetTimezone(preset);
            RequestWeatherRefresh();
            break;
        }
        case ToggleSetting::RefreshInterval: {
            static const int intervals[] = {5, 15, 30, 60};
            const int index = (newValue >= 0 && newValue <= 3) ? newValue : 1;
            const int minutes = intervals[index];
            g_weatherRefreshIntervalMinutes.store(minutes);
            SaveConfigInt("WeatherRefreshIntervalMinutes", minutes, kSettings);
            RequestWeatherRefresh();
            break;
        }
    }

    RTWMLSSaveFile();

    if (!g_enabled || !g_syncWeather) {
        ClearPendingWeatherCommand();
        g_lastWeatherCommandTarget.store(-1);
    } else if (setting == ToggleSetting::Enable ||
               setting == ToggleSetting::SyncWeather ||
               setting == ToggleSetting::SyncMode ||
               setting == ToggleSetting::ActivePreset) {
        // Restore the cache belonging to the newly selected mode/preset before
        // the background worker fetches fresh data for that location.
        QueueCachedWeather();
        StartWeatherRefreshWorker();
    }

    if (g_enabled && (g_syncWeather ||
        (g_syncMode.load() == 1 && g_syncClock.load())))
        StartWeatherRefreshWorker();
    if (g_enabled && g_syncClock) SyncClock();
}

ON_MOD_LOAD() {
    if (logger) logger->SetTag("RealTime World");
    if (!aml) RTWError("AML interface unavailable.");
}

ON_ALL_MODS_LOAD() {
    if (logger) logger->SetTag("RealTime World");
    if (!aml) { RTWError("AML interface unavailable."); return; }
    bool expectedInitialization = false;
    if (!g_allModsInitialized.compare_exchange_strong(expectedInitialization, true)) {
        RTWInfo("Duplicate OnAllModsLoaded callback ignored.");
        return;
    }

    // Resolve the game library before opening a new file-log session.
    // AML may invoke OnAllModsLoaded while libGTASA.so is not yet available;
    // retrying that callback must not append duplicate session headers.
    g_game = aml->GetLib("libGTASA.so");
    if (!g_game) {
        g_allModsInitialized.store(false);
        RTWError("libGTASA.so not found; initialization may be retried when AML invokes the callback again.");
        return;
    }

    // Initialize file diagnostics only after the game library is present, so
    // a deferred initialization does not create duplicate log sessions.
    const bool logEnabled = cfg ? cfg->GetBool("LogEnabled", true, kSettings) : true;
    InitFileLog(logEnabled);

    RTWInfo("AML network downloads: %s; effective download timeout: %d seconds.",
        aml->IsFileDownloadsEnabled() ? "enabled" : "disabled",
        aml->GetDownloadTimeout());

    // LogPath is generated by the plugin: it always reflects the path that
    // was actually opened successfully, never a guessed candidate.
    if (g_fileLogPath[0]) {
        SaveConfigString("LogPath", g_fileLogPath, kSettings);
        if (logEnabled)
            RTWInfo("File diagnostics initialized: %s", g_fileLogPath);
        else
            RTWInfo("File logging disabled; writable log location detected: %s", g_fileLogPath);
    } else if (!logEnabled) {
        SaveConfigString("LogPath", "unavailable", kSettings);
        RTWInfo("File logging is disabled; no log file is created or written.");
    } else {
        SaveConfigString("LogPath", "unavailable", kSettings);
        RTWError("File diagnostics could not find a writable log directory.");
    }

    g_enabled = cfg ? cfg->GetBool("Enabled", true, kSettings) : true;
    g_syncClock = cfg ? cfg->GetBool("SyncClock", true, kSettings) : true;
    g_syncWeather = cfg ? cfg->GetBool("SyncWeather", true, kSettings) : true;

    int32_t stored = 0;
    if (RTWMLSGetInt("RTWEnabled", &stored)) g_enabled = (stored != 0);
    if (RTWMLSGetInt("RTWSyncClock", &stored)) g_syncClock = (stored != 0);
    if (RTWMLSGetInt("RTWSyncWeather", &stored)) g_syncWeather = (stored != 0);
    if (cfg) {
        ValidateAndRecoverConfig();
        const char* mode = cfg->GetString("SyncMode", "DEVICE", kSettings);
        g_syncMode.store(mode && std::strcmp(mode, "LOCATION_PRESET") == 0 ? 1 : 0);
        const int preset = cfg->GetInt("ActivePreset", 1, kSettings);
        if (preset >= 1 && preset <= 10) g_activePreset.store(preset);
        int refreshMinutes = cfg->GetInt("WeatherRefreshIntervalMinutes", 15, kSettings);
        if (refreshMinutes != 5 && refreshMinutes != 15 &&
            refreshMinutes != 30 && refreshMinutes != 60) {
            RTWError("Invalid weather refresh interval; recovering to 15 minutes.");
            refreshMinutes = 15;
            SaveConfigInt("WeatherRefreshIntervalMinutes", refreshMinutes, kSettings);
        }
        g_weatherRefreshIntervalMinutes.store(refreshMinutes);
    }
    if (g_syncMode.load() == 1 && g_syncClock.load())
        RestorePresetTimezone(g_activePreset.load());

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
        sautils->AddClickableItem(tab, "Sync Mode", g_syncMode.load(),
            0, 1, kSyncModes, OnToggleChanged,
            reinterpret_cast<void*>(static_cast<intptr_t>(ToggleSetting::SyncMode)));
        const char* defaultPresetNames[10] = {
            "Jakarta", "Tokyo", "Preset 3", "Preset 4", "Preset 5",
            "Preset 6", "Preset 7", "Preset 8", "Preset 9", "Preset 10"
        };
        for (int i = 0; i < 10; ++i) {
            char section[16];
            std::snprintf(section, sizeof(section), "Preset%d", i + 1);
            const char* configured = cfg
                ? cfg->GetString("Name", defaultPresetNames[i], section)
                : defaultPresetNames[i];
            const char* safeName = (configured && configured[0])
                ? configured : defaultPresetNames[i];
            std::snprintf(g_presetNameStorage[i], sizeof(g_presetNameStorage[i]),
                          "%s", safeName);
            g_presetNames[i] = g_presetNameStorage[i];
        }
        const int safePresetIndex = (g_activePreset.load() >= 1 &&
                                     g_activePreset.load() <= 10)
            ? g_activePreset.load() - 1 : 0;
        sautils->AddClickableItem(tab, "Active Location Preset", safePresetIndex,
            0, 9, g_presetNames, OnToggleChanged,
            reinterpret_cast<void*>(static_cast<intptr_t>(ToggleSetting::ActivePreset)));
        const int refreshMinutes = g_weatherRefreshIntervalMinutes.load();
        const int refreshIndex = refreshMinutes == 5 ? 0 :
                                 (refreshMinutes == 30 ? 2 :
                                 (refreshMinutes == 60 ? 3 : 1));
        sautils->AddClickableItem(tab, "Weather Refresh Interval", refreshIndex,
            0, 3, kRefreshIntervals, OnToggleChanged,
            reinterpret_cast<void*>(static_cast<intptr_t>(ToggleSetting::RefreshInterval)));
        RTWInfo("SA Utils settings tab registered.");
    } else {
        RTWError("SA Utils interface unavailable; in-game toggles were not registered.");
    }

    const bool targetGameVerified = sautils &&
        sautils->GetLoadedGame() == GTASA_2_10 &&
        sautils->GetLoadedGameLibAddress() == g_game;
    if (!targetGameVerified) {
        RTWError("Target verification failed: SA Utils must identify this exact libGTASA.so as GTA SA 2.10. Fixed-RVA clock/weather functions are disabled.");
    }

    if (g_syncWeather && g_enabled) {
        // Apply cached current weather immediately as fallback while the worker fetches online data.
        QueueCachedWeather();
    }
    if (g_enabled && (g_syncWeather ||
        (g_syncMode.load() == 1 && g_syncClock.load())))
        StartWeatherRefreshWorker();

    const uintptr_t gameLength = aml->GetLibLength("libGTASA.so");
    // Fixed RVAs are only safe when AML can report the loaded library size.
    // An unknown length is not proof that an address belongs to this build.
    const bool clockRvaInRange = targetGameVerified && gameLength > 0 &&
        kClockUpdateRva < gameLength && kClockUpdateRva + 16 <= gameLength &&
        kSetGameClockRva < gameLength && kSetGameClockRva + 16 <= gameLength;
    if (gameLength == 0)
        RTWError("libGTASA.so length is unavailable; fixed-RVA clock hook is disabled for safety.");
    const bool weatherInterfaceReady = targetGameVerified && sautils != nullptr;
    if (!weatherInterfaceReady)
        RTWError("Native weather transition is disabled because the verified SA Utils command interface is unavailable.");
    if (clockRvaInRange) {
        const bool hooked = HOOK(ClockUpdate, g_game + kClockUpdateRva);
        g_clockHookInstalled.store(hooked && ClockUpdate != nullptr);
        if (!g_clockHookInstalled.load())
            RTWError("ClockUpdate hook installation failed; clock sync is disabled to avoid unsafe direct calls.");
        else
            RTWInfo("ClockUpdate hook installed.");
    } else {
        g_clockHookInstalled.store(false);
        RTWError("ClockUpdate RVA is outside libGTASA.so; clock sync and game-thread weather application are disabled for safety.");
    }
    // Weather commands are dispatched only from the ClockUpdate game-thread
    // hook. Do not report the weather adapter ready if that hook failed.
    const bool weatherCommandReady = weatherInterfaceReady &&
        g_clockHookInstalled.load();
    g_weatherCommandReady.store(weatherCommandReady);
    if (weatherInterfaceReady && !weatherCommandReady)
        RTWError("Native weather transition is disabled because ClockUpdate hook installation failed.");
    if (g_enabled && g_syncClock && g_clockHookInstalled.load()) SyncClock();
    RTWInfo("Diagnostics: mode=%s, active preset=%d, enabled=%d, sync-time=%d, sync-weather=%d.",
        g_syncMode.load() == 1 ? "LOCATION_PRESET" : "DEVICE",
        g_activePreset.load(), g_enabled.load() ? 1 : 0,
        g_syncClock.load() ? 1 : 0, g_syncWeather.load() ? 1 : 0);
    double diagLat = 0.0, diagLon = 0.0;
    if (g_syncMode.load() == 1) {
        if (GetPresetCoordinates(g_activePreset.load(), diagLat, diagLon))
            RTWInfo("Active preset coordinates valid: %.5f, %.5f.", diagLat, diagLon);
        else
            RTWError("Active preset coordinates are invalid; sync is waiting for valid coordinates.");
    }
    RTWInfo("Loaded. Toggle controls are available in Settings > RealTime World.");
#else
    RTWError("This build only supports the verified ARM64 game binary.");
#endif
}
