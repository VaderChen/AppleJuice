#pragma once
#include "mfc140u_state_abi.h"

// x86 MFC 14 的 CGdiObject 與 CDC 家族版面；客體 inline 成員函式直接讀寫這些欄位。
typedef struct MfcGdiObject {
    const void *vtable;
    HGDIOBJ handle;
} MfcGdiObject;

// CImageList（sizeof 8）：只包裝通用控制項的 HIMAGELIST，客體 inline 的 GetSafeHandle 直接讀第二欄。
typedef struct MfcImageList {
    const void *vtable;
    struct _IMAGELIST *handle;
} MfcImageList;

typedef struct MfcDC MfcDC;
typedef struct MfcDCVtable {
    const void *runtime_class, *destroy, *serialize, *assert_valid, *dump;
    void (__attribute__((thiscall)) *set_attribute_dc)(MfcDC *, HDC);
    void (__attribute__((thiscall)) *set_output_dc)(MfcDC *, HDC);
    void (__attribute__((thiscall)) *release_attribute_dc)(MfcDC *);
    void (__attribute__((thiscall)) *release_output_dc)(MfcDC *);
    int (__attribute__((thiscall)) *save_dc)(MfcDC *);
    BOOL (__attribute__((thiscall)) *restore_dc)(MfcDC *, int);
    MfcGdiObject *(__attribute__((thiscall)) *select_stock_object)(MfcDC *, int);
    MfcGdiObject *(__attribute__((thiscall)) *select_font)(MfcDC *, MfcGdiObject *);
    COLORREF (__attribute__((thiscall)) *set_bk_color)(MfcDC *, COLORREF);
    COLORREF (__attribute__((thiscall)) *set_text_color)(MfcDC *, COLORREF);
    int (__attribute__((thiscall)) *set_map_mode)(MfcDC *, int);
    POINT *(__attribute__((thiscall)) *set_viewport_org)(MfcDC *, POINT *, int, int);
    POINT *(__attribute__((thiscall)) *offset_viewport_org)(MfcDC *, POINT *, int, int);
    SIZE *(__attribute__((thiscall)) *set_viewport_ext)(MfcDC *, SIZE *, int, int);
    SIZE *(__attribute__((thiscall)) *scale_viewport_ext)(MfcDC *, SIZE *, int, int, int, int);
    SIZE *(__attribute__((thiscall)) *set_window_ext)(MfcDC *, SIZE *, int, int);
    SIZE *(__attribute__((thiscall)) *scale_window_ext)(MfcDC *, SIZE *, int, int, int, int);
    int (__attribute__((thiscall)) *get_clip_box)(const MfcDC *, RECT *);
    BOOL (__attribute__((thiscall)) *pt_visible)(const MfcDC *, int, int);
    BOOL (__attribute__((thiscall)) *rect_visible)(const MfcDC *, const RECT *);
    BOOL (__attribute__((thiscall)) *text_out)(MfcDC *, int, int, const WCHAR *, int);
    BOOL (__attribute__((thiscall)) *ext_text_out)(MfcDC *, int, int, UINT, const RECT *, const WCHAR *, UINT, INT *);
    SIZE *(__attribute__((thiscall)) *tabbed_text_out)(MfcDC *, SIZE *, int, int, const WCHAR *, int, int, INT *, int);
    int (__attribute__((thiscall)) *draw_text)(MfcDC *, const WCHAR *, int, RECT *, UINT);
    int (__attribute__((thiscall)) *draw_text_ex)(MfcDC *, WCHAR *, int, RECT *, UINT, DRAWTEXTPARAMS *);
    BOOL (__attribute__((thiscall)) *gray_string)(MfcDC *, MfcGdiObject *, GRAYSTRINGPROC, LPARAM, int, int, int, int, int);
    int (__attribute__((thiscall)) *escape)(MfcDC *, int, int, const char *, void *);
} MfcDCVtable;

struct MfcDC {
    const MfcDCVtable *vtable;
    HDC handle, attribute;
    BOOL printing;
};

// CClientDC 與 CWindowDC。
typedef struct MfcWindowedDC {
    MfcDC dc;
    HWND window;
} MfcWindowedDC;

typedef struct MfcPaintDC {
    MfcDC dc;
    HWND window;
    PAINTSTRUCT paint;
} MfcPaintDC;

// CPreviewDC：屬性 DC 是印表機、輸出 DC 是螢幕；輸出端以縮放比例重現印表機版面。
typedef struct MfcPreviewDC {
    MfcDC dc;
    int scale_num, scale_den;
    int save_dc_index, save_dc_delta;
    SIZE top_left;
    HFONT font, printer_font;
    SIZE window_ext, viewport_ext;
} MfcPreviewDC;

_Static_assert(sizeof(MfcGdiObject) == 8, "x86 CGdiObject");
_Static_assert(sizeof(MfcPreviewDC) == 64 && offsetof(MfcPreviewDC, top_left) == 32 &&
               offsetof(MfcPreviewDC, font) == 40 && offsetof(MfcPreviewDC, viewport_ext) == 56,
               "x86 CPreviewDC");
_Static_assert(sizeof(MfcDC) == 16 && offsetof(MfcDC, attribute) == 8, "x86 CDC");
_Static_assert(sizeof(MfcWindowedDC) == 20, "x86 CClientDC／CWindowDC");
_Static_assert(sizeof(MfcPaintDC) == 84 && offsetof(MfcPaintDC, paint) == 20, "x86 CPaintDC");
_Static_assert(offsetof(MfcDCVtable, set_attribute_dc) == 20 && offsetof(MfcDCVtable, select_font) == 48 &&
               offsetof(MfcDCVtable, get_clip_box) == 88 && offsetof(MfcDCVtable, escape) == 124,
               "x86 CDC vtable");
