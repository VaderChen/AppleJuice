// ---- CImageList、CArchiveStream 與點陣圖輔助（系統色重新著色、灰階浮雕、抖色） ----
// 影像清單的建立、繪製與序列化都交給客體 comctl32（引擎既有的影像清單後端）；這裡維護
// HIMAGELIST 與 CImageList 物件的 CHandleMap 對應與 MFC 呼叫契約。點陣圖輔助直接以客體 GDI32
// 合成，實際像素由引擎的 GDI 後端產生。

#include <shlwapi.h>

// _AfxGetComCtlVersion：comctl32 的 DllGetVersion 以 MAKELONG(次版本, 主版本) 快取；取不到時視為 4.0。
static DWORD mfc_comctl_version(void) {
    static LONG cached = -1;
    LONG version = InterlockedCompareExchange(&cached, -1, -1);
    if (version != -1)
        return (DWORD)version;
    DWORD found = MAKELONG(0, 4);
    const HMODULE module = GetModuleHandleW(L"comctl32.dll");
    const DLLGETVERSIONPROC procedure = module ? (DLLGETVERSIONPROC)(void (*)(void))GetProcAddress(module, "DllGetVersion") : NULL;
    if (procedure) {
        DLLVERSIONINFO info = {sizeof(info), 0, 0, 0, 0};
        if (SUCCEEDED(procedure(&info)))
            found = MAKELONG(info.dwMinorVersion, info.dwMajorVersion);
    }
    InterlockedExchange(&cached, (LONG)found);
    return found;
}

// ---- CArchiveStream：把 CArchive 包成 IStream，供 ImageList_Read／ImageList_Write 使用 ----

typedef struct MfcArchiveStream {
    IStream stream;
    MfcArchive *archive;
} MfcArchiveStream;

_Static_assert(sizeof(MfcArchiveStream) == 8, "x86 CArchiveStream");

static const GUID mfc_iid_stream = {0x0000000c, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

static MfcArchive *archive_stream_archive(IStream *stream) { return ((MfcArchiveStream *)stream)->archive; }

static HRESULT STDMETHODCALLTYPE archive_stream_query_interface(IStream *stream, REFIID iid, void **out) {
    if (!IsEqualGUID(iid, &mfc_iid_unknown) && !IsEqualGUID(iid, &mfc_iid_stream))
        return E_NOINTERFACE;
    if (!out)
        return E_POINTER;
    *out = stream;
    return S_OK;
}

// 物件位於呼叫端堆疊上，參考計數固定為 1。
static ULONG STDMETHODCALLTYPE archive_stream_reference(IStream *stream) {
    (void)stream;
    return 1;
}

typedef struct ArchiveStreamTransfer {
    MfcArchive *archive;
    void *buffer;
    UINT count, done;
    BOOL writing;
} ArchiveStreamTransfer;

static void archive_stream_transfer(void *context) {
    ArchiveStreamTransfer *transfer = context;
    if (transfer->writing) {
        MfcArchiveWrite(transfer->archive, transfer->buffer, transfer->count);
        transfer->done = transfer->count;
    } else {
        transfer->done = MfcArchiveRead(transfer->archive, transfer->buffer, transfer->count);
    }
}

// CArchive 擲出的 CException 一律刪除並回報 E_UNEXPECTED。
static HRESULT archive_stream_guarded(MfcGuardedCall call, void *context) {
    MfcException *exception = mfc_call_guarded(call, context, NULL);
    if (!exception)
        return S_OK;
    MfcExceptionDelete(exception);
    return E_UNEXPECTED;
}

static HRESULT STDMETHODCALLTYPE archive_stream_read(IStream *stream, void *buffer, ULONG count, ULONG *read) {
    ArchiveStreamTransfer transfer = {archive_stream_archive(stream), buffer, count, 0, FALSE};
    const HRESULT result = archive_stream_guarded(archive_stream_transfer, &transfer);
    if (SUCCEEDED(result) && read)
        *read = transfer.done;
    return result;
}

static HRESULT STDMETHODCALLTYPE archive_stream_write(IStream *stream, const void *buffer, ULONG count, ULONG *written) {
    ArchiveStreamTransfer transfer = {archive_stream_archive(stream), (void *)buffer, count, 0, TRUE};
    const HRESULT result = archive_stream_guarded(archive_stream_transfer, &transfer);
    if (SUCCEEDED(result) && written)
        *written = transfer.done;
    return result;
}

typedef struct ArchiveStreamSeek {
    MfcArchive *archive;
    LONGLONG offset;
    UINT origin;
    ULONGLONG position;
} ArchiveStreamSeek;

// 先把緩衝區寫回檔案，再由 CFile::Seek 移動位置。
static void archive_stream_seek_file(void *context) {
    ArchiveStreamSeek *seek = context;
    MfcArchiveFlush(seek->archive);
    MfcFile *file = seek->archive->file;
    seek->position = file->vtable->seek(file, seek->offset, seek->origin);
}

static HRESULT STDMETHODCALLTYPE archive_stream_seek(IStream *stream, LARGE_INTEGER move, DWORD origin,
                                                      ULARGE_INTEGER *position) {
    MfcArchive *archive = archive_stream_archive(stream);
    if (!archive->file)
        return E_NOTIMPL;
    ArchiveStreamSeek seek = {archive, move.QuadPart, origin, 0};
    const HRESULT result = archive_stream_guarded(archive_stream_seek_file, &seek);
    if (SUCCEEDED(result) && position)
        position->QuadPart = seek.position;
    return result;
}

static HRESULT STDMETHODCALLTYPE archive_stream_set_size(IStream *stream, ULARGE_INTEGER size) {
    (void)stream;
    (void)size;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE archive_stream_copy_to(IStream *stream, IStream *target, ULARGE_INTEGER count,
                                                         ULARGE_INTEGER *read, ULARGE_INTEGER *written) {
    (void)stream, (void)target, (void)count, (void)read, (void)written;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE archive_stream_commit(IStream *stream, DWORD flags) {
    (void)stream, (void)flags;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE archive_stream_revert(IStream *stream) {
    (void)stream;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE archive_stream_region(IStream *stream, ULARGE_INTEGER offset, ULARGE_INTEGER count,
                                                        DWORD type) {
    (void)stream, (void)offset, (void)count, (void)type;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE archive_stream_stat(IStream *stream, STATSTG *stat, DWORD flags) {
    (void)stream, (void)stat, (void)flags;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE archive_stream_clone(IStream *stream, IStream **clone) {
    (void)stream, (void)clone;
    return E_NOTIMPL;
}

static const IStreamVtbl archive_stream_vtable = {
    archive_stream_query_interface, archive_stream_reference, archive_stream_reference,
    archive_stream_read, archive_stream_write, archive_stream_seek, archive_stream_set_size,
    archive_stream_copy_to, archive_stream_commit, archive_stream_revert, archive_stream_region,
    archive_stream_region, archive_stream_stat, archive_stream_clone,
};

static void archive_stream_init(MfcArchiveStream *stream, MfcArchive *archive) {
    stream->stream.lpVtbl = (IStreamVtbl *)&archive_stream_vtable;
    stream->archive = archive;
}

// ---- CImageList ----

static void *__attribute__((thiscall)) image_list_destroy(MfcImageList *list, UINT flags);

static const MfcSlot image_list_vtable[] = {
    MFC_SLOT(MfcClassCImageList), MFC_SLOT(image_list_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4),
};

static void image_list_construct(MfcImageList *list) {
    list->vtable = image_list_vtable;
    list->handle = NULL;
}

MfcImageList *__attribute__((thiscall)) MfcImageListConstruct(MfcImageList *list) {
    image_list_construct(list);
    return list;
}

void *__cdecl MfcCImageListCreateObject(void) {
    MfcImageList *list = MfcOperatorNew(sizeof(*list));
    if (list)
        image_list_construct(list);
    return list;
}

MfcImageList *WINAPI MfcImageListFromHandle(HIMAGELIST handle) { return handle_from(mfc_map_image_list, handle); }

MfcImageList *WINAPI MfcImageListFromHandlePermanent(HIMAGELIST handle) {
    return handle_lookup_permanent(mfc_map_image_list, handle);
}

BOOL __attribute__((thiscall)) MfcImageListAttach(MfcImageList *list, HIMAGELIST handle) {
    if (!handle)
        return FALSE;
    list->handle = handle;
    handle_set_permanent(mfc_map_image_list, handle, list);
    return TRUE;
}

HIMAGELIST __attribute__((thiscall)) MfcImageListDetach(MfcImageList *list) {
    const HIMAGELIST handle = list->handle;
    if (handle)
        handle_remove_permanent(mfc_map_image_list, handle);
    list->handle = NULL;
    return handle;
}

BOOL __attribute__((thiscall)) MfcImageListDeleteImageList(MfcImageList *list) {
    return list->handle ? ImageList_Destroy(MfcImageListDetach(list)) : FALSE;
}

void __attribute__((thiscall)) MfcImageListDestruct(MfcImageList *list) {
    list->vtable = image_list_vtable;
    MfcImageListDeleteImageList(list);
}

static void *__attribute__((thiscall)) image_list_destroy(MfcImageList *list, UINT flags) {
    return object_delete(list, flags, (MfcObjectDestructor)MfcImageListDestruct, sizeof(*list));
}

BOOL __attribute__((thiscall)) MfcImageListCreate(MfcImageList *list, int cx, int cy, UINT flags, int initial,
                                                  int grow) {
    return MfcImageListAttach(list, ImageList_Create(cx, cy, flags, initial, grow));
}

// Create(UINT／LPCTSTR nBitmapID, cx, nGrow, crMask)：點陣圖資源依模組鏈尋找。
BOOL __attribute__((thiscall)) MfcImageListCreateFromBitmap(MfcImageList *list, LPCWSTR bitmap, int cx, int grow,
                                                            COLORREF mask) {
    const HINSTANCE instance = AfxFindResourceHandle(bitmap, MAKEINTRESOURCEW(2));
    return MfcImageListAttach(list, ImageList_LoadImageW(instance, bitmap, cx, grow, mask, IMAGE_BITMAP, 0));
}

BOOL __attribute__((thiscall)) MfcImageListCreateMerged(MfcImageList *list, const MfcImageList *first, int first_image,
                                                        const MfcImageList *second, int second_image, int dx, int dy) {
    return MfcImageListAttach(list, ImageList_Merge(first->handle, first_image, second->handle, second_image, dx, dy));
}

BOOL __attribute__((thiscall)) MfcImageListCreateCopy(MfcImageList *list, const MfcImageList *source) {
    return MfcImageListAttach(list, ImageList_Duplicate(source->handle));
}

// comctl32 6 之前的 IMAGELISTDRAWPARAMS 沒有 fState 之後的欄位。
BOOL __attribute__((thiscall)) MfcImageListDrawIndirectParams(MfcImageList *list, IMAGELISTDRAWPARAMS *params) {
    if (HIWORD(mfc_comctl_version()) < 6)
        params->cbSize = IMAGELISTDRAWPARAMS_V3_SIZE;
    params->himl = list->handle;
    return ImageList_DrawIndirect(params);
}

BOOL __attribute__((thiscall)) MfcImageListDrawIndirect(MfcImageList *list, MfcDC *dc, int image, POINT point,
                                                        SIZE size, POINT origin, UINT style, DWORD rop,
                                                        COLORREF background, COLORREF foreground, DWORD state,
                                                        DWORD frame, COLORREF effect) {
    IMAGELISTDRAWPARAMS params = {
        .cbSize = sizeof(params), .i = image, .hdcDst = dc->handle, .x = point.x, .y = point.y,
        .cx = size.cx, .cy = size.cy, .xBitmap = origin.x, .yBitmap = origin.y, .rgbBk = background,
        .rgbFg = foreground, .fStyle = style, .dwRop = rop, .fState = state, .Frame = frame, .crEffect = effect,
    };
    return MfcImageListDrawIndirectParams(list, &params);
}

// Read 直接取得新的控制代碼（與 MFC 相同，不登錄永久對應）；Write 序列化目前的影像清單。
BOOL __attribute__((thiscall)) MfcImageListRead(MfcImageList *list, MfcArchive *archive) {
    MfcArchiveStream stream;
    archive_stream_init(&stream, archive);
    // 與 Create 系列相同經 Attach 登錄永久對應，FromHandlePermanent 與控制項的 RemoveImageList 才認得它。
    return MfcImageListAttach(list, ImageList_Read(&stream.stream));
}

BOOL __attribute__((thiscall)) MfcImageListWrite(MfcImageList *list, MfcArchive *archive) {
    MfcArchiveStream stream;
    archive_stream_init(&stream, archive);
    return ImageList_Write(list->handle, &stream.stream);
}

// ---- AfxLoadSysColorBitmap：把按鈕點陣圖的標準 16 色換成目前的系統色 ----

// RGBQUAD 以 DWORD 讀取時為 0x00RRGGBB；GetSysColor 回傳 0x00BBGGRR。
static DWORD color_to_rgbquad(COLORREF color) {
    return (color & 0xff) << 16 | (color & 0xff00) | (color >> 16 & 0xff);
}

HBITMAP WINAPI AfxLoadSysColorBitmap(HINSTANCE instance, HRSRC resource, BOOL mono) {
    static const struct { DWORD from; int to; } system_colors[] = {
        {0x000000, COLOR_BTNTEXT}, {0x808080, COLOR_BTNSHADOW}, {0xc0c0c0, COLOR_BTNFACE}, {0xffffff, COLOR_BTNHIGHLIGHT},
    };
    const HGLOBAL loaded = LoadResource(instance, resource);
    const BITMAPINFOHEADER *header = loaded ? LockResource(loaded) : NULL;
    const DWORD available = header ? SizeofResource(instance, resource) : 0;
    if (!header || available < sizeof(*header) || header->biSize < sizeof(*header) || header->biSize > available ||
        header->biBitCount > 8 || !header->biBitCount)
        return NULL;
    // 色表項目數：biClrUsed 有指定且不超過位元深度時以它為準。
    const DWORD full = 1u << header->biBitCount;
    const DWORD colors = header->biClrUsed && header->biClrUsed <= full ? header->biClrUsed : full;
    const LONG width = header->biWidth, height = header->biHeight < 0 ? -header->biHeight : header->biHeight;
    const DWORD table_end = header->biSize + colors * sizeof(RGBQUAD);
    const ULONGLONG stride = ((ULONGLONG)(width > 0 ? width : 0) * header->biBitCount + 31) / 32 * 4;
    if (width <= 0 || height <= 0 || table_end > available ||
        (header->biCompression == BI_RGB && stride * (ULONGLONG)height > available - table_end))
        return NULL;

    BITMAPINFOHEADER *copy = malloc(table_end);
    if (!copy)
        return NULL;
    memcpy(copy, header, table_end);
    copy->biClrUsed = colors;
    DWORD *table = (DWORD *)((BYTE *)copy + copy->biSize);
    const DWORD remap = colors < 16 ? colors : 16;
    for (DWORD index = 0; index < remap; ++index) {
        for (size_t map = 0; map < sizeof(system_colors) / sizeof(*system_colors); ++map) {
            if (table[index] != system_colors[map].from)
                continue;
            if (!mono)
                table[index] = color_to_rgbquad(GetSysColor(system_colors[map].to));
            else if (system_colors[map].to != COLOR_BTNTEXT)
                table[index] = 0xffffff; // 單色版除了文字色都變白
            break;
        }
    }

    const HDC screen = GetDC(NULL);
    const HBITMAP bitmap = screen ? CreateCompatibleBitmap(screen, width, height) : NULL;
    if (bitmap) {
        const HDC glyphs = CreateCompatibleDC(screen);
        const HGDIOBJ saved = glyphs ? SelectObject(glyphs, bitmap) : NULL;
        if (saved) {
            StretchDIBits(glyphs, 0, 0, width, height, 0, 0, width, height, (const BYTE *)header + table_end,
                          (const BITMAPINFO *)copy, DIB_RGB_COLORS, SRCCOPY);
            SelectObject(glyphs, saved);
        }
        if (glyphs)
            DeleteDC(glyphs);
    }
    if (screen)
        ReleaseDC(NULL, screen);
    free(copy);
    return bitmap;
}

// ---- AfxGetGrayBitmap／AfxDrawGrayBitmap／AfxGetDitheredBitmap／AfxDrawDitheredBitmap ----

typedef struct BitmapScratch {
    HDC image_dc, mask_dc; // 來源影像與單色遮罩
    HBITMAP mask;
    HGDIOBJ image_saved, mask_saved;
    BITMAP info;
} BitmapScratch;

static BOOL bitmap_scratch_open(BitmapScratch *scratch, HDC reference, HGDIOBJ source) {
    *scratch = (BitmapScratch){0};
    if (!source || !GetObjectW(source, sizeof(scratch->info), &scratch->info))
        return FALSE;
    scratch->image_dc = CreateCompatibleDC(reference);
    scratch->mask_dc = CreateCompatibleDC(reference);
    scratch->mask = CreateBitmap(scratch->info.bmWidth, scratch->info.bmHeight, 1, 1, NULL);
    if (!scratch->image_dc || !scratch->mask_dc || !scratch->mask)
        return FALSE;
    scratch->image_saved = SelectObject(scratch->image_dc, source);
    scratch->mask_saved = SelectObject(scratch->mask_dc, scratch->mask);
    return scratch->image_saved && scratch->mask_saved;
}

static void bitmap_scratch_close(BitmapScratch *scratch) {
    if (scratch->mask_saved)
        SelectObject(scratch->mask_dc, scratch->mask_saved);
    if (scratch->image_saved)
        SelectObject(scratch->image_dc, scratch->image_saved);
    if (scratch->mask)
        DeleteObject(scratch->mask);
    if (scratch->mask_dc)
        DeleteDC(scratch->mask_dc);
    if (scratch->image_dc)
        DeleteDC(scratch->image_dc);
}

// 以左上角像素當透明色建立遮罩（透明處為 1），再以 rop 合併白色像素：
// NOTSRCERASE 讓遮罩只留下非透明、非白色的內容；SRCPAINT 讓透明與白色都成為 1。
static void bitmap_scratch_mask(BitmapScratch *scratch, DWORD rop) {
    const int width = scratch->info.bmWidth, height = scratch->info.bmHeight;
    const COLORREF saved = SetBkColor(scratch->image_dc, GetPixel(scratch->image_dc, 0, 0));
    BitBlt(scratch->mask_dc, 0, 0, width, height, scratch->image_dc, 0, 0, SRCCOPY);
    SetBkColor(scratch->image_dc, RGB(255, 255, 255));
    BitBlt(scratch->mask_dc, 0, 0, width, height, scratch->image_dc, 0, 0, rop);
    SetBkColor(scratch->image_dc, saved);
}

enum { bitmap_rop_dspdxax = 0x00e20746 }; // 遮罩為 1 處填入畫刷，其餘保留目的像素

// 停用狀態的浮雕：內容像素先以亮色畫在右下一點，再以陰影色畫在原位。目的 DC 的背景色須為白色。
static void bitmap_emboss(HDC target, int x, int y, const BitmapScratch *scratch) {
    const int width = scratch->info.bmWidth, height = scratch->info.bmHeight;
    const HBRUSH highlight = CreateSolidBrush(GetSysColor(COLOR_BTNHIGHLIGHT));
    const HBRUSH shadow = CreateSolidBrush(GetSysColor(COLOR_BTNSHADOW));
    const HGDIOBJ saved = SelectObject(target, highlight);
    BitBlt(target, x + 1, y + 1, width, height, scratch->mask_dc, 0, 0, bitmap_rop_dspdxax);
    SelectObject(target, shadow);
    BitBlt(target, x, y, width, height, scratch->mask_dc, 0, 0, bitmap_rop_dspdxax);
    SelectObject(target, saved);
    DeleteObject(highlight);
    DeleteObject(shadow);
}

// 8×8 交錯單色圖樣的畫刷；繪製時以 DC 的文字色與背景色上色。
static HBRUSH bitmap_checker_brush(void) {
    static const WORD pattern[8] = {0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa};
    const HBITMAP bits = CreateBitmap(8, 8, 1, 1, pattern);
    const HBRUSH brush = bits ? CreatePatternBrush(bits) : NULL;
    if (bits)
        DeleteObject(bits);
    return brush;
}

// 目的區域已鋪好交錯圖樣：XOR 來源、以遮罩 AND 掉內容處、再 XOR 回來，內容保留、背景變成交錯圖樣。
static void bitmap_dither(HDC target, int x, int y, const BitmapScratch *scratch) {
    const int width = scratch->info.bmWidth, height = scratch->info.bmHeight;
    BitBlt(target, x, y, width, height, scratch->image_dc, 0, 0, SRCINVERT);
    BitBlt(target, x, y, width, height, scratch->mask_dc, 0, 0, SRCAND);
    BitBlt(target, x, y, width, height, scratch->image_dc, 0, 0, SRCINVERT);
}

// 依來源的位元深度建立同尺寸的目的點陣圖，並選入新的記憶體 DC。
static HDC bitmap_open_target(MfcGdiObject *target, const BITMAP *info, HGDIOBJ *saved) {
    *saved = NULL;
    MfcGdiObjectDeleteObject(target);
    if (!MfcGdiObjectAttach(target, CreateBitmap(info->bmWidth, info->bmHeight, info->bmPlanes, info->bmBitsPixel,
                                                 NULL)))
        return NULL;
    const HDC dc = CreateCompatibleDC(NULL);
    if (dc && !(*saved = SelectObject(dc, target->handle))) {
        DeleteDC(dc);
        return NULL;
    }
    return dc;
}

static void bitmap_close_target(HDC dc, HGDIOBJ saved) {
    if (!dc)
        return;
    SelectObject(dc, saved);
    DeleteDC(dc);
}

void WINAPI AfxGetGrayBitmap(const MfcGdiObject *source, MfcGdiObject *target, COLORREF background) {
    BitmapScratch scratch = {0};
    HGDIOBJ saved = NULL;
    const HDC paint = bitmap_scratch_open(&scratch, NULL, source->handle)
                          ? bitmap_open_target(target, &scratch.info, &saved) : NULL;
    if (paint) {
        bitmap_scratch_mask(&scratch, NOTSRCERASE);
        const RECT bounds = {0, 0, scratch.info.bmWidth, scratch.info.bmHeight};
        const COLORREF previous = SetBkColor(paint, background);
        ExtTextOutW(paint, 0, 0, ETO_OPAQUE, &bounds, NULL, 0, NULL);
        SetBkColor(paint, RGB(255, 255, 255));
        bitmap_emboss(paint, 0, 0, &scratch);
        SetBkColor(paint, previous);
        bitmap_close_target(paint, saved);
    }
    bitmap_scratch_close(&scratch);
}

void WINAPI AfxDrawGrayBitmap(MfcDC *dc, int x, int y, const MfcGdiObject *source, COLORREF background) {
    BitmapScratch scratch = {0};
    if (dc && bitmap_scratch_open(&scratch, dc->handle, source->handle)) {
        bitmap_scratch_mask(&scratch, NOTSRCERASE);
        MfcDCFillSolidRectXY(dc, x, y, scratch.info.bmWidth, scratch.info.bmHeight, background);
        const COLORREF previous = dc->vtable->set_bk_color(dc, RGB(255, 255, 255));
        bitmap_emboss(dc->handle, x, y, &scratch);
        dc->vtable->set_bk_color(dc, previous);
    }
    bitmap_scratch_close(&scratch);
}

void WINAPI AfxGetDitheredBitmap(const MfcGdiObject *source, MfcGdiObject *target, COLORREF first, COLORREF second) {
    BitmapScratch scratch = {0};
    HGDIOBJ saved = NULL;
    const HBRUSH checker = bitmap_checker_brush();
    const HDC paint = checker && bitmap_scratch_open(&scratch, NULL, source->handle)
                          ? bitmap_open_target(target, &scratch.info, &saved) : NULL;
    if (paint) {
        bitmap_scratch_mask(&scratch, SRCPAINT);
        const RECT bounds = {0, 0, scratch.info.bmWidth, scratch.info.bmHeight};
        const COLORREF text = SetTextColor(paint, first), back = SetBkColor(paint, second);
        FillRect(paint, &bounds, checker);
        SetTextColor(paint, text);
        SetBkColor(paint, back);
        bitmap_dither(paint, 0, 0, &scratch);
        bitmap_close_target(paint, saved);
    }
    bitmap_scratch_close(&scratch);
    if (checker)
        DeleteObject(checker);
}

void WINAPI AfxDrawDitheredBitmap(MfcDC *dc, int x, int y, const MfcGdiObject *source, COLORREF first,
                                  COLORREF second) {
    BitmapScratch scratch = {0};
    const HBRUSH checker = bitmap_checker_brush();
    if (checker && dc && bitmap_scratch_open(&scratch, dc->handle, source->handle)) {
        bitmap_scratch_mask(&scratch, SRCPAINT);
        const RECT bounds = {x, y, x + scratch.info.bmWidth, y + scratch.info.bmHeight};
        const COLORREF text = dc->vtable->set_text_color(dc, first), back = dc->vtable->set_bk_color(dc, second);
        FillRect(dc->handle, &bounds, checker);
        dc->vtable->set_text_color(dc, text);
        dc->vtable->set_bk_color(dc, back);
        bitmap_dither(dc->handle, x, y, &scratch);
    }
    bitmap_scratch_close(&scratch);
    if (checker)
        DeleteObject(checker);
}
