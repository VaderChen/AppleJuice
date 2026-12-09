// CDrawingManager（x86 版面 8 位元組：虛擬表＋CDC 參考）：陰影、漸層、反鋸齒線與橢圓、HSL／HSV 色彩轉換。
// 像素運算在 32 位元由下而上的 DIB（與 CreateBitmap_32 相同）進行，再以 BitBlt／GdiAlphaBlend 交回目標 DC；
// 純色填滿與外框直接交給 GDI，由宿主繪圖後端處理。數學函式取自引擎內建的 ucrtbase。
#include <math.h>

typedef struct MfcDrawingManager {
    const MfcSlot *vtable;
    MfcDC *dc;
} MfcDrawingManager;

static MfcDrawingManager *MFC_THISCALL drawing_manager_delete(MfcDrawingManager *manager, unsigned flags);
static const MfcSlot drawing_manager_vtable[] = {MFC_SLOT(drawing_manager_delete)};

MfcDrawingManager *MFC_THISCALL MfcDrawingManagerConstruct(MfcDrawingManager *manager, MfcDC *dc) {
    manager->dc = dc;
    manager->vtable = drawing_manager_vtable;
    return manager;
}

void MFC_THISCALL MfcDrawingManagerDestruct(MfcDrawingManager *manager) {
    manager->vtable = drawing_manager_vtable;
}

static MfcDrawingManager *MFC_THISCALL drawing_manager_delete(MfcDrawingManager *manager, unsigned flags) {
    MfcDrawingManagerDestruct(manager);
    if (flags & 1)
        MfcOperatorDelete(manager);
    return manager;
}

static HDC drawing_dc(const MfcDrawingManager *manager) {
    return manager->dc ? manager->dc->handle : NULL;
}

// COLORREF（0x00BBGGRR）與 DIB 像素（0xAARRGGBB）互換紅藍位元組。
static DWORD drawing_bgr(COLORREF color) {
    return (DWORD)GetRValue(color) << 16 | (DWORD)GetGValue(color) << 8 | GetBValue(color);
}

static BYTE drawing_clamp(int value) {
    return (BYTE)(value > 255 ? 255 : value);
}

static int drawing_min(int left, int right) { return left < right ? left : right; }
static int drawing_max(int left, int right) { return left > right ? left : right; }

static void drawing_fill(HDC dc, const RECT *rect, COLORREF color) {
    if (rect->right <= rect->left || rect->bottom <= rect->top)
        return;
    HBRUSH brush = CreateSolidBrush(color);
    if (brush) {
        FillRect(dc, rect, brush);
        DeleteObject(brush);
    }
}

// 低色彩深度螢幕的替代畫法：以 COLOR_BTNFACE／COLOR_BTNHIGHLIGHT 交錯的半色調填滿。
static BOOL drawing_low_color(void) {
    HDC screen = GetDC(NULL);
    int bits = screen ? GetDeviceCaps(screen, BITSPIXEL) * GetDeviceCaps(screen, PLANES) : 32;
    if (screen)
        ReleaseDC(NULL, screen);
    return bits <= 8;
}

static void drawing_fill_dithered(HDC dc, const RECT *rect) {
    MfcGdiObject *brush = MfcDCGetHalftoneBrush();
    if (!brush || !brush->handle)
        return;
    COLORREF text = SetTextColor(dc, GetSysColor(COLOR_BTNFACE));
    COLORREF back = SetBkColor(dc, GetSysColor(COLOR_BTNHIGHLIGHT));
    FillRect(dc, rect, (HBRUSH)brush->handle);
    SetTextColor(dc, text);
    SetBkColor(dc, back);
}

HBITMAP WINAPI MfcDrawingManagerCreateBitmap32(const SIZE *size, void **bits) {
    if (bits)
        *bits = NULL;
    if (size->cx <= 0 || !size->cy)
        return NULL;
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size->cx;
    info.bmiHeader.biHeight = size->cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *pixels = NULL;
    HBITMAP bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    if (bitmap && pixels && bits)
        *bits = pixels;
    return bitmap;
}

// 轉成 32 位元 DIB：32 位元來源直接複製位元，其他格式經 BitBlt 轉換並依透明色設定 alpha。
HBITMAP WINAPI MfcDrawingManagerCreateBitmap32FromBitmap(HBITMAP source, COLORREF transparent) {
    BITMAP info;
    if (!source || !GetObjectW(source, sizeof(info), &info) || !info.bmBits)
        return NULL;
    SIZE size = {info.bmWidth, info.bmHeight};
    DWORD *bits = NULL;
    HBITMAP result = MfcDrawingManagerCreateBitmap32(&size, (void **)&bits);
    if (!result)
        return NULL;
    int height = info.bmHeight < 0 ? -info.bmHeight : info.bmHeight;
    size_t count = (size_t)info.bmWidth * (size_t)height;
    // 直接讀寫 DIB 記憶體前完成 GDI 批次（GdiFlush 契約）。
    GdiFlush();
    if (info.bmBitsPixel == 32) {
        memcpy(bits, info.bmBits, count * 4);
        return result;
    }
    HDC source_dc = CreateCompatibleDC(NULL);
    HGDIOBJ source_previous = source_dc ? SelectObject(source_dc, source) : NULL;
    if (source_previous) {
        HDC target_dc = CreateCompatibleDC(NULL);
        HGDIOBJ target_previous = target_dc ? SelectObject(target_dc, result) : NULL;
        BitBlt(target_dc, 0, 0, info.bmWidth, height, source_dc, 0, 0, SRCCOPY);
        GdiFlush();
        if (target_previous)
            SelectObject(target_dc, target_previous);
        SelectObject(source_dc, source_previous);
        // GDI 轉入 32 位元時 alpha 位元組未定義，只比對 RGB。
        if (transparent == (COLORREF)-1) {
            for (size_t index = 0; index < count; ++index)
                bits[index] |= 0xff000000;
        } else {
            DWORD key = drawing_bgr(transparent);
            for (size_t index = 0; index < count; ++index)
                bits[index] = (bits[index] & 0xffffff) == key ? 0 : bits[index] | 0xff000000;
        }
        if (target_dc)
            DeleteDC(target_dc);
    }
    if (source_dc)
        DeleteDC(source_dc);
    return result;
}

// 暫存畫面：選入記憶體 DC 的 32 位元 DIB；像素座標以左上為原點。
typedef struct DrawingSurface {
    HDC memory;
    HBITMAP bitmap;
    HGDIOBJ previous;
    DWORD *bits;
    int width, height;
} DrawingSurface;

static BOOL drawing_surface_open(DrawingSurface *surface, HDC target, int width, int height) {
    memset(surface, 0, sizeof(*surface));
    if (width <= 0 || height <= 0)
        return FALSE;
    SIZE size = {width, height};
    surface->bitmap = MfcDrawingManagerCreateBitmap32(&size, (void **)&surface->bits);
    if (!surface->bitmap)
        return FALSE;
    surface->memory = surface->bits ? CreateCompatibleDC(target) : NULL;
    if (!surface->memory) {
        DeleteObject(surface->bitmap);
        surface->bitmap = NULL;
        return FALSE;
    }
    surface->previous = SelectObject(surface->memory, surface->bitmap);
    surface->width = width;
    surface->height = height;
    return TRUE;
}

static void drawing_surface_close(DrawingSurface *surface) {
    if (surface->memory) {
        if (surface->previous)
            SelectObject(surface->memory, surface->previous);
        DeleteDC(surface->memory);
    }
    if (surface->bitmap)
        DeleteObject(surface->bitmap);
    memset(surface, 0, sizeof(*surface));
}

static DWORD *drawing_pixel(const DrawingSurface *surface, int x, int y) {
    return surface->bits + (size_t)(surface->height - 1 - y) * (size_t)surface->width + (size_t)x;
}

// 擷取後直接讀寫像素，先以 GdiFlush 完成批次中的 BitBlt。
static void drawing_surface_capture(DrawingSurface *surface, HDC source, int x, int y) {
    BitBlt(surface->memory, 0, 0, surface->width, surface->height, source, x, y, SRCCOPY);
    GdiFlush();
}

static void drawing_surface_put(const DrawingSurface *surface, HDC target, int x, int y) {
    BitBlt(target, x, y, surface->width, surface->height, surface->memory, 0, 0, SRCCOPY);
}

// 以預乘 alpha 合成到目標 DC（與 DrawAlpha 相同的 BLENDFUNCTION）。
static void drawing_surface_blend(const DrawingSurface *surface, HDC target, int x, int y) {
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    GdiAlphaBlend(target, x, y, surface->width, surface->height, surface->memory, 0, 0, surface->width,
                  surface->height, blend);
}

// 把覆蓋率 coverage（0～1）的顏色疊加到預乘像素上。
static void drawing_accumulate(DWORD *pixel, COLORREF color, double coverage) {
    if (coverage <= 0)
        return;
    if (coverage > 1)
        coverage = 1;
    double alpha = (*pixel >> 24) / 255.0, remain = 1 - alpha;
    double add = coverage < remain ? coverage : remain;
    if (add <= 0)
        return;
    int a = (int)((alpha + add) * 255 + 0.5);
    int r = (int)((*pixel >> 16 & 0xff) + GetRValue(color) * add + 0.5);
    int g = (int)((*pixel >> 8 & 0xff) + GetGValue(color) * add + 0.5);
    int b = (int)((*pixel & 0xff) + GetBValue(color) * add + 0.5);
    *pixel = (DWORD)drawing_clamp(a) << 24 | (DWORD)drawing_clamp(r) << 16 | (DWORD)drawing_clamp(g) << 8 |
             drawing_clamp(b);
}

void MFC_THISCALL MfcDrawingManagerDrawAlpha(MfcDrawingManager *manager, MfcDC *target, const RECT *target_rect,
                                             MfcDC *source, const RECT *source_rect) {
    (void)manager;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    GdiAlphaBlend(target->handle, target_rect->left, target_rect->top, target_rect->right - target_rect->left,
                  target_rect->bottom - target_rect->top, source ? source->handle : NULL, source_rect->left,
                  source_rect->top, source_rect->right - source_rect->left, source_rect->bottom - source_rect->top,
                  blend);
}

static RECT drawing_normalized(const RECT *rect) {
    RECT area = *rect;
    if (area.left > area.right) {
        LONG swap = area.left;
        area.left = area.right;
        area.right = swap;
    }
    if (area.top > area.bottom) {
        LONG swap = area.top;
        area.top = area.bottom;
        area.bottom = swap;
    }
    return area;
}

// 實心矩形加一像素外框；任一顏色為 -1 表示不畫該部分。
void MFC_THISCALL MfcDrawingManagerDrawRect(MfcDrawingManager *manager, const RECT *rect, COLORREF fill,
                                            COLORREF line) {
    if (fill == (COLORREF)-1 && line == (COLORREF)-1)
        return;
    RECT area = drawing_normalized(rect);
    if (area.right == area.left || area.bottom == area.top)
        return;
    HDC dc = drawing_dc(manager);
    if (fill != (COLORREF)-1)
        drawing_fill(dc, &area, fill);
    if (line != (COLORREF)-1) {
        HBRUSH brush = CreateSolidBrush(line);
        if (brush) {
            FrameRect(dc, &area, brush);
            DeleteObject(brush);
        }
    }
}

// 列 y 上半徑 (a, b) 的橢圓水平範圍；回傳 FALSE 表示該列不在橢圓內。
static BOOL drawing_ellipse_span(double center_x, double center_y, double a, double b, double y, double *left,
                                 double *right) {
    if (a <= 0 || b <= 0)
        return FALSE;
    double dy = (y - center_y) / b, inside = 1 - dy * dy;
    if (inside <= 0)
        return FALSE;
    double half = a * sqrt(inside);
    *left = center_x - half;
    *right = center_x + half;
    return TRUE;
}

static double drawing_overlap(double left, double right, int x) {
    double from = left > x ? left : x, to = right < x + 1 ? right : x + 1;
    return to > from ? to - from : 0;
}

enum { drawing_ellipse_rows = 4 };

// 反鋸齒橢圓：每列取 4 條取樣線、水平方向精確計算覆蓋，外框寬一像素，結果以預乘 alpha 合成。
void MFC_THISCALL MfcDrawingManagerDrawEllipse(MfcDrawingManager *manager, const RECT *rect, COLORREF fill,
                                               COLORREF line) {
    if (fill == (COLORREF)-1 && line == (COLORREF)-1)
        return;
    RECT area = drawing_normalized(rect);
    int width = area.right - area.left, height = area.bottom - area.top;
    HDC dc = drawing_dc(manager);
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, width, height))
        return;
    double a = width / 2.0, b = height / 2.0, inner_a = a - 1, inner_b = b - 1;
    BOOL has_line = line != (COLORREF)-1;
    for (int y = 0; y < height; ++y) {
        double outer_left[drawing_ellipse_rows], outer_right[drawing_ellipse_rows];
        double inner_left[drawing_ellipse_rows], inner_right[drawing_ellipse_rows];
        BOOL outer_hit[drawing_ellipse_rows], inner_hit[drawing_ellipse_rows];
        for (int row = 0; row < drawing_ellipse_rows; ++row) {
            double sample = y + (row + 0.5) / drawing_ellipse_rows;
            outer_hit[row] = drawing_ellipse_span(a, b, a, b, sample, &outer_left[row], &outer_right[row]);
            inner_hit[row] = has_line &&
                drawing_ellipse_span(a, b, inner_a, inner_b, sample, &inner_left[row], &inner_right[row]);
        }
        for (int x = 0; x < width; ++x) {
            double outer = 0, inner = 0;
            for (int row = 0; row < drawing_ellipse_rows; ++row) {
                if (outer_hit[row])
                    outer += drawing_overlap(outer_left[row], outer_right[row], x);
                if (inner_hit[row])
                    inner += drawing_overlap(inner_left[row], inner_right[row], x);
            }
            outer /= drawing_ellipse_rows;
            inner /= drawing_ellipse_rows;
            DWORD *pixel = drawing_pixel(&surface, x, y);
            if (has_line) {
                if (fill != (COLORREF)-1)
                    drawing_accumulate(pixel, fill, inner);
                drawing_accumulate(pixel, line, outer - inner);
            } else {
                drawing_accumulate(pixel, fill, outer);
            }
        }
    }
    drawing_surface_blend(&surface, dc, area.left, area.top);
    drawing_surface_close(&surface);
}

// 一像素寬直線（含兩端點，Bresenham），以 alpha 合成到外接矩形。
void MFC_THISCALL MfcDrawingManagerDrawLine(MfcDrawingManager *manager, int x1, int y1, int x2, int y2,
                                            COLORREF line) {
    if (line == (COLORREF)-1)
        return;
    int dx = x2 - x1 < 0 ? x1 - x2 : x2 - x1, dy = y2 - y1 < 0 ? y1 - y2 : y2 - y1;
    if (!dx && !dy)
        return;
    int left = drawing_min(x1, x2), top = drawing_min(y1, y2);
    HDC dc = drawing_dc(manager);
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, dx + 1, dy + 1))
        return;
    DWORD color = 0xff000000 | drawing_bgr(line);
    int x = x1, y = y1, step_x = x2 >= x1 ? 1 : -1, step_y = y2 >= y1 ? 1 : -1, error = dx - dy;
    for (;;) {
        *drawing_pixel(&surface, x - left, y - top) = color;
        if (x == x2 && y == y2)
            break;
        int twice = 2 * error;
        if (twice > -dy) {
            error -= dy;
            x += step_x;
        }
        if (twice < dx) {
            error += dx;
            y += step_y;
        }
    }
    drawing_surface_blend(&surface, dc, left, top);
    drawing_surface_close(&surface);
}

typedef struct DrawingAntialiasLine {
    DrawingSurface *surface;
    int left, top;
    BOOL steep;
    COLORREF color;
} DrawingAntialiasLine;

static void drawing_antialias_plot(const DrawingAntialiasLine *line, int major, int minor, double coverage) {
    int x = line->steep ? minor : major, y = line->steep ? major : minor;
    x -= line->left;
    y -= line->top;
    if (x < 0 || y < 0 || x >= line->surface->width || y >= line->surface->height)
        return;
    drawing_accumulate(drawing_pixel(line->surface, x, y), line->color, coverage);
}

static double drawing_fraction(double value) { return value - floor(value); }

// 反鋸齒直線（Xiaolin Wu）：浮點端點，每個主軸位置以兩個像素分配覆蓋率。
void MFC_THISCALL MfcDrawingManagerDrawLineA(MfcDrawingManager *manager, double x1, double y1, double x2,
                                             double y2, COLORREF color) {
    if (color == (COLORREF)-1 || (x2 - x1 == 0 && y2 - y1 == 0))
        return;
    int left = (int)floor(x1 < x2 ? x1 : x2) - 1, top = (int)floor(y1 < y2 ? y1 : y2) - 1;
    int right = (int)ceil(x1 > x2 ? x1 : x2) + 2, bottom = (int)ceil(y1 > y2 ? y1 : y2) + 2;
    HDC dc = drawing_dc(manager);
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, right - left, bottom - top))
        return;
    DrawingAntialiasLine line = {&surface, left, top, fabs(y2 - y1) > fabs(x2 - x1), color};
    if (line.steep) {
        double swap = x1; x1 = y1; y1 = swap;
        swap = x2; x2 = y2; y2 = swap;
    }
    if (x1 > x2) {
        double swap = x1; x1 = x2; x2 = swap;
        swap = y1; y1 = y2; y2 = swap;
    }
    double gradient = x2 - x1 == 0 ? 1 : (y2 - y1) / (x2 - x1);
    double end_x = floor(x1 + 0.5), end_y = y1 + gradient * (end_x - x1), gap = 1 - drawing_fraction(x1 + 0.5);
    int first = (int)end_x, first_minor = (int)floor(end_y);
    drawing_antialias_plot(&line, first, first_minor, (1 - drawing_fraction(end_y)) * gap);
    drawing_antialias_plot(&line, first, first_minor + 1, drawing_fraction(end_y) * gap);
    double intersection = end_y + gradient;
    end_x = floor(x2 + 0.5);
    end_y = y2 + gradient * (end_x - x2);
    gap = drawing_fraction(x2 + 0.5);
    int last = (int)end_x, last_minor = (int)floor(end_y);
    if (last != first) {
        drawing_antialias_plot(&line, last, last_minor, (1 - drawing_fraction(end_y)) * gap);
        drawing_antialias_plot(&line, last, last_minor + 1, drawing_fraction(end_y) * gap);
    }
    for (int major = first + 1; major < last; ++major) {
        int minor = (int)floor(intersection);
        drawing_antialias_plot(&line, major, minor, 1 - drawing_fraction(intersection));
        drawing_antialias_plot(&line, major, minor + 1, drawing_fraction(intersection));
        intersection += gradient;
    }
    drawing_surface_blend(&surface, dc, left, top);
    drawing_surface_close(&surface);
}

static int drawing_channel_mix(int start, int finish, int step, int steps) {
    return ((steps - step) * start + step * finish) / steps;
}

static COLORREF drawing_color_mix(COLORREF start, COLORREF finish, int step, int steps) {
    return RGB(drawing_channel_mix(GetRValue(start), GetRValue(finish), step, steps),
               drawing_channel_mix(GetGValue(start), GetGValue(finish), step, steps),
               drawing_channel_mix(GetBValue(start), GetBValue(finish), step, steps));
}

enum { drawing_gradient_steps = 64 };

// 64 段線性漸層；水平（bHorz）時起始色在下、結束色在上，垂直時起始色在左。兩端可保留純色區（百分比）。
void MFC_THISCALL MfcDrawingManagerFillGradient(MfcDrawingManager *manager, RECT rect, COLORREF start,
                                                COLORREF finish, BOOL horizontal, int start_flat, int end_flat) {
    HDC dc = drawing_dc(manager);
    if (start == finish) {
        drawing_fill(dc, &rect, start);
        return;
    }
    if (start_flat > 0) {
        RECT band = rect;
        if (horizontal) {
            band.bottom = rect.top + (rect.bottom - rect.top) * start_flat / 100;
            rect.top = band.bottom;
            drawing_fill(dc, &band, finish);
        } else {
            band.right = rect.left + (rect.right - rect.left) * start_flat / 100;
            rect.left = band.right;
            drawing_fill(dc, &band, start);
        }
    }
    if (end_flat > 0) {
        RECT band = rect;
        if (horizontal) {
            band.top = rect.bottom - (rect.bottom - rect.top) * end_flat / 100;
            rect.bottom = band.top;
            drawing_fill(dc, &band, start);
        } else {
            band.left = rect.right - (rect.right - rect.left) * end_flat / 100;
            rect.right = band.left;
            drawing_fill(dc, &band, finish);
        }
    }
    if (start_flat + end_flat > 100)
        return;
    for (int step = 0; step < drawing_gradient_steps; ++step) {
        RECT band = rect;
        if (horizontal) {
            int span = rect.bottom - rect.top;
            band.top = rect.bottom - ((span * (step + 1)) >> 6);
            band.bottom = rect.bottom - ((span * step) >> 6);
        } else {
            int span = rect.right - rect.left;
            band.left = rect.left + ((span * step) >> 6);
            band.right = rect.left + ((span * (step + 1)) >> 6);
        }
        drawing_fill(dc, &band, drawing_color_mix(start, finish, step, drawing_gradient_steps));
    }
}

// 任意角度漸層：0／90／180／270 度轉為 FillGradient，其餘角度逐像素投影到漸層方向（與 FillGradient 同為 64 段）。
void MFC_THISCALL MfcDrawingManagerFillGradient2(MfcDrawingManager *manager, RECT rect, COLORREF start,
                                                 COLORREF finish, int angle) {
    HDC dc = drawing_dc(manager);
    if (start == finish) {
        drawing_fill(dc, &rect, start);
        return;
    }
    switch (angle) {
    case 0: MfcDrawingManagerFillGradient(manager, rect, start, finish, FALSE, 0, 0); return;
    case 90: MfcDrawingManagerFillGradient(manager, rect, start, finish, TRUE, 0, 0); return;
    case 180: MfcDrawingManagerFillGradient(manager, rect, finish, start, FALSE, 0, 0); return;
    case 270: MfcDrawingManagerFillGradient(manager, rect, finish, start, TRUE, 0, 0); return;
    default: break;
    }
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, width, height))
        return;
    double radians = angle * 3.141592653589793 / 180, cosine = cos(radians), sine = sin(radians);
    double reach = (fabs(width * cosine) + fabs(height * sine)) / 2;
    for (int y = 0; y < height; ++y) {
        double offset_y = y + 0.5 - height / 2.0;
        for (int x = 0; x < width; ++x) {
            double projection = (x + 0.5 - width / 2.0) * cosine - offset_y * sine;
            int step = reach > 0 ? (int)((projection + reach) / (2 * reach) * drawing_gradient_steps) : 0;
            step = drawing_max(0, drawing_min(drawing_gradient_steps - 1, step));
            *drawing_pixel(&surface, x, y) =
                0xff000000 | drawing_bgr(drawing_color_mix(start, finish, step, drawing_gradient_steps));
        }
    }
    drawing_surface_put(&surface, dc, rect.left, rect.top);
    drawing_surface_close(&surface);
}

// 兩段漸層：依 percentage 把矩形切成上／下（水平）或左／右兩半，各自填入一組漸層。
void MFC_THISCALL MfcDrawingManagerFill4ColorsGradient(MfcDrawingManager *manager, RECT rect, COLORREF start1,
                                                       COLORREF finish1, COLORREF start2, COLORREF finish2,
                                                       BOOL horizontal, int percentage) {
    RECT first = rect, second = rect;
    if (horizontal) {
        first.bottom = second.top = rect.top + (rect.bottom - rect.top) * percentage / 100;
    } else {
        first.right = second.left = rect.left + (rect.right - rect.left) * percentage / 100;
    }
    MfcDrawingManagerFillGradient(manager, first, start1, finish1, horizontal, 0, 0);
    MfcDrawingManagerFillGradient(manager, second, start2, finish2, horizontal, 0, 0);
}

// 把目前畫面的 alpha 位元組 OR 上指定值（供 32 位元 DIB 目標使用）。
void MFC_THISCALL MfcDrawingManagerFillAlpha(MfcDrawingManager *manager, const RECT *rect, BYTE value) {
    HDC dc = drawing_dc(manager);
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, rect->right - rect->left, rect->bottom - rect->top))
        return;
    drawing_surface_capture(&surface, dc, rect->left, rect->top);
    DWORD alpha = (DWORD)value << 24;
    size_t count = (size_t)surface.width * (size_t)surface.height;
    for (size_t index = 0; index < count; ++index)
        surface.bits[index] |= alpha;
    drawing_surface_put(&surface, dc, rect->left, rect->top);
    drawing_surface_close(&surface);
}

COLORREF WINAPI MfcDrawingManagerPixelAlpha(COLORREF source, int percent) {
    return RGB(drawing_clamp(GetRValue(source) * percent / 100), drawing_clamp(GetGValue(source) * percent / 100),
               drawing_clamp(GetBValue(source) * percent / 100));
}

COLORREF WINAPI MfcDrawingManagerPixelAlphaMix(COLORREF source, COLORREF target, int percent) {
    int rest = 100 - percent;
    return RGB((BYTE)((GetRValue(source) * percent + GetRValue(target) * rest) / 100),
               (BYTE)((GetGValue(source) * percent + GetGValue(target) * rest) / 100),
               (BYTE)((GetBValue(source) * percent + GetBValue(target) * rest) / 100));
}

// 依比例縮放單一色彩通道；純黑通道在比例大於 1 時以 (比例－1)×255 提亮。
static BYTE drawing_scale_channel(int channel, double ratio) {
    int value = (int)(channel * ratio + 0.5);
    if (!channel && ratio >= 1)
        value = (int)((ratio - 1) * 255 + 0.5);
    return drawing_clamp(value);
}

COLORREF WINAPI MfcDrawingManagerPixelAlphaRatio(COLORREF source, double red, double green, double blue) {
    return RGB(drawing_scale_channel(GetRValue(source), red), drawing_scale_channel(GetGValue(source), green),
               drawing_scale_channel(GetBValue(source), blue));
}

// 寫入由下而上 32 位元像素陣列（列索引為 cy－y，與 MFC 相同）。
void WINAPI MfcDrawingManagerSetPixel(DWORD *bits, int width, int height, int x, int y, COLORREF color) {
    bits[(height - y) * width + x] = drawing_bgr(color);
}

// HLS 色相輔助（色相 0～360 度，單精度）。
BYTE WINAPI MfcDrawingManagerHueToRGBFloat(float first, float second, float hue) {
    if (hue > 360)
        hue -= 360;
    else if (hue < 0)
        hue += 360;
    if (hue < 60)
        first = first + (second - first) * hue / 60;
    else if (hue < 180)
        first = second;
    else if (hue < 240)
        first = first + (second - first) * (240 - hue) / 60;
    return (BYTE)(int)(first * 255);
}

// HLS 色相輔助（色相 0～1，雙精度）。
double WINAPI MfcDrawingManagerHuetoRGB(double first, double second, double hue) {
    if (hue < 0)
        hue += 1;
    if (hue > 1)
        hue -= 1;
    if (6 * hue < 1)
        return first + (second - first) * hue * 6;
    if (2 * hue < 1)
        return second;
    if (3 * hue < 2)
        return first + (second - first) * (2.0 / 3 - hue) * 6;
    return first;
}

COLORREF WINAPI MfcDrawingManagerHLStoRGBOne(double hue, double lightness, double saturation) {
    if (saturation == 0) {
        BYTE gray = (BYTE)(int)(lightness * 255);
        return RGB(gray, gray, gray);
    }
    double second = lightness <= 0.5 ? lightness * (1 + saturation) : lightness + saturation - lightness * saturation;
    double first = 2 * lightness - second;
    double red = MfcDrawingManagerHuetoRGB(first, second, hue + 1.0 / 3);
    double green = MfcDrawingManagerHuetoRGB(first, second, hue);
    double blue = MfcDrawingManagerHuetoRGB(first, second, hue - 1.0 / 3);
    return RGB((BYTE)(int)(red * 255), (BYTE)(int)(green * 255), (BYTE)(int)(blue * 255));
}

COLORREF WINAPI MfcDrawingManagerHLStoRGBTwo(double hue, double lightness, double saturation) {
    if (saturation == 0) {
        BYTE gray = (BYTE)(int)(lightness * 255);
        return RGB(gray, gray, gray);
    }
    float second = (float)(lightness <= 0.5 ? lightness + lightness * saturation
                                           : lightness + saturation - lightness * saturation);
    float first = (float)(2 * lightness - second);
    BYTE blue = MfcDrawingManagerHueToRGBFloat(first, second, (float)(hue - 120));
    BYTE green = MfcDrawingManagerHueToRGBFloat(first, second, (float)hue);
    BYTE red = MfcDrawingManagerHueToRGBFloat(first, second, (float)(hue + 120));
    return RGB(red, green, blue);
}

// HSV（色相 0～360 度）轉 RGB，各通道四捨五入。
COLORREF WINAPI MfcDrawingManagerHSVtoRGB(double hue, double saturation, double value) {
    double red = value, green = value, blue = value;
    if (saturation != 0) {
        double sector = hue / 60, base = floor(sector), fraction = sector - base;
        double p = value * (1 - saturation), q = value * (1 - saturation * fraction);
        double t = value * (1 - saturation * (1 - fraction));
        switch ((int)base) {
        case 0: red = value; green = t; blue = p; break;
        case 1: red = q; green = value; blue = p; break;
        case 2: red = p; green = value; blue = t; break;
        case 3: red = p; green = q; blue = value; break;
        case 4: red = t; green = p; blue = value; break;
        default: red = value; green = p; blue = q; break;
        }
    }
    return RGB((BYTE)(int)(red * 255 + 0.5), (BYTE)(int)(green * 255 + 0.5), (BYTE)(int)(blue * 255 + 0.5));
}

static double drawing_max3(double a, double b, double c) { return a > b ? (a > c ? a : c) : (b > c ? b : c); }
static double drawing_min3(double a, double b, double c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); }

static double drawing_hue_sector(double red, double green, double blue, double high, double delta) {
    if (red == high)
        return (green - blue) / delta;
    if (green == high)
        return 2 + (blue - red) / delta;
    return 4 + (red - green) / delta;
}

// RGB 轉 HSL：色相與飽和度、亮度皆為 0～1；灰色的色相與飽和度為 0。
void WINAPI MfcDrawingManagerRGBtoHSL(COLORREF color, double *hue, double *saturation, double *lightness) {
    double red = GetRValue(color) / 255.0, green = GetGValue(color) / 255.0, blue = GetBValue(color) / 255.0;
    double high = drawing_max3(red, green, blue), low = drawing_min3(red, green, blue);
    *lightness = (high + low) / 2;
    if (high == low) {
        *saturation = 0;
        *hue = 0;
        return;
    }
    double delta = high - low;
    *saturation = *lightness < 0.5 ? delta / (high + low) : delta / (2 - high - low);
    double value = drawing_hue_sector(red, green, blue, high, delta) / 6;
    *hue = value < 0 ? value + 1 : value;
}

// RGB 轉 HSV：色相 0～360 度；黑色的色相為 -1，非黑灰色的色相為 60（與 MFC 相同）。
void WINAPI MfcDrawingManagerRGBtoHSV(COLORREF color, double *hue, double *saturation, double *value) {
    double red = GetRValue(color) / 255.0, green = GetGValue(color) / 255.0, blue = GetBValue(color) / 255.0;
    double high = drawing_max3(red, green, blue), delta = high - drawing_min3(red, green, blue);
    *value = high;
    if (high == 0) {
        *saturation = 0;
        *hue = -1;
        return;
    }
    *saturation = delta / high;
    double sector = delta == 0 ? 1 : drawing_hue_sector(red, green, blue, high, delta);
    *hue = sector * 60;
    if (*hue < 0)
        *hue += 360;
}

// 依權重混合兩色：色相取加權平均色、飽和度取加權平均、明度取第二色，再依亮度比例調整。
COLORREF WINAPI MfcDrawingManagerSmartMixColors(COLORREF first, COLORREF second, double luminance, int first_weight,
                                                int second_weight) {
    if (first_weight < 0 || second_weight < 0)
        AfxThrowInvalidArgException();
    int total = first_weight + second_weight;
    if (!total)
        return 0;
    COLORREF mixed = RGB((BYTE)((GetRValue(first) * first_weight + GetRValue(second) * second_weight) / total),
                         (BYTE)((GetGValue(first) * first_weight + GetGValue(second) * second_weight) / total),
                         (BYTE)((GetBValue(first) * first_weight + GetBValue(second) * second_weight) / total));
    double hue, saturation, value, second_hue, second_saturation;
    MfcDrawingManagerRGBtoHSV(mixed, &hue, &saturation, &value);
    MfcDrawingManagerRGBtoHSV(second, &second_hue, &second_saturation, &value);
    COLORREF result = MfcDrawingManagerHSVtoRGB(
        hue, (first_weight * saturation + second_weight * second_saturation) / total, value);
    if (luminance != 1) {
        double lightness;
        MfcDrawingManagerRGBtoHSL(result, &hue, &saturation, &lightness);
        lightness *= luminance;
        if (lightness > 1)
            lightness = 1;
        result = MfcDrawingManagerHLStoRGBOne(hue, lightness, saturation);
    }
    return result;
}

// 去色：保留亮度轉灰，再與停用色平均（預設 COLOR_BTNHIGHLIGHT）或依百分比調整亮度；透明色像素不變。
BOOL MFC_THISCALL MfcDrawingManagerGrayRect(MfcDrawingManager *manager, RECT rect, int percentage,
                                            COLORREF transparent, COLORREF disabled) {
    if (rect.bottom - rect.top <= 0 || rect.right - rect.left <= 0)
        return TRUE;
    HDC dc = drawing_dc(manager);
    if (drawing_low_color()) {
        drawing_fill_dithered(dc, &rect);
        return TRUE;
    }
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, rect.right - rect.left, rect.bottom - rect.top))
        return FALSE;
    drawing_surface_capture(&surface, dc, rect.left, rect.top);
    DWORD key = drawing_bgr(transparent);
    if (disabled == (COLORREF)-1)
        disabled = GetSysColor(COLOR_BTNHIGHLIGHT);
    size_t count = (size_t)surface.width * (size_t)surface.height;
    for (size_t index = 0; index < count; ++index) {
        DWORD pixel = surface.bits[index];
        if (transparent != (COLORREF)-1 && (pixel & 0xffffff) == key)
            continue;
        double hue, saturation, lightness;
        MfcDrawingManagerRGBtoHSL(pixel, &hue, &saturation, &lightness);
        COLORREF gray = MfcDrawingManagerHLStoRGBOne(hue, lightness, 0);
        if (percentage == -1) {
            int level = GetRValue(gray);
            int red = drawing_clamp(level + (GetRValue(disabled) - level) / 2);
            int green = drawing_clamp(level + (GetGValue(disabled) - level) / 2);
            int blue = drawing_clamp(level + (GetBValue(disabled) - level) / 2);
            surface.bits[index] = 0xff000000 | (DWORD)red << 16 | (DWORD)green << 8 | (DWORD)blue;
        } else {
            double ratio = percentage * 0.01;
            surface.bits[index] = 0xff000000 | MfcDrawingManagerPixelAlphaRatio(gray, ratio, ratio, ratio);
        }
    }
    drawing_surface_put(&surface, dc, rect.left, rect.top);
    drawing_surface_close(&surface);
    return TRUE;
}

static int drawing_distance(int left, int right) { return left < right ? right - left : left - right; }

// 提亮：預設與 COLOR_BTNHIGHLIGHT 以 2:1 混合；指定百分比時按比例縮放，或朝 clrBlend 混合該百分比。
BOOL MFC_THISCALL MfcDrawingManagerHighlightRect(MfcDrawingManager *manager, RECT rect, int percentage,
                                                 COLORREF transparent, int tolerance, COLORREF blend) {
    if (percentage == 100 || rect.bottom - rect.top <= 0 || rect.right - rect.left <= 0)
        return TRUE;
    HDC dc = drawing_dc(manager);
    if (drawing_low_color()) {
        drawing_fill_dithered(dc, &rect);
        return TRUE;
    }
    if (blend != (COLORREF)-1 && percentage > 100)
        return FALSE;
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, rect.right - rect.left, rect.bottom - rect.top))
        return FALSE;
    drawing_surface_capture(&surface, dc, rect.left, rect.top);
    DWORD key = transparent == (COLORREF)-1 ? 0xffffffff : drawing_bgr(transparent);
    COLORREF highlight = GetSysColor(COLOR_BTNHIGHLIGHT);
    size_t count = (size_t)surface.width * (size_t)surface.height;
    for (size_t index = 0; index < count; ++index) {
        DWORD pixel = surface.bits[index];
        int red = pixel >> 16 & 0xff, green = pixel >> 8 & 0xff, blue = pixel & 0xff;
        if (tolerance > 0) {
            if (drawing_distance(blue, (int)(key & 0xff)) < tolerance &&
                drawing_distance(green, (int)(key >> 8 & 0xff)) < tolerance &&
                drawing_distance(red, (int)(key >> 16 & 0xff)) < tolerance)
                continue;
        } else if (transparent != (COLORREF)-1 && (pixel & 0xffffff) == key) {
            continue;
        }
        if (percentage == -1) {
            red = drawing_clamp((2 * red + GetRValue(highlight)) / 3);
            green = drawing_clamp((2 * green + GetGValue(highlight)) / 3);
            blue = drawing_clamp((2 * blue + GetBValue(highlight)) / 3);
        } else if (blend == (COLORREF)-1) {
            double ratio = percentage * 0.01;
            COLORREF scaled = MfcDrawingManagerPixelAlphaRatio(RGB(red, green, blue), ratio, ratio, ratio);
            red = GetRValue(scaled);
            green = GetGValue(scaled);
            blue = GetBValue(scaled);
        } else {
            red = drawing_clamp(red + MulDiv(GetRValue(blend) - red, percentage, 100));
            green = drawing_clamp(green + MulDiv(GetGValue(blend) - green, percentage, 100));
            blue = drawing_clamp(blue + MulDiv(GetBValue(blend) - blue, percentage, 100));
        }
        surface.bits[index] = 0xff000000 | (DWORD)red << 16 | (DWORD)green << 8 | (DWORD)blue;
    }
    drawing_surface_put(&surface, dc, rect.left, rect.top);
    drawing_surface_close(&surface);
    return TRUE;
}

// 鏡像翻轉：水平（預設）左右對調，否則上下對調；矩形須完全落在 DC 的裁剪範圍內。
void MFC_THISCALL MfcDrawingManagerMirrorRect(MfcDrawingManager *manager, RECT rect, BOOL horizontal) {
    if (rect.bottom - rect.top <= 0 || rect.right - rect.left <= 0 || !manager->dc)
        return;
    RECT clip = {0, 0, 0, 0}, joined;
    manager->dc->vtable->get_clip_box(manager->dc, &clip);
    UnionRect(&joined, &rect, &clip);
    if (!EqualRect(&joined, &clip))
        return;
    HDC dc = drawing_dc(manager);
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, rect.right - rect.left, rect.bottom - rect.top))
        return;
    drawing_surface_capture(&surface, dc, rect.left, rect.top);
    int width = surface.width, height = surface.height;
    if (horizontal) {
        for (int y = 0; y < height; ++y) {
            DWORD *row = surface.bits + (size_t)y * (size_t)width;
            for (int x = 0; x < width / 2; ++x) {
                DWORD swap = row[x];
                row[x] = row[width - 1 - x];
                row[width - 1 - x] = swap;
            }
        }
    } else {
        for (int y = 0; y < height / 2; ++y) {
            DWORD *top = surface.bits + (size_t)y * (size_t)width;
            DWORD *bottom = surface.bits + (size_t)(height - 1 - y) * (size_t)width;
            for (int x = 0; x < width; ++x) {
                DWORD swap = top[x];
                top[x] = bottom[x];
                bottom[x] = swap;
            }
        }
    }
    drawing_surface_put(&surface, dc, rect.left, rect.top);
    drawing_surface_close(&surface);
}

// 把來源 DC 左上 (cy × cx) 區域轉 90 度畫進目標矩形；順時針時目標 (x, y) 取來源 (y, cx－1－x)，
// 否則取來源 (y, x)（與 MFC 的像素對應相同）。
void MFC_THISCALL MfcDrawingManagerDrawRotated(MfcDrawingManager *manager, RECT target, MfcDC *source,
                                               BOOL clockwise) {
    int width = target.right - target.left, height = target.bottom - target.top;
    if (width <= 0 || height <= 0)
        return;
    HDC dc = drawing_dc(manager);
    DrawingSurface input, output;
    if (!drawing_surface_open(&input, dc, height, width))
        return;
    if (!drawing_surface_open(&output, dc, width, height)) {
        drawing_surface_close(&input);
        return;
    }
    drawing_surface_capture(&input, source->handle, 0, 0);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            *drawing_pixel(&output, x, y) = *drawing_pixel(&input, y, clockwise ? width - 1 - x : x);
    drawing_surface_put(&output, dc, target.left, target.top);
    drawing_surface_close(&output);
    drawing_surface_close(&input);
}

static void drawing_put_bitmap(HDC target, int x, int y, int width, int height, HGDIOBJ bitmap) {
    HDC memory = CreateCompatibleDC(target);
    if (!memory)
        return;
    HGDIOBJ previous = SelectObject(memory, bitmap);
    BitBlt(target, x, y, width, height, memory, 0, 0, SRCCOPY);
    if (previous)
        SelectObject(memory, previous);
    DeleteDC(memory);
}

static void drawing_save_bitmap(MfcGdiObject *bitmap, HDC source, int x, int y, int width, int height) {
    if (!MfcGdiObjectAttach(bitmap, CreateCompatibleBitmap(source, width, height)))
        return;
    HDC memory = CreateCompatibleDC(source);
    if (!memory)
        return;
    HGDIOBJ previous = SelectObject(memory, bitmap->handle);
    BitBlt(memory, 0, 0, width, height, source, x, y, SRCCOPY);
    if (previous)
        SelectObject(memory, previous);
    DeleteDC(memory);
}

// 陰影區域：物件向右（或向左）下平移 depth 後落在物件外的部分；離外緣越遠越暗，
// 亮度百分比由最外圈接近 iMinBrightness 漸變到最內圈 iMaxBrightness；指定 clrBase 時改向該色混合。
static void drawing_shadow_pixels(DrawingSurface *surface, int width, int height, int depth, int min_brightness,
                                  int max_brightness, COLORREF base, BOOL right) {
    int object_left = right ? 0 : depth;
    int shadow_left = right ? depth : 0, shadow_right = shadow_left + width;
    int shadow_top = depth, shadow_bottom = depth + height;
    DWORD base_pixel = base == (COLORREF)-1 ? 0 : drawing_bgr(base);
    for (int y = shadow_top; y < shadow_bottom; ++y) {
        for (int x = shadow_left; x < shadow_right; ++x) {
            if (x >= object_left && x < object_left + width && y < height)
                continue;
            int edge = drawing_min(drawing_min(x - shadow_left, shadow_right - 1 - x),
                                   drawing_min(y - shadow_top, shadow_bottom - 1 - y));
            if (edge > depth - 1)
                edge = depth - 1;
            int percent = min_brightness + (max_brightness - min_brightness) * (edge + 1) / depth;
            DWORD *pixel = drawing_pixel(surface, x, y);
            DWORD color = *pixel & 0xffffff;
            *pixel = base == (COLORREF)-1 ? MfcDrawingManagerPixelAlpha(color, percent)
                                         : MfcDrawingManagerPixelAlphaMix(color, base_pixel, percent);
        }
    }
}

// 在矩形右（或左）側與下方畫陰影。兩張保存點陣圖都已有內容時直接畫回保存的陰影；
// 傳入空的點陣圖物件時，畫完後把陰影區域保存下來供下次重繪。
BOOL MFC_THISCALL MfcDrawingManagerDrawShadow(MfcDrawingManager *manager, RECT rect, int depth, int min_brightness,
                                              int max_brightness, MfcGdiObject *save_bottom, MfcGdiObject *save_right,
                                              COLORREF base, BOOL right_shadow) {
    if (!depth || IsRectEmpty(&rect))
        return TRUE;
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    HDC dc = drawing_dc(manager);
    BOOL have_right = save_right && save_right->handle, have_bottom = save_bottom && save_bottom->handle;
    if (have_right != have_bottom)
        AfxThrowInvalidArgException();
    if (have_right) {
        drawing_put_bitmap(dc, right_shadow ? rect.right : rect.left - depth, rect.top, depth, height + depth,
                           save_right->handle);
        drawing_put_bitmap(dc, right_shadow ? rect.left : rect.left - depth, rect.bottom, width + depth, depth,
                           save_bottom->handle);
        return TRUE;
    }
    int origin = right_shadow ? rect.left : rect.left - depth;
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, width + depth, height + depth))
        return FALSE;
    drawing_surface_capture(&surface, dc, origin, rect.top);
    drawing_shadow_pixels(&surface, width, height, depth, min_brightness, max_brightness, base, right_shadow);
    drawing_surface_put(&surface, dc, origin, rect.top);
    drawing_surface_close(&surface);
    if (save_right)
        drawing_save_bitmap(save_right, dc, right_shadow ? rect.right : rect.left - depth, rect.top, depth + 1,
                            height + depth);
    if (save_bottom)
        drawing_save_bitmap(save_bottom, dc, origin, rect.bottom, width + depth, depth + 1);
    return TRUE;
}

// 高斯陰影遮罩：(2n+1)² 預乘 ARGB，n＝max(depth, 3)；顏色取 clrBase 四分之一亮度，
// 權重由中心 iMaxBrightness% 往外遞減到 iMinBrightness%，超出半徑者全透明。
HBITMAP WINAPI MfcDrawingManagerPrepareShadowMask(int depth, COLORREF base, int min_brightness,
                                                  int max_brightness) {
    if (!depth)
        return NULL;
    int radius = depth < 3 ? 3 : depth, size = radius * 2 + 1;
    SIZE extent = {size, size};
    DWORD *bits = NULL;
    HBITMAP bitmap = MfcDrawingManagerCreateBitmap32(&extent, (void **)&bits);
    if (!bitmap)
        return NULL;
    if (!bits) {
        DeleteObject(bitmap);
        return NULL;
    }
    double low = min_brightness / 100.0, high = max_brightness / 100.0, variance = size * size * 0.25;
    double floor_weight = low < high ? low : high, ceiling = low < high ? high : low;
    int red = GetRValue(base) >> 2, green = GetGValue(base) >> 2, blue = GetBValue(base) >> 2;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            double distance = (double)(x * x + y * y), weight = 0;
            if (distance <= variance) {
                weight = low + (high - low) * exp(-2 * distance / variance);
                weight = weight < floor_weight ? floor_weight : weight > ceiling ? ceiling : weight;
            }
            bits[(size_t)(y + radius) * (size_t)size + (size_t)(x + radius)] =
                (DWORD)drawing_clamp((int)(255 * weight)) << 24 | (DWORD)drawing_clamp((int)(red * weight)) << 16 |
                (DWORD)drawing_clamp((int)(green * weight)) << 8 | (DWORD)drawing_clamp((int)(blue * weight));
        }
    }
    return bitmap;
}

// 點到線段的距離（線段為圓角矩形的中心軸）。
static double drawing_segment_distance(double x, double y, double x1, double y1, double x2, double y2) {
    double dx = x2 - x1, dy = y2 - y1, length = dx * dx + dy * dy, t = 0;
    if (length > 0) {
        t = ((x - x1) * dx + (y - y1) * dy) / length;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
    }
    double px = x1 + t * dx - x, py = y1 + t * dy - y;
    return sqrt(px * px + py * py);
}

// 漸層環：內切於矩形的圓角矩形（正方形時為圓）外圈畫 nWidth 寬的環，顏色沿角度由 colorStart（nAngle 方向）
// 漸變到 colorFinish（對側）；colorBorder 畫環的內外緣，clrFace 填環內。矩形不足 5 像素時不畫。
BOOL MFC_THISCALL MfcDrawingManagerDrawGradientRing(MfcDrawingManager *manager, RECT rect, COLORREF start,
                                                    COLORREF finish, COLORREF border, int angle, int ring_width,
                                                    COLORREF face) {
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width <= 4 || height <= 4)
        return FALSE;
    HDC dc = drawing_dc(manager);
    DrawingSurface surface;
    if (!drawing_surface_open(&surface, dc, width, height))
        return FALSE;
    drawing_surface_capture(&surface, dc, rect.left, rect.top);
    double radius = (width < height ? width : height) / 2.0;
    double x1 = width >= height ? radius : width / 2.0, y1 = width >= height ? height / 2.0 : radius;
    double x2 = width >= height ? width - radius : x1, y2 = width >= height ? y1 : height - radius;
    double center_x = width / 2.0, center_y = height / 2.0, inner = radius - (ring_width > 0 ? ring_width : 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double px = x + 0.5, py = y + 0.5, distance = drawing_segment_distance(px, py, x1, y1, x2, y2);
            if (distance >= radius)
                continue;
            COLORREF color;
            if (border != (COLORREF)-1 && (distance >= radius - 1 || (ring_width > 0 && distance >= inner &&
                                                                       distance < inner + 1))) {
                color = border;
            } else if (ring_width > 0 && distance >= inner) {
                double degrees = atan2(center_y - py, px - center_x) * 180 / 3.141592653589793;
                double delta = fmod(fabs(degrees - angle), 360);
                if (delta > 180)
                    delta = 360 - delta;
                int step = (int)(delta / 180 * 256 + 0.5);
                color = drawing_color_mix(start, finish, step > 256 ? 256 : step, 256);
            } else if (face != (COLORREF)-1) {
                color = face;
            } else {
                continue;
            }
            *drawing_pixel(&surface, x, y) = 0xff000000 | drawing_bgr(color);
        }
    }
    drawing_surface_put(&surface, dc, rect.left, rect.top);
    drawing_surface_close(&surface);
    return TRUE;
}
