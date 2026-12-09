// CGdiObject／CPen／CBrush／CBitmap／CFont 與 CDC／CClientDC／CWindowDC／CPaintDC。
// CDC 有輸出 DC（m_hDC）與屬性 DC（m_hAttribDC）：設定類操作在兩者不同時先套用輸出 DC，
// 再套用屬性 DC 並回傳它的結果；查詢類操作讀屬性 DC；繪製類操作只用輸出 DC。
// 繪製直接交給客體 GDI32／USER32，由引擎既有 GDI 後端完成實際輸出。

typedef void (__attribute__((thiscall)) *MfcGdiDestructor)(void *);

// ---- CGdiObject ----

const MfcRuntimeClass *__attribute__((thiscall)) MfcGdiObjectGetRuntimeClass(const MfcGdiObject *object);
static void *__attribute__((thiscall)) gdi_object_destroy(MfcGdiObject *object, UINT flags);
static void *__attribute__((thiscall)) bitmap_destroy(MfcGdiObject *object, UINT flags);
static void *__attribute__((thiscall)) pen_destroy(MfcGdiObject *object, UINT flags);
static void *__attribute__((thiscall)) brush_destroy(MfcGdiObject *object, UINT flags);
static void *__attribute__((thiscall)) font_destroy(MfcGdiObject *object, UINT flags);

// CGdiObject 家族只有 CObject 的五個槽位；Serialize、AssertValid、Dump 為空實作。
#define MFC_GDI_VTABLE(name, class_function, destroy)                                                 \
    static const MfcSlot name[] = {MFC_SLOT(class_function), MFC_SLOT(destroy), MFC_SLOT(MfcDefault_ret_4), \
                                   MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4)}
MFC_GDI_VTABLE(gdi_object_vtable, MfcClassCGdiObject, gdi_object_destroy);
MFC_GDI_VTABLE(pen_vtable, MfcClassCPen, pen_destroy);
MFC_GDI_VTABLE(brush_vtable, MfcClassCBrush, brush_destroy);
MFC_GDI_VTABLE(bitmap_vtable, MfcClassCBitmap, bitmap_destroy);
MFC_GDI_VTABLE(font_vtable, MfcClassCFont, font_destroy);
#undef MFC_GDI_VTABLE

static void gdi_object_construct(MfcGdiObject *object) {
    object->vtable = gdi_object_vtable;
    object->handle = NULL;
}

MfcGdiObject *WINAPI MfcGdiObjectFromHandle(HGDIOBJ handle) { return handle_from(mfc_map_gdi, handle); }

BOOL __attribute__((thiscall)) MfcGdiObjectAttach(MfcGdiObject *object, HGDIOBJ handle) {
    if (!handle)
        return FALSE;
    object->handle = handle;
    handle_set_permanent(mfc_map_gdi, handle, object);
    return TRUE;
}

HGDIOBJ __attribute__((thiscall)) MfcGdiObjectDetach(MfcGdiObject *object) {
    const HGDIOBJ handle = object->handle;
    if (handle)
        handle_remove_permanent(mfc_map_gdi, handle);
    object->handle = NULL;
    return handle;
}

BOOL __attribute__((thiscall)) MfcGdiObjectDeleteObject(MfcGdiObject *object) {
    return object->handle ? DeleteObject(MfcGdiObjectDetach(object)) : FALSE;
}

void __attribute__((thiscall)) MfcGdiObjectDestruct(MfcGdiObject *object) {
    object->vtable = gdi_object_vtable;
    MfcGdiObjectDeleteObject(object);
}

void __attribute__((thiscall)) MfcBitmapDestruct(MfcGdiObject *object) {
    object->vtable = bitmap_vtable;
    MfcGdiObjectDestruct(object);
}

static void *__attribute__((thiscall)) gdi_object_destroy(MfcGdiObject *object, UINT flags) {
    return object_delete(object, flags, (MfcObjectDestructor)MfcGdiObjectDestruct, sizeof(*object));
}
static void *__attribute__((thiscall)) pen_destroy(MfcGdiObject *object, UINT flags) {
    return object_delete(object, flags, (MfcObjectDestructor)MfcGdiObjectDestruct, sizeof(*object));
}
static void *__attribute__((thiscall)) brush_destroy(MfcGdiObject *object, UINT flags) {
    return object_delete(object, flags, (MfcObjectDestructor)MfcGdiObjectDestruct, sizeof(*object));
}
static void *__attribute__((thiscall)) bitmap_destroy(MfcGdiObject *object, UINT flags) {
    return object_delete(object, flags, (MfcObjectDestructor)MfcBitmapDestruct, sizeof(*object));
}
static void *__attribute__((thiscall)) font_destroy(MfcGdiObject *object, UINT flags) {
    return object_delete(object, flags, (MfcObjectDestructor)MfcGdiObjectDestruct, sizeof(*object));
}

// 內嵌在其他類別中的 CFont 成員（例如 CDocument 的預覽字型）：建構時尚未擁有控制代碼。
static void font_construct(MfcGdiObject *font) {
    gdi_object_construct(font);
    font->vtable = font_vtable;
}

void *__cdecl MfcCGdiObjectCreateObject(void) {
    MfcGdiObject *object = mfc_allocate(sizeof(*object));
    gdi_object_construct(object);
    return object;
}

// 建構時建立失敗擲 CResourceException；基底尚未擁有控制代碼，不需額外清理。
static MfcGdiObject *gdi_object_construct_owned(MfcGdiObject *object, const MfcSlot *vtable, HGDIOBJ handle) {
    gdi_object_construct(object);
    object->vtable = vtable;
    if (!MfcGdiObjectAttach(object, handle))
        AfxThrowResourceException();
    return object;
}

MfcGdiObject *__attribute__((thiscall)) MfcPenConstruct(MfcGdiObject *pen, int style, int width, COLORREF color) {
    return gdi_object_construct_owned(pen, pen_vtable, CreatePen(style, width, color));
}

MfcGdiObject *__attribute__((thiscall)) MfcPenConstructExtended(MfcGdiObject *pen, int style, int width,
                                                                const LOGBRUSH *brush, int count, const DWORD *styles) {
    return gdi_object_construct_owned(pen, pen_vtable, ExtCreatePen((DWORD)style, (DWORD)width, brush, (DWORD)count, styles));
}

MfcGdiObject *__attribute__((thiscall)) MfcBrushConstructSolid(MfcGdiObject *brush, COLORREF color) {
    return gdi_object_construct_owned(brush, brush_vtable, CreateSolidBrush(color));
}

MfcGdiObject *__attribute__((thiscall)) MfcBrushConstructHatch(MfcGdiObject *brush, int hatch, COLORREF color) {
    return gdi_object_construct_owned(brush, brush_vtable, CreateHatchBrush(hatch, color));
}

MfcGdiObject *__attribute__((thiscall)) MfcBrushConstructPattern(MfcGdiObject *brush, const MfcGdiObject *bitmap) {
    return gdi_object_construct_owned(brush, brush_vtable, CreatePatternBrush((HBITMAP)bitmap->handle));
}

BOOL __attribute__((thiscall)) MfcBrushCreateDIBPatternBrush(MfcGdiObject *brush, HGLOBAL packed, UINT usage) {
    const void *bits = GlobalLock(packed);
    const BOOL result = MfcGdiObjectAttach(brush, CreateDIBPatternBrushPt(bits, usage));
    GlobalUnlock(packed);
    return result;
}

// CFont::CreatePointFontIndirect：lfHeight 是十分之一點，依屬性 DC 的 LOGPIXELSY 與對映模式換成邏輯高度。
BOOL __attribute__((thiscall)) MfcFontCreatePointFontIndirect(MfcGdiObject *font, const LOGFONTW *source,
                                                              const MfcDC *dc) {
    const HDC device = dc ? dc->attribute : GetDC(NULL);
    LOGFONTW logical = *source;
    POINT point = {0, MulDiv(GetDeviceCaps(device, LOGPIXELSY), logical.lfHeight, 720)};
    POINT origin = {0, 0};
    DPtoLP(device, &point, 1);
    DPtoLP(device, &origin, 1);
    logical.lfHeight = -abs(point.y - origin.y);
    if (!dc)
        ReleaseDC(NULL, device);
    return MfcGdiObjectAttach(font, CreateFontIndirectW(&logical));
}

BOOL __attribute__((thiscall)) MfcFontCreatePointFont(MfcGdiObject *font, int point_size, const WCHAR *face,
                                                      const MfcDC *dc) {
    LOGFONTW logical = {0};
    logical.lfCharSet = DEFAULT_CHARSET;
    logical.lfHeight = point_size;
    string_crt_check(wcsncpy_s(logical.lfFaceName, ARRAYSIZE(logical.lfFaceName), face, _TRUNCATE));
    return MfcFontCreatePointFontIndirect(font, &logical, dc);
}

void WINAPI AfxDeleteObject(HGDIOBJ *object) {
    if (!object)
        AfxThrowInvalidArgException();
    if (*object) {
        DeleteObject(*object);
        *object = NULL;
    }
}

// ---- CDC：建構、附加與解構 ----

static const MfcDCVtable dc_vtable;
static const MfcDCVtable client_dc_vtable, window_dc_vtable, paint_dc_vtable;
static const MfcDCVtable preview_dc_vtable, metafile_dc_vtable;

MfcDC *__attribute__((thiscall)) MfcDCConstruct(MfcDC *dc) {
    dc->vtable = &dc_vtable;
    dc->handle = dc->attribute = NULL;
    dc->printing = FALSE;
    return dc;
}

void *__cdecl MfcCDCCreateObject(void) { return MfcDCConstruct(mfc_allocate(sizeof(MfcDC))); }

MfcDC *WINAPI MfcDCFromHandle(HDC handle) { return handle_from(mfc_map_dc, handle); }

void __attribute__((thiscall)) MfcDCSetAttribDC(MfcDC *dc, HDC handle) { dc->attribute = handle; }
void __attribute__((thiscall)) MfcDCSetOutputDC(MfcDC *dc, HDC handle) { dc->handle = handle; }
void __attribute__((thiscall)) MfcDCReleaseAttribDC(MfcDC *dc) { dc->attribute = NULL; }
void __attribute__((thiscall)) MfcDCReleaseOutputDC(MfcDC *dc) { dc->handle = NULL; }

// Attach／Detach 只影響輸出 DC；屬性 DC 透過虛擬函式預設為同一個。
BOOL __attribute__((thiscall)) MfcDCAttach(MfcDC *dc, HDC handle) {
    if (!handle)
        return FALSE;
    dc->handle = handle;
    handle_set_permanent(mfc_map_dc, handle, dc);
    dc->vtable->set_attribute_dc(dc, handle);
    return TRUE;
}

HDC __attribute__((thiscall)) MfcDCDetach(MfcDC *dc) {
    const HDC handle = dc->handle;
    if (handle)
        handle_remove_permanent(mfc_map_dc, handle);
    dc->vtable->release_attribute_dc(dc);
    dc->handle = NULL;
    return handle;
}

BOOL __attribute__((thiscall)) MfcDCDeleteDC(MfcDC *dc) {
    return dc->handle ? DeleteDC(MfcDCDetach(dc)) : FALSE;
}

void __attribute__((thiscall)) MfcDCDestruct(MfcDC *dc) {
    dc->vtable = &dc_vtable;
    if (dc->handle)
        DeleteDC(MfcDCDetach(dc));
}

static void *__attribute__((thiscall)) dc_destroy(MfcDC *dc, UINT flags) {
    return object_delete(dc, flags, (MfcObjectDestructor)MfcDCDestruct, sizeof(*dc));
}

static HWND window_safe_handle(const MfcWindow *window) { return window ? window->handle : NULL; }

MfcWindowedDC *__attribute__((thiscall)) MfcClientDCConstruct(MfcWindowedDC *dc, const MfcWindow *window) {
    MfcDCConstruct(&dc->dc);
    dc->dc.vtable = &client_dc_vtable;
    dc->window = window_safe_handle(window);
    if (!MfcDCAttach(&dc->dc, GetDC(dc->window)))
        AfxThrowResourceException();
    return dc;
}

MfcWindowedDC *__attribute__((thiscall)) MfcWindowDCConstruct(MfcWindowedDC *dc, const MfcWindow *window) {
    MfcDCConstruct(&dc->dc);
    dc->dc.vtable = &window_dc_vtable;
    dc->window = window_safe_handle(window);
    if (!MfcDCAttach(&dc->dc, GetWindowDC(dc->window)))
        AfxThrowResourceException();
    return dc;
}

// CClientDC 與 CWindowDC 的解構相同：ReleaseDC 後由 CDC 解構收尾。
void __attribute__((thiscall)) MfcWindowedDCDestruct(MfcWindowedDC *dc) {
    ReleaseDC(dc->window, MfcDCDetach(&dc->dc));
    MfcDCDestruct(&dc->dc);
}

MfcPaintDC *__attribute__((thiscall)) MfcPaintDCConstruct(MfcPaintDC *dc, const MfcWindow *window) {
    MfcDCConstruct(&dc->dc);
    dc->dc.vtable = &paint_dc_vtable;
    dc->window = window->handle;
    if (!MfcDCAttach(&dc->dc, BeginPaint(dc->window, &dc->paint)))
        AfxThrowResourceException();
    return dc;
}

void __attribute__((thiscall)) MfcPaintDCDestruct(MfcPaintDC *dc) {
    EndPaint(dc->window, &dc->paint);
    MfcDCDetach(&dc->dc);
    MfcDCDestruct(&dc->dc);
}

static void *__attribute__((thiscall)) windowed_dc_destroy(MfcWindowedDC *dc, UINT flags) {
    return object_delete(dc, flags, (MfcObjectDestructor)MfcWindowedDCDestruct, sizeof(*dc));
}
static void *__attribute__((thiscall)) paint_dc_destroy(MfcPaintDC *dc, UINT flags) {
    return object_delete(dc, flags, (MfcObjectDestructor)MfcPaintDCDestruct, sizeof(*dc));
}

// ---- CDC：狀態與選取 ----

// 設定類操作的共用規則：輸出 DC 與屬性 DC 不同時先設輸出 DC，屬性 DC 存在時以它的結果為準。
#define DC_APPLY(dc, fallback, call)                                   \
    ({                                                                 \
        __typeof__(fallback) dc_result_ = (fallback);                  \
        HDC dc_target_;                                                \
        if ((dc)->handle != (dc)->attribute) {                         \
            dc_target_ = (dc)->handle;                                 \
            dc_result_ = (call);                                       \
        }                                                              \
        if ((dc)->attribute) {                                         \
            dc_target_ = (dc)->attribute;                              \
            dc_result_ = (call);                                       \
        }                                                              \
        dc_result_;                                                    \
    })

int __attribute__((thiscall)) MfcDCSaveDC(MfcDC *dc) {
    int saved = 0;
    if (dc->attribute)
        saved = SaveDC(dc->attribute);
    // 兩個 DC 分開時只能以 -1 還原。
    if (dc->handle != dc->attribute && SaveDC(dc->handle))
        saved = -1;
    return saved;
}

BOOL __attribute__((thiscall)) MfcDCRestoreDC(MfcDC *dc, int saved) {
    BOOL result = TRUE;
    if (dc->handle != dc->attribute)
        result = RestoreDC(dc->handle, saved);
    if (dc->attribute)
        result = result && RestoreDC(dc->attribute, saved);
    return result;
}

MfcGdiObject *WINAPI MfcDCSelectGdiObject(HDC dc, HGDIOBJ object) {
    return MfcGdiObjectFromHandle(SelectObject(dc, object));
}

MfcGdiObject *__attribute__((thiscall)) MfcDCSelectStockObject(MfcDC *dc, int index) {
    const HGDIOBJ stock = GetStockObject(index);
    HGDIOBJ previous = NULL;
    if (dc->handle != dc->attribute)
        previous = SelectObject(dc->handle, stock);
    if (dc->attribute)
        previous = SelectObject(dc->attribute, stock);
    return MfcGdiObjectFromHandle(previous);
}

// CPen／CBrush／CFont／CBitmap／CGdiObject 版本共用：傳回包裝舊物件的（可能是暫時的）CGdiObject。
MfcGdiObject *__attribute__((thiscall)) MfcDCSelectObject(MfcDC *dc, const MfcGdiObject *object) {
    const HGDIOBJ handle = object ? object->handle : NULL;
    HGDIOBJ previous = NULL;
    if (dc->handle != dc->attribute)
        previous = SelectObject(dc->handle, handle);
    if (dc->attribute)
        previous = SelectObject(dc->attribute, handle);
    return MfcGdiObjectFromHandle(previous);
}

// CRgn 版本回傳 SelectObject 的區域型別（SIMPLEREGION 等），失敗為 GDI_ERROR。
int __attribute__((thiscall)) MfcDCSelectRegion(MfcDC *dc, const MfcGdiObject *region) {
    const HGDIOBJ handle = region ? region->handle : NULL;
    return DC_APPLY(dc, (int)HGDI_ERROR, (int)(INT_PTR)SelectObject(dc_target_, handle));
}

MfcGdiObject *__attribute__((thiscall)) MfcDCSelectPalette(MfcDC *dc, const MfcGdiObject *palette, BOOL background) {
    return MfcGdiObjectFromHandle(
        SelectPalette(dc->handle, palette ? (HPALETTE)palette->handle : NULL, background));
}

COLORREF __attribute__((thiscall)) MfcDCSetBkColor(MfcDC *dc, COLORREF color) {
    return DC_APPLY(dc, (COLORREF)CLR_INVALID, SetBkColor(dc_target_, color));
}
COLORREF __attribute__((thiscall)) MfcDCSetTextColor(MfcDC *dc, COLORREF color) {
    return DC_APPLY(dc, (COLORREF)CLR_INVALID, SetTextColor(dc_target_, color));
}
int __attribute__((thiscall)) MfcDCSetBkMode(MfcDC *dc, int mode) {
    return DC_APPLY(dc, 0, SetBkMode(dc_target_, mode));
}
int __attribute__((thiscall)) MfcDCSetPolyFillMode(MfcDC *dc, int mode) {
    return DC_APPLY(dc, 0, SetPolyFillMode(dc_target_, mode));
}
int __attribute__((thiscall)) MfcDCSetROP2(MfcDC *dc, int mode) {
    return DC_APPLY(dc, 0, SetROP2(dc_target_, mode));
}
int __attribute__((thiscall)) MfcDCSetStretchBltMode(MfcDC *dc, int mode) {
    return DC_APPLY(dc, 0, SetStretchBltMode(dc_target_, mode));
}
int __attribute__((thiscall)) MfcDCSetGraphicsMode(MfcDC *dc, int mode) {
    return DC_APPLY(dc, 0, SetGraphicsMode(dc_target_, mode));
}
BOOL __attribute__((thiscall)) MfcDCSetWorldTransform(MfcDC *dc, const XFORM *transform) {
    return DC_APPLY(dc, FALSE, SetWorldTransform(dc_target_, transform));
}
BOOL __attribute__((thiscall)) MfcDCModifyWorldTransform(MfcDC *dc, const XFORM *transform, DWORD mode) {
    return DC_APPLY(dc, FALSE, ModifyWorldTransform(dc_target_, transform, mode));
}
int __attribute__((thiscall)) MfcDCSetMapMode(MfcDC *dc, int mode) {
    return DC_APPLY(dc, 0, SetMapMode(dc_target_, mode));
}
UINT __attribute__((thiscall)) MfcDCSetTextAlign(MfcDC *dc, UINT flags) {
    return DC_APPLY(dc, (UINT)GDI_ERROR, SetTextAlign(dc_target_, flags));
}
int __attribute__((thiscall)) MfcDCSetTextJustification(MfcDC *dc, int extra, int count) {
    return DC_APPLY(dc, 0, SetTextJustification(dc_target_, extra, count));
}
int __attribute__((thiscall)) MfcDCSetTextCharacterExtra(MfcDC *dc, int extra) {
    return DC_APPLY(dc, (int)0x8000000, SetTextCharacterExtra(dc_target_, extra));
}
DWORD __attribute__((thiscall)) MfcDCSetMapperFlags(MfcDC *dc, DWORD flags) {
    return DC_APPLY(dc, (DWORD)GDI_ERROR, SetMapperFlags(dc_target_, flags));
}
BOOL __attribute__((thiscall)) MfcDCSetColorAdjustment(MfcDC *dc, const COLORADJUSTMENT *adjustment) {
    return DC_APPLY(dc, FALSE, SetColorAdjustment(dc_target_, adjustment));
}
DWORD __attribute__((thiscall)) MfcDCGetLayout(const MfcDC *dc) { return GetLayout(dc->handle); }
DWORD __attribute__((thiscall)) MfcDCSetLayout(MfcDC *dc, DWORD layout) { return SetLayout(dc->handle, layout); }

int __attribute__((thiscall)) MfcDCSetArcDirection(MfcDC *dc, int direction) {
    return DC_APPLY(dc, 0, SetArcDirection(dc_target_, direction));
}

// ---- CDC：座標對映（CPoint／CSize 以隱藏回傳指標傳回） ----

#define DC_POINT_METHOD(name, api)                                                          \
    POINT *__attribute__((thiscall)) name(MfcDC *dc, POINT *out, int x, int y) {            \
        POINT point = {0, 0};                                                               \
        if (dc->handle != dc->attribute)                                                    \
            api(dc->handle, x, y, &point);                                                  \
        if (dc->attribute)                                                                  \
            api(dc->attribute, x, y, &point);                                               \
        *out = point;                                                                       \
        return out;                                                                         \
    }
#define DC_SIZE_METHOD(name, api)                                                           \
    SIZE *__attribute__((thiscall)) name(MfcDC *dc, SIZE *out, int x, int y) {              \
        SIZE size = {0, 0};                                                                 \
        if (dc->handle != dc->attribute)                                                    \
            api(dc->handle, x, y, &size);                                                   \
        if (dc->attribute)                                                                  \
            api(dc->attribute, x, y, &size);                                                \
        *out = size;                                                                        \
        return out;                                                                         \
    }
#define DC_SCALE_METHOD(name, api)                                                          \
    SIZE *__attribute__((thiscall)) name(MfcDC *dc, SIZE *out, int x_num, int x_den,        \
                                         int y_num, int y_den) {                            \
        SIZE size = {0, 0};                                                                 \
        if (dc->handle != dc->attribute)                                                    \
            api(dc->handle, x_num, x_den, y_num, y_den, &size);                             \
        if (dc->attribute)                                                                  \
            api(dc->attribute, x_num, x_den, y_num, y_den, &size);                          \
        *out = size;                                                                        \
        return out;                                                                         \
    }

DC_POINT_METHOD(MfcDCSetViewportOrg, SetViewportOrgEx)
DC_POINT_METHOD(MfcDCOffsetViewportOrg, OffsetViewportOrgEx)
DC_POINT_METHOD(MfcDCSetWindowOrg, SetWindowOrgEx)
DC_POINT_METHOD(MfcDCOffsetWindowOrg, OffsetWindowOrgEx)
DC_SIZE_METHOD(MfcDCSetViewportExt, SetViewportExtEx)
DC_SIZE_METHOD(MfcDCSetWindowExt, SetWindowExtEx)
DC_SCALE_METHOD(MfcDCScaleViewportExt, ScaleViewportExtEx)
DC_SCALE_METHOD(MfcDCScaleWindowExt, ScaleWindowExtEx)

static SIZE dc_window_ext(const MfcDC *dc) {
    SIZE size = {0, 0};
    GetWindowExtEx(dc->attribute, &size);
    return size;
}
static SIZE dc_viewport_ext(const MfcDC *dc) {
    SIZE size = {0, 0};
    GetViewportExtEx(dc->attribute, &size);
    return size;
}

void __attribute__((thiscall)) MfcDCDPtoLPSize(const MfcDC *dc, SIZE *size) {
    const SIZE window = dc_window_ext(dc), viewport = dc_viewport_ext(dc);
    size->cx = MulDiv(size->cx, abs(window.cx), abs(viewport.cx));
    size->cy = MulDiv(size->cy, abs(window.cy), abs(viewport.cy));
}

void __attribute__((thiscall)) MfcDCLPtoDPSize(const MfcDC *dc, SIZE *size) {
    const SIZE window = dc_window_ext(dc), viewport = dc_viewport_ext(dc);
    size->cx = MulDiv(size->cx, abs(viewport.cx), abs(window.cx));
    size->cy = MulDiv(size->cy, abs(viewport.cy), abs(window.cy));
}

enum { mfc_himetric_inch = 2540 };

// 受限對映模式（MM_LOMETRIC 等）對實體英吋換算；MM_TEXT 與 MM_ISOTROPIC／ANISOTROPIC 以邏輯英吋換算。
// MFC 允許 this 為 NULL：此時使用螢幕的每英吋像素數（afxData）。
static BOOL dc_constrained_mode(const MfcDC *dc, int *mode) {
    if (!dc)
        return FALSE;
    *mode = GetMapMode(dc->attribute);
    return *mode < MM_ISOTROPIC && *mode != MM_TEXT;
}

static void dc_pixels_per_inch(const MfcDC *dc, int *x, int *y) {
    HDC device = dc ? dc->attribute : GetDC(NULL);
    *x = GetDeviceCaps(device, LOGPIXELSX);
    *y = GetDeviceCaps(device, LOGPIXELSY);
    if (!dc)
        ReleaseDC(NULL, device);
}

void __attribute__((thiscall)) MfcDCDPtoHIMETRIC(MfcDC *dc, SIZE *size) {
    int mode = MM_TEXT;
    if (dc_constrained_mode(dc, &mode)) {
        dc->vtable->set_map_mode(dc, MM_HIMETRIC);
        MfcDCDPtoLPSize(dc, size);
        dc->vtable->set_map_mode(dc, mode);
        return;
    }
    int x, y;
    dc_pixels_per_inch(dc, &x, &y);
    size->cx = MulDiv(size->cx, mfc_himetric_inch, x);
    size->cy = MulDiv(size->cy, mfc_himetric_inch, y);
}

void __attribute__((thiscall)) MfcDCHIMETRICtoDP(MfcDC *dc, SIZE *size) {
    int mode = MM_TEXT;
    if (dc_constrained_mode(dc, &mode)) {
        dc->vtable->set_map_mode(dc, MM_HIMETRIC);
        MfcDCLPtoDPSize(dc, size);
        dc->vtable->set_map_mode(dc, mode);
        return;
    }
    int x, y;
    dc_pixels_per_inch(dc, &x, &y);
    size->cx = MulDiv(size->cx, x, mfc_himetric_inch);
    size->cy = MulDiv(size->cy, y, mfc_himetric_inch);
}

void __attribute__((thiscall)) MfcDCLPtoHIMETRIC(MfcDC *dc, SIZE *size) {
    MfcDCLPtoDPSize(dc, size);
    MfcDCDPtoHIMETRIC(dc, size);
}

void __attribute__((thiscall)) MfcDCHIMETRICtoLP(MfcDC *dc, SIZE *size) {
    MfcDCHIMETRICtoDP(dc, size);
    MfcDCDPtoLPSize(dc, size);
}

// ---- CDC：裁剪 ----

int __attribute__((thiscall)) MfcDCGetClipBox(const MfcDC *dc, RECT *rect) { return GetClipBox(dc->handle, rect); }
static BOOL __attribute__((thiscall)) dc_pt_visible(const MfcDC *dc, int x, int y) { return PtVisible(dc->handle, x, y); }
static BOOL __attribute__((thiscall)) dc_rect_visible(const MfcDC *dc, const RECT *rect) {
    return RectVisible(dc->handle, rect);
}

int __attribute__((thiscall)) MfcDCSelectClipRgn(MfcDC *dc, const MfcGdiObject *region) {
    const HRGN handle = region ? (HRGN)region->handle : NULL;
    return DC_APPLY(dc, ERROR, SelectClipRgn(dc_target_, handle));
}

int __attribute__((thiscall)) MfcDCSelectClipRgnMode(MfcDC *dc, const MfcGdiObject *region, int mode) {
    const HRGN handle = region ? (HRGN)region->handle : NULL;
    return DC_APPLY(dc, ERROR, ExtSelectClipRgn(dc_target_, handle, mode));
}

int __attribute__((thiscall)) MfcDCExcludeClipRect(MfcDC *dc, int left, int top, int right, int bottom) {
    return DC_APPLY(dc, ERROR, ExcludeClipRect(dc_target_, left, top, right, bottom));
}
int __attribute__((thiscall)) MfcDCExcludeClipRectRect(MfcDC *dc, const RECT *rect) {
    return MfcDCExcludeClipRect(dc, rect->left, rect->top, rect->right, rect->bottom);
}
int __attribute__((thiscall)) MfcDCIntersectClipRect(MfcDC *dc, int left, int top, int right, int bottom) {
    return DC_APPLY(dc, ERROR, IntersectClipRect(dc_target_, left, top, right, bottom));
}
int __attribute__((thiscall)) MfcDCIntersectClipRectRect(MfcDC *dc, const RECT *rect) {
    return MfcDCIntersectClipRect(dc, rect->left, rect->top, rect->right, rect->bottom);
}
// OffsetClipRgn(int, int) 與 OffsetClipRgn(SIZE) 的 x86 堆疊參數相同。
int __attribute__((thiscall)) MfcDCOffsetClipRgn(MfcDC *dc, int x, int y) {
    return DC_APPLY(dc, ERROR, OffsetClipRgn(dc_target_, x, y));
}

// 路徑只存在輸出 DC；成功後把裁剪區域複製到屬性 DC。
BOOL __attribute__((thiscall)) MfcDCSelectClipPath(MfcDC *dc, int mode) {
    if (!SelectClipPath(dc->handle, mode))
        return FALSE;
    BOOL result = TRUE;
    if (dc->handle != dc->attribute) {
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        if (GetClipRgn(dc->handle, region) < 0 || !SelectClipRgn(dc->attribute, region))
            result = FALSE;
        DeleteObject(region);
    }
    return result;
}

// ---- CDC：線段（輸出 DC 繪製，屬性 DC 同步目前位置） ----

POINT *__attribute__((thiscall)) MfcDCMoveTo(MfcDC *dc, POINT *out, int x, int y) {
    POINT point = {0, 0};
    if (dc->handle != dc->attribute)
        MoveToEx(dc->handle, x, y, &point);
    if (dc->attribute)
        MoveToEx(dc->attribute, x, y, &point);
    *out = point;
    return out;
}

BOOL __attribute__((thiscall)) MfcDCLineTo(MfcDC *dc, int x, int y) {
    if (dc->attribute && dc->handle != dc->attribute)
        MoveToEx(dc->attribute, x, y, NULL);
    return LineTo(dc->handle, x, y);
}

static void dc_sync_position(const MfcDC *dc) {
    if (dc->handle == dc->attribute)
        return;
    POINT point = {0, 0};
    GetCurrentPositionEx(dc->handle, &point);
    MoveToEx(dc->attribute, point.x, point.y, NULL);
}

BOOL __attribute__((thiscall)) MfcDCArcTo(MfcDC *dc, int left, int top, int right, int bottom, int x1, int y1,
                                          int x2, int y2) {
    const BOOL result = ArcTo(dc->handle, left, top, right, bottom, x1, y1, x2, y2);
    dc_sync_position(dc);
    return result;
}

BOOL __attribute__((thiscall)) MfcDCPolyDraw(MfcDC *dc, const POINT *points, const BYTE *types, int count) {
    const BOOL result = PolyDraw(dc->handle, points, types, count);
    dc_sync_position(dc);
    return result;
}

BOOL __attribute__((thiscall)) MfcDCPolylineTo(MfcDC *dc, const POINT *points, int count) {
    const BOOL result = PolylineTo(dc->handle, points, (DWORD)count);
    dc_sync_position(dc);
    return result;
}

BOOL __attribute__((thiscall)) MfcDCPolyBezierTo(MfcDC *dc, const POINT *points, int count) {
    const BOOL result = PolyBezierTo(dc->handle, points, (DWORD)count);
    dc_sync_position(dc);
    return result;
}

// AfxEnumMetaFileProc：會因 CDC 衍生類別而不同的紀錄（對映、色彩、狀態、字型）改走虛擬函式，
// 讓 CPreviewDC 等覆寫生效；其餘紀錄照原樣播放。紀錄參數順序與 API 相反。
static int CALLBACK dc_enum_metafile(HDC device, HANDLETABLE *table, METARECORD *record, int count, LPARAM context) {
    MfcDC *dc = (MfcDC *)context;
    const short *parameter = (const short *)record->rdParm;
    POINT point;
    SIZE size;
    switch (record->rdFunction) {
    case META_SETMAPMODE:
        dc->vtable->set_map_mode(dc, parameter[0]);
        return 1;
    case META_SETWINDOWEXT:
        dc->vtable->set_window_ext(dc, &size, parameter[1], parameter[0]);
        return 1;
    case META_SETWINDOWORG:
        MfcDCSetWindowOrg(dc, &point, parameter[1], parameter[0]);
        return 1;
    case META_SETVIEWPORTEXT:
        dc->vtable->set_viewport_ext(dc, &size, parameter[1], parameter[0]);
        return 1;
    case META_SETVIEWPORTORG:
        dc->vtable->set_viewport_org(dc, &point, parameter[1], parameter[0]);
        return 1;
    case META_SCALEWINDOWEXT:
        dc->vtable->scale_window_ext(dc, &size, parameter[3], parameter[2], parameter[1], parameter[0]);
        return 1;
    case META_SCALEVIEWPORTEXT:
        dc->vtable->scale_viewport_ext(dc, &size, parameter[3], parameter[2], parameter[1], parameter[0]);
        return 1;
    case META_OFFSETVIEWPORTORG:
        dc->vtable->offset_viewport_org(dc, &point, parameter[1], parameter[0]);
        return 1;
    case META_SAVEDC:
        dc->vtable->save_dc(dc);
        return 1;
    case META_RESTOREDC:
        dc->vtable->restore_dc(dc, parameter[0]);
        return 1;
    case META_SETBKCOLOR: {
        COLORREF color;
        memcpy(&color, record->rdParm, sizeof(color));
        dc->vtable->set_bk_color(dc, color);
        return 1;
    }
    case META_SETTEXTCOLOR: {
        COLORREF color;
        memcpy(&color, record->rdParm, sizeof(color));
        dc->vtable->set_text_color(dc, color);
        return 1;
    }
    case META_SELECTOBJECT: {
        // 字型改走 SelectObject(CFont*)；型別未知時以系統字型試選判斷是否為字型。
        const HGDIOBJ object = table->objectHandle[record->rdParm[0]];
        const DWORD type = GetObjectType(object);
        if (type == 0) {
            const HGDIOBJ stock = GetStockObject(SYSTEM_FONT);
            const HGDIOBJ previous_font = SelectObject(dc->handle, stock);
            const HGDIOBJ previous = SelectObject(dc->handle, object);
            if (previous == stock) {
                dc->vtable->select_font(dc, MfcGdiObjectFromHandle(object));
                return 1;
            }
            SelectObject(dc->handle, previous_font);
            SelectObject(dc->handle, previous);
        } else if (type == OBJ_FONT) {
            dc->vtable->select_font(dc, MfcGdiObjectFromHandle(object));
            return 1;
        }
        break;
    }
    }
    PlayMetaFileRecord(device, table, record, (UINT)count);
    return 1;
}

BOOL __attribute__((thiscall)) MfcDCPlayMetaFile(MfcDC *dc, HMETAFILE metafile) {
    if (GetDeviceCaps(dc->handle, TECHNOLOGY) == DT_METAFILE)
        return PlayMetaFile(dc->handle, metafile);
    return EnumMetaFile(dc->handle, metafile, dc_enum_metafile, (LPARAM)dc);
}

// ---- CDC：文字與跳脫（虛擬函式，預設直接作用於輸出 DC） ----

static BOOL __attribute__((thiscall)) dc_text_out(MfcDC *dc, int x, int y, const WCHAR *text, int count) {
    return TextOutW(dc->handle, x, y, text, count);
}
static BOOL __attribute__((thiscall)) dc_ext_text_out(MfcDC *dc, int x, int y, UINT options, const RECT *rect,
                                                      const WCHAR *text, UINT count, INT *widths) {
    return ExtTextOutW(dc->handle, x, y, options, rect, text, count, widths);
}
static SIZE *__attribute__((thiscall)) dc_tabbed_text_out(MfcDC *dc, SIZE *out, int x, int y, const WCHAR *text,
                                                          int count, int tabs, INT *positions, int origin) {
    const LONG extent = TabbedTextOutW(dc->handle, x, y, text, count, tabs, positions, origin);
    out->cx = (short)LOWORD(extent);
    out->cy = (short)HIWORD(extent);
    return out;
}
static int __attribute__((thiscall)) dc_draw_text(MfcDC *dc, const WCHAR *text, int count, RECT *rect, UINT format) {
    return DrawTextW(dc->handle, text, count, rect, format);
}
static int __attribute__((thiscall)) dc_draw_text_ex(MfcDC *dc, WCHAR *text, int count, RECT *rect, UINT format,
                                                     DRAWTEXTPARAMS *parameters) {
    return DrawTextExW(dc->handle, text, count, rect, format, parameters);
}
static BOOL __attribute__((thiscall)) dc_gray_string(MfcDC *dc, MfcGdiObject *brush, GRAYSTRINGPROC output,
                                                     LPARAM data, int count, int x, int y, int width, int height) {
    return GrayStringW(dc->handle, brush ? (HBRUSH)brush->handle : NULL, output, data, count, x, y, width, height);
}
static int __attribute__((thiscall)) dc_escape(MfcDC *dc, int escape, int count, const char *input, void *output) {
    return Escape(dc->handle, escape, count, input, output);
}

// CDC::StartDoc(LPCTSTR)：舊式介面，只填文件名稱。
int __attribute__((thiscall)) MfcDCStartDoc(MfcDC *dc, const WCHAR *name) {
    DOCINFOW info = {sizeof(info), name, NULL, NULL, 0};
    return StartDocW(dc->handle, &info);
}

// ---- CDC：輔助繪製 ----

static HBRUSH halftone_brush;

// 行程卸載本 DLL 時釋放共用的半色調筆刷（MFC 以 atexit 登錄 AfxWingdixTerm）。
static void gdi_detach(void) {
    if (halftone_brush) {
        DeleteObject(halftone_brush);
        halftone_brush = NULL;
    }
}

enum { mfc_lock_halftone_brush = 8 };

MfcGdiObject *WINAPI MfcDCGetHalftoneBrush(void) {
    AfxLockGlobals(mfc_lock_halftone_brush);
    if (!halftone_brush) {
        WORD pattern[8];
        for (int row = 0; row < 8; ++row)
            pattern[row] = (WORD)(0x5555 << (row & 1));
        HBITMAP bitmap = CreateBitmap(8, 8, 1, 1, pattern);
        if (bitmap) {
            halftone_brush = CreatePatternBrush(bitmap);
            DeleteObject(bitmap);
        }
    }
    AfxUnlockGlobals(mfc_lock_halftone_brush);
    return MfcGdiObjectFromHandle(halftone_brush);
}

void __attribute__((thiscall)) MfcDCFillSolidRect(MfcDC *dc, const RECT *rect, COLORREF color) {
    if (!dc->handle || !rect)
        AfxThrowInvalidArgException();
    SetBkColor(dc->handle, color);
    ExtTextOutW(dc->handle, 0, 0, ETO_OPAQUE, rect, NULL, 0, NULL);
}

void __attribute__((thiscall)) MfcDCFillSolidRectXY(MfcDC *dc, int x, int y, int width, int height, COLORREF color) {
    const RECT rect = {x, y, x + width, y + height};
    SetBkColor(dc->handle, color);
    ExtTextOutW(dc->handle, 0, 0, ETO_OPAQUE, &rect, NULL, 0, NULL);
}

void __attribute__((thiscall)) MfcDCDraw3dRectXY(MfcDC *dc, int x, int y, int width, int height,
                                                 COLORREF top_left, COLORREF bottom_right) {
    MfcDCFillSolidRectXY(dc, x, y, width - 1, 1, top_left);
    MfcDCFillSolidRectXY(dc, x, y, 1, height - 1, top_left);
    MfcDCFillSolidRectXY(dc, x + width, y, -1, height, bottom_right);
    MfcDCFillSolidRectXY(dc, x, y + height, width, -1, bottom_right);
}

void __attribute__((thiscall)) MfcDCDraw3dRect(MfcDC *dc, const RECT *rect, COLORREF top_left, COLORREF bottom_right) {
    MfcDCDraw3dRectXY(dc, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, top_left,
                      bottom_right);
}

static HRGN drag_frame_region(const RECT *outer, SIZE thickness) {
    RECT inner = *outer;
    InflateRect(&inner, -thickness.cx, -thickness.cy);
    IntersectRect(&inner, &inner, outer);
    HRGN outside = CreateRectRgnIndirect(outer);
    HRGN inside = CreateRectRgnIndirect(&inner);
    HRGN frame = CreateRectRgn(0, 0, 0, 0);
    CombineRgn(frame, outside, inside, RGN_XOR);
    DeleteObject(outside);
    DeleteObject(inside);
    return frame;
}

static void drag_invert_region(MfcDC *dc, HRGN region, MfcGdiObject *brush) {
    MfcGdiObject wrapper = {gdi_object_vtable, region};
    RECT box;
    MfcDCSelectClipRgn(dc, &wrapper);
    dc->vtable->get_clip_box(dc, &box);
    MfcGdiObject *previous = MfcDCSelectObject(dc, brush);
    PatBlt(dc->handle, box.left, box.top, box.right - box.left, box.bottom - box.top, PATINVERT);
    MfcDCSelectObject(dc, previous);
}

// 拖曳框：以 PATINVERT 畫出新框與舊框的差異；兩者筆刷不同時先擦除舊框。
void __attribute__((thiscall)) MfcDCDrawDragRect(MfcDC *dc, const RECT *rect, SIZE size, const RECT *last,
                                                 SIZE last_size, MfcGdiObject *brush, MfcGdiObject *last_brush) {
    HRGN current = drag_frame_region(rect, size);
    if (!brush)
        brush = MfcDCGetHalftoneBrush();
    if (!brush) {
        DeleteObject(current);
        AfxThrowInvalidArgException();
    }
    if (!last_brush)
        last_brush = brush;
    HRGN previous = NULL, update = NULL;
    if (last) {
        previous = drag_frame_region(last, last_size);
        if (brush->handle == last_brush->handle) {
            update = CreateRectRgn(0, 0, 0, 0);
            CombineRgn(update, previous, current, RGN_XOR);
        }
    }
    if (brush->handle != last_brush->handle && last)
        drag_invert_region(dc, previous, last_brush);
    drag_invert_region(dc, update ? update : current, brush);
    MfcDCSelectClipRgn(dc, NULL);
    DeleteObject(current);
    if (previous)
        DeleteObject(previous);
    if (update)
        DeleteObject(update);
}

// 傳給印表機（屬性 DC）的跳脫碼：裝置查詢、紙張與列印控制；其餘只屬輸出端。
static BOOL escape_reaches_printer(int escape) {
    switch (escape) {
    case NEXTBAND ... QUERYESCSUPPORT:
    case GETPHYSPAGESIZE ... GETSCALINGFACTOR:
    case GETPENWIDTH ... SELECTPAPERSOURCE:
    case GETTECHNOLGY ... BANDINFO:
    case GETVECTORPENSIZE ... SETDIBSCALING:
    case ENUMPAPERMETRICS ... GETSETPAPERMETRICS:
    case GETEXTENDEDTEXTMETRICS ... GETTRACKKERNTABLE:
    case ENABLERELATIVEWIDTHS ... SETCHARSET:
    case SET_BACKGROUND_COLOR:
    case SET_SCREEN_ANGLE ... SET_SPREAD:
        return TRUE;
    default:
        return FALSE;
    }
}

// ---- CPreviewDC：預覽列印 ----

enum { mfc_preview_no_delta = 0x7fff };

static MfcPreviewDC *preview_of(MfcDC *dc) { return (MfcPreviewDC *)dc; }

MfcPreviewDC *__attribute__((thiscall)) MfcPreviewDCConstruct(MfcPreviewDC *dc) {
    MfcDCConstruct(&dc->dc);
    dc->dc.vtable = &preview_dc_vtable;
    dc->scale_num = dc->scale_den = 1;
    dc->save_dc_index = dc->save_dc_delta = 0;
    dc->top_left.cx = dc->top_left.cy = 8;
    dc->font = dc->printer_font = NULL;
    dc->window_ext.cx = dc->window_ext.cy = dc->viewport_ext.cx = dc->viewport_ext.cy = 0;
    return dc;
}

void __attribute__((thiscall)) MfcPreviewDCDestruct(MfcPreviewDC *dc) {
    dc->dc.vtable = &preview_dc_vtable;
    AfxDeleteObject((HGDIOBJ *)&dc->font);
    MfcDCDestruct(&dc->dc);
}

static void *__attribute__((thiscall)) preview_dc_destroy(MfcPreviewDC *dc, UINT flags) {
    return object_delete(dc, flags, (MfcObjectDestructor)MfcPreviewDCDestruct, sizeof(*dc));
}

static int bit_length(ULONGLONG value) {
    int bits = 0;
    for (; value; value >>= 1)
        ++bits;
    return bits;
}

// _AfxMultMultDivDiv：factor ×（n1 × n2）÷（d1 × d2）四捨五入。乘積超過 31 位元時輪流右移分子、分母與 factor，
// 保留最多精度；分母為 0 時依正負號飽和。
static LONG mult_mult_div_div(int factor, int num1, int num2, int den1, int den2) {
    LONGLONG num = (LONGLONG)num1 * num2, den = (LONGLONG)den1 * den2;
    int bits = bit_length(num < 0 ? 0 - (ULONGLONG)num : (ULONGLONG)num) +
               bit_length(factor < 0 ? 0 - (ULONGLONG)(LONGLONG)factor : (ULONGLONG)factor);
    if (den < 0) {
        num = -num;
        den = -den;
    }
    while (bits > 31) {
        num >>= 1;
        den >>= 1;
        if (--bits <= 31)
            break;
        num >>= 1;
        den >>= 1;
        if (--bits <= 31)
            break;
        factor >>= 1;
        den >>= 1;
        --bits;
    }
    const LONGLONG product = (LONGLONG)factor * num;
    if (!den)
        return product >= 0 ? INT_MAX : INT_MIN;
    return (LONG)((product + den / 2) / den);
}

// 印表機裝置座標 → 螢幕裝置座標：印表機 DP→LP（屬性 DC 範圍），再以鏡像後的螢幕範圍 LP→DP。
void __attribute__((thiscall)) MfcPreviewDCPrinterDPtoScreenDP(const MfcPreviewDC *dc, POINT *point) {
    SIZE viewport = {0, 0}, window = {0, 0};
    GetViewportExtEx(dc->dc.attribute, &viewport);
    GetWindowExtEx(dc->dc.attribute, &window);
    point->x = mult_mult_div_div(point->x, window.cx, dc->viewport_ext.cx, viewport.cx, dc->window_ext.cx);
    point->y = mult_mult_div_div(point->y, window.cy, dc->viewport_ext.cy, viewport.cy, dc->window_ext.cy);
}

void __attribute__((thiscall)) MfcPreviewDCMirrorViewportOrg(MfcPreviewDC *dc) {
    if (!dc->dc.handle || !dc->dc.attribute)
        return;
    POINT origin = {0, 0};
    GetViewportOrgEx(dc->dc.attribute, &origin);
    MfcPreviewDCPrinterDPtoScreenDP(dc, &origin);
    SetViewportOrgEx(dc->dc.handle, origin.x + dc->top_left.cx, origin.y + dc->top_left.cy, NULL);
    origin.x = origin.y = 0;
    GetWindowOrgEx(dc->dc.attribute, &origin);
    SetWindowOrgEx(dc->dc.handle, origin.x, origin.y, NULL);
}

// 放大到 ±0x4000 內最大的 2 的倍數，讓之後的縮放保留精度；兩者皆為 0 時停止（避免無窮迴圈）。
static void preview_widen_extent(LONG *window, LONG *viewport) {
    while ((*window || *viewport) && *window > -0x4000 && *window < 0x4000 && *viewport > -0x4000 &&
           *viewport < 0x4000) {
        *window *= 2;
        *viewport *= 2;
    }
}

void __attribute__((thiscall)) MfcPreviewDCMirrorMappingMode(MfcPreviewDC *dc, BOOL compute) {
    if (compute) {
        GetViewportExtEx(dc->dc.attribute, &dc->viewport_ext);
        GetWindowExtEx(dc->dc.attribute, &dc->window_ext);
        preview_widen_extent(&dc->window_ext.cx, &dc->viewport_ext.cx);
        preview_widen_extent(&dc->window_ext.cy, &dc->viewport_ext.cy);
        int screen_x, screen_y;
        dc_pixels_per_inch(NULL, &screen_x, &screen_y);
        dc->viewport_ext.cx = mult_mult_div_div(dc->viewport_ext.cx, dc->scale_num, screen_x, dc->scale_den,
                                                GetDeviceCaps(dc->dc.attribute, LOGPIXELSX));
        dc->viewport_ext.cy = mult_mult_div_div(dc->viewport_ext.cy, dc->scale_num, screen_y, dc->scale_den,
                                                GetDeviceCaps(dc->dc.attribute, LOGPIXELSY));
    }
    if (dc->dc.handle) {
        SetMapMode(dc->dc.handle, MM_ANISOTROPIC);
        SetWindowExtEx(dc->dc.handle, dc->window_ext.cx, dc->window_ext.cy, NULL);
        SetViewportExtEx(dc->dc.handle, dc->viewport_ext.cx, dc->viewport_ext.cy, NULL);
        MfcPreviewDCMirrorViewportOrg(dc);
    }
}

// 以印表機字型的實際度量在螢幕建立對應字型；螢幕字型比要求還高時改用無字面名稱的同族字型。
void __attribute__((thiscall)) MfcPreviewDCMirrorFont(MfcPreviewDC *dc) {
    MfcDC *base = &dc->dc;
    if (!base->attribute)
        return;
    if (!dc->printer_font) {
        base->vtable->select_stock_object(base, DEVICE_DEFAULT_FONT);
        return;
    }
    if (!base->handle)
        return;
    LOGFONTW logical;
    TEXTMETRICW metrics;
    memset(&logical, 0, sizeof(logical));
    GetObjectW(dc->printer_font, sizeof(logical), &logical);
    GetTextFaceW(base->attribute, LF_FACESIZE, logical.lfFaceName);
    GetTextMetricsW(base->attribute, &metrics);
    logical.lfHeight = metrics.tmHeight < 0 ? metrics.tmHeight : -(metrics.tmHeight - metrics.tmInternalLeading);
    logical.lfWidth = metrics.tmAveCharWidth;
    logical.lfWeight = metrics.tmWeight;
    logical.lfItalic = metrics.tmItalic;
    logical.lfUnderline = metrics.tmUnderlined;
    logical.lfStrikeOut = metrics.tmStruckOut;
    logical.lfCharSet = metrics.tmCharSet;
    logical.lfPitchAndFamily = metrics.tmPitchAndFamily;
    HFONT font = CreateFontIndirectW(&logical);
    SelectObject(base->handle, font);
    GetTextMetricsW(base->handle, &metrics);
    SIZE viewport = {0, 0}, window = {0, 0};
    GetViewportExtEx(base->handle, &viewport);
    GetWindowExtEx(base->handle, &window);
    int desired = -logical.lfHeight;
    int actual = metrics.tmHeight < 0 ? -metrics.tmHeight : metrics.tmHeight - metrics.tmInternalLeading;
    desired = MulDiv(desired, abs(viewport.cy), abs(window.cy));
    actual = MulDiv(actual, abs(viewport.cy), abs(window.cy));
    if (desired < actual) {
        logical.lfFaceName[0] = 0;
        logical.lfPitchAndFamily = (logical.lfPitchAndFamily & 0xf0) == FF_DECORATIVE ? FF_DECORATIVE : FF_DONTCARE;
        HFONT fallback = CreateFontIndirectW(&logical);
        SelectObject(base->handle, fallback);
        DeleteObject(font);
        font = fallback;
    }
    AfxDeleteObject((HGDIOBJ *)&dc->font);
    dc->font = font;
}

// 輸出 DC 的筆、筆刷、繪圖模式與顏色跟隨屬性 DC（顏色取印表機最接近的色彩）。
void __attribute__((thiscall)) MfcPreviewDCMirrorAttributes(MfcPreviewDC *dc) {
    MfcDC *base = &dc->dc;
    if (!base->handle)
        return;
    if (base->attribute) {
        static const int stock[] = {BLACK_PEN, BLACK_BRUSH};
        for (unsigned index = 0; index < sizeof(stock) / sizeof(stock[0]); ++index) {
            const HGDIOBJ current = SelectObject(base->attribute, GetStockObject(stock[index]));
            SelectObject(base->attribute, current);
            SelectObject(base->handle, current);
        }
    }
    MfcDCSetROP2(base, GetROP2(base->attribute));
    MfcDCSetBkMode(base, GetBkMode(base->attribute));
    MfcDCSetTextAlign(base, GetTextAlign(base->attribute));
    MfcDCSetPolyFillMode(base, GetPolyFillMode(base->attribute));
    MfcDCSetStretchBltMode(base, GetStretchBltMode(base->attribute));
    base->vtable->set_text_color(base, GetNearestColor(base->attribute, GetTextColor(base->attribute)));
    base->vtable->set_bk_color(base, GetNearestColor(base->attribute, GetBkColor(base->attribute)));
}

void __attribute__((thiscall)) MfcPreviewDCClipToPage(MfcPreviewDC *dc) {
    POINT page = {GetDeviceCaps(dc->dc.attribute, HORZRES), GetDeviceCaps(dc->dc.attribute, VERTRES)};
    MfcPreviewDCPrinterDPtoScreenDP(dc, &page);
    SetMapMode(dc->dc.handle, MM_TEXT);
    SetWindowOrgEx(dc->dc.handle, 0, 0, NULL);
    SetViewportOrgEx(dc->dc.handle, dc->top_left.cx, dc->top_left.cy, NULL);
    IntersectClipRect(dc->dc.handle, -1, -1, page.x + 2, page.y + 2);
    MfcPreviewDCMirrorMappingMode(dc, FALSE);
}

void __attribute__((thiscall)) MfcPreviewDCSetScaleRatio(MfcPreviewDC *dc, int numerator, int denominator) {
    dc->scale_num = numerator;
    dc->scale_den = denominator;
    if (dc->dc.attribute) {
        MfcPreviewDCMirrorMappingMode(dc, TRUE);
        MfcPreviewDCMirrorFont(dc);
    }
}

void __attribute__((thiscall)) MfcPreviewDCSetTopLeftOffset(MfcPreviewDC *dc, SIZE offset) {
    dc->top_left = offset;
    MfcPreviewDCMirrorViewportOrg(dc);
}

void __attribute__((thiscall)) MfcPreviewDCSetAttribDC(MfcDC *base, HDC handle) {
    MfcPreviewDC *dc = preview_of(base);
    base->attribute = handle;
    MfcPreviewDCMirrorMappingMode(dc, TRUE);
    MfcPreviewDCMirrorFont(dc);
    MfcPreviewDCMirrorAttributes(dc);
}

void __attribute__((thiscall)) MfcPreviewDCSetOutputDC(MfcDC *base, HDC handle) {
    MfcPreviewDC *dc = preview_of(base);
    dc->save_dc_index = SaveDC(handle);
    base->handle = handle;
    if (base->attribute) {
        MfcPreviewDCMirrorMappingMode(dc, FALSE);
        if (dc->font)
            SelectObject(base->handle, dc->font);
        else
            MfcPreviewDCMirrorFont(dc);
        MfcPreviewDCMirrorAttributes(dc);
    }
}

void __attribute__((thiscall)) MfcPreviewDCReleaseOutputDC(MfcDC *base) {
    RestoreDC(base->handle, preview_of(base)->save_dc_index);
    base->handle = NULL;
}

// 兩個 DC 的儲存層級差記在 save_dc_delta；輸出 DC 先換回系統字型，避免還原時選回已刪除的鏡像字型。
int __attribute__((thiscall)) MfcPreviewDCSaveDC(MfcDC *base) {
    MfcPreviewDC *dc = preview_of(base);
    const int saved = SaveDC(base->attribute);
    if (base->handle) {
        SelectObject(base->handle, GetStockObject(SYSTEM_FONT));
        dc->save_dc_delta = SaveDC(base->handle) - saved;
        SelectObject(base->handle, dc->font);
    } else {
        dc->save_dc_delta = mfc_preview_no_delta;
    }
    return saved;
}

BOOL __attribute__((thiscall)) MfcPreviewDCRestoreDC(MfcDC *base, int saved) {
    MfcPreviewDC *dc = preview_of(base);
    BOOL result = RestoreDC(base->attribute, saved);
    if (result && dc->save_dc_delta != mfc_preview_no_delta) {
        if (saved != -1)
            saved += dc->save_dc_delta;
        result = RestoreDC(base->handle, saved);
        MfcPreviewDCMirrorFont(dc);
    }
    return result;
}

static BOOL stock_font(int index) {
    return (index >= OEM_FIXED_FONT && index <= DEVICE_DEFAULT_FONT) || index == SYSTEM_FIXED_FONT ||
           index == DEFAULT_GUI_FONT;
}

static MfcGdiObject *preview_select_printer_font(MfcPreviewDC *dc, HGDIOBJ font) {
    MfcGdiObject *previous = MfcGdiObjectFromHandle(SelectObject(dc->dc.attribute, font));
    if (dc->printer_font != font) {
        dc->printer_font = font;
        MfcPreviewDCMirrorFont(dc);
    }
    return previous;
}

MfcGdiObject *__attribute__((thiscall)) MfcPreviewDCSelectStockObject(MfcDC *base, int index) {
    const HGDIOBJ stock = GetStockObject(index);
    if (stock_font(index))
        return preview_select_printer_font(preview_of(base), stock);
    if (base->handle)
        SelectObject(base->handle, stock);
    return MfcGdiObjectFromHandle(SelectObject(base->attribute, stock));
}

MfcGdiObject *__attribute__((thiscall)) MfcPreviewDCSelectFont(MfcDC *base, MfcGdiObject *font) {
    return font ? preview_select_printer_font(preview_of(base), font->handle) : NULL;
}

COLORREF __attribute__((thiscall)) MfcPreviewDCSetBkColor(MfcDC *base, COLORREF color) {
    if (base->handle)
        SetBkColor(base->handle, GetNearestColor(base->attribute, color));
    return SetBkColor(base->attribute, color);
}

COLORREF __attribute__((thiscall)) MfcPreviewDCSetTextColor(MfcDC *base, COLORREF color) {
    if (base->handle)
        SetTextColor(base->handle, GetNearestColor(base->attribute, color));
    return SetTextColor(base->attribute, color);
}

int __attribute__((thiscall)) MfcPreviewDCSetMapMode(MfcDC *base, int mode) {
    const int previous = SetMapMode(base->attribute, mode);
    MfcPreviewDCMirrorMappingMode(preview_of(base), TRUE);
    return previous;
}

// 原點變更只需重算輸出 DC 的原點；範圍變更需重算整個對映。
#define PREVIEW_POINT_METHOD(name, api)                                                     \
    POINT *__attribute__((thiscall)) name(MfcDC *base, POINT *out, int x, int y) {          \
        out->x = out->y = 0;                                                                \
        api(base->attribute, x, y, out);                                                    \
        MfcPreviewDCMirrorViewportOrg(preview_of(base));                                    \
        return out;                                                                         \
    }
#define PREVIEW_SIZE_METHOD(name, api)                                                      \
    SIZE *__attribute__((thiscall)) name(MfcDC *base, SIZE *out, int x, int y) {            \
        out->cx = out->cy = 0;                                                              \
        api(base->attribute, x, y, out);                                                    \
        MfcPreviewDCMirrorMappingMode(preview_of(base), TRUE);                              \
        return out;                                                                         \
    }
#define PREVIEW_SCALE_METHOD(name, api)                                                     \
    SIZE *__attribute__((thiscall)) name(MfcDC *base, SIZE *out, int x_num, int x_den,      \
                                         int y_num, int y_den) {                            \
        out->cx = out->cy = 0;                                                              \
        api(base->attribute, x_num, x_den, y_num, y_den, out);                              \
        MfcPreviewDCMirrorMappingMode(preview_of(base), TRUE);                              \
        return out;                                                                         \
    }

PREVIEW_POINT_METHOD(MfcPreviewDCSetViewportOrg, SetViewportOrgEx)
PREVIEW_POINT_METHOD(MfcPreviewDCOffsetViewportOrg, OffsetViewportOrgEx)
PREVIEW_SIZE_METHOD(MfcPreviewDCSetViewportExt, SetViewportExtEx)
PREVIEW_SIZE_METHOD(MfcPreviewDCSetWindowExt, SetWindowExtEx)
PREVIEW_SCALE_METHOD(MfcPreviewDCScaleViewportExt, ScaleViewportExtEx)
PREVIEW_SCALE_METHOD(MfcPreviewDCScaleWindowExt, ScaleWindowExtEx)

#undef PREVIEW_POINT_METHOD
#undef PREVIEW_SIZE_METHOD
#undef PREVIEW_SCALE_METHOD

// 依印表機字寬配置每個字元的間距，與螢幕字寬的差平均分給前後字元；斷字字元（空白）與定位字元
// 不輸出，寬度併入前一字元。對齊方式需要的位移由 *x 或 *right_fixup 帶回。
SIZE *__attribute__((thiscall)) MfcPreviewDCComputeDeltas(MfcPreviewDC *dc, SIZE *out, int *x, const WCHAR *text,
                                                          UINT *count, BOOL tabbed, UINT tab_count, INT *tabs,
                                                          int tab_origin, WCHAR *output, INT *deltas,
                                                          int *right_fixup) {
    const HDC printer = dc->dc.attribute, screen = dc->dc.handle;
    TEXTMETRICW printer_metrics, screen_metrics;
    memset(&printer_metrics, 0, sizeof(printer_metrics));
    memset(&screen_metrics, 0, sizeof(screen_metrics));
    GetTextMetricsW(printer, &printer_metrics);
    GetTextMetricsW(screen, &screen_metrics);
    out->cx = out->cy = 0;
    GetTextExtentPoint32W(printer, L"A", 1, out);
    const UINT align = GetTextAlign(printer);
    const BOOL update_position = (align & TA_UPDATECP) != 0;
    POINT current = {0, 0};
    if (update_position) {
        GetCurrentPositionEx(screen, &current);
        *x = current.x;
    }
    if (!tabs)
        tab_count = 0;
    int tab_width = 0;
    if (tabbed)
        tab_width = tab_count == 1 ? tabs[0] : LOWORD(GetTabbedTextExtentW(printer, L"\t", 1, 0, NULL));

    int position = *x, run_position = *x, start_offset = 0;
    const WCHAR *run = text;
    INT *delta = deltas;
    for (UINT index = 0; index < *count; ++index, ++text) {
        const WCHAR character = *text;
        const BOOL space = character == printer_metrics.tmBreakChar;
        if (space || (tabbed && character == L'\t')) {
            SIZE extent = {0, 0};
            GetTextExtentPoint32W(printer, run, (int)(text - run) + space, &extent);
            run_position += extent.cx - printer_metrics.tmOverhang;
            if (!space) {
                if (!tab_width)
                    AfxThrowInvalidArgException();
                run_position -= tab_origin;
                UINT stop = 0;
                while (stop < tab_count && tabs[stop] <= run_position)
                    ++stop;
                if (stop < tab_count)
                    run_position = tab_origin + tabs[stop];
                else
                    run_position = run_position - run_position % tab_width + tab_width + tab_origin;
            }
            if (delta == deltas)
                start_offset += run_position - position;
            else
                delta[-1] += run_position - position;
            position = run_position;
            run = text + 1;
            continue;
        }
        int screen_width = 0;
        GetCharWidthW(screen, character, character, &screen_width);
        if (!GetCharWidthW(printer, character, character, delta))
            *delta = printer_metrics.tmAveCharWidth;
        *delta -= printer_metrics.tmOverhang;
        screen_width -= screen_metrics.tmOverhang;
        position += *delta;
        if (delta != deltas) {
            const int shift = (*delta - screen_width) / 2;
            *delta -= shift;
            delta[-1] += shift;
        }
        *output++ = character;
        ++delta;
    }

    out->cx = position - *x;
    *right_fixup = 0;
    switch (align & (TA_CENTER | TA_RIGHT)) {
    case TA_LEFT:
        *x += start_offset;
        break;
    case TA_CENTER:
        *x += start_offset / 2;
        break;
    case TA_RIGHT:
        *right_fixup = start_offset;
        break;
    }
    if (update_position)
        MoveToEx(screen, *x, current.y, NULL);
    *count = (UINT)(delta - deltas);
    return out;
}

static BOOL preview_allocate_text(UINT count, INT **deltas, WCHAR **output) {
    *deltas = count <= INT_MAX / sizeof(INT) ? malloc(count * sizeof(INT)) : NULL;
    *output = count <= INT_MAX / sizeof(WCHAR) ? malloc(count * sizeof(WCHAR)) : NULL;
    return *deltas && *output;
}

// 靠右對齊時目前位置多算了被併入的寬度，畫完後往回移。
static void preview_fix_position(MfcPreviewDC *dc, int fixup) {
    POINT current = {0, 0}, previous;
    GetCurrentPositionEx(dc->dc.handle, &current);
    MfcDCMoveTo(&dc->dc, &previous, current.x - fixup, current.y);
}

BOOL __attribute__((thiscall)) MfcPreviewDCExtTextOut(MfcDC *base, int x, int y, UINT options, const RECT *rect,
                                                      const WCHAR *text, UINT count, INT *widths) {
    if (widths)
        return ExtTextOutW(base->handle, x, y, options, rect, text, count, widths);
    if (!count)
        return TRUE;
    MfcPreviewDC *dc = preview_of(base);
    INT *deltas;
    WCHAR *output;
    BOOL result = FALSE;
    if (preview_allocate_text(count, &deltas, &output)) {
        SIZE extent;
        int fixup = 0;
        MfcPreviewDCComputeDeltas(dc, &extent, &x, text, &count, FALSE, 0, NULL, 0, output, deltas, &fixup);
        result = ExtTextOutW(base->handle, x, y, options, rect, output, count, deltas);
        if (fixup && result && (GetTextAlign(base->attribute) & TA_UPDATECP))
            preview_fix_position(dc, fixup);
    }
    free(output);
    free(deltas);
    return result;
}

BOOL __attribute__((thiscall)) MfcPreviewDCTextOut(MfcDC *base, int x, int y, const WCHAR *text, int count) {
    return base->vtable->ext_text_out(base, x, y, 0, NULL, text, (UINT)count, NULL);
}

SIZE *__attribute__((thiscall)) MfcPreviewDCTabbedTextOut(MfcDC *base, SIZE *out, int x, int y, const WCHAR *text,
                                                          int count, int tab_count, INT *tabs, int tab_origin) {
    out->cx = out->cy = 0;
    if (count <= 0)
        return out;
    MfcPreviewDC *dc = preview_of(base);
    INT *deltas;
    WCHAR *output;
    if (preview_allocate_text((UINT)count, &deltas, &output)) {
        UINT used = (UINT)count;
        int fixup = 0;
        SIZE extent;
        MfcPreviewDCComputeDeltas(dc, &extent, &x, text, &used, TRUE, (UINT)tab_count, tabs, tab_origin, output,
                                  deltas, &fixup);
        if (base->vtable->ext_text_out(base, x, y, 0, NULL, output, used, deltas) &&
            (GetTextAlign(base->attribute) & TA_UPDATECP))
            preview_fix_position(dc, fixup);
        *out = extent;
    }
    free(output);
    free(deltas);
    return out;
}

// 文字畫在螢幕上，再把螢幕的目前位置同步回印表機。
static void preview_sync_printer_position(MfcDC *base) {
    POINT current = {0, 0};
    GetCurrentPositionEx(base->handle, &current);
    MoveToEx(base->attribute, current.x, current.y, NULL);
}

int __attribute__((thiscall)) MfcPreviewDCDrawText(MfcDC *base, const WCHAR *text, int count, RECT *rect,
                                                   UINT format) {
    const int result = DrawTextW(base->handle, text, count, rect, format);
    preview_sync_printer_position(base);
    return result;
}

int __attribute__((thiscall)) MfcPreviewDCDrawTextEx(MfcDC *base, WCHAR *text, int count, RECT *rect, UINT format,
                                                     DRAWTEXTPARAMS *parameters) {
    const int result = DrawTextExW(base->handle, text, count, rect, format, parameters);
    preview_sync_printer_position(base);
    return result;
}

// 預覽不做灰化：直接以字串資料輸出文字。
BOOL __attribute__((thiscall)) MfcPreviewDCGrayString(MfcDC *base, MfcGdiObject *brush, GRAYSTRINGPROC output,
                                                      LPARAM data, int count, int x, int y, int width, int height) {
    (void)brush, (void)output, (void)width, (void)height;
    return base->vtable->text_out(base, x, y, (const WCHAR *)data, count);
}

int __attribute__((thiscall)) MfcPreviewDCEscape(MfcDC *base, int escape, int count, const char *input,
                                                 void *output) {
    return escape_reaches_printer(escape) ? Escape(base->attribute, escape, count, input, output) : 0;
}

// ---- CMetaFileDC：輸出 DC 是中繼檔，屬性 DC（可選）提供度量與目前位置 ----

MfcDC *__attribute__((thiscall)) MfcMetaFileDCConstruct(MfcDC *dc) {
    MfcDCConstruct(dc);
    dc->vtable = &metafile_dc_vtable;
    return dc;
}

// 未關閉的中繼檔隨物件刪除；加強式中繼檔 DC 以對應的 API 收尾。
void __attribute__((thiscall)) MfcMetaFileDCDestruct(MfcDC *dc) {
    dc->vtable = &metafile_dc_vtable;
    if (dc->handle) {
        const HDC handle = MfcDCDetach(dc);
        if (GetObjectType(handle) == OBJ_ENHMETADC)
            DeleteEnhMetaFile(CloseEnhMetaFile(handle));
        else
            DeleteMetaFile(CloseMetaFile(handle));
    }
    MfcDCDestruct(dc);
}

static void *__attribute__((thiscall)) metafile_dc_destroy(MfcDC *dc, UINT flags) {
    return object_delete(dc, flags, (MfcObjectDestructor)MfcMetaFileDCDestruct, sizeof(*dc));
}

// 屬性 DC 不可以是中繼檔本身。
void __attribute__((thiscall)) MfcMetaFileDCSetAttribDC(MfcDC *dc, HDC handle) {
    if (handle != dc->handle)
        dc->attribute = handle;
    if (dc->handle == dc->attribute)
        dc->vtable->release_attribute_dc(dc);
}

// 中繼檔不會更新目前位置：TA_UPDATECP 時自行在屬性 DC 推進（置中不動，靠右反向）。
void __attribute__((thiscall)) MfcMetaFileDCAdjustCP(MfcDC *dc, int width) {
    if (!dc->attribute)
        return;
    const UINT align = GetTextAlign(dc->attribute) & (TA_CENTER | TA_RIGHT);
    if (align == TA_CENTER)
        return;
    if (align == TA_RIGHT)
        width = -width;
    POINT current = {0, 0};
    GetCurrentPositionEx(dc->attribute, &current);
    MoveToEx(dc->attribute, current.x + width, current.y, NULL);
}

static BOOL metafile_updates_position(const MfcDC *dc) {
    return dc->attribute && (GetTextAlign(dc->attribute) & TA_UPDATECP);
}

static int metafile_text_width(const MfcDC *dc, const WCHAR *text, int count) {
    SIZE extent = {0, 0};
    TEXTMETRICW metrics;
    memset(&metrics, 0, sizeof(metrics));
    GetTextExtentPoint32W(dc->attribute, text, count, &extent);
    GetTextMetricsW(dc->attribute, &metrics);
    return extent.cx - metrics.tmOverhang;
}

int __attribute__((thiscall)) MfcMetaFileDCGetClipBox(const MfcDC *dc, RECT *rect) {
    if (!rect)
        AfxThrowInvalidArgException();
    return GetClipBox(dc->attribute, rect);
}

BOOL __attribute__((thiscall)) MfcMetaFileDCPtVisible(const MfcDC *dc, int x, int y) {
    return PtVisible(dc->attribute, x, y);
}

// 中繼檔沒有裁剪區域：所有矩形都可見。
static BOOL __attribute__((thiscall)) metafile_rect_visible(const MfcDC *dc, const RECT *rect) {
    (void)dc, (void)rect;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcMetaFileDCTextOut(MfcDC *dc, int x, int y, const WCHAR *text, int count) {
    if (!text)
        AfxThrowInvalidArgException();
    const BOOL result = TextOutW(dc->handle, x, y, text, count);
    if (result && metafile_updates_position(dc))
        MfcMetaFileDCAdjustCP(dc, metafile_text_width(dc, text, count));
    return result;
}

BOOL __attribute__((thiscall)) MfcMetaFileDCExtTextOut(MfcDC *dc, int x, int y, UINT options, const RECT *rect,
                                                       const WCHAR *text, UINT count, INT *widths) {
    if (!text)
        AfxThrowInvalidArgException();
    const BOOL result = ExtTextOutW(dc->handle, x, y, options, rect, text, count, widths);
    if (result && metafile_updates_position(dc)) {
        int width = 0;
        if (widths) {
            for (UINT index = 0; index < count; ++index)
                width += widths[index];
        } else {
            width = metafile_text_width(dc, text, (int)count);
        }
        MfcMetaFileDCAdjustCP(dc, width);
    }
    return result;
}

// 中繼檔沒有 TabbedTextOut 紀錄：逐段以 TextOut 輸出，定位點依屬性 DC 的字寬計算。
SIZE *__attribute__((thiscall)) MfcMetaFileDCTabbedTextOut(MfcDC *dc, SIZE *out, int x, int y, const WCHAR *text,
                                                           int count, int tab_count, INT *tabs, int tab_origin) {
    out->cx = out->cy = 0;
    if (!dc->handle || !dc->attribute || !text)
        AfxThrowInvalidArgException();
    if (count == -1) {
        const size_t length = wcslen(text);
        if (length >= INT_MAX)
            AfxThrowInvalidArgException();
        count = (int)length;
    }
    if (!tabs)
        tab_count = 0;
    const int start = x;
    const int default_tab = LOWORD(GetTabbedTextExtentW(dc->attribute, L"\t", 1, 0, NULL));
    int tab_width = 0;
    if (!tabs)
        tab_width = default_tab;
    else if (tab_count == 1)
        tab_width = tabs[0] ? tabs[0] : 1;

    UINT remaining = (UINT)count;
    const WCHAR *run = text;
    while (remaining) {
        const WCHAR *end = run;
        while (remaining && *end != L'\t' && *end) {
            ++end;
            --remaining;
        }
        TextOutW(dc->handle, x, y, run, (int)(end - run));
        SIZE extent = {0, 0};
        GetTextExtentPoint32W(dc->attribute, run, (int)(end - run), &extent);
        x += extent.cx;
        if (!remaining || !*end)
            break;
        run = end + 1;
        --remaining;
        if (!tab_width) {
            int stop = 0;
            while (stop < tab_count && x >= tabs[stop] + tab_origin)
                ++stop;
            if (stop < tab_count) {
                x = tabs[stop] + tab_origin;
                continue;
            }
            if (stop != tab_count)
                continue;
            tab_width = default_tab;
            if (!tab_width)
                continue;
        }
        x -= tab_origin;
        x = x - x % tab_width + tab_width + tab_origin;
    }
    if (metafile_updates_position(dc)) {
        TEXTMETRICW metrics;
        memset(&metrics, 0, sizeof(metrics));
        GetTextMetricsW(dc->attribute, &metrics);
        MfcMetaFileDCAdjustCP(dc, x - metrics.tmOverhang - start);
    }
    out->cx = x - start;
    return out;
}

// DrawText 的寬度以屬性 DC 單行量測（DT_CALCRECT 本身不推進位置）。
int __attribute__((thiscall)) MfcMetaFileDCDrawText(MfcDC *dc, const WCHAR *text, int count, RECT *rect,
                                                    UINT format) {
    if (!text || !rect)
        AfxThrowInvalidArgException();
    int result = DrawTextW(dc->handle, text, count, rect, format);
    if (metafile_updates_position(dc) && !(format & DT_CALCRECT)) {
        RECT bounds = *rect;
        result = DrawTextW(dc->attribute, text, count, &bounds, format | DT_CALCRECT | DT_SINGLELINE);
        MfcMetaFileDCAdjustCP(dc, bounds.right - bounds.left);
    }
    return result;
}

int __attribute__((thiscall)) MfcMetaFileDCDrawTextEx(MfcDC *dc, WCHAR *text, int count, RECT *rect, UINT format,
                                                      DRAWTEXTPARAMS *parameters) {
    if (!text || !rect)
        AfxThrowInvalidArgException();
    int result = DrawTextExW(dc->handle, text, count, rect, format, parameters);
    if (metafile_updates_position(dc) && !(format & DT_CALCRECT)) {
        RECT bounds = *rect;
        result = DrawTextExW(dc->attribute, text, count, &bounds, format | DT_CALCRECT | DT_SINGLELINE, parameters);
        MfcMetaFileDCAdjustCP(dc, bounds.right - bounds.left);
    }
    return result;
}

int __attribute__((thiscall)) MfcMetaFileDCEscape(MfcDC *dc, int escape, int count, const char *input,
                                                  void *output) {
    int result = Escape(dc->handle, escape, count, input, output);
    if (dc->attribute && escape_reaches_printer(escape))
        result = Escape(dc->attribute, escape, count, input, output);
    return result;
}

// 視區只作用在屬性 DC（沒有時才寫入中繼檔）。
#define METAFILE_POINT_METHOD(name, api)                                                    \
    POINT *__attribute__((thiscall)) name(MfcDC *dc, POINT *out, int x, int y) {            \
        out->x = out->y = 0;                                                                \
        api(dc->attribute ? dc->attribute : dc->handle, x, y, out);                         \
        return out;                                                                         \
    }
#define METAFILE_SIZE_METHOD(name, api)                                                     \
    SIZE *__attribute__((thiscall)) name(MfcDC *dc, SIZE *out, int x, int y) {              \
        out->cx = out->cy = 0;                                                              \
        api(dc->attribute ? dc->attribute : dc->handle, x, y, out);                         \
        return out;                                                                         \
    }

METAFILE_POINT_METHOD(MfcMetaFileDCSetViewportOrg, SetViewportOrgEx)
METAFILE_POINT_METHOD(MfcMetaFileDCOffsetViewportOrg, OffsetViewportOrgEx)
METAFILE_SIZE_METHOD(MfcMetaFileDCSetViewportExt, SetViewportExtEx)

SIZE *__attribute__((thiscall)) MfcMetaFileDCScaleViewportExt(MfcDC *dc, SIZE *out, int x_num, int x_den, int y_num,
                                                              int y_den) {
    out->cx = out->cy = 0;
    ScaleViewportExtEx(dc->attribute ? dc->attribute : dc->handle, x_num, x_den, y_num, y_den, out);
    return out;
}

#undef METAFILE_POINT_METHOD
#undef METAFILE_SIZE_METHOD

// ---- vtable ----

#define MFC_DC_VTABLE(name, class_function, destroyer)                                              \
    static const MfcDCVtable name = {                                                                \
        .runtime_class = (const void *)(class_function), .destroy = (const void *)(destroyer),         \
        .serialize = (const void *)MfcDefault_ret_4, .assert_valid = (const void *)MfcDefault_ret_0, \
        .dump = (const void *)MfcDefault_ret_4,                                                      \
        .set_attribute_dc = MfcDCSetAttribDC, .set_output_dc = MfcDCSetOutputDC,                     \
        .release_attribute_dc = MfcDCReleaseAttribDC, .release_output_dc = MfcDCReleaseOutputDC,     \
        .save_dc = MfcDCSaveDC, .restore_dc = MfcDCRestoreDC,                                        \
        .select_stock_object = MfcDCSelectStockObject,                                               \
        .select_font = (MfcGdiObject *(__attribute__((thiscall)) *)(MfcDC *, MfcGdiObject *))MfcDCSelectObject, \
        .set_bk_color = MfcDCSetBkColor, .set_text_color = MfcDCSetTextColor,                        \
        .set_map_mode = MfcDCSetMapMode, .set_viewport_org = MfcDCSetViewportOrg,                    \
        .offset_viewport_org = MfcDCOffsetViewportOrg, .set_viewport_ext = MfcDCSetViewportExt,      \
        .scale_viewport_ext = MfcDCScaleViewportExt, .set_window_ext = MfcDCSetWindowExt,            \
        .scale_window_ext = MfcDCScaleWindowExt, .get_clip_box = MfcDCGetClipBox,                    \
        .pt_visible = dc_pt_visible, .rect_visible = dc_rect_visible, .text_out = dc_text_out,       \
        .ext_text_out = dc_ext_text_out, .tabbed_text_out = dc_tabbed_text_out,                      \
        .draw_text = dc_draw_text, .draw_text_ex = dc_draw_text_ex, .gray_string = dc_gray_string,   \
        .escape = dc_escape,                                                                         \
    }

MFC_DC_VTABLE(dc_vtable, MfcClassCDC, dc_destroy);
MFC_DC_VTABLE(client_dc_vtable, MfcClassCClientDC, windowed_dc_destroy);
MFC_DC_VTABLE(window_dc_vtable, MfcClassCWindowDC, windowed_dc_destroy);
MFC_DC_VTABLE(paint_dc_vtable, MfcClassCPaintDC, paint_dc_destroy);

static const MfcDCVtable preview_dc_vtable = {
    .runtime_class = (const void *)MfcClassCPreviewDC, .destroy = (const void *)preview_dc_destroy,
    .serialize = (const void *)MfcDefault_ret_4, .assert_valid = (const void *)MfcDefault_ret_0,
    .dump = (const void *)MfcDefault_ret_4,
    .set_attribute_dc = MfcPreviewDCSetAttribDC, .set_output_dc = MfcPreviewDCSetOutputDC,
    .release_attribute_dc = MfcDCReleaseAttribDC, .release_output_dc = MfcPreviewDCReleaseOutputDC,
    .save_dc = MfcPreviewDCSaveDC, .restore_dc = MfcPreviewDCRestoreDC,
    .select_stock_object = MfcPreviewDCSelectStockObject, .select_font = MfcPreviewDCSelectFont,
    .set_bk_color = MfcPreviewDCSetBkColor, .set_text_color = MfcPreviewDCSetTextColor,
    .set_map_mode = MfcPreviewDCSetMapMode, .set_viewport_org = MfcPreviewDCSetViewportOrg,
    .offset_viewport_org = MfcPreviewDCOffsetViewportOrg, .set_viewport_ext = MfcPreviewDCSetViewportExt,
    .scale_viewport_ext = MfcPreviewDCScaleViewportExt, .set_window_ext = MfcPreviewDCSetWindowExt,
    .scale_window_ext = MfcPreviewDCScaleWindowExt, .get_clip_box = MfcDCGetClipBox,
    .pt_visible = dc_pt_visible, .rect_visible = dc_rect_visible, .text_out = MfcPreviewDCTextOut,
    .ext_text_out = MfcPreviewDCExtTextOut, .tabbed_text_out = MfcPreviewDCTabbedTextOut,
    .draw_text = MfcPreviewDCDrawText, .draw_text_ex = MfcPreviewDCDrawTextEx,
    .gray_string = MfcPreviewDCGrayString, .escape = MfcPreviewDCEscape,
};

// CMetaFileDC 的 SetOutputDC／ReleaseOutputDC 是空操作：中繼檔只能經 Create／Attach 取得。
static const MfcDCVtable metafile_dc_vtable = {
    .runtime_class = (const void *)MfcClassCMetaFileDC, .destroy = (const void *)metafile_dc_destroy,
    .serialize = (const void *)MfcDefault_ret_4, .assert_valid = (const void *)MfcDefault_ret_0,
    .dump = (const void *)MfcDefault_ret_4,
    .set_attribute_dc = MfcMetaFileDCSetAttribDC,
    .set_output_dc = (void (__attribute__((thiscall)) *)(MfcDC *, HDC))MfcDefault_ret_4,
    .release_attribute_dc = MfcDCReleaseAttribDC,
    .release_output_dc = (void (__attribute__((thiscall)) *)(MfcDC *))MfcDefault_ret_0,
    .save_dc = MfcDCSaveDC, .restore_dc = MfcDCRestoreDC, .select_stock_object = MfcDCSelectStockObject,
    .select_font = (MfcGdiObject *(__attribute__((thiscall)) *)(MfcDC *, MfcGdiObject *))MfcDCSelectObject,
    .set_bk_color = MfcDCSetBkColor, .set_text_color = MfcDCSetTextColor, .set_map_mode = MfcDCSetMapMode,
    .set_viewport_org = MfcMetaFileDCSetViewportOrg, .offset_viewport_org = MfcMetaFileDCOffsetViewportOrg,
    .set_viewport_ext = MfcMetaFileDCSetViewportExt, .scale_viewport_ext = MfcMetaFileDCScaleViewportExt,
    .set_window_ext = MfcDCSetWindowExt, .scale_window_ext = MfcDCScaleWindowExt,
    .get_clip_box = MfcMetaFileDCGetClipBox, .pt_visible = MfcMetaFileDCPtVisible,
    .rect_visible = metafile_rect_visible, .text_out = MfcMetaFileDCTextOut, .ext_text_out = MfcMetaFileDCExtTextOut,
    .tabbed_text_out = MfcMetaFileDCTabbedTextOut, .draw_text = MfcMetaFileDCDrawText,
    .draw_text_ex = MfcMetaFileDCDrawTextEx, .gray_string = dc_gray_string, .escape = MfcMetaFileDCEscape,
};

#undef MFC_DC_VTABLE
#undef DC_APPLY
#undef DC_POINT_METHOD
#undef DC_SIZE_METHOD
#undef DC_SCALE_METHOD
