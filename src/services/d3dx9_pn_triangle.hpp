#pragma once
#include <array>
#include <cmath>

namespace x64arm::rtpatch {
// PN 三角形的有向邊由端點切平面決定，兩側曲面沿共用邊取相同位置。
struct PnTriangle {
    using Point = std::array<float, 4>;
    std::array<Point, 3> points, normals;
    Point edge[3][3]{}, normal_edge[3][3]{}, center{};
    static float dot(const Point &a, const Point &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    static Point unit(Point p) {
        const auto n = std::sqrt(dot(p, p));
        if (n > 0)
            for (unsigned c = 0; c < 3; ++c)
                p[c] /= n;
        return p;
    }
    PnTriangle(std::array<Point, 3> p, std::array<Point, 3> n) : points(p), normals(n) {
        for (auto &v : normals)
            v = unit(v);
        for (unsigned a = 0; a < 3; ++a)
            for (unsigned b = 0; b < 3; ++b)
                if (a != b) {
                    Point delta{}, sum{};
                    for (unsigned c = 0; c < 3; ++c) {
                        delta[c] = p[b][c] - p[a][c];
                        sum[c] = normals[a][c] + normals[b][c];
                    }
                    const auto projection = dot(delta, normals[a]), length = dot(delta, delta);
                    const auto correction = length > 0 ? 2 * dot(delta, sum) / length : 0;
                    for (unsigned c = 0; c < 3; ++c) {
                        edge[a][b][c] = (2 * p[a][c] + p[b][c] - projection * normals[a][c]) / 3;
                        center[c] += edge[a][b][c] / 6;
                        normal_edge[a][b][c] = sum[c] - correction * delta[c];
                    }
                    normal_edge[a][b] = unit(normal_edge[a][b]);
                }
        for (unsigned c = 0; c < 3; ++c)
            center[c] = 1.5F * center[c] - (p[0][c] + p[1][c] + p[2][c]) / 6;
    }
    Point position(const std::array<float, 3> &w) const {
        Point out{0, 0, 0, 1};
        for (unsigned c = 0; c < 3; ++c) {
            out[c] = 6 * w[0] * w[1] * w[2] * center[c];
            for (unsigned a = 0; a < 3; ++a) {
                out[c] += w[a] * w[a] * w[a] * points[a][c];
                for (unsigned b = 0; b < 3; ++b)
                    if (a != b)
                        out[c] += 3 * w[a] * w[a] * w[b] * edge[a][b][c];
            }
        }
        return out;
    }
    Point normal(const std::array<float, 3> &w, bool quadratic) const {
        Point out{};
        for (unsigned c = 0; c < 3; ++c)
            for (unsigned a = 0; a < 3; ++a) {
                out[c] += (quadratic ? w[a] * w[a] : w[a]) * normals[a][c];
                if (quadratic)
                    for (unsigned b = a + 1; b < 3; ++b)
                        out[c] += 2 * w[a] * w[b] * normal_edge[a][b][c];
            }
        return unit(out);
    }
};
} // namespace x64arm::rtpatch
