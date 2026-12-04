#pragma once

#include <stdint.h>

enum {
    MF_MUX_MP4 = 0,
    MF_MUX_FRAGMENTED = 1,
    MF_MUX_3GP = 2
};

enum {
    MF_MUX_CLEAN_POINT_SET = 1,
    MF_MUX_CLEAN_POINT = 2
};

struct MfMuxPacketTime {
    int64_t pts, dts;
    uint64_t duration;
    uint32_t flags;
    uint32_t reserved;
};

struct MfMuxPatch {
    uint64_t offset, size;
};
