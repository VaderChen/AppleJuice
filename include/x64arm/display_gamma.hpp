#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <new>
#include <span>
#include <utility>
#include <vector>

namespace x64arm {
using DisplayGammaRamp = std::array<std::uint16_t, 3 * 256>;
struct DisplayGammaAdjustment {
    std::array<float, 3> scale{1, 1, 1}, offset{};
    bool valid() const {
        for (unsigned c = 0; c < 3; ++c)
            if (!std::isfinite(scale[c]) || !std::isfinite(offset[c])) return false;
        return true;
    }
};
// 本配接器公布 256 個等距控制點。DXGI 的 RGB 交錯排列，顯示表則分成三個色頻。
template<class ReadFloat>
DisplayGammaRamp dxgi_display_gamma(ReadFloat read) {
    DisplayGammaRamp ramp;
    for (unsigned c = 0; c < 3; ++c) {
        const float scale = read(4 * c), offset = read(12 + 4 * c);
        for (unsigned i = 0; i < 256; ++i) {
            const float value = read(24 + 12 * i + 4 * c) * scale + offset;
            ramp[c * 256 + i] = std::isfinite(value)
                ? static_cast<std::uint16_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f)) : 0;
        }
    }
    return ramp;
}
// 每個顯示器保留完整解析度的校正表。重複調整以最後指定的基礎曲線計算。
class DisplayGammaState {
    std::vector<float> original_, base_, applied_;
public:
    enum class Change { replace, adjust, reset };
    template<class Read, class Write>
    bool change(Change action, std::span<const float> replacement, const DisplayGammaAdjustment& adjust, Read read, Write write) {
        if (!adjust.valid()) return false;
        auto before = read();
        if (before.empty() || before.size() % 3 != 0) return false;
        const bool owned = !applied_.empty() && before == applied_;
        if (action == Change::reset) {
            if (owned && before != original_ && !write(original_)) return false;
            original_.clear(); base_.clear(); applied_.clear();
            return true;
        }
        auto base = action == Change::replace ? std::vector<float>(replacement.begin(), replacement.end())
                                              : owned ? base_ : before;
        if (base.empty() || base.size() % 3 != 0) return false;
        auto values = base;
        if (action == Change::adjust) {
            const auto samples = base.size() / 3;
            for (unsigned c = 0; c < 3; ++c)
                for (std::size_t i = c * samples; i < (c + 1) * samples; ++i) {
                    const double value = static_cast<double>(base[i]) * adjust.scale[c] + adjust.offset[c];
                    values[i] = static_cast<float>(std::clamp(value, 0.0, 1.0));
                }
        }
        if (values != before && !write(values)) return false;
        try {
            auto actual = read();
            if (!actual.empty() && actual.size() % 3 == 0) {
                if (!owned) original_ = std::move(before);
                base_ = std::move(base); applied_ = std::move(actual);
                return true;
            }
        } catch (const std::bad_alloc&) {}
        if (values != before) (void)write(before);
        return false;
    }
};
}
