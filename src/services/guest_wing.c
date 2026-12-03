/* WinG 使用客體 DIB section。像素與圖形物件均由共用 GDI 持有。 */
#include <windows.h>

/* 固定的 WinG 色表，位元組依序是 PALETTEENTRY 的紅、綠、藍與旗標。
   舊程式會直接以 SDK 的色立方索引存取，保留系統色與灰階的原始位置。 */
static const struct {
    WORD version, count;
    DWORD entries[256];
} halftone = {
    0x300, 256, {
        0x00000000, 0x00000080, 0x00008000, 0x00008080, 0x00800000, 0x00800080, 0x00808000, 0x00c0c0c0,
        0x00c0dcc0, 0x00f0caa6, 0x04040404, 0x04080808, 0x040c0c0c, 0x04111111, 0x04161616, 0x041c1c1c,
        0x04222222, 0x04292929, 0x04555555, 0x044d4d4d, 0x04424242, 0x04393939, 0x04807cff, 0x045050ff,
        0x049300d6, 0x04ffeccc, 0x04c6d6ef, 0x04d6e7e7, 0x0490a9ad, 0x04000033, 0x04000066, 0x04000099,
        0x040000cc, 0x04003300, 0x04003333, 0x04003366, 0x04003399, 0x040033cc, 0x040033ff, 0x04006600,
        0x04006633, 0x04006666, 0x04006699, 0x040066cc, 0x040066ff, 0x04009900, 0x04009933, 0x04009966,
        0x04009999, 0x040099cc, 0x040099ff, 0x0400cc00, 0x0400cc33, 0x0400cc66, 0x0400cc99, 0x0400cccc,
        0x0400ccff, 0x0400ff66, 0x0400ff99, 0x0400ffcc, 0x04330000, 0x04330033, 0x04330066, 0x04330099,
        0x043300cc, 0x043300ff, 0x04333300, 0x04333333, 0x04333366, 0x04333399, 0x043333cc, 0x043333ff,
        0x04336600, 0x04336633, 0x04336666, 0x04336699, 0x043366cc, 0x043366ff, 0x04339900, 0x04339933,
        0x04339966, 0x04339999, 0x043399cc, 0x043399ff, 0x0433cc00, 0x0433cc33, 0x0433cc66, 0x0433cc99,
        0x0433cccc, 0x0433ccff, 0x0433ff33, 0x0433ff66, 0x0433ff99, 0x0433ffcc, 0x0433ffff, 0x04660000,
        0x04660033, 0x04660066, 0x04660099, 0x046600cc, 0x046600ff, 0x04663300, 0x04663333, 0x04663366,
        0x04663399, 0x046633cc, 0x046633ff, 0x04666600, 0x04666633, 0x04666666, 0x04666699, 0x046666cc,
        0x04669900, 0x04669933, 0x04669966, 0x04669999, 0x046699cc, 0x046699ff, 0x0466cc00, 0x0466cc33,
        0x0466cc99, 0x0466cccc, 0x0466ccff, 0x0466ff00, 0x0466ff33, 0x0466ff99, 0x0466ffcc, 0x04cc00ff,
        0x04ff00cc, 0x04999900, 0x04993399, 0x04990099, 0x049900cc, 0x04990000, 0x04993333, 0x04990066,
        0x049933cc, 0x049900ff, 0x04996600, 0x04996633, 0x04993366, 0x04996699, 0x049966cc, 0x049933ff,
        0x04999933, 0x04999966, 0x04999999, 0x049999cc, 0x049999ff, 0x0499cc00, 0x0499cc33, 0x0466cc66,
        0x0499cc99, 0x0499cccc, 0x0499ccff, 0x0499ff00, 0x0499ff33, 0x0499cc66, 0x0499ff99, 0x0499ffcc,
        0x0499ffff, 0x04cc0000, 0x04990033, 0x04cc0066, 0x04cc0099, 0x04cc00cc, 0x04993300, 0x04cc3333,
        0x04cc3366, 0x04cc3399, 0x04cc33cc, 0x04cc33ff, 0x04cc6600, 0x04cc6633, 0x04996666, 0x04cc6699,
        0x04cc66cc, 0x049966ff, 0x04cc9900, 0x04cc9933, 0x04cc9966, 0x04cc9999, 0x04cc99cc, 0x04cc99ff,
        0x04cccc00, 0x04cccc33, 0x04cccc66, 0x04cccc99, 0x04cccccc, 0x04ccccff, 0x04ccff00, 0x04ccff33,
        0x0499ff66, 0x04ccff99, 0x04ccffcc, 0x04ccffff, 0x04cc0033, 0x04ff0066, 0x04ff0099, 0x04cc3300,
        0x04ff3333, 0x04ff3366, 0x04ff3399, 0x04ff33cc, 0x04ff33ff, 0x04ff6600, 0x04ff6633, 0x04cc6666,
        0x04ff6699, 0x04ff66cc, 0x04cc66ff, 0x04ff9900, 0x04ff9933, 0x04ff9966, 0x04ff9999, 0x04ff99cc,
        0x04ff99ff, 0x04ffcc00, 0x04ffcc33, 0x04ffcc66, 0x04ffcc99, 0x04ffcccc, 0x04ffccff, 0x04ffff33,
        0x04ccff66, 0x04ffff99, 0x04ffffcc, 0x046666ff, 0x0466ff66, 0x0466ffff, 0x04ff6666, 0x04ff66ff,
        0x04ffff66, 0x042100a5, 0x045f5f5f, 0x04777777, 0x04868686, 0x04969696, 0x04cbcbcb, 0x04b2b2b2,
        0x04d7d7d7, 0x04dddddd, 0x04e3e3e3, 0x04eaeaea, 0x04f1f1f1, 0x04f8f8f8, 0x00f0fbff, 0x00a4a0a0,
        0x00808080, 0x000000ff, 0x0000ff00, 0x0000ffff, 0x00ff0000, 0x00ff00ff, 0x00ffff00, 0x00ffffff,
    }
};

/* 每軸六階，紅色為最低位。色立方缺少的四個角鄰色就近對應系統綠／藍。 */
static const BYTE cube_index[216] = {
      0,  29,  30,  31,  32, 249,  33,  34,  35,  36,  37,  38,  39,  40,  41,  42,  43,  44,
     45,  46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  56, 250, 250,  57,  58,  59, 251,
     60,  61,  62,  63,  64,  65,  66,  67,  68,  69,  70,  71,  72,  73,  74,  75,  76,  77,
     78,  79,  80,  81,  82,  83,  84,  85,  86,  87,  88,  89, 250,  90,  91,  92,  93,  94,
     95,  96,  97,  98,  99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 227,
    112, 113, 114, 115, 116, 117, 118, 119, 151, 120, 121, 122, 123, 124, 228, 125, 126, 229,
    133, 162, 135, 131, 132, 137, 166, 134, 140, 130, 136, 143, 138, 139, 174, 141, 142, 177,
    129, 144, 145, 146, 147, 148, 149, 150, 157, 152, 153, 154, 155, 156, 192, 158, 159, 160,
    161, 196, 163, 164, 165, 127, 199, 167, 168, 169, 170, 171, 172, 173, 207, 175, 176, 210,
    178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 224, 193, 194, 195,
    252, 252, 197, 198, 128, 253, 252, 200, 201, 202, 203, 204, 205, 206, 230, 208, 209, 231,
    211, 212, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 254, 223, 232, 225, 226, 255,
};

HDC WINAPI WinGCreateDC(void) {
    return CreateCompatibleDC(NULL);
}

BOOL WINAPI WinGRecommendDIBFormat(BITMAPINFO *info) {
    if (!info) return FALSE;
    /* 索引色相容應用可直接使用 256 色表。客體直接繪製時由首列往下走訪。 */
    info->bmiHeader = (BITMAPINFOHEADER){
        .biSize = sizeof(BITMAPINFOHEADER), .biWidth = 320, .biHeight = -1,
        .biPlanes = 1, .biBitCount = 8, .biCompression = BI_RGB
    };
    return TRUE;
}

HBITMAP WINAPI WinGCreateBitmap(HDC dc, const BITMAPINFO *info, void **pixels) {
    void *discard;
    return CreateDIBSection(dc, info, DIB_RGB_COLORS, pixels ? pixels : &discard, NULL, 0);
}

void *WINAPI WinGGetDIBPointer(HBITMAP bitmap, BITMAPINFO *info) {
    DIBSECTION section;
    if (GetObjectW(bitmap, sizeof(section), &section) != sizeof(section) || !section.dsBm.bmBits)
        return NULL;
    if (info) {
        info->bmiHeader = section.dsBmih;
        if (section.dsBmih.biCompression == BI_BITFIELDS)
            __builtin_memcpy(info->bmiColors, section.dsBitfields, sizeof(section.dsBitfields));
    }
    return section.dsBm.bmBits;
}

UINT WINAPI WinGGetDIBColorTable(HDC dc, UINT first, UINT count, RGBQUAD *colors) {
    return GetDIBColorTable(dc, first, count, colors);
}

UINT WINAPI WinGSetDIBColorTable(HDC dc, UINT first, UINT count, const RGBQUAD *colors) {
    return SetDIBColorTable(dc, first, count, colors);
}

HPALETTE WINAPI WinGCreateHalftonePalette(void) {
    return CreatePalette((const LOGPALETTE *)&halftone);
}

enum { dispersed4, dispersed8, clustered4 };

static BYTE dither_threshold(unsigned x, unsigned y, int style) {
    /* 叢集點由中心向外擴張。分散點依 2×2 Bayer 象限遞迴排列。 */
    static const BYTE clustered[4][4] = {
        {13, 1, 3, 9}, {11, 5, 7, 15}, {2, 8, 12, 0}, {6, 14, 10, 4}
    };
    if (style == clustered4) return (BYTE)(clustered[x & 3][y & 3] * 51 / 16);
    unsigned side = style == dispersed8 ? 8 : 4;
    unsigned a = style == dispersed8 ? x : y;
    unsigned b = style == dispersed8 ? y : x;
    unsigned rank = 0;
    for (unsigned bit = 1; bit < side; bit *= 2) {
        unsigned column = !!(a & bit), row = !!(b & bit);
        rank = 4 * rank + 2 * (row ^ column) + row;
    }
    return (BYTE)(rank * 51 / (side * side));
}

static unsigned cube_level(BYTE channel, BYTE threshold) {
    return channel / 51 + (channel % 51 > threshold);
}

HBRUSH WINAPI WinGCreateHalftoneBrush(HDC dc, COLORREF color, int style) {
    if (style < dispersed4 || style > clustered4) return NULL;
    color = GetNearestColor(dc, color);
    if (color == CLR_INVALID) return NULL;
    struct {
        BITMAPINFOHEADER header;
        RGBQUAD pixels[8][8];
    } pattern;
    pattern.header = (BITMAPINFOHEADER){
        .biSize = sizeof(BITMAPINFOHEADER), .biWidth = 8, .biHeight = -8,
        .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB
    };
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            BYTE t = dither_threshold(x, y, style);
            unsigned index = cube_level(GetRValue(color), t) + 6 * cube_level(GetGValue(color), t)
                           + 36 * cube_level(GetBValue(color), t);
            DWORD rgb = halftone.entries[cube_index[index]];
            pattern.pixels[y][x] = (RGBQUAD){GetBValue(rgb), GetGValue(rgb), GetRValue(rgb), 0};
        }
    }
    return CreateDIBPatternBrushPt(&pattern, DIB_RGB_COLORS);
}

BOOL WINAPI WinGBitBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy) {
    return BitBlt(dst, x, y, w, h, src, sx, sy, SRCCOPY);
}

BOOL WINAPI WinGStretchBlt(HDC dst, int x, int y, int w, int h,
                           HDC src, int sx, int sy, int sw, int sh) {
    int previous = SetStretchBltMode(dst, COLORONCOLOR);
    if (!previous) return FALSE;
    BOOL ok = StretchBlt(dst, x, y, w, h, src, sx, sy, sw, sh, SRCCOPY);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    SetStretchBltMode(dst, previous);
    if (!ok) SetLastError(error);
    return ok;
}
