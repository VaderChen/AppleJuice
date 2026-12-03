#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace x64arm::mui_packages {

constexpr std::uint32_t full = 0x01, installed = 0x20, licensed = 0x40;

// 同一語言可以在不同套件的後援路徑出現，各路徑保有自己的後援順序。
struct Language {
    std::u16string_view name;
    std::u16string_view id;
    std::uint32_t attributes;
    std::span<const Language> fallbacks;
};

// 客體系統隨附的 UI 資源。ICU 的地區資料與應用程式自帶的 .mui 檔不會安裝系統語言套件。
inline constexpr std::array packages{Language{u"en-US", u"0409", full | installed | licensed, {}}};

constexpr char16_t lowercase(char16_t value) {
    return value >= u'A' && value <= u'Z' ? static_cast<char16_t>(value + 32) : value;
}

constexpr const Language* find(std::span<const Language> candidates, std::u16string_view text, bool id) {
    for (const auto& candidate : candidates) {
        if (std::ranges::equal(text, id ? candidate.id : candidate.name, {}, lowercase, lowercase))
            return &candidate;
    }
    return nullptr;
}

} // namespace x64arm::mui_packages
