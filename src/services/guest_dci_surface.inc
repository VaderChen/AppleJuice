/* DCI 表面保留客體可定址的 DIB。裝置存取、縮放、色鍵與裁切交給既有 GDI。 */
typedef union {
    DCISURFACEINFO surface;
    DCIOFFSCREEN offscreen;
    DCIOVERLAY overlay;
} DciInfo;

typedef struct {
    LONG refs;
    SRWLOCK lock;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    void *bits;
    void *access;
    DWORD thread;
} DciBuffer;

typedef struct DciSurface {
    DciInfo info;
    struct DciSurface *next, *associated;
    DciBuffer *buffer;
    LONG refs;
    HDC output;
    RECT source, destination, access;
    HRGN clip;
    BOOL accessed, closed;
    unsigned overlays;
} DciSurface;

static DciSurface *surfaces;
static SRWLOCK surface_lock;

static void drop_buffer(DciBuffer *buffer) {
    if (!buffer || InterlockedDecrement(&buffer->refs)) return;
    if (buffer->old) SelectObject(buffer->dc, buffer->old);
    if (buffer->bitmap) DeleteObject(buffer->bitmap);
    if (buffer->dc) DeleteDC(buffer->dc);
    HeapFree(GetProcessHeap(), 0, buffer);
}

static DciBuffer *make_buffer(HDC device, DWORD width, DWORD height, DWORD bpp, DWORD compression, const DWORD masks[3]) {
    struct { BITMAPINFOHEADER header; DWORD colors[256]; } info;
    info.header = (BITMAPINFOHEADER){0};
    info.header.biSize = sizeof info.header;
    info.header.biWidth = (LONG)width;
    info.header.biHeight = -(LONG)height;
    info.header.biPlanes = 1;
    info.header.biBitCount = (WORD)bpp;
    info.header.biCompression = compression;
    if (compression == BI_BITFIELDS) {
        for (unsigned i = 0; i < 3; ++i) info.colors[i] = masks[i];
    } else if (bpp <= 8) {
        DWORD count = 1U << bpp;
        info.header.biClrUsed = count;
        for (DWORD i = 0; i < count; ++i) info.colors[i] = (i * 255U / (count - 1)) * 0x010101U;
    }
    DciBuffer *buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *buffer);
    if (!buffer) return NULL;
    buffer->refs = 1;
    buffer->dc = CreateCompatibleDC(device);
    buffer->bitmap = CreateDIBSection(device, (BITMAPINFO *)&info, DIB_RGB_COLORS, &buffer->bits, NULL, 0);
    if (buffer->dc && buffer->bitmap) buffer->old = SelectObject(buffer->dc, buffer->bitmap);
    if (!buffer->old || buffer->old == HGDI_ERROR || !buffer->bits) {
        drop_buffer(buffer);
        return NULL;
    }
    return buffer;
}

static DciSurface *find_surface(const void *pointer) {
    AcquireSRWLockShared(&surface_lock);
    DciSurface *s = surfaces;
    while (s && (const void *)s != pointer) s = s->next;
    if (s) InterlockedIncrement(&s->refs);
    ReleaseSRWLockShared(&surface_lock);
    return s;
}

static void drop_surface(DciSurface *s) {
    if (InterlockedDecrement(&s->refs)) return;
    if (s->associated) drop_surface(s->associated);
    if (s->clip) DeleteObject(s->clip);
    drop_buffer(s->buffer);
    HeapFree(GetProcessHeap(), 0, s);
}

static RECT bounds(const DciSurface *s) {
    RECT r = {0, 0, (LONG)s->info.surface.dwWidth, (LONG)s->info.surface.dwHeight};
    return r;
}

static BOOL positive_rect(const RECT *r) {
    return r->left < r->right && r->top < r->bottom &&
           (int64_t)r->right - r->left <= INT32_MAX && (int64_t)r->bottom - r->top <= INT32_MAX;
}

static BOOL inside(const RECT *r, const RECT *limit) {
    return positive_rect(r) && r->left >= limit->left && r->top >= limit->top &&
           r->right <= limit->right && r->bottom <= limit->bottom;
}

static HRGN clip_region(const RGNDATA *data) {
    if (!data || data->rdh.dwSize != sizeof(RGNDATAHEADER) || data->rdh.iType != RDH_RECTANGLES ||
        data->rdh.nCount > (UINT32_MAX - sizeof(RGNDATAHEADER)) / sizeof(RECT)) return NULL;
    DWORD size = data->rdh.nCount * sizeof(RECT);
    if (data->rdh.nRgnSize && data->rdh.nRgnSize < size) return NULL;
    return ExtCreateRegion(NULL, (DWORD)sizeof(RGNDATAHEADER) + size, data);
}

typedef struct { HDC frame; RECT area; HRGN clip; BOOL write, ok; } DisplayCopy;

static BOOL CALLBACK transfer_window(HWND window, LPARAM value) {
    DisplayCopy *copy = (DisplayCopy *)value;
    if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
    HDC dc = GetDCEx(window, NULL, DCX_CACHE | DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN);
    if (!dc) return TRUE;
    POINT origin = {0, 0};
    DWORD size = GetDCRegionData(dc, 0, NULL);
    RGNDATA *data = size ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
    if (size && !data) copy->ok = FALSE;
    if (data && ClientToScreen(window, &origin) && GetDCRegionData(dc, size, data) == size) {
        const RECT *spans = (const RECT *)data->Buffer;
        int saved = 0;
        if (copy->write && copy->clip) {
            HRGN local = CreateRectRgn(0, 0, 0, 0);
            saved = SaveDC(dc);
            if (!saved || !local || CombineRgn(local, copy->clip, NULL, RGN_COPY) == ERROR ||
                OffsetRgn(local, -origin.x, -origin.y) == ERROR || ExtSelectClipRgn(dc, local, RGN_AND) == ERROR)
                copy->ok = FALSE;
            if (local) DeleteObject(local);
        }
        for (DWORD i = 0; copy->ok && i < data->rdh.nCount; ++i) {
            RECT part;
            if (!IntersectRect(&part, &spans[i], &copy->area)) continue;
            int x = part.left, y = part.top, w = part.right-x, h = part.bottom-y;
            copy->ok = copy->write ? BitBlt(dc, x-origin.x, y-origin.y, w, h, copy->frame, x, y, SRCCOPY)
                                   : BitBlt(copy->frame, x, y, w, h, dc, x-origin.x, y-origin.y, SRCCOPY);
        }
        if (saved) RestoreDC(dc, saved);
    }
    if (data) HeapFree(GetProcessHeap(), 0, data);
    ReleaseDC(window, dc);
    return copy->ok;
}

static BOOL CALLBACK transfer_tree(HWND window, LPARAM value) {
    if (!transfer_window(window, value)) return FALSE;
    if (IsWindowVisible(window)) EnumChildWindows(window, transfer_window, value);
    return ((DisplayCopy *)value)->ok;
}

static BOOL desktop_transfer(HDC output, HDC frame, const RECT *area, HRGN clip, BOOL write) {
    if (GetObjectType(output) == OBJ_MEMDC) return TRUE;
    DisplayCopy copy = {frame, *area, clip, write, TRUE};
    EnumWindows(transfer_tree, (LPARAM)&copy);
    return copy.ok;
}

static DCIRVAL draw_locked(DciSurface *s) {
    RECT dst = s->destination, src = s->source;
    int w = dst.right-dst.left, h = dst.bottom-dst.top;
    int sw = src.right-src.left, sh = src.bottom-src.top;
    int saved = SaveDC(s->output);
    if (!saved) return DCI_FAIL_INVALIDSURFACE;
    BOOL ok = !s->clip || ExtSelectClipRgn(s->output, s->clip, RGN_AND) != ERROR;
    if (ok && s->overlays) {
        /* 在已繪製的目的像素中，比對色鍵的部分顯示覆疊，其餘顏色保留。 */
        static const DWORD no_masks[3] = {0};
        DciBuffer *image = make_buffer(s->output, (DWORD)w, (DWORD)h, 32, BI_RGB, no_masks);
        DciBuffer *background = make_buffer(s->output, (DWORD)w, (DWORD)h, 32, BI_RGB, no_masks);
        ok = image && background && BitBlt(background->dc, 0, 0, w, h, s->output, dst.left, dst.top, SRCCOPY) &&
             StretchBlt(image->dc, 0, 0, w, h, s->buffer->dc, src.left, src.top, sw, sh, SRCCOPY) &&
             TransparentBlt(image->dc, 0, 0, w, h, background->dc, 0, 0, w, h, RGB(255,0,255)) &&
             BitBlt(s->output, dst.left, dst.top, w, h, image->dc, 0, 0, SRCCOPY);
        drop_buffer(background); drop_buffer(image);
    } else if (ok) {
        ok = StretchBlt(s->output, dst.left, dst.top, w, h, s->buffer->dc, src.left, src.top, sw, sh, SRCCOPY);
    }
    RestoreDC(s->output, saved);
    if (ok) ok = desktop_transfer(s->output, s->output, &dst, s->clip, TRUE);
    return ok ? DCI_OK : DCI_FAIL_GENERIC;
}

static DCIRVAL CALLBACK surface_begin(void *pointer, RECT *rect) {
    DciSurface *s = find_surface(pointer);
    if (!s) return DCI_FAIL_INVALIDSURFACE;
    DciBuffer *buffer = s->buffer;
    AcquireSRWLockExclusive(&buffer->lock);
    RECT full = bounds(s), area = rect ? *rect : full;
    DCIRVAL result = DCI_OK;
    if (s->closed) result = DCI_FAIL_INVALIDSURFACE;
    else if (!inside(&area, &full)) result = DCI_ERR_INVALIDRECT;
    else if (buffer->access) result = DCI_ERR_CURRENTLYNOTAVAIL;
    else {
        if ((s->info.surface.dwDCICaps & DCI_SURFACE_TYPE) == DCI_PRIMARY) {
            if (!BitBlt(buffer->dc, area.left, area.top, area.right-area.left, area.bottom-area.top,
                        s->output, area.left, area.top, SRCCOPY) ||
                !desktop_transfer(s->output, buffer->dc, &area, NULL, FALSE) || !GdiFlush())
                result = DCI_FAIL_GENERIC;
        }
        if (result == DCI_OK) {
            buffer->access = s; buffer->thread = GetCurrentThreadId();
            s->access = area;
            s->info.surface.dwOffSurface = (ULONG_PTR)buffer->bits;
            if (!s->accessed) result = DCI_STATUS_POINTERCHANGED;
            s->accessed = TRUE;
        }
    }
    ReleaseSRWLockExclusive(&buffer->lock);
    drop_surface(s);
    return result;
}

static void end_locked(DciSurface *s) {
    DciBuffer *buffer = s->buffer;
    RECT r = s->access;
    DWORD type = s->info.surface.dwDCICaps & DCI_SURFACE_TYPE;
    if (type == DCI_PRIMARY) {
        if (BitBlt(s->output, r.left, r.top, r.right-r.left, r.bottom-r.top, buffer->dc, r.left, r.top, SRCCOPY))
            desktop_transfer(s->output, buffer->dc, &r, NULL, TRUE);
    } else if (type == DCI_OVERLAY && !s->associated->closed) {
        draw_locked(s->associated);
    }
    s->info.surface.dwOffSurface = 0;
    buffer->access = NULL; buffer->thread = 0;
}

static void CALLBACK surface_end(void *pointer) {
    DciSurface *s = find_surface(pointer);
    if (!s) return;
    AcquireSRWLockExclusive(&s->buffer->lock);
    if (s->buffer->access == s && s->buffer->thread == GetCurrentThreadId()) end_locked(s);
    ReleaseSRWLockExclusive(&s->buffer->lock);
    drop_surface(s);
}

static void CALLBACK surface_destroy(void *pointer) {
    AcquireSRWLockExclusive(&surface_lock);
    DciSurface **link = &surfaces;
    while (*link && (void *)*link != pointer) link = &(*link)->next;
    DciSurface *s = *link;
    if (s) *link = s->next;
    ReleaseSRWLockExclusive(&surface_lock);
    if (!s) return;
    AcquireSRWLockExclusive(&s->buffer->lock);
    if (s->buffer->access == s) end_locked(s);
    s->closed = TRUE;
    if (s->associated) --s->associated->overlays;
    ReleaseSRWLockExclusive(&s->buffer->lock);
    drop_surface(s);
}

static DCIRVAL CALLBACK surface_draw(void *pointer) {
    DciSurface *s = find_surface(pointer);
    if (!s) return DCI_FAIL_INVALIDSURFACE;
    AcquireSRWLockExclusive(&s->buffer->lock);
    DCIRVAL result = s->closed ? DCI_FAIL_INVALIDSURFACE :
                     s->buffer->access ? DCI_ERR_CURRENTLYNOTAVAIL : draw_locked(s);
    ReleaseSRWLockExclusive(&s->buffer->lock);
    drop_surface(s);
    return result;
}

static DCIRVAL configure_surface(DciSurface *s, RECT *dst, RECT *src, RGNDATA *data, BOOL placement, BOOL clipping) {
    RECT full = bounds(s);
    RECT from = src ? *src : full, to = dst ? *dst : full;
    if (placement && (!inside(&from, &full) || !positive_rect(&to))) return DCI_ERR_INVALIDRECT;
    HRGN clip = clipping && data ? clip_region(data) : NULL;
    if (clipping && data && !clip) return DCI_ERR_INVALIDCLIPLIST;
    AcquireSRWLockExclusive(&s->buffer->lock);
    DCIRVAL result = s->closed ? DCI_FAIL_INVALIDSURFACE : DCI_OK;
    if (result == DCI_OK) {
        if (placement) { s->source = from; s->destination = to; }
        if (clipping) { HRGN old = s->clip; s->clip = clip; clip = old; }
    }
    ReleaseSRWLockExclusive(&s->buffer->lock);
    if (clip) DeleteObject(clip);
    return result;
}

static DCIRVAL CALLBACK surface_destination(void *pointer, RECT *dst, RECT *src) {
    DciSurface *s = find_surface(pointer);
    if (!s) return DCI_FAIL_INVALIDSURFACE;
    DCIRVAL result = configure_surface(s, dst, src, NULL, TRUE, FALSE);
    drop_surface(s);
    return result;
}

static DCIRVAL CALLBACK surface_clip(void *pointer, RGNDATA *data) {
    DciSurface *s = find_surface(pointer);
    if (!s) return DCI_FAIL_INVALIDSURFACE;
    DCIRVAL result = configure_surface(s, NULL, NULL, data, FALSE, TRUE);
    drop_surface(s);
    return result;
}

static BOOL device_dc(HDC dc) {
    DWORD type = GetObjectType(dc);
    return type == OBJ_DC || type == OBJ_MEMDC;
}

static void publish_surface(DciSurface *s) {
    s->refs = 1;
    s->info.surface.BeginAccess = surface_begin;
    s->info.surface.EndAccess = surface_end;
    s->info.surface.DestroySurface = surface_destroy;
    s->source = s->destination = bounds(s);
    AcquireSRWLockExclusive(&surface_lock);
    s->next = surfaces; surfaces = s;
    ReleaseSRWLockExclusive(&surface_lock);
}

static DCIRVAL geometry(DWORD width, DWORD height, DWORD bpp, DWORD compression, const DWORD masks[3]) {
    if (!width || !height) return DCI_ERR_INVALIDRECT;
    if (width > 8192) return DCI_ERR_TOOBIGWIDTH;
    if (height > 8192) return DCI_ERR_TOOBIGHEIGHT;
    if ((uint64_t)width * height > 16U * 1024U * 1024U) return DCI_ERR_TOOBIGSIZE;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return DCI_ERR_UNSUPPORTEDFORMAT;
    if (compression == BI_RGB) return DCI_OK;
    if (compression != BI_BITFIELDS || (bpp != 16 && bpp != 32)) return DCI_ERR_UNSUPPORTEDFORMAT;
    DWORD combined = 0;
    for (unsigned i = 0; i < 3; ++i) {
        DWORD mask = masks[i];
        if (!mask || (mask & combined) || (bpp == 16 && (mask >> 16))) return DCI_ERR_UNSUPPORTEDMASK;
        DWORD bits = mask >> __builtin_ctz(mask);
        if (bits & (bits + 1)) return DCI_ERR_UNSUPPORTEDMASK;
        combined |= mask;
    }
    return DCI_OK;
}

static void describe(DCISURFACEINFO *info, DWORD type, DWORD width, DWORD height, DWORD bpp, DWORD compression,
                     const DWORD masks[3]) {
    info->dwSize = type == DCI_OFFSCREEN ? sizeof(DCIOFFSCREEN) :
                   type == DCI_OVERLAY ? sizeof(DCIOVERLAY) : sizeof(DCISURFACEINFO);
    info->dwDCICaps = type | DCI_DWORDALIGN;
    if (type != DCI_PRIMARY) info->dwDCICaps |= DCI_CAN_STRETCHXY | DCI_CAN_STRETCHXYN;
    if (type == DCI_OFFSCREEN) info->dwDCICaps |= DCI_CANOVERLAY;
    else info->dwDCICaps |= DCI_VISIBLE;
    if (type == DCI_OVERLAY) info->dwDCICaps |= DCI_CHROMAKEY;
    info->dwWidth = width; info->dwHeight = height;
    info->dwBitCount = bpp; info->dwCompression = compression;
    info->lStride = (LONG)((width * bpp + 31) / 32 * 4);
    if (compression == BI_BITFIELDS) {
        for (unsigned i = 0; i < 3; ++i) info->dwMask[i] = masks[i];
    } else if (bpp > 8) {
        info->dwMask[0] = bpp == 16 ? 0x7c00 : 0xff0000;
        info->dwMask[1] = bpp == 16 ? 0x03e0 : 0x00ff00;
        info->dwMask[2] = bpp == 16 ? 0x001f : 0x0000ff;
    }
}

static DCIRVAL new_surface(HDC device, DWORD type, DWORD width, DWORD height, DWORD bpp, DWORD compression,
                           const DWORD masks[3], DciSurface **output) {
    if (!device_dc(device)) return DCI_FAIL_INVALIDSURFACE;
    DCIRVAL result = geometry(width, height, bpp, compression, masks);
    if (result != DCI_OK) return result;
    DciSurface *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *s);
    if (!s) return DCI_ERR_OUTOFMEMORY;
    s->buffer = make_buffer(device, width, height, bpp, compression, masks);
    if (!s->buffer) { HeapFree(GetProcessHeap(), 0, s); return DCI_ERR_OUTOFMEMORY; }
    s->output = device;
    describe(&s->info.surface, type, width, height, bpp, compression, masks);
    if (type == DCI_OFFSCREEN) {
        s->info.offscreen.Draw = surface_draw;
        s->info.offscreen.SetClipList = surface_clip;
        s->info.offscreen.SetDestination = surface_destination;
    }
    publish_surface(s);
    *output = s;
    return DCI_OK;
}

HDC WINAPI DCIOpenProvider(void) {
    return CreateDCW(L"DISPLAY", NULL, NULL, NULL);
}

void WINAPI DCICloseProvider(HDC dc) {
    if (dc) DeleteDC(dc);
}

int WINAPI DCICreatePrimary(HDC dc, DCISURFACEINFO **output) {
    if (!output) return DCI_FAIL_INVALIDSURFACE;
    *output = NULL;
    if (!device_dc(dc)) return DCI_FAIL_INVALIDSURFACE;
    DWORD width = (DWORD)GetDeviceCaps(dc, HORZRES), height = (DWORD)GetDeviceCaps(dc, VERTRES);
    if (GetObjectType(dc) == OBJ_MEMDC) {
        BITMAP bitmap;
        if (!GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof bitmap, &bitmap)) return DCI_FAIL_INVALIDSURFACE;
        width = (DWORD)bitmap.bmWidth; height = (DWORD)bitmap.bmHeight;
    }
    DciSurface *s = NULL;
    DCIRVAL result = new_surface(dc, DCI_PRIMARY, width, height, 32, BI_RGB, NULL, &s);
    if (result == DCI_OK) *output = &s->info.surface;
    return result;
}

int WINAPI DCICreateOffscreen(HDC dc, DWORD compression, DWORD red, DWORD green, DWORD blue,
                              DWORD width, DWORD height, DWORD caps, DWORD bpp, DCIOFFSCREEN **output) {
    if (!output) return DCI_FAIL_INVALIDSURFACE;
    *output = NULL;
    const DWORD supported = DCI_SURFACE_TYPE | DCI_DWORDALIGN | DCI_DWORDSIZE | DCI_WRITEONLY |
                            DCI_CAN_STRETCHXY | DCI_CAN_STRETCHXYN | DCI_CANOVERLAY;
    if ((caps & ~supported) || (caps & DCI_SURFACE_TYPE) > DCI_OFFSCREEN) return DCI_FAIL_UNSUPPORTED;
    DWORD masks[] = {red, green, blue};
    DciSurface *s = NULL;
    DCIRVAL result = new_surface(dc, DCI_OFFSCREEN, width, height, bpp, compression, masks, &s);
    if (result == DCI_OK) {
        s->info.surface.dwDCICaps |= caps & (DCI_WRITEONLY | DCI_DWORDSIZE);
        *output = &s->info.offscreen;
    }
    return result;
}

int WINAPI DCICreateOverlay(HDC dc, void *source, DCIOVERLAY **output) {
    if (!output) return DCI_FAIL_INVALIDSURFACE;
    *output = NULL;
    DciSurface *original = find_surface(source);
    if (!original) return DCI_FAIL_INVALIDSURFACE;
    if (original->output != dc || (original->info.surface.dwDCICaps & DCI_SURFACE_TYPE) != DCI_OFFSCREEN) {
        drop_surface(original);
        return DCI_FAIL_INVALIDSURFACE;
    }
    DciSurface *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *s);
    if (!s) { drop_surface(original); return DCI_ERR_OUTOFMEMORY; }
    AcquireSRWLockExclusive(&original->buffer->lock);
    if (original->closed) {
        ReleaseSRWLockExclusive(&original->buffer->lock);
        HeapFree(GetProcessHeap(), 0, s); drop_surface(original);
        return DCI_FAIL_INVALIDSURFACE;
    }
    const DCISURFACEINFO *info = &original->info.surface;
    describe(&s->info.surface, DCI_OVERLAY, info->dwWidth, info->dwHeight, info->dwBitCount, info->dwCompression, info->dwMask);
    /* 目的色鍵由此覆疊提供，使用程式可直接將這個顏色畫在主表面。 */
    s->info.overlay.dwChromakeyValue = 0xff00ff;
    s->info.overlay.dwChromakeyMask = 0x00ffffff;
    s->output = dc; s->buffer = original->buffer; s->associated = original;
    ++original->overlays; InterlockedIncrement(&s->buffer->refs);
    ReleaseSRWLockExclusive(&original->buffer->lock);
    publish_surface(s);
    *output = &s->info.overlay;
    return DCI_OK;
}

DCIRVAL WINAPI DCIBeginAccess(DCISURFACEINFO *info, int x, int y, int dx, int dy) {
    if (!info || info->dwSize < sizeof *info) return DCI_FAIL_INVALIDSURFACE;
    if (dx <= 0 || dy <= 0 || (int64_t)x+dx > INT32_MAX || (int64_t)y+dy > INT32_MAX) return DCI_ERR_INVALIDRECT;
    RECT r = {x, y, x+dx, y+dy};
    if (info->BeginAccess) return info->BeginAccess(info, &r);
    return info->dwOffSurface ? DCI_OK : DCI_FAIL_INVALIDSURFACE;
}

void WINAPI DCIEndAccess(DCISURFACEINFO *info) {
    if (info && info->dwSize >= sizeof *info && info->EndAccess) info->EndAccess(info);
}

void WINAPI DCIDestroy(DCISURFACEINFO *info) {
    if (info && info->dwSize >= sizeof *info && info->DestroySurface) info->DestroySurface(info);
}

DCIRVAL WINAPI DCIDraw(DCIOFFSCREEN *info) {
    if (!info || info->dciInfo.dwSize < sizeof *info || !info->Draw) return DCI_FAIL_INVALIDSURFACE;
    return info->Draw(info);
}

DCIRVAL WINAPI DCISetClipList(DCIOFFSCREEN *info, RGNDATA *data) {
    if (!info || info->dciInfo.dwSize < sizeof *info || !info->SetClipList) return DCI_FAIL_INVALIDSURFACE;
    return info->SetClipList(info, data);
}

DCIRVAL WINAPI DCISetDestination(DCIOFFSCREEN *info, RECT *dst, RECT *src) {
    if (!info || info->dciInfo.dwSize < sizeof *info || !info->SetDestination) return DCI_FAIL_INVALIDSURFACE;
    return info->SetDestination(info, dst, src);
}

DCIRVAL WINAPI DCISetSrcDestClip(DCIOFFSCREEN *info, RECT *src, RECT *dst, RGNDATA *data) {
    DciSurface *s = find_surface(info);
    if (s) {
        DCIRVAL result = (s->info.surface.dwDCICaps & DCI_SURFACE_TYPE) == DCI_OFFSCREEN ?
                         configure_surface(s, dst, src, data, TRUE, TRUE) : DCI_FAIL_INVALIDSURFACE;
        drop_surface(s);
        return result;
    }
    DCIRVAL result = DCISetDestination(info, dst, src);
    return DCI_SUCCESS(result) ? DCISetClipList(info, data) : result;
}

/* Win32 SDK 同時提供 C 呼叫慣例的 ENUM_CALLBACK 與 WINAPI 的驅動回呼欄位。
   x86 以呼叫前的框架恢復堆疊，兩種程式都可逐項列舉。 */
#if defined(__i386__)
__attribute__((naked, noipa, cdecl)) static void enumerate_format(void *fn __attribute__((unused)),
        DCISURFACEINFO *info __attribute__((unused)), void *context __attribute__((unused))) {
    __asm__ volatile("pushl %ebp\n\tmovl %esp,%ebp\n\tpushl 16(%ebp)\n\tpushl 12(%ebp)\n\tcall *8(%ebp)\n\tleave\n\tret");
}
#else
static void enumerate_format(void *fn, DCISURFACEINFO *info, void *context) {
    ((ENUM_CALLBACK)fn)(info, context);
}
#endif

int WINAPI DCIEnum(HDC dc, RECT *dst, RECT *src, void *callback, void *context) {
    if (!device_dc(dc) || !callback) return DCI_FAIL_INVALIDSURFACE;
    RECT full = {0, 0, GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES)};
    RECT from = src ? *src : full, to = dst ? *dst : full;
    if (!positive_rect(&from) || !positive_rect(&to)) return DCI_ERR_INVALIDRECT;
    DWORD width = (DWORD)(from.right-from.left), height = (DWORD)(from.bottom-from.top);
    static const DWORD bpp[] = {32, 24, 16, 16, 8, 4, 1};
    static const DWORD masks[3] = {0xf800, 0x07e0, 0x001f};
    for (unsigned i = 0; i < sizeof bpp / sizeof bpp[0]; ++i) {
        DWORD compression = i == 3 ? BI_BITFIELDS : BI_RGB;
        DCIRVAL result = geometry(width, height, bpp[i], compression, masks);
        if (result != DCI_OK) return result;
        DCIOFFSCREEN description = {0};
        describe(&description.dciInfo, DCI_OFFSCREEN, width, height, bpp[i], compression, masks);
        enumerate_format(callback, &description.dciInfo, context);
    }
    return DCI_OK;
}

static void discard_dci_surfaces(void) {
    AcquireSRWLockExclusive(&surface_lock);
    DciSurface *remaining = surfaces;
    surfaces = NULL;
    ReleaseSRWLockExclusive(&surface_lock);
    while (remaining) {
        DciSurface *next = remaining->next;
        drop_surface(remaining);
        remaining = next;
    }
}
