// ---- CView／CScrollView／CFormView 與 CScrollView 中鍵平移錨點視窗 ----
// CView 是 AFX_NOVTABLE：建構與解構都不寫入 vtable，物件在衍生類別建構前沿用 CWnd 的 vtable。
// CScrollView 與 CFormView 各有自己的 vtable，虛擬槽依 x86 MFC 14 的 CView 版面（第 91～110 槽）排列。

void MfcDefault_zero_0(void);
void MfcDefault_zero_4(void);
void MfcDefault_zero_12(void);
void MfcDefault_zero_16(void);
void MfcDefault_one_0(void);
void MfcDefault_one_4(void);
void MfcDefault_ret_0(void);
void MfcDefault_ret_8(void);
void MfcDefault_const_12_80000000(void);
int __cdecl _purecall(void);

enum {
    view_wm_set_message_string = 0x362, view_wm_initial_update = 0x364, view_wm_recalc_parent = 0x368,
    view_ids_idle_message = 0xe001,
    view_id_split = 0xe135, view_id_next_pane = 0xe150, view_id_prev_pane = 0xe151,
    // CSplitterWnd 窗格與捲軸的子視窗 ID（AFX_IDW_PANE_FIRST、AFX_IDW_HSCROLL_FIRST、AFX_IDW_VSCROLL_FIRST）。
    view_first_pane = 0xe900, view_pane_span = 0xff, view_first_hscroll = 0xea00, view_first_vscroll = 0xea10,
    view_scale_to_fit = -1,
    // CSplitterWnd 的虛擬槽與 m_bTracking；CSplitterWnd 由分割視窗家族實作，檢視只經 vtable 呼叫。
    splitter_can_activate_next_slot = 106, splitter_activate_next_slot = 107,
    splitter_keyboard_split_slot = 108, splitter_scroll_by_slot = 110, splitter_tracking_offset = 0xc4,
    // CPrintDialog::m_pd（PRINTDLG 參照）與 CPreviewView 的列印檢視、預覽狀態欄位。
    print_dialog_data_offset = 0xa8, preview_print_view_offset = 0xbc, preview_state_offset = 0xd8,
    anchor_timer = 0xec08, anchor_timer_interval = 50, anchor_size = 32,
    anchor_cursor_horz = 0x7921, anchor_cursor_vert = 0x7922, anchor_cursor_both = 0x7923,
    anchor_pan_north = 0x7917, anchor_pan_west = 0x7919, anchor_pan_east = 0x791b, anchor_pan_south = 0x791d,
};

// CPrintInfo（x86 64 位元組）：列印與預覽流程共用的頁碼、狀態與繪製範圍。
typedef struct MfcPrintInfo {
    void *dialog;
    BOOL doc_object, preview, direct, continue_printing;
    UINT current_page, preview_pages;
    MfcString page_desc;
    void *user_data;
    RECT draw;
    UINT job_number, offset_page;
    DWORD flags;
} MfcPrintInfo;

// CPushRoutingView：命令經文件路由期間記住目前檢視；檢視解構時沿堆疊彈出仍指向自己的項目。
typedef struct MfcPushRoutingView {
    MfcWindow *old_view;
    MfcThreadState *thread;
    struct MfcPushRoutingView *old_push;
} MfcPushRoutingView;

// _AFX_MOUSEANCHORWND（x86 168 位元組）：中鍵按下後顯示的平移錨點彈出視窗。
typedef struct MfcMouseAnchorWindow {
    MfcWindow window;
    RECT drag;
    POINT anchor;
    BOOL quit;
    UINT anchor_id;
    HCURSOR cursor;
} MfcMouseAnchorWindow;

_Static_assert(sizeof(MfcPrintInfo) == 64 && offsetof(MfcPrintInfo, continue_printing) == 16 &&
               offsetof(MfcPrintInfo, current_page) == 20 && offsetof(MfcPrintInfo, draw) == 36 &&
               offsetof(MfcPrintInfo, flags) == 60, "x86 CPrintInfo");
_Static_assert(sizeof(MfcPushRoutingView) == 12, "x86 CPushRoutingView");
_Static_assert(sizeof(MfcWindow) == 0x80 && offsetof(MfcWindow, owner) == 0x5c, "x86 CWnd");
_Static_assert(sizeof(MfcView) == 0x88 && sizeof(MfcScrollView) == 0xb8 && sizeof(MfcFormView) == 0xd0 &&
               offsetof(MfcScrollView, map_mode) == 0x8c && offsetof(MfcScrollView, page_dev) == 0xa0 &&
               offsetof(MfcScrollView, inside_update) == 0xb4 && offsetof(MfcFormView, focus) == 0xc0 &&
               offsetof(MfcFormView, created_occ_info) == 0xcc, "x86 CView family");
_Static_assert(sizeof(MfcMouseAnchorWindow) == 0xa8 && offsetof(MfcMouseAnchorWindow, drag) == 0x80 &&
               offsetof(MfcMouseAnchorWindow, quit) == 0x98 && offsetof(MfcMouseAnchorWindow, cursor) == 0xa0,
               "x86 _AFX_MOUSEANCHORWND");
_Static_assert(offsetof(MfcViewVtable, is_selected) == 91 * 4 && offsetof(MfcViewVtable, on_prepare_dc) == 100 * 4 &&
               offsetof(MfcViewVtable, on_draw) == 105 * 4 && sizeof(MfcViewVtable) == 111 * 4 &&
               offsetof(MfcScrollViewVtable, get_wheel_scroll_distance) == 111 * 4, "x86 CView vtable");
_Static_assert(offsetof(MfcFrameWindow, active_view) == 0xdc, "MFC frame active view");

static const MfcViewVtable *view_methods(const MfcView *view) { return (const MfcViewVtable *)view->window.vtable; }
static const MfcScrollViewVtable *scroll_view_methods(const MfcScrollView *view) {
    return (const MfcScrollViewVtable *)view->view.window.vtable;
}

// 視窗上的 CScrollBar／子視窗啟用狀態與對話方塊項目，OLE 控制項站台與容器優先。
static BOOL view_window_enabled(const MfcWindow *window) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->is_enabled(site) : IsWindowEnabled(window->handle);
}

static MfcWindow *view_dialog_item(MfcWindow *window, int id) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->get_dialog_item(container, id)
                     : MfcWindowFromHandle(GetDlgItem(window->handle, id));
}

// AfxGetMainWnd：目前執行緒的 GetMainWnd（有作用中的 OLE 就地視窗時回傳它）。
static MfcWindow *view_main_window(void) {
    MfcWinThread *thread = AfxGetThread();
    return thread && thread->vtable && thread->vtable->get_main_window ? thread->vtable->get_main_window(thread)
                                                                     : NULL;
}

static const PRINTDLGW *view_print_dialog_data(const void *dialog) {
    return *(PRINTDLGW *const *)((const BYTE *)dialog + print_dialog_data_offset);
}

// 物件解構期間攔下的例外：以訊息方塊回報後刪除，不再往外擲出。
static void view_report_destructor_exception(MfcException *exception) {
    WCHAR detail[512] = {0};
    WCHAR text[640];
    if (exception->vtable->get_message(exception, detail, 512, NULL) && detail[0])
        wsprintfW(text, L"An exception was raised while an object was being destroyed.\n%s", detail);
    else
        lstrcpyW(text, L"An exception was raised while an object was being destroyed.");
    MfcAfxMessageBoxText(text, 0, 0);
    exception->vtable->destroy(exception, 1);
}

static void view_guard_destructor(MfcGuardedCall body, void *context) {
    MfcException *exception = mfc_call_guarded(body, context, NULL);
    if (exception)
        view_report_destructor_exception(exception);
}

// ---- CView：建構、解構與命令路由 ----

MfcView *__attribute__((thiscall)) MfcViewConstruct(MfcView *view) {
    MfcWindowInit(&view->window);
    view->document = NULL;
    view->initial_redraw = FALSE;
    return view;
}

static void view_remove_from_document(void *context) {
    MfcView *view = context;
    if (view->document)
        MfcDocumentRemoveView(view->document, view);
}

void __attribute__((thiscall)) MfcViewDestruct(MfcView *view) {
    MfcThreadState *state = AfxGetThreadState();
    while (state->routing_view == &view->window) {
        MfcPushRoutingView *push = state->push_routing_view;
        if (!push || !push->thread)
            break;
        push->thread->routing_view = push->old_view;
        push->thread->push_routing_view = push->old_push;
        push->thread = NULL;
    }
    view_guard_destructor(view_remove_from_document, view);
    MfcWindowDestroy(&view->window);
}

typedef struct ViewCommandCall {
    MfcView *view;
    UINT id;
    int code;
    void *extra;
    MfcCommandHandlerInfo *info;
    BOOL result;
} ViewCommandCall;

static void view_route_document(void *context) {
    ViewCommandCall *call = context;
    MfcDocument *document = call->view->document;
    call->result = document->vtable->on_command_message(document, call->id, call->code, call->extra, call->info);
}

// 先查檢視自己的命令對應，再交給文件；文件處理期間 m_pRoutingView 指向此檢視。
BOOL __attribute__((thiscall)) MfcViewOnCmdMsg(MfcView *view, UINT id, int code, void *extra,
                                              MfcCommandHandlerInfo *info) {
    if (MfcCommandTargetOnCmdMsg(view, id, code, extra, info))
        return TRUE;
    if (!view->document)
        return FALSE;
    MfcThreadState *state = AfxGetThreadState();
    MfcPushRoutingView push = {NULL, state, NULL};
    if (state) {
        push.old_push = state->push_routing_view;
        push.old_view = state->routing_view;
        state->routing_view = &view->window;
        state->push_routing_view = &push;
    }
    ViewCommandCall call = {view, id, code, extra, info, FALSE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(view_route_document, &call, &throw_info);
    if (push.thread) {
        push.thread->routing_view = push.old_view;
        push.thread->push_routing_view = push.old_push;
    }
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

// ---- CView：視窗外框、分割視窗與捲軸 ----

BOOL __attribute__((thiscall)) MfcViewPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    (void)window;
    if (!create->lpszClass) {
        AfxEndDeferRegisterClass(mfc_reg_frameorview);
        create->lpszClass = mfc_class_frame_or_view;
    }
    if (create->style & WS_BORDER) {
        create->dwExStyle |= WS_EX_CLIENTEDGE;
        create->style &= ~WS_BORDER;
    }
    return TRUE;
}

// adjustOutside 時捲軸畫在外框內側，視窗矩形要再加上捲軸寬度；有 WS_BORDER 時與邊框共用一個像素。
void __attribute__((thiscall)) MfcViewCalcWindowRect(MfcWindow *window, RECT *rect, UINT type) {
    MFC_ENSURE(rect);
    if (!type) {
        MfcWindowCalcWindowRect(window, rect, 0);
        return;
    }
    AdjustWindowRectEx(rect, 0, FALSE, MfcWindowGetExStyle(window));
    const DWORD style = MfcWindowGetStyle(window);
    const int shared = (style & WS_BORDER) ? 1 : 0;
    if (style & WS_VSCROLL)
        rect->right += MfcAfxData.vscroll_width - shared;
    if (style & WS_HSCROLL)
        rect->bottom += MfcAfxData.hscroll_height - shared;
}

// 父視窗是 CSplitterWnd 時回傳它；any_state 為 FALSE 時，任一祖先最小化就視為沒有分割視窗。
MfcWindow *WINAPI MfcViewGetParentSplitter(const MfcWindow *window, BOOL any_state) {
    MFC_ENSURE(window);
    MfcWindow *splitter = MfcWindowFromHandle(GetParent(window->handle));
    if (!MfcObjectIsKindOf(splitter, MfcClassCSplitterWnd()))
        return NULL;
    if (!any_state) {
        for (MfcWindow *ancestor = MfcWindowFromHandle(GetParent(window->handle)); ancestor;
             ancestor = MfcWindowFromHandle(GetParent(ancestor->handle))) {
            if (IsIconic(ancestor->handle))
                return NULL;
        }
    }
    return splitter;
}

// 自己沒有該方向捲軸、位於分割視窗窗格中時，改用分割視窗共用的捲軸控制項。
MfcWindow *__attribute__((thiscall)) MfcViewGetScrollBarCtrl(const MfcWindow *window, int bar) {
    if (MfcWindowGetStyle(window) & (bar ? WS_VSCROLL : WS_HSCROLL))
        return NULL;
    MfcWindow *splitter = MfcViewGetParentSplitter(window, TRUE);
    if (!splitter)
        return NULL;
    const UINT id = (UINT)GetDlgCtrlID(window->handle);
    const UINT pane = id - view_first_pane;
    if (pane > view_pane_span)
        return NULL;
    const int scroll = bar == SB_HORZ ? view_first_hscroll + (int)(id & 0xf) : view_first_vscroll + (int)(pane >> 4);
    return view_dialog_item(splitter, scroll);
}

// ---- CView：虛擬方法 ----

void __attribute__((thiscall)) MfcViewOnActivateView(MfcView *view, BOOL activate, MfcView *activated,
                                                    MfcView *deactivated) {
    (void)activated;
    (void)deactivated;
    if (activate && MfcWindowIsTopParentActive(&view->window))
        MfcWindowSetFocus(&view->window);
}

void __attribute__((thiscall)) MfcViewOnInitialUpdate(MfcView *view) {
    view_methods(view)->on_update(view, NULL, 0, NULL);
}

void __attribute__((thiscall)) MfcViewOnUpdate(MfcView *view, MfcView *sender, LPARAM hint, void *object) {
    (void)sender;
    (void)hint;
    (void)object;
    InvalidateRect(view->window.handle, NULL, TRUE);
}

// 預設只決定列印是否繼續：頁數未知（nMaxPage 0xffff）時只印第一頁。
void __attribute__((thiscall)) MfcViewOnPrepareDC(MfcView *view, void *dc, void *print_info) {
    (void)view;
    (void)dc;
    MfcPrintInfo *info = print_info;
    if (info)
        info->continue_printing = view_print_dialog_data(info->dialog)->nMaxPage != 0xffff || info->current_page == 1;
}

void __attribute__((thiscall)) MfcViewOnPrint(MfcView *view, void *dc, void *print_info) {
    (void)print_info;
    view_methods(view)->on_draw(view, dc);
}

DWORD __attribute__((thiscall)) MfcViewOnDropEx(MfcView *view, void *data, DWORD effect, DWORD list, POINT point) {
    (void)view;
    (void)data;
    (void)effect;
    (void)list;
    (void)point;
    return (DWORD)-1;
}

// OnDraw 是純虛擬函式；沒有覆寫就走 C 執行階段的純虛擬呼叫處理。
static void __attribute__((thiscall)) view_pure_draw(MfcView *view, void *dc) {
    (void)view;
    (void)dc;
    _purecall();
}

// 結束預覽：通知列印檢視收尾、恢復框架原狀態與作用中檢視，再銷毀預覽視窗。
void __attribute__((thiscall)) MfcViewOnEndPrintPreview(MfcView *view, void *dc, void *print_info, POINT point,
                                                       void *preview) {
    (void)point;
    MfcView *print_view = *(MfcView **)((BYTE *)preview + preview_print_view_offset);
    if (print_view)
        view_methods(print_view)->on_end_printing(print_view, dc, print_info);
    MfcFrameWindow *frame = AfxDynamicDownCast(MfcClassCFrameWnd(), MfcWindowGetParentFrame(&view->window));
    if (!frame)
        frame = (MfcFrameWindow *)view_main_window();
    MfcPrintPreviewState *state = *(MfcPrintPreviewState **)((BYTE *)preview + preview_state_offset);
    const MfcFrameWindowVtable *frame_methods = (const MfcFrameWindowVtable *)frame->window.vtable;
    frame_methods->on_set_preview_mode(frame, FALSE, state);
    MfcFrameWindowSetActiveView(frame, state->view_active_old, TRUE);
    if (frame != MfcWindowGetParentFrame(&view->window))
        view_methods(view)->on_activate_view(view, TRUE, view, view);
    MfcWindow *preview_window = preview;
    preview_window->vtable->destroy_window(preview_window);
    frame_methods->recalc_layout(frame, TRUE);
    SendMessageW(frame->window.handle, view_wm_set_message_string, view_ids_idle_message, 0);
    UpdateWindow(frame->window.handle);
}

// ---- CView：訊息處理 ----

int __attribute__((thiscall)) MfcViewOnCreate(MfcView *view, CREATESTRUCTW *create) {
    if (MfcWindowDefault(&view->window) == -1)
        return -1;
    MfcCreateContext *context = create->lpCreateParams;
    if (context && context->current_document)
        MfcDocumentAddView(context->current_document, view);
    return 0;
}

void __attribute__((thiscall)) MfcViewOnDestroy(MfcView *view) {
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
    if (frame && frame->active_view == view)
        MfcFrameWindowSetActiveView(frame, NULL, TRUE);
    MfcWindowOnDestroy(&view->window);
}

// 點擊已作用中但失去焦點的檢視時只重新啟用；否則讓框架切換作用中檢視。
int __attribute__((thiscall)) MfcViewOnMouseActivate(MfcView *view, MfcWindow *desktop, UINT hit, UINT message) {
    (void)desktop;
    (void)hit;
    (void)message;
    const int result = (int)MfcWindowDefault(&view->window);
    if (result == MA_NOACTIVATE || result == MA_NOACTIVATEANDEAT)
        return result;
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
    if (frame) {
        const HWND focus = GetFocus();
        if (frame->active_view == view && view->window.handle != focus && !IsChild(view->window.handle, focus))
            view_methods(view)->on_activate_view(view, TRUE, view, view);
        else
            MfcFrameWindowSetActiveView(frame, view, TRUE);
    }
    return result;
}

typedef struct ViewDrawCall {
    MfcView *view;
    MfcDC *dc;
} ViewDrawCall;

static void view_prepare_and_draw(void *context) {
    ViewDrawCall *call = context;
    const MfcViewVtable *methods = view_methods(call->view);
    methods->on_prepare_dc(call->view, call->dc, NULL);
    methods->on_draw(call->view, call->dc);
}

void __attribute__((thiscall)) MfcViewOnPaint(MfcView *view) {
    MfcPaintDC dc;
    MfcPaintDCConstruct(&dc, &view->window);
    ViewDrawCall call = {view, &dc.dc};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(view_prepare_and_draw, &call, &throw_info);
    MfcPaintDCDestruct(&dc);
    if (exception)
        mfc_rethrow(exception, throw_info);
}

// WM_PRINTCLIENT：PRF_ERASEBKGND 先送 WM_ERASEBKGND，PRF_CLIENT 再直接 OnDraw。
LRESULT __attribute__((thiscall)) MfcViewOnPrintClient(MfcView *view, MfcDC *dc, UINT flags) {
    if (flags & PRF_ERASEBKGND)
        SendMessageW(view->window.handle, WM_ERASEBKGND, (WPARAM)(dc ? dc->handle : NULL), 0);
    if (flags & PRF_CLIENT)
        view_methods(view)->on_draw(view, dc);
    return 0;
}

static BOOL view_splitter_call(MfcWindow *splitter, unsigned slot, BOOL argument) {
    return ((BOOL (__attribute__((thiscall)) *)(MfcWindow *, BOOL))virtual_slot(splitter, slot))(splitter, argument);
}

BOOL __attribute__((thiscall)) MfcViewOnSplitCmd(MfcView *view, UINT id) {
    (void)id;
    MfcWindow *splitter = MfcViewGetParentSplitter(&view->window, FALSE);
    if (!splitter)
        return FALSE;
    ((BOOL (__attribute__((thiscall)) *)(MfcWindow *))virtual_slot(splitter, splitter_keyboard_split_slot))(splitter);
    return TRUE;
}

void __attribute__((thiscall)) MfcViewOnUpdateSplitCmd(MfcView *view, MfcCommandUi *ui) {
    MFC_ENSURE(ui);
    MfcWindow *splitter = MfcViewGetParentSplitter(&view->window, FALSE);
    const BOOL tracking = splitter && *(const BOOL *)((const BYTE *)splitter + splitter_tracking_offset);
    ui->vtable->enable(ui, splitter && !tracking);
}

void __attribute__((thiscall)) MfcViewOnUpdateNextPaneMenu(MfcView *view, MfcCommandUi *ui) {
    MfcWindow *splitter = MfcViewGetParentSplitter(&view->window, FALSE);
    const BOOL enable = splitter && view_splitter_call(splitter, splitter_can_activate_next_slot, ui->id == view_id_prev_pane);
    ui->vtable->enable(ui, enable);
}

BOOL __attribute__((thiscall)) MfcViewOnNextPaneCmd(MfcView *view, UINT id) {
    MfcWindow *splitter = MfcViewGetParentSplitter(&view->window, FALSE);
    if (!splitter)
        return FALSE;
    ((void (__attribute__((thiscall)) *)(MfcWindow *, BOOL))virtual_slot(splitter, splitter_activate_next_slot))(
        splitter, id == view_id_prev_pane);
    return TRUE;
}

// ON_MESSAGE_VOID(WM_INITIALUPDATE, OnInitialUpdate) 經 vtable 呼叫，衍生類別的覆寫才會生效。
static void __attribute__((thiscall)) view_initial_update_message(MfcView *view) {
    view_methods(view)->on_initial_update(view);
}

const MfcMessageMap *WINAPI MfcViewThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_PAINT, 0, 0, 0, 19, MfcViewOnPaint},
        {WM_MOUSEACTIVATE, 0, 0, 0, 12, MfcViewOnMouseActivate},
        {WM_CREATE, 0, 0, 0, 13, MfcViewOnCreate},
        {WM_DESTROY, 0, 0, 0, 19, MfcViewOnDestroy},
        {WM_COMMAND, 0, view_id_split, view_id_split, 61, MfcViewOnSplitCmd},
        {WM_COMMAND, 0xffffffffu, view_id_split, view_id_split, 66, MfcViewOnUpdateSplitCmd},
        {WM_COMMAND, 0xffffffffu, view_id_next_pane, view_id_next_pane, 66, MfcViewOnUpdateNextPaneMenu},
        {WM_COMMAND, 0, view_id_next_pane, view_id_next_pane, 61, MfcViewOnNextPaneCmd},
        {WM_COMMAND, 0xffffffffu, view_id_prev_pane, view_id_prev_pane, 66, MfcViewOnUpdateNextPaneMenu},
        {WM_COMMAND, 0, view_id_prev_pane, view_id_prev_pane, 61, MfcViewOnNextPaneCmd},
        {view_wm_initial_update, 0, 0, 0, 19, view_initial_update_message},
        {WM_PRINTCLIENT, 0, 0, 0, 86, MfcViewOnPrintClient},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

// ---- CScrollView：建構與捲動狀態 ----

static const MfcScrollViewVtable scroll_view_vtable;
static const MfcScrollViewVtable form_view_vtable;

MfcScrollView *__attribute__((thiscall)) MfcScrollViewConstruct(MfcScrollView *view) {
    MfcViewConstruct(&view->view);
    view->view.window.vtable = &scroll_view_vtable.view.window;
    view->anchor_window = NULL;
    view->map_mode = 0;
    view->total_log = view->total_dev = view->page_dev = view->line_dev = (SIZE){0, 0};
    view->center = view->inside_update = FALSE;
    return view;
}

static void scroll_view_delete_anchor(MfcScrollView *view) {
    MfcWindow *anchor = view->anchor_window;
    if (anchor) {
        anchor->vtable->destroy_window(anchor);
        anchor = view->anchor_window;
        if (anchor)
            anchor->vtable->destroy(anchor, 1);
    }
    view->anchor_window = NULL;
}

void __attribute__((thiscall)) MfcScrollViewDestruct(MfcScrollView *view) {
    view->view.window.vtable = &scroll_view_vtable.view.window;
    scroll_view_delete_anchor(view);
    MfcViewDestruct(&view->view);
}

static MfcWindow *__attribute__((thiscall)) delete_scroll_view(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcScrollViewDestruct, sizeof(MfcScrollView));
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcScrollViewGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CScrollView;
}

// CScrollView::sizeDefault：SetScrollSizes 的頁面與行距預設值（{0,0} 代表依總大小推算）。
const SIZE MfcScrollViewSizeDefault = {0, 0};

POINT *__attribute__((thiscall)) MfcScrollViewGetDeviceScrollPosition(const MfcScrollView *view, POINT *out) {
    const int y = MfcWindowGetScrollPos(&view->view.window, SB_VERT);
    out->x = MfcWindowGetScrollPos(&view->view.window, SB_HORZ);
    out->y = y;
    return out;
}

void __attribute__((thiscall)) MfcScrollViewGetDeviceScrollSizes(const MfcScrollView *view, int *map_mode, SIZE *total,
                                                                SIZE *page, SIZE *line) {
    *map_mode = view->map_mode;
    *total = view->total_dev;
    *page = view->page_dev;
    *line = view->line_dev;
}

// 邏輯座標的捲動位置；置中時用戶區比內容大的方向回報負的原點位移。
POINT *__attribute__((thiscall)) MfcScrollViewGetScrollPosition(const MfcScrollView *view, POINT *out) {
    if (view->map_mode == view_scale_to_fit) {
        *out = (POINT){0, 0};
        return out;
    }
    POINT position;
    MfcScrollViewGetDeviceScrollPosition(view, &position);
    if (view->center) {
        RECT client = {0, 0, 0, 0};
        GetClientRect(view->view.window.handle, &client);
        if (view->total_dev.cx < client.right - client.left)
            position.x = -((client.right - client.left - view->total_dev.cx) / 2);
        if (view->total_dev.cy < client.bottom - client.top)
            position.y = -((client.bottom - client.top - view->total_dev.cy) / 2);
    }
    if (view->map_mode != MM_TEXT) {
        MfcWindowedDC dc;
        MfcWindowDCConstruct(&dc, NULL);
        dc.dc.vtable->set_map_mode(&dc.dc, view->map_mode);
        DPtoLP(dc.dc.attribute, &position, 1);
        MfcWindowedDCDestruct(&dc);
    }
    *out = position;
    return out;
}

// 沒有共用捲軸控制項的方向才要保留自身捲軸的空間；WS_BORDER 與邊框共用一個像素。
void __attribute__((thiscall)) MfcScrollViewGetScrollBarSizes(MfcScrollView *view, SIZE *size) {
    MfcWindow *window = &view->view.window;
    *size = (SIZE){0, 0};
    const DWORD style = MfcWindowGetStyle(window);
    if (!window->vtable->get_scrollbar_control(window, SB_VERT)) {
        size->cx = MfcAfxData.vscroll_width;
        if (style & WS_BORDER)
            --size->cx;
    }
    if (!window->vtable->get_scrollbar_control(window, SB_HORZ)) {
        size->cy = MfcAfxData.hscroll_height;
        if (style & WS_BORDER)
            --size->cy;
    }
}

// 不含捲軸時的用戶區大小；回傳此大小是否足以放下捲軸。
BOOL __attribute__((thiscall)) MfcScrollViewGetTrueClientSize(MfcScrollView *view, SIZE *size, SIZE *scroll) {
    RECT client = {0, 0, 0, 0};
    GetClientRect(view->view.window.handle, &client);
    size->cx = client.right;
    size->cy = client.bottom;
    const DWORD style = MfcWindowGetStyle(&view->view.window);
    MfcScrollViewGetScrollBarSizes(view, scroll);
    if (scroll->cx && (style & WS_VSCROLL))
        size->cx += scroll->cx;
    if (scroll->cy && (style & WS_HSCROLL))
        size->cy += scroll->cy;
    return size->cx > scroll->cx && size->cy > scroll->cy;
}

// 依用戶區大小決定兩向捲軸是否需要、捲動範圍與夾回範圍內的新位置；一向的捲軸可能讓另一向也需要捲軸。
void __attribute__((thiscall)) MfcScrollViewGetScrollBarState(MfcScrollView *view, SIZE client, SIZE *need,
                                                             SIZE *range, POINT *move, BOOL inside_client) {
    SIZE scroll;
    MfcScrollViewGetScrollBarSizes(view, &scroll);
    range->cx = view->total_dev.cx - client.cx;
    range->cy = view->total_dev.cy - client.cy;
    MfcScrollViewGetDeviceScrollPosition(view, move);
    BOOL need_horizontal = range->cx > 0;
    if (!need_horizontal)
        move->x = 0;
    else if (inside_client)
        range->cy += scroll.cy;
    const BOOL need_vertical = range->cy > 0;
    if (!need_vertical)
        move->y = 0;
    else if (inside_client)
        range->cx += scroll.cx;
    if (need_vertical && !need_horizontal && range->cx > 0) {
        need_horizontal = TRUE;
        range->cy += scroll.cy;
    }
    if (range->cx > 0 && move->x >= range->cx)
        move->x = range->cx;
    if (range->cy > 0 && move->y >= range->cy)
        move->y = range->cy;
    need->cx = need_horizontal;
    need->cy = need_vertical;
}

void __attribute__((thiscall)) MfcScrollViewScrollToDevicePosition(MfcScrollView *view, POINT position) {
    MfcWindow *window = &view->view.window;
    const int x = MfcWindowGetScrollPos(window, SB_HORZ);
    MfcWindowSetScrollPos(window, SB_HORZ, position.x, TRUE);
    const int y = MfcWindowGetScrollPos(window, SB_VERT);
    MfcWindowSetScrollPos(window, SB_VERT, position.y, TRUE);
    MfcWindowScroll(window, x - position.x, y - position.y, NULL, NULL);
}

// 重新計算捲軸：父視窗可經 WM_RECALCPARENT 提供用戶區（就地編輯時），否則用自身真正的用戶區。
void __attribute__((thiscall)) MfcScrollViewUpdateBars(MfcScrollView *view) {
    if (view->inside_update)
        return;
    view->inside_update = TRUE;
    MfcWindow *window = &view->view.window;
    RECT client_rect = {0, 0, 0, 0};
    BOOL calc_client = TRUE;
    MfcWindow *parent = MfcWindowFromHandle(GetParent(window->handle));
    if (parent && SendMessageW(parent->handle, view_wm_recalc_parent, 0, (LPARAM)&client_rect))
        calc_client = FALSE;
    SIZE client = {0, 0}, scroll = {0, 0};
    if (calc_client) {
        if (!MfcScrollViewGetTrueClientSize(view, &client, &scroll)) {
            RECT rect = {0, 0, 0, 0};
            GetClientRect(window->handle, &rect);
            if (rect.right > 0 && rect.bottom > 0)
                MfcWindowEnableScrollBarControl(window, SB_BOTH, FALSE);
            view->inside_update = FALSE;
            return;
        }
    } else {
        MfcScrollViewGetScrollBarSizes(view, &scroll);
        client.cx = client_rect.right - client_rect.left;
        client.cy = client_rect.bottom - client_rect.top;
    }
    SIZE need = {0, 0}, range = {0, 0};
    POINT move = {0, 0};
    MfcScrollViewGetScrollBarState(view, client, &need, &range, &move, calc_client);
    if (need.cx)
        client.cy -= scroll.cy;
    if (need.cy)
        client.cx -= scroll.cx;
    MfcScrollViewScrollToDevicePosition(view, move);
    SCROLLINFO info = {.cbSize = sizeof(info), .fMask = SIF_PAGE | SIF_RANGE, .nMin = 0};
    MfcWindowEnableScrollBarControl(window, SB_HORZ, need.cx);
    if (need.cx) {
        info.nPage = (UINT)client.cx;
        info.nMax = view->total_dev.cx - 1;
        if (!MfcWindowSetScrollInfo(window, SB_HORZ, &info, TRUE))
            MfcWindowSetScrollRange(window, SB_HORZ, 0, range.cx, TRUE);
    }
    MfcWindowEnableScrollBarControl(window, SB_VERT, need.cy);
    if (need.cy) {
        info.nPage = (UINT)client.cy;
        info.nMax = view->total_dev.cy - 1;
        if (!MfcWindowSetScrollInfo(window, SB_VERT, &info, TRUE))
            MfcWindowSetScrollRange(window, SB_VERT, 0, range.cy, TRUE);
    }
    view->inside_update = FALSE;
}

// 換算邏輯大小到裝置座標（螢幕 DC 的映射模式），未指定的頁面與行距取總長的十分之一。
void __attribute__((thiscall)) MfcScrollViewSetScrollSizes(MfcScrollView *view, int map_mode, SIZE total,
                                                          const SIZE *page, const SIZE *line) {
    const int old_mode = view->map_mode;
    view->map_mode = map_mode;
    view->total_log = total;
    MfcWindowedDC dc;
    MfcWindowDCConstruct(&dc, NULL);
    dc.dc.vtable->set_map_mode(&dc.dc, view->map_mode);
    view->total_dev = view->total_log;
    LPtoDP(dc.dc.attribute, (POINT *)&view->total_dev, 1);
    view->page_dev = *page;
    LPtoDP(dc.dc.attribute, (POINT *)&view->page_dev, 1);
    view->line_dev = *line;
    LPtoDP(dc.dc.attribute, (POINT *)&view->line_dev, 1);
    if (view->total_dev.cy < 0)
        view->total_dev.cy = -view->total_dev.cy;
    if (view->page_dev.cy < 0)
        view->page_dev.cy = -view->page_dev.cy;
    if (view->line_dev.cy < 0)
        view->line_dev.cy = -view->line_dev.cy;
    MfcWindowedDCDestruct(&dc);
    if (!view->page_dev.cx)
        view->page_dev.cx = view->total_dev.cx / 10;
    if (!view->page_dev.cy)
        view->page_dev.cy = view->total_dev.cy / 10;
    if (!view->line_dev.cx)
        view->line_dev.cx = view->page_dev.cx / 10;
    if (!view->line_dev.cy)
        view->line_dev.cy = view->page_dev.cy / 10;
    if (view->view.window.handle) {
        MfcScrollViewUpdateBars(view);
        if (old_mode != view->map_mode)
            InvalidateRect(view->view.window.handle, NULL, TRUE);
    }
}

// 縮放至視窗大小（MM_SCALETOFIT）：不顯示捲軸，裝置大小永遠等於用戶區。
void __attribute__((thiscall)) MfcScrollViewSetScaleToFitSize(MfcScrollView *view, SIZE total) {
    MfcWindow *window = &view->view.window;
    view->map_mode = view_scale_to_fit;
    view->total_log = total;
    if (window->handle && (MfcWindowGetStyle(window) & (WS_HSCROLL | WS_VSCROLL))) {
        MfcWindowSetScrollPos(window, SB_HORZ, 0, TRUE);
        MfcWindowSetScrollPos(window, SB_VERT, 0, TRUE);
        MfcWindowEnableScrollBarControl(window, SB_BOTH, FALSE);
    }
    RECT client = {0, 0, 0, 0};
    GetClientRect(window->handle, &client);
    view->total_dev.cx = client.right - client.left;
    view->total_dev.cy = client.bottom - client.top;
    if (window->handle) {
        MfcScrollViewUpdateBars(view);
        InvalidateRect(window->handle, NULL, TRUE);
    }
}

void __attribute__((thiscall)) MfcScrollViewScrollToPosition(MfcScrollView *view, POINT position) {
    MfcWindow *window = &view->view.window;
    if (view->map_mode != MM_TEXT) {
        MfcWindowedDC dc;
        MfcWindowDCConstruct(&dc, NULL);
        dc.dc.vtable->set_map_mode(&dc.dc, view->map_mode);
        LPtoDP(dc.dc.attribute, &position, 1);
        MfcWindowedDCDestruct(&dc);
    }
    const int x_max = MfcWindowGetScrollLimit(window, SB_HORZ), y_max = MfcWindowGetScrollLimit(window, SB_VERT);
    if (position.x < 0)
        position.x = 0;
    else if (position.x > x_max)
        position.x = x_max;
    if (position.y < 0)
        position.y = 0;
    else if (position.y > y_max)
        position.y = y_max;
    MfcScrollViewScrollToDevicePosition(view, position);
}

// 把指定的裝置座標點捲到用戶區中央，位置夾在捲軸範圍內。
void __attribute__((thiscall)) MfcScrollViewCenterOnPoint(MfcScrollView *view, POINT center) {
    MfcWindow *window = &view->view.window;
    RECT client = {0, 0, 0, 0};
    GetClientRect(window->handle, &client);
    int x = center.x - (client.right - client.left) / 2;
    int y = center.y - (client.bottom - client.top) / 2;
    const DWORD style = MfcWindowGetStyle(window);
    if (!(style & WS_HSCROLL) || x < 0)
        x = 0;
    else {
        const int limit = MfcWindowGetScrollLimit(window, SB_HORZ);
        if (x > limit)
            x = limit;
    }
    if (!(style & WS_VSCROLL) || y < 0)
        y = 0;
    else {
        const int limit = MfcWindowGetScrollLimit(window, SB_VERT);
        if (y > limit)
            y = limit;
    }
    MfcWindowSetScrollPos(window, SB_HORZ, x, TRUE);
    MfcWindowSetScrollPos(window, SB_VERT, y, TRUE);
}

// 用畫刷填滿內容範圍以外的用戶區（右側與下方兩塊）。
void __attribute__((thiscall)) MfcScrollViewFillOutsideRect(MfcScrollView *view, MfcDC *dc, MfcGdiObject *brush) {
    const HBRUSH handle = brush ? (HBRUSH)brush->handle : NULL;
    RECT rect = {0, 0, 0, 0};
    GetClientRect(view->view.window.handle, &rect);
    rect.left = view->total_dev.cx;
    if (!IsRectEmpty(&rect))
        FillRect(dc->handle, &rect, handle);
    rect.right = view->total_dev.cx;
    rect.top = view->total_dev.cy;
    rect.left = 0;
    if (!IsRectEmpty(&rect))
        FillRect(dc->handle, &rect, handle);
}

// 調整父框架大小，讓檢視剛好放下整份內容；shrink_only 時只縮不放。
void __attribute__((thiscall)) MfcScrollViewResizeParentToFit(MfcScrollView *view, BOOL shrink_only) {
    MfcWindow *window = &view->view.window;
    RECT client = {0, 0, 0, 0};
    GetWindowRect(window->handle, &client);
    RECT rect = client;
    window->vtable->calc_window_rect(window, &rect, 0);
    client.left += client.left - rect.left;
    client.top += client.top - rect.top;
    client.right -= rect.right - client.right;
    client.bottom -= rect.bottom - client.bottom;
    OffsetRect(&client, -client.left, -client.top);
    RECT desired = {0, 0, view->total_dev.cx, view->total_dev.cy};
    if (shrink_only) {
        if (client.right <= view->total_dev.cx)
            desired.right = client.right;
        if (client.bottom <= view->total_dev.cy)
            desired.bottom = client.bottom;
    }
    window->vtable->calc_window_rect(window, &desired, 1);
    OffsetRect(&desired, -desired.left, -desired.top);
    if (shrink_only) {
        if (client.right <= view->total_dev.cx)
            desired.right = client.right;
        if (client.bottom <= view->total_dev.cy)
            desired.bottom = client.bottom;
    }
    MfcFrameWindow *frame = MfcWindowGetParentFrame(window);
    MFC_ENSURE(frame);
    RECT frame_rect = {0, 0, 0, 0};
    GetWindowRect(frame->window.handle, &frame_rect);
    MfcWindowSetPosition(&frame->window, NULL, 0, 0,
                         frame_rect.right - frame_rect.left + desired.right - client.right,
                         frame_rect.bottom - frame_rect.top + desired.bottom - client.bottom,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// 兩向是否有可用的捲軸（自身樣式或分割視窗共用且啟用的捲軸控制項）。
void __attribute__((thiscall)) MfcScrollViewCheckScrollBars(const MfcScrollView *view, BOOL *horizontal, BOOL *vertical) {
    const MfcWindow *window = &view->view.window;
    const DWORD style = MfcWindowGetStyle(window);
    MfcWindow *bar = window->vtable->get_scrollbar_control(window, SB_VERT);
    *vertical = (bar && view_window_enabled(bar)) || (style & WS_VSCROLL);
    bar = window->vtable->get_scrollbar_control(window, SB_HORZ);
    *horizontal = (bar && view_window_enabled(bar)) || (style & WS_HSCROLL);
}

// ---- CScrollView：虛擬方法 ----

void __attribute__((thiscall)) MfcScrollViewCalcWindowRect(MfcWindow *window, RECT *rect, UINT type) {
    MfcScrollView *view = (MfcScrollView *)window;
    if (type != 1) {
        AdjustWindowRectEx(rect, MfcWindowGetStyle(window), FALSE, MfcWindowGetExStyle(window) & ~WS_EX_CLIENTEDGE);
        return;
    }
    AdjustWindowRectEx(rect, 0, FALSE, MfcWindowGetExStyle(window));
    if (view->map_mode == view_scale_to_fit)
        return;
    // 就地編輯時捲軸畫在外側，內容放不下的方向要加上捲軸寬度。
    const int range_x = view->total_dev.cx - (rect->right - rect->left);
    const int range_y = view->total_dev.cy - (rect->bottom - rect->top);
    SIZE scroll = {0, 0};
    MfcScrollViewGetScrollBarSizes(view, &scroll);
    if (range_y > 0)
        rect->right += scroll.cx;
    if (range_x > 0)
        rect->bottom += scroll.cy;
}

void __attribute__((thiscall)) MfcScrollViewOnPrepareDC(MfcView *base, void *dc_object, void *print_info) {
    MfcScrollView *view = (MfcScrollView *)base;
    MfcDC *dc = dc_object;
    if (base->initial_redraw)
        return;
    SIZE previous;
    if (view->map_mode == view_scale_to_fit) {
        dc->vtable->set_map_mode(dc, MM_ANISOTROPIC);
        dc->vtable->set_window_ext(dc, &previous, view->total_log.cx, view->total_log.cy);
        dc->vtable->set_viewport_ext(dc, &previous, view->total_dev.cx, view->total_dev.cy);
    } else {
        dc->vtable->set_map_mode(dc, view->map_mode);
    }
    POINT origin = {0, 0};
    if (!dc->printing) {
        POINT position;
        MfcScrollViewGetDeviceScrollPosition(view, &position);
        origin.x = -position.x;
        origin.y = -position.y;
        if (view->center) {
            RECT client = {0, 0, 0, 0};
            GetClientRect(base->window.handle, &client);
            if (view->total_dev.cx < client.right - client.left)
                origin.x = (client.right - client.left - view->total_dev.cx) / 2;
            if (view->total_dev.cy < client.bottom - client.top)
                origin.y = (client.bottom - client.top - view->total_dev.cy) / 2;
        }
    }
    POINT previous_origin;
    dc->vtable->set_viewport_org(dc, &previous_origin, origin.x, origin.y);
    MfcViewOnPrepareDC(base, dc, print_info);
}

static int scroll_view_track(UINT code, int position, int thumb, int line, int page) {
    switch (code) {
    case SB_TOP:
        return 0;
    case SB_BOTTOM:
        return INT_MAX;
    case SB_LINEUP:
        return position - line;
    case SB_LINEDOWN:
        return position + line;
    case SB_PAGEUP:
        return position - page;
    case SB_PAGEDOWN:
        return position + page;
    case SB_THUMBTRACK:
        return thumb;
    default:
        return position;
    }
}

// 低位元組是水平捲動碼、高位元組是垂直捲動碼；0xff 代表該方向不動。
BOOL __attribute__((thiscall)) MfcScrollViewOnScroll(MfcView *base, UINT code, UINT position, BOOL scroll) {
    MfcScrollView *view = (MfcScrollView *)base;
    const int x_original = MfcWindowGetScrollPos(&base->window, SB_HORZ);
    const int x = scroll_view_track(LOBYTE(code), x_original, (int)position, view->line_dev.cx, view->page_dev.cx);
    const int y_original = MfcWindowGetScrollPos(&base->window, SB_VERT);
    const int y = scroll_view_track(HIBYTE(code), y_original, (int)position, view->line_dev.cy, view->page_dev.cy);
    const BOOL result = view_methods(base)->on_scroll_by(base, (SIZE){x - x_original, y - y_original}, scroll);
    if (result && scroll)
        UpdateWindow(base->window.handle);
    return result;
}

BOOL __attribute__((thiscall)) MfcScrollViewOnScrollBy(MfcView *base, SIZE distance, BOOL scroll) {
    MfcWindow *window = &base->window;
    const DWORD style = MfcWindowGetStyle(window);
    MfcWindow *bar = window->vtable->get_scrollbar_control(window, SB_VERT);
    if ((bar && !view_window_enabled(bar)) || (!bar && !(style & WS_VSCROLL)))
        distance.cy = 0;
    bar = window->vtable->get_scrollbar_control(window, SB_HORZ);
    if ((bar && !view_window_enabled(bar)) || (!bar && !(style & WS_HSCROLL)))
        distance.cx = 0;
    const int x_original = MfcWindowGetScrollPos(window, SB_HORZ);
    const int x_max = MfcWindowGetScrollLimit(window, SB_HORZ);
    int x = x_original + distance.cx;
    if (x < 0)
        x = 0;
    else if (x > x_max)
        x = x_max;
    const int y_original = MfcWindowGetScrollPos(window, SB_VERT);
    const int y_max = MfcWindowGetScrollLimit(window, SB_VERT);
    int y = y_original + distance.cy;
    if (y < 0)
        y = 0;
    else if (y > y_max)
        y = y_max;
    if (x == x_original && y == y_original)
        return FALSE;
    if (scroll) {
        MfcWindowScroll(window, -(x - x_original), -(y - y_original), NULL, NULL);
        if (x != x_original)
            MfcWindowSetScrollPos(window, SB_HORZ, x, TRUE);
        if (y != y_original)
            MfcWindowSetScrollPos(window, SB_VERT, y, TRUE);
    }
    return TRUE;
}

// 中鍵平移時每次計時器的捲動距離：游標超出錨點的距離取十分之一。
SIZE *__attribute__((thiscall)) MfcScrollViewGetWheelScrollDistance(MfcView *view, SIZE *out, SIZE distance,
                                                                   BOOL horizontal, BOOL vertical) {
    (void)view;
    out->cx = horizontal ? distance.cx / 10 : 0;
    out->cy = vertical ? distance.cy / 10 : 0;
    return out;
}

// ---- CScrollView：滑鼠滾輪 ----

static UINT mfc_wheel_scroll_lines;

// SPI_GETWHEELSCROLLLINES 的快取；WM_SETTINGCHANGE 會清掉 mfc_got_scroll_lines 重新讀取。
static UINT mfc_mouse_scroll_lines(void) {
    if (!mfc_got_scroll_lines) {
        mfc_got_scroll_lines = TRUE;
        mfc_wheel_scroll_lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &mfc_wheel_scroll_lines, 0);
    }
    return mfc_wheel_scroll_lines;
}

BOOL __attribute__((thiscall)) MfcScrollViewDoMouseWheel(MfcScrollView *view, UINT flags, short delta, POINT point) {
    (void)flags;
    (void)point;
    BOOL horizontal = FALSE, vertical = FALSE;
    MfcScrollViewCheckScrollBars(view, &horizontal, &vertical);
    if (!vertical && !horizontal)
        return FALSE;
    const UINT lines = mfc_mouse_scroll_lines();
    const int count = MulDiv(-delta, (int)lines, WHEEL_DELTA);
    const BOOL vertical_axis = vertical;
    const int page = vertical_axis ? view->page_dev.cy : view->page_dev.cx;
    int move;
    if (lines == WHEEL_PAGESCROLL) {
        move = delta > 0 ? -page : page;
    } else {
        move = count * (vertical_axis ? view->line_dev.cy : view->line_dev.cx);
        if (move >= page)
            move = page;
    }
    const SIZE distance = vertical_axis ? (SIZE){0, move} : (SIZE){move, 0};
    const BOOL result = view_methods(&view->view)->on_scroll_by(&view->view, distance, TRUE);
    if (result)
        UpdateWindow(view->view.window.handle);
    return result;
}

// Shift／Ctrl 滾輪交給預設處理；位於分割視窗中時由分割視窗同步捲動各窗格。
BOOL __attribute__((thiscall)) MfcScrollViewOnMouseWheel(MfcScrollView *view, UINT flags, short delta, POINT point) {
    if ((flags & (MK_SHIFT | MK_CONTROL)) || MfcViewGetParentSplitter(&view->view.window, TRUE))
        return FALSE;
    return MfcScrollViewDoMouseWheel(view, flags, delta, point);
}

void __attribute__((thiscall)) MfcScrollViewOnHScroll(MfcScrollView *view, UINT code, UINT position, MfcWindow *bar) {
    MfcWindow *window = &view->view.window;
    if (bar && MfcWindowSendChildNotifyLastMsg(bar, NULL))
        return;
    if (bar != window->vtable->get_scrollbar_control(window, SB_HORZ))
        return;
    view_methods(&view->view)->on_scroll(&view->view, MAKEWORD(code, 0xff), position, TRUE);
}

void __attribute__((thiscall)) MfcScrollViewOnVScroll(MfcScrollView *view, UINT code, UINT position, MfcWindow *bar) {
    MfcWindow *window = &view->view.window;
    if (bar && MfcWindowSendChildNotifyLastMsg(bar, NULL))
        return;
    if (bar != window->vtable->get_scrollbar_control(window, SB_VERT))
        return;
    view_methods(&view->view)->on_scroll(&view->view, MAKEWORD(0xff, code), position, TRUE);
}

void __attribute__((thiscall)) MfcScrollViewOnSize(MfcScrollView *view, UINT type, int cx, int cy) {
    (void)type;
    (void)cx;
    (void)cy;
    MfcWindowDefault(&view->view.window);
    if (view->map_mode == view_scale_to_fit)
        MfcScrollViewSetScaleToFitSize(view, view->total_log);
    else
        MfcScrollViewUpdateBars(view);
}

// WM_PRINTCLIENT：先把目標 DC 的內容複製到 32 位元 DIB，在記憶體 DC 上以原點 (0,0) 重畫後整塊貼回。
LRESULT __attribute__((thiscall)) MfcScrollViewOnPrintClient(MfcScrollView *view, MfcDC *dc, UINT flags) {
    (void)flags;
    if (!dc || !dc->handle)
        return 0;
    MfcDC memory;
    MfcDCConstruct(&memory);
    MfcDCAttach(&memory, CreateCompatibleDC(dc->handle));
    RECT client = {0, 0, 0, 0};
    GetClientRect(view->view.window.handle, &client);
    const int width = client.right - client.left, height = client.bottom - client.top;
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = width, .biHeight = height,
                                     .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
    void *bits = NULL;
    const HBITMAP bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    const HGDIOBJ previous = bitmap ? SelectObject(memory.handle, bitmap) : NULL;
    BitBlt(memory.handle, 0, 0, width, height, dc->handle, 0, 0, SRCCOPY);
    POINT origin;
    memory.vtable->set_viewport_org(&memory, &origin, 0, 0);
    MfcDCSetWindowOrg(&memory, &origin, 0, 0);
    memory.vtable->set_map_mode(&memory, MM_TEXT);
    ViewDrawCall call = {&view->view, &memory};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(view_prepare_and_draw, &call, &throw_info);
    if (!exception)
        BitBlt(dc->handle, 0, 0, width, height, memory.handle, 0, 0, SRCCOPY);
    if (previous)
        SelectObject(memory.handle, previous);
    if (bitmap)
        DeleteObject(bitmap);
    MfcDCDestruct(&memory);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return 0;
}

// ---- CScrollView：中鍵平移錨點視窗 ----

static const MfcWindowVtable anchor_vtable;

static MfcMouseAnchorWindow *anchor_construct(MfcMouseAnchorWindow *anchor, const POINT *point) {
    MfcWindowInit(&anchor->window);
    anchor->window.vtable = &anchor_vtable;
    anchor->drag = (RECT){0, 0, 0, 0};
    anchor->anchor = *point;
    anchor->quit = FALSE;
    return anchor;
}

static void __attribute__((thiscall)) anchor_destruct(MfcMouseAnchorWindow *anchor) {
    anchor->window.vtable = &anchor_vtable;
    MfcWindowDestroy(&anchor->window);
}

static MfcWindow *__attribute__((thiscall)) delete_anchor(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)anchor_destruct, sizeof(MfcMouseAnchorWindow));
}

static MfcScrollView *anchor_owner(const MfcMouseAnchorWindow *anchor) {
    const HWND owner = anchor->window.owner;
    return (MfcScrollView *)MfcWindowFromHandle(owner ? owner : GetParent(anchor->window.handle));
}

// 鍵盤、其他滑鼠鍵與滾輪都結束平移；放開中鍵時游標離開雙擊範圍才結束（按住拖曳的用法）。
static LRESULT __attribute__((thiscall)) anchor_window_proc(MfcWindow *window, UINT message, WPARAM wparam,
                                                           LPARAM lparam) {
    MfcMouseAnchorWindow *anchor = (MfcMouseAnchorWindow *)window;
    switch (message) {
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_CHAR:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MOUSEWHEEL:
        anchor->quit = TRUE;
        break;
    case WM_MBUTTONUP: {
        POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        ClientToScreen(window->handle, &point);
        if (!PtInRect(&anchor->drag, point))
            anchor->quit = TRUE;
        break;
    }
    default:
        break;
    }
    return MfcWindowWindowProc(window, message, wparam, lparam);
}

// 每 50 ms 依游標相對錨點的方位換成平移游標並捲動檢視；結束時移除錨點並交回滑鼠。
static void __attribute__((thiscall)) anchor_on_timer(MfcMouseAnchorWindow *anchor, UINT_PTR id) {
    (void)id;
    POINT cursor = {0, 0};
    GetCursorPos(&cursor);
    RECT rect = {0, 0, 0, 0};
    GetWindowRect(anchor->window.handle, &rect);
    const UINT kind = anchor->anchor_id;
    const BOOL vertical = kind == anchor_cursor_both || kind == anchor_cursor_vert;
    const BOOL horizontal = kind == anchor_cursor_both || kind == anchor_cursor_horz;
    UINT pan = 0;
    if (vertical) {
        if (cursor.y < rect.top)
            pan = anchor_pan_north;
        else if (cursor.y > rect.bottom)
            pan = anchor_pan_south;
    }
    if (horizontal) {
        if (cursor.x < rect.left) {
            if (!pan)
                pan = anchor_pan_west;
            else if (kind == anchor_cursor_both)
                --pan;
        } else if (cursor.x > rect.right) {
            if (!pan)
                pan = anchor_pan_east;
            else if (kind == anchor_cursor_both)
                ++pan;
        }
    }
    if (anchor->quit) {
        KillTimer(anchor->window.handle, anchor_timer);
        ReleaseCapture();
        SetCursor(NULL);
        MfcScrollView *view = anchor_owner(anchor);
        anchor->window.vtable->destroy_window(&anchor->window);
        if (view) {
            MfcWindow *self = view->anchor_window;
            if (self)
                self->vtable->destroy(self, 1);
            view->anchor_window = NULL;
        }
        return;
    }
    if (!pan) {
        SetCursor(anchor->cursor);
        return;
    }
    const LPCWSTR resource = MAKEINTRESOURCEW(pan);
    SetCursor(LoadCursorW(AfxFindResourceHandle(resource, (LPCWSTR)RT_GROUP_CURSOR), resource));
    const int dx = cursor.x > rect.right ? cursor.x - rect.right : cursor.x < rect.left ? cursor.x - rect.left : 0;
    const int dy = cursor.y > rect.bottom ? cursor.y - rect.bottom : cursor.y < rect.top ? cursor.y - rect.top : 0;
    MfcScrollView *view = anchor_owner(anchor);
    if (!view)
        return;
    SIZE distance;
    scroll_view_methods(view)->get_wheel_scroll_distance(&view->view, &distance, (SIZE){dx, dy}, horizontal, vertical);
    MfcWindowShow(&anchor->window, SW_HIDE);
    MfcWindow *splitter = AfxDynamicDownCast(MfcClassCSplitterWnd(), MfcWindowFromHandle(GetParent(view->view.window.handle)));
    if (!splitter)
        view_methods(&view->view)->on_scroll_by(&view->view, distance, TRUE);
    else
        ((BOOL (__attribute__((thiscall)) *)(MfcWindow *, MfcView *, SIZE, BOOL))virtual_slot(
            splitter, splitter_scroll_by_slot))(splitter, &view->view, distance, TRUE);
    UpdateWindow(anchor->window.handle);
    MfcWindowSetPosition(&anchor->window, NULL, anchor->anchor.x - anchor_size / 2, anchor->anchor.y - anchor_size / 2,
                         0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void __attribute__((thiscall)) anchor_on_paint(MfcMouseAnchorWindow *anchor) {
    MfcPaintDC dc;
    MfcPaintDCConstruct(&dc, &anchor->window);
    RECT rect = {0, 0, 0, 0};
    GetClientRect(anchor->window.handle, &rect);
    InflateRect(&rect, -1, -1);
    Ellipse(dc.dc.handle, rect.left, rect.top, rect.right, rect.bottom);
    DrawIcon(dc.dc.handle, 0, 0, anchor->cursor);
    MfcPaintDCDestruct(&dc);
}

static const MfcMessageMap *__attribute__((thiscall)) anchor_message_map(const void *object) {
    (void)object;
    static const MfcMessageMapEntry entries[] = {
        {WM_PAINT, 0, 0, 0, 19, anchor_on_paint},
        {WM_TIMER, 0, 0, 0, 21, anchor_on_timer},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

// 以錨點為中心建立 32×32 圓形頂層彈出視窗，擁有者是檢視；成功後擷取滑鼠並啟動計時器。
static BOOL anchor_create(MfcMouseAnchorWindow *anchor, MfcScrollView *view) {
    MFC_ENSURE(view);
    ClientToScreen(view->view.window.handle, &anchor->anchor);
    const int cx = GetSystemMetrics(SM_CXDOUBLECLK), cy = GetSystemMetrics(SM_CYDOUBLECLK);
    anchor->drag = (RECT){anchor->anchor.x - cx, anchor->anchor.y - cy, anchor->anchor.x + cx, anchor->anchor.y + cy};
    const LPCWSTR cls = AfxRegisterWndClass(CS_SAVEBITS, NULL, NULL, NULL);
    const BOOL created = anchor->window.vtable->create_ex(
        &anchor->window, WS_EX_TOOLWINDOW | WS_EX_TOPMOST, cls, NULL, WS_POPUP, anchor->anchor.x - anchor_size / 2,
        anchor->anchor.y - anchor_size / 2, anchor_size, anchor_size, NULL, NULL, NULL);
    anchor->window.owner = view->view.window.handle;
    if (created) {
        // SetWindowRgn 成功後區域歸系統所有，只有失敗時才由這裡刪除。
        const HRGN region = CreateEllipticRgn(0, 0, anchor_size, anchor_size);
        if (region && !SetWindowRgn(anchor->window.handle, region, TRUE))
            DeleteObject(region);
        SetCapture(anchor->window.handle);
        SetTimer(anchor->window.handle, anchor_timer, anchor_timer_interval, NULL);
    }
    return created;
}

// 中鍵：已有錨點就結束平移；否則依可捲動的方向建立錨點（系統沒有滾輪滑鼠時交給預設處理）。
LRESULT __attribute__((thiscall)) MfcScrollViewHandleMButtonDown(MfcScrollView *view, WPARAM wparam, LPARAM lparam) {
    const POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
    if (wparam & (MK_SHIFT | MK_CONTROL)) {
        MfcWindowDefault(&view->view.window);
        return 0;
    }
    if (!GetSystemMetrics(SM_MOUSEWHEELPRESENT)) {
        MfcWindowDefault(&view->view.window);
        return 1;
    }
    if (view->anchor_window) {
        scroll_view_delete_anchor(view);
        return 1;
    }
    BOOL horizontal = FALSE, vertical = FALSE;
    MfcScrollViewCheckScrollBars(view, &horizontal, &vertical);
    UINT id;
    if (vertical)
        id = horizontal ? anchor_cursor_both : anchor_cursor_vert;
    else if (horizontal)
        id = anchor_cursor_horz;
    else {
        MfcWindowDefault(&view->view.window);
        return 0;
    }
    MfcMouseAnchorWindow *anchor = anchor_construct(mfc_allocate(sizeof(MfcMouseAnchorWindow)), &point);
    view->anchor_window = anchor;
    const LPCWSTR resource = MAKEINTRESOURCEW(id);
    anchor->cursor = LoadCursorW(AfxFindResourceHandle(resource, (LPCWSTR)RT_GROUP_CURSOR), resource);
    anchor->anchor_id = id;
    anchor_create(anchor, view);
    MfcWindowShow(&anchor->window, SW_SHOWNA);
    return 1;
}

const MfcMessageMap *WINAPI MfcScrollViewThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_SIZE, 0, 0, 0, 26, MfcScrollViewOnSize},
        {WM_HSCROLL, 0, 0, 0, 43, MfcScrollViewOnHScroll},
        {WM_VSCROLL, 0, 0, 0, 43, MfcScrollViewOnVScroll},
        {WM_MOUSEWHEEL, 0, 0, 0, 56, MfcScrollViewOnMouseWheel},
        {WM_MBUTTONDOWN, 0, 0, 0, 14, MfcScrollViewHandleMButtonDown},
        {WM_PRINTCLIENT, 0, 0, 0, 86, MfcScrollViewOnPrintClient},
        {0},
    };
    static const MfcMessageMap map = {MfcViewThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *__attribute__((thiscall)) scroll_view_message_map(const void *object) {
    (void)object;
    return MfcScrollViewThisMessageMap();
}

// ---- CFormView ----

MfcFormView *__attribute__((thiscall)) MfcFormViewConstructName(MfcFormView *form, LPCWSTR name) {
    MfcScrollViewConstruct(&form->scroll);
    form->template_name = name;
    form->create_context = NULL;
    form->focus = NULL;
    form->occ_info = form->created_occ_info = NULL;
    form->init_dialog_completed = FALSE;
    form->scroll.view.window.vtable = &form_view_vtable.view.window;
    form->scroll.view.window.accessibility_enabled = 1;
    return form;
}

MfcFormView *__attribute__((thiscall)) MfcFormViewConstructId(MfcFormView *form, UINT id) {
    return MfcFormViewConstructName(form, MAKEINTRESOURCEW(id));
}

static void form_release_occ_info(void *context) {
    MfcFormView *form = context;
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    if (occ)
        occ->vtable->post_create_dialog(occ, form->created_occ_info);
    MfcOperatorDelete(form->created_occ_info);
    form->created_occ_info = NULL;
    form->occ_info = NULL;
}

void __attribute__((thiscall)) MfcFormViewDestruct(MfcFormView *form) {
    form->scroll.view.window.vtable = &form_view_vtable.view.window;
    if (form->created_occ_info)
        view_guard_destructor(form_release_occ_info, form);
    MfcScrollViewDestruct(&form->scroll);
}

static MfcWindow *__attribute__((thiscall)) delete_form_view(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcFormViewDestruct, sizeof(MfcFormView));
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcFormViewGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CFormView;
}

// 以對話方塊範本建立無模式子對話方塊作為檢視，之後套用 PreCreateWindow 決定的框線、ID 與位置。
BOOL __attribute__((thiscall)) MfcFormViewCreate(MfcWindow *window, LPCWSTR cls, LPCWSTR name, DWORD style,
                                                const RECT *rect, MfcWindow *parent, UINT id, void *context) {
    (void)cls;
    (void)name;
    MfcFormView *form = (MfcFormView *)window;
    form->create_context = context;
    AfxEndDeferRegisterClass(mfc_reg_commctls);
    AfxEndDeferRegisterClass(0xfc000);
    CREATESTRUCTW create;
    memset(&create, 0, sizeof(create));
    if (!style)
        style = WS_CHILD | WS_VISIBLE | WS_BORDER;
    create.style = (LONG)style;
    if (!window->vtable->pre_create(window, &create))
        return FALSE;
    if (!MfcWindowCreateDlg(window, form->template_name, parent))
        return FALSE;
    form->create_context = NULL;
    MfcWindowModifyStyle(window, WS_BORDER | WS_DLGFRAME, (DWORD)create.style & (WS_BORDER | WS_DLGFRAME), 0);
    MfcWindowModifyExStyle(window, WS_EX_CLIENTEDGE, create.dwExStyle & WS_EX_CLIENTEDGE, 0);
    SetWindowLongW(window->handle, GWL_ID, (LONG)id);
    RECT template_rect = {0, 0, 0, 0};
    GetWindowRect(window->handle, &template_rect);
    MfcScrollViewSetScrollSizes(&form->scroll, MM_TEXT,
                                (SIZE){template_rect.right - template_rect.left, template_rect.bottom - template_rect.top},
                                &MfcScrollViewSizeDefault, &MfcScrollViewSizeDefault);
    if (!MfcWindowExecuteDlgInit(window, form->template_name))
        return FALSE;
    MfcWindowSetPosition(window, NULL, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
    if (style & WS_VISIBLE)
        MfcWindowShow(window, SW_SHOWNORMAL);
    return TRUE;
}

// 範本含 OLE 控制項時由 COccManager 拆出新範本與項目清單；結果保留到檢視解構。
MfcOccDialogInfo *__attribute__((thiscall)) MfcFormViewGetOccDialogInfo(MfcWindow *window) {
    MfcFormView *form = (MfcFormView *)window;
    if (!form->occ_info && form->template_name) {
        const HINSTANCE instance = AfxFindResourceHandle(form->template_name, (LPCWSTR)RT_DIALOG);
        const HGLOBAL resource = LoadResource(instance, FindResourceW(instance, form->template_name, (LPCWSTR)RT_DIALOG));
        const DLGTEMPLATE *dialog = resource ? LockResource(resource) : NULL;
        MfcOccManager *occ = dialog ? AfxGetModuleState()->occ_manager : NULL;
        if (occ) {
            MfcOccDialogInfo *info = mfc_allocate(sizeof(MfcOccDialogInfo));
            occ->vtable->pre_create_dialog(occ, info, dialog);
            form->occ_info = info;
            if (form->created_occ_info) {
                occ->vtable->post_create_dialog(occ, form->created_occ_info);
                MfcOperatorDelete(form->created_occ_info);
            }
            form->created_occ_info = info;
        }
    }
    return form->occ_info;
}

BOOL __attribute__((thiscall)) MfcFormViewSetOccDialogInfo(MfcWindow *window, MfcOccDialogInfo *info) {
    ((MfcFormView *)window)->occ_info = info;
    return TRUE;
}

// 焦點在表單內的控制項時記住它，表單重新取得焦點時還原。
BOOL __attribute__((thiscall)) MfcFormViewSaveFocusControl(MfcFormView *form) {
    const HWND focus = GetFocus();
    if (focus && IsChild(form->scroll.view.window.handle, focus)) {
        form->focus = focus;
        return TRUE;
    }
    return FALSE;
}

void __attribute__((thiscall)) MfcFormViewOnActivateFrame(MfcView *view, UINT state, MfcFrameWindow *frame) {
    (void)frame;
    if (state == WA_INACTIVE)
        MfcFormViewSaveFocusControl((MfcFormView *)view);
}

void __attribute__((thiscall)) MfcFormViewOnActivateView(MfcView *view, BOOL activate, MfcView *activated,
                                                        MfcView *deactivated) {
    if (!MfcFormViewSaveFocusControl((MfcFormView *)view))
        MfcViewOnActivateView(view, activate, activated, deactivated);
}

void __attribute__((thiscall)) MfcFormViewOnInitialUpdate(MfcView *view) {
    ((MfcFormView *)view)->init_dialog_completed = TRUE;
    MfcWindowUpdateData(&view->window, FALSE);
    MfcViewOnInitialUpdate(view);
}

void __attribute__((thiscall)) MfcFormViewOnDraw(MfcView *view, void *dc) {
    MfcWindowPaintWindowlessControls(&view->window, dc);
}

// 對話方塊導覽鍵與加速鍵：先給 CWnd 與各層框架，框架在說明模式時不攔截。
BOOL __attribute__((thiscall)) MfcFormViewPreTranslateMessage(MfcWindow *window, MSG *message) {
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    MfcFrameWindow *top = MfcWindowGetTopLevelFrame(window);
    if (top && top->help_mode)
        return FALSE;
    for (MfcFrameWindow *frame = MfcWindowGetParentFrame(window); frame;
         frame = MfcWindowGetParentFrame(&frame->window)) {
        if (frame->window.vtable->pre_translate(&frame->window, message))
            return TRUE;
    }
    if (!GetWindow(window->handle, GW_CHILD))
        return FALSE;
    return MfcWindowPreTranslateInput(window, message);
}

int __attribute__((thiscall)) MfcFormViewOnCreate(MfcFormView *form, CREATESTRUCTW *create) {
    create->lpCreateParams = form->create_context;
    return MfcViewOnCreate(&form->scroll.view, create);
}

void __attribute__((thiscall)) MfcFormViewOnSetFocus(MfcFormView *form, MfcWindow *previous) {
    (void)previous;
    if (IsWindow(form->focus) && IsChild(form->scroll.view.window.handle, form->focus)) {
        SetFocus(form->focus);
        return;
    }
    form->focus = NULL;
    MfcWindowDefault(&form->scroll.view.window);
}

LRESULT __attribute__((thiscall)) MfcFormViewOnPrintClient(MfcFormView *form, MfcDC *dc, UINT flags) {
    return MfcViewOnPrintClient(&form->scroll.view, dc, flags);
}

// WM_INITDIALOG：先建立範本中的 OLE 控制項，成功後才載入動態版面配置資源。
LRESULT __attribute__((thiscall)) MfcFormViewHandleInitDialog(MfcFormView *form, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    MfcWindow *window = &form->scroll.view.window;
    MfcWindowDefault(window);
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    if (occ && form->occ_info &&
        !occ->vtable->create_dialog_controls(occ, window, form->template_name, form->occ_info))
        return 0;
    MfcWindowLoadDynamicLayoutResource(window, form->template_name);
    return 0;
}

const MfcMessageMap *WINAPI MfcFormViewThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_SETFOCUS, 0, 0, 0, 36, MfcFormViewOnSetFocus},
        {WM_CREATE, 0, 0, 0, 13, MfcFormViewOnCreate},
        {WM_PRINTCLIENT, 0, 0, 0, 86, MfcFormViewOnPrintClient},
        {WM_INITDIALOG, 0, 0, 0, 14, MfcFormViewHandleInitDialog},
        {0},
    };
    static const MfcMessageMap map = {MfcScrollViewThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *__attribute__((thiscall)) form_view_message_map(const void *object) {
    (void)object;
    return MfcFormViewThisMessageMap();
}

// ---- vtable ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

// CView 的 CWnd 槽：命令路由、PreCreateWindow、GetScrollBarCtrl、PostNcDestroy（刪除自身）與 OLE 對話方塊資訊。
#define MFC_VIEW_WINDOW_METHODS \
    .on_command_message = (MfcCommandMessage)MfcViewOnCmdMsg, \
    .pre_translate = MfcWindowPreTranslateMessage, \
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0, \
    .set_occ_dialog_info = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, MfcOccDialogInfo *))MfcDefault_zero_4, \
    .get_occ_dialog_info = (MfcOccDialogInfo *(__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_zero_0, \
    MFC_WINDOW_SHARED_METHODS, \
    .post_nc_destroy = MfcFrameWindowPostNcDestroy, .pre_create = MfcViewPreCreateWindow, \
    .get_menu = MfcWindowGetMenu, .set_menu = MfcWindowSetMenu, .on_command = MfcWindowOnCommand, \
    .is_frame = MfcWindowIsFrame, \
    .calc_window_rect = MfcViewCalcWindowRect, .get_scrollbar_control = MfcViewGetScrollBarCtrl

// CView 新增的虛擬槽（第 91～110 槽）。
#define MFC_VIEW_SLOTS \
    .is_selected = (BOOL (__attribute__((thiscall)) *)(const MfcView *, const void *))MfcDefault_zero_4, \
    .on_scroll = (BOOL (__attribute__((thiscall)) *)(MfcView *, UINT, UINT, BOOL))MfcDefault_zero_12, \
    .on_scroll_by = (BOOL (__attribute__((thiscall)) *)(MfcView *, SIZE, BOOL))MfcDefault_zero_12, \
    .on_drag_enter = (DWORD (__attribute__((thiscall)) *)(MfcView *, void *, DWORD, POINT))MfcDefault_zero_16, \
    .on_drag_over = (DWORD (__attribute__((thiscall)) *)(MfcView *, void *, DWORD, POINT))MfcDefault_zero_16, \
    .on_drag_leave = (void (__attribute__((thiscall)) *)(MfcView *))MfcDefault_ret_0, \
    .on_drop = (BOOL (__attribute__((thiscall)) *)(MfcView *, void *, DWORD, POINT))MfcDefault_zero_16, \
    .on_drop_ex = MfcViewOnDropEx, \
    .on_drag_scroll = (DWORD (__attribute__((thiscall)) *)(MfcView *, DWORD, POINT))MfcDefault_const_12_80000000, \
    .on_prepare_dc = MfcViewOnPrepareDC, .on_initial_update = MfcViewOnInitialUpdate, \
    .on_activate_view = MfcViewOnActivateView, \
    .on_activate_frame = (void (__attribute__((thiscall)) *)(MfcView *, UINT, MfcFrameWindow *))MfcDefault_ret_8, \
    .on_update = MfcViewOnUpdate, .on_draw = view_pure_draw, \
    .on_prepare_printing = (BOOL (__attribute__((thiscall)) *)(MfcView *, void *))MfcDefault_one_4, \
    .on_begin_printing = (void (__attribute__((thiscall)) *)(MfcView *, void *, void *))MfcDefault_ret_8, \
    .on_print = MfcViewOnPrint, \
    .on_end_printing = (void (__attribute__((thiscall)) *)(MfcView *, void *, void *))MfcDefault_ret_8, \
    .on_end_print_preview = MfcViewOnEndPrintPreview

static const MfcScrollViewVtable scroll_view_vtable = {
    .view = {
        .window = {
            .runtime_class = MfcScrollViewGetRuntimeClass, .destroy = delete_scroll_view,
            .message_map = scroll_view_message_map,
            MFC_VIEW_WINDOW_METHODS,
            .calc_window_rect = MfcScrollViewCalcWindowRect,
        },
        MFC_VIEW_SLOTS,
        .on_scroll = MfcScrollViewOnScroll, .on_scroll_by = MfcScrollViewOnScrollBy,
        .on_prepare_dc = MfcScrollViewOnPrepareDC,
    },
    .get_wheel_scroll_distance = MfcScrollViewGetWheelScrollDistance,
};

static const MfcScrollViewVtable form_view_vtable = {
    .view = {
        .window = {
            .runtime_class = MfcFormViewGetRuntimeClass, .destroy = delete_form_view,
            .message_map = form_view_message_map,
            MFC_VIEW_WINDOW_METHODS,
            .calc_window_rect = MfcScrollViewCalcWindowRect,
            .create = MfcFormViewCreate, .pre_translate = MfcFormViewPreTranslateMessage,
            .set_occ_dialog_info = MfcFormViewSetOccDialogInfo, .get_occ_dialog_info = MfcFormViewGetOccDialogInfo,
        },
        MFC_VIEW_SLOTS,
        .on_scroll = MfcScrollViewOnScroll, .on_scroll_by = MfcScrollViewOnScrollBy,
        .on_prepare_dc = MfcScrollViewOnPrepareDC,
        .on_initial_update = MfcFormViewOnInitialUpdate, .on_activate_view = MfcFormViewOnActivateView,
        .on_activate_frame = MfcFormViewOnActivateFrame, .on_draw = MfcFormViewOnDraw,
    },
    .get_wheel_scroll_distance = MfcScrollViewGetWheelScrollDistance,
};

static const MfcWindowVtable anchor_vtable = {
    .runtime_class = MfcWindowGetRuntimeClass, .destroy = delete_anchor,
    .on_command_message = MfcCommandTargetOnCmdMsg, .message_map = anchor_message_map,
    .pre_translate = MfcWindowPreTranslateMessage,
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0,
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo,
    MFC_WINDOW_COMMON_METHODS,
    .window_proc = anchor_window_proc,
};

#pragma GCC diagnostic pop
