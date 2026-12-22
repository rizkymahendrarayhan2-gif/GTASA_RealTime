#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstdint>
#include <atomic>
#include <chrono>

MYMODCFG(net.gtasa.realtimeworld, RealTime World, 0.1, GTASA RealTime)
NEEDGAME(com.rockstargames.gtasa)

namespace {
constexpr const char* kSettings = "Settings";
uintptr_t g_game = 0;
bool g_enabled = true, g_syncClock = true, g_syncWeather = true;
std::atomic<int> g_pendingWeather{-1};
std::chrono::steady_clock::time_point g_lastClockSync{};


#if defined(AML64)
// RVAs found in the supplied arm64 libGTASA.so symbol table.
// They are only valid for that exact game binary.
constexpr uintptr_t kSetGameClockRva = 0x04c1da0;
constexpr uintptr_t kForceWeatherNowRva = 0x06f24e8;
constexpr uintptr_t kClockUpdateRva = 0x04c20a4;
#endif
}

bool HasLocationPermission(JNIEnv* env, jobject context) {
    if (!env || !context) return false;
    jclass cls = env->GetObjectClass(context);
    if (!cls) return false;
    jmethodID check = env->GetMethodID(cls, "checkSelfPermission", "(Ljava/lang/String;)I");
    if (!check) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        return false;
    }
    const char* permissions[] = {
        "android.permission.ACCESS_FINE_LOCATION",
        "android.permission.ACCESS_COARSE_LOCATION"
    };
    bool granted = false;
    for (const char* permission : permissions) {
        jstring name = env->NewStringUTF(permission);
        jint result = env->CallIntMethod(context, check, name);
        env->DeleteLocalRef(name);
        if (env->ExceptionCheck()) { env->ExceptionClear(); break; }
        if (result == 0) { granted = true; break; }
    }
    env->DeleteLocalRef(cls);
    return granted;
}

bool GetLastKnownCoordinates(double& lat, double& lon) {
    JNIEnv* env = aml ? aml->GetJNIEnvironment() : nullptr;
    jobject context = aml ? aml->GetAppContextObject() : nullptr;
    if (!env || !context || !HasLocationPermission(env, context)) return false;

    jclass contextCls = env->GetObjectClass(context);
    jmethodID getService = env->GetMethodID(
        contextCls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    if (!getService) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(contextCls);
        return false;
    }
    jstring service = env->NewStringUTF("location");
    jobject manager = env->CallObjectMethod(context, getService, service);
    env->DeleteLocalRef(service);
    env->DeleteLocalRef(contextCls);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
    if (!manager) return false;

    jclass managerCls = env->GetObjectClass(manager);
    jmethodID lastKnown = env->GetMethodID(
        managerCls, "getLastKnownLocation",
        "(Ljava/lang/String;)Landroid/location/Location;");
    if (!lastKnown) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(managerCls);
        env->DeleteLocalRef(manager);
        return false;
    }
    const char* providers[] = {"gps", "network", "passive"};
    jobject location = nullptr;
    for (const char* provider : providers) {
        jstring name = env->NewStringUTF(provider);
        location = env->CallObjectMethod(manager, lastKnown, name);
        env->DeleteLocalRef(name);
        if (env->ExceptionCheck()) { env->ExceptionClear(); location = nullptr; }
        if (location) break;
    }
    env->DeleteLocalRef(managerCls);
    env->DeleteLocalRef(manager);
    if (!location) return false;

    jclass locCls = env->GetObjectClass(location);
    jmethodID getLat = env->GetMethodID(locCls, "getLatitude", "()D");
    jmethodID getLon = env->GetMethodID(locCls, "getLongitude", "()D");
    if (!getLat || !getLon) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(locCls);
        env->DeleteLocalRef(location);
        return false;
    }
    lat = env->CallDoubleMethod(location, getLat);
    lon = env->CallDoubleMethod(location, getLon);
    bool failed = env->ExceptionCheck();
    if (failed) env->ExceptionClear();
    env->DeleteLocalRef(locCls);
    env->DeleteLocalRef(location);
    return !failed && lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0;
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
    JNIEnv* env = aml ? aml->GetJNIEnvironment() : nullptr;
    if (!env) return false;

    jclass calendarCls = env->FindClass("java/util/Calendar");
    if (!calendarCls || env->ExceptionCheck()) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return false;
    }

    jmethodID getInstance = env->GetStaticMethodID(
        calendarCls, "getInstance", "()Ljava/util/Calendar;");
    jmethodID getValue = env->GetMethodID(calendarCls, "get", "(I)I");
    if (!getInstance || !getValue || env->ExceptionCheck()) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(calendarCls);
        return false;
    }

    jobject calendar = env->CallStaticObjectMethod(calendarCls, getInstance);
    if (env->ExceptionCheck() || !calendar) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(calendarCls);
        return false;
    }

    // java.util.Calendar fields: DAY_OF_MONTH=5, HOUR_OF_DAY=11, MINUTE=12.
    jint h = env->CallIntMethod(calendar, getValue, 11);
    jint m = env->CallIntMethod(calendar, getValue, 12);
    jint d = env->CallIntMethod(calendar, getValue, 5);
    bool failed = env->ExceptionCheck();
    if (failed) env->ExceptionClear();

    env->DeleteLocalRef(calendar);
    env->DeleteLocalRef(calendarCls);
    if (failed || h < 0 || h > 23 || m < 0 || m > 59 || d < 1 || d > 31)
        return false;

    hour = static_cast<uint8_t>(h);
    minute = static_cast<uint8_t>(m);
    day = static_cast<uint8_t>(d);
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

    using Fn = void (*)(uint8_t, uint8_t, uint8_t);
    auto setClock = reinterpret_cast<Fn>(g_game + kSetGameClockRva);
    setClock(hour, minute, day);
    logger->Info("Clock synchronized from Android local time: %02u:%02u (day %u).",
                 hour, minute, day);
#else
    if (g_syncClock) logger->Info("ARM32 clock sync skipped: function RVA is not verified.");
#endif
}

void SyncWeather() {
    if (!g_enabled || !g_syncWeather) return;
#if defined(AML64)
    double lat = 0.0, lon = 0.0;
    if (!GetLastKnownCoordinates(lat, lon)) {
        logger->Info("No permitted last-known location; weather sync skipped.");
        return;
    }
    char url[512], response[4096]{};
    std::snprintf(url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=weather_code",
        lat, lon);
    if (!aml->DownloadFileToData(url, response, sizeof(response))) {
        logger->Info("Weather download failed; check internet and AML download settings.");
        return;
    }
    int code = ReadWeatherCode(response);
    if (code < 0) { logger->Info("Weather JSON parse failed."); return; }
    g_pendingWeather.store(code);
#else
    logger->Info("ARM32 weather sync skipped: function RVA is not verified.");
#endif
}

DECL_HOOKv(ClockUpdate) {
    ClockUpdate();
#if defined(AML64)
    if (!g_enabled) return;
    const auto now = std::chrono::steady_clock::now();
    if (g_syncClock && (g_lastClockSync.time_since_epoch().count() == 0 ||
        now - g_lastClockSync >= std::chrono::seconds(2))) {
        g_lastClockSync = now;
        SyncClock();
    }
    if (g_syncWeather) {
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

ON_MOD_LOAD() {
    logger->SetTag("RealTime World");
    if (!aml) { logger->Error("AML interface unavailable."); return; }
    g_game = aml->GetLib("libGTASA.so");
    if (!g_game) { logger->Error("libGTASA.so not found."); return; }

    g_enabled = cfg->GetBool("Enabled", true, kSettings);
    g_syncClock = cfg->GetBool("SyncClock", true, kSettings);
    g_syncWeather = cfg->GetBool("SyncWeather", true, kSettings);

#if defined(AML64)
    if (g_syncWeather) {
        int32_t cached = -1;
        if (aml->MLSGetInt("cached_weather_code", &cached) && cached >= 0) {
            g_pendingWeather.store(cached);
            logger->Info("Cached offline weather loaded.");
        }
        SyncWeather();
    }
    HOOK(ClockUpdate, g_game + kClockUpdateRva);
    SyncClock();
    logger->Info("Loaded: game-loop clock sync and cached/online weather enabled."); 
#else
    logger->Error("This build only supports the verified ARM64 game binary.");
#endif
}
