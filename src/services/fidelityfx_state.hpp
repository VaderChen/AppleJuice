#pragma once
#include "app_provider_modules.hpp"

namespace x64arm {
struct FidelityFxState {
    struct Context {
        std::uint64_t device{},history{};std::uint32_t flags{},max_render_width{},max_render_height{},max_upscale_width{},max_upscale_height{};
    };
    std::map<std::uint64_t,Context> contexts;std::uint64_t next_history{1ULL<<40};std::uint64_t version_name{};
    AppProviderModules own; // 自帶元件：交換鏈、畫面生成等不屬於升頻的工作由它處理。
};
}
