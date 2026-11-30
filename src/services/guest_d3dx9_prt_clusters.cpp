#define NOMINMAX
#include <d3dx9mesh.h>
#include <limits.h>

namespace {
template <typename T> struct Array {
    T *p{};
    explicit Array(UINT n) {
        if (n && n <= SIZE_MAX / sizeof(T))
            p = static_cast<T *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size_t(n) * sizeof(T)));
    }
    ~Array() {
        if (p)
            HeapFree(GetProcessHeap(), 0, p);
    }
    T &operator[](UINT i) { return p[i]; }
};

struct Triangle {
    UINT v[3];
    template <typename Visitor> void distinct(Visitor visit) const {
        visit(v[0]);
        if (v[1] != v[0])
            visit(v[1]);
        if (v[2] != v[0] && v[2] != v[1])
            visit(v[2]);
    }
};

struct Indices {
    const void *data;
    bool wide;
    Triangle read(UINT face) const {
        Triangle tri;
        for (UINT k = 0; k < 3; ++k) {
            const size_t i = size_t(face) * 3 + k;
            tri.v[k] = wide ? static_cast<const UINT *>(data)[i] : static_cast<const WORD *>(data)[i];
        }
        return tri;
    }
    bool fits(UINT faces) const { return faces <= SIZE_MAX / (3 * (wide ? sizeof(UINT) : sizeof(WORD))); }
};

struct Cluster {
    UINT first, group, score, score_epoch;
};
struct Face {
    Triangle clusters;
    UINT next[3], epoch;
};

HRESULT group_clusters(UINT *ids, UINT vertices, Indices ib, UINT faces, UINT capacity, UINT count,
                       UINT *assignment, UINT *groups) {
    if (faces > UINT_MAX / 3 || !ib.fits(faces))
        return D3DXERR_INVALIDDATA;
    for (UINT i = 0; i < vertices; ++i)
        if (ids[i] >= count)
            return D3DXERR_INVALIDDATA;
    Array<Cluster> clusters(count);
    Array<Face> topology(faces);
    Array<UINT> candidates(count);
    if (!clusters.p || (faces && !topology.p) || !candidates.p)
        return E_OUTOFMEMORY;
    // 每個叢集串起引用它的面。同一面的多個角屬於同一叢集時，只建立一條連結。
    for (UINT f = 0; f < faces; ++f) {
        const auto tri = ib.read(f);
        auto &face = topology[f];
        for (UINT k = 0; k < 3; ++k) {
            if (tri.v[k] >= vertices)
                return D3DXERR_INVALIDDATA;
            const UINT id = ids[tri.v[k]];
            face.clusters.v[k] = id;
            if ((k && face.clusters.v[0] == id) || (k == 2 && face.clusters.v[1] == id))
                continue;
            face.next[k] = clusters[id].first;
            clusters[id].first = f * 3 + k + 1;
        }
    }
    UINT group = 0, assigned = 0, first_free = 0;
    // 加入和本組共用最多面的叢集，使繪製這批面時需要的額外繪製次數減少。
    while (assigned < count) {
        ++group;
        UINT active = 0;
        for (UINT member = 0; member < capacity && assigned < count; ++member) {
            while (clusters[first_free].group)
                ++first_free;
            UINT chosen = first_free, best = 0;
            for (UINT i = 0; i < active; ++i) {
                const UINT id = candidates[i];
                if (!clusters[id].group &&
                    (clusters[id].score > best || (clusters[id].score == best && id < chosen))) {
                    best = clusters[id].score;
                    chosen = id;
                }
            }
            clusters[chosen].group = group;
            ++assigned;
            for (UINT link = clusters[chosen].first; link;) {
                auto &f = topology[(link - 1) / 3];
                link = f.next[(link - 1) % 3];
                if (f.epoch == group)
                    continue;
                f.epoch = group;
                f.clusters.distinct([&](UINT id) {
                    auto &other = clusters[id];
                    if (other.group)
                        return;
                    if (other.score_epoch != group) {
                        other.score_epoch = group;
                        other.score = 0;
                        candidates[active++] = id;
                    }
                    ++other.score;
                });
            }
        }
    }
    for (UINT c = 0; c < count; ++c)
        assignment[c] = clusters[c].group - 1;
    *groups = group;
    return D3D_OK;
}

struct Buffer {
    ID3DXBuffer *obj{};
    ~Buffer() {
        if (obj)
            obj->Release();
    }
    HRESULT allocate(UINT count, UINT width) {
        return count > UINT_MAX / width ? E_OUTOFMEMORY : D3DXCreateBuffer(count * width, &obj);
    }
    template <class T> T *data() { return static_cast<T *>(obj->GetBufferPointer()); }
    void publish(ID3DXBuffer **out) {
        *out = obj;
        obj = nullptr;
    }
};
struct Vertex {
    UINT epoch, remap;
};
} // namespace

extern "C" __declspec(dllexport) HRESULT WINAPI D3DXSHPRTCompSuperCluster(UINT *ids, ID3DXMesh *mesh,
                                                                          UINT capacity, UINT count,
                                                                          UINT *assignment, UINT *groups) {
    if (!ids || !mesh || !capacity || !count || !assignment || !groups)
        return D3DERR_INVALIDCALL;
    const UINT vertices = mesh->GetNumVertices(), faces = mesh->GetNumFaces();
    void *data = nullptr;
    HRESULT hr = mesh->LockIndexBuffer(D3DLOCK_READONLY, &data);
    if (FAILED(hr))
        return hr;
    UINT group_count = 0;
    Array<UINT> staged(count);
    if (!staged.p)
        hr = E_OUTOFMEMORY;
    else if (!data && faces)
        hr = D3DXERR_INVALIDDATA;
    else
        hr = group_clusters(ids, vertices, {data, (mesh->GetOptions() & D3DXMESH_32BIT) != 0}, faces,
                            capacity, count, staged.p, &group_count);
    const HRESULT unlocked = mesh->UnlockIndexBuffer();
    if (FAILED(hr))
        return hr;
    if (FAILED(unlocked))
        return unlocked;
    for (UINT c = 0; c < count; ++c)
        assignment[c] = staged[c];
    *groups = group_count;
    return D3D_OK;
}

extern "C" __declspec(dllexport) HRESULT WINAPI D3DXSHPRTCompSplitMeshSC(
    UINT *ids, UINT vertices, UINT count, UINT *assignment, UINT groups, void *input, BOOL wide_in,
    UINT faces, ID3DXBuffer **indices, UINT *index_count, BOOL wide_out, ID3DXBuffer **face_remap,
    ID3DXBuffer **vert_data, UINT *vert_count, UINT *cluster_list, D3DXSHPRTSPLITMESHCLUSTERDATA *ranges) {
    if (!ids || !vertices || !count || !assignment || !groups || !input || !faces || !indices ||
        !index_count || !vert_data || !vert_count || !cluster_list || !ranges)
        return D3DERR_INVALIDCALL;
    *indices = nullptr;
    *vert_data = nullptr;
    if (face_remap)
        *face_remap = nullptr;
    Indices ib{input, wide_in != FALSE};
    if (!ib.fits(faces))
        return D3DXERR_INVALIDDATA;
    for (UINT c = 0; c < count; ++c)
        if (assignment[c] >= groups)
            return D3DXERR_INVALIDDATA;
    for (UINT v = 0; v < vertices; ++v)
        if (ids[v] >= count)
            return D3DXERR_INVALIDDATA;

    Array<D3DXSHPRTSPLITMESHCLUSTERDATA> layout(groups);
    Array<UINT> local_cluster(count), face_cursor(groups);
    Array<Vertex> vertex(vertices);
    if (!layout.p || !local_cluster.p || !face_cursor.p || !vertex.p)
        return E_OUTOFMEMORY;
    for (UINT c = 0; c < count; ++c)
        local_cluster[c] = layout[assignment[c]].uClusterLength++;
    auto memberships = [&](Triangle t) {
        return Triangle{{assignment[ids[t.v[0]]], assignment[ids[t.v[1]]], assignment[ids[t.v[2]]]}};
    };
    for (UINT f = 0; f < faces; ++f) {
        const auto t = ib.read(f);
        for (auto v : t.v)
            if (v >= vertices)
                return D3DXERR_INVALIDDATA;
        memberships(t).distinct([&](UINT g) { ++layout[g].uFaceLength; });
    }
    UINT total_faces = 0, total_clusters = 0;
    for (UINT g = 0; g < groups; ++g) {
        auto &r = layout[g];
        if (r.uFaceLength > UINT_MAX / 3 - total_faces)
            return E_OUTOFMEMORY;
        r.uFaceStart = face_cursor[g] = total_faces;
        total_faces += r.uFaceLength;
        r.uClusterStart = total_clusters;
        total_clusters += r.uClusterLength;
    }
    Buffer remap, out_ib, out_vb;
    HRESULT hr = remap.allocate(total_faces, sizeof(UINT));
    if (FAILED(hr))
        return hr;
    auto *source_face = remap.data<UINT>();
    // 各組使用自己的連續面區間，保留原始面順序；跨組的面在每個相關區間各出現一次。
    for (UINT f = 0; f < faces; ++f)
        memberships(ib.read(f)).distinct([&](UINT g) { source_face[face_cursor[g]++] = f; });

    UINT total_vertices = 0;
    for (UINT g = 0; g < groups; ++g) {
        auto &r = layout[g];
        r.uVertStart = total_vertices;
        for (UINT local = 0; local < r.uFaceLength; ++local) {
            auto t = ib.read(source_face[r.uFaceStart + local]);
            for (auto v : t.v) {
                if (vertex[v].epoch == g + 1)
                    continue;
                vertex[v].epoch = g + 1;
                ++r.uVertLength;
            }
        }
        if (r.uVertLength > UINT_MAX - total_vertices)
            return E_OUTOFMEMORY;
        total_vertices += r.uVertLength;
    }
    if (!wide_out && total_vertices > 65536)
        return D3DXERR_INVALIDDATA;
    hr = out_ib.allocate(total_faces * 3, wide_out ? sizeof(UINT) : sizeof(WORD));
    if (FAILED(hr))
        return hr;
    hr = out_vb.allocate(total_vertices, sizeof(D3DXSHPRTSPLITMESHVERTDATA));
    if (FAILED(hr))
        return hr;
    auto *out_vertices = out_vb.data<D3DXSHPRTSPLITMESHVERTDATA>();
    void *out_indices = out_ib.data<void>();
    for (UINT v = 0; v < vertices; ++v)
        vertex[v].epoch = 0;
    for (UINT g = 0; g < groups; ++g) {
        const auto &r = layout[g];
        UINT next = r.uVertStart;
        for (UINT local = 0; local < r.uFaceLength; ++local) {
            const UINT dest = r.uFaceStart + local;
            const auto t = ib.read(source_face[dest]);
            for (UINT k = 0; k < 3; ++k) {
                const UINT v = t.v[k], c = ids[v];
                auto &slot = vertex[v];
                if (slot.epoch != g + 1) {
                    slot.epoch = g + 1;
                    slot.remap = next++;
                    const bool resident = assignment[c] == g;
                    out_vertices[slot.remap] = {v, resident ? local_cluster[c] : 0,
                                                static_cast<UCHAR>(resident)};
                }
                if (wide_out)
                    static_cast<UINT *>(out_indices)[3 * dest + k] = slot.remap;
                else
                    static_cast<WORD *>(out_indices)[3 * dest + k] = static_cast<WORD>(slot.remap);
            }
        }
    }
    for (UINT g = 0; g < groups; ++g)
        ranges[g] = layout[g];
    for (UINT c = 0; c < count; ++c)
        cluster_list[layout[assignment[c]].uClusterStart + local_cluster[c]] = c;
    *index_count = total_faces * 3;
    *vert_count = total_vertices;
    out_ib.publish(indices);
    out_vb.publish(vert_data);
    if (face_remap)
        remap.publish(face_remap);
    return D3D_OK;
}
