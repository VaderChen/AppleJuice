#define NOMINMAX
#define CINTERFACE
#define COBJMACROS
#include <d3dx9mesh.h>
#include "d3dx9_patch_basis.hpp"

namespace {
using Point = std::array<double, 3>;

// 只記錄有問題的頂點；多個曲面引用同一頂點時只計一次。
struct BadVertices {
    std::uint64_t *slots{};
    unsigned capacity{}, count{};
    ~BadVertices() {
        if (slots)
            HeapFree(GetProcessHeap(), 0, slots);
    }

    static unsigned slot(std::uint64_t *table, unsigned size, std::uint64_t key) {
        unsigned h = static_cast<unsigned>(key) * 2654435761U;
        for (h &= size - 1; table[h] && table[h] != key; h = (h + 1) & (size - 1)) {
        }
        return h;
    }
    bool add(DWORD id) {
        const auto key = std::uint64_t(id) + 1;
        if (capacity && slots[slot(slots, capacity, key)])
            return true;
        if (count == capacity / 2) {
            const unsigned next = capacity ? capacity * 2 : 16;
            if (next <= capacity || next > SIZE_MAX / sizeof(*slots))
                return false;
            auto *table = static_cast<std::uint64_t *>(
                HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, next * sizeof(*slots)));
            if (!table)
                return false;
            for (unsigned i = 0; i < capacity; ++i)
                if (slots[i])
                    table[slot(table, next, slots[i])] = slots[i];
            if (slots)
                HeapFree(GetProcessHeap(), 0, slots);
            slots = table;
            capacity = next;
        }
        slots[slot(slots, capacity, key)] = key;
        ++count;
        return true;
    }
};

template <class T> T load(const BYTE *p) {
    T n;
    __builtin_memcpy(&n, p, sizeof n);
    return n;
}

struct Position {
    unsigned offset{}, stride{}, type{D3DDECLTYPE_UNUSED};
    bool describe(const D3DVERTEXELEMENT9 *d) {
        constexpr unsigned sizes[]{4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8};
        for (unsigned i = 0; i < MAX_FVF_DECL_SIZE; ++i) {
            const auto &e = d[i];
            if (e.Stream == 0xff && e.Type == D3DDECLTYPE_UNUSED)
                return stride != 0;
            if (e.Stream != 0)
                return false;
            if (e.Type == D3DDECLTYPE_UNUSED && (e.Method == D3DDECLMETHOD_UV || e.Method == D3DDECLMETHOD_LOOKUPPRESAMPLED))
                continue;
            if (e.Type >= D3DDECLTYPE_UNUSED)
                return false;
            stride = std::max(stride, unsigned(e.Offset) + sizes[e.Type]);
            if (!e.UsageIndex && e.Method == D3DDECLMETHOD_DEFAULT &&
                (e.Usage == D3DDECLUSAGE_POSITION || e.Usage == D3DDECLUSAGE_POSITIONT)) {
                offset = e.Offset;
                type = e.Type;
            }
        }
        return false;
    }
    bool read(const BYTE *p, Point &out) const {
        // 每種壓縮格式的分量共用比例，驗證共線與曲面秩時可以保留整數尺度。
        for (unsigned c = 0; c < 3; ++c) {
            double n = 0;
            if (type <= 3 && c <= type) {
                if ((load<unsigned>(p + 4 * c) & 0x7f800000U) == 0x7f800000U)
                    return false;
                n = load<float>(p + 4 * c);
            } else if (type == 4 || type == 5 || type == 8)
                n = p[type == 4 ? 2 - c : c];
            else if (type >= 6 && type <= 12 && (c < 2 || type == 7 || type == 10 || type == 12)) {
                if (type >= 11)
                    n = load<std::uint16_t>(p + c * 2);
                else {
                    int v = load<std::int16_t>(p + c * 2);
                    n = type >= 9 ? std::max(v, -32767) : v;
                }
            } else if (type == 13 || type == 14) {
                int v = int((load<unsigned>(p) >> (10 * c)) & 1023);
                if (type == 14 && v >= 512)
                    v = std::max(v - 1024, -511);
                n = v;
            } else if ((type == 15 && c < 2) || type == 16) {
                const unsigned h = load<std::uint16_t>(p + c * 2), exponent = (h >> 10) & 31;
                if (exponent == 31)
                    return false;
                // 以最小半精度次正規數為單位，可精確表示所有有限值。
                n = exponent ? double((h & 1023U) | 1024U) * double(1U << (exponent - 1)) : double(h & 1023U);
                if (h & 0x8000U)
                    n = -n;
            }
            out[c] = n;
        }
        return true;
    }
};

struct Scan {
    BadVertices bad;
    DWORD degenerate{}, first{UINT32_MAX};
    bool invalid_index{}, invalid_position{}, coincident{}, collapsed{};
};

bool has_area(const x64arm::rtpatch::Surface &surface, const Point *points) {
    // 叉積的各分量為次數不超過 2d−1 的多項式。採樣節點多於其次數，
    // 讓中心奇異或角點重合的有效曲面仍有機會在其他位置呈現面積。
    const unsigned n = 2 * surface.degree;
    for (unsigned j = 0; j < n; ++j)
        for (unsigned i = 0; i < n; ++i) {
            const double u = (i + 0.5) / n, v = (j + 0.5) / n * (surface.tri ? 1 - u : 1);
            Point du{}, dv{}, bound_u{}, bound_v{};
            surface.weights({u, v}, [&](std::uint64_t idx, x64arm::rtpatch::Weight w) {
                for (unsigned k = 0; k < 3; ++k) {
                    const double p = points[idx][k] - points[0][k], a = p * w.du, b = p * w.dv;
                    du[k] += a;
                    dv[k] += b;
                    bound_u[k] += __builtin_fabs(a);
                    bound_v[k] += __builtin_fabs(b);
                }
            });
            for (unsigned a = 0; a < 3; ++a) {
                const unsigned b = (a + 1) % 3;
                const double cross = du[a] * dv[b] - du[b] * dv[a];
                const double bound = bound_u[a] * bound_v[b] + bound_u[b] * bound_v[a];
                if (__builtin_fabs(cross) > 64. * __DBL_EPSILON__ * bound)
                    return true;
            }
        }
    return false;
}

HRESULT inspect(Scan &scan, const x64arm::rtpatch::Surface &surface, const Position &pos, const BYTE *vb,
                const BYTE *ib, unsigned bytes, DWORD patches, DWORD vertices, unsigned controls) {
    for (DWORD patch = 0; patch < patches; ++patch) {
        unsigned ids[36];
        Point p[36];
        bool broken = false;
        for (unsigned i = 0; i < controls; ++i, ib += bytes) {
            const unsigned id = bytes == 2 ? load<std::uint16_t>(ib) : load<std::uint32_t>(ib);
            ids[i] = id;
            bool outside = id >= vertices;
            if (outside || (vb && !pos.read(vb + size_t(id) * pos.stride + pos.offset, p[i]))) {
                if (!scan.bad.add(id))
                    return E_OUTOFMEMORY;
                scan.invalid_index |= outside;
                scan.invalid_position |= !outside;
                broken = true;
            }
        }
        if (!broken) {
            bool repeated = false;
            // Bézier 曲線首尾相接仍可能有弧長。只在整條邊的控制點重合時
            // 登錄退化頂點；B-spline 的控制網角點並非曲面的四個角。
            if (surface.basis == 0) {
                const unsigned d = surface.degree, row = d + 1, sides = surface.tri ? 3 : 4;
                for (unsigned side = 0; side < sides; ++side) {
                    unsigned edge[6];
                    for (unsigned k = 0; k <= d; ++k) {
                        if (surface.tri) {
                            const unsigned r = d - k;
                            edge[k] = side == 0   ? k * (k + 1) / 2 + k
                                      : side == 1 ? controls - 1 - k
                                                  : r * (r + 1) / 2;
                        } else
                            edge[k] = side == 0   ? k
                                      : side == 1 ? k * row + d
                                      : side == 2 ? controls - 1 - k
                                                  : (d - k) * row;
                    }
                    bool constant = true;
                    unsigned representative = ids[edge[0]];
                    for (unsigned k = 1; k <= d; ++k) {
                        const unsigned j = edge[k], first = edge[0];
                        if (ids[j] != ids[first] && (!vb || p[j] != p[first])) {
                            constant = false;
                            break;
                        }
                        representative = std::min(representative, ids[j]);
                    }
                    if (!constant)
                        continue;
                    bool multiple = false;
                    for (unsigned k = 0; k <= d; ++k)
                        if (ids[edge[k]] != representative) {
                            if (!scan.bad.add(ids[edge[k]]))
                                return E_OUTOFMEMORY;
                            multiple = true;
                        }
                    if (!multiple && !scan.bad.add(representative))
                        return E_OUTOFMEMORY;
                    repeated = true;
                }
            }
            scan.coincident |= repeated;
            // 重合的控制柄可構成有效的曲面。只將整片失去面積者計入退化曲面。
            if (vb)
                broken = !has_area(surface, p);
            else {
                unsigned distinct[3]{}, found = 0;
                for (unsigned i = 0; i < controls && found < 3; ++i) {
                    unsigned j = 0;
                    while (j < found && distinct[j] != ids[i])
                        ++j;
                    if (j == found)
                        distinct[found++] = ids[i];
                }
                broken = found < 3;
            }
            scan.collapsed |= broken;
            if (repeated && scan.first == UINT32_MAX)
                scan.first = patch;
        }
        if (broken) {
            ++scan.degenerate;
            if (scan.first == UINT32_MAX)
                scan.first = patch;
        }
    }
    return S_OK;
}

HRESULT report(const Scan &s, ID3DXBuffer **output) {
    char msg[220];
    unsigned offset = 0;
    const auto append = [&](const char *p) {
        while (*p)
            msg[offset++] = *p++;
    };
    append("Patch ");
    char digits[10];
    unsigned count = 0;
    for (DWORD n = s.first;; n /= 10) {
        digits[count++] = char('0' + n % 10);
        if (n < 10)
            break;
    }
    while (count)
        msg[offset++] = digits[--count];
    append(" is the first affected patch. ");
    if (s.invalid_index)
        append("Index outside vertex buffer. ");
    if (s.invalid_position)
        append("Non-finite control point. ");
    if (s.coincident)
        append("Collapsed control edge. ");
    if (s.collapsed)
        append("Zero-area surface. ");
    msg[offset++] = '\0';
    ID3DXBuffer *buffer = nullptr;
    HRESULT hr = D3DXCreateBuffer(offset, &buffer);
    if (FAILED(hr))
        return hr;
    auto *dest = static_cast<char *>(ID3DXBuffer_GetBufferPointer(buffer));
    if (!dest) {
        ID3DXBuffer_Release(buffer);
        return E_OUTOFMEMORY;
    }
    for (unsigned i = 0; i < offset; ++i)
        dest[i] = msg[i];
    *output = buffer;
    return S_OK;
}
}

extern "C" __declspec(dllexport) HRESULT WINAPI D3DXValidPatchMesh(ID3DXPatchMesh *mesh, DWORD *bad_vertices,
                                                                   DWORD *bad_patches, ID3DXBuffer **errors) {
    if (bad_vertices)
        *bad_vertices = 0;
    if (bad_patches)
        *bad_patches = 0;
    if (errors)
        *errors = nullptr;
    if (!mesh)
        return D3DERR_INVALIDCALL;
    auto *m = mesh->lpVtbl;
    const DWORD patches = m->GetNumPatches(mesh), vertices = m->GetNumVertices(mesh),
                controls = m->GetControlVerticesPerPatch(mesh);
    D3DXPATCHINFO info{};
    HRESULT hr = m->GetPatchInfo(mesh, &info);
    if (FAILED(hr))
        return hr;
    const bool tri = info.PatchType != D3DXPATCHMESH_RECT, npatch = info.PatchType == D3DXPATCHMESH_NPATCH;
    unsigned degree = info.Degree, basis = info.Basis;
    if (npatch) {
        if (degree != 3)
            return D3DERR_INVALIDCALL;
        degree = 1;
        basis = 0;
    }
    if ((tri && !npatch && info.PatchType != D3DXPATCHMESH_TRI) ||
        (degree != 1 && degree != 2 && degree != 3 && !(tri && degree == 4) && degree != 5) || basis > 2 || (basis && tri) ||
        (basis == 2 && degree != 3) ||
        controls != (tri ? (degree + 1) * (degree + 2) / 2 : (degree + 1) * (degree + 1)))
        return D3DERR_INVALIDCALL;
    if (!patches)
        return S_OK;
    D3DVERTEXELEMENT9 decl[MAX_FVF_DECL_SIZE]{};
    hr = m->GetDeclaration(mesh, decl);
    if (FAILED(hr))
        return hr;
    Position pos;
    if (!pos.describe(decl))
        return D3DERR_INVALIDCALL;
    IDirect3DIndexBuffer9 *indices = nullptr;
    hr = m->GetIndexBuffer(mesh, &indices);
    if (FAILED(hr))
        return hr;
    if (!indices)
        return D3DERR_INVALIDCALL;
    D3DINDEXBUFFER_DESC idesc{};
    hr = IDirect3DIndexBuffer9_GetDesc(indices, &idesc);
    IDirect3DIndexBuffer9_Release(indices);
    if (FAILED(hr))
        return hr;
    const unsigned bytes = idesc.Format == D3DFMT_INDEX16 ? 2 : 4;
    if ((bytes == 4 && idesc.Format != D3DFMT_INDEX32) || patches > idesc.Size / bytes / controls)
        return D3DERR_INVALIDCALL;
    const bool geometry = pos.type != D3DDECLTYPE_UNUSED;
    void *vb = nullptr, *ib = nullptr;
    if (geometry) {
        IDirect3DVertexBuffer9 *buffer = nullptr;
        hr = m->GetVertexBuffer(mesh, &buffer);
        if (FAILED(hr))
            return hr;
        if (!buffer)
            return D3DERR_INVALIDCALL;
        D3DVERTEXBUFFER_DESC desc{};
        hr = IDirect3DVertexBuffer9_GetDesc(buffer, &desc);
        IDirect3DVertexBuffer9_Release(buffer);
        if (FAILED(hr))
            return hr;
        if (vertices > desc.Size / pos.stride)
            return D3DERR_INVALIDCALL;
        hr = m->LockVertexBuffer(mesh, D3DLOCK_READONLY, &vb);
        if (FAILED(hr))
            return hr;
    }
    Scan scan;
    hr = m->LockIndexBuffer(mesh, D3DLOCK_READONLY, &ib);
    if (SUCCEEDED(hr)) {
        if (!ib || (geometry && !vb))
            hr = D3DERR_INVALIDCALL;
        else {
            const x64arm::rtpatch::Surface surface{tri, basis, degree, degree + 1, degree + 1, degree + 1, 0};
            hr = inspect(scan, surface, pos, static_cast<const BYTE *>(vb), static_cast<const BYTE *>(ib),
                         bytes, patches, vertices, controls);
        }
        HRESULT unlock = m->UnlockIndexBuffer(mesh);
        if (SUCCEEDED(hr))
            hr = unlock;
    }
    if (geometry) {
        HRESULT unlock = m->UnlockVertexBuffer(mesh);
        if (SUCCEEDED(hr))
            hr = unlock;
    }
    if (FAILED(hr))
        return hr;
    if (errors && scan.first != UINT32_MAX) {
        hr = report(scan, errors);
        if (FAILED(hr))
            return hr;
    }
    if (bad_vertices)
        *bad_vertices = scan.bad.count;
    if (bad_patches)
        *bad_patches = scan.degenerate;
    return scan.invalid_index || scan.invalid_position || scan.degenerate ? D3DERR_INVALIDCALL : S_OK;
}
