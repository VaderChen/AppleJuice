#pragma once
#include <stdint.h>

enum MfVideoPixelFormat {
    MF_VIDEO_BGRX32, MF_VIDEO_BGRA32, MF_VIDEO_NV12, MF_VIDEO_YUY2, MF_VIDEO_UYVY,
    MF_VIDEO_I420, MF_VIDEO_YV12, MF_VIDEO_BGR24
};

enum {
    MF_VIDEO_BOTTOM_UP = 1,
    MF_VIDEO_FULL_RANGE = 2,
    MF_VIDEO_BT709 = 4,
    MF_VIDEO_OVERLAY_LIMIT = 15
};

typedef struct MfVideoPixels {
    uint32_t width, height, stride, format;
    uint32_t flags, par_x, par_y, plane_rows;
} MfVideoPixels;

typedef struct MfVideoLayer {
    uint32_t identifier;
    float rectangle[4];  // 在主畫面中的位置（正規化）
    float source[4];     // 取用子串流畫面的區域（正規化；顯示孔徑）
} MfVideoLayer;

typedef struct MfVideoOutputLayout {
    uint32_t width, height, border, aspect;
    float source[4];
    int32_t destination[4];
    uint32_t overlay_count;
    MfVideoLayer overlays[MF_VIDEO_OVERLAY_LIMIT];
} MfVideoOutputLayout;

// 客體（applejuice-mf-video-renderer.dll）與宿主以同一份配置交換：大小改變時兩邊必須一起重新產生。
#ifdef __cplusplus
static_assert(sizeof(MfVideoLayer)==36 && sizeof(MfVideoOutputLayout)==592,"MfVideoOutputLayout 配置改變：須重新產生客體映像");
#else
_Static_assert(sizeof(MfVideoLayer)==36 && sizeof(MfVideoOutputLayout)==592,"MfVideoOutputLayout 配置改變：須重新產生客體映像");
#endif

static inline uint64_t mf_video_pixel_bytes(const MfVideoPixels *p) {
    if (!p->width || !p->height || p->width>16384 || p->height>16384 || !p->par_x || !p->par_y ||
        (p->flags&~7U) || p->format>MF_VIDEO_BGR24) return 0;
    const int planar=p->format==MF_VIDEO_NV12 || p->format==MF_VIDEO_I420 || p->format==MF_VIDEO_YV12;
    const int packed=p->format==MF_VIDEO_YUY2 || p->format==MF_VIDEO_UYVY;
    const uint32_t row_pixel=p->format<=MF_VIDEO_BGRA32 ? 4U : p->format==MF_VIDEO_BGR24 ? 3U : packed ? 2U : 1U;
    if (p->stride<p->width*row_pixel || p->plane_rows<p->height || p->plane_rows>16384 ||
        ((planar || packed) && ((p->width&1U) || (p->flags&MF_VIDEO_BOTTOM_UP))) ||
        (planar && ((p->height|p->plane_rows|p->stride)&1U))) return 0;
    const uint64_t base=(uint64_t)p->stride*p->plane_rows;
    const uint64_t size=base+(planar ? base/2 : 0);
    return size<=64U*1024U*1024U ? size : 0;
}
