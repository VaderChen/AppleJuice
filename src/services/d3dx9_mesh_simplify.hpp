#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace x64arm::mesh_simplify {
using Point = std::array<double, 3>;
using Face = std::array<unsigned, 3>;
using Edge = std::pair<unsigned, unsigned>;
struct Input {
    std::vector<Point> positions;
    std::vector<Face> faces;
    std::vector<unsigned> materials, adjacency;
    std::vector<double> features, vertex_weights;
    double position_weight{1}, boundary_weight{1};
};
struct Result {
    std::vector<unsigned> vertices, faces, indices;
};
inline Point subtract(Point a, const Point &b) {
    for (unsigned k = 0; k < 3; ++k)
        a[k] -= b[k];
    return a;
}
inline double dot(const Point &a, const Point &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline Point cross(const Point &a, const Point &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
// 累積原三角面及邊界平面的平方距離，收合後仍保留已移除曲面的誤差。
struct Quadric {
    std::array<double, 10> values{};
    void plane(Point normal, const Point &point, double weight) {
        const double length = std::sqrt(dot(normal, normal));
        if (length == 0 || weight == 0)
            return;
        for (auto &x : normal)
            x /= length;
        const std::array<double, 4> p{normal[0], normal[1], normal[2], -dot(normal, point)};
        unsigned k = 0;
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned j = i; j < 4; ++j)
                values[k++] += weight * p[i] * p[j];
    }
    double error(const Point &point) const {
        const std::array<double, 4> p{point[0], point[1], point[2], 1};
        double e = 0;
        unsigned k = 0;
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned j = i; j < 4; ++j)
                e += values[k++] * p[i] * p[j] * (i == j ? 1 : 2);
        return std::max(0.0, e);
    }
};
// 收合前後，接縫每一側的材質都必須保有該邊。
inline bool preserves_seams(const std::set<Edge> &seams, const std::vector<Face> &faces,
                            const std::vector<unsigned> &materials, const std::vector<unsigned> &incident,
                            unsigned from, unsigned to) {
    if (seams.empty())
        return true;
    std::map<std::tuple<unsigned, unsigned, unsigned>, int> change;
    const auto record = [&](const Face &face, unsigned material, int increment) {
        for (unsigned k = 0; k < 3; ++k) {
            const Edge edge = std::minmax(face[k], face[(k + 1) % 3]);
            if (seams.contains(edge))
                change[{edge.first, edge.second, material}] += increment;
        }
    };
    for (auto f : incident) {
        Face t = faces[f];
        record(t, materials[f], -1);
        if (std::find(t.begin(), t.end(), to) == t.end()) {
            std::replace(t.begin(), t.end(), from, to);
            record(t, materials[f], 1);
        }
    }
    return std::all_of(change.begin(), change.end(), [](const auto &item) { return item.second == 0; });
}
struct Collapse {
    unsigned from, to, remaining_faces;
    double error;
};
inline std::uint32_t reduce(const Input &in, unsigned minimum, bool by_face, Result &out,
                            std::vector<Collapse> *history = nullptr) {
    constexpr std::uint32_t bad = 0x88760b59U;
    const auto nv = in.positions.size(), nf = in.faces.size();
    if (!nv || !nf || in.materials.size() != nf || in.adjacency.size() != nf * 3 ||
        (!in.vertex_weights.empty() && in.vertex_weights.size() != nv) || in.features.size() % nv)
        return bad;
    const auto dimensions = in.features.size() / nv;
    auto faces = in.faces;
    std::vector<Quadric> quadrics(nv);
    std::vector<bool> pinned(nv), used(nv);
    std::set<Edge> seams;
    std::map<std::pair<Point, Point>, Edge> open_edges;
    const auto protect = [&](unsigned a, unsigned b) {
        pinned[a] = pinned[b] = true;
        seams.emplace(std::minmax(a, b));
    };
    for (unsigned f = 0; f < nf; ++f) {
        const auto &tri = faces[f];
        for (auto v : tri) {
            if (v >= nv)
                return bad;
            used[v] = true;
        }
        if (tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2])
            return bad;
        const auto normal = cross(subtract(in.positions[tri[1]], in.positions[tri[0]]),
                                  subtract(in.positions[tri[2]], in.positions[tri[0]]));
        if (dot(normal, normal) == 0)
            return bad;
        for (auto v : tri)
            quadrics[v].plane(normal, in.positions[v], in.position_weight);
        for (unsigned j = 0; j < 3; ++j) {
            const auto a = tri[j], b = tri[(j + 1) % 3], neighbor = in.adjacency[f * 3 + j];
            if (neighbor == UINT32_MAX) {
                const auto key = std::minmax(in.positions[a], in.positions[b]);
                const auto [it, added] = open_edges.try_emplace(key, std::minmax(a, b));
                if (!added) {
                    protect(a, b);
                    protect(it->second.first, it->second.second);
                }
                auto wall = cross(normal, subtract(in.positions[b], in.positions[a]));
                for (auto v : {a, b})
                    quadrics[v].plane(wall, in.positions[a], in.boundary_weight);
            } else {
                if (neighbor >= nf || neighbor == f)
                    return bad;
                unsigned k = 0;
                while (k < 3 && in.adjacency[neighbor * 3 + k] != f)
                    ++k;
                if (k == 3)
                    return bad;
                // 材質界面和沿 UV／法線拆點的接縫保有獨立的頂點資料。
                if (in.materials[f] != in.materials[neighbor] || faces[neighbor][k] != b ||
                    faces[neighbor][(k + 1) % 3] != a)
                    protect(a, b);
            }
        }
    }
    std::size_t remaining_faces = nf,
                remaining_vertices = static_cast<std::size_t>(std::count(used.begin(), used.end(), true));
    if (history) {
        history->clear();
        // 孤立頂點先按逆序移除，仍保留目標頂點數所需的數量。
        auto available=nv;
        for (auto v=nv; v && (by_face || available>minimum); --v) {
            if (!used[v-1] && (!by_face || nf>minimum)) {
                history->push_back({static_cast<unsigned>(v-1), UINT32_MAX, static_cast<unsigned>(nf), 0.0});
                --available;
            }
        }
    }
    const auto count = [&] { return by_face ? remaining_faces : remaining_vertices; };
    while (count() > minimum) {
        std::vector<std::vector<unsigned>> incident(nv);
        struct Side {
            unsigned count{};
        };
        std::map<Edge, Side> edges;
        for (unsigned f = 0; f < nf; ++f)
            if (faces[f][0] != UINT32_MAX) {
                for (unsigned k = 0; k < 3; ++k) {
                    const auto a = faces[f][k], b = faces[f][(k + 1) % 3];
                    incident[a].push_back(f);
                    auto &side = edges[std::minmax(a, b)];
                    ++side.count;
                    if (side.count > 2)
                        pinned[a] = pinned[b] = true;
                }
            }
        std::vector<bool> boundary(nv);
        struct Candidate {
            double cost;
            unsigned from, to, faces_lost;
        };
        std::vector<Candidate> candidates;
        for (const auto &[edge, side] : edges) {
            auto [a, b] = edge;
            if (side.count == 1)
                boundary[a] = boundary[b] = true;
        }
        for (const auto &[edge, side] : edges) {
            if (side.count > 2)
                continue;
            for (unsigned from : {edge.first, edge.second}) {
                const auto to = from == edge.first ? edge.second : edge.first;
                if (pinned[from] || (boundary[from] && (!boundary[to] || side.count != 1)))
                    continue;
                auto delta = subtract(in.positions[from], in.positions[to]);
                double cost = quadrics[from].error(in.positions[to]) + in.position_weight * dot(delta, delta);
                for (std::size_t k = 0; k < dimensions; ++k) {
                    const auto d = in.features[from * dimensions + k] - in.features[to * dimensions + k];
                    cost += d * d;
                }
                if (!in.vertex_weights.empty())
                    cost *= in.vertex_weights[from];
                candidates.push_back({cost, from, to, side.count});
            }
        }
        std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
            return std::tie(a.cost, a.from, a.to) < std::tie(b.cost, b.from, b.to);
        });
        std::vector<bool> touched(nv);
        bool changed = false;
        for (const auto &c : candidates) {
            if (count() <= minimum)
                break;
            if (touched[c.from] || touched[c.to] || c.faces_lost >= remaining_faces ||
                (by_face && remaining_faces - c.faces_lost < minimum))
                continue;
            // 檢查端點的一環，防止收合產生重面、反向面、非流形邊或消掉獨立元件。
            std::set<unsigned> ring, from_links, to_links, opposite;
            std::set<Face> unique;
            bool ok = true;
            for (auto v : {c.from, c.to})
                for (auto f : incident[v]) {
                    auto tri = faces[f];
                    auto &links = v == c.from ? from_links : to_links;
                    for (auto n : tri) {
                        ring.insert(n);
                        if (touched[n])
                            ok = false;
                        if (n != v)
                            links.insert(n);
                    }
                    const bool shared =
                        std::find(tri.begin(), tri.end(), v == c.from ? c.to : c.from) != tri.end();
                    if (shared) {
                        for (auto n : tri)
                            if (n != c.from && n != c.to) {
                                opposite.insert(n);
                                if (incident[n].size() == 1)
                                    ok = false;
                            }
                        continue;
                    }
                    if (v == c.from) {
                        const auto normal = [&](const Face &t) {
                            return cross(subtract(in.positions[t[1]], in.positions[t[0]]),
                                         subtract(in.positions[t[2]], in.positions[t[0]]));
                        };
                        auto before = normal(tri);
                        std::replace(tri.begin(), tri.end(), c.from, c.to);
                        if (dot(before, normal(tri)) <= 0)
                            ok = false;
                    }
                    std::sort(tri.begin(), tri.end());
                    if (!unique.insert(tri).second)
                        ok = false;
                }
            for (auto v : from_links)
                if (to_links.contains(v) && !opposite.contains(v))
                    ok = false;
            if (!ok || !preserves_seams(seams, faces, in.materials, incident[c.from], c.from, c.to))
                continue;
            for (auto v : ring)
                touched[v] = true;
            for (auto f : incident[c.from]) {
                auto &tri = faces[f];
                if (std::find(tri.begin(), tri.end(), c.to) != tri.end())
                    tri.fill(UINT32_MAX);
                else
                    std::replace(tri.begin(), tri.end(), c.from, c.to);
            }
            for (unsigned k = 0; k < 10; ++k)
                quadrics[c.to].values[k] += quadrics[c.from].values[k];
            remaining_faces -= c.faces_lost;
            if (history)
                history->push_back({c.from,c.to,static_cast<unsigned>(remaining_faces),c.cost});
            --remaining_vertices;
            changed = true;
        }
        if (!changed)
            break;
    }
    if(history && by_face && remaining_faces==nf)history->clear();
    out = {};
    std::vector<unsigned> remap(nv, UINT32_MAX);
    if (nf == remaining_faces && (by_face || minimum >= nv)) {
        out.vertices.resize(nv);
        std::iota(out.vertices.begin(), out.vertices.end(), 0U);
        remap = out.vertices;
    }
    for (unsigned f = 0; f < nf; ++f)
        if (faces[f][0] != UINT32_MAX) {
            out.faces.push_back(f);
            for (auto v : faces[f]) {
                if (remap[v] == UINT32_MAX) {
                    remap[v] = static_cast<unsigned>(out.vertices.size());
                    out.vertices.push_back(v);
                }
                out.indices.push_back(remap[v]);
            }
        }
    // 依頂點數簡化時，孤立頂點也計入指定下限。
    if (!by_face && out.vertices.size() < minimum)
        for (unsigned v = 0; v < nv && out.vertices.size() < minimum; ++v)
            if (!used[v] && remap[v] == UINT32_MAX)
                out.vertices.push_back(v);
    return 0;
}
}
