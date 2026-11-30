#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "d3dx9_patch_layout.h"
#include "d3dx9_patch_basis.hpp"
#include <stdexcept>
#include <vector>

namespace x64arm::rtpatch {
using Face = std::array<unsigned, 3>;
using Layout = D3dxPatchLayout;
inline Layout layout(bool tri, const std::array<float, 4> &factors) {
    Layout l{};
    if (!d3dx_patch_layout(tri ? 3U : 4U, factors.data(), &l))
        throw std::invalid_argument("無效的曲面細分數");
    return l;
}

struct Topology {
    std::vector<UV> uv;
    std::vector<Face> faces;
};
inline Topology topology(const Layout &l) {
    Topology t;
    t.uv.reserve(l.vertices);
    t.faces.reserve(l.faces);
    const bool tri = l.sides == 3;
    if (l.edges[0] == l.edges[2] && l.edges[1] == (tri ? l.edges[0] : l.edges[3])) {
        for (unsigned y = 0; y <= l.height; ++y) {
            const auto row = static_cast<unsigned>(t.uv.size());
            const unsigned columns = tri ? l.width - y : l.width;
            for (unsigned x = 0; x <= columns; ++x)
                t.uv.push_back({double(x) / l.width, double(y) / l.height});
            if (y == l.height)
                break;
            for (unsigned x = 0; x < columns; ++x) {
                const unsigned a = row + x, b = a + columns + 1;
                t.faces.push_back({a, a + 1, b});
                if (!tri || x + 1 < columns)
                    t.faces.push_back({a + 1, b + 1, b});
            }
        }
        return t;
    }
    const std::array<UV, 4> corners{{{0, 0}, {1, 0}, {tri ? 0. : 1., 1}, {0, 1}}};
    std::array<std::vector<unsigned>, 4> edges, inner;
    for (unsigned s = 0; s < l.sides; ++s) {
        const auto a = corners[s], b = corners[(s + 1) % l.sides];
        for (unsigned j = 0; j < l.edges[s]; ++j) {
            const double f = double(j) / l.edges[s];
            edges[s].push_back(static_cast<unsigned>(t.uv.size()));
            t.uv.push_back({a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f});
        }
    }
    for (unsigned s = 0; s < l.sides; ++s)
        edges[s].push_back(edges[(s + 1) % l.sides].front());
    // 以兩側的相對進度銜接不同段數，兩個相鄰曲面可共用完全相同的邊界採樣。
    const auto strip = [&](const auto &outer, const auto &inside) {
        std::size_t i = 0, j = 0, n = outer.size() - 1, m = inside.size() - 1;
        while (i < n || j < m) {
            if (j == m || (i < n && (i + 1) * m <= (j + 1) * n)) {
                t.faces.push_back({outer[i], outer[i + 1], inside[j]});
                ++i;
            } else {
                t.faces.push_back({outer[i], inside[j + 1], inside[j]});
                ++j;
            }
        }
    };
    if (!tri && (l.width == 1 || l.height == 1)) {
        const unsigned side = l.height == 1 ? 0 : 1;
        auto opposite = edges[side + 2];
        std::reverse(opposite.begin(), opposite.end());
        strip(edges[side], opposite);
        return t;
    }
    if (tri && l.width < 3) {
        t.faces.push_back({edges[0][0], edges[1][0], edges[2][0]});
        for (const auto &edge : edges)
            if (edge.size() == 3) {
                for (auto &f : t.faces) {
                    unsigned k = 0;
                    while (k < 3 && (f[k] != edge.front() || f[(k + 1) % 3] != edge.back()))
                        ++k;
                    if (k == 3)
                        continue;
                    const unsigned third = f[(k + 2) % 3];
                    f = {edge[0], edge[1], third};
                    t.faces.push_back({edge[1], edge[2], third});
                    break;
                }
            }
        return t;
    }
    const unsigned w = tri ? l.width - 3 : l.width - 2, h = tri ? w : l.height - 2;
    std::vector<unsigned> rows(h + 1);
    for (unsigned y = 0; y <= h; ++y) {
        rows[y] = static_cast<unsigned>(t.uv.size());
        for (unsigned x = 0; x <= (tri ? w - y : w); ++x)
            t.uv.push_back({double(x + 1) / l.width, double(y + 1) / l.height});
    }
    const auto id = [&](unsigned x, unsigned y) { return rows[y] + x; };
    for (unsigned y = 0; y < h; ++y) {
        const unsigned limit = tri ? w - y : w;
        for (unsigned x = 0; x < limit; ++x) {
            t.faces.push_back({id(x, y), id(x + 1, y), id(x, y + 1)});
            if (!tri || x + 1 < limit)
                t.faces.push_back({id(x + 1, y), id(x + 1, y + 1), id(x, y + 1)});
        }
    }
    for (unsigned x = 0; x <= w; ++x)
        inner[0].push_back(id(x, 0));
    for (unsigned y = 0; y <= h; ++y)
        inner[1].push_back(id(tri ? w - y : w, y));
    if (!tri)
        for (unsigned x = 0; x <= w; ++x)
            inner[2].push_back(id(w - x, h));
    for (unsigned y = 0; y <= h; ++y)
        inner[l.sides - 1].push_back(id(0, h - y));
    for (unsigned s = 0; s < l.sides; ++s)
        strip(edges[s], inner[s]);
    return t;
}

inline void encode(std::uint8_t *dst, unsigned type, std::array<double, 4> sample) {
    if (type <= 3) {
        for (unsigned i = 0; i <= type; ++i) {
            float v = static_cast<float>(sample[i]);
            std::memcpy(dst + i * 4, &v, 4);
        }
        return;
    }
    if (type == 15 || type == 16) {
        for (unsigned i = 0; i < (type == 15 ? 2U : 4U); ++i) {
            const _Float16 v = static_cast<_Float16>(sample[i]);
            std::memcpy(dst + i * 2, &v, 2);
        }
        return;
    }
    if (type == 4)
        std::swap(sample[0], sample[2]);
    const auto quantize = [&](unsigned i, double scale, int low, int high) {
        if (!std::isfinite(sample[i]))
            throw std::invalid_argument("無效的曲面頂點分量");
        return static_cast<int>(std::lround(std::clamp(sample[i] * scale, double(low), double(high))));
    };
    if (type == 4 || type == 5 || type == 8) {
        for (unsigned i = 0; i < 4; ++i)
            dst[i] = static_cast<std::uint8_t>(quantize(i, type == 5 ? 1 : 255, 0, 255));
    } else if (type == 13 || type == 14) {
        unsigned packed = 0;
        for (unsigned i = 0; i < 3; ++i) {
            const int value = type == 13 ? quantize(i, 1, 0, 1023) : quantize(i, 511, -511, 511);
            packed |= (static_cast<unsigned>(value) & 1023) << (10 * i);
        }
        std::memcpy(dst, &packed, 4);
    } else {
        const unsigned n = (type == 6 || type == 9 || type == 11) ? 2 : 4;
        const bool signed_normal = type == 9 || type == 10, unorm = type == 11 || type == 12;
        for (unsigned i = 0; i < n; ++i) {
            const auto v = static_cast<std::uint16_t>(quantize(i,
                                                               unorm           ? 65535
                                                               : signed_normal ? 32767
                                                                               : 1,
                                                               unorm           ? 0
                                                               : signed_normal ? -32767
                                                                               : -32768,
                                                               unorm ? 65535 : 32767));
            std::memcpy(dst + i * 2, &v, 2);
        }
    }
}

}
