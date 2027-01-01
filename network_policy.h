#pragma once
namespace rtw {
inline constexpr int RetryDelaySeconds(unsigned int failures) {
    if (failures <= 1) return 60;
    if (failures == 2) return 120;
    if (failures == 3) return 240;
    return 300;
}
} // namespace rtw
