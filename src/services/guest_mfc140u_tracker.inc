// ---- CRectTracker：矩形追蹤器（框線、陰影、調整大小握把、命中測試、游標與拖曳追蹤迴圈） ----
// 追蹤器不是 CObject；虛擬表依 x86 MFC 14 排列：DrawTrackerRect、AdjustRect、OnChangedRect、GetHandleMask、
// 刪除解構、GetHandleSize。共用的陰影筆刷、點線筆、游標與握把大小由第一次建構時建立並在 DLL 卸載時釋放。

enum {
    tracker_solid_line = 1, tracker_dotted_line = 2, tracker_hatched_border = 4, tracker_resize_inside = 8,
    tracker_resize_outside = 16, tracker_hatch_inside = 32,
    tracker_lines = tracker_solid_line | tracker_dotted_line,
    tracker_resize = tracker_resize_inside | tracker_resize_outside,
    tracker_hit_nothing = -1, tracker_hit_bottom_right = 2, tracker_hit_middle = 8, tracker_handle_count = 8,
    // 游標表多一格：在陰影外框上（非內部）拖曳整體時改用四向移動游標。
    tracker_cursor_count = 10, tracker_cursor_border_move = 9,
    // AFX_IDC_TRACKNWSE～AFX_IDC_MOVE4WAY。
    tracker_cursor_nwse = 0x7907, tracker_cursor_nesw = 0x7908, tracker_cursor_ns = 0x7909, tracker_cursor_we = 0x790a,
    tracker_cursor_4way = 0x790b, tracker_cursor_move = 0x790c,
    tracker_default_handle_size = 4,
    mfc_lock_rect_tracker = 5,
    // PatBlt 的 Pn（反相圖樣）光柵運算，用於陰影外框。
    tracker_rop_pattern_not = 0x000f0001,
};

typedef struct MfcRectTracker MfcRectTracker;

typedef struct MfcRectTrackerVtable {
    void (__attribute__((thiscall)) *draw_tracker_rect)(MfcRectTracker *, const RECT *, MfcWindow *, MfcDC *, MfcWindow *);
    void (__attribute__((thiscall)) *adjust_rect)(MfcRectTracker *, int, RECT *);
    void (__attribute__((thiscall)) *on_changed_rect)(MfcRectTracker *, const RECT *);
    UINT (__attribute__((thiscall)) *get_handle_mask)(const MfcRectTracker *);
    MfcRectTracker *(__attribute__((thiscall)) *destroy)(MfcRectTracker *, UINT);
    int (__attribute__((thiscall)) *get_handle_size)(const MfcRectTracker *, const RECT *);
} MfcRectTrackerVtable;

// CRectTracker（x86 72 位元組）。
struct MfcRectTracker {
    const MfcRectTrackerVtable *vtable;
    UINT style;
    RECT rect;
    SIZE min_size;
    int handle_size;
    BOOL allow_invert;
    RECT last_rect;
    SIZE last_size;
    BOOL erase, final_erase;
};

_Static_assert(sizeof(MfcRectTracker) == 72 && offsetof(MfcRectTracker, min_size) == 24 &&
               offsetof(MfcRectTracker, allow_invert) == 36 && offsetof(MfcRectTracker, last_rect) == 40 &&
               offsetof(MfcRectTracker, erase) == 64 && sizeof(MfcRectTrackerVtable) == 24, "x86 CRectTracker");

// 每個握把：位置取自正規化矩形的哪一邊（位元組位移）、是否置中、握把自身往內偏移的倍數，以及寬或高
// 為負（矩形反轉）時對應的另一個握把。
typedef struct TrackerHandleInfo {
    int offset_x, offset_y, center_x, center_y, handle_x, handle_y, invert_x, invert_y;
} TrackerHandleInfo;

enum { tracker_left = offsetof(RECT, left), tracker_top = offsetof(RECT, top), tracker_right = offsetof(RECT, right),
       tracker_bottom = offsetof(RECT, bottom) };

static const TrackerHandleInfo tracker_handles[tracker_handle_count] = {
    {tracker_left, tracker_top, 0, 0, 0, 0, 1, 3},     // 左上
    {tracker_right, tracker_top, 0, 0, -1, 0, 0, 2},   // 右上
    {tracker_right, tracker_bottom, 0, 0, -1, -1, 3, 1}, // 右下
    {tracker_left, tracker_bottom, 0, 0, 0, -1, 2, 0}, // 左下
    {tracker_left, tracker_top, 1, 0, 0, 0, 4, 6},     // 上
    {tracker_right, tracker_top, 0, 1, -1, 0, 7, 5},   // 右
    {tracker_left, tracker_bottom, 1, 0, 0, -1, 6, 4}, // 下
    {tracker_left, tracker_top, 0, 1, 0, 0, 5, 7},     // 左
};

// 被拖曳的一邊在最小尺寸限制下要對齊的另一邊與方向（依 left、top、right、bottom 次序）。
typedef struct TrackerEdgeInfo { int opposite, sign; } TrackerEdgeInfo;
static const TrackerEdgeInfo tracker_edges[4] = {
    {tracker_right, 1}, {tracker_bottom, 1}, {tracker_left, -1}, {tracker_top, -1},
};

static HBRUSH tracker_hatch_brush;
static HPEN tracker_dotted_pen;
static HCURSOR tracker_cursors[tracker_cursor_count];
static int tracker_shared_handle_size;
static BOOL tracker_initialized;

static const MfcRectTrackerVtable rect_tracker_vtable;

static int *tracker_edge(RECT *rect, int offset) { return (int *)((BYTE *)rect + offset); }
static int tracker_edge_value(const RECT *rect, int offset) { return *(const int *)((const BYTE *)rect + offset); }

static RECT tracker_normalized(const RECT *source) {
    RECT rect = *source;
    if (rect.left > rect.right) {
        const LONG swap = rect.left;
        rect.left = rect.right;
        rect.right = swap;
    }
    if (rect.top > rect.bottom) {
        const LONG swap = rect.top;
        rect.top = rect.bottom;
        rect.bottom = swap;
    }
    return rect;
}

static int tracker_abs(int value) { return value < 0 ? -value : value; }

// 行程卸載本 DLL 時釋放共用 GDI 物件（游標屬於資源模組，不需釋放）。
static void tracker_detach(void) {
    AfxDeleteObject((HGDIOBJ *)&tracker_hatch_brush);
    AfxDeleteObject((HGDIOBJ *)&tracker_dotted_pen);
}

void __cdecl AfxTrackerTerm(void) { tracker_detach(); }

// 第一次使用時建立 50% 陰影筆刷（8×8 交錯點陣）、黑色點線筆與追蹤游標，並讀取系統的就地框線寬度。
static void tracker_shared_init(void) {
    AfxLockGlobals(mfc_lock_rect_tracker);
    if (!tracker_initialized) {
        BOOL ok = TRUE;
        if (!tracker_hatch_brush) {
            WORD pattern[8];
            for (int row = 0; row < 4; ++row) {
                pattern[row] = (WORD)(0x1111 << row);
                pattern[row + 4] = pattern[row];
            }
            HBITMAP bitmap = CreateBitmap(8, 8, 1, 1, pattern);
            if (bitmap) {
                tracker_hatch_brush = CreatePatternBrush(bitmap);
                DeleteObject(bitmap);
            }
            ok = tracker_hatch_brush != NULL;
        }
        if (ok && !tracker_dotted_pen)
            ok = (tracker_dotted_pen = CreatePen(PS_DOT, 0, RGB(0, 0, 0))) != NULL;
        if (!ok) {
            AfxUnlockGlobals(mfc_lock_rect_tracker);
            AfxThrowResourceException();
        }
        const HINSTANCE resources = AfxFindResourceHandle(MAKEINTRESOURCEW(tracker_cursor_4way), (LPCWSTR)RT_GROUP_CURSOR);
        const HCURSOR nwse = LoadCursorW(resources, MAKEINTRESOURCEW(tracker_cursor_nwse));
        const HCURSOR nesw = LoadCursorW(resources, MAKEINTRESOURCEW(tracker_cursor_nesw));
        const HCURSOR ns = LoadCursorW(resources, MAKEINTRESOURCEW(tracker_cursor_ns));
        const HCURSOR we = LoadCursorW(resources, MAKEINTRESOURCEW(tracker_cursor_we));
        const HCURSOR cursors[tracker_cursor_count] = {
            nwse, nesw, nwse, nesw, ns, we, ns, we,
            LoadCursorW(resources, MAKEINTRESOURCEW(tracker_cursor_4way)),
            LoadCursorW(resources, MAKEINTRESOURCEW(tracker_cursor_move)),
        };
        memcpy(tracker_cursors, cursors, sizeof(cursors));
        tracker_shared_handle_size = (int)GetProfileIntW(L"windows", L"oleinplaceborderwidth", tracker_default_handle_size);
        tracker_initialized = TRUE;
    }
    AfxUnlockGlobals(mfc_lock_rect_tracker);
}

void __attribute__((thiscall)) MfcRectTrackerConstruct0(MfcRectTracker *tracker) {
    tracker_shared_init();
    tracker->handle_size = tracker_shared_handle_size;
    tracker->min_size.cx = tracker->min_size.cy = tracker_shared_handle_size * 2;
    tracker->style = 0;
    SetRectEmpty(&tracker->last_rect);
    tracker->last_size.cx = tracker->last_size.cy = 0;
    tracker->erase = tracker->final_erase = FALSE;
}

MfcRectTracker *__attribute__((thiscall)) MfcRectTrackerConstruct(MfcRectTracker *tracker, const RECT *rect, UINT style) {
    memset(tracker, 0, sizeof(*tracker));
    tracker->vtable = &rect_tracker_vtable;
    MfcRectTrackerConstruct0(tracker);
    CopyRect(&tracker->rect, rect);
    tracker->style = style;
    return tracker;
}

void __attribute__((thiscall)) MfcRectTrackerDestruct(MfcRectTracker *tracker) { tracker->vtable = &rect_tracker_vtable; }

static MfcRectTracker *__attribute__((thiscall)) rect_tracker_delete(MfcRectTracker *tracker, UINT flags) {
    return object_delete(tracker, flags, (MfcObjectDestructor)MfcRectTrackerDestruct, sizeof(*tracker));
}

// ---- 握把幾何 ----

// 握把大小：外側握把固定使用 m_nHandleSize；內側握把在矩形太小時縮為較短邊的一半。
int __attribute__((thiscall)) MfcRectTrackerGetHandleSize(const MfcRectTracker *tracker, const RECT *rect) {
    if (!rect)
        rect = &tracker->rect;
    int size = tracker->handle_size;
    if (!(tracker->style & tracker_resize_outside)) {
        const int width = rect->right - rect->left, height = rect->bottom - rect->top;
        const int shorter = tracker_abs(tracker_abs(width) < tracker_abs(height) ? width : height);
        if (size * 2 > shorter)
            size = shorter / 2;
    }
    return size;
}

// 四個角的握把總是存在；寬或高扣掉三個握把後仍大於 4 像素時才加上該方向的兩個邊中點握把。
UINT __attribute__((thiscall)) MfcRectTrackerGetHandleMask(const MfcRectTracker *tracker) {
    const int reserve = tracker->handle_size * 3;
    UINT mask = 0x0f;
    if (tracker_abs(tracker->rect.right - tracker->rect.left) - reserve > 4)
        mask |= 0x50;
    if (tracker_abs(tracker->rect.bottom - tracker->rect.top) - reserve > 4)
        mask |= 0xa0;
    return mask;
}

// 含框線、外側握把與陰影外框的完整範圍。
void __attribute__((thiscall)) MfcRectTrackerGetTrueRect(const MfcRectTracker *tracker, RECT *true_rect) {
    RECT rect = tracker_normalized(&tracker->rect);
    int inflate = 0;
    if (tracker->style & (tracker_resize_outside | tracker_hatched_border))
        inflate = tracker->vtable->get_handle_size(tracker, NULL) - 1;
    if (tracker->style & tracker_lines)
        ++inflate;
    InflateRect(&rect, inflate, inflate);
    *true_rect = rect;
}

// 矩形寬或高為負時，把握把換成實際顯示位置上的那一個（中間與未命中不變）。
int __attribute__((thiscall)) MfcRectTrackerNormalizeHit(const MfcRectTracker *tracker, int handle) {
    if (handle < tracker_hit_nothing || handle > tracker_hit_middle)
        AfxThrowInvalidArgException();
    if (handle == tracker_hit_middle || handle == tracker_hit_nothing)
        return handle;
    if (tracker->rect.right - tracker->rect.left < 0) {
        handle = tracker_handles[handle].invert_x;
        if (handle < 0 || handle >= tracker_handle_count)
            AfxThrowInvalidArgException();
    }
    if (tracker->rect.bottom - tracker->rect.top < 0)
        handle = tracker_handles[handle].invert_y;
    return handle;
}

void __attribute__((thiscall)) MfcRectTrackerGetHandleRect(const MfcRectTracker *tracker, int handle, RECT *handle_rect) {
    RECT rect = tracker_normalized(&tracker->rect);
    if (tracker->style & tracker_lines)
        InflateRect(&rect, 1, 1);
    handle = MfcRectTrackerNormalizeHit(tracker, handle);
    const int size = tracker->vtable->get_handle_size(tracker, NULL);
    if (tracker->style & tracker_resize_outside)
        InflateRect(&rect, size - 1, size - 1);
    const TrackerHandleInfo *info = &tracker_handles[handle];
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    const int left = tracker_edge_value(&rect, info->offset_x) + info->center_x * (width - size) / 2 + info->handle_x * size;
    const int top = tracker_edge_value(&rect, info->offset_y) + info->center_y * (height - size) / 2 + info->handle_y * size;
    SetRect(handle_rect, left, top, left + size, top + size);
}

// 拖曳握把時要改的邊（不改的方向回傳 NULL）與起點座標；拖曳中間時移動左上角，不改的方向以中心為準。
void __attribute__((thiscall)) MfcRectTrackerGetModifyPointers(MfcRectTracker *tracker, int handle, int **edge_x,
                                                              int **edge_y, int *start_x, int *start_y) {
    if (handle < 0 || handle > tracker_hit_middle)
        AfxThrowInvalidArgException();
    if (handle == tracker_hit_middle)
        handle = 0;
    const TrackerHandleInfo *info = &tracker_handles[handle];
    *edge_x = NULL;
    *edge_y = NULL;
    if (info->invert_x != handle) {
        *edge_x = tracker_edge(&tracker->rect, info->offset_x);
        if (start_x)
            *start_x = **edge_x;
    } else if (start_x) {
        *start_x = tracker->rect.left + tracker_abs(tracker->rect.right - tracker->rect.left) / 2;
    }
    if (info->invert_y != handle) {
        *edge_y = tracker_edge(&tracker->rect, info->offset_y);
        if (start_y)
            *start_y = **edge_y;
    } else if (start_y) {
        *start_y = tracker->rect.top + tracker_abs(tracker->rect.bottom - tracker->rect.top) / 2;
    }
}

// 套用最小尺寸：被拖曳的邊離另一邊不足 m_sizeMin 時，依目前方向（允許反轉時保留正負號）推到最小距離。
static void tracker_enforce_minimum(MfcRectTracker *tracker, int *edge, int extent, int minimum) {
    const int magnitude = tracker->allow_invert ? tracker_abs(extent) : extent;
    if (!edge || magnitude >= minimum)
        return;
    const int direction = magnitude ? extent / magnitude : 1;
    const INT_PTR index = ((BYTE *)edge - (BYTE *)&tracker->rect) / (INT_PTR)sizeof(LONG);
    if (index < 0 || index >= 4)
        AfxThrowInvalidArgException();
    const TrackerEdgeInfo *info = &tracker_edges[index];
    *edge = tracker_edge_value(&tracker->rect, info->opposite) - info->sign * minimum * direction;
}

void __attribute__((thiscall)) MfcRectTrackerAdjustRect(MfcRectTracker *tracker, int handle, RECT *rect) {
    (void)rect;
    if (handle == tracker_hit_middle)
        return;
    int *edge_x, *edge_y;
    MfcRectTrackerGetModifyPointers(tracker, handle, &edge_x, &edge_y, NULL, NULL);
    tracker_enforce_minimum(tracker, edge_x, tracker->rect.right - tracker->rect.left, tracker->min_size.cx);
    tracker_enforce_minimum(tracker, edge_y, tracker->rect.bottom - tracker->rect.top, tracker->min_size.cy);
}

static void __attribute__((thiscall)) rect_tracker_on_changed_rect(MfcRectTracker *tracker, const RECT *old) {
    (void)tracker;
    (void)old;
}

// ---- 命中測試與游標 ----

int __attribute__((thiscall)) MfcRectTrackerHitTestHandles(const MfcRectTracker *tracker, POINT point) {
    const UINT mask = tracker->vtable->get_handle_mask(tracker);
    RECT rect;
    MfcRectTrackerGetTrueRect(tracker, &rect);
    if (!PtInRect(&rect, point))
        return tracker_hit_nothing;
    for (int handle = 0; handle < tracker_handle_count; ++handle) {
        if (!(mask & (1u << handle)))
            continue;
        MfcRectTrackerGetHandleRect(tracker, handle, &rect);
        if (PtInRect(&rect, point))
            return handle;
    }
    // 沒有陰影外框時，落在握把之間但在框線外的點不算命中（框線本身各外擴一個像素）。
    if (!(tracker->style & tracker_hatched_border)) {
        rect = tracker_normalized(&tracker->rect);
        InflateRect(&rect, 1, 1);
        if (!PtInRect(&rect, point))
            return tracker_hit_nothing;
    }
    return tracker_hit_middle;
}

int __attribute__((thiscall)) MfcRectTrackerHitTest(const MfcRectTracker *tracker, POINT point) {
    RECT rect;
    MfcRectTrackerGetTrueRect(tracker, &rect);
    if (!PtInRect(&rect, point))
        return tracker_hit_nothing;
    return (tracker->style & tracker_resize) ? MfcRectTrackerHitTestHandles(tracker, point) : tracker_hit_middle;
}

// 只處理工作區的 WM_SETCURSOR：游標位置換成視窗座標後依握把設定對應游標；陰影外框上用移動游標。
BOOL __attribute__((thiscall)) MfcRectTrackerSetCursor(const MfcRectTracker *tracker, MfcWindow *window, UINT hit_test) {
    if (hit_test != HTCLIENT)
        return FALSE;
    POINT point = {0, 0};
    GetCursorPos(&point);
    ScreenToClient(window->handle, &point);
    int handle = MfcRectTrackerHitTestHandles(tracker, point);
    if (handle < 0)
        return FALSE;
    handle = MfcRectTrackerNormalizeHit(tracker, handle);
    if (handle == tracker_hit_middle) {
        if (!PtInRect(&tracker->rect, point) && (tracker->style & tracker_hatched_border))
            handle = tracker_cursor_border_move;
    } else if ((UINT)handle >= tracker_cursor_count) {
        AfxThrowInvalidArgException();
    }
    SetCursor(tracker_cursors[handle]);
    return TRUE;
}

// ---- 繪製 ----

void __attribute__((thiscall)) MfcRectTrackerDraw(const MfcRectTracker *tracker, MfcDC *dc) {
    const MfcDCVtable *methods = dc->vtable;
    POINT origin;
    methods->save_dc(dc);
    methods->set_map_mode(dc, MM_TEXT);
    methods->set_viewport_org(dc, &origin, 0, 0);
    MfcDCSetWindowOrg(dc, &origin, 0, 0);
    RECT rect = tracker_normalized(&tracker->rect);
    MfcGdiObject *old_pen = NULL, *old_brush = NULL;
    const UINT style = tracker->style;
    if (style & tracker_lines) {
        old_pen = (style & tracker_dotted_line) ? MfcDCSelectObject(dc, MfcGdiObjectFromHandle(tracker_dotted_pen))
                                                : methods->select_stock_object(dc, BLACK_PEN);
        old_brush = methods->select_stock_object(dc, NULL_BRUSH);
        const int old_rop = MfcDCSetROP2(dc, R2_COPYPEN);
        InflateRect(&rect, 1, 1);
        Rectangle(dc->handle, rect.left, rect.top, rect.right, rect.bottom);
        MfcDCSetROP2(dc, old_rop);
    }
    if (style & (tracker_hatch_inside | tracker_hatched_border))
        UnrealizeObject(tracker_hatch_brush);
    if (style & tracker_hatch_inside) {
        MfcGdiObject *pen = methods->select_stock_object(dc, NULL_PEN);
        if (!old_pen)
            old_pen = pen;
        MfcGdiObject *brush = MfcDCSelectObject(dc, MfcGdiObjectFromHandle(tracker_hatch_brush));
        if (!old_brush)
            old_brush = brush;
        MfcDCSetBkMode(dc, TRANSPARENT);
        const int old_rop = MfcDCSetROP2(dc, R2_MASKNOTPEN);
        Rectangle(dc->handle, rect.left + 1, rect.top + 1, rect.right, rect.bottom);
        MfcDCSetROP2(dc, old_rop);
    }
    if (style & tracker_hatched_border) {
        MfcGdiObject *brush = MfcDCSelectObject(dc, MfcGdiObjectFromHandle(tracker_hatch_brush));
        if (!old_brush)
            old_brush = brush;
        MfcDCSetBkMode(dc, OPAQUE);
        RECT outer = {0, 0, 0, 0};
        MfcRectTrackerGetTrueRect(tracker, &outer);
        const int outer_width = outer.right - outer.left, height = rect.bottom - rect.top;
        PatBlt(dc->handle, outer.left, outer.top, outer_width, rect.top - outer.top, tracker_rop_pattern_not);
        PatBlt(dc->handle, outer.left, rect.bottom, outer_width, outer.bottom - rect.bottom, tracker_rop_pattern_not);
        PatBlt(dc->handle, outer.left, rect.top, rect.left - outer.left, height, tracker_rop_pattern_not);
        PatBlt(dc->handle, rect.right, rect.top, outer.right - rect.right, height, tracker_rop_pattern_not);
    }
    if (style & tracker_resize) {
        const UINT mask = tracker->vtable->get_handle_mask(tracker);
        for (int handle = 0; handle < tracker_handle_count; ++handle) {
            if (!(mask & (1u << handle)))
                continue;
            MfcRectTrackerGetHandleRect(tracker, handle, &rect);
            MfcDCFillSolidRect(dc, &rect, RGB(0, 0, 0));
        }
    }
    if (old_pen)
        MfcDCSelectObject(dc, old_pen);
    if (old_brush)
        MfcDCSelectObject(dc, old_brush);
    methods->restore_dc(dc, -1);
}

// 追蹤期間的拖曳框：以 DrawDragRect 擦掉上一次、畫出這一次；最後一次擦除時尺寸為 0（只擦不畫）。
void __attribute__((thiscall)) MfcRectTrackerDrawTrackerRect(MfcRectTracker *tracker, const RECT *source,
                                                            MfcWindow *clip_to, MfcDC *dc, MfcWindow *window) {
    RECT rect = tracker_normalized(source);
    if (clip_to) {
        MfcWindowClientToScreenRect(window, &rect);
        MfcWindowScreenToClientRect(clip_to, &rect);
    }
    SIZE size = {0, 0};
    if (!tracker->final_erase) {
        if (tracker->style & tracker_hatched_border) {
            int border = tracker->vtable->get_handle_size(tracker, &rect) - 1;
            if (border < 1)
                border = 1;
            size.cx = size.cy = border;
            InflateRect(&rect, border, border);
        } else {
            size.cx = size.cy = 1;
        }
    }
    if (tracker->final_erase || !tracker->erase)
        MfcDCDrawDragRect(dc, &rect, size, &tracker->last_rect, tracker->last_size, NULL, NULL);
    tracker->last_rect = rect;
    tracker->last_size = size;
}

// ---- 追蹤迴圈 ----

// 擷取滑鼠，在本執行緒訊息迴圈中跟隨移動調整矩形；左鍵放開結束，右鍵或 Esc 取消並還原。
// 回傳矩形是否改變。
BOOL __attribute__((thiscall)) MfcRectTrackerTrackHandle(MfcRectTracker *tracker, int handle, MfcWindow *window,
                                                        POINT point, MfcWindow *clip_to) {
    if (GetCapture())
        return FALSE;
    AfxLockTempMaps();
    const int width = tracker->rect.right - tracker->rect.left, height = tracker->rect.bottom - tracker->rect.top;
    SetCapture(window->handle);
    UpdateWindow(window->handle);
    if (clip_to)
        UpdateWindow(clip_to->handle);
    const RECT saved = tracker->rect;
    int *edge_x, *edge_y, offset_x, offset_y;
    MfcRectTrackerGetModifyPointers(tracker, handle, &edge_x, &edge_y, &offset_x, &offset_y);
    offset_x = point.x - offset_x;
    offset_y = point.y - offset_y;
    MfcDC *draw = MfcDCFromHandle(clip_to ? GetDCEx(clip_to->handle, NULL, DCX_CACHE) : GetDC(window->handle));
    if (!draw)
        AfxThrowInvalidArgException();
    RECT old = {0, 0, 0, 0};
    BOOL moved = FALSE;
    for (;;) {
        MSG message;
        GetMessageW(&message, NULL, 0, 0);
        if (MfcWindowFromHandle(GetCapture()) != window)
            break;
        switch (message.message) {
        case WM_MOUSEMOVE:
        case WM_LBUTTONUP:
            old = tracker->rect;
            if (edge_x)
                *edge_x = (short)LOWORD(message.lParam) - offset_x;
            if (edge_y)
                *edge_y = (short)HIWORD(message.lParam) - offset_y;
            if (handle == tracker_hit_middle) {
                tracker->rect.right = tracker->rect.left + width;
                tracker->rect.bottom = tracker->rect.top + height;
            }
            tracker->vtable->adjust_rect(tracker, handle, &tracker->rect);
            tracker->final_erase = message.message == WM_LBUTTONUP;
            if (!EqualRect(&old, &tracker->rect) || tracker->final_erase) {
                if (moved) {
                    tracker->erase = TRUE;
                    tracker->vtable->draw_tracker_rect(tracker, &old, clip_to, draw, window);
                }
                tracker->vtable->on_changed_rect(tracker, &old);
                if (message.message != WM_LBUTTONUP)
                    moved = TRUE;
            }
            if (tracker->final_erase)
                goto done;
            if (!EqualRect(&old, &tracker->rect)) {
                tracker->erase = FALSE;
                tracker->vtable->draw_tracker_rect(tracker, &tracker->rect, clip_to, draw, window);
            }
            continue;
        case WM_KEYDOWN:
            if (message.wParam != VK_ESCAPE)
                continue;
            __attribute__((fallthrough));
        case WM_RBUTTONDOWN:
            // 取消：擦掉畫面上的拖曳框並還原原矩形。
            if (moved) {
                tracker->erase = tracker->final_erase = TRUE;
                tracker->vtable->draw_tracker_rect(tracker, &tracker->rect, clip_to, draw, window);
            }
            tracker->rect = saved;
            goto done;
        default:
            DispatchMessageW(&message);
            continue;
        }
    }
done:
    ReleaseDC(clip_to ? clip_to->handle : window->handle, draw->handle);
    ReleaseCapture();
    AfxUnlockTempMaps(FALSE);
    if (!moved)
        tracker->rect = saved;
    tracker->final_erase = tracker->erase = FALSE;
    return !EqualRect(&saved, &tracker->rect);
}

BOOL __attribute__((thiscall)) MfcRectTrackerTrack(MfcRectTracker *tracker, MfcWindow *window, POINT point,
                                                  BOOL allow_invert, MfcWindow *clip_to) {
    const int handle = MfcRectTrackerHitTestHandles(tracker, point);
    if (handle < 0)
        return FALSE;
    tracker->allow_invert = allow_invert;
    return MfcRectTrackerTrackHandle(tracker, handle, window, point, clip_to);
}

// 橡皮筋選取：從點擊位置的空矩形開始拖曳右下角。
BOOL __attribute__((thiscall)) MfcRectTrackerTrackRubberBand(MfcRectTracker *tracker, MfcWindow *window, POINT point,
                                                            BOOL allow_invert) {
    tracker->allow_invert = allow_invert;
    SetRect(&tracker->rect, point.x, point.y, point.x, point.y);
    return MfcRectTrackerTrackHandle(tracker, tracker_hit_bottom_right, window, point, NULL);
}

static const MfcRectTrackerVtable rect_tracker_vtable = {
    .draw_tracker_rect = MfcRectTrackerDrawTrackerRect, .adjust_rect = MfcRectTrackerAdjustRect,
    .on_changed_rect = rect_tracker_on_changed_rect, .get_handle_mask = MfcRectTrackerGetHandleMask,
    .destroy = rect_tracker_delete, .get_handle_size = MfcRectTrackerGetHandleSize,
};
