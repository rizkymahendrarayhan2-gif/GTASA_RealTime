#pragma once

#include <cmath>

namespace rtw {

// Open-Meteo WMO present-weather codes supported by this plugin's explicit
// native GTA SA mapping. Unknown codes must never silently become clear weather.
inline constexpr bool IsSupportedWmoCode(int code) {
    switch (code) {
        case 0: case 1: case 2: case 3:
        case 45: case 48:
        case 51: case 53: case 55: case 56: case 57:
        case 61: case 63: case 65: case 66: case 67:
        case 71: case 73: case 75: case 77:
        case 80: case 81: case 82: case 85: case 86:
        case 95: case 96: case 97: case 98: case 99:
            return true;
        default:
            return false;
    }
}

// Map current-condition WMO and validated telemetry to the broad native
// weather profiles available in GTA SA. This function has no game/AML calls,
// so it can be exhaustively tested on the host before the Android build.
inline short ToGtaWeather(int code, double precipitationMm,
                          double cloudCoverPercent, double windSpeedKmh,
                          int previousTarget) {
    if (!IsSupportedWmoCode(code) ||
        !std::isfinite(precipitationMm) ||
        !std::isfinite(cloudCoverPercent) ||
        !std::isfinite(windSpeedKmh) ||
        precipitationMm < 0.0 || precipitationMm > 1000.0 ||
        cloudCoverPercent < 0.0 || cloudCoverPercent > 100.0 ||
        windSpeedKmh < 0.0 || windSpeedKmh > 400.0) {
        return -1;
    }

    const bool wasRainy = previousTarget == 8;
    (void)windSpeedKmh; // No native GTA profile represents wind intensity.

    if (code == 45 || code == 48) return 9;
    if (code >= 95 && code <= 99) return 8;

    if (code == 56 || code == 57) return 4;
    if (code == 66 || code == 67) return 8;

    if (code == 51) {
        // Light drizzle needs a small measured precipitation signal to enter
        // Rainy, but releases quickly once the signal disappears. Moderate and
        // dense drizzle (53/55) are explicit wet conditions and map to Rainy.
        const double threshold = wasRainy ? 0.02 : 0.05;
        return precipitationMm >= threshold ? 8 : 4;
    }
    if (code == 53 || code == 55) return 8;

    if ((code >= 61 && code <= 65) ||
        (code >= 80 && code <= 82)) return 8;

    if ((code >= 71 && code <= 77) || code == 85 || code == 86)
        return 4;

    if (code == 3) return 4;

    // Clear/mostly-clear/partly-cloudy conditions use asymmetric thresholds
    // to prevent rapid Sunny <-> Cloudy oscillation.
    const bool wasCloudy = previousTarget == 4;
    const double enterCloudy =
        code == 0 ? 85.0 : (code == 1 ? 70.0 : 55.0);
    const double leaveCloudy =
        code == 0 ? 65.0 : (code == 1 ? 50.0 : 35.0);
    const double threshold = wasCloudy ? leaveCloudy : enterCloudy;

    // Contradictory precipitation telemetry never fabricates rain for a
    // clear-sky WMO code; cloudy is the conservative fallback.
    return (cloudCoverPercent >= threshold || precipitationMm >= 0.30)
        ? 4 : 1;
}

} // namespace rtw
