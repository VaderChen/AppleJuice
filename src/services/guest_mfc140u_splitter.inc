// CSplitterWnd：靜態與動態分割視窗。窗格依列／欄資訊排版，分割列可用滑鼠或鍵盤拖曳；
// 同一列（欄）的窗格共用分割視窗建立的捲軸控制項。動態分割視窗最多 2×2，拖曳分割方塊新增列或欄，
// 把分割列拖到最小尺寸以下則移除該列或欄。

enum {
    splitter_dynamic_split = 0x0001,       // SPLS_DYNAMIC_SPLIT
    splitter_size_box = 0xea20,            // AFX_IDW_SIZE_BOX
    splitter_lock = 9,                     // CRIT_SPLITTERWND
    splitter_edge = 1,                     // CX_BORDER／CY_BORDER
    splitter_default_size = 7,             // 分割列寬度與間隔的預設值
    splitter_default_border = 2,
    // 分割視窗附帶的游標資源（AFX_IDC_*）；找不到時改用系統游標。
    splitter_cursor_rows = 0x7905, splitter_cursor_columns = 0x7904, splitter_cursor_both = 0x7903,
};

// ESplitType：OnDrawSplitter 的繪製種類。
enum { split_box = 0, split_bar = 1, split_intersection = 2, split_border = 3 };

// HitTest 的結果：分割方塊、列分割列（vSplitterBar，上下移動）、欄分割列（hSplitterBar，左右移動）與交點。
enum {
    hit_none = 0, hit_row_box = 1, hit_column_box = 2, hit_both_boxes = 3,
    hit_row_bar = 101, hit_row_bar_last = 115,
    hit_column_bar = 201, hit_column_bar_last = 215,
    hit_intersection = 301, hit_intersection_last = 525,
};

// CSplitterWnd::CRowColInfo。
typedef struct MfcSplitterRowCol {
    int min_size, ideal_size, current_size;
} MfcSplitterRowCol;

typedef struct MfcSplitterWnd {
    MfcWindow window;
    const MfcRuntimeClass *dynamic_view_class;
    int max_rows, max_cols;
    SIZE splitter, border_share, gap, border;
    int rows, cols;
    BOOL has_hscroll, has_vscroll;
    MfcSplitterRowCol *col_info, *row_info;
    BOOL tracking, tracking2;
    POINT track_offset;
    RECT limit, tracker, tracker2;
    int track_hit;
} MfcSplitterWnd;

_Static_assert(sizeof(MfcWindow) == 0x80 && sizeof(MfcSplitterRowCol) == 12, "x86 CWnd and CRowColInfo");
_Static_assert(sizeof(MfcSplitterWnd) == 0x108 && offsetof(MfcSplitterWnd, splitter) == 0x8c &&
               offsetof(MfcSplitterWnd, gap) == 0x9c && offsetof(MfcSplitterWnd, rows) == 0xac &&
               offsetof(MfcSplitterWnd, col_info) == 0xbc && offsetof(MfcSplitterWnd, tracking) == splitter_tracking_offset &&
               offsetof(MfcSplitterWnd, track_offset) == 0xcc && offsetof(MfcSplitterWnd, limit) == 0xd4 &&
               offsetof(MfcSplitterWnd, tracker2) == 0xf4 && offsetof(MfcSplitterWnd, track_hit) == 0x104,
               "x86 CSplitterWnd");

typedef struct MfcSplitterVtable {
    MfcWindowVtable window;
    BOOL (MFC_THISCALL *create)(MfcSplitterWnd *, MfcWindow *, int, int, SIZE, MfcCreateContext *, DWORD, UINT);
    BOOL (MFC_THISCALL *create_static)(MfcSplitterWnd *, MfcWindow *, int, int, DWORD, UINT);
    BOOL (MFC_THISCALL *create_view)(MfcSplitterWnd *, int, int, const MfcRuntimeClass *, SIZE, MfcCreateContext *);
    void (MFC_THISCALL *recalc_layout)(MfcSplitterWnd *);
    void (MFC_THISCALL *on_draw_splitter)(MfcSplitterWnd *, MfcDC *, int, const RECT *);
    void (MFC_THISCALL *on_invert_tracker)(MfcSplitterWnd *, const RECT *);
    void (MFC_THISCALL *on_draw)(MfcSplitterWnd *, MfcDC *);
    BOOL (MFC_THISCALL *create_scrollbar_ctrl)(MfcSplitterWnd *, DWORD, UINT);
    void (MFC_THISCALL *delete_view)(MfcSplitterWnd *, int, int);
    BOOL (MFC_THISCALL *split_row)(MfcSplitterWnd *, int);
    BOOL (MFC_THISCALL *split_column)(MfcSplitterWnd *, int);
    void (MFC_THISCALL *delete_row)(MfcSplitterWnd *, int);
    void (MFC_THISCALL *delete_column)(MfcSplitterWnd *, int);
    MfcWindow *(MFC_THISCALL *get_active_pane)(MfcSplitterWnd *, int *, int *);
    void (MFC_THISCALL *set_active_pane)(MfcSplitterWnd *, int, int, MfcWindow *);
    BOOL (MFC_THISCALL *can_activate_next)(MfcSplitterWnd *, BOOL);
    void (MFC_THISCALL *activate_next)(MfcSplitterWnd *, BOOL);
    BOOL (MFC_THISCALL *do_keyboard_split)(MfcSplitterWnd *);
    BOOL (MFC_THISCALL *do_scroll)(MfcSplitterWnd *, MfcView *, UINT, BOOL);
    BOOL (MFC_THISCALL *do_scroll_by)(MfcSplitterWnd *, MfcView *, SIZE, BOOL);
    int (MFC_THISCALL *hit_test)(const MfcSplitterWnd *, POINT);
    void (MFC_THISCALL *get_inside_rect)(const MfcSplitterWnd *, RECT *);
    void (MFC_THISCALL *get_hit_rect)(MfcSplitterWnd *, int, RECT *);
    void (MFC_THISCALL *track_row_size)(MfcSplitterWnd *, int, int);
    void (MFC_THISCALL *track_column_size)(MfcSplitterWnd *, int, int);
    void (MFC_THISCALL *draw_all_split_bars)(MfcSplitterWnd *, MfcDC *, int, int);
    void (MFC_THISCALL *set_split_cursor)(MfcSplitterWnd *, int);
    void (MFC_THISCALL *start_tracking)(MfcSplitterWnd *, int);
    void (MFC_THISCALL *stop_tracking)(MfcSplitterWnd *, BOOL);
} MfcSplitterVtable;

_Static_assert(sizeof(MfcWindowVtable) == 91 * 4 && offsetof(MfcSplitterVtable, create) == 91 * 4 &&
               offsetof(MfcSplitterVtable, can_activate_next) == splitter_can_activate_next_slot * 4 &&
               offsetof(MfcSplitterVtable, activate_next) == splitter_activate_next_slot * 4 &&
               offsetof(MfcSplitterVtable, do_keyboard_split) == splitter_keyboard_split_slot * 4 &&
               offsetof(MfcSplitterVtable, do_scroll_by) == splitter_scroll_by_slot * 4 &&
               sizeof(MfcSplitterVtable) == 120 * 4,
               "x86 CSplitterWnd vtable");

static const MfcSplitterVtable splitter_vtable;

static const MfcSplitterVtable *splitter_methods(const MfcSplitterWnd *splitter) {
    return (const MfcSplitterVtable *)splitter->window.vtable;
}

static int rect_width(const RECT *rect) { return rect->right - rect->left; }
static int rect_height(const RECT *rect) { return rect->bottom - rect->top; }

static BOOL hit_moves_rows(int hit) { return hit == hit_row_box || (hit >= hit_row_bar && hit <= hit_row_bar_last); }
static BOOL hit_moves_columns(int hit) {
    return hit == hit_column_box || (hit >= hit_column_bar && hit <= hit_column_bar_last);
}
static BOOL hit_is_intersection(int hit) { return hit >= hit_intersection && hit <= hit_intersection_last; }

static MfcWindow *splitter_item(MfcSplitterWnd *splitter, int id) { return view_dialog_item(&splitter->window, id); }

static BOOL splitter_is_dynamic(const MfcSplitterWnd *splitter) {
    return (MfcWindowGetStyle(&splitter->window) & splitter_dynamic_split) != 0;
}

// 分割視窗的命令、作用中窗格與焦點都經由上層框架；沒有框架時視為無效引數。
static MfcFrameWindow *splitter_frame(const MfcSplitterWnd *splitter) {
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&splitter->window);
    MFC_ENSURE(frame);
    return frame;
}

static void splitter_inside_client(const MfcSplitterWnd *splitter, RECT *client) {
    GetClientRect(splitter->window.handle, client);
    InflateRect(client, -splitter->border.cx, -splitter->border.cy);
}

static void window_set_id(MfcWindow *window, int id) { SetWindowLongW(window->handle, GWL_ID, id); }

// ---- 建構、解構與執行期類別 ----

MfcSplitterWnd *MFC_THISCALL MfcSplitterWndConstruct(MfcSplitterWnd *splitter) {
    MfcWindowInit(&splitter->window);
    splitter->window.vtable = &splitter_vtable.window;
    splitter->dynamic_view_class = NULL;
    splitter->max_rows = splitter->max_cols = 0;
    splitter->splitter = splitter->gap = (SIZE){splitter_default_size, splitter_default_size};
    splitter->border_share = (SIZE){0, 0};
    splitter->border = (SIZE){splitter_default_border, splitter_default_border};
    splitter->rows = splitter->cols = 0;
    splitter->has_hscroll = splitter->has_vscroll = FALSE;
    splitter->col_info = splitter->row_info = NULL;
    splitter->tracking = splitter->tracking2 = FALSE;
    splitter->track_offset = (POINT){0, 0};
    splitter->limit = splitter->tracker = splitter->tracker2 = (RECT){0, 0, 0, 0};
    splitter->track_hit = hit_none;
    return splitter;
}

void MFC_THISCALL MfcSplitterWndDestruct(MfcSplitterWnd *splitter) {
    splitter->window.vtable = &splitter_vtable.window;
    MfcOperatorDelete(splitter->row_info);
    MfcOperatorDelete(splitter->col_info);
    MfcWindowDestroy(&splitter->window);
}

static MfcWindow *MFC_THISCALL delete_splitter(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcSplitterWndDestruct, sizeof(MfcSplitterWnd));
}

static const MfcRuntimeClass *MFC_THISCALL splitter_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CSplitterWnd;
}

// ---- 建立 ----

// new CRowColInfo[count]：位元組數溢位時要求最大配置量，讓 operator new 以記憶體例外失敗。
static MfcSplitterRowCol *splitter_new_info(int count, int minimum) {
    const unsigned long long bytes = (unsigned long long)(unsigned)count * sizeof(MfcSplitterRowCol);
    MfcSplitterRowCol *info = mfc_allocate(bytes > SIZE_MAX ? SIZE_MAX : bytes ? (size_t)bytes : 1);
    for (int index = 0; index < count; ++index)
        info[index] = (MfcSplitterRowCol){minimum, minimum, -1};
    return info;
}

typedef struct SplitterAttachCall {
    MfcSplitterWnd *splitter;
    SIZE minimum;
    DWORD style;
} SplitterAttachCall;

void MFC_THISCALL MfcSplitterWndSetScrollStyle(MfcSplitterWnd *splitter, DWORD style);

static void splitter_attach_parts(void *context) {
    SplitterAttachCall *call = context;
    MfcSplitterWnd *splitter = call->splitter;
    splitter->col_info = splitter_new_info(splitter->max_cols, call->minimum.cx);
    splitter->row_info = splitter_new_info(splitter->max_rows, call->minimum.cy);
    MfcSplitterWndSetScrollStyle(splitter, call->style);
}

// 以 MDI 框架的視窗類別（不清除背景）建立隱藏的分割視窗，再配置列／欄資訊並依樣式建立共用捲軸。
// 捲軸樣式位元只用來決定共用捲軸，分割視窗本身不帶捲軸與外框。
BOOL MFC_THISCALL MfcSplitterWndCreateCommon(MfcSplitterWnd *splitter, MfcWindow *parent, SIZE minimum, DWORD style,
                                             UINT id) {
    MFC_ENSURE(parent);
    const DWORD create_style = style & ~(WS_HSCROLL | WS_VSCROLL | WS_BORDER);
    AfxEndDeferRegisterClass(mfc_reg_mdiframe);
    if (!splitter->window.vtable->create_ex(&splitter->window, 0, mfc_class_mdi_frame, NULL, create_style, 0, 0, 0, 0,
                                            parent->handle, (HMENU)(UINT_PTR)id, NULL))
        return FALSE;
    SplitterAttachCall call = {splitter, minimum, style};
    MfcException *exception = mfc_call_guarded(splitter_attach_parts, &call, NULL);
    if (exception) {
        splitter->window.vtable->destroy_window(&splitter->window);
        MfcExceptionDelete(exception);
        return FALSE;
    }
    return TRUE;
}

BOOL MFC_THISCALL MfcSplitterWndCreate(MfcSplitterWnd *splitter, MfcWindow *parent, int max_rows, int max_cols,
                                       SIZE minimum, MfcCreateContext *context, DWORD style, UINT id) {
    MFC_ENSURE(context);
    splitter->max_rows = max_rows;
    splitter->max_cols = max_cols;
    splitter->rows = splitter->cols = 1;
    if (!MfcSplitterWndCreateCommon(splitter, parent, minimum, style, id))
        return FALSE;
    splitter->dynamic_view_class = context->new_view_class;
    if (!splitter_methods(splitter)->create_view(splitter, 0, 0, splitter->dynamic_view_class, minimum, context)) {
        splitter->window.vtable->destroy_window(&splitter->window);
        return FALSE;
    }
    splitter->col_info[0].ideal_size = minimum.cx;
    splitter->row_info[0].ideal_size = minimum.cy;
    return TRUE;
}

BOOL MFC_THISCALL MfcSplitterWndCreateStatic(MfcSplitterWnd *splitter, MfcWindow *parent, int rows, int cols,
                                             DWORD style, UINT id) {
    splitter->rows = splitter->max_rows = rows;
    splitter->cols = splitter->max_cols = cols;
    return MfcSplitterWndCreateCommon(splitter, parent, (SIZE){0, 0}, style, id) != FALSE;
}

typedef struct SplitterNewPaneCall {
    const MfcRuntimeClass *view_class;
    MfcWindow *pane;
} SplitterNewPaneCall;

static void splitter_new_pane(void *context) {
    SplitterNewPaneCall *call = context;
    call->pane = MfcRuntimeClassCreateObject(call->view_class);
    if (!call->pane)
        AfxThrowMemoryException();
}

int MFC_THISCALL MfcSplitterWndIdFromRowCol(const MfcSplitterWnd *splitter, int row, int col);

// 窗格以 WS_CHILD|WS_VISIBLE 建立在正確大小、待 RecalcLayout 定位。未提供建立內容時，
// 以目前作用中的檢視與其文件、文件範本補一份，建立後送 WM_INITIALUPDATE。
BOOL MFC_THISCALL MfcSplitterWndCreateView(MfcSplitterWnd *splitter, int row, int col, const MfcRuntimeClass *view_class,
                                           SIZE initial, MfcCreateContext *context) {
    splitter->col_info[col].ideal_size = initial.cx;
    splitter->row_info[row].ideal_size = initial.cy;
    MfcCreateContext generated = {0};
    BOOL initial_update = FALSE;
    if (!context) {
        MfcWindow *active = splitter_methods(splitter)->get_active_pane(splitter, NULL, NULL);
        if (active && MfcObjectIsKindOf(active, MfcClassCView())) {
            MfcView *view = (MfcView *)active;
            generated.last_view = view;
            generated.current_document = view->document;
            if (view->document)
                generated.new_doc_template = view->document->doc_template;
        }
        context = &generated;
        initial_update = TRUE;
    }
    SplitterNewPaneCall call = {view_class, NULL};
    MfcException *exception = mfc_call_guarded(splitter_new_pane, &call, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        return FALSE;
    }
    MfcWindow *pane = call.pane;
    const RECT rect = {0, 0, initial.cx, initial.cy};
    // 建立失敗時窗格物件由其 PostNcDestroy 清除。
    if (!pane->vtable->create(pane, NULL, NULL, WS_CHILD | WS_VISIBLE, &rect, &splitter->window,
                              (UINT)MfcSplitterWndIdFromRowCol(splitter, row, col), context))
        return FALSE;
    if (initial_update)
        SendMessageW(pane->handle, view_wm_initial_update, 0, 0);
    return TRUE;
}

BOOL MFC_THISCALL MfcSplitterWndCreateScrollBarCtrl(MfcSplitterWnd *splitter, DWORD style, UINT id) {
    return CreateWindowExW(0, L"SCROLLBAR", NULL, style | WS_VISIBLE | WS_CHILD, 0, 0, 1, 1, splitter->window.handle,
                           (HMENU)(UINT_PTR)id, AfxGetModuleState()->instance, NULL) != NULL;
}

// ---- 窗格與列／欄資訊 ----

int MFC_THISCALL MfcSplitterWndIdFromRowCol(const MfcSplitterWnd *splitter, int row, int col) {
    (void)splitter;
    return view_first_pane + row * 16 + col;
}

MfcWindow *MFC_THISCALL MfcSplitterWndGetPane(const MfcSplitterWnd *splitter, int row, int col) {
    return view_dialog_item((MfcWindow *)&splitter->window, MfcSplitterWndIdFromRowCol(splitter, row, col));
}

BOOL MFC_THISCALL MfcSplitterWndIsChildPane(MfcSplitterWnd *splitter, MfcWindow *window, int *row, int *col) {
    MFC_ENSURE(window);
    const UINT id = (UINT)GetDlgCtrlID(window->handle);
    if (IsChild(splitter->window.handle, window->handle) && id >= view_first_pane &&
        id <= view_first_pane + view_pane_span) {
        if (row)
            *row = (int)((id - view_first_pane) / 16);
        if (col)
            *col = (int)((id - view_first_pane) % 16);
        return TRUE;
    }
    if (row)
        *row = -1;
    if (col)
        *col = -1;
    return FALSE;
}

void MFC_THISCALL MfcSplitterWndGetRowInfo(const MfcSplitterWnd *splitter, int row, int *current, int *minimum) {
    *current = splitter->row_info[row].current_size;
    *minimum = splitter->row_info[row].min_size;
}

void MFC_THISCALL MfcSplitterWndSetRowInfo(MfcSplitterWnd *splitter, int row, int ideal, int minimum) {
    splitter->row_info[row].ideal_size = ideal;
    splitter->row_info[row].min_size = minimum;
}

void MFC_THISCALL MfcSplitterWndGetColumnInfo(const MfcSplitterWnd *splitter, int col, int *current, int *minimum) {
    *current = splitter->col_info[col].current_size;
    *minimum = splitter->col_info[col].min_size;
}

void MFC_THISCALL MfcSplitterWndSetColumnInfo(MfcSplitterWnd *splitter, int col, int ideal, int minimum) {
    splitter->col_info[col].ideal_size = ideal;
    splitter->col_info[col].min_size = minimum;
}

DWORD MFC_THISCALL MfcSplitterWndGetScrollStyle(const MfcSplitterWnd *splitter) {
    return (splitter->has_hscroll ? WS_HSCROLL : 0) | (splitter->has_vscroll ? WS_VSCROLL : 0);
}

// 依 WS_HSCROLL／WS_VSCROLL 顯示或隱藏每欄、每列的共用捲軸（不存在就建立），兩向都有時另建停用的尺寸方塊。
// 新版面要等呼叫端執行 RecalcLayout 才生效。
static MfcWindow *splitter_ensure_bar(MfcSplitterWnd *splitter, DWORD style, int id) {
    MfcWindow *bar = splitter_item(splitter, id);
    if (!bar) {
        if (!splitter_methods(splitter)->create_scrollbar_ctrl(splitter, style, (UINT)id))
            AfxThrowResourceException();
        bar = splitter_item(splitter, id);
    }
    return bar;
}

void MFC_THISCALL MfcSplitterWndSetScrollStyle(MfcSplitterWnd *splitter, DWORD style) {
    style &= WS_HSCROLL | WS_VSCROLL;
    if (MfcSplitterWndGetScrollStyle(splitter) == style)
        return;
    splitter->has_hscroll = (style & WS_HSCROLL) != 0;
    splitter->has_vscroll = (style & WS_VSCROLL) != 0;
    for (int col = 0; col < splitter->cols; ++col)
        MfcWindowShow(splitter_ensure_bar(splitter, SBS_HORZ, view_first_hscroll + col),
                      splitter->has_hscroll ? SW_SHOW : SW_HIDE);
    for (int row = 0; row < splitter->rows; ++row)
        MfcWindowShow(splitter_ensure_bar(splitter, SBS_VERT, view_first_vscroll + row),
                      splitter->has_vscroll ? SW_SHOW : SW_HIDE);
    if (splitter->has_hscroll && splitter->has_vscroll) {
        MfcWindowShow(splitter_ensure_bar(splitter, SBS_SIZEBOX | WS_DISABLED, splitter_size_box), SW_SHOW);
    } else {
        MfcWindow *box = splitter_item(splitter, splitter_size_box);
        if (box)
            box->vtable->destroy_window(box);
    }
}

// ---- 版面 ----

void MFC_THISCALL MfcSplitterWndGetInsideRect(const MfcSplitterWnd *splitter, RECT *rect) {
    splitter_inside_client(splitter, rect);
    if (splitter->has_vscroll)
        rect->right -= MfcAfxData.vscroll_width - splitter_edge;
    if (splitter->has_hscroll)
        rect->bottom -= MfcAfxData.hscroll_height - splitter_edge;
}

// 以理想大小分配一個方向的空間：前面的列／欄取理想值（低於最小值則隱藏），最後一個取其餘；
// 空間不足時把剩餘量併入前一個，並保留分割列的寬度。
static void splitter_layout_row_col(MfcSplitterRowCol *info, int count, int size, int splitter_size) {
    const int border = MfcAfxData.border_width;
    if (size < 0)
        size = 0;
    for (int index = 0; index < count - 1; ++index) {
        if (info[index].ideal_size < info[index].min_size)
            info[index].ideal_size = 0;
        info[index].current_size = info[index].ideal_size;
    }
    info[count - 1].current_size = INT_MAX;
    for (int index = 0; index < count; ++index) {
        MfcSplitterRowCol *current = &info[index];
        if (size == 0) {
            current->current_size = 0;
            continue;
        }
        if (size < current->min_size && index != 0) {
            current->current_size = 0;
            info[index - 1].current_size += size + border;
            size = 0;
        } else if (current->current_size == 0) {
            if (index != 0)
                current->current_size = 0;
        } else if (size < current->current_size) {
            current->current_size = size;
            size = 0;
        } else {
            size -= current->current_size;
        }
        if (index != count - 1) {
            if (size > splitter_size) {
                size -= splitter_size;
            } else {
                current->current_size += size;
                if (current->current_size > splitter_size - border)
                    current->current_size -= splitter_size - border;
                size = 0;
            }
        }
    }
}

// 把子視窗的工作區放到指定位置；分割視窗與 WS_EX_CLIENTEDGE 窗格的外框位於指定範圍外。
// 捲軸空間不足時改加 WS_BORDER，至少畫出外框。
static void splitter_defer_client_pos(MfcSizeParent *layout, MfcWindow *window, int x, int y, int cx, int cy,
                                      BOOL scrollbar) {
    MFC_ENSURE(window && window->handle);
    if (scrollbar) {
        const BOOL need_border = cx <= splitter_edge || cy <= splitter_edge;
        MfcWindowModifyStyle(window, need_border ? 0 : WS_BORDER, need_border ? WS_BORDER : 0, 0);
    }
    RECT rect = {x, y, x + cx, y + cy};
    if ((MfcWindowGetExStyle(window) & WS_EX_CLIENTEDGE) || MfcObjectIsKindOf(window, MfcClassCSplitterWnd()))
        InflateRect(&rect, MfcAfxData.border_width, MfcAfxData.border_height);
    RECT old = {0, 0, 0, 0};
    GetWindowRect(window->handle, &old);
    MapWindowPoints(NULL, GetParent(window->handle), (POINT *)&old, 2);
    if (!EqualRect(&rect, &old))
        MfcRepositionWindow(layout, window->handle, &rect);
}

// 尺寸方塊所在的可調整大小父視窗：自己或父視窗需有 WS_THICKFRAME、未最大化，且工作區右下角與分割視窗重合。
MfcWindow *MFC_THISCALL MfcSplitterWndGetSizingParent(MfcSplitterWnd *splitter) {
    RECT client = {0, 0, 0, 0};
    GetClientRect(splitter->window.handle, &client);
    MfcWindow *parent = &splitter->window;
    if (!(MfcWindowGetStyle(parent) & WS_THICKFRAME))
        parent = MfcWindowFromHandle(GetParent(splitter->window.handle));
    if (!parent || (MfcWindowGetStyle(parent) & (WS_THICKFRAME | WS_MAXIMIZE)) != WS_THICKFRAME)
        return NULL;
    RECT rect = {0, 0, 0, 0};
    GetClientRect(parent->handle, &rect);
    MapWindowPoints(parent->handle, splitter->window.handle, (POINT *)&rect, 2);
    return client.right == rect.right && client.bottom == rect.bottom ? parent : NULL;
}

void MFC_THISCALL MfcSplitterWndRecalcLayout(MfcSplitterWnd *splitter) {
    RECT client, inside;
    splitter_inside_client(splitter, &client);
    splitter_methods(splitter)->get_inside_rect(splitter, &inside);
    splitter_layout_row_col(splitter->col_info, splitter->cols, rect_width(&inside), splitter->gap.cx);
    splitter_layout_row_col(splitter->row_info, splitter->rows, rect_height(&inside), splitter->gap.cy);

    MfcSizeParent layout = {.positions = BeginDeferWindowPos((splitter->cols + 1) * (splitter->rows + 1) + 1)};
    const int bar_width = client.right - inside.right, bar_height = client.bottom - inside.bottom;
    if (splitter->has_hscroll && splitter->has_vscroll) {
        MfcWindow *box = splitter_item(splitter, splitter_size_box);
        MFC_ENSURE(box);
        const BOOL sizing = MfcSplitterWndGetSizingParent(splitter) != NULL;
        if (MfcWindowModifyStyle(box, SBS_SIZEGRIP | SBS_SIZEBOX, sizing ? SBS_SIZEGRIP : SBS_SIZEBOX, 0))
            InvalidateRect(box->handle, NULL, TRUE);
        EnableWindow(box->handle, sizing);
        splitter_defer_client_pos(&layout, box, inside.right, inside.bottom, bar_width, bar_height, TRUE);
    }
    if (splitter->has_hscroll) {
        int x = client.left;
        for (int col = 0; col < splitter->cols; ++col) {
            int cx = splitter->col_info[col].current_size;
            if (col == 0 && splitter->cols < splitter->max_cols) {
                x += splitter->splitter.cx;
                cx -= splitter->splitter.cx;
            }
            splitter_defer_client_pos(&layout, splitter_item(splitter, view_first_hscroll + col), x, inside.bottom, cx,
                                      bar_height, TRUE);
            x += cx + splitter->gap.cx;
        }
    }
    if (splitter->has_vscroll) {
        int y = client.top;
        for (int row = 0; row < splitter->rows; ++row) {
            int cy = splitter->row_info[row].current_size;
            if (row == 0 && splitter->rows < splitter->max_rows) {
                y += splitter->splitter.cy;
                cy -= splitter->splitter.cy;
            }
            splitter_defer_client_pos(&layout, splitter_item(splitter, view_first_vscroll + row), inside.right, y,
                                      bar_width, cy, TRUE);
            y += cy + splitter->gap.cy;
        }
    }
    int x = client.left;
    for (int col = 0; col < splitter->cols; ++col) {
        const int cx = splitter->col_info[col].current_size;
        int y = client.top;
        for (int row = 0; row < splitter->rows; ++row) {
            const int cy = splitter->row_info[row].current_size;
            splitter_defer_client_pos(&layout, MfcSplitterWndGetPane(splitter, row, col), x, y, cx, cy, FALSE);
            y += cy + splitter->gap.cy;
        }
        x += cx + splitter->gap.cx;
    }
    if (layout.positions)
        EndDeferWindowPos(layout.positions);
    splitter_methods(splitter)->draw_all_split_bars(splitter, NULL, inside.right, inside.bottom);
}

// ---- 繪製 ----

// dc 為 NULL 時只使該區域失效（不含子視窗），否則依種類畫出立體外框並以按鈕表面色填滿。
void MFC_THISCALL MfcSplitterWndOnDrawSplitter(MfcSplitterWnd *splitter, MfcDC *dc, int type, const RECT *area) {
    if (!dc) {
        RedrawWindow(splitter->window.handle, area, NULL, RDW_INVALIDATE | RDW_NOCHILDREN);
        return;
    }
    RECT rect = *area;
    switch (type) {
    case split_border:
        MfcDCDraw3dRect(dc, &rect, MfcAfxData.button_shadow, MfcAfxData.button_highlight);
        InflateRect(&rect, -splitter_edge, -splitter_edge);
        MfcDCDraw3dRect(dc, &rect, MfcAfxData.window_frame, MfcAfxData.button_face);
        return;
    case split_box:
        MfcDCDraw3dRect(dc, &rect, MfcAfxData.button_face, MfcAfxData.window_frame);
        InflateRect(&rect, -splitter_edge, -splitter_edge);
        MfcDCDraw3dRect(dc, &rect, MfcAfxData.button_highlight, MfcAfxData.button_shadow);
        InflateRect(&rect, -splitter_edge, -splitter_edge);
        break;
    default:
        break;
    }
    MfcDCFillSolidRect(dc, &rect, MfcAfxData.button_face);
}

// 追蹤框以半色調筆刷做 PATINVERT，畫兩次即還原（與框架視窗調整大小的外觀相同）。
void MFC_THISCALL MfcSplitterWndOnInvertTracker(MfcSplitterWnd *splitter, const RECT *rect) {
    HDC dc = GetDC(splitter->window.handle);
    if (!dc)
        return;
    MfcGdiObject *brush = MfcDCGetHalftoneBrush();
    HGDIOBJ old = brush ? SelectObject(dc, brush->handle) : NULL;
    PatBlt(dc, rect->left, rect->top, rect_width(rect), rect_height(rect), PATINVERT);
    if (old)
        SelectObject(dc, old);
    ReleaseDC(splitter->window.handle, dc);
}

// 依序畫出欄分割列、列分割列（超出可見範圍就停），再畫每個窗格的外框。
void MFC_THISCALL MfcSplitterWndDrawAllSplitBars(MfcSplitterWnd *splitter, MfcDC *dc, int inside_right,
                                                 int inside_bottom) {
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    RECT rect;
    GetClientRect(splitter->window.handle, &rect);
    rect.left += splitter->border.cx;
    for (int col = 0; col < splitter->cols - 1; ++col) {
        rect.left += splitter->col_info[col].current_size + splitter->border_share.cx;
        rect.right = rect.left + splitter->splitter.cx;
        if (rect.left > inside_right)
            break;
        methods->on_draw_splitter(splitter, dc, split_bar, &rect);
        rect.left = rect.right + splitter->border_share.cx;
    }
    GetClientRect(splitter->window.handle, &rect);
    rect.top += splitter->border.cy;
    for (int row = 0; row < splitter->rows - 1; ++row) {
        rect.top += splitter->row_info[row].current_size + splitter->border_share.cy;
        rect.bottom = rect.top + splitter->splitter.cy;
        if (rect.top > inside_bottom)
            break;
        methods->on_draw_splitter(splitter, dc, split_bar, &rect);
        rect.top = rect.bottom + splitter->border_share.cy;
    }
    GetClientRect(splitter->window.handle, &rect);
    int x = rect.left;
    for (int col = 0; col < splitter->cols; ++col) {
        int cx = splitter->col_info[col].current_size + 2 * splitter->border.cx;
        if (col == splitter->cols - 1 && splitter->has_vscroll)
            cx += MfcAfxData.vscroll_width - splitter_edge;
        int y = rect.top;
        for (int row = 0; row < splitter->rows; ++row) {
            int cy = splitter->row_info[row].current_size + 2 * splitter->border.cy;
            if (row == splitter->rows - 1 && splitter->has_hscroll)
                cy += MfcAfxData.hscroll_height - splitter_edge;
            const RECT border = {x, y, x + cx, y + cy};
            methods->on_draw_splitter(splitter, dc, split_border, &border);
            y += cy + splitter->gap.cy - 2 * splitter->border.cy;
        }
        x += cx + splitter->gap.cx - 2 * splitter->border.cx;
    }
}

void MFC_THISCALL MfcSplitterWndOnDraw(MfcSplitterWnd *splitter, MfcDC *dc) {
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    RECT client, inside;
    splitter_inside_client(splitter, &client);
    methods->get_inside_rect(splitter, &inside);
    if (splitter->has_vscroll && splitter->rows < splitter->max_rows) {
        const RECT box = {inside.right, client.top, client.right, client.top + splitter->splitter.cy};
        methods->on_draw_splitter(splitter, dc, split_box, &box);
    }
    if (splitter->has_hscroll && splitter->cols < splitter->max_cols) {
        const RECT box = {client.left, inside.bottom, client.left + splitter->splitter.cx, client.bottom};
        methods->on_draw_splitter(splitter, dc, split_box, &box);
    }
    methods->draw_all_split_bars(splitter, dc, inside.right, inside.bottom);
    // 交點只畫在內部範圍。
    methods->get_inside_rect(splitter, &inside);
    MfcDCIntersectClipRectRect(dc, &inside);
    RECT rect;
    rect.top = inside.top;
    for (int row = 0; row < splitter->rows - 1; ++row) {
        rect.top += splitter->row_info[row].current_size + splitter->border_share.cy;
        rect.bottom = rect.top + splitter->splitter.cy;
        rect.left = inside.left;
        for (int col = 0; col < splitter->cols - 1; ++col) {
            rect.left += splitter->col_info[col].current_size + splitter->border_share.cx;
            rect.right = rect.left + splitter->splitter.cx;
            methods->on_draw_splitter(splitter, dc, split_intersection, &rect);
            rect.left = rect.right + splitter->border_share.cx;
        }
        rect.top = rect.bottom + splitter->border_share.cx;
    }
}

typedef struct SplitterPaintCall {
    MfcSplitterWnd *splitter;
    MfcDC *dc;
} SplitterPaintCall;

static void splitter_paint_body(void *context) {
    SplitterPaintCall *call = context;
    splitter_methods(call->splitter)->on_draw(call->splitter, call->dc);
}

void MFC_THISCALL MfcSplitterWndOnPaint(MfcSplitterWnd *splitter) {
    MfcPaintDC dc;
    MfcPaintDCConstruct(&dc, &splitter->window);
    SplitterPaintCall call = {splitter, &dc.dc};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(splitter_paint_body, &call, &throw_info);
    MfcPaintDCDestruct(&dc);
    if (exception)
        mfc_rethrow(exception, throw_info);
}

LRESULT MFC_THISCALL MfcSplitterWndOnPrintClient(MfcSplitterWnd *splitter, MfcDC *dc, UINT flags) {
    (void)flags;
    if (!dc || !dc->handle)
        return -1;
    splitter_methods(splitter)->on_draw(splitter, dc);
    return 0;
}

// ---- 命中測試與游標 ----

int MFC_THISCALL MfcSplitterWndHitTest(const MfcSplitterWnd *splitter, POINT point) {
    RECT client, inside;
    splitter_inside_client(splitter, &client);
    splitter_methods(splitter)->get_inside_rect(splitter, &inside);
    if (splitter->has_vscroll && splitter->rows < splitter->max_rows) {
        const RECT box = {inside.right, client.top, client.right, client.top + splitter->splitter.cy - splitter_edge};
        if (PtInRect(&box, point))
            return hit_row_box;
    }
    if (splitter->has_hscroll && splitter->cols < splitter->max_cols) {
        const RECT box = {client.left, inside.bottom, client.left + splitter->splitter.cx - splitter_edge, client.bottom};
        if (PtInRect(&box, point))
            return hit_column_box;
    }
    // 命中範圍含分割列兩側的外框。
    RECT rect = client;
    int col;
    for (col = 0; col < splitter->cols - 1; ++col) {
        rect.left += splitter->col_info[col].current_size;
        rect.right = rect.left + splitter->gap.cx;
        if (PtInRect(&rect, point))
            break;
        rect.left = rect.right;
    }
    rect = client;
    int row;
    for (row = 0; row < splitter->rows - 1; ++row) {
        rect.top += splitter->row_info[row].current_size;
        rect.bottom = rect.top + splitter->gap.cy;
        if (PtInRect(&rect, point))
            break;
        rect.top = rect.bottom;
    }
    if (col != splitter->cols - 1)
        return row != splitter->rows - 1 ? hit_intersection + row * 15 + col : hit_column_bar + col;
    return row != splitter->rows - 1 ? hit_row_bar + row : hit_none;
}

// 回傳分割列（不含外框）的拖曳矩形，同時把 track_offset 設為游標對矩形的偏移，並縮限 limit 到可拖曳範圍。
// 起點沿用 MFC 的取法：水平座標取工作區上緣、垂直座標取左緣（兩者都等於外框寬度）。
void MFC_THISCALL MfcSplitterWndGetHitRect(MfcSplitterWnd *splitter, int hit, RECT *result) {
    RECT client;
    splitter_inside_client(splitter, &client);
    int cx = rect_width(&client), cy = rect_height(&client);
    int x = client.top, y = client.left;
    splitter->track_offset = (POINT){0, 0};
    if (hit == hit_row_box) {
        cy = splitter->splitter.cy - (2 * splitter->border.cy - splitter_edge);
        splitter->track_offset.y = -(cy / 2);
        splitter->limit.bottom -= cy;
    } else if (hit == hit_column_box) {
        cx = splitter->splitter.cx - (2 * splitter->border.cx - splitter_edge);
        splitter->track_offset.x = -(cx / 2);
        splitter->limit.right -= cx;
    } else if (hit >= hit_row_bar && hit <= hit_row_bar_last) {
        cy = splitter->splitter.cy - (2 * splitter->border.cy - splitter_edge);
        splitter->track_offset.y = -(cy / 2);
        int row;
        for (row = 0; row < hit - hit_row_bar; ++row)
            y += splitter->row_info[row].current_size + splitter->gap.cy;
        splitter->limit.top = y;
        y += splitter->row_info[row].current_size + splitter->border_share.cy + splitter_edge;
        splitter->limit.bottom -= cy;
    } else if (hit >= hit_column_bar && hit <= hit_column_bar_last) {
        cx = splitter->splitter.cx - (2 * splitter->border.cx - splitter_edge);
        splitter->track_offset.x = -(cx / 2);
        int col;
        for (col = 0; col < hit - hit_column_bar; ++col)
            x += splitter->col_info[col].current_size + splitter->gap.cx;
        splitter->limit.left = x;
        x += splitter->col_info[col].current_size + splitter->border_share.cx + splitter_edge;
        splitter->limit.right -= cx;
    }
    *result = (RECT){x, y, x + cx, y + cy};
}

static UINT splitter_cursor_id;
static HCURSOR splitter_cursor, splitter_owned_cursor;

// 優先載入應用程式提供的分割游標（同一個 ID 只載入一次），沒有時改用系統游標；換游標後才銷毀前一個。
void MFC_THISCALL MfcSplitterWndSetSplitCursor(MfcSplitterWnd *splitter, int hit) {
    (void)splitter;
    UINT primary = 0;
    LPCWSTR secondary = NULL;
    AfxLockGlobals(splitter_lock);
    if (hit_moves_rows(hit)) {
        primary = splitter_cursor_rows;
        secondary = MAKEINTRESOURCEW(32645);  // IDC_SIZENS
    } else if (hit_moves_columns(hit)) {
        primary = splitter_cursor_columns;
        secondary = MAKEINTRESOURCEW(32644);  // IDC_SIZEWE
    } else if (hit == hit_both_boxes || hit_is_intersection(hit)) {
        primary = splitter_cursor_both;
        secondary = MAKEINTRESOURCEW(32646);  // IDC_SIZEALL
    } else {
        SetCursor(MfcAfxData.arrow_cursor);
    }
    if (primary) {
        HCURSOR destroy = NULL;
        if (primary != splitter_cursor_id) {
            const LPCWSTR resource = MAKEINTRESOURCEW(primary);
            HINSTANCE instance = AfxFindResourceHandle(resource, (LPCWSTR)RT_GROUP_CURSOR);
            destroy = splitter_owned_cursor;
            splitter_owned_cursor = splitter_cursor = LoadCursorW(instance, resource);
            if (!splitter_cursor)
                splitter_cursor = LoadCursorW(NULL, secondary);
            splitter_cursor_id = primary;
        }
        SetCursor(splitter_cursor);
        if (destroy)
            DestroyCursor(destroy);
    }
    AfxUnlockGlobals(splitter_lock);
}

// ---- 追蹤分割列 ----

void MFC_THISCALL MfcSplitterWndStartTracking(MfcSplitterWnd *splitter, int hit) {
    if (hit == hit_none)
        return;
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    methods->get_inside_rect(splitter, &splitter->limit);
    if (hit_is_intersection(hit)) {
        const int row = (hit - hit_intersection) / 15, col = (hit - hit_intersection) % 15;
        methods->get_hit_rect(splitter, row + hit_row_bar, &splitter->tracker);
        const LONG offset_y = splitter->track_offset.y;
        splitter->tracking2 = TRUE;
        methods->get_hit_rect(splitter, col + hit_column_bar, &splitter->tracker2);
        splitter->track_offset.y = offset_y;
    } else if (hit == hit_both_boxes) {
        methods->get_hit_rect(splitter, hit_row_box, &splitter->tracker);
        const LONG offset_y = splitter->track_offset.y;
        splitter->tracking2 = TRUE;
        methods->get_hit_rect(splitter, hit_column_box, &splitter->tracker2);
        splitter->track_offset.y = offset_y;
        OffsetRect(&splitter->tracker, 0, rect_height(&splitter->limit) / 2);
        OffsetRect(&splitter->tracker2, rect_width(&splitter->limit) / 2, 0);
    } else {
        methods->get_hit_rect(splitter, hit, &splitter->tracker);
    }
    // 讓作用中檢視在失去焦點前先保存狀態。
    MfcWindow *active = methods->get_active_pane(splitter, NULL, NULL);
    if (active && MfcObjectIsKindOf(active, MfcClassCView())) {
        MfcView *view = (MfcView *)active;
        view_methods(view)->on_activate_frame(view, WA_INACTIVE, splitter_frame(splitter));
    }
    SetCapture(splitter->window.handle);
    MfcWindowSetFocus(&splitter->window);
    RedrawWindow(splitter->window.handle, NULL, NULL, RDW_ALLCHILDREN | RDW_UPDATENOW);
    splitter->tracking = TRUE;
    methods->on_invert_tracker(splitter, &splitter->tracker);
    if (splitter->tracking2)
        methods->on_invert_tracker(splitter, &splitter->tracker2);
    splitter->track_hit = hit;
    methods->set_split_cursor(splitter, hit);
}

// 結束追蹤：擦掉追蹤框；接受時依命中種類分割、調整列高／欄寬後重新排版。原本的作用中窗格仍在時重新啟用並取回焦點。
void MFC_THISCALL MfcSplitterWndStopTracking(MfcSplitterWnd *splitter, BOOL accept) {
    if (!splitter->tracking)
        return;
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    ReleaseCapture();
    methods->on_invert_tracker(splitter, &splitter->tracker);
    if (splitter->tracking2)
        methods->on_invert_tracker(splitter, &splitter->tracker2);
    splitter->tracking = splitter->tracking2 = FALSE;
    MfcWindow *old_active = methods->get_active_pane(splitter, NULL, NULL);
    // 追蹤框位置不含外框，換算回外框所在位置。
    OffsetRect(&splitter->tracker, -splitter_edge, -splitter_edge);
    OffsetRect(&splitter->tracker2, -splitter_edge, -splitter_edge);
    if (accept) {
        const int hit = splitter->track_hit;
        if (hit == hit_row_box) {
            methods->split_row(splitter, splitter->tracker.top);
        } else if (hit >= hit_row_bar && hit <= hit_row_bar_last) {
            methods->track_row_size(splitter, splitter->tracker.top, hit - hit_row_bar);
            methods->recalc_layout(splitter);
        } else if (hit == hit_column_box) {
            methods->split_column(splitter, splitter->tracker.left);
        } else if (hit >= hit_column_bar && hit <= hit_column_bar_last) {
            methods->track_column_size(splitter, splitter->tracker.left, hit - hit_column_bar);
            methods->recalc_layout(splitter);
        } else if (hit_is_intersection(hit)) {
            methods->track_row_size(splitter, splitter->tracker.top, (hit - hit_intersection) / 15);
            methods->track_column_size(splitter, splitter->tracker2.left, (hit - hit_intersection) % 15);
            methods->recalc_layout(splitter);
        } else if (hit == hit_both_boxes) {
            methods->split_row(splitter, splitter->tracker.top);
            methods->split_column(splitter, splitter->tracker2.left);
        }
    }
    if (old_active && old_active == methods->get_active_pane(splitter, NULL, NULL)) {
        methods->set_active_pane(splitter, -1, -1, old_active);
        MfcWindowSetFocus(old_active);
    }
}

// 拖曳後的列高：換算成該列第一個窗格的座標；低於最小值時隱藏（動態分割則刪除該列），
// 下一列放不下時刪除下一列。
void MFC_THISCALL MfcSplitterWndTrackRowSize(MfcSplitterWnd *splitter, int y, int row) {
    POINT point = {0, y};
    ClientToScreen(splitter->window.handle, &point);
    ScreenToClient(MfcSplitterWndGetPane(splitter, row, 0)->handle, &point);
    MfcSplitterRowCol *info = splitter->row_info;
    info[row].ideal_size = point.y;
    if (point.y < info[row].min_size) {
        info[row].ideal_size = 0;
        if (splitter_is_dynamic(splitter))
            splitter_methods(splitter)->delete_row(splitter, row);
    } else if (info[row].current_size + info[row + 1].current_size < point.y + info[row + 1].min_size) {
        if (splitter_is_dynamic(splitter))
            splitter_methods(splitter)->delete_row(splitter, row + 1);
    }
}

void MFC_THISCALL MfcSplitterWndTrackColumnSize(MfcSplitterWnd *splitter, int x, int col) {
    POINT point = {x, 0};
    ClientToScreen(splitter->window.handle, &point);
    ScreenToClient(MfcSplitterWndGetPane(splitter, 0, col)->handle, &point);
    MfcSplitterRowCol *info = splitter->col_info;
    info[col].ideal_size = point.x;
    if (point.x < info[col].min_size) {
        info[col].ideal_size = 0;
        if (splitter_is_dynamic(splitter))
            splitter_methods(splitter)->delete_column(splitter, col);
    } else if (info[col].current_size + info[col + 1].current_size < point.x + info[col + 1].min_size) {
        if (splitter_is_dynamic(splitter))
            splitter_methods(splitter)->delete_column(splitter, col + 1);
    }
}

// ---- 動態分割與刪除 ----

// 把最後一列（欄）從 before 處分成兩段；前段或新段低於最小值時拒絕，回傳 -1。
static int splitter_can_split(const MfcSplitterRowCol *last, int before, int splitter_size) {
    if (before < last->min_size)
        return -1;
    const int size = last->current_size - splitter_size - before;
    return size < last[1].min_size ? -1 : size;
}

BOOL MFC_THISCALL MfcSplitterWndSplitRow(MfcSplitterWnd *splitter, int before) {
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    before -= splitter->border.cy;
    const int new_row = splitter->rows;
    const int new_size = splitter_can_split(&splitter->row_info[new_row - 1], before, splitter->splitter.cy);
    if (new_size == -1)
        return FALSE;
    // 先建立捲軸，新檢視建立時就能找到它。
    if (splitter->has_vscroll && !methods->create_scrollbar_ctrl(splitter, SBS_VERT, view_first_vscroll + new_row))
        return FALSE;
    ++splitter->rows;
    for (int col = 0; col < splitter->cols; ++col) {
        const SIZE size = {splitter->col_info[col].current_size, new_size};
        if (!methods->create_view(splitter, new_row, col, splitter->dynamic_view_class, size, NULL)) {
            while (col > 0)
                methods->delete_view(splitter, new_row, --col);
            if (splitter->has_vscroll) {
                MfcWindow *bar = splitter_item(splitter, view_first_vscroll + new_row);
                bar->vtable->destroy_window(bar);
            }
            --splitter->rows;
            return FALSE;
        }
    }
    splitter->row_info[new_row - 1].ideal_size = before;
    splitter->row_info[new_row].ideal_size = new_size;
    methods->recalc_layout(splitter);
    return TRUE;
}

BOOL MFC_THISCALL MfcSplitterWndSplitColumn(MfcSplitterWnd *splitter, int before) {
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    before -= splitter->border.cx;
    const int new_col = splitter->cols;
    const int new_size = splitter_can_split(&splitter->col_info[new_col - 1], before, splitter->splitter.cx);
    if (new_size == -1)
        return FALSE;
    if (splitter->has_hscroll && !methods->create_scrollbar_ctrl(splitter, SBS_HORZ, view_first_hscroll + new_col))
        return FALSE;
    ++splitter->cols;
    for (int row = 0; row < splitter->rows; ++row) {
        const SIZE size = {new_size, splitter->row_info[row].current_size};
        if (!methods->create_view(splitter, row, new_col, splitter->dynamic_view_class, size, NULL)) {
            while (row > 0)
                methods->delete_view(splitter, --row, new_col);
            if (splitter->has_hscroll) {
                MfcWindow *bar = splitter_item(splitter, view_first_hscroll + new_col);
                bar->vtable->destroy_window(bar);
            }
            --splitter->cols;
            return FALSE;
        }
    }
    splitter->col_info[new_col - 1].ideal_size = before;
    splitter->col_info[new_col].ideal_size = new_size;
    methods->recalc_layout(splitter);
    return TRUE;
}

// 刪除窗格前若它是作用中窗格，先切到下一個；窗格物件在 PostNcDestroy 自行刪除。
void MFC_THISCALL MfcSplitterWndDeleteView(MfcSplitterWnd *splitter, int row, int col) {
    MfcWindow *pane = MfcSplitterWndGetPane(splitter, row, col);
    if (splitter_methods(splitter)->get_active_pane(splitter, NULL, NULL) == pane)
        splitter_methods(splitter)->activate_next(splitter, FALSE);
    pane->vtable->destroy_window(pane);
}

// 刪除一列：作用中窗格在該列時先移到下一列，其後各列的窗格與捲軸 ID 往前遞補。
void MFC_THISCALL MfcSplitterWndDeleteRow(MfcSplitterWnd *splitter, int delete_row) {
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    int active_row, active_col;
    if (methods->get_active_pane(splitter, &active_row, &active_col) && active_row == delete_row) {
        if (++active_row >= splitter->rows)
            active_row = 0;
        methods->set_active_pane(splitter, active_row, active_col, NULL);
    }
    MfcWindow *deleted_bar = splitter->has_vscroll ? splitter_item(splitter, view_first_vscroll + delete_row) : NULL;
    for (int col = 0; col < splitter->cols; ++col) {
        methods->delete_view(splitter, delete_row, col);
        for (int row = delete_row + 1; row < splitter->rows; ++row) {
            window_set_id(MfcSplitterWndGetPane(splitter, row, col), MfcSplitterWndIdFromRowCol(splitter, row - 1, col));
            if (splitter->has_vscroll && col == splitter->cols - 1) {
                MfcWindow *bar = splitter_item(splitter, view_first_vscroll + row);
                if (bar)
                    window_set_id(bar, view_first_vscroll + row - 1);
            }
        }
    }
    --splitter->rows;
    if (deleted_bar)
        deleted_bar->vtable->destroy_window(deleted_bar);
    methods->recalc_layout(splitter);
}

void MFC_THISCALL MfcSplitterWndDeleteColumn(MfcSplitterWnd *splitter, int delete_col) {
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    int active_row, active_col;
    if (methods->get_active_pane(splitter, &active_row, &active_col) && active_col == delete_col) {
        if (++active_col >= splitter->cols)
            active_col = 0;
        methods->set_active_pane(splitter, active_row, active_col, NULL);
    }
    MfcWindow *deleted_bar = splitter->has_hscroll ? splitter_item(splitter, view_first_hscroll + delete_col) : NULL;
    for (int row = 0; row < splitter->rows; ++row) {
        methods->delete_view(splitter, row, delete_col);
        for (int col = delete_col + 1; col < splitter->cols; ++col) {
            window_set_id(MfcSplitterWndGetPane(splitter, row, col), MfcSplitterWndIdFromRowCol(splitter, row, col - 1));
            if (splitter->has_hscroll && row == splitter->rows - 1) {
                MfcWindow *bar = splitter_item(splitter, view_first_hscroll + col);
                if (bar)
                    window_set_id(bar, view_first_hscroll + col - 1);
            }
        }
    }
    --splitter->cols;
    if (deleted_bar)
        deleted_bar->vtable->destroy_window(deleted_bar);
    methods->recalc_layout(splitter);
}

// ---- 作用中窗格 ----

// 先取框架的作用中檢視，沒有時用目前焦點；不是本分割視窗的窗格則回傳 NULL。
MfcWindow *MFC_THISCALL MfcSplitterWndGetActivePane(MfcSplitterWnd *splitter, int *row, int *col) {
    MfcFrameWindow *frame = splitter_frame(splitter);
    MfcWindow *pane = frame->active_view ? &frame->active_view->window : MfcWindowFromHandle(GetFocus());
    if (pane && !MfcSplitterWndIsChildPane(splitter, pane, row, col))
        pane = NULL;
    return pane;
}

void MFC_THISCALL MfcSplitterWndSetActivePane(MfcSplitterWnd *splitter, int row, int col, MfcWindow *window) {
    MfcWindow *pane = window ? window : MfcSplitterWndGetPane(splitter, row, col);
    if (MfcObjectIsKindOf(pane, MfcClassCView()))
        MfcFrameWindowSetActiveView(splitter_frame(splitter), (MfcView *)pane, TRUE);
    else
        MfcWindowSetFocus(pane);
}

BOOL MFC_THISCALL MfcSplitterWndCanActivateNext(MfcSplitterWnd *splitter, BOOL previous) {
    (void)previous;
    return splitter->rows * splitter->cols > 1;
}

// 依列優先順序切到下一個（或上一個）窗格，到頭時繞回。
void MFC_THISCALL MfcSplitterWndActivateNext(MfcSplitterWnd *splitter, BOOL previous) {
    int row, col;
    if (!splitter_methods(splitter)->get_active_pane(splitter, &row, &col))
        return;
    if (previous) {
        if (--col < 0) {
            col = splitter->cols - 1;
            if (--row < 0)
                row = splitter->rows - 1;
        }
    } else if (++col >= splitter->cols) {
        col = 0;
        if (++row >= splitter->rows)
            row = 0;
    }
    splitter_methods(splitter)->set_active_pane(splitter, row, col, NULL);
}

// 鍵盤分割：依現有列／欄決定要拖曳的分割列或分割方塊，開始追蹤並把游標移到追蹤框上。
BOOL MFC_THISCALL MfcSplitterWndDoKeyboardSplit(MfcSplitterWnd *splitter) {
    int hit;
    if (splitter->rows > 1 && splitter->cols > 1)
        hit = hit_intersection;
    else if (splitter->rows > 1)
        hit = hit_row_bar;
    else if (splitter->cols > 1)
        hit = hit_column_bar;
    else if (splitter->max_rows > 1 && splitter->max_cols > 1)
        hit = hit_both_boxes;
    else if (splitter->max_rows > 1)
        hit = hit_row_box;
    else if (splitter->max_cols > 1)
        hit = hit_column_box;
    else
        return FALSE;
    splitter_methods(splitter)->start_tracking(splitter, hit);
    POINT point = {rect_width(&splitter->tracker) / 2, rect_height(&splitter->tracker) / 2};
    if (splitter->track_offset.y != 0)
        point.y = splitter->tracker.top;
    if (splitter->track_offset.x != 0)
        point.x = splitter->tracking2 ? splitter->tracker2.left : splitter->tracker.left;
    point.x -= splitter->track_offset.x;
    point.y -= splitter->track_offset.y;
    ClientToScreen(splitter->window.handle, &point);
    SetCursorPos(point.x, point.y);
    return TRUE;
}

// ---- 共用捲軸的同步捲動 ----

static MfcWindow *view_scrollbar(MfcView *view, int bar) {
    return view->window.vtable->get_scrollbar_control(&view->window, bar);
}

// 先捲動來源檢視，再把共用同一捲軸的其他窗格捲到相同位置：每次捲動前把捲軸位置還原成原值，
// 讓每個窗格都從相同的起點計算。
BOOL MFC_THISCALL MfcSplitterWndDoScroll(MfcSplitterWnd *splitter, MfcView *from, UINT code, BOOL do_scroll) {
    int from_row, from_col;
    if (!MfcSplitterWndIsChildPane(splitter, &from->window, &from_row, &from_col))
        return FALSE;
    BOOL result = FALSE;
    MfcWindow *vertical = view_scrollbar(from, SB_VERT);
    const int old_vertical = vertical ? GetScrollPos(vertical->handle, SB_CTL) : 0;
    MfcWindow *horizontal = view_scrollbar(from, SB_HORZ);
    const int old_horizontal = horizontal ? GetScrollPos(horizontal->handle, SB_CTL) : 0;
    if (view_methods(from)->on_scroll(from, code, 0, do_scroll))
        result = TRUE;
    if (vertical) {
        for (int col = 0; col < splitter->cols; ++col) {
            if (col == from_col)
                continue;
            SetScrollPos(vertical->handle, SB_CTL, old_vertical, FALSE);
            MfcView *view = (MfcView *)MfcSplitterWndGetPane(splitter, from_row, col);
            if (view_methods(view)->on_scroll(view, (code & 0xff00) | 0xff, 0, do_scroll))
                result = TRUE;
        }
    }
    if (horizontal) {
        for (int row = 0; row < splitter->rows; ++row) {
            if (row == from_row)
                continue;
            SetScrollPos(horizontal->handle, SB_CTL, old_horizontal, FALSE);
            MfcView *view = (MfcView *)MfcSplitterWndGetPane(splitter, row, from_col);
            if (view_methods(view)->on_scroll(view, (code & 0xff) | 0xff00, 0, do_scroll))
                result = TRUE;
        }
    }
    return result;
}

BOOL MFC_THISCALL MfcSplitterWndDoScrollBy(MfcSplitterWnd *splitter, MfcView *from, SIZE amount, BOOL do_scroll) {
    int from_row, from_col;
    if (!MfcSplitterWndIsChildPane(splitter, &from->window, &from_row, &from_col))
        return FALSE;
    BOOL result = FALSE;
    MfcWindow *vertical = view_scrollbar(from, SB_VERT);
    const int old_vertical = vertical ? GetScrollPos(vertical->handle, SB_CTL) : 0;
    MfcWindow *horizontal = view_scrollbar(from, SB_HORZ);
    const int old_horizontal = horizontal ? GetScrollPos(horizontal->handle, SB_CTL) : 0;
    if (view_methods(from)->on_scroll_by(from, amount, do_scroll))
        result = TRUE;
    if (vertical) {
        for (int col = 0; col < splitter->cols; ++col) {
            if (col == from_col)
                continue;
            SetScrollPos(vertical->handle, SB_CTL, old_vertical, FALSE);
            MfcView *view = (MfcView *)MfcSplitterWndGetPane(splitter, from_row, col);
            if (view_methods(view)->on_scroll_by(view, (SIZE){0, amount.cy}, do_scroll))
                result = TRUE;
        }
    }
    if (horizontal) {
        for (int row = 0; row < splitter->rows; ++row) {
            if (row == from_row)
                continue;
            SetScrollPos(horizontal->handle, SB_CTL, old_horizontal, FALSE);
            MfcView *view = (MfcView *)MfcSplitterWndGetPane(splitter, row, from_col);
            if (view_methods(view)->on_scroll_by(view, (SIZE){amount.cx, 0}, do_scroll))
                result = TRUE;
        }
    }
    return result;
}

// ---- 訊息處理 ----

BOOL MFC_THISCALL MfcSplitterWndOnSetCursor(MfcSplitterWnd *splitter, MfcWindow *window, UINT hit, UINT message) {
    (void)message;
    // 工作區內的游標由 WM_MOUSEMOVE 依命中結果設定。
    if (hit == HTCLIENT && window == &splitter->window && !splitter->tracking)
        return TRUE;
    return (BOOL)MfcWindowDefault(&splitter->window);
}

// 擦掉舊追蹤框、移動後再畫一次；位置沒變就不重畫。
static void splitter_move_tracker(MfcSplitterWnd *splitter, RECT *tracker, int dx, int dy) {
    if (!dx && !dy)
        return;
    splitter_methods(splitter)->on_invert_tracker(splitter, tracker);
    OffsetRect(tracker, dx, dy);
    splitter_methods(splitter)->on_invert_tracker(splitter, tracker);
}

void MFC_THISCALL MfcSplitterWndOnMouseMove(MfcSplitterWnd *splitter, UINT flags, POINT point) {
    (void)flags;
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    if (GetCapture() != splitter->window.handle)
        methods->stop_tracking(splitter, FALSE);
    if (!splitter->tracking) {
        methods->set_split_cursor(splitter, methods->hit_test(splitter, point));
        return;
    }
    // 游標加上偏移後即追蹤框左上角，限制在可分割範圍內。
    point.x += splitter->track_offset.x;
    point.y += splitter->track_offset.y;
    if (point.y < splitter->limit.top)
        point.y = splitter->limit.top;
    else if (point.y > splitter->limit.bottom)
        point.y = splitter->limit.bottom;
    if (point.x < splitter->limit.left)
        point.x = splitter->limit.left;
    else if (point.x > splitter->limit.right)
        point.x = splitter->limit.right;
    const int hit = splitter->track_hit;
    const BOOL both = hit == hit_both_boxes || hit_is_intersection(hit);
    if (hit_moves_rows(hit) || both)
        splitter_move_tracker(splitter, &splitter->tracker, 0, point.y - splitter->tracker.top);
    else if (hit_moves_columns(hit))
        splitter_move_tracker(splitter, &splitter->tracker, point.x - splitter->tracker.left, 0);
    if (both)
        splitter_move_tracker(splitter, &splitter->tracker2, point.x - splitter->tracker2.left, 0);
}

void MFC_THISCALL MfcSplitterWndOnLButtonDown(MfcSplitterWnd *splitter, UINT flags, POINT point) {
    (void)flags;
    if (splitter->tracking)
        return;
    splitter_methods(splitter)->start_tracking(splitter, splitter_methods(splitter)->hit_test(splitter, point));
}

// 雙擊分割方塊對半分割；雙擊分割列刪除相鄰的列（欄），但保留作用中窗格所在的列（欄）。
void MFC_THISCALL MfcSplitterWndOnLButtonDblClk(MfcSplitterWnd *splitter, UINT flags, POINT point) {
    (void)flags;
    const MfcSplitterVtable *methods = splitter_methods(splitter);
    const int hit = methods->hit_test(splitter, point);
    methods->stop_tracking(splitter, FALSE);
    if (!splitter_is_dynamic(splitter))
        return;
    if (hit == hit_row_box) {
        methods->split_row(splitter, splitter->row_info[0].current_size / 2);
    } else if (hit == hit_column_box) {
        methods->split_column(splitter, splitter->col_info[0].current_size / 2);
    } else if (hit >= hit_row_bar && hit <= hit_row_bar_last) {
        int delete_row = hit - hit_row_bar, row;
        if (methods->get_active_pane(splitter, &row, NULL) && delete_row == row)
            ++delete_row;
        methods->delete_row(splitter, delete_row);
    } else if (hit >= hit_column_bar && hit <= hit_column_bar_last) {
        int delete_col = hit - hit_column_bar, col;
        if (methods->get_active_pane(splitter, NULL, &col) && delete_col == col)
            ++delete_col;
        methods->delete_column(splitter, delete_col);
    } else if (hit_is_intersection(hit)) {
        int delete_row = (hit - hit_intersection) / 15, delete_col = (hit - hit_intersection) % 15, row, col;
        if (methods->get_active_pane(splitter, &row, &col)) {
            if (col == delete_col)
                ++delete_col;
            if (row == delete_row)
                ++delete_row;
        }
        methods->delete_row(splitter, delete_row);
        methods->delete_column(splitter, delete_col);
    }
}

void MFC_THISCALL MfcSplitterWndOnLButtonUp(MfcSplitterWnd *splitter, UINT flags, POINT point) {
    (void)flags;
    (void)point;
    splitter_methods(splitter)->stop_tracking(splitter, TRUE);
}

void MFC_THISCALL MfcSplitterWndOnCancelMode(MfcSplitterWnd *splitter) {
    splitter_methods(splitter)->stop_tracking(splitter, FALSE);
}

// 追蹤中以方向鍵移動游標（按住 Ctrl 每次 1 像素，否則 16 像素），由 WM_MOUSEMOVE 移動追蹤框；
// Enter 接受、Esc 取消，其他按鍵交給預設處理。
void MFC_THISCALL MfcSplitterWndOnKeyDown(MfcSplitterWnd *splitter, UINT key, UINT repeat, UINT flags) {
    (void)repeat;
    (void)flags;
    POINT point = {0, 0};
    GetCursorPos(&point);
    const int step = GetKeyState(VK_CONTROL) < 0 ? 1 : 16;
    int dx = 0, dy = 0;
    switch (key) {
    case VK_ESCAPE:
        splitter_methods(splitter)->stop_tracking(splitter, FALSE);
        return;
    case VK_RETURN:
        splitter_methods(splitter)->stop_tracking(splitter, TRUE);
        return;
    case VK_LEFT: dx = -1; break;
    case VK_RIGHT: dx = 1; break;
    case VK_UP: dy = -1; break;
    case VK_DOWN: dy = 1; break;
    default:
        MfcWindowDefault(&splitter->window);
        return;
    }
    if (hit_moves_rows(splitter->track_hit))
        dx = 0;
    if (hit_moves_columns(splitter->track_hit))
        dy = 0;
    point.x += dx * step;
    point.y += dy * step;
    ScreenToClient(splitter->window.handle, &point);
    if (point.y < splitter->limit.top)
        point.y = splitter->limit.top;
    else if (point.y > splitter->limit.bottom)
        point.y = splitter->limit.bottom;
    if (point.x < splitter->limit.left)
        point.x = splitter->limit.left;
    else if (point.x > splitter->limit.right)
        point.x = splitter->limit.right;
    ClientToScreen(splitter->window.handle, &point);
    SetCursorPos(point.x, point.y);
}

void MFC_THISCALL MfcSplitterWndOnSize(MfcSplitterWnd *splitter, UINT type, int cx, int cy) {
    if (type != SIZE_MINIMIZED && cx > 0 && cy > 0)
        splitter_methods(splitter)->recalc_layout(splitter);
    MfcWindowDefault(&splitter->window);
}

// 共用捲軸的訊息轉給同一欄（列）的每個窗格；每個窗格處理前把捲軸位置還原成原值。
void MFC_THISCALL MfcSplitterWndOnHScroll(MfcSplitterWnd *splitter, UINT code, UINT position, MfcWindow *bar) {
    if (!bar)
        return;
    const int col = GetDlgCtrlID(bar->handle) - view_first_hscroll;
    const int old = GetScrollPos(bar->handle, SB_CTL);
    for (int row = 0; row < splitter->rows; ++row) {
        SendMessageW(MfcSplitterWndGetPane(splitter, row, col)->handle, WM_HSCROLL, MAKELONG(code, position),
                     (LPARAM)bar->handle);
        if (row < splitter->rows - 1)
            SetScrollPos(bar->handle, SB_CTL, old, FALSE);
    }
}

void MFC_THISCALL MfcSplitterWndOnVScroll(MfcSplitterWnd *splitter, UINT code, UINT position, MfcWindow *bar) {
    if (!bar)
        return;
    const int row = GetDlgCtrlID(bar->handle) - view_first_vscroll;
    const int old = GetScrollPos(bar->handle, SB_CTL);
    for (int col = 0; col < splitter->cols; ++col) {
        SendMessageW(MfcSplitterWndGetPane(splitter, row, col)->handle, WM_VSCROLL, MAKELONG(code, position),
                     (LPARAM)bar->handle);
        if (col < splitter->cols - 1)
            SetScrollPos(bar->handle, SB_CTL, old, FALSE);
    }
}

// 滾輪交給 CScrollView 窗格：有任一窗格帶可用的垂直捲軸時全部依垂直方向捲動，否則依水平方向；
// 共用同一捲軸的窗格各自從原位置捲動。
static MfcScrollView *splitter_scroll_pane(MfcSplitterWnd *splitter, int row, int col) {
    return AfxDynamicDownCast(MfcClassCScrollView(), MfcSplitterWndGetPane(splitter, row, col));
}

BOOL MFC_THISCALL MfcSplitterWndOnMouseWheel(MfcSplitterWnd *splitter, UINT flags, short delta, POINT point) {
    BOOL vertical = FALSE;
    for (int row = 0; row < splitter->rows && !vertical; ++row) {
        for (int col = 0; col < splitter->cols; ++col) {
            MfcScrollView *view = splitter_scroll_pane(splitter, row, col);
            MfcWindow *bar = view ? view_scrollbar(&view->view, SB_VERT) : NULL;
            if (bar && view_window_enabled(bar)) {
                vertical = TRUE;
                break;
            }
        }
    }
    for (int row = 0; row < splitter->rows; ++row) {
        for (int col = 0; col < splitter->cols; ++col) {
            MfcScrollView *view = splitter_scroll_pane(splitter, row, col);
            MfcWindow *bar = view ? view_scrollbar(&view->view, vertical ? SB_VERT : SB_HORZ) : NULL;
            if (!bar || !view_window_enabled(bar))
                continue;
            const int old = GetScrollPos(bar->handle, SB_CTL);
            MfcScrollViewDoMouseWheel(view, flags, delta, point);
            if (vertical ? col < splitter->cols - 1 : row < splitter->rows - 1)
                SetScrollPos(bar->handle, SB_CTL, old, FALSE);
        }
    }
    return TRUE;
}

// 分割視窗自己畫立體外框，建立時移除父視窗的 WS_EX_CLIENTEDGE。
BOOL MFC_THISCALL MfcSplitterWndOnNcCreate(MfcSplitterWnd *splitter, CREATESTRUCTW *create) {
    (void)create;
    if (!MfcWindowDefault(&splitter->window))
        return FALSE;
    MfcWindow *parent = MfcWindowFromHandle(GetParent(splitter->window.handle));
    if (parent)
        MfcWindowModifyExStyle(parent, WS_EX_CLIENTEDGE, 0, SWP_DRAWFRAME);
    return TRUE;
}

// 尺寸方塊的 SC_SIZE 交給可調整大小的父視窗。
void MFC_THISCALL MfcSplitterWndOnSysCommand(MfcSplitterWnd *splitter, UINT id, LPARAM lparam) {
    if ((id & 0xfff0) == SC_SIZE) {
        MfcWindow *parent = MfcSplitterWndGetSizingParent(splitter);
        if (parent) {
            SendMessageW(parent->handle, WM_SYSCOMMAND, id, lparam);
            return;
        }
    }
    MfcWindowDefault(&splitter->window);
}

void MFC_THISCALL MfcSplitterWndOnDisplayChange(MfcSplitterWnd *splitter) {
    if (!IsIconic(splitter->window.handle) && IsWindowVisible(splitter->window.handle))
        splitter_methods(splitter)->recalc_layout(splitter);
}

// 分割視窗本身不處理的命令與通知轉給上層框架。
BOOL MFC_THISCALL MfcSplitterWndOnCommand(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    if (MfcWindowOnCommand(window, wparam, lparam))
        return TRUE;
    return !SendMessageW(splitter_frame((MfcSplitterWnd *)window)->window.handle, WM_COMMAND, wparam, lparam);
}

BOOL MFC_THISCALL MfcSplitterWndOnNotify(MfcWindow *window, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    if (MfcWindowOnNotify(window, wparam, lparam, result))
        return TRUE;
    *result = SendMessageW(splitter_frame((MfcSplitterWnd *)window)->window.handle, WM_NOTIFY, wparam, lparam);
    return TRUE;
}

const MfcMessageMap *WINAPI MfcSplitterWndThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_SETCURSOR, 0, 0, 0, 5, MfcSplitterWndOnSetCursor},
        {WM_MOUSEMOVE, 0, 0, 0, 54, MfcSplitterWndOnMouseMove},
        {WM_PAINT, 0, 0, 0, 19, MfcSplitterWndOnPaint},
        {WM_LBUTTONDOWN, 0, 0, 0, 54, MfcSplitterWndOnLButtonDown},
        {WM_LBUTTONDBLCLK, 0, 0, 0, 54, MfcSplitterWndOnLButtonDblClk},
        {WM_LBUTTONUP, 0, 0, 0, 54, MfcSplitterWndOnLButtonUp},
        {WM_KEYDOWN, 0, 0, 0, 25, MfcSplitterWndOnKeyDown},
        {WM_SIZE, 0, 0, 0, 26, MfcSplitterWndOnSize},
        {WM_HSCROLL, 0, 0, 0, 43, MfcSplitterWndOnHScroll},
        {WM_VSCROLL, 0, 0, 0, 43, MfcSplitterWndOnVScroll},
        {WM_NCCREATE, 0, 0, 0, 13, MfcSplitterWndOnNcCreate},
        {WM_SYSCOMMAND, 0, 0, 0, 31, MfcSplitterWndOnSysCommand},
        {WM_CANCELMODE, 0, 0, 0, 19, MfcSplitterWndOnCancelMode},
        {WM_DISPLAYCHANGE, 0, 0, 0, 19, MfcSplitterWndOnDisplayChange},
        // WM_WININICHANGE 與 WM_SETTINGCHANGE 同值，原表兩者各列一次。
        {WM_SETTINGCHANGE, 0, 0, 0, 19, MfcSplitterWndOnDisplayChange},
        {WM_SETTINGCHANGE, 0, 0, 0, 19, MfcSplitterWndOnDisplayChange},
        {WM_PRINTCLIENT, 0, 0, 0, 86, MfcSplitterWndOnPrintClient},
        {WM_MOUSEWHEEL, 0, 0, 0, 56, MfcSplitterWndOnMouseWheel},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL splitter_message_map(const void *object) {
    (void)object;
    return MfcSplitterWndThisMessageMap();
}

// ---- vtable ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

static const MfcSplitterVtable splitter_vtable = {
    .window = {
        .runtime_class = splitter_runtime_class, .destroy = delete_splitter,
        .on_command_message = MfcCommandTargetOnCmdMsg, .message_map = splitter_message_map,
        .pre_translate = MfcWindowPreTranslateMessage,
        .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0,
        .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo,
        MFC_WINDOW_COMMON_METHODS,
        .on_command = MfcSplitterWndOnCommand, .on_notify = MfcSplitterWndOnNotify,
    },
    .create = MfcSplitterWndCreate, .create_static = MfcSplitterWndCreateStatic,
    .create_view = MfcSplitterWndCreateView, .recalc_layout = MfcSplitterWndRecalcLayout,
    .on_draw_splitter = MfcSplitterWndOnDrawSplitter, .on_invert_tracker = MfcSplitterWndOnInvertTracker,
    .on_draw = MfcSplitterWndOnDraw, .create_scrollbar_ctrl = MfcSplitterWndCreateScrollBarCtrl,
    .delete_view = MfcSplitterWndDeleteView, .split_row = MfcSplitterWndSplitRow,
    .split_column = MfcSplitterWndSplitColumn, .delete_row = MfcSplitterWndDeleteRow,
    .delete_column = MfcSplitterWndDeleteColumn, .get_active_pane = MfcSplitterWndGetActivePane,
    .set_active_pane = MfcSplitterWndSetActivePane, .can_activate_next = MfcSplitterWndCanActivateNext,
    .activate_next = MfcSplitterWndActivateNext, .do_keyboard_split = MfcSplitterWndDoKeyboardSplit,
    .do_scroll = MfcSplitterWndDoScroll, .do_scroll_by = MfcSplitterWndDoScrollBy,
    .hit_test = MfcSplitterWndHitTest, .get_inside_rect = MfcSplitterWndGetInsideRect,
    .get_hit_rect = MfcSplitterWndGetHitRect, .track_row_size = MfcSplitterWndTrackRowSize,
    .track_column_size = MfcSplitterWndTrackColumnSize, .draw_all_split_bars = MfcSplitterWndDrawAllSplitBars,
    .set_split_cursor = MfcSplitterWndSetSplitCursor, .start_tracking = MfcSplitterWndStartTracking,
    .stop_tracking = MfcSplitterWndStopTracking,
};

#pragma GCC diagnostic pop
