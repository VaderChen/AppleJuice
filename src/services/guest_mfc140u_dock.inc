// ---- CDockContext／CMiniFrameWnd／CMiniDockFrameWnd／CFrameWnd 停駐／CDockState：控制列拖曳停駐、浮動框架與停駐狀態保存 ----

enum {
    dock_wm_query_center_wnd = 0x36b,
    dock_fs_show = 0x1, dock_fs_activate = 0x4, dock_fs_enable = 0x10, dock_fs_sync_active = 0x40,
    dock_fs_visibility = 0x3, dock_fs_enabling = 0x30, dock_fs_activation = 0xc,
    dock_mfs_sync_active = 0x100, dock_mfs_4thick_frame = 0x200, dock_mfs_thick_frames = 0x600,
    dock_mfs_move_frame = 0x800, dock_mfs_block_sysmenu = 0x1000,
    dock_wf_keep_mini_active = 0x200,
    dock_palette_window = WS_EX_WINDOWEDGE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
    dock_float_frame_style = WS_THICKFRAME | WS_CAPTION,
    dock_ids_hide = 0xf011,
    dock_info_default_width = 0x7fff,
    dock_section_size = 256, dock_bar_entry_size = 16,
};

// CMiniDockFrameWnd 的視窗樣式：WS_POPUP｜WS_CAPTION｜WS_SYSMENU 與同步啟用、四邊粗框、封鎖系統選單。
#define DOCK_FLOATING_FRAME_STYLE 0x80c83300u

// CFrameWnd::dwDockBarMap：四個停駐列的識別碼與對應的對齊／框線樣式。
const DWORD MfcFrameDockBarMap[4][2] = {
    {0xe81b, 0x2800}, {0xe81e, 0x8200}, {0xe81c, 0x1400}, {0xe81d, 0x4100},
};

// CMiniFrameWnd（sizeof 304）：系統選單追蹤狀態與標題字串。
typedef struct MfcMiniFrameWindow {
    MfcFrameWindow frame;
    BOOL sys_tracking, in_sys, active;
    MfcString caption;
} MfcMiniFrameWindow;

_Static_assert(sizeof(MfcMiniFrameWindow) == 304 && offsetof(MfcMiniFrameWindow, active) == 0x128 &&
                   offsetof(MfcMiniFrameWindow, caption) == 0x12c,
               "x86 CMiniFrameWnd");

typedef struct MfcMiniFrameWindowVtable {
    MfcFrameWindowVtable frame;
    BOOL (__attribute__((thiscall)) *create)(MfcMiniFrameWindow *, LPCWSTR, LPCWSTR, DWORD, const RECT *, MfcWindow *,
                                            UINT);
    BOOL (__attribute__((thiscall)) *create_ex)(MfcMiniFrameWindow *, DWORD, LPCWSTR, LPCWSTR, DWORD, const RECT *,
                                               MfcWindow *, UINT);
} MfcMiniFrameWindowVtable;

_Static_assert(offsetof(MfcMiniFrameWindowVtable, create) == 114 * 4, "CMiniFrameWnd::Create slot");

// CMiniDockFrameWnd（sizeof 552）：浮動控制列的迷你框架，內嵌浮動停駐列。
typedef struct MfcMiniDockFrameWindow {
    MfcMiniFrameWindow mini;
    MfcDockBar dock_bar;
} MfcMiniDockFrameWindow;

_Static_assert(sizeof(MfcMiniDockFrameWindow) == 552 && offsetof(MfcMiniDockFrameWindow, dock_bar) == 0x130,
               "x86 CMiniDockFrameWnd");

typedef struct MfcMiniDockFrameWindowVtable {
    MfcMiniFrameWindowVtable mini;
    BOOL (__attribute__((thiscall)) *create_dock)(MfcMiniDockFrameWindow *, MfcWindow *, DWORD);
} MfcMiniDockFrameWindowVtable;

_Static_assert(offsetof(MfcMiniDockFrameWindowVtable, create_dock) == 116 * 4, "CMiniDockFrameWnd::Create slot");

typedef struct MfcDockState MfcDockState;

typedef struct MfcDockStateVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcDockState *);
    MfcDockState *(__attribute__((thiscall)) *destroy)(MfcDockState *, UINT);
    void (__attribute__((thiscall)) *serialize)(MfcDockState *, MfcArchive *);
} MfcDockStateVtable;

// CDockState（sizeof 72）：控制列資訊陣列、儲存時與目前螢幕的比例換算及可見範圍。
struct MfcDockState {
    const MfcDockStateVtable *vtable;
    MfcArray bar_infos;
    BOOL scaling;
    RECT device, clip;
    SIZE logical;
    DWORD version;
};

_Static_assert(sizeof(MfcDockState) == 72 && offsetof(MfcDockState, scaling) == 0x18 &&
                   offsetof(MfcDockState, device) == 0x1c && offsetof(MfcDockState, clip) == 0x2c &&
                   offsetof(MfcDockState, logical) == 0x3c && offsetof(MfcDockState, version) == 0x44,
               "x86 CDockState");
_Static_assert(sizeof(MfcControlBarInfo) == 0x5c && offsetof(MfcControlBarInfo, point_pos) == 0x14 &&
                   offsetof(MfcControlBarInfo, mru_dock_pos) == 0x28 && offsetof(MfcControlBarInfo, bar_ids) == 0x44 &&
                   offsetof(MfcControlBarInfo, bar) == 0x58,
               "x86 CControlBarInfo");

DWORD __attribute__((thiscall)) MfcFrameWindowCanDock(MfcFrameWindow *frame, RECT rect, DWORD style, MfcDockBar **out);
void __attribute__((thiscall)) MfcFrameWindowDockControlBar(MfcFrameWindow *frame, MfcControlBar *bar, MfcDockBar *dock,
                                                            const RECT *rect);
void __attribute__((thiscall)) MfcFrameWindowFloatControlBar(MfcFrameWindow *frame, MfcControlBar *bar, POINT point,
                                                             DWORD style);
void __attribute__((thiscall)) MfcDockStateClear(MfcDockState *state);
void __attribute__((thiscall)) MfcDockStateScalePoint(MfcDockState *state, POINT *point);
void __attribute__((thiscall)) MfcDockStateScaleRectPos(MfcDockState *state, RECT *rect);

static MfcFrameWindow *dock_frame_of(MfcWindow *window) { return (MfcFrameWindow *)window; }

static SIZE dock_dynamic_layout(MfcControlBar *bar, int length, DWORD mode) {
    SIZE size = {0, 0};
    bar_table(bar)->calc_dynamic_layout(bar, &size, length, mode);
    return size;
}

static void dock_rect_from_size(RECT *rect, LONG left, LONG top, SIZE size) {
    rect->left = left;
    rect->top = top;
    rect->right = left + size.cx;
    rect->bottom = top + size.cy;
}

// _AfxAdjustRectangle：把矩形平移到包含指定點。
static void dock_adjust_rectangle(RECT *rect, POINT point) {
    const int dx = point.x < rect->left ? point.x - rect->left : point.x > rect->right ? point.x - rect->right : 0;
    const int dy = point.y < rect->top ? point.y - rect->top : point.y > rect->bottom ? point.y - rect->bottom : 0;
    OffsetRect(rect, dx, dy);
}

// 依控制項識別碼保留位置找出控制列先前所在的停駐列；找不到時取相同對齊方向者。
static MfcDockBar *dock_find_previous_bar(MfcFrameWindow *frame, MfcControlBar *bar) {
    MfcDockBar *fallback = NULL;
    for (size_t index = 0; index < 4; ++index) {
        const UINT id = MfcFrameDockBarMap[index][0];
        MfcDockBar *dock = (MfcDockBar *)MfcFrameWindowGetControlBar(frame, id);
        if (dock && MfcDockBarFindBar(dock, (MfcControlBar *)(UINT_PTR)(UINT)GetDlgCtrlID(bar->window.handle), -1) > 0)
            return dock;
        if (!((MfcFrameDockBarMap[index][1] ^ bar->bar_style) & bar_align_any))
            fallback = (MfcDockBar *)MfcFrameWindowGetControlBar(frame, id);
    }
    return fallback;
}

// ---- CDockContext ----

static const MfcDockContextVtable dock_context_vtable;

MfcDockContext *__attribute__((thiscall)) MfcDockContextConstruct(MfcDockContext *context, MfcControlBar *bar) {
    mfc_zero(context, sizeof(*context));
    context->vtable = &dock_context_vtable;
    context->bar = bar;
    context->dock_site = bar->dock_site;
    const DWORD style = bar->bar_style;
    if (style & bar_size_dynamic)
        context->mru_float_style = style & (bar_align_top | bar_size_dynamic);
    else
        context->mru_float_style = (style & bar_float_multi) | ((style & bar_orient_horz) ? bar_align_top : bar_align_left);
    context->mru_float_pos.x = (LONG)0x80000000u;
    context->mru_float_pos.y = 0;
    return context;
}

void __attribute__((thiscall)) MfcDockContextDestruct(MfcDockContext *context) {
    context->vtable = &dock_context_vtable;
    MfcControlBar *bar = context->bar;
    if (bar && bar->dock_bar)
        MfcDockBarRemoveControlBar(bar->dock_bar, bar, -1, 0);
}

static MfcDockContext *__attribute__((thiscall)) delete_dock_context(MfcDockContext *context, UINT flags) {
    MfcDockContextDestruct(context);
    if (flags & 1)
        free(context);
    return context;
}

// 依目前拖曳方向（Shift 可翻轉）判斷可停駐的停駐列樣式；不翻轉時兩種方向的矩形結果一致才採用。
DWORD __attribute__((thiscall)) MfcDockContextCanDock(MfcDockContext *context) {
    BOOL horz = (context->style & bar_orient_horz) != 0;
    if (context->flip)
        horz = !horz;
    const DWORD dock = context->dock_style;
    MfcFrameWindow *site = context->dock_site;
    DWORD result = 0;
    if (horz && (dock & bar_orient_horz))
        result = MfcFrameWindowCanDock(site, context->drag_horz, dock & ~(DWORD)bar_orient_vert, NULL);
    else if (dock & bar_orient_vert)
        result = MfcFrameWindowCanDock(site, context->drag_vert, dock & ~(DWORD)bar_orient_horz, NULL);
    if (context->flip || result)
        return result;
    if (dock & bar_orient_horz) {
        const DWORD style = dock & ~(DWORD)bar_orient_vert;
        const DWORD vertical = MfcFrameWindowCanDock(site, context->drag_vert, style, NULL);
        const DWORD horizontal = MfcFrameWindowCanDock(site, context->drag_horz, style, NULL);
        result = horizontal == vertical ? horizontal : 0;
        if (result)
            return result;
    }
    if (dock & bar_orient_vert) {
        const DWORD style = dock & ~(DWORD)bar_orient_horz;
        const DWORD horizontal = MfcFrameWindowCanDock(site, context->drag_horz, style, NULL);
        const DWORD vertical = MfcFrameWindowCanDock(site, context->drag_vert, style, NULL);
        result = vertical == horizontal ? vertical : 0;
    }
    return result;
}

MfcDockBar *__attribute__((thiscall)) MfcDockContextGetDockBar(MfcDockContext *context, DWORD over_style) {
    MfcDockBar *dock = NULL;
    if (over_style & bar_orient_horz)
        MfcFrameWindowCanDock(context->dock_site, context->drag_horz, over_style & ~(DWORD)bar_orient_vert, &dock);
    else if (over_style & bar_orient_vert)
        MfcFrameWindowCanDock(context->dock_site, context->drag_vert, over_style & ~(DWORD)bar_orient_horz, &dock);
    return dock;
}

// 停駐目標以白色細框表示；浮動以半色調粗框表示。以 PATINVERT 擦掉上一次的框再畫新框。
void __attribute__((thiscall)) MfcDockContextDrawFocusRect(MfcDockContext *context, BOOL remove) {
    MfcGdiObject *white = MfcGdiObjectFromHandle(GetStockObject(WHITE_BRUSH));
    MfcGdiObject *halftone = MfcDCGetHalftoneBrush();
    RECT rect;
    SIZE size;
    MfcGdiObject *brush;
    if (context->over_dock_style & bar_orient_horz) {
        rect = context->drag_horz;
        size.cx = size.cy = 1;
        brush = white;
    } else if (context->over_dock_style & bar_orient_vert) {
        rect = context->drag_vert;
        size.cx = size.cy = 1;
        brush = white;
    } else {
        size.cx = GetSystemMetrics(SM_CXFRAME) - 1;
        size.cy = GetSystemMetrics(SM_CYFRAME) - 1;
        const BOOL horizontal = ((context->style & bar_orient_horz) && !context->flip) ||
                                ((context->style & bar_orient_vert) && context->flip);
        rect = horizontal ? context->frame_drag_horz : context->frame_drag_vert;
        brush = halftone;
    }
    if (remove)
        size.cx = size.cy = 0;
    if (context->over_dock_style & bar_align_any)
        InflateRect(&rect, -1, -1);
    MfcGdiObject *last_brush = context->dither_last ? halftone : white;
    if (context->dc)
        MfcDCDrawDragRect(context->dc, &rect, size, &context->last_rect, context->last_size, brush, last_brush);
    context->last_rect = rect;
    context->last_size = size;
    context->dither_last = brush == halftone;
}

void __attribute__((thiscall)) MfcDockContextCancelLoop(MfcDockContext *context) {
    MfcDockContextDrawFocusRect(context, TRUE);
    ReleaseCapture();
    const HWND desktop = GetDesktopWindow();
    LockWindowUpdate(NULL);
    if (context->dc)
        ReleaseDC(desktop, context->dc->handle);
    context->dc = NULL;
}

// 先處理積壓的 WM_PAINT，再鎖住桌面更新並取得桌面 DC 供追蹤框繪製。
void __attribute__((thiscall)) MfcDockContextInitLoop(MfcDockContext *context) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, WM_PAINT, WM_PAINT, PM_NOREMOVE)) {
        if (!GetMessageW(&msg, NULL, WM_PAINT, WM_PAINT))
            return;
        DispatchMessageW(&msg);
    }
    context->dock_style = context->bar->dock_style;
    context->style = context->bar->bar_style & bar_align_any;
    SetRectEmpty(&context->last_rect);
    context->last_size.cx = context->last_size.cy = 0;
    context->dither_last = context->flip = context->force_frame = FALSE;
    const HWND desktop = GetDesktopWindow();
    const DWORD flags = LockWindowUpdate(desktop) ? DCX_WINDOW | DCX_CACHE | DCX_LOCKWINDOWUPDATE : DCX_WINDOW | DCX_CACHE;
    context->dc = MfcDCFromHandle(GetDCEx(desktop, NULL, flags));
}

static void dock_reset_layout(MfcDockContext *context) {
    if (context->dc && (GetLayout(context->dc->handle) & LAYOUT_RTL))
        SetLayout(context->dc->handle, 0);
}

void __attribute__((thiscall)) MfcDockContextMove(MfcDockContext *context, POINT point) {
    const int dx = point.x - context->last_point.x, dy = point.y - context->last_point.y;
    OffsetRect(&context->drag_horz, dx, dy);
    OffsetRect(&context->frame_drag_horz, dx, dy);
    OffsetRect(&context->drag_vert, dx, dy);
    OffsetRect(&context->frame_drag_vert, dx, dy);
    context->last_point = point;
    context->over_dock_style = context->force_frame ? 0 : MfcDockContextCanDock(context);
    MfcDockContextDrawFocusRect(context, FALSE);
}

void __attribute__((thiscall)) MfcDockContextUpdateState(MfcDockContext *context, BOOL *flag, BOOL value) {
    if (*flag == value)
        return;
    *flag = value;
    const BOOL both = (context->dock_style & bar_orient_vert) && (context->dock_style & bar_orient_horz);
    context->flip = both && context->flip;
    context->over_dock_style = context->force_frame ? 0 : MfcDockContextCanDock(context);
    MfcDockContextDrawFocusRect(context, FALSE);
}

void __attribute__((thiscall)) MfcDockContextOnKey(MfcDockContext *context, int key, BOOL down) {
    if (key == VK_CONTROL)
        MfcDockContextUpdateState(context, &context->force_frame, down);
    else if (key == VK_SHIFT)
        MfcDockContextUpdateState(context, &context->flip, down);
}

BOOL __attribute__((thiscall)) MfcDockContextTrack(MfcDockContext *context);

// 拖曳開始：依控制列可調大小或固定大小計算橫向／縱向停駐與浮動框的矩形，再進入追蹤迴圈。
void __attribute__((thiscall)) MfcDockContextStartDrag(MfcDockContext *context, POINT point) {
    context->dragging = TRUE;
    MfcDockContextInitLoop(context);
    if (!context->dc)
        return;
    dock_reset_layout(context);
    MfcControlBar *bar = context->bar;
    RECT rect = {0, 0, 0, 0};
    GetWindowRect(bar->window.handle, &rect);
    context->last_point = point;
    if (bar->bar_style & bar_size_dynamic) {
        const SIZE horz = dock_dynamic_layout(bar, 0, bar_lm_horz | bar_lm_horz_dock);
        const SIZE vert = dock_dynamic_layout(bar, 0, bar_lm_vert_dock);
        const SIZE floating = dock_dynamic_layout(bar, 0, bar_lm_horz | bar_lm_mru_width);
        dock_rect_from_size(&context->drag_horz, rect.left, rect.top, horz);
        dock_rect_from_size(&context->drag_vert, rect.left, rect.top, vert);
        dock_rect_from_size(&context->frame_drag_horz, rect.left, rect.top, floating);
        dock_rect_from_size(&context->frame_drag_vert, rect.left, rect.top, floating);
    } else if (bar->bar_style & bar_size_fixed) {
        const SIZE horz = dock_dynamic_layout(bar, -1, bar_lm_horz | bar_lm_horz_dock);
        const SIZE vert = dock_dynamic_layout(bar, -1, bar_lm_vert_dock);
        dock_rect_from_size(&context->drag_horz, rect.left, rect.top, horz);
        dock_rect_from_size(&context->frame_drag_horz, rect.left, rect.top, horz);
        dock_rect_from_size(&context->drag_vert, rect.left, rect.top, vert);
        dock_rect_from_size(&context->frame_drag_vert, rect.left, rect.top, vert);
    } else {
        // 一般控制列：目前方向用實際視窗矩形，另一方向以游標為中心換算大小。
        const BOOL horizontal = (context->style & bar_orient_horz) != 0;
        const SIZE other = dock_dynamic_layout(bar, -1, horizontal ? bar_lm_vert_dock : bar_lm_horz | bar_lm_horz_dock);
        if (horizontal) {
            context->drag_horz = rect;
            dock_rect_from_size(&context->drag_vert, point.x - (rect.bottom - rect.top) / 2, rect.top, other);
        } else {
            context->drag_vert = rect;
            dock_rect_from_size(&context->drag_horz, rect.left, point.y - (rect.right - rect.left) / 2, other);
        }
        context->frame_drag_horz = context->drag_horz;
        context->frame_drag_vert = context->drag_vert;
    }
    AdjustWindowRectEx(&context->frame_drag_horz, dock_float_frame_style, FALSE, dock_palette_window);
    AdjustWindowRectEx(&context->frame_drag_vert, dock_float_frame_style, FALSE, dock_palette_window);
    InflateRect(&context->frame_drag_horz, -MfcAfxData.border_width, -MfcAfxData.border_height);
    InflateRect(&context->frame_drag_vert, -MfcAfxData.border_width, -MfcAfxData.border_height);
    dock_adjust_rectangle(&context->drag_horz, point);
    dock_adjust_rectangle(&context->drag_vert, point);
    dock_adjust_rectangle(&context->frame_drag_horz, point);
    dock_adjust_rectangle(&context->frame_drag_vert, point);
    context->over_dock_style = MfcDockContextCanDock(context);
    MfcDockContextMove(context, point);
    MfcDockContextTrack(context);
}

// 調整大小時沿用欄位：drag_horz＝要求大小、drag_vert＝實際大小、frame_drag_horz＝實際框架、frame_drag_vert＝框線厚度。
void __attribute__((thiscall)) MfcDockContextStretch(MfcDockContext *context, POINT point) {
    const int dx = point.x - context->last_point.x, dy = point.y - context->last_point.y;
    RECT *requested = &context->drag_horz, *actual = &context->drag_vert;
    RECT *actual_frame = &context->frame_drag_horz;
    const RECT *borders = &context->frame_drag_vert;
    DWORD mode = bar_lm_horz;
    int length;
    switch (context->hit_test) {
    case HTLEFT:
        requested->left += dx;
        length = requested->right - requested->left;
        break;
    case HTRIGHT:
        requested->right += dx;
        length = requested->right - requested->left;
        break;
    case HTTOP:
        mode = bar_lm_horz | 0x20;
        requested->top += dy;
        length = requested->bottom - requested->top;
        break;
    default:
        mode = bar_lm_horz | 0x20;
        requested->bottom += dy;
        length = requested->bottom - requested->top;
        break;
    }
    if (length < 0)
        length = 0;
    const SIZE size = dock_dynamic_layout(context->bar, length, mode);
    RECT screen;
    screen.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    screen.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    screen.right = GetSystemMetrics(SM_CXVIRTUALSCREEN) + screen.left;
    screen.bottom = GetSystemMetrics(SM_CYVIRTUALSCREEN) + screen.top;
    RECT frame = *actual_frame, visible = {0, 0, 0, 0};
    if (context->hit_test == HTLEFT || context->hit_test == HTTOP) {
        frame.left = borders->left - borders->right - size.cx + frame.right;
        frame.top = borders->top - borders->bottom - size.cy + frame.bottom;
        if (IntersectRect(&visible, &screen, &frame)) {
            actual->left = actual->right - size.cx;
            actual->top = actual->bottom - size.cy;
            actual_frame->left = frame.left;
            actual_frame->top = frame.top;
        }
    } else {
        frame.right = borders->right - borders->left + frame.left + size.cx;
        frame.bottom = borders->bottom - borders->top + frame.top + size.cy;
        if (IntersectRect(&visible, &screen, &frame)) {
            actual->right = actual->left + size.cx;
            actual->bottom = actual->top + size.cy;
            actual_frame->right = frame.right;
            actual_frame->bottom = frame.bottom;
        }
    }
    context->last_point = point;
    MfcDockContextDrawFocusRect(context, FALSE);
}

void __attribute__((thiscall)) MfcDockContextStartResize(MfcDockContext *context, int hit_test, POINT point) {
    context->dragging = FALSE;
    MfcDockContextInitLoop(context);
    if (!context->dc)
        return;
    dock_reset_layout(context);
    RECT rect = {0, 0, 0, 0};
    GetWindowRect(context->bar->window.handle, &rect);
    context->last_point = point;
    context->hit_test = hit_test;
    const SIZE size = dock_dynamic_layout(context->bar, 0, bar_lm_horz | bar_lm_mru_width);
    dock_rect_from_size(&context->drag_horz, rect.left, rect.top, size);
    dock_rect_from_size(&context->drag_vert, rect.left, rect.top, size);
    dock_rect_from_size(&context->frame_drag_horz, rect.left, rect.top, size);
    AdjustWindowRectEx(&context->frame_drag_horz, dock_float_frame_style, FALSE, dock_palette_window);
    InflateRect(&context->frame_drag_horz, -MfcAfxData.border_width, -MfcAfxData.border_height);
    const RECT *frame = &context->frame_drag_horz, *actual = &context->drag_vert;
    context->frame_drag_vert.left = context->frame_drag_vert.top = 0;
    context->frame_drag_vert.right = (frame->right - frame->left) - (actual->right - actual->left);
    context->frame_drag_vert.bottom = (frame->bottom - frame->top) - (actual->bottom - actual->top);
    context->over_dock_style = 0;
    MfcDockContextStretch(context, point);
    MfcDockContextTrack(context);
}

void __attribute__((thiscall)) MfcDockContextEndDrag(MfcDockContext *context) {
    MfcDockContextCancelLoop(context);
    MfcFrameWindow *site = context->dock_site;
    if (context->over_dock_style) {
        MfcDockBar *dock = MfcDockContextGetDockBar(context, context->over_dock_style);
        RECT rect = (context->over_dock_style & bar_orient_vert) ? context->drag_vert : context->drag_horz;
        const UINT id = dock ? (UINT)GetDlgCtrlID(dock->bar.window.handle) : 0;
        if (id - 0xe81bu <= 3) {
            context->mru_dock_id = id;
            context->mru_dock_pos = rect;
            MfcWindowScreenToClientRect(&dock->bar.window, &context->mru_dock_pos);
        }
        MfcFrameWindowDockControlBar(site, context->bar, dock, &rect);
        frame_table(site)->recalc_layout(site, TRUE);
        return;
    }
    const DWORD style = context->style;
    const BOOL horizontal = (style & bar_size_dynamic) || ((style & bar_orient_horz) && !context->flip) ||
                            ((style & bar_orient_vert) && context->flip);
    const RECT *frame = horizontal ? &context->frame_drag_horz : &context->frame_drag_vert;
    context->mru_float_style = (context->dock_style & bar_float_multi) | (horizontal ? bar_align_top : bar_align_left);
    context->mru_float_pos.x = frame->left;
    context->mru_float_pos.y = frame->top;
    MfcFrameWindowFloatControlBar(site, context->bar, context->mru_float_pos, context->mru_float_style);
}

void __attribute__((thiscall)) MfcDockContextEndResize(MfcDockContext *context) {
    MfcDockContextCancelLoop(context);
    dock_dynamic_layout(context->bar, context->drag_vert.right - context->drag_vert.left, bar_lm_horz | bar_lm_commit);
    const POINT position = {context->frame_drag_horz.left, context->frame_drag_horz.top};
    MfcFrameWindowFloatControlBar(context->dock_site, context->bar, position,
                                  (context->dock_style & bar_float_multi) | bar_align_top | bar_size_dynamic);
}

// 追蹤迴圈：取得滑鼠擷取後處理移動、按鍵與放開；擷取被搶走、Esc 或右鍵則取消。
BOOL __attribute__((thiscall)) MfcDockContextTrack(MfcDockContext *context) {
    if (GetCapture())
        return FALSE;
    MfcWindow *bar = &context->bar->window;
    SetCapture(bar->handle);
    if (MfcWindowFromHandle(GetCapture()) != bar) {
        MfcDockContextCancelLoop(context);
        return FALSE;
    }
    for (;;) {
        MSG msg;
        if (!GetMessageW(&msg, NULL, 0, 0)) {
            AfxPostQuitMessage((int)msg.wParam);
            break;
        }
        switch (msg.message) {
        case WM_LBUTTONUP:
            if (context->dragging)
                MfcDockContextEndDrag(context);
            else
                MfcDockContextEndResize(context);
            return TRUE;
        case WM_MOUSEMOVE:
            if (context->dragging)
                MfcDockContextMove(context, msg.pt);
            else
                MfcDockContextStretch(context, msg.pt);
            break;
        case WM_KEYUP:
            if (context->dragging)
                MfcDockContextOnKey(context, (int)msg.wParam, FALSE);
            break;
        case WM_KEYDOWN:
            if (context->dragging)
                MfcDockContextOnKey(context, (int)msg.wParam, TRUE);
            if (msg.wParam == VK_ESCAPE) {
                MfcDockContextCancelLoop(context);
                return FALSE;
            }
            break;
        case WM_RBUTTONDOWN:
            MfcDockContextCancelLoop(context);
            return FALSE;
        default:
            DispatchMessageW(&msg);
            break;
        }
        if (MfcWindowFromHandle(GetCapture()) != bar)
            break;
    }
    MfcDockContextCancelLoop(context);
    return FALSE;
}

// 浮動中則回到最近一次的停駐列與位置；停駐中則浮動到最近一次的浮動位置（未曾浮動則用停駐位置）。
void __attribute__((thiscall)) MfcDockContextToggleDocking(MfcDockContext *context) {
    MfcControlBar *bar = context->bar;
    MfcFrameWindow *site = context->dock_site;
    if (MfcControlBarIsFloating(bar)) {
        if (!(bar->dock_style & bar_align_any))
            return;
        RECT rect = context->mru_dock_pos;
        MfcDockBar *dock = NULL;
        if (context->mru_dock_id) {
            dock = (MfcDockBar *)MfcFrameWindowGetControlBar(site, context->mru_dock_id);
            if (!dock)
                AfxThrowInvalidArgException();
            MfcWindowClientToScreenRect(&dock->bar.window, &rect);
        }
        if (!dock)
            dock = dock_find_previous_bar(site, bar);
        if (!dock)
            AfxThrowInvalidArgException();
        MfcDockBarReDockControlBar(dock, bar, &rect);
        frame_table(site)->recalc_layout(site, TRUE);
        return;
    }
    POINT point = context->mru_float_pos;
    if (point.x < 0 || point.y < 0) {
        point.x = context->mru_dock_pos.left;
        point.y = context->mru_dock_pos.top;
        ClientToScreen(GetParent(bar->window.handle), &point);
    }
    MfcFrameWindowFloatControlBar(site, bar, point, context->mru_float_style);
}

static const MfcDockContextVtable dock_context_vtable = {
    .start_drag = MfcDockContextStartDrag, .start_resize = MfcDockContextStartResize,
    .toggle_docking = MfcDockContextToggleDocking, .destroy = delete_dock_context,
};

// ---- CWnd 浮動視窗系統命令 ----

// 浮動視窗的關閉／系統選單鍵交給最上層框架處理後還原啟用與焦點；F6 切換窗格時把焦點交給最上層框架。
BOOL __attribute__((thiscall)) MfcWindowHandleFloatingSysCommand(MfcWindow *window, UINT id, LPARAM lparam) {
    MfcWindow *top = MfcWindowGetTopLevelParent(window);
    const UINT command = id & 0xfff0;
    switch (command) {
    case SC_PREVWINDOW:
    case SC_NEXTWINDOW:
        if (LOWORD(lparam) != VK_F6 || !top)
            return FALSE;
        SetFocus(top->handle);
        return TRUE;
    case SC_CLOSE:
    case SC_KEYMENU:
        if ((command == SC_CLOSE || lparam) && top) {
            const HWND self = window->handle;
            const HWND focus = GetFocus();
            SetActiveWindow(top->handle);
            SendMessageW(top->handle, WM_SYSCOMMAND, id, lparam);
            if (IsWindow(self))
                SetActiveWindow(self);
            if (IsWindow(focus))
                SetFocus(focus);
        }
        return TRUE;
    default:
        return FALSE;
    }
}

// ---- CMiniFrameWnd ----

static const MfcMiniFrameWindowVtable mini_frame_vtable;

MfcMiniFrameWindow *__attribute__((thiscall)) MfcMiniFrameWindowConstruct(MfcMiniFrameWindow *mini) {
    MfcFrameWindowConstruct(&mini->frame);
    mini->frame.window.vtable = &mini_frame_vtable.frame.window;
    MfcStringInit(&mini->caption);
    mini->sys_tracking = mini->in_sys = mini->active = FALSE;
    return mini;
}

void __attribute__((thiscall)) MfcMiniFrameWindowDestruct(MfcMiniFrameWindow *mini) {
    mini->frame.window.vtable = &mini_frame_vtable.frame.window;
    MfcWindowDestroyWindow(&mini->frame.window);
    MfcStringDestroy(&mini->caption);
    MfcFrameWindowDestruct(&mini->frame);
}

static MfcWindow *__attribute__((thiscall)) delete_mini_frame(MfcWindow *window, UINT flags) {
    MfcMiniFrameWindowDestruct((MfcMiniFrameWindow *)window);
    if (flags & 1)
        free(window);
    return window;
}

void *__cdecl MfcCMiniFrameWndCreateObject(void) {
    MfcMiniFrameWindow *mini = MfcOperatorNew(sizeof(*mini));
    return mini ? MfcMiniFrameWindowConstruct(mini) : NULL;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcMiniFrameWindowGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CMiniFrameWnd;
}

// 迷你框架一律以調色盤視窗的延伸樣式計算外框。
void WINAPI MfcMiniFrameWindowCalcBorders(RECT *rect, DWORD style, DWORD ex_style) {
    (void)ex_style;
    AdjustWindowRectEx(rect, style, FALSE, dock_palette_window);
}

BOOL __attribute__((thiscall)) MfcMiniFrameWindowCreateEx(MfcMiniFrameWindow *mini, DWORD ex_style, LPCWSTR cls,
                                                          LPCWSTR title, DWORD style, const RECT *rect,
                                                          MfcWindow *parent, UINT id) {
    string_set(&mini->caption, title, title ? (int)wcslen(title) : 0, string_wide);
    if (!cls)
        cls = AfxRegisterWndClass(CS_DBLCLKS, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), NULL, NULL);
    return MfcWindowCreateEx(&mini->frame.window, ex_style, cls, title, style, rect->left, rect->top,
                             rect_extent(rect->left, rect->right), rect_extent(rect->top, rect->bottom),
                             parent ? parent->handle : NULL, (HMENU)(UINT_PTR)id, NULL);
}

BOOL __attribute__((thiscall)) MfcMiniFrameWindowCreate(MfcMiniFrameWindow *mini, LPCWSTR cls, LPCWSTR title,
                                                        DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return MfcMiniFrameWindowCreateEx(mini, 0, cls, title, style, rect, parent, id);
}

BOOL __attribute__((thiscall)) MfcMiniFrameWindowPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    if (create->style & dock_mfs_thick_frames)
        create->style |= WS_THICKFRAME;
    if (create->style & WS_CAPTION)
        create->dwExStyle |= WS_EX_TOOLWINDOW;
    MfcFrameWindowPreCreateWindow(window, create);
    create->dwExStyle &= ~(DWORD)WS_EX_CLIENTEDGE;
    return TRUE;
}

// WM_FLOATSTATUS：同步顯示、啟用與作用中標題列狀態；回傳是否要求同步啟用。
LRESULT __attribute__((thiscall)) MfcMiniFrameWindowOnFloatStatus(MfcMiniFrameWindow *mini, WPARAM wparam, LPARAM lparam) {
    (void)lparam;
    MfcWindow *window = &mini->frame.window;
    LRESULT result = (MfcWindowGetStyle(window) & dock_mfs_sync_active) && (wparam & dock_fs_sync_active);
    if (wparam & dock_fs_visibility)
        SetWindowPos(window->handle, NULL, 0, 0, 0, 0,
                     SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE |
                         ((wparam & dock_fs_show) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    if (wparam & dock_fs_enabling)
        EnableWindow(window->handle, (wparam & dock_fs_enable) != 0);
    if ((wparam & dock_fs_activation) && (MfcWindowGetStyle(window) & dock_mfs_sync_active)) {
        MfcWindowModifyStyle(window, dock_mfs_sync_active, 0, 0);
        SendMessageW(window->handle, WM_NCACTIVATE, (wparam & dock_fs_activate) != 0, 0);
        MfcWindowModifyStyle(window, 0, dock_mfs_sync_active, 0);
    }
    return result;
}

void __attribute__((thiscall)) MfcMiniFrameWindowOnGetMinMaxInfo(MfcMiniFrameWindow *mini, MINMAXINFO *info) {
    MfcWindow *window = &mini->frame.window;
    MfcWindowDefault(window);
    RECT outer = {0, 0, 0, 0}, client = {0, 0, 0, 0};
    GetWindowRect(window->handle, &outer);
    GetClientRect(window->handle, &client);
    info->ptMinTrackSize.x = outer.right - outer.left - client.right;
    info->ptMinTrackSize.y = outer.bottom - outer.top - client.bottom;
}

BOOL __attribute__((thiscall)) MfcMiniFrameWindowOnNcActivate(MfcMiniFrameWindow *mini, BOOL active) {
    (void)active;
    MfcWindow *window = &mini->frame.window;
    if (!(MfcWindowGetStyle(window) & dock_mfs_sync_active))
        return MfcWindowDefault(window) != 0;
    return !(window->flags & dock_wf_keep_mini_active);
}

// 同步啟用的迷你框架建立時，依最上層框架或其最後彈出視窗是否在前景決定初始標題列狀態。
BOOL __attribute__((thiscall)) MfcMiniFrameWindowOnNcCreate(MfcMiniFrameWindow *mini, CREATESTRUCTW *create) {
    (void)create;
    MfcWindow *window = &mini->frame.window;
    if (!MfcWindowDefault(window))
        return FALSE;
    if (MfcWindowGetStyle(window) & dock_mfs_sync_active) {
        MfcWindow *top = MfcWindowGetTopLevelParent(window);
        if (!top)
            AfxThrowInvalidArgException();
        MfcWindow *foreground = MfcWindowFromHandle(GetForegroundWindow());
        WPARAM state = dock_fs_activate;
        if (top != foreground &&
            (MfcWindowFromHandle(GetLastActivePopup(top->handle)) != foreground || !foreground ||
             !SendMessageW(foreground->handle, frame_wm_float_status, dock_fs_sync_active, 0)))
            state = dock_fs_activate << 1;
        SendMessageW(window->handle, frame_wm_float_status, state, 0);
    }
    return TRUE;
}

// 只能移動的框架把邊框視為標題列；四邊粗框把角落換成相鄰的邊。
LRESULT __attribute__((thiscall)) MfcMiniFrameWindowOnNcHitTest(MfcMiniFrameWindow *mini, POINT point) {
    MfcWindow *window = &mini->frame.window;
    const DWORD style = MfcWindowGetStyle(window);
    RECT rect = {0, 0, 0, 0};
    GetWindowRect(window->handle, &rect);
    const int frame_y = GetSystemMetrics(SM_CYFRAME), frame_x = GetSystemMetrics(SM_CXFRAME);
    LRESULT hit = MfcWindowDefault(window);
    if (style & dock_mfs_block_sysmenu) {
        if (hit == HTSYSMENU)
            hit = HTCAPTION;
        if (GetKeyState(VK_RBUTTON) < 0)
            return HTNOWHERE;
    }
    if (!((hit >= HTLEFT && hit <= HTBOTTOMRIGHT) || hit == HTGROWBOX))
        return hit;
    if (style & dock_mfs_move_frame)
        return HTCAPTION;
    InflateRect(&rect, -frame_x, -frame_y);
    if (!(style & dock_mfs_4thick_frame))
        return hit;
    switch (hit) {
    case HTGROWBOX:
    case HTBOTTOMRIGHT: return point.y > rect.bottom ? HTBOTTOM : HTRIGHT;
    case HTTOPLEFT: return point.y < rect.top ? HTTOP : HTLEFT;
    case HTTOPRIGHT: return point.y < rect.top ? HTTOP : HTRIGHT;
    case HTBOTTOMLEFT: return point.y <= rect.bottom ? HTLEFT : HTBOTTOM;
    default: return hit;
    }
}

LRESULT __attribute__((thiscall)) MfcMiniFrameWindowOnQueryCenterWnd(MfcMiniFrameWindow *mini, WPARAM wparam,
                                                                    LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    const HWND parent = GetParent(mini->frame.window.handle);
    const LRESULT result = SendMessageW(parent, dock_wm_query_center_wnd, 0, 0);
    return result ? result : (LRESULT)(UINT_PTR)parent;
}

void __attribute__((thiscall)) MfcMiniFrameWindowOnSysCommand(MfcMiniFrameWindow *mini, UINT id, LPARAM lparam) {
    MfcWindow *window = &mini->frame.window;
    const DWORD style = MfcWindowGetStyle(window);
    if (style & WS_POPUP) {
        const BOOL alt_f4 = GetKeyState(VK_F4) < 0 && GetKeyState(VK_MENU) < 0;
        if ((id & 0xfff0) != SC_CLOSE || (alt_f4 && (style & dock_mfs_sync_active))) {
            if (MfcWindowHandleFloatingSysCommand(window, id, lparam))
                return;
        }
    }
    MfcFrameWindowOnSysCommand(&mini->frame, id, lparam);
}

const MfcMessageMap *WINAPI MfcMiniFrameWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_NCACTIVATE, 0, 0, 0, 2, MfcMiniFrameWindowOnNcActivate},
        {WM_NCHITTEST, 0, 0, 0, 71, MfcMiniFrameWindowOnNcHitTest},
        {WM_SYSCOMMAND, 0, 0, 0, 31, MfcMiniFrameWindowOnSysCommand},
        {WM_GETMINMAXINFO, 0, 0, 0, 45, MfcMiniFrameWindowOnGetMinMaxInfo},
        {WM_NCCREATE, 0, 0, 0, 13, MfcMiniFrameWindowOnNcCreate},
        {frame_wm_float_status, 0, 0, 0, 14, MfcMiniFrameWindowOnFloatStatus},
        {dock_wm_query_center_wnd, 0, 0, 0, 14, MfcMiniFrameWindowOnQueryCenterWnd},
        {0},
    };
    static const MfcMessageMap map = {MfcFrameWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcMiniFrameWindowMessageMap(const void *object) {
    (void)object;
    return MfcMiniFrameWindowThisMessageMap();
}

static const MfcMiniFrameWindowVtable mini_frame_vtable = {
    .frame = {
        .window = {
            .runtime_class = MfcMiniFrameWindowGetRuntimeClass, .destroy = delete_mini_frame,
            .message_map = MfcMiniFrameWindowMessageMap, .pre_create = MfcMiniFrameWindowPreCreateWindow,
            MFC_FRAME_WINDOW_METHODS,
        },
        MFC_FRAME_SLOTS, .recalc_layout = MfcFrameWindowRecalcLayout,
    },
    .create = MfcMiniFrameWindowCreate, .create_ex = MfcMiniFrameWindowCreateEx,
};

// ---- CMiniDockFrameWnd ----

static const MfcMiniDockFrameWindowVtable mini_dock_frame_vtable;

MfcMiniDockFrameWindow *__attribute__((thiscall)) MfcMiniDockFrameWindowConstruct(MfcMiniDockFrameWindow *mini) {
    MfcMiniFrameWindowConstruct(&mini->mini);
    mini->mini.frame.window.vtable = &mini_dock_frame_vtable.mini.frame.window;
    MfcDockBarConstruct(&mini->dock_bar, TRUE);
    mini->dock_bar.bar.auto_delete = FALSE;
    return mini;
}

void __attribute__((thiscall)) MfcMiniDockFrameWindowDestruct(MfcMiniDockFrameWindow *mini) {
    mini->mini.frame.window.vtable = &mini_dock_frame_vtable.mini.frame.window;
    MfcDockBarDestruct(&mini->dock_bar);
    MfcMiniFrameWindowDestruct(&mini->mini);
}

static MfcWindow *__attribute__((thiscall)) delete_mini_dock_frame(MfcWindow *window, UINT flags) {
    MfcMiniDockFrameWindowDestruct((MfcMiniDockFrameWindow *)window);
    if (flags & 1)
        free(window);
    return window;
}

void *__cdecl MfcCMiniDockFrameWndCreateObject(void) {
    MfcMiniDockFrameWindow *mini = MfcOperatorNew(sizeof(*mini));
    return mini ? MfcMiniDockFrameWindowConstruct(mini) : NULL;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcMiniDockFrameWindowGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CMiniDockFrameWnd;
}

// 建立浮動框架與其停駐列：不可調大小的控制列只能移動；系統選單只留移動與（有資源時）改名為隱藏的關閉。
BOOL __attribute__((thiscall)) MfcMiniDockFrameWindowCreate(MfcMiniDockFrameWindow *mini, MfcWindow *parent,
                                                            DWORD bar_style) {
    MfcFrameWindow *frame = &mini->mini.frame;
    frame->in_recalc_layout = TRUE;
    BOOL result = FALSE;
    const DWORD style = DOCK_FLOATING_FRAME_STYLE | ((bar_style & bar_size_dynamic) ? 0 : dock_mfs_move_frame);
    if (MfcMiniFrameWindowCreateEx(&mini->mini, 0, NULL, L"", style, &MfcFrameRectDefault, parent, 0)) {
        const DWORD dock_style =
            ((bar_style & bar_orient_vert) ? bar_align_left : bar_align_top) | (bar_style & bar_float_multi);
        const HMENU menu = GetSystemMenu(frame->window.handle, FALSE);
        if (menu) {
            DeleteMenu(menu, SC_SIZE, MF_BYCOMMAND);
            DeleteMenu(menu, SC_MINIMIZE, MF_BYCOMMAND);
            DeleteMenu(menu, SC_MAXIMIZE, MF_BYCOMMAND);
            DeleteMenu(menu, SC_RESTORE, MF_BYCOMMAND);
            MfcString hide;
            MfcStringInit(&hide);
            if (string_load_resource(&hide, dock_ids_hide)) {
                DeleteMenu(menu, SC_CLOSE, MF_BYCOMMAND);
                AppendMenuW(menu, MF_STRING, SC_CLOSE, (LPCWSTR)hide.characters);
            }
            MfcStringDestroy(&hide);
        }
        MfcDockBar *dock = &mini->dock_bar;
        if (dock_bar_table(dock)->create(dock, parent, dock_style | WS_CHILD | WS_VISIBLE, frame_id_dock_bar_float)) {
            SetParent(dock->bar.window.handle, frame->window.handle);
            result = TRUE;
        }
    }
    frame->in_recalc_layout = FALSE;
    return result;
}

// 版面重排後以停駐列的視窗文字作為浮動框架標題。
void __attribute__((thiscall)) MfcMiniDockFrameWindowRecalcLayout(MfcFrameWindow *frame, BOOL notify) {
    if (frame->in_recalc_layout)
        return;
    MfcFrameWindowRecalcLayout(frame, notify);
    MfcMiniDockFrameWindow *mini = (MfcMiniDockFrameWindow *)frame;
    WCHAR title[MAX_PATH];
    title[0] = 0;
    GetWindowTextW(mini->dock_bar.bar.window.handle, title, MAX_PATH);
    AfxSetWindowText(frame->window.handle, title);
}

void __attribute__((thiscall)) MfcMiniDockFrameWindowOnClose(MfcMiniDockFrameWindow *mini) {
    MfcDockBarShowAll(&mini->dock_bar, FALSE);
}

int __attribute__((thiscall)) MfcMiniDockFrameWindowOnMouseActivate(MfcMiniDockFrameWindow *mini, MfcWindow *top,
                                                                   UINT hit, UINT message) {
    (void)top;
    (void)message;
    if (hit - HTLEFT <= HTBOTTOMRIGHT - HTLEFT)
        return MA_NOACTIVATE;
    return (int)MfcWindowDefault(&mini->mini.frame.window);
}

static MfcDockContext *mini_dock_first_context(MfcMiniDockFrameWindow *mini) {
    for (int index = 1; index < (int)mini->dock_bar.bars.size; ++index) {
        MfcControlBar *bar = MfcDockBarGetDockedControlBar(&mini->dock_bar, index);
        if (!bar)
            continue;
        if (!bar->dock_context)
            break;
        return bar->dock_context;
    }
    AfxThrowInvalidArgException();
}

void __attribute__((thiscall)) MfcMiniDockFrameWindowOnNcLButtonDown(MfcMiniDockFrameWindow *mini, UINT hit,
                                                                    POINT point) {
    MfcWindow *window = &mini->mini.frame.window;
    if (hit == HTCAPTION) {
        MfcWindowActivateTopParent(window);
        if (!(mini->dock_bar.bar.bar_style & bar_float_multi)) {
            MfcDockContext *context = mini_dock_first_context(mini);
            context->vtable->start_drag(context, point);
            return;
        }
    } else if (hit - HTLEFT <= HTBOTTOMRIGHT - HTLEFT) {
        MfcWindowActivateTopParent(window);
        MfcDockContext *context = mini_dock_first_context(mini);
        context->vtable->start_resize(context, (int)hit, point);
        return;
    }
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcMiniDockFrameWindowOnNcLButtonDblClk(MfcMiniDockFrameWindow *mini, UINT hit,
                                                                      POINT point) {
    (void)point;
    MfcWindow *window = &mini->mini.frame.window;
    if (hit == HTCAPTION) {
        MfcWindowActivateTopParent(window);
        if (!(mini->dock_bar.bar.bar_style & bar_float_multi)) {
            MfcDockContext *context = mini_dock_first_context(mini);
            context->vtable->toggle_docking(context);
            return;
        }
    }
    MfcWindowDefault(window);
}

const MfcMessageMap *WINAPI MfcMiniDockFrameWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_CLOSE, 0, 0, 0, 19, MfcMiniDockFrameWindowOnClose},
        {WM_NCLBUTTONDOWN, 0, 0, 0, 54, MfcMiniDockFrameWindowOnNcLButtonDown},
        {WM_NCLBUTTONDBLCLK, 0, 0, 0, 54, MfcMiniDockFrameWindowOnNcLButtonDblClk},
        {WM_MOUSEACTIVATE, 0, 0, 0, 12, MfcMiniDockFrameWindowOnMouseActivate},
        {0},
    };
    static const MfcMessageMap map = {MfcMiniFrameWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcMiniDockFrameWindowMessageMap(const void *object) {
    (void)object;
    return MfcMiniDockFrameWindowThisMessageMap();
}

static const MfcMiniDockFrameWindowVtable mini_dock_frame_vtable = {
    .mini = {
        .frame = {
            .window = {
                .runtime_class = MfcMiniDockFrameWindowGetRuntimeClass, .destroy = delete_mini_dock_frame,
                .message_map = MfcMiniDockFrameWindowMessageMap, .pre_create = MfcMiniFrameWindowPreCreateWindow,
                MFC_FRAME_WINDOW_METHODS,
            },
            MFC_FRAME_SLOTS, .recalc_layout = MfcMiniDockFrameWindowRecalcLayout,
        },
        .create = MfcMiniFrameWindowCreate, .create_ex = MfcMiniFrameWindowCreateEx,
    },
    .create_dock = MfcMiniDockFrameWindowCreate,
};

// ---- CFrameWnd 停駐 ----

// 依停駐樣式為框架建立缺少的四個停駐列，並指定浮動框架類別。
void __attribute__((thiscall)) MfcFrameWindowEnableDocking(MfcFrameWindow *frame, DWORD style) {
    frame->floating_frame_class = &mfc_class_CMiniDockFrameWnd;
    for (size_t index = 0; index < 4; ++index) {
        const UINT id = MfcFrameDockBarMap[index][0];
        const DWORD bar_style = MfcFrameDockBarMap[index][1];
        if (!(bar_style & style & bar_align_any) || MfcFrameWindowGetControlBar(frame, id))
            continue;
        MfcDockBar *dock = MfcDockBarConstruct(MfcOperatorNew(sizeof(MfcDockBar)), FALSE);
        if (!dock_bar_table(dock)->create(dock, &frame->window, bar_style | WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS |
                                                                     WS_CLIPCHILDREN, id))
            AfxThrowResourceException();
    }
}

// 找出與矩形相交、可見且樣式相容的停駐列；浮動停駐列需雙方都允許多列浮動。
DWORD __attribute__((thiscall)) MfcFrameWindowCanDock(MfcFrameWindow *frame, RECT rect, DWORD style, MfcDockBar **out) {
    if (out)
        *out = NULL;
    for (MfcListNode *node = frame->control_bars.head; node; node = node->next) {
        MfcControlBar *bar = node->data;
        if (!bar_table(bar)->is_dock_bar(bar) || !IsWindowVisible(bar->window.handle))
            continue;
        const DWORD shared = bar->bar_style & style;
        if (!(shared & bar_align_any))
            continue;
        if (((MfcDockBar *)bar)->floating && !(shared & bar_float_multi))
            continue;
        RECT window = {0, 0, 0, 0};
        GetWindowRect(bar->window.handle, &window);
        if (window.right == window.left)
            ++window.right;
        if (window.bottom == window.top)
            ++window.bottom;
        if (IntersectRect(&window, &window, &rect)) {
            if (out)
                *out = (MfcDockBar *)bar;
            return shared & (bar_align_any | bar_float_multi);
        }
    }
    return 0;
}

MfcMiniDockFrameWindow *__attribute__((thiscall)) MfcFrameWindowCreateFloatingFrame(MfcFrameWindow *frame, DWORD style) {
    MfcMiniDockFrameWindow *mini = MfcRuntimeClassCreateObject(frame->floating_frame_class);
    if (!mini)
        AfxThrowMemoryException();
    const MfcMiniDockFrameWindowVtable *table = (const MfcMiniDockFrameWindowVtable *)mini->mini.frame.window.vtable;
    if (!table->create_dock(mini, &frame->window, style))
        AfxThrowResourceException();
    return mini;
}

// 未指定停駐列時依控制列的對齊方向選擇框架的停駐列。
void __attribute__((thiscall)) MfcFrameWindowDockControlBar(MfcFrameWindow *frame, MfcControlBar *bar, MfcDockBar *dock,
                                                            const RECT *rect) {
    if (!bar)
        AfxThrowInvalidArgException();
    if (!dock) {
        const DWORD align = bar->bar_style & bar_align_any;
        size_t index = 0;
        while (index < 4 && (MfcFrameDockBarMap[index][1] & bar_align_any) != align)
            ++index;
        if (index == 4)
            AfxThrowInvalidArgException();
        dock = (MfcDockBar *)MfcFrameWindowGetControlBar(frame, MfcFrameDockBarMap[index][0]);
        if (!dock)
            AfxThrowInvalidArgException();
    }
    MfcDockBarDockControlBar(dock, bar, rect);
}

void __attribute__((thiscall)) MfcFrameWindowDockControlBarId(MfcFrameWindow *frame, MfcControlBar *bar, UINT id,
                                                              const RECT *rect) {
    MfcDockBar *dock = id ? (MfcDockBar *)MfcFrameWindowGetControlBar(frame, id) : NULL;
    MfcFrameWindowDockControlBar(frame, bar, dock, rect);
}

void __attribute__((thiscall)) MfcFrameWindowReDockControlBar(MfcFrameWindow *frame, MfcControlBar *bar,
                                                              MfcDockBar *dock, const RECT *rect) {
    if (!bar)
        AfxThrowInvalidArgException();
    if (!dock)
        dock = dock_find_previous_bar(frame, bar);
    if (!dock)
        AfxThrowInvalidArgException();
    MfcDockBarReDockControlBar(dock, bar, rect);
}

// 已是浮動框架中唯一的控制列時只移動框架；否則建立新的浮動框架並停入其停駐列。
void __attribute__((thiscall)) MfcFrameWindowFloatControlBar(MfcFrameWindow *frame, MfcControlBar *bar, POINT point,
                                                             DWORD style) {
    if (!bar)
        AfxThrowInvalidArgException();
    MfcDockBar *current = bar->dock_bar;
    if (bar->dock_site && current && current->floating && MfcDockBarGetDockedCount(current) == 1 &&
        (current->bar.bar_style & style & bar_align_any)) {
        MfcWindow *owner = MfcWindowFromHandle(GetParent(current->bar.window.handle));
        if (!owner)
            AfxThrowInvalidArgException();
        SetWindowPos(owner->handle, NULL, point.x, point.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        frame_table(dock_frame_of(owner))->recalc_layout(dock_frame_of(owner), TRUE);
        UpdateWindow(owner->handle);
        return;
    }
    if (bar->bar_style & bar_size_dynamic) {
        style |= bar_size_dynamic;
        if (style & bar_orient_vert)
            style = (style & ~(DWORD)(bar_align_left | bar_align_right | bar_align_bottom)) | bar_align_top;
    }
    MfcMiniDockFrameWindow *mini = MfcFrameWindowCreateFloatingFrame(frame, style);
    MfcWindow *window = &mini->mini.frame.window;
    SetWindowPos(window->handle, NULL, point.x, point.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (!window->owner)
        window->owner = bar->window.handle;
    MfcWindow *dock = MfcWindowFromHandle(GetDlgItem(window->handle, frame_id_dock_bar_float));
    if (!dock)
        AfxThrowInvalidArgException();
    MfcDockBarDockControlBar((MfcDockBar *)dock, bar, NULL);
    frame_table(&mini->mini.frame)->recalc_layout(&mini->mini.frame, TRUE);
    if (GetWindowLongW(bar->window.handle, GWL_STYLE) & WS_VISIBLE) {
        ShowWindow(window->handle, SW_SHOWNA);
        UpdateWindow(window->handle);
    }
}

// 顯示或隱藏控制列；浮動控制列依其浮動框架中可見的數量同步顯示或隱藏框架。
void __attribute__((thiscall)) MfcFrameWindowShowControlBar(MfcFrameWindow *frame, MfcWindow *window, BOOL show,
                                                            BOOL delay) {
    (void)frame;
    MfcControlBar *bar = (MfcControlBar *)window;
    if (!bar)
        AfxThrowInvalidArgException();
    MfcFrameWindow *site = MfcControlBarGetDockingFrame(bar);
    if (delay) {
        bar_table(bar)->delay_show(bar, show);
        site->idle_flags |= frame_idle_layout | frame_idle_notify;
    } else {
        SetWindowPos(bar->window.handle, NULL, 0, 0, 0, 0, bar_swp_keep | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        bar_table(bar)->delay_show(bar, show);
        if (show || !MfcControlBarIsFloating(bar))
            frame_table(site)->recalc_layout(site, FALSE);
    }
    if (!MfcControlBarIsFloating(bar))
        return;
    MfcDockBar *dock = bar->dock_bar;
    const int visible = dock ? dock_bar_table(dock)->get_docked_visible_count(dock) : show != 0;
    if (visible == 1 && show) {
        site->show_delay = -1;
        if (delay) {
            site->show_delay = SW_SHOWNA;
            frame_table(site)->recalc_layout(site, FALSE);
        } else {
            ShowWindow(site->window.handle, SW_SHOWNA);
        }
        return;
    }
    if (visible == 0) {
        site->show_delay = -1;
        if (delay)
            site->show_delay = SW_HIDE;
        else
            ShowWindow(site->window.handle, SW_HIDE);
        return;
    }
    if (!delay)
        frame_table(site)->recalc_layout(site, FALSE);
}

MfcControlBarInfo *__attribute__((thiscall)) MfcControlBarInfoConstruct(MfcControlBarInfo *info);

static void dock_info_delete(MfcControlBarInfo *info) {
    if (!info)
        return;
    MfcPlainArrayDestruct(&info->bar_ids);
    free(info);
}

static MfcControlBarInfo *dock_state_info(const MfcDockState *state, INT_PTR index) {
    return ((MfcControlBarInfo *const *)state->bar_infos.data)[index];
}

void __attribute__((thiscall)) MfcFrameWindowGetDockState(const MfcFrameWindow *frame, MfcDockState *state) {
    MfcDockStateClear(state);
    for (MfcListNode *node = frame->control_bars.head; node;) {
        MfcControlBar *bar = node->data;
        node = node->next;
        MfcControlBarInfo *info = MfcControlBarInfoConstruct(MfcOperatorNew(sizeof(MfcControlBarInfo)));
        MfcControlBarGetBarInfo(bar, info);
        MfcDWordArraySetAtGrow(&state->bar_infos, state->bar_infos.size, (DWORD)(UINT_PTR)info);
    }
}

// 先為浮動者建立迷你框架並取回控制列，再套用各列資訊，最後顯示仍有可見控制列的浮動框架。
void __attribute__((thiscall)) MfcFrameWindowSetDockState(MfcFrameWindow *frame, const MfcDockState *state) {
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index) {
        MfcControlBarInfo *info = dock_state_info(state, index);
        if (info->floating) {
            MfcMiniDockFrameWindow *mini =
                MfcFrameWindowCreateFloatingFrame(frame, info->horz ? bar_align_top : bar_align_left);
            MfcWindow *window = &mini->mini.frame.window;
            RECT rect = {info->point_pos.x, info->point_pos.y, info->point_pos.x + 10, info->point_pos.y + 10};
            window->vtable->calc_window_rect(window, &rect, 0);
            SetWindowPos(window->handle, NULL, rect.left, rect.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            info->bar = (MfcControlBar *)MfcWindowFromHandle(GetDlgItem(window->handle, frame_id_dock_bar_float));
        } else {
            info->bar = (MfcControlBar *)MfcFrameWindowGetControlBar(frame, info->bar_id);
            if (info->bar && info->bar->dock_bar && info->bar->dock_bar->floating)
                MfcFrameWindowDockControlBar(frame, info->bar, NULL, NULL);
        }
        if (info->bar)
            info->bar->mru_width = info->mru_width;
    }
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index) {
        MfcControlBarInfo *info = dock_state_info(state, index);
        if (info->bar)
            MfcControlBarSetBarInfo(info->bar, info, frame);
    }
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index) {
        MfcControlBarInfo *info = dock_state_info(state, index);
        MfcDockBar *dock = (MfcDockBar *)info->bar;
        if (!dock || !info->floating || dock_bar_table(dock)->get_docked_visible_count(dock) <= 0)
            continue;
        MfcFrameWindow *parent = MfcWindowGetParentFrame(&dock->bar.window);
        if (!parent)
            AfxThrowInvalidArgException();
        frame_table(parent)->recalc_layout(parent, TRUE);
        ShowWindow(parent->window.handle, SW_SHOWNA);
    }
    frame->idle_flags |= frame_idle_layout | frame_idle_notify;
}

MfcDockState *__attribute__((thiscall)) MfcDockStateConstruct(MfcDockState *state);
void __attribute__((thiscall)) MfcDockStateDestruct(MfcDockState *state);
void __attribute__((thiscall)) MfcDockStateLoadState(MfcDockState *state, LPCWSTR profile);
void __attribute__((thiscall)) MfcDockStateSaveState(MfcDockState *state, LPCWSTR profile);

void __attribute__((thiscall)) MfcFrameWindowLoadBarState(MfcFrameWindow *frame, LPCWSTR profile) {
    MfcDockState state;
    MfcDockStateConstruct(&state);
    MfcDockStateLoadState(&state, profile);
    MfcFrameWindowSetDockState(frame, &state);
    MfcDockStateDestruct(&state);
}

void __attribute__((thiscall)) MfcFrameWindowSaveBarState(const MfcFrameWindow *frame, LPCWSTR profile) {
    MfcDockState state;
    MfcDockStateConstruct(&state);
    MfcFrameWindowGetDockState(frame, &state);
    MfcDockStateSaveState(&state, profile);
    MfcDockStateDestruct(&state);
}

// ---- CControlBarInfo ----

MfcControlBarInfo *__attribute__((thiscall)) MfcControlBarInfoConstruct(MfcControlBarInfo *info) {
    mfc_zero(info, sizeof(*info));
    MfcUIntArrayConstruct(&info->bar_ids);
    info->point_pos.x = info->point_pos.y = -1;
    info->mru_width = dock_info_default_width;
    SetRectEmpty(&info->mru_dock_pos);
    return info;
}

static void dock_ensure_read(MfcArchive *archive, void *buffer, UINT size) {
    if (MfcArchiveRead(archive, buffer, size) != size)
        AfxThrowArchiveException(archive_end_of_file, NULL);
}

void __attribute__((thiscall)) MfcControlBarInfoSerialize(MfcControlBarInfo *info, MfcArchive *archive,
                                                          MfcDockState *state) {
    if (!archive_loading(archive)) {
        archive_store_dword(archive, info->bar_id);
        archive_store_dword(archive, (DWORD)info->visible);
        archive_store_dword(archive, (DWORD)info->floating);
        archive_store_dword(archive, (DWORD)info->horz);
        POINT position = info->point_pos;
        MfcArchiveWrite(archive, &position, sizeof(position));
        if (state->version > 1) {
            archive_store_dword(archive, (DWORD)info->mru_width);
            archive_store_dword(archive, (DWORD)info->docking);
            if (info->docking) {
                archive_store_dword(archive, info->mru_dock_id);
                MfcArchiveWrite(archive, &info->mru_dock_pos, sizeof(info->mru_dock_pos));
                archive_store_dword(archive, info->mru_float_style);
                POINT floating = info->mru_float_pos;
                MfcArchiveWrite(archive, &floating, sizeof(floating));
            }
        }
        archive_store_word(archive, (WORD)info->bar_ids.size);
        if (info->bar_ids.size) {
            if (info->bar_ids.size < 0)
                AfxThrowInvalidArgException();
            MfcArchiveWrite(archive, info->bar_ids.data, (UINT)info->bar_ids.size * 4);
        }
        return;
    }
    info->bar_id = archive_load_dword(archive);
    info->visible = (BOOL)archive_load_dword(archive);
    info->floating = (BOOL)archive_load_dword(archive);
    info->horz = (BOOL)archive_load_dword(archive);
    dock_ensure_read(archive, &info->point_pos, sizeof(info->point_pos));
    if (state->version > 1) {
        MfcDockStateScalePoint(state, &info->point_pos);
        info->mru_width = (int)archive_load_dword(archive);
        info->docking = (BOOL)archive_load_dword(archive);
        if (info->docking) {
            info->mru_dock_id = archive_load_dword(archive);
            dock_ensure_read(archive, &info->mru_dock_pos, sizeof(info->mru_dock_pos));
            MfcDockStateScaleRectPos(state, &info->mru_dock_pos);
            info->mru_float_style = archive_load_dword(archive);
            dock_ensure_read(archive, &info->mru_float_pos, sizeof(info->mru_float_pos));
            MfcDockStateScalePoint(state, &info->mru_float_pos);
        }
    }
    const WORD count = archive_load_word(archive);
    MfcDWordArraySetSize(&info->bar_ids, count, -1);
    if (count) {
        if (info->bar_ids.size <= 0)
            AfxThrowInvalidArgException();
        dock_ensure_read(archive, info->bar_ids.data, (UINT)info->bar_ids.size * 4);
    }
}

static MfcWinApp *dock_profile_app(void) {
    MfcWinApp *app = current_app();
    if (!app)
        AfxThrowInvalidArgException();
    return app;
}

static int dock_profile_int(MfcWinApp *app, LPCWSTR section, LPCWSTR entry, int fallback) {
    return (int)mfc_app_get_profile_int_wide(app, section, entry, fallback);
}

static void dock_write_profile_int(MfcWinApp *app, LPCWSTR section, LPCWSTR entry, int value) {
    mfc_app_write_profile_int_wide(app, section, entry, value);
}

// 浮動位置限制在虛擬螢幕內，且須落在某個顯示器上，否則移回主顯示器左上角。
static void dock_clamp_floating(POINT *point) {
    const int frame_x = GetSystemMetrics(SM_CXFRAME), frame_y = GetSystemMetrics(SM_CYFRAME);
    const int caption = GetSystemMetrics(SM_CYSMCAPTION);
    if (point->x - frame_x < GetSystemMetrics(SM_XVIRTUALSCREEN))
        point->x = GetSystemMetrics(SM_XVIRTUALSCREEN) + frame_x;
    if (frame_x + point->x > GetSystemMetrics(SM_CXVIRTUALSCREEN))
        point->x = GetSystemMetrics(SM_CXVIRTUALSCREEN) - frame_x;
    if (point->y - frame_y - caption < GetSystemMetrics(SM_YVIRTUALSCREEN))
        point->y = GetSystemMetrics(SM_YVIRTUALSCREEN) + caption + frame_y;
    if (point->y + caption + frame_y > GetSystemMetrics(SM_CYVIRTUALSCREEN))
        point->y = GetSystemMetrics(SM_CYVIRTUALSCREEN) - frame_y - caption;
    if (!MonitorFromPoint(*point, MONITOR_DEFAULTTONULL)) {
        point->x = frame_x;
        point->y = caption + frame_y;
    }
}

// 由應用程式設定檔的「<profile>-Bar<n>」區段讀回控制列資訊；回傳是否讀到識別碼。
BOOL __attribute__((thiscall)) MfcControlBarInfoLoadState(MfcControlBarInfo *info, LPCWSTR profile, int index,
                                                          MfcDockState *state) {
    MfcWinApp *app = dock_profile_app();
    WCHAR section[dock_section_size];
    format_wide(section, dock_section_size, dock_section_size - 1, L"%s-Bar%d", profile, index);
    info->bar_id = (UINT)dock_profile_int(app, section, L"BarID", 0);
    info->visible = dock_profile_int(app, section, L"Visible", TRUE);
    info->horz = dock_profile_int(app, section, L"Horz", TRUE);
    info->floating = dock_profile_int(app, section, L"Floating", FALSE);
    const int y = dock_profile_int(app, section, L"YPos", -1);
    const int x = dock_profile_int(app, section, L"XPos", -1);
    info->point_pos.x = x;
    info->point_pos.y = y;
    MfcDockStateScalePoint(state, &info->point_pos);
    if (info->floating)
        dock_clamp_floating(&info->point_pos);
    info->mru_width = dock_profile_int(app, section, L"MRUWidth", dock_info_default_width);
    info->docking = dock_profile_int(app, section, L"Docking", FALSE);
    if (info->docking) {
        info->mru_dock_id = (UINT)dock_profile_int(app, section, L"MRUDockID", 0);
        const int bottom = dock_profile_int(app, section, L"MRUDockBottomPos", 0);
        const int right = dock_profile_int(app, section, L"MRUDockRightPos", 0);
        const int top = dock_profile_int(app, section, L"MRUDockTopPos", 0);
        const int left = dock_profile_int(app, section, L"MRUDockLeftPos", 0);
        SetRect(&info->mru_dock_pos, left, top, right, bottom);
        MfcDockStateScaleRectPos(state, &info->mru_dock_pos);
        info->mru_float_style = (DWORD)dock_profile_int(app, section, L"MRUFloatStyle", 0);
        const int float_y = dock_profile_int(app, section, L"MRUFloatYPos", 0);
        const int float_x = dock_profile_int(app, section, L"MRUFloatXPos", 0);
        info->mru_float_pos.x = float_x;
        info->mru_float_pos.y = float_y;
        MfcDockStateScalePoint(state, &info->mru_float_pos);
    }
    const int count = dock_profile_int(app, section, L"Bars", 0);
    for (int bar = 0; bar < count; ++bar) {
        WCHAR entry[dock_bar_entry_size];
        format_wide(entry, dock_bar_entry_size, dock_bar_entry_size - 1, L"Bar#%d", bar);
        MfcDWordArraySetAtGrow(&info->bar_ids, info->bar_ids.size, (DWORD)dock_profile_int(app, section, entry, 0));
    }
    return info->bar_id != 0;
}

// 先清除整個區段；停駐中、可見且無自訂位置的單一停駐列不必保存。只寫出與預設值不同的項目。
BOOL __attribute__((thiscall)) MfcControlBarInfoSaveState(MfcControlBarInfo *info, LPCWSTR profile, int index) {
    WCHAR section[dock_section_size];
    format_wide(section, dock_section_size, dock_section_size - 1, L"%s-Bar%d", profile, index);
    MfcWinApp *app = dock_profile_app();
    mfc_app_write_profile_string_wide(app, section, NULL, NULL);
    if (info->dock_bar && info->visible && !info->floating && info->point_pos.x == -1 && info->point_pos.y == -1 &&
        info->bar_ids.size <= 1)
        return FALSE;
    dock_write_profile_int(app, section, L"BarID", (int)info->bar_id);
    if (!info->visible)
        dock_write_profile_int(app, section, L"Visible", 0);
    if (info->floating) {
        dock_write_profile_int(app, section, L"Horz", info->horz);
        dock_write_profile_int(app, section, L"Floating", info->floating);
    }
    if (info->point_pos.x != -1)
        dock_write_profile_int(app, section, L"XPos", info->point_pos.x);
    if (info->point_pos.y != -1)
        dock_write_profile_int(app, section, L"YPos", info->point_pos.y);
    if (info->mru_width != dock_info_default_width)
        dock_write_profile_int(app, section, L"MRUWidth", info->mru_width);
    if (info->docking) {
        dock_write_profile_int(app, section, L"Docking", info->docking);
        dock_write_profile_int(app, section, L"MRUDockID", (int)info->mru_dock_id);
        dock_write_profile_int(app, section, L"MRUDockLeftPos", info->mru_dock_pos.left);
        dock_write_profile_int(app, section, L"MRUDockTopPos", info->mru_dock_pos.top);
        dock_write_profile_int(app, section, L"MRUDockRightPos", info->mru_dock_pos.right);
        dock_write_profile_int(app, section, L"MRUDockBottomPos", info->mru_dock_pos.bottom);
        dock_write_profile_int(app, section, L"MRUFloatStyle", (int)info->mru_float_style);
        dock_write_profile_int(app, section, L"MRUFloatXPos", info->mru_float_pos.x);
        dock_write_profile_int(app, section, L"MRUFloatYPos", info->mru_float_pos.y);
    }
    if (info->bar_ids.size > 1) {
        dock_write_profile_int(app, section, L"Bars", (int)info->bar_ids.size);
        for (INT_PTR bar = 0; bar < info->bar_ids.size; ++bar) {
            WCHAR entry[dock_bar_entry_size];
            format_wide(entry, dock_bar_entry_size, dock_bar_entry_size - 1, L"Bar#%d", (int)bar);
            dock_write_profile_int(app, section, entry, (int)((const DWORD *)info->bar_ids.data)[bar]);
        }
    }
    return TRUE;
}

// ---- CDockState ----

static const MfcDockStateVtable dock_state_vtable;

// 記錄目前主螢幕大小，可見範圍為虛擬螢幕扣掉一個圖示與小標題列的空間。
MfcDockState *__attribute__((thiscall)) MfcDockStateConstruct(MfcDockState *state) {
    mfc_zero(state, sizeof(*state));
    state->vtable = &dock_state_vtable;
    MfcPtrArrayConstruct(&state->bar_infos);
    state->version = 2;
    state->device.right = GetSystemMetrics(SM_CXSCREEN);
    state->device.bottom = GetSystemMetrics(SM_CYSCREEN);
    state->clip.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    state->clip.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    state->clip.right = GetSystemMetrics(SM_CXVIRTUALSCREEN) - GetSystemMetrics(SM_CXICON);
    state->clip.bottom =
        GetSystemMetrics(SM_CYVIRTUALSCREEN) - GetSystemMetrics(SM_CYICON) - GetSystemMetrics(SM_CYSMCAPTION);
    return state;
}

void __attribute__((thiscall)) MfcDockStateDestruct(MfcDockState *state) {
    state->vtable = &dock_state_vtable;
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index)
        dock_info_delete(dock_state_info(state, index));
    MfcPlainArrayDestruct(&state->bar_infos);
}

static MfcDockState *__attribute__((thiscall)) delete_dock_state(MfcDockState *state, UINT flags) {
    MfcDockStateDestruct(state);
    if (flags & 1)
        free(state);
    return state;
}

void *__cdecl MfcCDockStateCreateObject(void) {
    MfcDockState *state = MfcOperatorNew(sizeof(*state));
    return state ? MfcDockStateConstruct(state) : NULL;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcDockStateGetRuntimeClass(const MfcDockState *state) {
    (void)state;
    return &mfc_class_CDockState;
}

void __attribute__((thiscall)) MfcDockStateClear(MfcDockState *state) {
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index)
        dock_info_delete(dock_state_info(state, index));
    MfcDWordArraySetSize(&state->bar_infos, 0, -1);
}

SIZE *__attribute__((thiscall)) MfcDockStateGetScreenSize(const MfcDockState *state, SIZE *size) {
    size->cx = state->device.right - state->device.left;
    size->cy = state->device.bottom - state->device.top;
    return size;
}

void __attribute__((thiscall)) MfcDockStateSetScreenSize(MfcDockState *state, const SIZE *size) {
    state->logical = *size;
    state->scaling = state->logical.cx != state->device.right - state->device.left ||
                     state->logical.cy != state->device.bottom - state->device.top;
}

// 依儲存時與目前螢幕的比例換算座標，並限制在可見範圍的右下界內。
void __attribute__((thiscall)) MfcDockStateScalePoint(MfcDockState *state, POINT *point) {
    if (state->scaling) {
        point->x = MulDiv(point->x, state->device.right - state->device.left, state->logical.cx);
        point->y = MulDiv(point->y, state->device.bottom - state->device.top, state->logical.cy);
    }
    if (point->x > state->clip.right)
        point->x = state->clip.right;
    if (point->y > state->clip.bottom)
        point->y = state->clip.bottom;
}

void __attribute__((thiscall)) MfcDockStateScaleRectPos(MfcDockState *state, RECT *rect) {
    if (state->scaling) {
        const int x = MulDiv(rect->left, state->device.right - state->device.left, state->logical.cx) - rect->left;
        const int y = MulDiv(rect->top, state->device.bottom - state->device.top, state->logical.cy) - rect->top;
        OffsetRect(rect, x, y);
    }
    int dx = 0, dy = 0;
    if (rect->left > state->clip.right)
        dx = state->clip.right - rect->left;
    else if (rect->left < state->clip.left)
        dx = state->clip.left - rect->left;
    if (rect->top > state->clip.bottom)
        dy = state->clip.bottom - rect->top;
    else if (rect->top < state->clip.top)
        dy = state->clip.top - rect->top;
    if (dx || dy)
        OffsetRect(rect, dx, dy);
}

// 版本 2 起額外保存螢幕大小與各列的停駐／浮動記憶；讀回後版本一律為 2。
void __attribute__((thiscall)) MfcDockStateSerialize(MfcDockState *state, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        archive_store_dword(archive, state->version);
        if (state->version > 1) {
            SIZE size;
            MfcDockStateGetScreenSize(state, &size);
            MfcArchiveWrite(archive, &size, sizeof(size));
        }
        archive_store_word(archive, (WORD)state->bar_infos.size);
        for (INT_PTR index = 0; index < state->bar_infos.size; ++index)
            MfcControlBarInfoSerialize(dock_state_info(state, index), archive, state);
        return;
    }
    MfcDockStateClear(state);
    state->version = archive_load_dword(archive);
    if (state->version > 1) {
        SIZE size = {0, 0};
        dock_ensure_read(archive, &size, sizeof(size));
        MfcDockStateSetScreenSize(state, &size);
    }
    const WORD count = archive_load_word(archive);
    MfcDWordArraySetSize(&state->bar_infos, count, -1);
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index) {
        MfcControlBarInfo *info = MfcControlBarInfoConstruct(MfcOperatorNew(sizeof(MfcControlBarInfo)));
        ((MfcControlBarInfo **)state->bar_infos.data)[index] = info;
        MfcControlBarInfoSerialize(info, archive, state);
    }
    state->version = 2;
}

void __attribute__((thiscall)) MfcDockStateLoadState(MfcDockState *state, LPCWSTR profile) {
    MfcWinApp *app = dock_profile_app();
    WCHAR section[dock_section_size];
    format_wide(section, dock_section_size, dock_section_size - 1, L"%s-Summary", profile);
    const int count = dock_profile_int(app, section, L"Bars", 0);
    SIZE size;
    size.cx = dock_profile_int(app, section, L"ScreenCX", 0);
    size.cy = dock_profile_int(app, section, L"ScreenCY", 0);
    MfcDockStateSetScreenSize(state, &size);
    MfcDockStateClear(state);
    for (int index = 0; index < count; ++index) {
        MfcControlBarInfo *info = MfcControlBarInfoConstruct(MfcOperatorNew(sizeof(MfcControlBarInfo)));
        MfcDWordArraySetAtGrow(&state->bar_infos, state->bar_infos.size, (DWORD)(UINT_PTR)info);
        MfcControlBarInfoLoadState(info, profile, index, state);
    }
}

void __attribute__((thiscall)) MfcDockStateSaveState(MfcDockState *state, LPCWSTR profile) {
    int saved = 0;
    for (INT_PTR index = 0; index < state->bar_infos.size; ++index)
        if (MfcControlBarInfoSaveState(dock_state_info(state, index), profile, saved))
            ++saved;
    MfcWinApp *app = dock_profile_app();
    WCHAR section[dock_section_size];
    format_wide(section, dock_section_size, dock_section_size - 1, L"%s-Summary", profile);
    dock_write_profile_int(app, section, L"Bars", saved);
    SIZE size;
    MfcDockStateGetScreenSize(state, &size);
    dock_write_profile_int(app, section, L"ScreenCX", size.cx);
    dock_write_profile_int(app, section, L"ScreenCY", size.cy);
}

static const MfcDockStateVtable dock_state_vtable = {
    .runtime_class = MfcDockStateGetRuntimeClass, .destroy = delete_dock_state, .serialize = MfcDockStateSerialize,
};
