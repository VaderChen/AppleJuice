#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace x64arm::rtpatch {
using UV = std::array<double, 2>;
// 同時計算基底函數及其兩個偏導數，切線與法線沿用位置相同的控制點。
struct Weight {
    double value{}, du{}, dv{};
};
inline Weight operator+(Weight a, Weight b) { return {a.value + b.value, a.du + b.du, a.dv + b.dv}; }
inline Weight operator-(Weight a, Weight b) { return {a.value - b.value, a.du - b.du, a.dv - b.dv}; }
inline Weight operator*(Weight a, Weight b) {
    return {a.value * b.value, a.du * b.value + a.value * b.du, a.dv * b.value + a.value * b.dv};
}
inline Weight operator*(double a, Weight b) { return {a * b.value, a * b.du, a * b.dv}; }
struct Axis {
    unsigned start{};
    std::array<Weight, 6> coeff{};
};
inline Axis axis(Weight parameter, unsigned basis, unsigned degree, unsigned controls) {
    Axis a;
    const Weight one{1};
    const unsigned spans = controls - degree;
    Weight k = double(spans) * parameter;
    a.start = std::min(static_cast<unsigned>(k.value), spans - 1);
    k.value -= a.start;
    if (basis == 2) {
        auto square = k * k, cube = k * square;
        a.coeff[0] = -.5 * (k - 2 * square + cube);
        a.coeff[1] = one - 2.5 * square + 1.5 * cube;
        a.coeff[2] = .5 * k + 2 * square - 1.5 * cube;
        a.coeff[3] = .5 * (cube - square);
    } else {
        a.coeff[0] = one;
        for (unsigned r = 1; r <= degree; ++r) {
            Weight saved{};
            for (unsigned j = 0; j < r; ++j) {
                const auto previous = a.coeff[j];
                if (basis == 0) {
                    a.coeff[j] = saved + (one - k) * previous;
                    saved = k * previous;
                } else {
                    auto step = (1. / r) * previous;
                    a.coeff[j] = saved + (Weight{double(j + 1)} - k) * step;
                    saved = (k + Weight{double(r - j - 1)}) * step;
                }
            }
            a.coeff[r] = saved;
        }
    }
    return a;
}

struct Surface {
    bool tri{};
    unsigned basis{}, degree{}, width{}, height{}, stride{};
    std::uint64_t first{};
    template <class Emit> void weights(UV uv, Emit emit) const {
        Weight u{uv[0], 1, 0}, v{uv[1], 0, 1};
        if (tri) {
            const Weight w = Weight{1} - u - v;
            std::array<Weight, 6> pu{}, pv{}, pw{};
            pu[0] = pv[0] = pw[0] = Weight{1};
            for (unsigned i = 1; i <= degree; ++i) {
                pu[i] = pu[i - 1] * u;
                pv[i] = pv[i - 1] * v;
                pw[i] = pw[i - 1] * w;
            }
            constexpr unsigned factorial[]{1, 1, 2, 6, 24, 120};
            unsigned index = 0;
            for (unsigned row = 0; row <= degree; ++row)
                for (unsigned x = 0; x <= row; ++x) {
                    unsigned y = row - x, z = degree - row;
                    const double coeff =
                        double(factorial[degree]) / (factorial[x] * factorial[y] * factorial[z]);
                    emit(first + index++, coeff * pu[x] * pv[y] * pw[z]);
                }
        } else {
            const auto a = axis(u, basis, degree, width), b = axis(v, basis, degree, height);
            for (unsigned y = 0; y <= degree; ++y)
                for (unsigned x = 0; x <= degree; ++x)
                    emit(first + std::uint64_t(b.start + y) * stride + a.start + x, a.coeff[x] * b.coeff[y]);
        }
    }
};
}
