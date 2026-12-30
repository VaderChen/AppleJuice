#pragma once
#include "app_provider_modules.hpp"
#include <array>
#include <optional>

namespace x64arm {
struct XessState {
    struct Context {
        std::uint64_t device{},history{};bool initialized{},built{},legacy_factors{};
        std::uint32_t width{},height{},flags{};std::array<std::uint8_t,72> parameters{};
        float jitter_x{1},jitter_y{1},velocity_x{1},velocity_y{1},exposure_multiplier{1},max_responsive_mask{0.8F};
    };
    std::map<std::uint64_t,Context> contexts;std::uint64_t next_history{1};
    std::optional<std::array<std::uint16_t,4>> version; // 應用程式隨附版本；決定回報值與預設倍率。
    AppProviderModules own; // 自帶元件：Vulkan、D3D11 與非公開入口由它處理。
};
}
