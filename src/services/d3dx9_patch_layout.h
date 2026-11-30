#pragma once
#include <stdint.h>

/* 宿主細分與常駐客體的容量查詢共用同一組邊、內點及面數。 */
struct D3dxPatchLayout {
    unsigned sides, width, height, vertices, faces;
    unsigned edges[4];
};

static inline int d3dx_patch_layout(unsigned sides, const float *factors, struct D3dxPatchLayout *layout)
{
    uint64_t boundary = 0;
    layout->sides = sides;
    for (unsigned i = 0; i < sides; ++i) {
        const float value = factors[i];
        if (!(value >= 1 && value < 4294967296.0f))
            return 0;
        const unsigned whole = (unsigned)value;
        layout->edges[i] = whole + (value > (float)whole);
        boundary += layout->edges[i];
    }
    const unsigned *edges = layout->edges;
    unsigned w = edges[0] > edges[2] ? edges[0] : edges[2];
    unsigned h;
    uint64_t interior;
    if (sides == 3) {
        if (edges[1] > w) w = edges[1];
        h = w;
        interior = w > 2 ? (uint64_t)(w - 2) * (w - 1) / 2 : 0;
    } else {
        h = edges[1] > edges[3] ? edges[1] : edges[3];
        interior = (uint64_t)(w - 1) * (h - 1);
    }
    if (boundary > UINT32_MAX || interior > UINT32_MAX || boundary + interior > UINT32_MAX ||
        boundary + 2 * interior - 2 > UINT32_MAX)
        return 0;
    layout->width = w;
    layout->height = h;
    layout->vertices = (unsigned)(boundary + interior);
    layout->faces = (unsigned)(boundary + 2 * interior - 2);
    return 1;
}
