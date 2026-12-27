#include "weather_mapping.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <initializer_list>

int main() {
    using rtw::IsSupportedWmoCode;
    using rtw::ToGtaWeather;

    // Every supported WMO family has an explicit native fallback.
    for (int code : {0, 1, 2}) assert(ToGtaWeather(code, 0, 0, 0, 1) == 1);
    for (int code : {3, 56, 57, 71, 73, 75, 77, 85, 86})
        assert(ToGtaWeather(code, 0, 50, 0, 1) == 4);
    for (int code : {45, 48}) assert(ToGtaWeather(code, 0, 100, 0, 1) == 9);
    for (int code : {61, 63, 65, 66, 67, 80, 81, 82, 95, 96, 97, 98, 99})
        assert(ToGtaWeather(code, 0, 100, 0, 1) == 8);

    // Light drizzle uses a low hysteresis threshold; moderate/dense
    // drizzle is treated as rainy even when the measured amount is tiny.
    assert(ToGtaWeather(51, 0.04, 100, 0, 4) == 4);
    assert(ToGtaWeather(51, 0.05, 100, 0, 4) == 8);
    assert(ToGtaWeather(51, 0.02, 100, 0, 8) == 8);
    assert(ToGtaWeather(51, 0.01, 100, 0, 8) == 4);
    assert(ToGtaWeather(53, 0.10, 100, 0, 4) == 8);
    assert(ToGtaWeather(55, 0.00, 100, 0, 4) == 8);

    // Partly-cloudy hysteresis.
    assert(ToGtaWeather(2, 0, 54, 0, 1) == 1);
    assert(ToGtaWeather(2, 0, 55, 0, 1) == 4);
    assert(ToGtaWeather(2, 0, 35, 0, 4) == 4);
    assert(ToGtaWeather(2, 0, 34, 0, 4) == 1);

    // Clear-sky contradictions do not create a rain target.
    assert(ToGtaWeather(0, 0.5, 20, 0, 1) == 4);
    assert(ToGtaWeather(3, 0, 0, 0, 1) == 4);

    // Unknown codes and invalid telemetry are rejected, not coerced.
    assert(!IsSupportedWmoCode(4));
    assert(!IsSupportedWmoCode(94));
    assert(ToGtaWeather(94, 0, 0, 0, 1) == -1);
    assert(ToGtaWeather(61, -0.1, 50, 0, 1) == -1);
    assert(ToGtaWeather(61, 0, 101, 0, 1) == -1);
    assert(ToGtaWeather(61, 0, 50, 401, 1) == -1);
    assert(ToGtaWeather(61, NAN, 50, 0, 1) == -1);

    std::cout << "weather mapping tests passed\n";
    return 0;
}
