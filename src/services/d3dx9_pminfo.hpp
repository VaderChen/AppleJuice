#pragma once
#include "d3dx9_progressive_mesh.hpp"
#include <span>

namespace x64arm::d3d9_xfile {
struct PMRange {
    unsigned face_offset, min_faces, max_faces, vertex_offset, min_vertices, max_vertices;
};
struct PMInfo {
    std::vector<PMRange> ranges;
    unsigned max_valence{}, min_vertices{}, max_vertices{};
    struct Split {
        unsigned clockwise_face, rotation, code;
    };
    std::vector<Split> splits;
    std::vector<unsigned> mispredictions;

    static PMInfo decode(std::span<const std::uint8_t> bytes) {
        PayloadReader source{bytes};
        const auto next = [&] { return static_cast<unsigned>(source.number(4)); };
        PMInfo info;
        const auto ranges = next();
        xcheck(ranges && ranges <= source.bytes.size() / 24);
        for (unsigned i = 0; i < ranges; ++i) {
            PMRange r{next(), next(), next(), next(), next(), next()};
            xcheck(r.min_faces <= r.max_faces && r.min_vertices <= r.max_vertices);
            xcheck(r.face_offset <= UINT32_MAX - r.max_faces && r.vertex_offset <= UINT32_MAX - r.max_vertices);
            info.ranges.push_back(r);
        }
        info.max_valence = next();
        info.min_vertices = next();
        info.max_vertices = next();
        xcheck(info.min_vertices <= info.max_vertices);
        const auto count = next();
        xcheck(count <= source.bytes.size() / 12);
        for (unsigned i = 0; i < count; ++i)
            info.splits.push_back({next(), next(), next()});
        const auto misses = next();
        xcheck(source.bytes.size() == std::uint64_t(misses) * 4);
        for (unsigned i = 0; i < misses; ++i)
            info.mispredictions.push_back(next());
        return info;
    }
    std::vector<std::uint8_t> encode() const {
        std::vector<std::uint8_t> out;
        const auto put = [&](auto n) { append_number(out, n, 4); };
        put(ranges.size());
        for (auto r : ranges) {
            put(r.face_offset);
            put(r.min_faces);
            put(r.max_faces);
            put(r.vertex_offset);
            put(r.min_vertices);
            put(r.max_vertices);
        }
        put(max_valence);
        put(min_vertices);
        put(max_vertices);
        put(splits.size());
        for (auto s : splits) {
            put(s.clockwise_face);
            put(s.rotation);
            put(s.code);
        }
        put(mispredictions.size());
        for (auto id : mispredictions)
            put(id);
        return out;
    }
};
// .x 的材質範圍使用連續的面與頂點。位於兩個範圍的共用點保存兩份頂點資料，
// 透過 VertexDuplicationIndices 保留其共用的邏輯編號。
struct PMFileLayout {
    PMInfo info;
    std::vector<unsigned> vertices, faces, indices;
};
inline PMFileLayout fixed_pm_layout(unsigned vertices, std::span<const unsigned> ix,
                                    std::span<const unsigned> attributes, std::span<const unsigned> logical) {
    xcheck(vertices && !attributes.empty() && ix.size() == attributes.size() * 3);
    xcheck(logical.empty() ||
           (logical.size() == vertices && *std::max_element(logical.begin(), logical.end()) < vertices));
    const auto count = logical.empty() ? vertices : 1 + *std::max_element(logical.begin(), logical.end());
    PMFileLayout out;
    const auto largest = *std::max_element(attributes.begin(), attributes.end());
    xcheck(largest < 1048576);
    std::vector<std::vector<unsigned>> groups(largest + 1);
    std::vector<bool> used(vertices);
    std::vector<std::pair<unsigned, unsigned>> edges;
    for (unsigned f = 0; f < attributes.size(); ++f) {
        groups[attributes[f]].push_back(f);
        for (unsigned c = 0; c < 3; ++c) {
            const auto v = ix[f * 3 + c], w = ix[f * 3 + (c + 1) % 3];
            xcheck(v < vertices && w < vertices && v != w);
            used[v] = true;
            edges.emplace_back(logical.empty() ? std::minmax(v, w) : std::minmax(logical[v], logical[w]));
        }
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    std::vector<unsigned> degree(count);
    for (auto [v, w] : edges) {
        ++degree[v];
        ++degree[w];
    }
    out.info.max_valence = *std::max_element(degree.begin(), degree.end());
    out.info.min_vertices = out.info.max_vertices = count;
    for (unsigned i = 0; i < groups.size(); ++i) {
        const auto f0 = static_cast<unsigned>(out.faces.size()), v0 = static_cast<unsigned>(out.vertices.size());
        std::map<unsigned, unsigned> map;
        for (auto f : groups[i])
            for (unsigned c = 0; c < 3; ++c)
                map.try_emplace(ix[f * 3 + c], 0);
        if (!i)
            for (unsigned v = 0; v < vertices; ++v)
                if (!used[v])
                    map.try_emplace(v, 0);
        for (auto &[v, file_index] : map) {
            file_index = static_cast<unsigned>(out.vertices.size());
            out.vertices.push_back(v);
        }
        for (auto f : groups[i]) {
            out.faces.push_back(f);
            for (unsigned c = 0; c < 3; ++c)
                out.indices.push_back(map.at(ix[f * 3 + c]));
        }
        const auto nf = static_cast<unsigned>(out.faces.size()) - f0,
                   nv = static_cast<unsigned>(out.vertices.size()) - v0;
        out.info.ranges.push_back({f0, nf, nf, v0, nv, nv});
    }
    return out;
}
} // namespace x64arm::d3d9_xfile
