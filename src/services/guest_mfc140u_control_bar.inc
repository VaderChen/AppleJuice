// ---- CControlBar／CDockBar：控制列基底（版面、延遲顯示、框線與把手繪製、狀態列提示）與框架的停駐列 ----

enum {
    bar_floating = 0x1, bar_size_fixed = 0x2, bar_size_dynamic = 0x4, bar_tooltips = 0x10, bar_flyby = 0x20,
    bar_float_multi = 0x40, bar_border_3d = 0x80, bar_border_left = 0x100, bar_border_top = 0x200,
    bar_border_right = 0x400, bar_border_bottom = 0x800, bar_border_any = 0xf00, bar_align_left = 0x1000,
    bar_align_top = 0x2000, bar_align_right = 0x4000, bar_align_bottom = 0x8000, bar_align_any = 0xf000,
    bar_orient_horz = 0xa000, bar_orient_vert = 0x5000, bar_gripper = 0x400000, bar_all_styles = 0x40ffff,
    bar_state_delay_hide = 1, bar_state_delay_show = 2, bar_state_delay_any = 3, bar_state_status_set = 8,
    bar_timer_wait = 0xec09, bar_timer_check = 0xec0a, bar_wait_delay = 300, bar_check_delay = 200,
    bar_lm_stretch = 1, bar_lm_horz = 2, bar_lm_mru_width = 4, bar_lm_horz_dock = 8, bar_lm_vert_dock = 0x10,
    bar_lm_commit = 0x40,
    bar_wm_size_parent = 0x361, bar_wm_idle_update_cmd_ui = 0x363, bar_wm_initial_update = 0x364,
    bar_wm_help_hit_test = 0x366,
    bar_default_extent = 0x7fff, bar_gripper_extent = 7, bar_mini_four_thick_frame = 0x800,
    bar_rebar_gripper = 1, bar_rebar_gripper_vert = 2, bar_rebar_background = 6,
    bar_register_control_bar = 0x2, bar_swp_keep = SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
};

typedef struct MfcControlBar MfcControlBar;
typedef struct MfcDockBar MfcDockBar;
typedef struct MfcDockContext MfcDockContext;

// CControlBar（x86 MFC 14，sizeof 200）：CWnd 之後的就地擁有者、框線、元素陣列、ReBar 主題、延遲顯示旗標與停駐資訊。
struct MfcControlBar {
    MfcWindow window;
    MfcWindow *in_place_owner;
    BOOL auto_delete;
    int left_border, right_border, top_border, bottom_border;
    int default_gap, mru_width, count;
    void *data;
    HTHEME rebar_theme;
    UINT state_flags;
    DWORD bar_style, dock_style;
    MfcFrameWindow *dock_site;
    MfcDockBar *dock_bar;
    MfcDockContext *dock_context;
    DWORD control_style;
};

// CDockBar（sizeof 248）：停駐的控制列與列尾 NULL、或以控制項識別碼表示的保留位置。
struct MfcDockBar {
    MfcControlBar bar;
    BOOL floating;
    MfcArray bars;
    BOOL layout_query;
    RECT layout_rect;
    void *reserved;
};

typedef struct MfcDockContextVtable {
    void (__attribute__((thiscall)) *start_drag)(MfcDockContext *, POINT);
    void (__attribute__((thiscall)) *start_resize)(MfcDockContext *, int, POINT);
    void (__attribute__((thiscall)) *toggle_docking)(MfcDockContext *);
    MfcDockContext *(__attribute__((thiscall)) *destroy)(MfcDockContext *, UINT);
} MfcDockContextVtable;

// CDockContext（sizeof 0xb0）：拖曳／調整大小時的追蹤矩形、停駐目標與最近一次停駐／浮動位置。
struct MfcDockContext {
    const MfcDockContextVtable *vtable;
    POINT last_point;
    RECT last_rect;
    SIZE last_size;
    BOOL dither_last;
    RECT drag_horz, drag_vert, frame_drag_horz, frame_drag_vert;
    MfcControlBar *bar;
    MfcFrameWindow *dock_site;
    DWORD dock_style, over_dock_style, style;
    BOOL flip, force_frame;
    MfcDC *dc;
    BOOL dragging;
    int hit_test;
    UINT mru_dock_id;
    RECT mru_dock_pos;
    DWORD mru_float_style;
    POINT mru_float_pos;
};

// CControlBarInfo（sizeof 0x5c）：儲存／還原停駐狀態用的單一控制列資訊。
typedef struct MfcControlBarInfo {
    UINT bar_id;
    BOOL visible, floating, horz, dock_bar;
    POINT point_pos;
    int mru_width;
    BOOL docking;
    UINT mru_dock_id;
    RECT mru_dock_pos;
    DWORD mru_float_style;
    POINT mru_float_pos;
    MfcArray bar_ids;
    MfcControlBar *bar;
} MfcControlBarInfo;

typedef struct MfcControlBarVtable {
    MfcWindowVtable window;
    SIZE *(__attribute__((thiscall)) *calc_fixed_layout)(MfcControlBar *, SIZE *, BOOL, BOOL);
    SIZE *(__attribute__((thiscall)) *calc_dynamic_layout)(MfcControlBar *, SIZE *, int, DWORD);
    void (__attribute__((thiscall)) *on_update_cmd_ui)(MfcControlBar *, MfcFrameWindow *, BOOL);
    void (__attribute__((thiscall)) *calc_inside_rect)(const MfcControlBar *, RECT *, BOOL);
    void (__attribute__((thiscall)) *do_paint)(MfcControlBar *, MfcDC *);
    void (__attribute__((thiscall)) *draw_borders)(MfcControlBar *, MfcDC *, RECT *);
    void (__attribute__((thiscall)) *draw_gripper)(MfcControlBar *, MfcDC *, const RECT *);
    void (__attribute__((thiscall)) *draw_nc_gripper)(MfcControlBar *, MfcDC *, const RECT *);
    BOOL (__attribute__((thiscall)) *draw_themed_gripper)(MfcControlBar *, MfcDC *, const RECT *, BOOL);
    BOOL (__attribute__((thiscall)) *draw_non_themed_gripper)(MfcControlBar *, MfcDC *, const RECT *);
    void (__attribute__((thiscall)) *delay_show)(MfcControlBar *, BOOL);
    BOOL (__attribute__((thiscall)) *is_visible)(const MfcControlBar *);
    DWORD (__attribute__((thiscall)) *recalc_delay_show)(MfcControlBar *, MfcSizeParent *);
    BOOL (__attribute__((thiscall)) *is_dock_bar)(const MfcControlBar *);
    void (__attribute__((thiscall)) *on_bar_style_change)(MfcControlBar *, DWORD, DWORD);
    BOOL (__attribute__((thiscall)) *set_status_text)(MfcControlBar *, int);
} MfcControlBarVtable;

typedef struct MfcDockBarVtable {
    MfcControlBarVtable bar;
    BOOL (__attribute__((thiscall)) *create)(MfcDockBar *, MfcWindow *, DWORD, UINT);
    int (__attribute__((thiscall)) *get_docked_visible_count)(const MfcDockBar *);
} MfcDockBarVtable;

_Static_assert(sizeof(MfcControlBar) == 200 && offsetof(MfcControlBar, left_border) == 0x88 &&
               offsetof(MfcControlBar, rebar_theme) == 0xa8 && offsetof(MfcControlBar, bar_style) == 0xb0 &&
               offsetof(MfcControlBar, dock_site) == 0xb8 && offsetof(MfcControlBar, dock_context) == 0xc0,
               "x86 CControlBar");
_Static_assert(sizeof(MfcDockBar) == 248 && offsetof(MfcDockBar, floating) == frame_dock_bar_floating &&
               offsetof(MfcDockBar, bars) == 0xcc && offsetof(MfcDockBar, layout_query) == 0xe0 &&
               offsetof(MfcDockBar, layout_rect) == 0xe4, "x86 CDockBar");
_Static_assert(sizeof(MfcDockContext) == 0xb0 && offsetof(MfcDockContext, bar) == 0x68 &&
               offsetof(MfcDockContext, dc) == 0x84 && offsetof(MfcDockContext, mru_dock_id) == 0x90 &&
               offsetof(MfcDockContext, mru_float_style) == 0xa4, "x86 CDockContext");
_Static_assert(sizeof(MfcControlBarInfo) == 0x5c && offsetof(MfcControlBarInfo, point_pos) == 0x14 &&
               offsetof(MfcControlBarInfo, mru_dock_pos) == 0x28 && offsetof(MfcControlBarInfo, bar_ids) == 0x44,
               "x86 CControlBarInfo");
_Static_assert(sizeof(MfcControlBarVtable) == 107 * 4 && offsetof(MfcControlBarVtable, is_visible) == 0x198 &&
               offsetof(MfcControlBarVtable, is_dock_bar) == 0x1a0 && sizeof(MfcDockBarVtable) == 109 * 4,
               "x86 CControlBar／CDockBar vtable");
_Static_assert(sizeof(TOOLINFOW) == 0x30, "x86 TOOLINFOW");

void MfcDefault_ret_8(void);

// 工具提示（CWnd）與停駐（CDockContext、CFrameWnd）家族在後續檔案實作的入口。
BOOL __attribute__((thiscall)) MfcWindowEnableToolTipsInternal(MfcWindow *window, BOOL enable, UINT flag);
BOOL WINAPI MfcWindowGrayCtlColor(HDC dc, HWND window, UINT type, HBRUSH brush, COLORREF text);
BOOL __attribute__((thiscall)) MfcWindowIsTopParentActive(const MfcWindow *window);
MfcDockContext *__attribute__((thiscall)) MfcDockContextConstruct(MfcDockContext *context, MfcControlBar *bar);
void __attribute__((thiscall)) MfcDockBarGetBarInfo(MfcDockBar *dock, MfcControlBarInfo *info);
void __attribute__((thiscall)) MfcDockBarSetBarInfo(MfcDockBar *dock, MfcControlBarInfo *info, MfcFrameWindow *frame);
BOOL __attribute__((thiscall)) MfcDockBarRemoveControlBar(MfcDockBar *dock, MfcControlBar *bar, int exclude, int placeholder);

static const MfcControlBarVtable *bar_table(const MfcControlBar *bar) {
    return (const MfcControlBarVtable *)bar->window.vtable;
}

static const MfcDockBarVtable *dock_bar_table(const MfcDockBar *dock) {
    return (const MfcDockBarVtable *)dock->bar.window.vtable;
}

// CWnd::GetOwner：有擁有者用擁有者，否則用父視窗。
static MfcWindow *bar_owner(const MfcWindow *window) {
    return MfcWindowFromHandle(window->owner ? window->owner : GetParent(window->handle));
}

static HWND bar_handle(const MfcWindow *window) { return window ? window->handle : NULL; }

static BOOL bar_uses_rebar_theme(const MfcControlBar *bar) {
    return MfcObjectIsKindOf(bar, &mfc_class_CToolBar) || MfcObjectIsKindOf(bar, &mfc_class_CDockBar);
}

static void bar_window_rect_in(const MfcWindow *window, const MfcWindow *client, RECT *rect) {
    SetRectEmpty(rect);
    GetWindowRect(window->handle, rect);
    MfcWindowScreenToClientRect(client, rect);
}

// CFrameWnd::DelayRecalcLayout：下次閒置時重算版面並通知。
static void bar_delay_recalc(MfcFrameWindow *frame) {
    frame->idle_flags |= frame_idle_layout | frame_idle_notify;
}

static BOOL bar_set_status_text(MfcControlBar *bar, int hit) { return bar_table(bar)->set_status_text(bar, hit); }

// ---- 建構、解構與基本狀態 ----

// CControlBar 為抽象類別：建構只初始化欄位，虛擬表維持 CWnd，由衍生類別設定。
MfcControlBar *__attribute__((thiscall)) MfcControlBarConstruct(MfcControlBar *bar) {
    MfcWindowInit(&bar->window);
    bar->left_border = bar->right_border = 6;
    bar->top_border = bar->bottom_border = 1;
    bar->default_gap = 2;
    bar->mru_width = bar_default_extent;
    bar->in_place_owner = NULL;
    bar->auto_delete = FALSE;
    bar->count = 0;
    bar->data = NULL;
    bar->rebar_theme = NULL;
    bar->state_flags = 0;
    bar->bar_style = bar->dock_style = 0;
    bar->dock_site = NULL;
    bar->dock_bar = NULL;
    bar->dock_context = NULL;
    bar->control_style = 0;
    bar->window.owner = NULL;
    return bar;
}

BOOL __attribute__((thiscall)) MfcControlBarDestroyWindow(MfcWindow *window);
void __attribute__((thiscall)) MfcFrameWindowRemoveControlBar(MfcFrameWindow *frame, MfcControlBar *bar);

void __attribute__((thiscall)) MfcControlBarDestruct(MfcControlBar *bar) {
    bar->in_place_owner = NULL;
    MfcControlBarDestroyWindow(&bar->window);
    if (bar->dock_site)
        MfcFrameWindowRemoveControlBar(bar->dock_site, bar);
    MfcDockContext *context = bar->dock_context;
    bar->dock_context = NULL;
    if (context)
        context->vtable->destroy(context, 1);
    free(bar->data);
    bar->data = NULL;
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    if (state->last_status == &bar->window) {
        state->last_status = NULL;
        state->last_status_id = -1;
    }
    MfcWindowDestroy(&bar->window);
}

void __attribute__((thiscall)) MfcControlBarSetInPlaceOwner(MfcControlBar *bar, MfcWindow *owner) {
    bar->in_place_owner = owner;
}

void __attribute__((thiscall)) MfcControlBarSetBarStyle(MfcControlBar *bar, DWORD style) {
    MfcWindowEnableToolTipsInternal(&bar->window, (style & bar_tooltips) != 0, 1);
    if (bar->bar_style != style) {
        const DWORD old = bar->bar_style;
        bar->bar_style = style;
        bar_table(bar)->on_bar_style_change(bar, old, style);
    }
}

// 衍生類別（工具列、狀態列）的固定大小元素陣列：以 calloc 歸零配置，失敗時保留舊陣列。
BOOL __attribute__((thiscall)) MfcControlBarAllocElements(MfcControlBar *bar, int count, int size) {
    MFC_ENSURE(count >= 0 && size >= 0 && (bar->data || !bar->count));
    void *data = NULL;
    if (count > 0) {
        MFC_ENSURE(size > 0);
        data = calloc((size_t)count, (size_t)size);
        if (!data)
            return FALSE;
    }
    free(bar->data);
    bar->data = data;
    bar->count = count;
    return TRUE;
}

void __attribute__((thiscall)) MfcControlBarSetBorders(MfcControlBar *bar, int left, int top, int right, int bottom) {
    bar->left_border = left;
    bar->top_border = top;
    bar->right_border = right;
    bar->bottom_border = bottom;
}

void __attribute__((thiscall)) MfcControlBarCalcInsideRect(const MfcControlBar *bar, RECT *rect, BOOL horz) {
    const DWORD style = bar->bar_style;
    if (style & bar_border_left)
        rect->left += MfcAfxData.border_width;
    if (style & bar_border_top)
        rect->top += MfcAfxData.border_height;
    if (style & bar_border_right)
        rect->right -= MfcAfxData.border_width;
    if (style & bar_border_bottom)
        rect->bottom -= MfcAfxData.border_height;
    const BOOL gripper = (style & (bar_gripper | bar_floating)) == bar_gripper;
    if (horz) {
        rect->left += bar->left_border;
        rect->top += bar->top_border;
        rect->right -= bar->right_border;
        rect->bottom -= bar->bottom_border;
        if (gripper)
            rect->left += bar_gripper_extent;
    } else {
        rect->left += bar->top_border;
        rect->top += bar->left_border;
        rect->right -= bar->bottom_border;
        rect->bottom -= bar->right_border;
        if (gripper)
            rect->top += bar_gripper_extent;
    }
}

void __attribute__((thiscall)) MfcControlBarEnableDocking(MfcControlBar *bar, DWORD style) {
    bar->dock_style = style;
    if (!bar->dock_context) {
        MfcDockContext *context = MfcOperatorNew(sizeof(*context));
        bar->dock_context = context ? MfcDockContextConstruct(context, bar) : NULL;
    }
    if (!bar->window.owner)
        bar->window.owner = GetParent(bar->window.handle);
}

BOOL __attribute__((thiscall)) MfcControlBarIsFloating(const MfcControlBar *bar) {
    if (bar_table(bar)->is_dock_bar(bar))
        return ((const MfcDockBar *)bar)->floating;
    return bar->dock_bar && bar->dock_bar->floating;
}

MfcFrameWindow *__attribute__((thiscall)) MfcControlBarGetDockingFrame(const MfcControlBar *bar) {
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&bar->window);
    return frame ? frame : bar->dock_site;
}

void __attribute__((thiscall)) MfcControlBarDelayShow(MfcControlBar *bar, BOOL show) {
    bar->state_flags &= ~(UINT)bar_state_delay_any;
    const BOOL visible = (MfcWindowGetStyle(&bar->window) & WS_VISIBLE) != 0;
    if (show && !visible)
        bar->state_flags |= bar_state_delay_show;
    else if (!show && visible)
        bar->state_flags |= bar_state_delay_hide;
}

BOOL __attribute__((thiscall)) MfcControlBarIsVisible(const MfcControlBar *bar) {
    if (bar->state_flags & bar_state_delay_hide)
        return FALSE;
    if (bar->state_flags & bar_state_delay_show)
        return TRUE;
    return (MfcWindowGetStyle(&bar->window) & WS_VISIBLE) != 0;
}

// 版面計算時套用延遲的顯示／隱藏；回傳以停駐位置、框線與實際可見性組成的樣式。
DWORD __attribute__((thiscall)) MfcControlBarRecalcDelayShow(MfcControlBar *bar, MfcSizeParent *layout) {
    MFC_ENSURE(layout);
    DWORD style = (MfcWindowGetStyle(&bar->window) & WS_VISIBLE) | (bar->bar_style & (bar_align_any | bar_border_any));
    if (!(bar->state_flags & bar_state_delay_any))
        return style;
    const BOOL visible = (style & WS_VISIBLE) != 0;
    UINT flags;
    if (bar->state_flags & bar_state_delay_hide) {
        if (!visible) {
            bar->state_flags &= ~(UINT)bar_state_delay_any;
            return style;
        }
        flags = SWP_HIDEWINDOW;
    } else {
        if (visible) {
            bar->state_flags &= ~(UINT)bar_state_delay_any;
            return style;
        }
        flags = SWP_SHOWWINDOW;
    }
    style ^= WS_VISIBLE;
    if (layout->positions) {
        bar->state_flags &= ~(UINT)bar_state_delay_any;
        layout->positions = DeferWindowPos(layout->positions, bar->window.handle, NULL, 0, 0, 0, 0, flags | bar_swp_keep);
    }
    return style;
}

BOOL __attribute__((thiscall)) MfcControlBarDestroyWindow(MfcWindow *window) {
    MfcControlBar *bar = (MfcControlBar *)window;
    if (window->handle && MfcControlBarIsFloating(bar)) {
        MfcFrameWindow *frame = MfcControlBarGetDockingFrame(bar);
        return frame->window.vtable->destroy_window(&frame->window);
    }
    return MfcWindowDestroyWindow(window);
}

void __attribute__((thiscall)) MfcControlBarPostNcDestroy(MfcWindow *window) {
    if (((MfcControlBar *)window)->auto_delete)
        window->vtable->destroy(window, 1);
}

SIZE *__attribute__((thiscall)) MfcControlBarCalcFixedLayout(MfcControlBar *bar, SIZE *size, BOOL stretch, BOOL horz) {
    (void)bar;
    size->cx = stretch && horz ? bar_default_extent : 0;
    size->cy = stretch && !horz ? bar_default_extent : 0;
    return size;
}

SIZE *__attribute__((thiscall)) MfcControlBarCalcDynamicLayout(MfcControlBar *bar, SIZE *size, int length, DWORD mode) {
    (void)length;
    return bar_table(bar)->calc_fixed_layout(bar, size, (BOOL)(mode & bar_lm_stretch), (BOOL)(mode & bar_lm_horz));
}

// ---- 停駐狀態的取得與套用 ----

void __attribute__((thiscall)) MfcControlBarGetBarInfo(MfcControlBar *bar, MfcControlBarInfo *info) {
    MFC_ENSURE(info);
    info->bar_id = (UINT)GetDlgCtrlID(bar->window.handle);
    info->bar = bar;
    info->visible = bar_table(bar)->is_visible(bar);
    info->mru_width = bar->mru_width;
    if (bar->dock_bar) {
        RECT rect;
        bar_window_rect_in(&bar->window, &bar->dock_bar->bar.window, &rect);
        info->point_pos.x = rect.left;
        info->point_pos.y = rect.top;
        MfcDockContext *context = bar->dock_context;
        if (context) {
            info->docking = TRUE;
            info->mru_dock_id = context->mru_dock_id;
            info->mru_dock_pos = context->mru_dock_pos;
            info->mru_float_style = context->mru_float_style;
            info->mru_float_pos = context->mru_float_pos;
        }
    }
    if (bar_table(bar)->is_dock_bar(bar))
        MfcDockBarGetBarInfo((MfcDockBar *)bar, info);
}

void __attribute__((thiscall)) MfcControlBarSetBarInfo(MfcControlBar *bar, MfcControlBarInfo *info, MfcFrameWindow *frame) {
    if (bar_table(bar)->is_dock_bar(bar)) {
        MfcDockBarSetBarInfo((MfcDockBar *)bar, info, frame);
        return;
    }
    UINT flags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE;
    if (!bar->dock_bar)
        flags |= SWP_NOMOVE;
    bar->mru_width = info->mru_width;
    SIZE ignored;
    bar_table(bar)->calc_dynamic_layout(bar, &ignored, 0, bar_lm_horz | bar_lm_mru_width | bar_lm_commit);
    MfcDockContext *context = bar->dock_context;
    if (info->docking && context) {
        context->mru_dock_id = info->mru_dock_id;
        context->mru_dock_pos = info->mru_dock_pos;
        context->mru_float_style = info->mru_float_style;
        context->mru_float_pos = info->mru_float_pos;
    }
    MfcWindowSetPosition(&bar->window, NULL, info->point_pos.x, info->point_pos.y, 0, 0,
                         flags | (info->visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

// ---- 版面配置（WM_SIZEPARENT） ----

LRESULT __attribute__((thiscall)) MfcControlBarOnSizeParent(MfcControlBar *bar, WPARAM unused, LPARAM parameter) {
    (void)unused;
    MfcSizeParent *layout = (MfcSizeParent *)parameter;
    const DWORD style = bar_table(bar)->recalc_delay_show(bar, layout);
    if (!(style & WS_VISIBLE) || !(style & bar_align_any))
        return 0;
    RECT rect = {0, 0, 0, 0};
    CopyRect(&rect, &layout->remaining);
    const SIZE available = {rect.right - rect.left, rect.bottom - rect.top};
    DWORD mode = layout->stretch ? bar_lm_stretch : 0;
    if ((bar->bar_style & (bar_size_dynamic | bar_floating)) == (bar_size_dynamic | bar_floating))
        mode |= bar_lm_horz | bar_lm_mru_width;
    else if (style & bar_orient_horz)
        mode |= bar_lm_horz | bar_lm_horz_dock;
    else
        mode |= bar_lm_vert_dock;
    SIZE size;
    bar_table(bar)->calc_dynamic_layout(bar, &size, -1, mode);
    if (size.cx > available.cx)
        size.cx = available.cx;
    if (size.cy > available.cy)
        size.cy = available.cy;
    if (style & bar_orient_horz) {
        layout->total.cy += size.cy;
        if (layout->total.cx < size.cx)
            layout->total.cx = size.cx;
        if (style & bar_align_top) {
            layout->remaining.top += size.cy;
        } else if (style & bar_align_bottom) {
            rect.top = rect.bottom - size.cy;
            layout->remaining.bottom -= size.cy;
        }
    } else if (style & bar_orient_vert) {
        layout->total.cx += size.cx;
        if (layout->total.cy < size.cy)
            layout->total.cy = size.cy;
        if (style & bar_align_left) {
            layout->remaining.left += size.cx;
        } else if (style & bar_align_right) {
            rect.left = rect.right - size.cx;
            layout->remaining.right -= size.cx;
        }
    }
    rect.right = rect.left + size.cx;
    rect.bottom = rect.top + size.cy;
    if (layout->positions)
        MfcRepositionWindow(layout, bar->window.handle, &rect);
    return 0;
}

// ---- 訊息轉送、狀態列提示與計時器 ----

LRESULT __attribute__((thiscall)) MfcControlBarWindowProc(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam) {
    MfcControlBar *bar = (MfcControlBar *)window;
    if (!((message >= WM_DRAWITEM && message <= WM_CHARTOITEM) || message == WM_COMPAREITEM || message == WM_NOTIFY ||
          message == WM_COMMAND))
        return MfcWindowWindowProc(window, message, wparam, lparam);
    LRESULT result = 0;
    if (window->vtable->window_message(window, message, wparam, lparam, &result))
        return result;
    if (bar->in_place_owner && message == WM_COMMAND)
        return SendMessageW(bar->in_place_owner->handle, WM_COMMAND, wparam, lparam);
    result = SendMessageW(bar_handle(bar_owner(window)), message, wparam, lparam);
    if (message == WM_NOTIFY) {
        // 擁有者沒有提供文字的工具提示要求，再交給控制列自己的訊息對應處理。
        const NMHDR *header = (const NMHDR *)lparam;
        if (header->code == TTN_NEEDTEXTA) {
            const NMTTDISPINFOA *info = (const NMTTDISPINFOA *)lparam;
            if (!info->hinst && (!info->lpszText || !*info->lpszText))
                return MfcWindowWindowProc(window, WM_NOTIFY, wparam, lparam);
        } else if (header->code == TTN_NEEDTEXTW) {
            const NMTTDISPINFOW *info = (const NMTTDISPINFOW *)lparam;
            if (!info->hinst && (!info->lpszText || !*info->lpszText))
                return MfcWindowWindowProc(window, WM_NOTIFY, wparam, lparam);
        }
    }
    return result;
}

void __attribute__((thiscall)) MfcControlBarResetTimer(MfcControlBar *bar, UINT event, UINT time) {
    KillTimer(bar->window.handle, bar_timer_wait);
    KillTimer(bar->window.handle, bar_timer_check);
    SetTimer(bar->window.handle, event, time, NULL);
}

// 滑鼠停在按鈕上時以 WM_SETMESSAGESTRING 顯示說明，離開時以 WM_POPMESSAGESTRING 還原閒置訊息。
BOOL __attribute__((thiscall)) MfcControlBarSetStatusText(MfcControlBar *bar, int hit) {
    const HWND owner = bar_handle(bar_owner(&bar->window));
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    if (hit == -1) {
        state->last_status = NULL;
        if (bar->state_flags & bar_state_status_set) {
            SendMessageW(owner, frame_wm_pop_message_string, frame_ids_idle, 0);
            bar->state_flags &= ~(UINT)bar_state_status_set;
            return TRUE;
        }
        KillTimer(bar->window.handle, bar_timer_wait);
        return FALSE;
    }
    if ((bar->state_flags & bar_state_status_set) && state->last_status_id == hit)
        return FALSE;
    state->last_status = &bar->window;
    SendMessageW(owner, frame_wm_set_message_string, (WPARAM)hit, 0);
    bar->state_flags |= bar_state_status_set;
    MfcControlBarResetTimer(bar, bar_timer_check, bar_check_delay);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcControlBarPreTranslateMessage(MfcWindow *window, MSG *message) {
    MfcControlBar *bar = (MfcControlBar *)window;
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    const UINT code = message->message;
    MfcWindow *owner = bar_owner(window);
    const BOOL tracked = bar->bar_style & bar_flyby
        ? (code >= WM_MOUSEMOVE && code <= WM_MBUTTONDBLCLK) || (code >= WM_NCMOUSEMOVE && code <= WM_NCMBUTTONDBLCLK)
        : code == WM_LBUTTONDOWN || code == WM_LBUTTONUP;
    if (tracked) {
        MfcModuleThreadState *state = AfxGetModuleThreadState();
        POINT point = message->pt;
        ScreenToClient(window->handle, &point);
        TOOLINFOW info = {0};
        info.cbSize = sizeof(info);
        INT_PTR hit = window->vtable->tool_hit_test(window, point, &info);
        if (info.lpszText != LPSTR_TEXTCALLBACKW)
            free(info.lpszText);
        const BOOL not_button = code == WM_LBUTTONDOWN && (info.uFlags & 0x80000000u);
        if (code != WM_LBUTTONDOWN && GetKeyState(VK_LBUTTON) < 0)
            hit = state->last_status_id;
        if (hit < 0 || not_button) {
            if (GetKeyState(VK_LBUTTON) >= 0 || not_button) {
                bar_set_status_text(bar, -1);
                KillTimer(window->handle, bar_timer_check);
            }
        } else if (code == WM_LBUTTONUP) {
            bar_set_status_text(bar, -1);
            MfcControlBarResetTimer(bar, bar_timer_check, bar_check_delay);
        } else if (!(bar->state_flags & bar_state_status_set) && GetKeyState(VK_LBUTTON) >= 0) {
            if (hit != state->last_status_id)
                MfcControlBarResetTimer(bar, bar_timer_wait, bar_wait_delay);
        } else {
            bar_set_status_text(bar, (int)hit);
        }
        state->last_status_id = hit;
    }
    MfcFrameWindow *top = MfcWindowGetTopLevelFrame(window);
    if (top && top->help_mode)
        return FALSE;
    for (MfcWindow *target = owner; target;) {
        if (target->vtable->pre_translate(target, message))
            return TRUE;
        MfcFrameWindow *frame = MfcWindowGetParentFrame(target);
        target = frame ? &frame->window : NULL;
    }
    return IsWindow(window->handle) ? MfcWindowPreTranslateInput(window, message) : FALSE;
}

void __attribute__((thiscall)) MfcControlBarOnTimer(MfcControlBar *bar, UINT_PTR id) {
    MfcWindow *window = &bar->window;
    if (GetKeyState(VK_LBUTTON) < 0)
        return;
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    POINT point = {0, 0};
    GetCursorPos(&point);
    ScreenToClient(window->handle, &point);
    INT_PTR hit = window->vtable->tool_hit_test(window, point, NULL);
    BOOL keep = FALSE;
    if (hit < 0) {
        state->last_status_id = -1;
    } else {
        MfcWindow *top = MfcWindowGetTopLevelParent(window);
        if (!MfcWindowIsTopParentActive(window)) {
            hit = -1;
        } else {
            MFC_ENSURE(top);
            if (!MfcWindowIsEnabled(top))
                hit = -1;
        }
        // 其他視窗（非工具提示）握有滑鼠擷取時不更新提示。
        const HWND tip = state->tool_tip ? state->tool_tip->handle : NULL;
        MfcWindow *capture = MfcWindowFromHandle(GetCapture());
        if (capture && capture != window && capture->handle != tip && MfcWindowGetTopLevelParent(capture) == top)
            hit = -1;
        if (hit >= 0) {
            ClientToScreen(window->handle, &point);
            const HWND under = WindowFromPoint(point);
            if (under && (under == window->handle || IsChild(window->handle, under) || under == tip)) {
                keep = TRUE;
            } else {
                hit = -1;
                state->last_status_id = -1;
            }
        }
    }
    if (!keep) {
        if (state->last_status_id == -1)
            KillTimer(window->handle, bar_timer_check);
        bar_set_status_text(bar, -1);
    }
    if (id == bar_timer_wait) {
        KillTimer(window->handle, bar_timer_wait);
        if (hit >= 0)
            bar_set_status_text(bar, (int)hit);
    }
}

// ---- 繪製 ----

void __attribute__((thiscall)) MfcControlBarDrawBorders(MfcControlBar *bar, MfcDC *dc, RECT *rect) {
    const DWORD style = bar->bar_style;
    if (!(style & bar_border_any))
        return;
    const int border_x = MfcAfxData.border_width, border_y = MfcAfxData.border_height;
    int right = rect->right, bottom = rect->bottom;
    if (style & bar_border_3d) {
        --right;
        --bottom;
    }
    int top2 = rect->top, bottom2 = rect->bottom;
    if (style & bar_border_top)
        top2 += border_y;
    if (style & bar_border_bottom)
        bottom2 -= border_y;
    // 工具列底邊先以 ReBar 背景（無主題時用背景色）鋪滿，與佈景主題的工具列外觀一致。
    if ((style & bar_border_bottom) && MfcObjectIsKindOf(bar, &mfc_class_CToolBar)) {
        RECT band = {0, rect->top, rect->right, rect->bottom};
        BOOL drawn = FALSE;
        if (bar->rebar_theme) {
            if (IsThemeBackgroundPartiallyTransparent(bar->rebar_theme, bar_rebar_background, 0))
                DrawThemeParentBackground(bar->window.handle, dc->handle, &band);
            drawn = SUCCEEDED(DrawThemeBackground(bar->rebar_theme, dc->handle, bar_rebar_background, 0, &band, NULL));
        }
        if (!drawn)
            MfcDCFillSolidRect(dc, &band, GetBkColor(dc->attribute));
    }
    const int height2 = bottom2 - top2;
    COLORREF color = MfcAfxData.button_shadow;
    if (style & bar_border_left)
        MfcDCFillSolidRectXY(dc, 0, top2, 1, height2, color);
    if (style & bar_border_top)
        MfcDCFillSolidRectXY(dc, 0, 0, rect->right, 1, color);
    if (style & bar_border_right)
        MfcDCFillSolidRectXY(dc, right, top2, -1, height2, color);
    if (style & bar_border_bottom)
        MfcDCFillSolidRectXY(dc, 0, bottom, rect->right, -1, color);
    if (style & bar_border_3d) {
        color = MfcAfxData.button_highlight;
        if (style & bar_border_left)
            MfcDCFillSolidRectXY(dc, 1, top2, 1, height2, color);
        if (style & bar_border_top)
            MfcDCFillSolidRectXY(dc, 0, 1, rect->right, 1, color);
        if (style & bar_border_right)
            MfcDCFillSolidRectXY(dc, rect->right, top2, -1, height2, color);
        if (style & bar_border_bottom)
            MfcDCFillSolidRectXY(dc, 0, rect->bottom, rect->right, -1, color);
    }
    if (style & bar_border_left)
        rect->left += border_x;
    if (style & bar_border_top)
        rect->top += border_y;
    if (style & bar_border_right)
        rect->right -= border_x;
    if (style & bar_border_bottom)
        rect->bottom -= border_y;
}

BOOL __attribute__((thiscall)) MfcControlBarDrawThemedGripper(MfcControlBar *bar, MfcDC *dc, const RECT *rect, BOOL centered) {
    MFC_ENSURE(dc);
    const HTHEME theme = bar->rebar_theme;
    if (!theme)
        return FALSE;
    RECT client = {0, 0, 0, 0};
    if (centered) {
        // 非工作區把手：在視窗座標中置中於框線與工作區之間。
        GetClientRect(bar->window.handle, &client);
        RECT window_rect;
        bar_window_rect_in(&bar->window, &bar->window, &window_rect);
        OffsetRect(&client, -window_rect.left, -window_rect.top);
    }
    SIZE size;
    RECT gripper, clip;
    int part;
    if (bar->bar_style & bar_orient_horz) {
        part = bar_rebar_gripper_vert;
        if (FAILED(GetThemePartSize(theme, dc->handle, part, 0, NULL, TS_TRUE, &size)))
            return FALSE;
        int x = rect->left;
        if (centered) {
            int space = client.left - rect->left;
            if (space < size.cx)
                --space;
            x += (space - size.cx) / 2;
        }
        SetRect(&gripper, x, rect->top + bar->top_border, x + size.cx, rect->bottom - bar->bottom_border);
        SetRect(&clip, rect->left, rect->top + bar->top_border, client.left, rect->bottom - bar->bottom_border);
    } else {
        part = bar_rebar_gripper;
        if (FAILED(GetThemePartSize(theme, dc->handle, part, 0, NULL, TS_TRUE, &size)))
            return FALSE;
        int y = rect->top;
        if (centered) {
            int space = client.top - rect->top;
            if (space < size.cy)
                --space;
            y += (space - size.cy) / 2;
        }
        SetRect(&gripper, rect->left + bar->top_border, y, rect->right - bar->bottom_border, y + size.cy);
        SetRect(&clip, rect->left + bar->top_border, rect->top, rect->right - bar->bottom_border, client.top);
    }
    return SUCCEEDED(DrawThemeBackground(theme, dc->handle, part, 0, &gripper, &clip));
}

BOOL __attribute__((thiscall)) MfcControlBarDrawNonThemedGripper(MfcControlBar *bar, MfcDC *dc, const RECT *rect) {
    MFC_ENSURE(dc);
    if (bar->bar_style & bar_orient_horz)
        MfcDCDraw3dRectXY(dc, rect->left + 2, rect->top + bar->top_border, 3,
                          rect->bottom - bar->bottom_border - rect->top - bar->top_border,
                          MfcAfxData.button_highlight, MfcAfxData.button_shadow);
    else
        MfcDCDraw3dRectXY(dc, rect->left + bar->top_border, rect->top + 2,
                          rect->right - bar->bottom_border - rect->left - bar->top_border, 3,
                          MfcAfxData.button_highlight, MfcAfxData.button_shadow);
    return TRUE;
}

static void bar_draw_gripper(MfcControlBar *bar, MfcDC *dc, const RECT *rect, BOOL non_client) {
    MFC_ENSURE(dc);
    if ((bar->bar_style & (bar_gripper | bar_floating)) != bar_gripper)
        return;
    if (!bar_table(bar)->draw_themed_gripper(bar, dc, rect, non_client))
        bar_table(bar)->draw_non_themed_gripper(bar, dc, rect);
}

void __attribute__((thiscall)) MfcControlBarDrawGripper(MfcControlBar *bar, MfcDC *dc, const RECT *rect) {
    bar_draw_gripper(bar, dc, rect, FALSE);
}

void __attribute__((thiscall)) MfcControlBarDrawNCGripper(MfcControlBar *bar, MfcDC *dc, const RECT *rect) {
    bar_draw_gripper(bar, dc, rect, TRUE);
}

void __attribute__((thiscall)) MfcControlBarDoPaint(MfcControlBar *bar, MfcDC *dc) {
    RECT rect = {0, 0, 0, 0};
    GetClientRect(bar->window.handle, &rect);
    bar_table(bar)->draw_borders(bar, dc, &rect);
    bar_table(bar)->draw_gripper(bar, dc, &rect);
}

// 非工作區：排除工作區後畫框線、以背景清除，再畫非工作區把手。
void __attribute__((thiscall)) MfcControlBarEraseNonClient(MfcControlBar *bar) {
    MfcWindowedDC dc;
    MfcWindowDCConstruct(&dc, &bar->window);
    RECT client = {0, 0, 0, 0}, window_rect;
    GetClientRect(bar->window.handle, &client);
    bar_window_rect_in(&bar->window, &bar->window, &window_rect);
    OffsetRect(&client, -window_rect.left, -window_rect.top);
    MfcDCExcludeClipRectRect(&dc.dc, &client);
    OffsetRect(&window_rect, -window_rect.left, -window_rect.top);
    bar_table(bar)->draw_borders(bar, &dc.dc, &window_rect);
    MfcDCIntersectClipRectRect(&dc.dc, &window_rect);
    SendMessageW(bar->window.handle, WM_ERASEBKGND, (WPARAM)dc.dc.handle, 0);
    bar_table(bar)->draw_nc_gripper(bar, &dc.dc, &window_rect);
    MfcWindowedDCDestruct(&dc);
}

// ---- 視窗建立與訊息處理 ----

BOOL __attribute__((thiscall)) MfcControlBarPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    MfcControlBar *bar = (MfcControlBar *)window;
    if (!MfcWindowPreCreate(window, create))
        return FALSE;
    create->style |= WS_CLIPSIBLINGS;
    const DWORD style = bar->bar_style;
    if (!(style & bar_border_3d)) {
        // 舊樣式的單邊框線換成立體框線（與停駐邊相對的兩側）。
        DWORD borders = 0;
        switch (style & (bar_align_any | bar_border_any)) {
        case bar_align_left | bar_border_right:
        case bar_align_right | bar_border_left:
            borders = bar_border_3d | bar_border_top | bar_border_bottom;
            break;
        case bar_align_top | bar_border_bottom:
            borders = bar_border_3d | bar_border_top;
            break;
        case bar_align_bottom | bar_border_top:
            borders = bar_border_3d | bar_border_bottom;
            break;
        }
        if (borders)
            bar->bar_style = (style & ~(DWORD)bar_border_any) | borders;
    }
    return TRUE;
}

int __attribute__((thiscall)) MfcControlBarOnCreate(MfcControlBar *bar, CREATESTRUCTW *create) {
    (void)create;
    MfcWindow *window = &bar->window;
    if (MfcWindowDefault(window) == -1)
        return -1;
    if (bar->bar_style & bar_tooltips)
        MfcWindowEnableToolTipsInternal(window, TRUE, 1);
    MfcWindow *parent = MfcWindowFromHandle(GetParent(window->handle));
    if (parent && parent->vtable->is_frame(parent)) {
        bar->dock_site = (MfcFrameWindow *)parent;
        MfcObListAddTail(&bar->dock_site->control_bars, bar);
    }
    if (bar_uses_rebar_theme(bar) && IsAppThemed())
        bar->rebar_theme = OpenThemeData(window->handle, L"REBAR");
    return 0;
}

void __attribute__((thiscall)) MfcControlBarOnDestroy(MfcControlBar *bar) {
    if (bar_uses_rebar_theme(bar) && bar->rebar_theme) {
        CloseThemeData(bar->rebar_theme);
        bar->rebar_theme = NULL;
    }
    if (AfxGetModuleThreadState()->last_status == &bar->window)
        bar_set_status_text(bar, -1);
    if (bar->dock_site) {
        MfcFrameWindowRemoveControlBar(bar->dock_site, bar);
        bar->dock_site = NULL;
    }
    MfcWindowOnDestroy(&bar->window);
}

LRESULT __attribute__((thiscall)) MfcControlBarOnThemeChanged(MfcControlBar *bar) {
    if (bar_uses_rebar_theme(bar)) {
        if (bar->rebar_theme)
            CloseThemeData(bar->rebar_theme);
        bar->rebar_theme = OpenThemeData(bar->window.handle, L"REBAR");
    }
    return TRUE;
}

HBRUSH __attribute__((thiscall)) MfcControlBarOnCtlColor(MfcControlBar *bar, MfcDC *dc, MfcWindow *child, UINT type) {
    LRESULT result = 0;
    if (child && MfcWindowSendChildNotifyLastMsg(child, &result))
        return (HBRUSH)result;
    if (!MfcWindowGrayCtlColor(dc->handle, bar_handle(child), type, MfcAfxData.button_face_brush, MfcAfxData.button_text))
        return (HBRUSH)MfcWindowDefault(&bar->window);
    return MfcAfxData.button_face_brush;
}

LRESULT __attribute__((thiscall)) MfcControlBarOnHelpHitTest(MfcControlBar *bar, WPARAM unused, LPARAM parameter) {
    (void)unused;
    const POINT point = {(short)LOWORD(parameter), (short)HIWORD(parameter)};
    const int hit = bar->window.vtable->tool_hit_test(&bar->window, point, NULL);
    if (hit != -1)
        return hit + frame_hid_command;
    const int id = GetDlgCtrlID(bar->window.handle);
    return id ? id + 0x50000 : 0;
}

LRESULT __attribute__((thiscall)) MfcControlBarOnIdleUpdateCmdUI(MfcControlBar *bar, WPARAM disable, LPARAM unused) {
    (void)unused;
    MfcWindow *window = &bar->window;
    const BOOL visible = (MfcWindowGetStyle(window) & WS_VISIBLE) != 0;
    UINT flags = 0;
    if ((bar->state_flags & bar_state_delay_hide) && visible)
        flags = SWP_HIDEWINDOW;
    else if ((bar->state_flags & bar_state_delay_show) && !visible)
        flags = SWP_SHOWWINDOW;
    bar->state_flags &= ~(UINT)bar_state_delay_any;
    if (flags)
        MfcWindowSetPosition(window, NULL, 0, 0, 0, 0, flags | bar_swp_keep);
    if ((MfcWindowGetStyle(window) & WS_VISIBLE) &&
        (!bar->dock_bar || (MfcWindowGetStyle(&bar->dock_bar->bar.window) & WS_VISIBLE))) {
        MfcWindow *target = bar_owner(window);
        if (!target || !target->vtable->is_frame(target))
            target = (MfcWindow *)MfcWindowGetParentFrame(window);
        if (target)
            bar_table(bar)->on_update_cmd_ui(bar, (MfcFrameWindow *)target, (BOOL)disable);
    }
    return 0;
}

void __attribute__((thiscall)) MfcControlBarOnInitialUpdate(MfcControlBar *bar) {
    MfcControlBarOnIdleUpdateCmdUI(bar, TRUE, 0);
}

void __attribute__((thiscall)) MfcControlBarOnLButtonDown(MfcControlBar *bar, UINT flags, POINT point) {
    (void)flags;
    MfcWindow *window = &bar->window;
    if (bar->dock_bar && bar->dock_context && window->vtable->tool_hit_test(window, point, NULL) == -1) {
        ClientToScreen(window->handle, &point);
        bar->dock_context->vtable->start_drag(bar->dock_context, point);
        return;
    }
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcControlBarOnLButtonDblClk(MfcControlBar *bar, UINT flags, POINT point) {
    (void)flags;
    MfcWindow *window = &bar->window;
    if (bar->dock_bar && bar->dock_context && window->vtable->tool_hit_test(window, point, NULL) == -1) {
        bar->dock_context->vtable->toggle_docking(bar->dock_context);
        return;
    }
    MfcWindowDefault(window);
}

int __attribute__((thiscall)) MfcControlBarOnMouseActivate(MfcControlBar *bar, MfcWindow *top, UINT hit, UINT message) {
    (void)top, (void)hit, (void)message;
    if (!MfcControlBarIsFloating(bar))
        return (int)MfcWindowDefault(&bar->window);
    MfcWindowActivateTopParent(&bar->window);
    return MA_NOACTIVATE;
}

void __attribute__((thiscall)) MfcControlBarOnPaint(MfcControlBar *bar) {
    MfcPaintDC paint;
    MfcPaintDCConstruct(&paint, &bar->window);
    if (bar_table(bar)->is_visible(bar))
        bar_table(bar)->do_paint(bar, &paint.dc);
    MfcPaintDCDestruct(&paint);
}

// 大小改變時重畫右／下框線新舊兩處，避免殘留。
void __attribute__((thiscall)) MfcControlBarOnWindowPosChanging(MfcControlBar *bar, WINDOWPOS *position) {
    const HWND handle = bar->window.handle;
    DefWindowProcW(handle, WM_WINDOWPOSCHANGING, 0, (LPARAM)position);
    if (position->flags & SWP_NOSIZE)
        return;
    RECT rect = {0, 0, 0, 0};
    GetWindowRect(handle, &rect);
    const int old_width = rect.right - rect.left, old_height = rect.bottom - rect.top;
    const int width = position->cx, height = position->cy;
    if (width != old_width && (bar->bar_style & bar_border_right)) {
        SetRect(&rect, width - MfcAfxData.border_width, 0, width, height);
        InvalidateRect(handle, &rect, TRUE);
        SetRect(&rect, old_width - MfcAfxData.border_width, 0, old_width, height);
        InvalidateRect(handle, &rect, TRUE);
    }
    if (height != old_height && (bar->bar_style & bar_border_bottom)) {
        SetRect(&rect, 0, height - MfcAfxData.border_height, width, height);
        InvalidateRect(handle, &rect, TRUE);
        SetRect(&rect, 0, old_height - MfcAfxData.border_height, width, old_height);
        InvalidateRect(handle, &rect, TRUE);
    }
}

static void __attribute__((thiscall)) bar_default_show_window(MfcWindow *window, UINT_PTR show, UINT_PTR status) {
    (void)show, (void)status;
    MfcWindowDefault(window);
}

static void __attribute__((thiscall)) bar_default_cancel_mode(MfcWindow *window) { MfcWindowDefault(window); }

static BOOL __attribute__((thiscall)) bar_default_erase_background(MfcWindow *window, MfcDC *dc) {
    (void)dc;
    return (BOOL)MfcWindowDefault(window);
}

const MfcMessageMap *WINAPI MfcControlBarThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_TIMER, 0, 0, 0, 21, MfcControlBarOnTimer},
        {WM_PAINT, 0, 0, 0, 19, MfcControlBarOnPaint},
        {mfc_wm_ctlcolor, 0, 0, 0, 8, MfcControlBarOnCtlColor},
        {bar_wm_idle_update_cmd_ui, 0, 0, 0, 14, MfcControlBarOnIdleUpdateCmdUI},
        {bar_wm_size_parent, 0, 0, 0, 14, MfcControlBarOnSizeParent},
        {WM_WINDOWPOSCHANGING, 0, 0, 0, 52, MfcControlBarOnWindowPosChanging},
        {WM_SHOWWINDOW, 0, 0, 0, 22, bar_default_show_window},
        {WM_LBUTTONDOWN, 0, 0, 0, 54, MfcControlBarOnLButtonDown},
        {WM_LBUTTONDBLCLK, 0, 0, 0, 54, MfcControlBarOnLButtonDblClk},
        {WM_MOUSEACTIVATE, 0, 0, 0, 12, MfcControlBarOnMouseActivate},
        {WM_CANCELMODE, 0, 0, 0, 19, bar_default_cancel_mode},
        {WM_CREATE, 0, 0, 0, 13, MfcControlBarOnCreate},
        {WM_DESTROY, 0, 0, 0, 19, MfcControlBarOnDestroy},
        {WM_THEMECHANGED, 0, 0, 0, 70, MfcControlBarOnThemeChanged},
        {bar_wm_initial_update, 0, 0, 0, 19, MfcControlBarOnInitialUpdate},
        {bar_wm_help_hit_test, 0, 0, 0, 14, MfcControlBarOnHelpHitTest},
        {WM_ERASEBKGND, 0, 0, 0, 1, bar_default_erase_background},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

// 控制列共用的 CWnd 槽（衍生類別再指定執行期類別、刪除與訊息對應）。
#define MFC_CONTROL_BAR_WINDOW_METHODS \
    .on_command_message = MfcCommandTargetOnCmdMsg, .pre_translate = MfcControlBarPreTranslateMessage, \
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0, \
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo, \
    MFC_WINDOW_BASE_METHODS, \
    .destroy_window = MfcControlBarDestroyWindow, .window_proc = MfcControlBarWindowProc, \
    .post_nc_destroy = MfcControlBarPostNcDestroy, .pre_create = MfcControlBarPreCreateWindow, \
    .get_menu = MfcWindowGetMenu, .set_menu = MfcWindowSetMenu, .on_command = MfcWindowOnCommand, \
    .is_frame = MfcWindowIsFrame

// 控制列很少被覆寫的槽（不含 CalcFixedLayout、CalcDynamicLayout、OnUpdateCmdUI、DoPaint、DrawBorders、
// IsDockBar 與 OnBarStyleChange）。
#define MFC_CONTROL_BAR_COMMON_SLOTS \
    .calc_inside_rect = MfcControlBarCalcInsideRect, .draw_gripper = MfcControlBarDrawGripper, \
    .draw_nc_gripper = MfcControlBarDrawNCGripper, .draw_themed_gripper = MfcControlBarDrawThemedGripper, \
    .draw_non_themed_gripper = MfcControlBarDrawNonThemedGripper, .delay_show = MfcControlBarDelayShow, \
    .is_visible = MfcControlBarIsVisible, .recalc_delay_show = MfcControlBarRecalcDelayShow, \
    .set_status_text = MfcControlBarSetStatusText

// ---- CDockBar ----

static const MfcDockBarVtable dock_bar_vtable;

MfcDockBar *__attribute__((thiscall)) MfcDockBarConstruct(MfcDockBar *dock, BOOL floating) {
    MfcControlBarConstruct(&dock->bar);
    dock->bar.window.vtable = &dock_bar_vtable.bar.window;
    MfcPtrArrayConstruct(&dock->bars);
    dock->floating = floating;
    dock->bar.auto_delete = TRUE;
    MfcDWordArraySetAtGrow(&dock->bars, dock->bars.size, 0);
    dock->layout_query = FALSE;
    SetRectEmpty(&dock->layout_rect);
    dock->reserved = NULL;
    MfcControlBarSetBorders(&dock->bar, 0, 0, 0, 0);
    return dock;
}

MfcControlBar *__attribute__((thiscall)) MfcDockBarGetDockedControlBar(const MfcDockBar *dock, int index);

void __attribute__((thiscall)) MfcDockBarDestruct(MfcDockBar *dock) {
    dock->bar.window.vtable = &dock_bar_vtable.bar.window;
    for (int index = 0; index < dock->bars.size; ++index) {
        MfcControlBar *bar = MfcDockBarGetDockedControlBar(dock, index);
        if (bar && bar->dock_bar == dock)
            bar->dock_bar = NULL;
    }
    MfcPlainArrayDestruct(&dock->bars);
    dock->bars.data = NULL;
    dock->bars.size = dock->bars.max_size = 0;
    MfcControlBarDestruct(&dock->bar);
}

static MfcWindow *__attribute__((thiscall)) delete_dock_bar(MfcWindow *window, UINT flags) {
    MfcDockBarDestruct((MfcDockBar *)window);
    if (flags & 1)
        free(window);
    return window;
}

static const MfcRuntimeClass *__attribute__((thiscall)) dock_bar_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CDockBar;
}

static void *dock_bar_at(const MfcDockBar *dock, int index) {
    if (index < 0 || index >= dock->bars.size)
        AfxThrowInvalidArgException();
    return ((void **)dock->bars.data)[index];
}

static void dock_bar_set(MfcDockBar *dock, int index, void *value) {
    if (index < 0 || index >= dock->bars.size)
        AfxThrowInvalidArgException();
    ((void **)dock->bars.data)[index] = value;
}

static void dock_bar_add(MfcDockBar *dock, void *value) {
    MfcDWordArraySetAtGrow(&dock->bars, dock->bars.size, (DWORD)(UINT_PTR)value);
}

static void dock_bar_insert(MfcDockBar *dock, int index, void *value) {
    MfcDWordArrayInsertAt(&dock->bars, index, (DWORD)(UINT_PTR)value, 1);
}

// 刪除一個項目後，若前後都是列尾則合併成一個，避免出現空列。
static void dock_bar_remove(MfcDockBar *dock, int index) {
    MfcDWordArrayRemoveAt(&dock->bars, index, 1);
    if (index < dock->bars.size && !dock_bar_at(dock, index - 1) && !dock_bar_at(dock, index))
        MfcDWordArrayRemoveAt(&dock->bars, index, 1);
}

BOOL __attribute__((thiscall)) MfcDockBarCreate(MfcDockBar *dock, MfcWindow *parent, DWORD style, UINT id) {
    MFC_ENSURE(parent);
    dock->bar.bar_style = style & bar_all_styles;
    AfxEndDeferRegisterClass(bar_register_control_bar);
    const RECT empty = {0, 0, 0, 0};
    return MfcWindowCreate(&dock->bar.window, mfc_class_control_bar, NULL, style, &empty, parent, id, NULL);
}

// 陣列中小於 0x10000 的值是保留位置（控制項識別碼），不是控制列。
MfcControlBar *__attribute__((thiscall)) MfcDockBarGetDockedControlBar(const MfcDockBar *dock, int index) {
    void *value = dock_bar_at(dock, index);
    return HIWORD((UINT_PTR)value) ? value : NULL;
}

int __attribute__((thiscall)) MfcDockBarGetDockedCount(const MfcDockBar *dock) {
    int count = 0;
    for (int index = 0; index < dock->bars.size; ++index)
        if (MfcDockBarGetDockedControlBar(dock, index))
            ++count;
    return count;
}

int __attribute__((thiscall)) MfcDockBarGetDockedVisibleCount(const MfcDockBar *dock) {
    int count = 0;
    for (int index = 0; index < dock->bars.size; ++index) {
        MfcControlBar *bar = MfcDockBarGetDockedControlBar(dock, index);
        if (bar && bar_table(bar)->is_visible(bar))
            ++count;
    }
    return count;
}

int __attribute__((thiscall)) MfcDockBarFindBar(const MfcDockBar *dock, MfcControlBar *bar, int exclude) {
    for (int index = 0; index < dock->bars.size; ++index)
        if (index != exclude && dock_bar_at(dock, index) == bar)
            return index;
    return -1;
}

void __attribute__((thiscall)) MfcDockBarShowAll(MfcDockBar *dock, BOOL show) {
    for (int index = 0; index < dock->bars.size; ++index) {
        MfcControlBar *bar = MfcDockBarGetDockedControlBar(dock, index);
        if (bar)
            MfcFrameWindowShowControlBar(MfcControlBarGetDockingFrame(bar), &bar->window, show, TRUE);
    }
}

// 依放下位置（中點）找到所在列，插在同列左／上方最後一個控制列之後；超出所有列則開新列。
int __attribute__((thiscall)) MfcDockBarInsert(MfcDockBar *dock, MfcControlBar *insert, RECT rect, POINT middle) {
    MFC_ENSURE(dock && insert);
    const BOOL horz = (dock->bar.bar_style & bar_orient_horz) != 0;
    int after = 0, width = 0, total = 0;
    for (int index = 0; index < dock->bars.size; ++index) {
        MfcControlBar *bar = MfcDockBarGetDockedControlBar(dock, index);
        if (bar) {
            if (!bar_table(bar)->is_visible(bar))
                continue;
            RECT bar_rect;
            bar_window_rect_in(&bar->window, &dock->bar.window, &bar_rect);
            const int extent = horz ? bar_rect.bottom - bar_rect.top : bar_rect.right - bar_rect.left - 1;
            if (width < extent)
                width = extent;
            if (horz ? rect.left > bar_rect.left : rect.top > bar_rect.top)
                after = index;
            continue;
        }
        if (dock_bar_at(dock, index))
            continue;
        if (width)
            total += width - MfcAfxData.border_height;
        width = 0;
        if ((horz ? middle.y : middle.x) < total) {
            if (index == 0)
                dock_bar_insert(dock, after + 1, NULL);
            dock_bar_insert(dock, after + 1, insert);
            return after + 1;
        }
        after = index;
    }
    dock_bar_insert(dock, after + 1, NULL);
    dock_bar_insert(dock, after + 1, insert);
    return after + 1;
}

void __attribute__((thiscall)) MfcDockBarRemovePlaceHolder(MfcDockBar *dock, MfcControlBar *bar) {
    void *id = HIWORD((UINT_PTR)bar) ? (void *)(UINT_PTR)GetDlgCtrlID(bar->window.handle) : bar;
    const int index = MfcDockBarFindBar(dock, id, -1);
    if (index > 0)
        dock_bar_remove(dock, index);
}

// 停駐前把停駐列與控制列的樣式對齊：浮動多列、可變大小、標題文字、停駐邊與全部框線。
static void dock_bar_adopt(MfcDockBar *dock, MfcControlBar *bar) {
    if (dock->floating && (bar->dock_style & bar_float_multi))
        dock->bar.bar_style |= bar_float_multi;
    dock->bar.bar_style = (dock->bar.bar_style & ~(DWORD)(bar_size_fixed | bar_size_dynamic)) |
        (bar->bar_style & (bar_size_fixed | bar_size_dynamic));
    if (!(dock->bar.bar_style & bar_float_multi)) {
        WCHAR title[260];
        GetWindowTextW(bar->window.handle, title, ARRAYSIZE(title));
        AfxSetWindowText(dock->bar.window.handle, title);
    }
    DWORD style = (bar->bar_style & ~(DWORD)bar_align_any) | (dock->bar.bar_style & bar_align_any) | bar_border_any;
    style = dock->floating ? style | bar_floating : style & ~(DWORD)bar_floating;
    MfcControlBarSetBarStyle(bar, style);
}

static int dock_bar_place(MfcDockBar *dock, MfcControlBar *bar, const RECT *screen, int index, BOOL insert) {
    if (screen) {
        RECT rect = *screen;
        MfcWindowScreenToClientRect(&dock->bar.window, &rect);
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        const POINT middle = {rect.left + width / 2, rect.top + height / 2};
        if (insert)
            index = MfcDockBarInsert(dock, bar, rect, middle);
        MfcWindowSetPosition(&bar->window, NULL, rect.left, rect.top, width, height,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    } else {
        if (insert) {
            dock_bar_add(dock, bar);
            dock_bar_add(dock, NULL);
        }
        MfcWindowSetPosition(&bar->window, NULL, -MfcAfxData.border_width, -MfcAfxData.border_height, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    }
    if (MfcWindowFromHandle(GetParent(bar->window.handle)) != &dock->bar.window)
        SetParent(bar->window.handle, dock->bar.window.handle);
    return index;
}

void __attribute__((thiscall)) MfcDockBarDockControlBar(MfcDockBar *dock, MfcControlBar *bar, const RECT *screen) {
    MFC_ENSURE(dock && bar);
    RECT bar_rect;
    GetWindowRect(bar->window.handle, &bar_rect);
    if (bar->dock_bar == dock && (!screen || EqualRect(screen, &bar_rect)))
        return;
    dock_bar_adopt(dock, bar);
    BOOL show = FALSE;
    if (bar->dock_bar != dock && IsWindowVisible(bar->window.handle)) {
        MfcWindowSetPosition(&bar->window, NULL, 0, 0, 0, 0, SWP_HIDEWINDOW | bar_swp_keep);
        show = TRUE;
    }
    const int index = dock_bar_place(dock, bar, screen, -1, TRUE);
    if (bar->dock_bar == dock)
        MfcDockBarRemoveControlBar(dock, bar, index, 0);
    else if (bar->dock_bar)
        MfcDockBarRemoveControlBar(bar->dock_bar, bar, -1, dock->floating && !bar->dock_bar->floating);
    bar->dock_bar = dock;
    if (show)
        MfcWindowSetPosition(&bar->window, NULL, 0, 0, 0, 0, SWP_SHOWWINDOW | bar_swp_keep);
    MfcDockBarRemovePlaceHolder(dock, bar);
    bar_delay_recalc(MfcControlBarGetDockingFrame(&dock->bar));
}

// 依保留位置把控制列放回原處（還原停駐狀態或切換停駐時使用）。
void __attribute__((thiscall)) MfcDockBarReDockControlBar(MfcDockBar *dock, MfcControlBar *bar, const RECT *screen) {
    MFC_ENSURE(dock && bar);
    RECT bar_rect;
    GetWindowRect(bar->window.handle, &bar_rect);
    if (bar->dock_bar == dock && (!screen || EqualRect(screen, &bar_rect)))
        return;
    dock_bar_adopt(dock, bar);
    const int index = MfcDockBarFindBar(dock, (MfcControlBar *)(UINT_PTR)GetDlgCtrlID(bar->window.handle), -1);
    if (index > 0)
        dock_bar_set(dock, index, bar);
    dock_bar_place(dock, bar, screen, index, index < 1);
    if (bar->dock_bar)
        MfcDockBarRemoveControlBar(bar->dock_bar, bar, -1, 0);
    bar->dock_bar = dock;
    bar_delay_recalc(MfcControlBarGetDockingFrame(&dock->bar));
}

// placeholder：1 留下保留位置；0 移除並清掉舊保留位置；-1 只移除。浮動停駐列清空時一併銷毀或隱藏迷你框架。
BOOL __attribute__((thiscall)) MfcDockBarRemoveControlBar(MfcDockBar *dock, MfcControlBar *bar, int exclude, int placeholder) {
    MFC_ENSURE(dock && bar);
    const int index = MfcDockBarFindBar(dock, bar, exclude);
    MFC_ENSURE(index > 0);
    if (placeholder == 1) {
        void *id = (void *)(UINT_PTR)GetDlgCtrlID(bar->window.handle);
        dock_bar_set(dock, index, id);
        if (MfcDockBarFindBar(dock, id, index) > 0)
            dock_bar_remove(dock, index);
    } else {
        dock_bar_remove(dock, index);
        if (placeholder != -1)
            MfcDockBarRemovePlaceHolder(dock, bar);
    }
    if (bar->dock_context) {
        MfcFrameWindow *frame = MfcControlBarGetDockingFrame(&dock->bar);
        if (dock->floating && !dock_bar_table(dock)->get_docked_visible_count(dock)) {
            if (!MfcDockBarGetDockedCount(dock)) {
                frame->window.vtable->destroy_window(&frame->window);
                return TRUE;
            }
            MfcWindowShow(&frame->window, SW_HIDE);
        } else {
            bar_delay_recalc(frame);
        }
    }
    return FALSE;
}

void __attribute__((thiscall)) MfcDockBarGetBarInfo(MfcDockBar *dock, MfcControlBarInfo *info) {
    info->dock_bar = TRUE;
    info->floating = dock->floating;
    if (dock->floating) {
        RECT rect = {0, 0, 0, 0};
        GetWindowRect(dock->bar.window.handle, &rect);
        info->point_pos.x = rect.left;
        info->point_pos.y = rect.top;
    }
    info->horz = (dock->bar.bar_style & bar_orient_horz) != 0;
    for (int index = 0; index < dock->bars.size; ++index) {
        const UINT_PTR value = (UINT_PTR)dock_bar_at(dock, index);
        UINT id = 0;
        if (value)
            id = HIWORD(value) ? (UINT)GetDlgCtrlID(((MfcControlBar *)value)->window.handle) : (LOWORD(value) | 0x10000u);
        MfcDWordArraySetAtGrow(&info->bar_ids, info->bar_ids.size, id);
    }
}

// 依識別碼清單重建停駐列：找到的控制列移過來，0x10000 旗標表示保留位置，0 為列尾。
void __attribute__((thiscall)) MfcDockBarSetBarInfo(MfcDockBar *dock, MfcControlBarInfo *info, MfcFrameWindow *frame) {
    int count = (int)info->bar_ids.size;
    const UINT *ids = info->bar_ids.data;
    while (count > 0 && (ids[count - 1] == 0 || ids[count - 1] == 0x10000u))
        --count;
    for (int index = 1; index < count; ++index) {
        const UINT id = ((const UINT *)info->bar_ids.data)[index];
        MfcControlBar *bar;
        if (id <= 0xffff) {
            bar = (MfcControlBar *)MfcFrameWindowGetControlBar(frame, id);
            if (bar) {
                if (GetParent(bar->window.handle) != dock->bar.window.handle)
                    SetParent(bar->window.handle, dock->bar.window.handle);
                if (bar->dock_bar)
                    MfcDockBarRemoveControlBar(bar->dock_bar, bar, -1, -1);
                MfcDockBarRemovePlaceHolder(dock, bar);
                bar->dock_bar = dock;
                DWORD style = (((bar->bar_style ^ dock->bar.bar_style) & bar_align_any) ^ bar->bar_style) | bar_border_any;
                style = dock->floating ? style | bar_floating : style & ~(DWORD)bar_floating;
                MfcControlBarSetBarStyle(bar, style);
                if (dock->floating) {
                    if (bar->dock_style & bar_float_multi)
                        dock->bar.bar_style |= bar_float_multi;
                    MfcFrameWindow *mini = MfcWindowGetParentFrame(&bar->window);
                    MFC_ENSURE(mini);
                    if (!mini->window.owner)
                        mini->window.owner = bar->window.handle;
                    if (bar->bar_style & bar_size_dynamic)
                        MfcWindowModifyStyle(&mini->window, bar_mini_four_thick_frame, 0, 0);
                }
                if (index == 1 && !(dock->bar.bar_style & bar_float_multi)) {
                    WCHAR title[260];
                    GetWindowTextW(bar->window.handle, title, ARRAYSIZE(title));
                    AfxSetWindowText(dock->bar.window.handle, title);
                }
            }
        } else {
            bar = (MfcControlBar *)(UINT_PTR)(id & 0xffff);
            MfcDockBarRemovePlaceHolder(dock, bar);
        }
        dock_bar_insert(dock, index, bar);
    }
    int size = (int)dock->bars.size;
    if (count < size && dock_bar_at(dock, count)) {
        dock_bar_insert(dock, count, NULL);
        ++size;
    }
    if (dock_bar_at(dock, size - 1))
        dock_bar_insert(dock, size, NULL);
}

// 逐列排放停駐的控制列：超出寬度的控制列換到新列，回傳停駐列需要的大小。
SIZE *__attribute__((thiscall)) MfcDockBarCalcFixedLayout(MfcControlBar *bar, SIZE *fixed, BOOL stretch, BOOL horz) {
    MfcDockBar *dock = (MfcDockBar *)bar;
    MFC_ENSURE(dock);
    MfcControlBarCalcFixedLayout(bar, fixed, stretch, horz);
    RECT frame_rect = {0, 0, 0, 0};
    if (!IsRectEmpty(&dock->layout_rect)) {
        frame_rect = dock->layout_rect;
        bar_table(bar)->calc_inside_rect(bar, &frame_rect, horz);
    } else {
        MfcFrameWindow *frame = MfcWindowGetParentFrame(&bar->window);
        MFC_ENSURE(frame);
        GetClientRect(frame->window.handle, &frame_rect);
    }
    const SIZE maximum = {frame_rect.right - frame_rect.left, frame_rect.bottom - frame_rect.top};
    MfcSizeParent layout = {0};
    layout.positions = dock->layout_query ? NULL : BeginDeferWindowPos((int)dock->bars.size);
    const int border_x = MfcAfxData.border_width, border_y = MfcAfxData.border_height;
    POINT point = {-border_x, -border_y};
    int width = 0;
    BOOL wrapped = FALSE;
    for (int index = 0; index < dock->bars.size; ++index) {
        MfcControlBar *docked = MfcDockBarGetDockedControlBar(dock, index);
        void *value = dock_bar_at(dock, index);
        if (docked) {
            if (bar_table(docked)->is_visible(docked)) {
                DWORD mode;
                if ((docked->bar_style & (bar_size_dynamic | bar_floating)) == (bar_size_dynamic | bar_floating))
                    mode = bar_lm_horz | bar_lm_mru_width;
                else
                    mode = docked->bar_style & bar_orient_horz ? bar_lm_horz | bar_lm_horz_dock : bar_lm_vert_dock;
                SIZE size;
                bar_table(docked)->calc_dynamic_layout(docked, &size, -1, mode);
                RECT rect = {point.x, point.y, point.x + size.cx, point.y + size.cy}, current;
                bar_window_rect_in(&docked->window, &bar->window, &current);
                if (horz) {
                    if (current.left > rect.left && !dock->floating)
                        OffsetRect(&rect, current.left - rect.left, 0);
                    if (rect.right > maximum.cx && !dock->floating) {
                        int x = maximum.cx - (rect.right - rect.left - border_x);
                        if (x < point.x)
                            x = point.x;
                        OffsetRect(&rect, x - rect.left, 0);
                    }
                    if (wrapped) {
                        wrapped = FALSE;
                        OffsetRect(&rect, -(rect.left + border_x), 0);
                    } else if (rect.left >= maximum.cx - border_x && index > 0 && dock_bar_at(dock, index - 1)) {
                        dock_bar_insert(dock, index, NULL);
                        docked = NULL;
                        value = NULL;
                        wrapped = TRUE;
                    }
                } else {
                    if (current.top > rect.top && !dock->floating)
                        OffsetRect(&rect, 0, current.top - rect.top);
                    if (rect.bottom > maximum.cy && !dock->floating) {
                        int y = maximum.cy - (rect.bottom - rect.top - border_y);
                        if (y < point.y)
                            y = point.y;
                        OffsetRect(&rect, 0, y - rect.top);
                    }
                    if (wrapped) {
                        wrapped = FALSE;
                        OffsetRect(&rect, 0, -(rect.top + border_y));
                    } else if (rect.top >= maximum.cy - border_y && index > 0 && dock_bar_at(dock, index - 1)) {
                        dock_bar_insert(dock, index, NULL);
                        docked = NULL;
                        value = NULL;
                        wrapped = TRUE;
                    }
                }
                if (!wrapped) {
                    if (!EqualRect(&rect, &current)) {
                        if (!dock->layout_query && !(docked->bar_style & bar_floating) && docked->dock_context)
                            docked->dock_context->mru_dock_pos = rect;
                        MfcRepositionWindow(&layout, docked->window.handle, &rect);
                    }
                    if (horz) {
                        point.x = rect.left + size.cx - border_x;
                        if (width < size.cy)
                            width = size.cy;
                    } else {
                        point.y = rect.top + size.cy - border_y;
                        if (width < size.cx)
                            width = size.cx;
                    }
                }
            }
            if (docked && !wrapped) {
                bar_table(docked)->recalc_delay_show(docked, &layout);
                continue;
            }
            if (docked)
                continue;
        }
        if (!docked && !value && width) {
            // 列尾：累計列寬並更新需要的大小。
            if (horz) {
                point.y += width - border_y;
                if (fixed->cx < point.x)
                    fixed->cx = point.x;
                if (fixed->cy < point.y)
                    fixed->cy = point.y;
                point.x = -border_x;
            } else {
                point.x += width - border_x;
                if (fixed->cx < point.x)
                    fixed->cx = point.x;
                if (fixed->cy < point.y)
                    fixed->cy = point.y;
                point.y = -border_y;
            }
            width = 0;
        }
    }
    if (!dock->layout_query && layout.positions)
        EndDeferWindowPos(layout.positions);
    RECT inside;
    SetRectEmpty(&inside);
    bar_table(bar)->calc_inside_rect(bar, &inside, horz);
    if ((!stretch || !horz) && fixed->cx)
        fixed->cx += inside.left - inside.right;
    if ((!stretch || horz) && fixed->cy)
        fixed->cy += inside.top - inside.bottom;
    return fixed;
}

// 以 ReBar 背景鋪滿停駐列（延伸到工作區邊緣以免主題邊框露出）；無主題時交給預設處理。
BOOL __attribute__((thiscall)) MfcDockBarOnEraseBkgnd(MfcDockBar *dock, MfcDC *dc) {
    MFC_ENSURE(dc);
    RECT rect = {0, 0, 0, 0};
    GetClientRect(dock->bar.window.handle, &rect);
    if (dock->bar.rebar_theme) {
        if (IsThemeBackgroundPartiallyTransparent(dock->bar.rebar_theme, bar_rebar_background, 0))
            DrawThemeParentBackground(dock->bar.window.handle, dc->handle, &rect);
        RECT work = {0, 0, 0, 0};
        SetRectEmpty(&work);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        rect.right = work.right > rect.right + 1 ? work.right : rect.right + 1;
        --rect.top;
        rect.bottom = work.bottom > rect.bottom + 1 ? work.bottom : rect.bottom + 1;
        if (SUCCEEDED(DrawThemeBackground(dock->bar.rebar_theme, dc->handle, bar_rebar_background, 0, &rect, NULL)))
            return TRUE;
    }
    return (BOOL)MfcWindowDefault(&dock->bar.window);
}

void __attribute__((thiscall)) MfcDockBarOnNcCalcSize(MfcDockBar *dock, BOOL calc, NCCALCSIZE_PARAMS *params) {
    (void)calc;
    RECT inside;
    SetRectEmpty(&inside);
    bar_table(&dock->bar)->calc_inside_rect(&dock->bar, &inside, dock->bar.bar_style & bar_orient_horz);
    params->rgrc[0].left += inside.left;
    params->rgrc[0].top += inside.top;
    params->rgrc[0].right += inside.right;
    params->rgrc[0].bottom += inside.bottom;
}

void __attribute__((thiscall)) MfcDockBarOnNcPaint(MfcDockBar *dock) { MfcControlBarEraseNonClient(&dock->bar); }

void __attribute__((thiscall)) MfcDockBarOnPaint(MfcDockBar *dock) {
    MfcPaintDC paint;
    MfcPaintDCConstruct(&paint, &dock->bar.window);
    if (bar_table(&dock->bar)->is_visible(&dock->bar) && dock_bar_table(dock)->get_docked_visible_count(dock))
        bar_table(&dock->bar)->do_paint(&dock->bar, &paint.dc);
    MfcPaintDCDestruct(&paint);
}

// 版面查詢（沒有 HDWP）期間只計算大小、不移動控制列；可用矩形暫存供 CalcFixedLayout 使用。
LRESULT __attribute__((thiscall)) MfcDockBarOnSizeParent(MfcDockBar *dock, WPARAM wparam, LPARAM lparam) {
    const MfcSizeParent *layout = (const MfcSizeParent *)lparam;
    const BOOL query = dock->layout_query;
    const RECT saved = dock->layout_rect;
    dock->layout_query = layout->positions == NULL;
    CopyRect(&dock->layout_rect, &layout->remaining);
    const LRESULT result = MfcControlBarOnSizeParent(&dock->bar, wparam, lparam);
    dock->layout_query = query;
    dock->layout_rect = saved;
    return result;
}

// 停駐列的框線由非工作區處理，大小改變時不必重畫框線。
void __attribute__((thiscall)) MfcDockBarOnWindowPosChanging(MfcDockBar *dock, WINDOWPOS *position) {
    const DWORD style = dock->bar.bar_style;
    dock->bar.bar_style = style & ~(DWORD)bar_border_any;
    MfcControlBarOnWindowPosChanging(&dock->bar, position);
    dock->bar.bar_style = style;
}

const MfcMessageMap *WINAPI MfcDockBarThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_NCCALCSIZE, 0, 0, 0, 51, MfcDockBarOnNcCalcSize},
        {WM_NCPAINT, 0, 0, 0, 19, MfcDockBarOnNcPaint},
        {WM_WINDOWPOSCHANGING, 0, 0, 0, 52, MfcDockBarOnWindowPosChanging},
        {WM_PAINT, 0, 0, 0, 19, MfcDockBarOnPaint},
        {WM_ERASEBKGND, 0, 0, 0, 1, MfcDockBarOnEraseBkgnd},
        {bar_wm_size_parent, 0, 0, 0, 14, MfcDockBarOnSizeParent},
        {0},
    };
    static const MfcMessageMap map = {MfcControlBarThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *__attribute__((thiscall)) dock_bar_message_map(const void *object) {
    (void)object;
    return MfcDockBarThisMessageMap();
}

static const MfcDockBarVtable dock_bar_vtable = {
    .bar = {
        .window = {
            .runtime_class = dock_bar_runtime_class, .destroy = delete_dock_bar,
            .message_map = dock_bar_message_map,
            MFC_CONTROL_BAR_WINDOW_METHODS,
        },
        MFC_CONTROL_BAR_COMMON_SLOTS,
        .calc_fixed_layout = MfcDockBarCalcFixedLayout, .calc_dynamic_layout = MfcControlBarCalcDynamicLayout,
        .on_update_cmd_ui = (void (__attribute__((thiscall)) *)(MfcControlBar *, MfcFrameWindow *, BOOL))MfcDefault_ret_8,
        .do_paint = (void (__attribute__((thiscall)) *)(MfcControlBar *, MfcDC *))MfcDefault_ret_4,
        .draw_borders = MfcControlBarDrawBorders,
        .is_dock_bar = (BOOL (__attribute__((thiscall)) *)(const MfcControlBar *))MfcDefault_one_0,
        .on_bar_style_change = (void (__attribute__((thiscall)) *)(MfcControlBar *, DWORD, DWORD))MfcDefault_ret_8,
    },
    .create = MfcDockBarCreate, .get_docked_visible_count = MfcDockBarGetDockedVisibleCount,
};

// ---- CFrameWnd：控制列清單 ----

void __attribute__((thiscall)) MfcFrameWindowRemoveControlBar(MfcFrameWindow *frame, MfcControlBar *bar) {
    POSITION position = MfcObListFind(&frame->control_bars, bar, NULL);
    if (position)
        MfcObListRemoveAt(&frame->control_bars, position);
}
