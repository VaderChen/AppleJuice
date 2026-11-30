#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace x64arm::d3dx9_teapot {
using Vector = std::array<float, 4>;
struct Mesh {
    std::vector<Vector> positions, normals;
    std::vector<unsigned> indices;
};
struct Patch {
    unsigned surface;
    bool mirror_x;
    std::array<unsigned, 16> controls;
};
#include "d3dx9_teapot_data.inc"

inline Mesh tessellate() {
    constexpr int segments = 6;
    constexpr double scale =
        1.0 / (1000000.0 * segments * segments * segments * segments * segments * segments);
    struct Basis {
        std::array<int, 4> value, derivative;
    };
    std::array<Basis, segments + 1> basis;
    for (int t = 0; t <= segments; ++t) {
        const int s = segments - t;
        basis[static_cast<unsigned>(t)] = {{s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t},
                    {-3 * s * s, 3 * s * s - 6 * s * t, 6 * s * t - 3 * t * t, 3 * t * t}};
    }

    Mesh mesh;
    // 同一部分相鄰曲面的 Bernstein 分子相同。把手和壺身偶然重合的點仍各自保有法線。
    std::map<std::array<std::int64_t, 4>, unsigned> vertices;
    for (const auto &patch : patches) {
        for (int sx : {1, -1}) {
            if (sx < 0 && !patch.mirror_x)
                continue;
            for (int sz : {1, -1}) {
                const std::array<int, 3> reflection{sx, 1, sz};
                unsigned grid[segments + 1][segments + 1];
                for (unsigned v = 0; v <= segments; ++v)
                    for (unsigned u = 0; u <= segments; ++u) {
                        std::array<std::int64_t, 4> key{0, 0, 0, patch.surface};
                        std::array<double, 3> du{}, dv{};
                        for (unsigned row = 0; row < 4; ++row)
                            for (unsigned col = 0; col < 4; ++col) {
                                const auto &point = controls[patch.controls[row * 4 + col]];
                                const int w = basis[v].value[row] * basis[u].value[col];
                                const int wu = basis[v].value[row] * basis[u].derivative[col];
                                const int wv = basis[v].derivative[row] * basis[u].value[col];
                                for (unsigned axis = 0; axis < 3; ++axis) {
                                    const std::int64_t p = point[axis] * reflection[axis];
                                    key[axis] += p * w;
                                    du[axis] += static_cast<double>(p * wu);
                                    dv[axis] += static_cast<double>(p * wv);
                                }
                            }
                        auto [entry, added] =
                            vertices.try_emplace(key, static_cast<unsigned>(mesh.positions.size()));
                        const auto index = grid[v][u] = entry->second;
                        if (added) {
                            mesh.positions.push_back(
                                {float(key[0] * scale), float(key[1] * scale), float(key[2] * scale), 0});
                            mesh.normals.push_back({});
                        }
                        std::array<double, 3> n{dv[1] * du[2] - dv[2] * du[1], dv[2] * du[0] - dv[0] * du[2],
                                                dv[0] * du[1] - dv[1] * du[0]};
                        const auto length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                        if (length > 0) {
                            for (unsigned axis = 0; axis < 3; ++axis)
                                mesh.normals[index][axis] += float(n[axis] * (sx * sz) / length);
                        } else
                            mesh.normals[index][1] += key[1] > 0 ? 1.F : -1.F;
                    }
                const auto face = [&](unsigned a, unsigned b, unsigned c) {
                    if (a == b || b == c || c == a)
                        return;
                    if (sx != sz)
                        std::swap(b, c);
                    mesh.indices.insert(mesh.indices.end(), {a, b, c});
                };
                for (unsigned v = 0; v < segments; ++v)
                    for (unsigned u = 0; u < segments; ++u) {
                        const auto a = grid[v][u], b = grid[v + 1][u], c = grid[v + 1][u + 1],
                                   d = grid[v][u + 1];
                        face(a, b, c);
                        face(a, c, d);
                    }
            }
        }
    }
    for (auto &n : mesh.normals) {
        const auto length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (unsigned k = 0; k < 3; ++k)
            n[k] /= length;
    }
    return mesh;
}
inline const Mesh &geometry() {
    static const Mesh mesh = tessellate();
    return mesh;
}
}
