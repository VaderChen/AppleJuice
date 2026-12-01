#pragma once
#include <cstdint>
#include <optional>

namespace x64arm {
struct AdapterClockCalibration {
    std::uint64_t gpu_frequency, gpu_counter, host_qpc;
};
// GPU 計數器的單位為裝置 tick，宿主 QPC 與 Windows 的 100 ns 時間軸相同。
std::optional<AdapterClockCalibration> adapter_clock_calibration();
}
