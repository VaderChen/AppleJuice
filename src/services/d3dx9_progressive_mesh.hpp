#pragma once
#include "d3dx9_mesh_simplify.hpp"
#include <functional>
#include <memory>

namespace x64arm::mesh_simplify {
// 頂點依收合次序反向編號。每個細節層級使用相同頂點緩衝區的一段前綴，
// 升降細節只需更換三角索引與材質，客體對頂點顏色等欄位的修改仍然有效。
struct ProgressiveTopology {
    std::vector<unsigned> original_vertices, ancestor, materials;
    std::vector<unsigned> logical_ids;
    std::vector<Face> faces;
    std::vector<unsigned> face_counts, adjacency;
    std::vector<float> errors;

    unsigned levels() const { return static_cast<unsigned>(face_counts.size() - 1); }
    unsigned vertices(unsigned level) const { return static_cast<unsigned>(original_vertices.size()) - level; }
    unsigned select(unsigned requested, bool by_face, unsigned first, unsigned last) const {
        if (!by_face)
            return std::clamp(vertices(0) - std::min(requested, vertices(0)), first, last);
        if (requested >= face_counts[first])
            return first;
        if (requested <= face_counts[last])
            return last;
        const auto found =
            std::lower_bound(face_counts.begin() + first, face_counts.begin() + last + 1, requested, std::greater<>{});
        return static_cast<unsigned>(found - face_counts.begin());
    }
    void initialize(const Input &input, const std::vector<Collapse> &history) {
        const auto n = static_cast<unsigned>(input.positions.size());
        std::vector<unsigned> remap(n, UINT32_MAX);
        original_vertices.resize(n);
        ancestor.resize(n);
        face_counts = {static_cast<unsigned>(input.faces.size())};
        errors = {0.F};
        unsigned next = n;
        for (const auto &collapse : history) {
            remap[collapse.from] = --next;
            original_vertices[next] = collapse.from;
            face_counts.push_back(collapse.remaining_faces);
            errors.push_back(static_cast<float>(collapse.error));
        }
        unsigned base = 0;
        for (unsigned i = 0; i < n; ++i)
            if (remap[i] == UINT32_MAX) {
                remap[i] = base;
                original_vertices[base] = i;
                ancestor[base] = base;
                ++base;
            }
        for (const auto &collapse : history)
            ancestor[remap[collapse.from]] = collapse.to == UINT32_MAX ? UINT32_MAX : remap[collapse.to];
        adjacency = input.adjacency;
        faces = input.faces;
        for (auto &f : faces)
            for (auto &v : f)
                v = remap[v];
        materials = input.materials;
    }
    Result geometry(unsigned level, std::vector<unsigned> *neighbors = nullptr) const {
        Result out;
        const auto count = vertices(level);
        std::vector<unsigned> mapped(original_vertices.size());
        std::iota(mapped.begin(), mapped.begin() + count, 0U);
        for (unsigned v = count; v < mapped.size(); ++v)
            mapped[v] = ancestor[v] == UINT32_MAX ? UINT32_MAX : mapped[ancestor[v]];
        out.faces.reserve(face_counts[level]);
        out.indices.reserve(std::size_t(face_counts[level]) * 3);
        for (unsigned i = 0; i < faces.size(); ++i) {
            auto f = faces[i];
            for (auto &v : f)
                v = mapped[v];
            if (f[0] == f[1] || f[1] == f[2] || f[2] == f[0])
                continue;
            out.faces.push_back(i);
            out.indices.insert(out.indices.end(), f.begin(), f.end());
        }
        if (neighbors) {
            std::vector<unsigned> face_index(faces.size(), UINT32_MAX);
            for (unsigned i = 0; i < out.faces.size(); ++i)
                face_index[out.faces[i]] = i;
            neighbors->assign(out.indices.size(), UINT32_MAX);
            for (unsigned i = 0; i < out.faces.size(); ++i) {
                for (unsigned corner = 0; corner < 3; ++corner) {
                    unsigned from = out.faces[i], next = adjacency[from * 3 + corner];
                    // 穿過收合成一條邊的三角面，沿原鄰接表保留應用程式指定的接縫。
                    for (std::size_t step = 0; next != UINT32_MAX && step < faces.size(); ++step) {
                        if (face_index[next] != UINT32_MAX) {
                            if (next != out.faces[i])
                                (*neighbors)[i * 3 + corner] = face_index[next];
                            break;
                        }
                        unsigned entering = 0;
                        while (entering < 3 && adjacency[next * 3 + entering] != from)
                            ++entering;
                        if (entering == 3)
                            break;
                        unsigned exit = (entering + 1) % 3;
                        const auto &f = faces[next];
                        if (mapped[f[exit]] == mapped[f[(exit + 1) % 3]])
                            exit = (exit + 1) % 3;
                        from = next;
                        next = adjacency[from * 3 + exit];
                    }
                }
            }
        }
        return out;
    }
};
struct ProgressiveMesh {
    std::shared_ptr<const ProgressiveTopology> topology;
    unsigned level{}, first{}, last{};
    std::array<float, 15> weights{};
    std::vector<float> vertex_weights;
};
} // namespace x64arm::mesh_simplify
