// ---- CFrameWnd：框架視窗（選單列、狀態列訊息、說明模式、控制列、作用中檢視與工作列） ----

enum {
    frame_ws_add_to_title = 0x8000, frame_ws_prefix_title = 0x4000, frame_ws_snap_to_bars = 0x2000,
    frame_wf_temp_hide = 0x2, frame_wf_stay_disabled = 0x4, frame_wf_stay_active = 0x20, frame_wf_no_pop_message = 0x40,
    frame_wf_modal_disable = 0x80, frame_wf_keep_mini_active = 0x200,
    frame_wm_set_message_string = 0x362, frame_wm_exit_help_mode = 0x367, frame_wm_kick_idle = 0x36a,
    frame_wm_disable_modal = 0x36c, frame_wm_float_status = 0x36d, frame_wm_pop_message_string = 0x375,
    frame_wm_help_prompt_addr = 0x376,
    frame_fs_activate = 0x4, frame_fs_deactivate = 0x8, frame_fs_enable = 0x10, frame_fs_disable = 0x20,
    frame_fs_sync_active = 0x40,
    frame_id_pane_first = 0xe900, frame_id_pane_save = 0xea21, frame_id_status_bar = 0xe801,
    frame_id_control_bar_first = 0xe800, frame_id_dock_bar_float = 0xe81f,
    frame_ids_idle = 0xe001, frame_ids_help_mode = 0xe002, frame_ids_sc_first = 0xef00, frame_ids_mdi_child = 0xef1f,
    frame_ids_sc_close = 0xef06, frame_ids_preview_close = 0xf005, frame_idp_internal_failure = 0xf107,
    frame_idr_preview_accel = 0x7915, frame_idc_context_help = 0x7901,
    frame_id_context_help = 0xe145, frame_id_help = 0xe146, frame_id_default_help = 0xe147,
    frame_hid_command = 0x10000, frame_hid_resource = 0x20000, frame_hid_prompt = 0x30000, frame_hid_nc_areas = 0x40000,
    frame_help_inactive = 0, frame_help_active = 1, frame_help_entering = 2,
    frame_mbs_visible = 1, frame_mbs_hidden = 2, frame_mbv_keep_visible = 1, frame_mbv_on_alt = 2, frame_mbv_on_f10 = 4,
    frame_idle_menu = 1, frame_idle_title = 2, frame_idle_notify = 4, frame_idle_layout = 8,
    frame_bar_is_visible_slot = 0x198 / 4, frame_bar_is_dock_bar_slot = 0x1a0 / 4, frame_dock_bar_floating = 0xc8,
};

// CPrintPreviewState：預覽期間保存主窗格、選單、控制列可見狀態與加速鍵。
struct MfcPrintPreviewState {
    UINT main_pane;
    HMENU menu;
    DWORD control_bar_states;
    MfcView *view_active_old;
    void (CALLBACK *close_proc)(MfcFrameWindow *);
    HACCEL accelerators;
};

// CPushRoutingFrame：命令路由期間記住目前框架；框架解構時沿堆疊彈出仍指向自己的項目。
typedef struct MfcPushRoutingFrame {
    MfcWindow *old_frame;
    struct MfcPushRoutingFrame *old_push;
    MfcThreadState *thread;
} MfcPushRoutingFrame;

_Static_assert(sizeof(MfcPrintPreviewState) == 24 && offsetof(MfcPrintPreviewState, close_proc) == 16 &&
               sizeof(MfcPushRoutingFrame) == 12, "x86 CPrintPreviewState and CPushRoutingFrame");
_Static_assert(offsetof(MfcFrameWindow, next_frame) == 0x98 && offsetof(MfcFrameWindow, border) == 0x9c &&
               offsetof(MfcFrameWindow, close_proc) == 0xe0 && offsetof(MfcFrameWindow, modal_stack) == 0xe4 &&
               offsetof(MfcFrameWindow, temp_show_menu) == 0x108 && offsetof(MfcFrameWindow, progress_min) == 0x110,
               "x86 CFrameWnd private fields");

// 控制列家族（CControlBar／CDockBar）實作的 CFrameWnd 方法。
void __attribute__((thiscall)) MfcFrameWindowShowControlBar(MfcFrameWindow *frame, MfcWindow *bar, BOOL show, BOOL delay);
BOOL __attribute__((thiscall)) MfcFrameWindowOnChevronPushed(MfcFrameWindow *frame, UINT id, NMHDR *header, LRESULT *result);

const RECT MfcFrameRectDefault = {CW_USEDEFAULT, CW_USEDEFAULT, 0, 0};

static const MfcFrameWindowVtable *frame_table(const MfcFrameWindow *frame) {
    return (const MfcFrameWindowVtable *)frame->window.vtable;
}

static const MfcViewVtable *frame_view_table(const MfcView *view) { return (const MfcViewVtable *)view->window.vtable; }

static const MfcWinAppVtable *frame_app_table(const MfcWinApp *app) {
    return (const MfcWinAppVtable *)app->thread.vtable;
}

static MfcFrameWindow *frame_top_level(const MfcFrameWindow *frame) {
    MfcFrameWindow *top = MfcWindowGetTopLevelFrame(&frame->window);
    MFC_ENSURE(top);
    return top;
}

static BOOL frame_bar_is_visible(MfcWindow *bar) {
    return ((BOOL (__attribute__((thiscall)) *)(MfcWindow *))virtual_slot(bar, frame_bar_is_visible_slot))(bar);
}

static BOOL frame_bar_is_dock_bar(MfcWindow *bar) {
    return ((BOOL (__attribute__((thiscall)) *)(MfcWindow *))virtual_slot(bar, frame_bar_is_dock_bar_slot))(bar);
}

BOOL WINAPI AfxIsDescendant(HWND parent, HWND child) {
    do {
        if (parent == child)
            return TRUE;
        child = MfcGetParentOwner(child);
    } while (child);
    return FALSE;
}

static BOOL frame_is_combo_box(HWND window, UINT style) {
    WCHAR name[10];
    return window && GetClassNameW(window, name, ARRAYSIZE(name)) && !lstrcmpiW(name, L"combobox") &&
        (GetWindowLongW(window, GWL_STYLE) & 0x0f) == style;
}

// AfxCancelModes：滑鼠點擊或選單彈出前收起焦點所在下拉式方塊的清單。
void WINAPI AfxCancelModes(HWND receiver) {
    HWND focus = GetFocus();
    if (!focus || focus == receiver)
        return;
    if (!frame_is_combo_box(focus, CBS_DROPDOWNLIST)) {
        focus = GetParent(focus);
        if (focus == receiver || !frame_is_combo_box(focus, CBS_DROPDOWN))
            return;
    }
    if (receiver && (GetWindowLongW(receiver, GWL_STYLE) & WS_CHILD) && GetParent(receiver) == focus)
        return;
    SendMessageW(focus, CB_SHOWDROPDOWN, FALSE, 0);
}

// ---- 框架清單（AFX_MODULE_THREAD_STATE::m_frameList，以 m_pNextFrameWnd 串接） ----

void __attribute__((thiscall)) MfcFrameWindowAddFrameWnd(MfcFrameWindow *frame) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    MFC_ENSURE(state);
    frame->next_frame = state->frame_list_head;
    state->frame_list_head = frame;
}

void __attribute__((thiscall)) MfcFrameWindowRemoveFrameWnd(MfcFrameWindow *frame) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    for (MfcFrameWindow **link = (MfcFrameWindow **)&state->frame_list_head; *link; link = &(*link)->next_frame) {
        if (*link == frame) {
            *link = frame->next_frame;
            frame->next_frame = NULL;
            return;
        }
    }
}

// ---- 建構與解構 ----

static const MfcFrameWindowVtable frame_vtable;

MfcFrameWindow *__attribute__((thiscall)) MfcFrameWindowConstruct(MfcFrameWindow *frame) {
    MfcWindowInit(&frame->window);
    frame->window.vtable = &frame_vtable.window;
    SetRectEmpty(&frame->border);
    MfcPtrListConstruct(&frame->control_bars, 10);
    MfcStringInit(&frame->title);
    frame->auto_menu_enable = TRUE;
    frame->window_number = -1;
    frame->default_menu = NULL;
    frame->accelerators = NULL;
    frame->prompt_context = 0;
    frame->help_mode = frame_help_inactive;
    frame->next_frame = NULL;
    frame->notify_hook = NULL;
    frame->show_delay = -1;
    frame->help_id = frame->tracking_id = frame->last_message_id = 0;
    frame->active_view = NULL;
    frame->close_proc = NULL;
    frame->modal_stack = 0;
    frame->disabled_windows = NULL;
    frame->alt_menu = NULL;
    frame->in_recalc_layout = FALSE;
    frame->floating_frame_class = NULL;
    frame->menu_bar_visibility = frame_mbv_keep_visible;
    frame->menu_bar_state = frame_mbs_visible;
    frame->menu = NULL;
    frame->temp_show_menu = frame->mouse_hit_menu = FALSE;
    frame->progress_min = 0;
    frame->progress_max = 100;
    frame->idle_flags = 0;
    MfcFrameWindowAddFrameWnd(frame);
    return frame;
}

void __attribute__((thiscall)) MfcFrameWindowDestruct(MfcFrameWindow *frame) {
    frame->window.vtable = &frame_vtable.window;
    MfcFrameWindowRemoveFrameWnd(frame);
    MfcThreadState *state = AfxGetThreadState();
    while (state->routing_frame == &frame->window) {
        MfcPushRoutingFrame *push = state->push_routing_frame;
        MFC_ENSURE(push && push->thread);
        push->thread->routing_frame = push->old_frame;
        push->thread->push_routing_frame = push->old_push;
        push->thread = NULL;
    }
    free(frame->disabled_windows);
    frame->disabled_windows = NULL;
    if (frame->notify_hook && frame->notify_hook->frame == frame)
        frame->notify_hook->frame = NULL;
    MfcStringDestroy(&frame->title);
    MfcObListDestruct(&frame->control_bars);
    MfcWindowDestroy(&frame->window);
}

static MfcWindow *__attribute__((thiscall)) delete_frame(MfcWindow *window, UINT flags) {
    MfcFrameWindowDestruct((MfcFrameWindow *)window);
    if (flags & 1)
        free(window);
    return window;
}

void *__cdecl MfcCFrameWndCreateObject(void) {
    MfcFrameWindow *frame = MfcOperatorNew(sizeof(*frame));
    return frame ? MfcFrameWindowConstruct(frame) : NULL;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcFrameWindowGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CFrameWnd;
}

// 視窗銷毀後刪除 C++ 物件（框架預設以 new 配置）。
void __attribute__((thiscall)) MfcFrameWindowPostNcDestroy(MfcWindow *window) { window->vtable->destroy(window, 1); }

static MfcFrameWindow *__attribute__((thiscall)) frame_get_active_frame(MfcFrameWindow *frame) { return frame; }
static UINT __attribute__((thiscall)) frame_get_tracking_id(MfcFrameWindow *frame) { return frame->tracking_id; }
static DWORD __attribute__((thiscall)) frame_get_menu_bar_visibility(const MfcFrameWindow *frame) {
    return frame->menu_bar_visibility;
}
static DWORD __attribute__((thiscall)) frame_get_menu_bar_state(const MfcFrameWindow *frame) {
    return frame->menu_bar_state;
}
static void __attribute__((thiscall)) frame_menu_bar_notification(MfcFrameWindow *frame) { (void)frame; }

// ---- 建立 ----

BOOL __attribute__((thiscall)) MfcFrameWindowPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    (void)window;
    if (!create->lpszClass) {
        AfxEndDeferRegisterClass(mfc_reg_frameorview);
        create->lpszClass = mfc_class_frame_or_view;
    }
    if (create->style & frame_ws_add_to_title)
        create->style |= frame_ws_prefix_title;
    create->dwExStyle |= WS_EX_CLIENTEDGE;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcFrameWindowCreate(MfcFrameWindow *frame, LPCWSTR cls, LPCWSTR name, DWORD style,
                                                   const RECT *rect, MfcWindow *parent, LPCWSTR menu_name,
                                                   DWORD ex_style, MfcCreateContext *context) {
    HMENU menu = NULL;
    if (menu_name) {
        menu = LoadMenuW(AfxFindResourceHandle(menu_name, (LPCWSTR)RT_MENU), menu_name);
        if (!menu) {
            frame->window.vtable->post_nc_destroy(&frame->window);
            return FALSE;
        }
    }
    string_assign_pointer(&frame->title, name);
    if (!frame->window.vtable->create_ex(&frame->window, ex_style, cls, name, style, rect->left, rect->top,
                                         rect_extent(rect->left, rect->right), rect_extent(rect->top, rect->bottom),
                                         parent ? parent->handle : NULL, menu, context)) {
        if (menu)
            DestroyMenu(menu);
        return FALSE;
    }
    return TRUE;
}

// 有對應圖示資源時，以框架類別的其餘屬性加上該圖示註冊相似的視窗類別。
LPCWSTR __attribute__((thiscall)) MfcFrameWindowGetIconWndClass(MfcFrameWindow *frame, DWORD style, UINT id) {
    const LPCWSTR resource = MAKEINTRESOURCEW(id);
    HICON icon = LoadIconW(AfxFindResourceHandle(resource, (LPCWSTR)RT_GROUP_ICON), resource);
    if (!icon)
        return NULL;
    CREATESTRUCTW create = {.style = (LONG)style};
    frame->window.vtable->pre_create(&frame->window, &create);
    WNDCLASSW cls;
    if (create.lpszClass && GetClassInfoW(AfxGetModuleState()->instance, create.lpszClass, &cls) && cls.hIcon != icon)
        return AfxRegisterWndClass(cls.style, cls.hCursor, cls.hbrBackground, icon);
    return NULL;
}

BOOL __attribute__((thiscall)) MfcFrameWindowLoadAccelTable(MfcFrameWindow *frame, LPCWSTR name) {
    frame->accelerators = LoadAcceleratorsW(AfxFindResourceHandle(name, (LPCWSTR)RT_ACCELERATOR), name);
    return frame->accelerators != NULL;
}

typedef struct FrameLoadCall {
    MfcFrameWindow *frame;
    UINT id;
    DWORD style;
    MfcWindow *parent;
    MfcCreateContext *context;
    MfcString full, title;
    BOOL result;
} FrameLoadCall;

static void frame_load_body(void *context) {
    FrameLoadCall *call = context;
    MfcFrameWindow *frame = call->frame;
    frame->help_id = call->id;
    if (string_load_resource(&call->full, call->id))
        AfxExtractSubString(&frame->title, call->full.characters, 0, L'\n');
    AfxEndDeferRegisterClass(mfc_reg_frameorview);
    LPCWSTR cls = MfcFrameWindowGetIconWndClass(frame, call->style, call->id);
    string_set(&call->title, frame->title.characters, string_data(&frame->title)->length, string_wide);
    if (!frame_table(frame)->create_frame(frame, cls, call->title.characters, call->style, &MfcFrameRectDefault,
                                          call->parent, MAKEINTRESOURCEW(call->id), 0, call->context))
        return;
    frame->default_menu = frame->menu_bar_state == frame_mbs_visible ? GetMenu(frame->window.handle) : frame->menu;
    MfcFrameWindowLoadAccelTable(frame, MAKEINTRESOURCEW(call->id));
    if (!call->context)
        MfcWindowSendMessageToDescendants(frame->window.handle, mfc_wm_initialupdate, 0, 0, TRUE, TRUE);
    call->result = TRUE;
}

BOOL __attribute__((thiscall)) MfcFrameWindowLoadFrame(MfcFrameWindow *frame, UINT id, DWORD style, MfcWindow *parent,
                                                      MfcCreateContext *context) {
    FrameLoadCall call = {.frame = frame, .id = id, .style = style, .parent = parent, .context = context};
    MfcStringInit(&call.full);
    MfcStringInit(&call.title);
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(frame_load_body, &call, &throw_info);
    MfcStringDestroy(&call.title);
    MfcStringDestroy(&call.full);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnCreateClient(MfcFrameWindow *frame, CREATESTRUCTW *create,
                                                           MfcCreateContext *context);
MfcWindow *__attribute__((thiscall)) MfcFrameWindowCreateView(MfcFrameWindow *frame, MfcCreateContext *context, UINT id) {
    MFC_ENSURE(context && context->new_view_class);
    MfcWindow *view = MfcRuntimeClassCreateObject(context->new_view_class);
    if (!view)
        return NULL;
    static const RECT empty;
    if (!view->vtable->create(view, NULL, NULL, WS_CHILD | WS_VISIBLE | WS_BORDER, &empty, &frame->window, id, context))
        return NULL;
    if (MfcWindowGetExStyle(view) & WS_EX_CLIENTEDGE)
        MfcWindowModifyExStyle(&frame->window, WS_EX_CLIENTEDGE, 0, SWP_FRAMECHANGED);
    return view;
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnCreateClient(MfcFrameWindow *frame, CREATESTRUCTW *create,
                                                           MfcCreateContext *context) {
    (void)create;
    if (context && context->new_view_class && !MfcFrameWindowCreateView(frame, context, frame_id_pane_first))
        return FALSE;
    return TRUE;
}

int __attribute__((thiscall)) MfcFrameWindowOnCreateHelper(MfcFrameWindow *frame, CREATESTRUCTW *create,
                                                          MfcCreateContext *context) {
    if (MfcWindowDefault(&frame->window) == -1)
        return -1;
    if (!frame_table(frame)->on_create_client(frame, create, context))
        return -1;
    PostMessageW(frame->window.handle, frame_wm_set_message_string, frame_ids_idle, 0);
    frame_table(frame)->recalc_layout(frame, TRUE);
    return 0;
}

int __attribute__((thiscall)) MfcFrameWindowOnCreate(MfcFrameWindow *frame, CREATESTRUCTW *create) {
    MFC_ENSURE(create);
    return MfcFrameWindowOnCreateHelper(frame, create, create->lpCreateParams);
}

// ---- 作用中檢視與文件 ----

void __attribute__((thiscall)) MfcFrameWindowSetActiveView(MfcFrameWindow *frame, MfcView *view, BOOL notify) {
    MfcView *old = frame->active_view;
    if (view == old)
        return;
    frame->active_view = NULL;
    if (old) {
        frame_view_table(old)->on_activate_view(old, FALSE, view, old);
        // 停用通知期間若重新指定了作用中檢視，以那次指定為準。
        if (frame->active_view)
            return;
    }
    frame->active_view = view;
    if (view && notify)
        frame_view_table(view)->on_activate_view(view, TRUE, view, old);
}

void __attribute__((thiscall)) MfcFrameWindowSetActivePreviewView(MfcFrameWindow *frame, MfcView *view) {
    frame->active_view = view;
}

MfcDocument *__attribute__((thiscall)) MfcFrameWindowGetActiveDocument(MfcFrameWindow *frame) {
    return frame->active_view ? frame->active_view->document : NULL;
}

void __attribute__((thiscall)) MfcFrameWindowBringToTop(MfcFrameWindow *frame, int command) {
    if (command != SW_HIDE && command != SW_MINIMIZE && command != SW_SHOWMINNOACTIVE && command != SW_SHOWNA &&
        command != SW_SHOWNOACTIVATE)
        BringWindowToTop(GetLastActivePopup(frame->window.handle));
}

void __attribute__((thiscall)) MfcFrameWindowActivateFrame(MfcFrameWindow *frame, int command) {
    if (command == -1) {
        if (!IsWindowVisible(frame->window.handle))
            command = SW_SHOWNORMAL;
        else if (IsIconic(frame->window.handle))
            command = SW_RESTORE;
    }
    MfcFrameWindowBringToTop(frame, command);
    if (command != -1) {
        MfcWindowShow(&frame->window, command);
        MfcFrameWindowBringToTop(frame, command);
    }
}

void __attribute__((thiscall)) MfcFrameWindowInitialUpdateFrame(MfcFrameWindow *frame, MfcDocument *document,
                                                               BOOL visible) {
    MfcView *view = NULL;
    if (!frame->active_view) {
        MfcWindow *pane = MfcWindowGetDescendant(frame->window.handle, frame_id_pane_first, TRUE);
        if (pane && MfcObjectIsKindOf(pane, &mfc_class_CView)) {
            view = (MfcView *)pane;
            MfcFrameWindowSetActiveView(frame, view, FALSE);
        }
    }
    if (visible) {
        MfcWindowSendMessageToDescendants(frame->window.handle, mfc_wm_initialupdate, 0, 0, TRUE, TRUE);
        if (view)
            frame_view_table(view)->on_activate_frame(view, WA_INACTIVE, frame);
        int command = -1;
        MfcWinApp *app = current_app();
        if (app && app->thread.main_window == &frame->window) {
            command = app->show_command;
            app->show_command = -1;
        }
        frame_table(frame)->activate_frame(frame, command);
        if (view)
            frame_view_table(view)->on_activate_view(view, TRUE, view, view);
    }
    if (document)
        document->vtable->update_frame_counts(document);
    frame_table(frame)->on_update_frame_title(frame, TRUE);
}

// ---- 版面配置與控制列 ----

void __attribute__((thiscall)) MfcFrameWindowRecalcLayout(MfcFrameWindow *frame, BOOL notify) {
    if (frame->in_recalc_layout)
        return;
    frame->in_recalc_layout = TRUE;
    if (frame->idle_flags & frame_idle_notify)
        notify = TRUE;
    frame->idle_flags &= ~(frame_idle_layout | frame_idle_notify);
    if (notify && frame->notify_hook)
        frame->notify_hook->vtable->on_recalc_layout(frame->notify_hook);
    if (MfcWindowGetStyle(&frame->window) & frame_ws_snap_to_bars) {
        RECT rect = {0, 0, 32767, 32767};
        MfcWindowRepositionBars(&frame->window, 0, 0xffff, frame_id_pane_first, 1, &rect, &rect, FALSE);
        MfcWindowRepositionBars(&frame->window, 0, 0xffff, frame_id_pane_first, 2, &frame->border, &rect, TRUE);
        frame->window.vtable->calc_window_rect(&frame->window, &rect, 0);
        MfcWindowSetPosition(&frame->window, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                             SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER);
    } else {
        MfcWindowRepositionBars(&frame->window, 0, 0xffff, frame_id_pane_first, 2, &frame->border, NULL, TRUE);
    }
    frame->in_recalc_layout = FALSE;
}

void __attribute__((thiscall)) MfcFrameWindowOnSize(MfcFrameWindow *frame, UINT type, int cx, int cy) {
    (void)cx;
    (void)cy;
    MfcWindowDefault(&frame->window);
    if (type != SIZE_MINIMIZED)
        frame_table(frame)->recalc_layout(frame, TRUE);
}

// borderGet 查詢控制列之外的空間，borderSet 記錄 OLE 就地編輯工具列要求的邊框。
BOOL __attribute__((thiscall)) MfcFrameWindowNegotiateBorderSpace(MfcFrameWindow *frame, UINT command, RECT *border) {
    switch (command) {
    case 1:
        MfcWindowRepositionBars(&frame->window, 0, 0xffff, frame_id_pane_first, 1, border, NULL, TRUE);
        break;
    case 3:
        if (!border) {
            const RECT *current = &frame->border;
            if (!current->left && !current->top && !current->right && !current->bottom)
                return FALSE;
            SetRectEmpty(&frame->border);
        } else {
            if (EqualRect(&frame->border, border))
                return FALSE;
            CopyRect(&frame->border, border);
        }
        break;
    default:
        break;
    }
    return TRUE;
}

MfcWindow *__attribute__((thiscall)) MfcFrameWindowGetControlBar(MfcFrameWindow *frame, UINT id) {
    if (!id)
        return NULL;
    for (MfcListNode *node = frame->control_bars.head; node; node = node->next) {
        MfcWindow *bar = node->data;
        if ((UINT)GetDlgCtrlID(bar->handle) == id)
            return bar;
    }
    return NULL;
}

// 先銷毀停駐列（浮動者連同其迷你框架），再銷毀其餘控制列；以視窗代碼記錄，避免銷毀期間清單變動。
void __attribute__((thiscall)) MfcFrameWindowDestroyDockBars(MfcFrameWindow *frame) {
    const INT_PTR count = frame->control_bars.count;
    if (count <= 0)
        return;
    HWND *handles = mfc_allocate(sizeof(HWND) * (size_t)count);
    BOOL *docks = mfc_allocate(sizeof(BOOL) * (size_t)count);
    INT_PTR used = 0;
    for (MfcListNode *node = frame->control_bars.head; node && used < count; node = node->next, ++used) {
        MfcWindow *bar = node->data;
        handles[used] = bar->handle;
        docks[used] = frame_bar_is_dock_bar(bar);
    }
    for (int pass = 1; pass >= 0; --pass) {
        for (INT_PTR i = 0; i < used; ++i) {
            if (docks[i] != pass)
                continue;
            MfcWindow *bar = AfxDynamicDownCast(pass ? &mfc_class_CDockBar : &mfc_class_CControlBar,
                                                MfcWindowFromHandlePermanent(handles[i]));
            if (!bar)
                continue;
            if (pass && *(BOOL *)((uint8_t *)bar + frame_dock_bar_floating)) {
                MfcFrameWindow *mini = MfcWindowGetParentFrame(bar);
                MFC_ENSURE(mini);
                mini->window.vtable->destroy_window(&mini->window);
            } else {
                bar->vtable->destroy_window(bar);
            }
        }
    }
    free(docks);
    free(handles);
}

// ---- 標題 ----

void __attribute__((thiscall)) MfcFrameWindowUpdateFrameTitleForDocument(MfcFrameWindow *frame, LPCWSTR name) {
    MfcString text;
    MfcStringInit(&text);
    WCHAR number[32];
    int number_length = 0;
    if (name && frame->window_number > 0)
        number_length = swprintf_s(number, ARRAYSIZE(number), L":%d", frame->window_number);
    if (number_length < 0)
        number_length = 0;
    const MfcString *title = &frame->title;
    if (MfcWindowGetStyle(&frame->window) & frame_ws_prefix_title) {
        if (name) {
            string_append_text(&text, name, string_length(name, string_wide), string_wide);
            string_append_text(&text, number, number_length, string_wide);
            string_append_text(&text, L" - ", 3, string_wide);
        }
        string_append_text(&text, title->characters, string_data(title)->length, string_wide);
    } else {
        string_append_text(&text, title->characters, string_data(title)->length, string_wide);
        if (name) {
            string_append_text(&text, L" - ", 3, string_wide);
            string_append_text(&text, name, string_length(name, string_wide), string_wide);
            string_append_text(&text, number, number_length, string_wide);
        }
    }
    AfxSetWindowText(frame->window.handle, text.characters);
    MfcStringDestroy(&text);
}

void __attribute__((thiscall)) MfcFrameWindowOnUpdateFrameTitle(MfcFrameWindow *frame, BOOL add_to_title) {
    if (!(MfcWindowGetStyle(&frame->window) & frame_ws_add_to_title))
        return;
    if (frame->notify_hook && frame->notify_hook->vtable->on_update_frame_title(frame->notify_hook))
        return;
    MfcDocument *document = frame_table(frame)->get_active_document(frame);
    MfcFrameWindowUpdateFrameTitleForDocument(frame, add_to_title && document ? document->title.characters : NULL);
}

// ---- 選單與選單列 ----

MfcMenu *__attribute__((thiscall)) MfcFrameWindowGetMenu(const MfcWindow *window) {
    const MfcFrameWindow *frame = (const MfcFrameWindow *)window;
    if (frame->menu_bar_state == frame_mbs_visible)
        return MfcMenuFromHandle(GetMenu(window->handle));
    if (frame->menu_bar_state == frame_mbs_hidden)
        return MfcMenuFromHandle(frame->menu);
    AfxThrowInvalidArgException();
}

BOOL __attribute__((thiscall)) MfcFrameWindowSetMenu(MfcWindow *window, const MfcMenu *menu) {
    MfcFrameWindow *frame = (MfcFrameWindow *)window;
    const HMENU handle = menu ? menu->handle : NULL;
    if (frame->menu_bar_state == frame_mbs_visible)
        return SetMenu(window->handle, handle);
    if (frame->menu_bar_state == frame_mbs_hidden) {
        frame->menu = handle;
        return TRUE;
    }
    AfxThrowInvalidArgException();
}

BOOL __attribute__((thiscall)) MfcFrameWindowSetMenuBarState(MfcFrameWindow *frame, DWORD state) {
    if (state != frame_mbs_visible && state != frame_mbs_hidden)
        AfxThrowInvalidArgException();
    if (frame->menu_bar_state == state)
        return FALSE;
    if (state == frame_mbs_visible) {
        frame_table(frame)->on_show_menu_bar(frame);
        SetMenu(frame->window.handle, frame->menu);
    } else {
        frame->menu = GetMenu(frame->window.handle);
        frame_table(frame)->on_hide_menu_bar(frame);
        SetMenu(frame->window.handle, NULL);
    }
    frame->menu_bar_state = state;
    return TRUE;
}

void __attribute__((thiscall)) MfcFrameWindowSetMenuBarVisibility(MfcFrameWindow *frame, DWORD visibility) {
    if (visibility != frame_mbv_keep_visible && visibility != frame_mbv_on_alt &&
        visibility != (frame_mbv_on_alt | frame_mbv_on_f10))
        AfxThrowInvalidArgException();
    if (frame->menu_bar_visibility == visibility)
        return;
    frame->menu_bar_visibility = visibility;
    frame_table(frame)->set_menu_bar_state(frame, visibility == frame_mbv_keep_visible ? frame_mbs_visible
                                                                                      : frame_mbs_hidden);
}

void __attribute__((thiscall)) MfcFrameWindowOnUpdateFrameMenu(MfcFrameWindow *frame, HMENU menu) {
    if (!menu) {
        MfcDocument *document = frame_table(frame)->get_active_document(frame);
        if (document)
            menu = document->vtable->get_default_menu(document);
        if (!menu)
            menu = frame->default_menu;
    }
    if (frame->menu_bar_state == frame_mbs_visible)
        SetMenu(frame->window.handle, menu);
    else if (frame->menu_bar_state == frame_mbs_hidden)
        frame->menu = menu;
}

void __attribute__((thiscall)) MfcFrameWindowDelayUpdateFrameMenu(MfcFrameWindow *frame, HMENU menu) {
    frame->alt_menu = menu;
    frame->idle_flags |= frame_idle_menu;
}

HACCEL __attribute__((thiscall)) MfcFrameWindowGetDefaultAccelerator(MfcFrameWindow *frame) {
    HACCEL table = frame->accelerators;
    MfcDocument *document = frame_table(frame)->get_active_document(frame);
    if (document) {
        HACCEL document_table = document->vtable->get_default_accelerator(document);
        if (document_table)
            table = document_table;
    }
    return table;
}

// 選單列隱藏時，借暫時的隱形框架掛上同一份選單查詢其版面資訊。
BOOL __attribute__((thiscall)) MfcFrameWindowGetMenuBarInfo(const MfcFrameWindow *frame, LONG object, LONG item,
                                                           MENUBARINFO *info) {
    if (frame->menu_bar_state != frame_mbs_hidden || object != OBJID_MENU)
        return GetMenuBarInfo(frame->window.handle, object, item, info);
    MfcFrameWindow *temporary = MfcFrameWindowConstruct(mfc_allocate(sizeof(MfcFrameWindow)));
    if (!frame_table(temporary)->create_frame(temporary, NULL, NULL, WS_OVERLAPPEDWINDOW, &MfcFrameRectDefault, NULL,
                                              NULL, 0, NULL))
        AfxThrowInvalidArgException();
    if (!SetMenu(temporary->window.handle, frame->menu))
        AfxThrowInvalidArgException();
    const BOOL result = GetMenuBarInfo(temporary->window.handle, OBJID_MENU, item, info);
    if (!SetMenu(temporary->window.handle, NULL) || !temporary->window.vtable->destroy_window(&temporary->window))
        AfxThrowInvalidArgException();
    return result;
}

void __attribute__((thiscall)) MfcFrameWindowOnInitMenu(MfcFrameWindow *frame, MfcMenu *menu) {
    if (frame->notify_hook)
        frame->notify_hook->vtable->on_init_menu(frame->notify_hook, menu);
    MfcWindowDefault(&frame->window);
}

// 依 ON_UPDATE_COMMAND_UI 更新彈出選單；處理常式增刪項目時以項目數差修正目前索引。
void __attribute__((thiscall)) MfcFrameWindowOnInitMenuPopup(MfcFrameWindow *frame, MfcMenu *menu, UINT index,
                                                            BOOL system_menu) {
    AfxCancelModes(frame->window.handle);
    if (system_menu)
        return;
    if (frame->notify_hook && frame->notify_hook->vtable->on_init_menu_popup(frame->notify_hook, menu, (int)index, FALSE))
        return;
    MFC_ENSURE(menu);
    MfcCommandUi ui;
    MfcCommandUiConstruct(&ui);
    ui.menu = menu;
    if (AfxGetThreadState()->tracking_menu == menu->handle) {
        ui.parent_menu = menu;
    } else {
        const HMENU bar = frame->menu_bar_state == frame_mbs_visible ? GetMenu(frame->window.handle) : frame->menu;
        MfcWindow *top = bar ? MfcWindowGetTopLevelParent(&frame->window) : NULL;
        MfcMenu *top_menu = top ? top->vtable->get_menu(top) : NULL;
        if (top_menu && top_menu->handle) {
            const int items = GetMenuItemCount(top_menu->handle);
            for (int i = 0; i < items; ++i) {
                if (GetSubMenu(top_menu->handle, i) == menu->handle) {
                    ui.parent_menu = MfcMenuFromHandle(top_menu->handle);
                    break;
                }
            }
        }
    }
    ui.index_max = (UINT)GetMenuItemCount(menu->handle);
    for (ui.index = 0; ui.index < ui.index_max; ++ui.index) {
        ui.id = GetMenuItemID(menu->handle, (int)ui.index);
        if (!ui.id)
            continue;
        BOOL disable;
        if (ui.id == (UINT)-1) {
            ui.sub_menu = MfcMenuFromHandle(GetSubMenu(menu->handle, (int)ui.index));
            if (!ui.sub_menu)
                continue;
            ui.id = GetMenuItemID(ui.sub_menu->handle, 0);
            if (!ui.id || ui.id == (UINT)-1)
                continue;
            disable = FALSE;
        } else {
            ui.sub_menu = NULL;
            disable = frame->auto_menu_enable && ui.id < 0xf000;
        }
        MfcCommandUiDoUpdate(&ui, frame, disable);
        const UINT count = (UINT)GetMenuItemCount(menu->handle);
        if (count < ui.index_max) {
            ui.index -= ui.index_max - count;
            while (ui.index < count && GetMenuItemID(menu->handle, (int)ui.index) == ui.id)
                ++ui.index;
        }
        ui.index_max = count;
    }
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnMenuChar(MfcFrameWindow *frame, UINT character, UINT flags, MfcMenu *menu) {
    (void)character;
    (void)flags;
    (void)menu;
    if (frame->temp_show_menu) {
        frame->temp_show_menu = FALSE;
        if (!(frame->menu_bar_visibility & frame_mbv_keep_visible))
            frame_table(frame)->set_menu_bar_state(frame, frame_mbs_hidden);
    }
    return MfcWindowDefault(&frame->window);
}

// ---- 狀態列訊息 ----

void __attribute__((thiscall)) MfcFrameWindowGetMessageString(const MfcFrameWindow *frame, UINT id, MfcString *text) {
    (void)frame;
    WCHAR *buffer = string_prepare(text, 255, string_wide);
    buffer[0] = 0;
    if (AfxLoadStringW(id, buffer, 256)) {
        WCHAR *newline = wcschr(buffer, L'\n');
        if (newline)
            *newline = 0;
    }
    string_release_buffer(text, -1, string_wide);
}

MfcWindow *__attribute__((thiscall)) MfcFrameWindowGetMessageBar(MfcFrameWindow *frame) {
    return MfcWindowGetDescendant(frame->window.handle, frame_id_status_bar, TRUE);
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnSetMessageString(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    const UINT last = frame->last_message_id;
    UINT id = (UINT)wparam;
    frame->window.flags &= ~frame_wf_no_pop_message;
    MfcWindow *bar = frame_table(frame)->get_message_bar(frame);
    if (bar) {
        MfcString text;
        MfcStringInit(&text);
        LPCWSTR message = (LPCWSTR)lparam;
        if (!message && id) {
            if (id == frame_ids_sc_close && frame->close_proc)
                id = frame_ids_preview_close;
            frame_table(frame)->get_message_string(frame, id, &text);
            message = text.characters;
        }
        MfcWindowSetWindowText(bar, message);
        MfcFrameWindow *parent = MfcWindowGetParentFrame(bar);
        if (parent)
            parent->last_message_id = parent->tracking_id = id;
        MfcStringDestroy(&text);
    }
    frame->last_message_id = frame->tracking_id = id;
    return last;
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnPopMessageString(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    if (frame->window.flags & frame_wf_no_pop_message)
        return 0;
    return SendMessageW(frame->window.handle, frame_wm_set_message_string, wparam, lparam);
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnHelpPromptAddr(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    return (LRESULT)&frame->prompt_context;
}

void __attribute__((thiscall)) MfcFrameWindowSetMessageTextId(MfcFrameWindow *frame, UINT id) {
    SendMessageW(frame->window.handle, frame_wm_set_message_string, id, 0);
}

void __attribute__((thiscall)) MfcFrameWindowSetMessageText(MfcFrameWindow *frame, LPCWSTR text) {
    SendMessageW(frame->window.handle, frame_wm_set_message_string, 0, (LPARAM)text);
}

void __attribute__((thiscall)) MfcFrameWindowOnMenuSelect(MfcFrameWindow *frame, UINT item, UINT flags, HMENU menu) {
    MfcFrameWindow *top = frame_top_level(frame);
    if (frame->notify_hook && frame->notify_hook->vtable->on_menu_select(frame->notify_hook, item, flags, menu))
        return;
    if (flags == 0xffff) {
        // 選單關閉：回到閒置或說明模式提示，必要時重新隱藏只在 Alt／F10 顯示的選單列。
        frame->window.flags &= ~frame_wf_no_pop_message;
        frame->tracking_id = top->help_mode ? frame_ids_help_mode : frame_ids_idle;
        SendMessageW(frame->window.handle, frame_wm_set_message_string, frame->tracking_id, 0);
        MfcWindow *bar = frame_table(frame)->get_message_bar(frame);
        if (bar)
            UpdateWindow(bar->handle);
        if (!menu && !(frame->menu_bar_visibility & frame_mbv_keep_visible) && GetKeyState(VK_F10) >= 0 &&
            GetKeyState(VK_MENU) >= 0 && !frame->mouse_hit_menu)
            frame_table(frame)->set_menu_bar_state(frame, frame_mbs_hidden);
    } else {
        if (frame->temp_show_menu) {
            frame->temp_show_menu = FALSE;
            if ((flags & MF_POPUP) && !(frame->menu_bar_visibility & frame_mbv_keep_visible))
                frame_table(frame)->set_menu_bar_state(frame, frame_mbs_hidden);
        }
        UINT tracking = 0;
        if (item && !(flags & (MF_SEPARATOR | MF_POPUP))) {
            if (item - 0xf000 <= 0x1ef)
                tracking = frame_ids_sc_first + ((item - 0xf000) >> 4);
            else if (item >= 0xff00)
                tracking = frame_ids_mdi_child;
            else
                tracking = item;
        }
        frame->tracking_id = tracking;
        top->window.flags |= frame_wf_no_pop_message;
    }
    if (frame->tracking_id != frame->last_message_id && GetParent(frame->window.handle))
        PostMessageW(frame->window.handle, frame_wm_kick_idle, 0, 0);
}

void __attribute__((thiscall)) MfcFrameWindowOnEnterIdle(MfcFrameWindow *frame, UINT reason, MfcWindow *who) {
    MfcWindowOnEnterIdle(&frame->window, reason, who);
    if (reason == MSGF_MENU && frame->tracking_id != frame->last_message_id)
        MfcFrameWindowSetMessageTextId(frame, frame->tracking_id);
}

void __attribute__((thiscall)) MfcFrameWindowOnIdleUpdateCmdUI(MfcFrameWindow *frame) {
    const MfcFrameWindowVtable *table = frame_table(frame);
    if (frame->idle_flags & frame_idle_menu) {
        frame->idle_flags &= ~frame_idle_menu;
        table->on_update_frame_menu(frame, frame->alt_menu);
    }
    if (frame->idle_flags & frame_idle_title)
        table->on_update_frame_title(frame, TRUE);
    if (frame->idle_flags & frame_idle_layout) {
        table->recalc_layout(frame, frame->idle_flags & frame_idle_notify);
        UpdateWindow(frame->window.handle);
    }
    if (frame->tracking_id != frame->last_message_id)
        MfcFrameWindowSetMessageTextId(frame, frame->tracking_id);
    frame->idle_flags = 0;
}

// ---- 命令路由 ----

typedef struct FrameCommandCall {
    MfcFrameWindow *frame;
    UINT id;
    int code;
    void *extra;
    MfcCommandHandlerInfo *info;
    BOOL result;
} FrameCommandCall;

static void frame_route_command(void *context) {
    FrameCommandCall *call = context;
    MfcView *view = call->frame->active_view;
    if (view && view->window.vtable->on_command_message(view, call->id, call->code, call->extra, call->info)) {
        call->result = TRUE;
        return;
    }
    if (MfcCommandTargetOnCmdMsg(call->frame, call->id, call->code, call->extra, call->info)) {
        call->result = TRUE;
        return;
    }
    MfcWinApp *app = current_app();
    call->result = app && app->thread.vtable->on_command_message(app, call->id, call->code, call->extra, call->info);
}

// CPushRoutingFrame 的進出：路由期間 AfxGetThreadState()->m_pRoutingFrame 指向指定框架；框架中途解構時
// MfcFrameWindowDestruct 已代為彈出（thread 清為 NULL），離開時不再還原。
static void frame_push_routing(MfcPushRoutingFrame *push, MfcWindow *frame) {
    MfcThreadState *state = AfxGetThreadState();
    push->old_frame = state->routing_frame;
    push->old_push = state->push_routing_frame;
    push->thread = state;
    state->routing_frame = frame;
    state->push_routing_frame = push;
}

static void frame_pop_routing(MfcPushRoutingFrame *push) {
    if (!push->thread)
        return;
    push->thread->routing_frame = push->old_frame;
    push->thread->push_routing_frame = push->old_push;
}

// 依序交給作用中檢視、框架本身與應用程式；路由期間 AfxGetThreadState()->m_pRoutingFrame 指向此框架。
BOOL __attribute__((thiscall)) MfcFrameWindowOnCmdMsg(MfcFrameWindow *frame, UINT id, int code, void *extra,
                                                     MfcCommandHandlerInfo *info) {
    MfcPushRoutingFrame push;
    frame_push_routing(&push, &frame->window);
    FrameCommandCall call = {frame, id, code, extra, info, FALSE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(frame_route_command, &call, &throw_info);
    frame_pop_routing(&push);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnCommand(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    MfcFrameWindow *frame = (MfcFrameWindow *)window;
    const UINT id = LOWORD(wparam);
    MfcFrameWindow *top = frame_top_level(frame);
    if (top->help_mode && !lparam && id != frame_id_help && id != frame_id_default_help && id != frame_id_context_help) {
        if (!SendMessageW(window->handle, mfc_wm_commandhelp, 0, frame_hid_command + id))
            SendMessageW(window->handle, WM_COMMAND, frame_id_default_help, 0);
        return TRUE;
    }
    return MfcWindowOnCommand(window, wparam, lparam);
}

// Alt／F10 依選單列可見度暫時顯示或隱藏選單列，再走一般前置轉譯與框架加速鍵。
BOOL __attribute__((thiscall)) MfcFrameWindowPreTranslateMessage(MfcWindow *window, MSG *message) {
    MfcFrameWindow *frame = (MfcFrameWindow *)window;
    MFC_ENSURE(message);
    const MfcFrameWindowVtable *table = frame_table(frame);
    if (message->message == WM_LBUTTONDOWN || message->message == WM_NCLBUTTONDOWN)
        AfxCancelModes(message->hwnd);
    DWORD visibility = frame->menu_bar_visibility;
    if ((visibility & frame_mbv_on_f10) && message->message == WM_SYSKEYDOWN && message->wParam == VK_F10) {
        table->set_menu_bar_state(frame, frame_mbs_visible);
        visibility = frame->menu_bar_visibility;
    }
    if (visibility & frame_mbv_on_alt) {
        if (message->message == WM_SYSKEYDOWN) {
            if (message->wParam == VK_MENU)
                table->set_menu_bar_state(frame, frame->menu_bar_state == frame_mbs_visible ? frame_mbs_hidden
                                                                                           : frame_mbs_visible);
        } else if (message->message == WM_SYSCHAR && frame->menu_bar_state == frame_mbs_hidden) {
            table->set_menu_bar_state(frame, frame_mbs_visible);
            frame->temp_show_menu = TRUE;
        }
    }
    if (!(frame->menu_bar_visibility & frame_mbv_keep_visible)) {
        const UINT code = message->message;
        if ((code == WM_KEYDOWN && message->wParam == VK_ESCAPE) || code == WM_LBUTTONDOWN || code == WM_RBUTTONDOWN ||
            ((code == WM_NCLBUTTONDOWN || code == WM_NCRBUTTONDOWN) && message->wParam != HTMENU))
            table->set_menu_bar_state(frame, frame_mbs_hidden);
    }
    switch (message->message) {
    case WM_NCLBUTTONDOWN:
    case WM_NCRBUTTONDOWN:
        frame->mouse_hit_menu = message->wParam == HTMENU;
        break;
    case WM_NCLBUTTONUP:
    case WM_NCRBUTTONUP:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        frame->mouse_hit_menu = FALSE;
        break;
    default:
        break;
    }
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    if (frame->notify_hook && frame->notify_hook->vtable->on_pre_translate_message(frame->notify_hook, message))
        return TRUE;
    if (message->message >= WM_KEYFIRST && message->message <= WM_KEYLAST) {
        HACCEL accelerators = table->get_default_accelerator(frame);
        if (accelerators && TranslateAcceleratorW(window->handle, accelerators, message))
            return TRUE;
    }
    return FALSE;
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnBarCheck(MfcFrameWindow *frame, UINT id) {
    MfcWindow *bar = MfcFrameWindowGetControlBar(frame, id);
    if (!bar)
        return FALSE;
    MfcFrameWindowShowControlBar(frame, bar, !(MfcWindowGetStyle(bar) & WS_VISIBLE), FALSE);
    return TRUE;
}

void __attribute__((thiscall)) MfcFrameWindowOnUpdateControlBarMenu(MfcFrameWindow *frame, MfcCommandUi *ui) {
    MFC_ENSURE(ui);
    MfcWindow *bar = MfcFrameWindowGetControlBar(frame, ui->id);
    if (bar)
        ui->vtable->set_check(ui, (MfcWindowGetStyle(bar) & WS_VISIBLE) != 0);
    else
        ui->continue_routing = TRUE;
}

void __attribute__((thiscall)) MfcFrameWindowOnUpdateKeyIndicator(MfcFrameWindow *frame, MfcCommandUi *ui) {
    (void)frame;
    MFC_ENSURE(ui);
    int key;
    switch (ui->id) {
    case 0xe701: key = VK_CAPITAL; break;
    case 0xe702: key = VK_NUMLOCK; break;
    case 0xe703: key = VK_SCROLL; break;
    case 0xe706: key = VK_KANA; break;
    default:
        ui->continue_routing = TRUE;
        return;
    }
    ui->vtable->enable(ui, GetKeyState(key) & 1);
}

void __attribute__((thiscall)) MfcFrameWindowOnUpdateContextHelp(MfcFrameWindow *frame, MfcCommandUi *ui) {
    MFC_ENSURE(ui);
    if (doc_main_window() == &frame->window)
        ui->vtable->set_check(ui, frame->help_mode != frame_help_inactive);
    else
        ui->continue_routing = TRUE;
}

// TTN_GETDISPINFOA／W：從命令字串資源的第二段取得工具提示文字（NMTTDISPINFO：szText 在 +0x10，uFlags 在 A +0x64、W +0xb4）。
BOOL __attribute__((thiscall)) MfcFrameWindowOnToolTipText(MfcFrameWindow *frame, UINT id, NMHDR *header, LRESULT *result) {
    (void)frame;
    (void)id;
    MFC_ENSURE(header && result);
    enum { tip_ansi = 0xfffffdf8u, tip_wide = 0xfffffdeeu, tip_text = 0x10, tip_flags_ansi = 0x64, tip_flags_wide = 0xb4 };
    uint8_t *info = (uint8_t *)header;
    UINT_PTR command = header->idFrom;
    if ((header->code == tip_ansi && (*(UINT *)(info + tip_flags_ansi) & TTF_IDISHWND)) ||
        (header->code == tip_wide && (*(UINT *)(info + tip_flags_wide) & TTF_IDISHWND)))
        command = (UINT_PTR)GetDlgCtrlID((HWND)command);
    MfcString tip;
    MfcStringInit(&tip);
    if (command) {
        WCHAR full[256];
        if (!AfxLoadStringW((UINT)command, full, ARRAYSIZE(full))) {
            MfcStringDestroy(&tip);
            return FALSE;
        }
        AfxExtractSubString(&tip, full, 1, L'\n');
    }
    if (header->code == tip_ansi) {
        char *text = (char *)(info + tip_text);
        if (!WideCharToMultiByte(CP_THREAD_ACP, 0, tip.characters, -1, text, 80, NULL, NULL))
            text[79] = 0;
    } else {
        wcsncpy_s((WCHAR *)(info + tip_text), 80, tip.characters, _TRUNCATE);
    }
    *result = 0;
    SetWindowPos(header->hwndFrom, HWND_TOP, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE | SWP_NOOWNERZORDER);
    MfcStringDestroy(&tip);
    return TRUE;
}

// ---- 啟用、焦點與浮動視窗 ----

void __attribute__((thiscall)) MfcFrameWindowNotifyFloatingWindows(MfcFrameWindow *frame, DWORD flags) {
    MfcFrameWindow *parent = (MfcWindowGetStyle(&frame->window) & WS_CHILD) ? frame : MfcWindowGetTopLevelFrame(&frame->window);
    MFC_ENSURE(parent);
    if (flags & (frame_fs_deactivate | frame_fs_activate)) {
        const BOOL activate = !(flags & frame_fs_deactivate);
        if (activate && MfcWindowIsEnabled(&parent->window) && parent != frame) {
            // 避免父框架在 WM_NCACTIVATE 期間反過來啟動自己。
            frame->window.flags |= frame_wf_keep_mini_active;
            SendMessageW(parent->window.handle, WM_NCACTIVATE, TRUE, 0);
            frame->window.flags &= ~frame_wf_keep_mini_active;
        } else {
            SendMessageW(parent->window.handle, WM_NCACTIVATE, FALSE, 0);
        }
    }
    for (HWND window = GetWindow(GetDesktopWindow(), GW_CHILD); window; window = GetWindow(window, GW_HWNDNEXT))
        if (AfxIsDescendant(parent->window.handle, window))
            SendMessageW(window, frame_wm_float_status, flags, 0);
}

void __attribute__((thiscall)) MfcFrameWindowOnActivate(MfcFrameWindow *frame, UINT state, MfcWindow *other, BOOL minimized) {
    MfcWindowDefault(&frame->window);
    if (state == WA_INACTIVE && !(frame->menu_bar_visibility & frame_mbv_keep_visible))
        frame_table(frame)->set_menu_bar_state(frame, frame_mbs_hidden);
    MfcFrameWindow *top = (MfcWindowGetStyle(&frame->window) & WS_CHILD) ? frame : MfcWindowGetTopLevelFrame(&frame->window);
    MFC_ENSURE(top);
    MfcWindow *active = state == WA_INACTIVE ? other : &frame->window;
    BOOL stay_active = FALSE;
    if (active) {
        if (&top->window == active)
            stay_active = TRUE;
        else if (top == MfcWindowGetTopLevelFrame(active) &&
                 SendMessageW(active->handle, frame_wm_float_status, frame_fs_sync_active, 0))
            stay_active = TRUE;
    }
    top->window.flags &= ~frame_wf_stay_active;
    if (stay_active)
        top->window.flags |= frame_wf_stay_active;
    MfcFrameWindowNotifyFloatingWindows(frame, stay_active ? frame_fs_activate : frame_fs_deactivate);
    MfcView *view = frame->active_view;
    if (!view) {
        MfcFrameWindow *active_frame = frame_table(frame)->get_active_frame(frame);
        view = active_frame ? active_frame->active_view : NULL;
    }
    if (!view)
        return;
    if (state != WA_INACTIVE && !minimized)
        frame_view_table(view)->on_activate_view(view, TRUE, view, view);
    frame_view_table(view)->on_activate_frame(view, state, frame);
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnNcActivate(MfcFrameWindow *frame, BOOL active) {
    if (frame->window.flags & frame_wf_stay_active)
        active = TRUE;
    if (!MfcWindowIsEnabled(&frame->window))
        active = FALSE;
    const MfcDefaultWindowProc proc = frame->window.vtable->default_proc;
    return (BOOL)proc(&frame->window, WM_NCACTIVATE, active, 0);
}

void __attribute__((thiscall)) MfcFrameWindowOnSetFocus(MfcFrameWindow *frame, MfcWindow *previous) {
    if (frame->active_view)
        MfcWindowSetFocus(&frame->active_view->window);
    else
        MfcWindowOnSetFocus(&frame->window, previous);
}

void __attribute__((thiscall)) MfcFrameWindowOnEnable(MfcFrameWindow *frame, BOOL enable) {
    if (enable && (frame->window.flags & frame_wf_stay_disabled)) {
        MfcWindowEnable(&frame->window, FALSE);
        SetFocus(NULL);
        return;
    }
    // 只處理沒有同程序父視窗的頂層框架。
    const HWND parent = GetParent(frame->window.handle);
    if (parent) {
        DWORD process = 0;
        GetWindowThreadProcessId(parent, &process);
        if (process == GetCurrentProcessId())
            return;
    }
    if (!enable) {
        if (!frame->modal_stack) {
            frame->window.flags |= frame_wf_modal_disable;
            frame->window.vtable->begin_modal_state(&frame->window);
        }
    } else {
        if (frame->window.flags & frame_wf_modal_disable) {
            frame->window.flags &= ~frame_wf_modal_disable;
            frame->window.vtable->end_modal_state(&frame->window);
            if (GetActiveWindow() == frame->window.handle)
                SendMessageW(frame->window.handle, WM_ACTIVATE, WA_ACTIVE, 0);
        }
        if (frame->window.flags & frame_wf_stay_active)
            SendMessageW(frame->window.handle, WM_NCACTIVATE, TRUE, 0);
    }
    MfcFrameWindowNotifyFloatingWindows(frame, enable ? frame_fs_enable : frame_fs_disable);
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnActivateTopLevel(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    MfcWindowOnActivateTopLevel(&frame->window, wparam, lparam);
    frame_table(frame)->exit_help_mode(frame);
    if (frame->notify_hook)
        frame->notify_hook->vtable->on_activate(frame->notify_hook, LOWORD(wparam) && !HIWORD(wparam));
    MfcWinThread *thread = AfxGetModuleThreadState()->current_thread;
    if (thread && thread->main_window == &frame->window) {
        MfcView *view = frame->active_view;
        if (!view) {
            MfcFrameWindow *active_frame = frame_table(frame)->get_active_frame(frame);
            view = active_frame ? active_frame->active_view : NULL;
        }
        if (view)
            frame_view_table(view)->on_activate_view(view, FALSE, view, view);
    }
    PostMessageW(frame->window.handle, frame_wm_kick_idle, 0, 0);
    return 0;
}

void __attribute__((thiscall)) MfcFrameWindowOnSysCommand(MfcFrameWindow *frame, UINT id, LPARAM lparam) {
    (void)lparam;
    MfcFrameWindow *top = frame_top_level(frame);
    const UINT command = id & 0xfff0;
    if (top->help_mode) {
        switch (command) {
        case SC_SIZE: case SC_MOVE: case SC_MINIMIZE: case SC_MAXIMIZE: case SC_NEXTWINDOW:
        case SC_PREVWINDOW: case SC_CLOSE: case SC_RESTORE: case SC_TASKLIST:
            if (!SendMessageW(frame->window.handle, mfc_wm_commandhelp, 0,
                              frame_hid_command + frame_ids_sc_first + ((command - 0xf000) >> 4)))
                SendMessageW(frame->window.handle, WM_COMMAND, frame_id_default_help, 0);
            return;
        default:
            break;
        }
    }
    MfcWindowDefault(&frame->window);
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnSetCursor(MfcFrameWindow *frame, MfcWindow *window, UINT hit, UINT message) {
    (void)window;
    (void)hit;
    (void)message;
    MfcFrameWindow *top = frame_top_level(frame);
    if (top->help_mode) {
        SetCursor(MfcAfxData.help_cursor);
        return TRUE;
    }
    return (BOOL)MfcWindowDefault(&frame->window);
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnEraseBkgnd(MfcFrameWindow *frame, void *dc) {
    (void)dc;
    // 有作用中檢視時由檢視繪製整個用戶區，避免閃爍。
    if (frame->active_view)
        return TRUE;
    return (BOOL)MfcWindowDefault(&frame->window);
}

// ---- 關閉與結束工作階段 ----

void __attribute__((thiscall)) MfcAppHideApplication(MfcWinApp *app) {
    MfcWindow *main = app->thread.main_window;
    MfcWindowShow(main, SW_HIDE);
    ShowOwnedPopups(main->handle, FALSE);
    MfcWindowSetPosition(main, &MfcWindowBottom, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void __attribute__((thiscall)) MfcFrameWindowOnDestroy(MfcFrameWindow *frame) {
    MfcFrameWindowDestroyDockBars(frame);
    if (frame->default_menu && GetMenu(frame->window.handle) != frame->default_menu)
        SetMenu(frame->window.handle, frame->default_menu);
    MfcWinApp *app = current_app();
    if (app && app->thread.main_window == &frame->window && app->help_type == 0)
        WinHelpW(frame->window.handle, NULL, HELP_QUIT, 0);
    MfcWindowOnDestroy(&frame->window);
}

void __attribute__((thiscall)) MfcFrameWindowOnClose(MfcFrameWindow *frame) {
    if (frame->close_proc) {
        frame->close_proc(frame);
        return;
    }
    MfcDocument *document = frame_table(frame)->get_active_document(frame);
    if (document && !document->vtable->can_close_frame(document, frame))
        return;
    MfcWinApp *app = current_app();
    if (app && app->thread.main_window == &frame->window) {
        const MfcWinAppVtable *table = frame_app_table(app);
        MfcDataRecoveryHandler *handler = table->get_data_recovery_handler(app);
        if (handler && handler->vtable->get_shutdown_by_restart_manager(handler)) {
            handler->vtable->autosave_all_document_info(handler);
            handler->vtable->save_open_document_list(handler);
        }
        if (!document && !table->save_all_modified(app))
            return;
        if (handler && !handler->vtable->get_shutdown_by_restart_manager(handler))
            handler->vtable->delete_all_autosaved_files(handler);
        MfcAppHideApplication(app);
        MfcAppCloseAllDocuments(app, FALSE);
        if (!AfxOleCanExitApp()) {
            AfxGetModuleState()->user_control = FALSE;
            return;
        }
        if (!AfxGetModuleState()->dll && !app->thread.main_window) {
            AfxPostQuitMessage(0);
            return;
        }
    }
    if (document && document->auto_delete) {
        void *position = document->vtable->first_view(document);
        BOOL other_frame = FALSE;
        while (position) {
            MfcView *view = document->vtable->next_view(document, &position);
            MFC_ENSURE(view);
            if (MfcWindowGetParentFrame(&view->window) != frame) {
                other_frame = TRUE;
                break;
            }
        }
        if (!other_frame) {
            document->vtable->close(document);
            return;
        }
        document->vtable->pre_close_frame(document, frame);
    }
    frame->window.vtable->destroy_window(&frame->window);
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnQueryEndSession(MfcFrameWindow *frame) {
    MfcWinApp *app = current_app();
    if (!app || app->thread.main_window != &frame->window)
        return TRUE;
    const MfcWinAppVtable *table = frame_app_table(app);
    return (AfxGetThreadState()->last_sent_message.lParam & ENDSESSION_CLOSEAPP) ? table->supports_restart(app)
                                                                                 : table->save_all_modified(app);
}

void __attribute__((thiscall)) MfcFrameWindowOnEndSession(MfcFrameWindow *frame, BOOL ending) {
    MfcWinApp *app = current_app();
    if (!ending || !app || app->thread.main_window != &frame->window)
        return;
    const MfcWinAppVtable *table = frame_app_table(app);
    if (AfxGetThreadState()->last_sent_message.lParam & ENDSESSION_CLOSEAPP) {
        MfcDataRecoveryHandler *handler = table->get_data_recovery_handler(app);
        if (handler) {
            handler->vtable->set_shutdown_by_restart_manager(handler, TRUE);
            return;
        }
    }
    AfxGetModuleState()->user_control = TRUE;
    MfcAppCloseAllDocuments(app, TRUE);
    app->thread.vtable->exit_instance(&app->thread);
}

void __attribute__((thiscall)) MfcFrameWindowOnDropFiles(MfcFrameWindow *frame, HDROP drop) {
    typedef UINT (WINAPI *QueryFile)(HDROP, UINT, LPWSTR, UINT);
    typedef void (WINAPI *Finish)(HDROP);
    const QueryFile query = (QueryFile)(void *)registry_shell_proc("DragQueryFileW");
    const Finish finish = (Finish)(void *)registry_shell_proc("DragFinish");
    SetActiveWindow(frame->window.handle);
    MfcWinApp *app = current_app();
    const UINT count = query ? query(drop, 0xffffffff, NULL, 0) : 0;
    for (UINT i = 0; i < count && app; ++i) {
        WCHAR path[MAX_PATH];
        query(drop, i, path, MAX_PATH);
        mfc_app_open_document_wide(app, path);
    }
    if (finish)
        finish(drop);
}

static void frame_forward_scroll(MfcFrameWindow *frame, UINT message) {
    if (!frame->active_view)
        return;
    const MSG *current = MfcWindowGetCurrentMessage();
    SendMessageW(frame->active_view->window.handle, message, current->wParam, current->lParam);
}

void __attribute__((thiscall)) MfcFrameWindowOnHScroll(MfcFrameWindow *frame, UINT code, UINT position, MfcWindow *bar) {
    (void)code;
    (void)position;
    (void)bar;
    frame_forward_scroll(frame, WM_HSCROLL);
}

void __attribute__((thiscall)) MfcFrameWindowOnVScroll(MfcFrameWindow *frame, UINT code, UINT position, MfcWindow *bar) {
    (void)code;
    (void)position;
    (void)bar;
    frame_forward_scroll(frame, WM_VSCROLL);
}

void __attribute__((thiscall)) MfcFrameWindowOnPaletteChanged(MfcFrameWindow *frame, MfcWindow *focus) {
    MfcWindowDefault(&frame->window);
    if (frame->notify_hook)
        frame->notify_hook->vtable->on_palette_changed(frame->notify_hook, focus);
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnQueryNewPalette(MfcFrameWindow *frame) {
    if (frame->notify_hook && frame->notify_hook->vtable->on_query_new_palette(frame->notify_hook))
        return TRUE;
    return (BOOL)MfcWindowDefault(&frame->window);
}

// ---- 強制回應狀態 ----

// 停用同一頂層父視窗之下仍啟用的永久 MFC 視窗（拒絕 WM_DISABLEMODAL 者除外），結束時依序恢復。
void __attribute__((thiscall)) MfcFrameWindowBeginModalState(MfcWindow *window) {
    MfcFrameWindow *frame = (MfcFrameWindow *)window;
    if (++frame->modal_stack > 1)
        return;
    MfcWindow *parent = MfcWindowGetTopLevelParent(window);
    MFC_ENSURE(parent);
    HWND *list = NULL;
    size_t used = 0, capacity = 0;
    for (HWND child = GetWindow(GetDesktopWindow(), GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!IsWindowEnabled(child) || !MfcWindowFromHandlePermanent(child) || !AfxIsDescendant(parent->handle, child) ||
            SendMessageW(child, frame_wm_disable_modal, 0, 0))
            continue;
        EnableWindow(child, FALSE);
        if (used + 1 >= capacity) {
            const size_t grown = capacity ? capacity * 2 : 16;
            HWND *larger = mfc_allocate(grown * sizeof(HWND));
            if (used)
                memcpy(larger, list, used * sizeof(HWND));
            free(list);
            list = larger;
            capacity = grown;
        }
        list[used++] = child;
    }
    if (!used) {
        free(list);
        return;
    }
    list[used] = NULL;
    frame->disabled_windows = list;
}

void __attribute__((thiscall)) MfcFrameWindowEndModalState(MfcWindow *window) {
    MfcFrameWindow *frame = (MfcFrameWindow *)window;
    if (!frame->modal_stack || --frame->modal_stack || !frame->disabled_windows)
        return;
    for (HWND *at = frame->disabled_windows; *at; ++at)
        if (IsWindow(*at))
            EnableWindow(*at, TRUE);
    free(frame->disabled_windows);
    frame->disabled_windows = NULL;
}

// 預覽期間暫時隱藏框架擁有的可見頂層視窗，離開預覽時恢復。
void __attribute__((thiscall)) MfcFrameWindowShowOwnedWindows(MfcFrameWindow *frame, BOOL show) {
    for (HWND child = GetWindow(GetDesktopWindow(), GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        MfcWindow *owned = MfcWindowFromHandlePermanent(child);
        if (!owned || child == frame->window.handle || !AfxIsDescendant(frame->window.handle, child))
            continue;
        const DWORD state = (DWORD)GetWindowLongW(child, GWL_STYLE) & (WS_VISIBLE | WS_DISABLED);
        if (!show) {
            if (state == WS_VISIBLE) {
                ShowWindow(child, SW_HIDE);
                owned->flags |= frame_wf_temp_hide;
            }
        } else if (!state && (owned->flags & frame_wf_temp_hide) && !frame->close_proc) {
            ShowWindow(child, SW_SHOWNOACTIVATE);
            owned->flags &= ~frame_wf_temp_hide;
        }
    }
}

// ---- 說明模式（Shift+F1） ----

void __attribute__((thiscall)) MfcFrameWindowExitHelpMode(MfcFrameWindow *frame) {
    if (!frame->help_mode)
        return;
    MSG message;
    if (!PeekMessageW(&message, frame->window.handle, frame_wm_exit_help_mode, frame_wm_exit_help_mode,
                      PM_REMOVE | PM_NOYIELD))
        PostMessageW(frame->window.handle, frame_wm_exit_help_mode, 0, 0);
    if (GetCapture() == frame->window.handle)
        ReleaseCapture();
    MfcFrameWindow *top = frame_top_level(frame);
    top->help_mode = frame->help_mode = frame_help_inactive;
    PostMessageW(frame->window.handle, frame_wm_kick_idle, 0, 0);
}

BOOL __attribute__((thiscall)) MfcFrameWindowCanEnterHelpMode(MfcFrameWindow *frame) {
    if (!MfcAfxData.help_cursor) {
        MfcAfxData.help_cursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32651));
        if (!MfcAfxData.help_cursor) {
            const LPCWSTR resource = MAKEINTRESOURCEW(frame_idc_context_help);
            MfcAfxData.help_cursor = LoadCursorW(AfxFindResourceHandle(resource, (LPCWSTR)RT_GROUP_CURSOR), resource);
        }
        if (!MfcAfxData.help_cursor)
            return FALSE;
    }
    MfcCommandHandlerInfo info = {0};
    return frame->window.vtable->on_command_message(&frame->window, frame_id_context_help, 0, NULL, &info);
}

// 依滑鼠所在位置決定是否擷取滑鼠並顯示說明游標；回傳命中的視窗（非本執行緒或非作用中頂層時為 NULL）。
HWND __attribute__((thiscall)) MfcFrameWindowSetHelpCapture(MfcFrameWindow *frame, POINT point, BOOL *descendant) {
    if (!frame->help_mode)
        return NULL;
    const HWND capture = GetCapture();
    MfcWindow *hit_window = MfcWindowFromHandle(WindowFromPoint(point));
    HWND hit = hit_window ? hit_window->handle : NULL;
    MfcWindow *top_hit = MfcWindowGetTopLevelParent(hit_window);
    MfcWindow *top_active = MfcWindowGetTopLevelParent(MfcWindowFromHandle(GetActiveWindow()));
    BOOL inside = FALSE;
    const DWORD thread = GetCurrentThreadId();
    const DWORD hit_thread = hit ? GetWindowThreadProcessId(hit, NULL) : 0;
    if (!top_active || hit == GetDesktopWindow()) {
        if (capture == frame->window.handle)
            ReleaseCapture();
        SetCursor(MfcAfxData.arrow_cursor);
    } else if (!hit || thread != hit_thread) {
        hit = NULL;
        if (capture == frame->window.handle)
            ReleaseCapture();
    } else if (AfxIsDescendant(frame->window.handle, hit)) {
        inside = TRUE;
        if (top_active != top_hit) {
            hit = NULL;
        } else {
            if (capture != frame->window.handle)
                SetCapture(frame->window.handle);
            SetCursor(MfcAfxData.help_cursor);
        }
    } else if (capture == frame->window.handle) {
        ReleaseCapture();
    }
    if (descendant)
        *descendant = inside;
    return hit;
}

// 由命中視窗往上詢問 WM_HELPHITTEST，取得第一個非零說明內容代碼；全無時回傳 -1。
static DWORD frame_map_client_area(HWND window, POINT point) {
    DWORD context;
    for (;;) {
        ScreenToClient(window, &point);
        context = (DWORD)SendMessageW(window, mfc_wm_helphittest, 0, MAKELONG(point.x, point.y));
        ClientToScreen(window, &point);
        if (!(GetWindowLongW(window, GWL_STYLE) & WS_CHILD))
            break;
        window = GetParent(window);
        if (!window || context)
            break;
    }
    return context ? context : (DWORD)-1;
}

BOOL __attribute__((thiscall)) MfcFrameWindowProcessHelpMsg(MfcFrameWindow *frame, MSG *message, DWORD *context) {
    const UINT code = message->message;
    if (code == frame_wm_exit_help_mode || (code == WM_KEYDOWN && message->wParam == VK_ESCAPE)) {
        PeekMessageW(message, NULL, code, code, PM_REMOVE);
        return FALSE;
    }
    POINT point;
    if ((code >= WM_MOUSEFIRST && code <= WM_MOUSELAST) || (code >= WM_NCMOUSEMOVE && code <= WM_NCMBUTTONDBLCLK)) {
        BOOL descendant;
        const HWND hit = MfcFrameWindowSetHelpCapture(frame, message->pt, &descendant);
        if (!hit)
            return TRUE;
        if (!descendant) {
            PeekMessageW(message, NULL, code, code, PM_REMOVE);
            DispatchMessageW(message);
            return TRUE;
        }
        if (code != WM_LBUTTONDOWN) {
            PeekMessageW(message, NULL, code, code, PM_REMOVE);
            return TRUE;
        }
        const LRESULT hit_test = SendMessageW(hit, WM_NCHITTEST, 0, MAKELONG(message->pt.x, message->pt.y));
        if (hit_test == HTMENU || hit_test == HTSYSMENU) {
            ReleaseCapture();
            GetMessageW(message, NULL, WM_NCLBUTTONDOWN, WM_NCLBUTTONDOWN);
            DispatchMessageW(message);
            GetCursorPos(&point);
            MfcFrameWindowSetHelpCapture(frame, point, NULL);
            return TRUE;
        }
        if (hit_test == HTCLIENT)
            *context = frame_map_client_area(hit, message->pt);
        else
            *context = (ULONG_PTR)hit_test <= HTHELP ? frame_hid_nc_areas + (DWORD)hit_test : (DWORD)-1;
        PeekMessageW(message, NULL, code, code, PM_REMOVE);
        return FALSE;
    }
    if (code == WM_SYSCOMMAND || (code >= WM_KEYFIRST && code <= WM_KEYLAST)) {
        if (GetCapture()) {
            ReleaseCapture();
            MSG mouse;
            while (PeekMessageW(&mouse, NULL, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE | PM_NOYIELD))
                ;
        }
        if (PeekMessageW(message, NULL, code, code, PM_NOREMOVE)) {
            GetMessageW(message, NULL, code, code);
            if (!frame->window.vtable->pre_translate(&frame->window, message)) {
                TranslateMessage(message);
                if (message->message == WM_SYSCOMMAND ||
                    (message->message >= WM_SYSKEYDOWN && message->message <= WM_SYSDEADCHAR))
                    DispatchMessageW(message);
            }
        }
        GetCursorPos(&point);
        MfcFrameWindowSetHelpCapture(frame, point, NULL);
        return TRUE;
    }
    if (PeekMessageW(message, NULL, code, code, PM_REMOVE))
        DispatchMessageW(message);
    return TRUE;
}

void __attribute__((thiscall)) MfcFrameWindowOnContextHelp(MfcFrameWindow *frame) {
    if (frame->help_mode == frame_help_active || !MfcFrameWindowCanEnterHelpMode(frame))
        return;
    MSG message;
    if (PeekMessageW(&message, frame->window.handle, frame_wm_exit_help_mode, frame_wm_exit_help_mode,
                     PM_REMOVE | PM_NOYIELD))
        return;
    const BOOL old_mode = frame->help_mode;
    frame->help_mode = frame_help_active;
    MfcOleFrameHook *hook = frame->notify_hook;
    if (old_mode != frame_help_entering && hook && !hook->vtable->on_context_help(hook, TRUE)) {
        hook->vtable->on_context_help(hook, FALSE);
        frame->help_mode = frame_help_inactive;
        return;
    }
    if (old_mode == frame_help_inactive) {
        // 第一次進入時先讓命令佇列送出 ID_CONTEXT_HELP，由命令處理常式重新進入。
        PostMessageW(frame->window.handle, WM_COMMAND, frame_id_context_help, 0);
        frame->help_mode = frame_help_entering;
        return;
    }
    UINT old_id = (UINT)SendMessageW(frame->window.handle, frame_wm_set_message_string, frame_ids_help_mode, 0);
    if (!old_id)
        old_id = frame_ids_idle;
    DWORD context = 0;
    POINT point;
    GetCursorPos(&point);
    MfcFrameWindowSetHelpCapture(frame, point, NULL);
    LONG idle_count = 0;
    MfcWinApp *app = current_app();
    while (frame->help_mode) {
        if (PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE)) {
            if (!MfcFrameWindowProcessHelpMsg(frame, &message, &context))
                break;
        } else if (!app || !app->thread.vtable->on_idle(&app->thread, idle_count++)) {
            idle_count = 0;
            WaitMessage();
        }
    }
    frame->help_mode = frame_help_inactive;
    ReleaseCapture();
    SetCapture(frame->window.handle);
    ReleaseCapture();
    SendMessageW(frame->window.handle, frame_wm_set_message_string, old_id, 0);
    if (hook)
        hook->vtable->on_context_help(hook, FALSE);
    if (context) {
        if (context == (DWORD)-1)
            SendMessageW(frame->window.handle, WM_COMMAND, frame_id_default_help, 0);
        else if (app)
            frame_app_table(app)->win_help_internal(app, context, HELP_CONTEXT);
    }
    PostMessageW(frame->window.handle, frame_wm_kick_idle, 0, 0);
}

void __attribute__((thiscall)) MfcFrameWindowOnHelp(MfcFrameWindow *frame) {
    if (!frame->prompt_context) {
        MfcWindowOnHelp(&frame->window);
        return;
    }
    if (frame->prompt_context == frame_hid_prompt + frame_idp_internal_failure)
        return;
    MfcWinApp *app = current_app();
    if (app)
        frame_app_table(app)->win_help_internal(app, frame->prompt_context, HELP_CONTEXT);
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnCommandHelp(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    if (!lparam) {
        lparam = MfcFrameIsTracking(frame) ? frame_hid_command + (LPARAM)frame_tracking_id(frame)
                                           : frame_hid_resource + (LPARAM)frame->help_id;
        if (!lparam)
            return FALSE;
    }
    MfcWinApp *app = current_app();
    if (app)
        frame_app_table(app)->win_help_internal(app, (DWORD_PTR)lparam, HELP_CONTEXT);
    return TRUE;
}

LRESULT __attribute__((thiscall)) MfcFrameWindowOnHelpHitTest(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    return frame->help_id ? frame_hid_resource + (LRESULT)frame->help_id : 0;
}

// ---- 預覽列印模式 ----

void __attribute__((thiscall)) MfcFrameWindowOnSetPreviewMode(MfcFrameWindow *frame, BOOL preview,
                                                             MfcPrintPreviewState *state) {
    MFC_ENSURE(state);
    MfcFrameWindow *active = frame_table(frame)->get_active_frame(frame);
    MFC_ENSURE(active);
    if (preview && active->notify_hook)
        active->notify_hook->vtable->on_doc_activate(active->notify_hook, FALSE);
    // 依控制列識別碼記錄可見狀態，並套用另一模式保存的狀態（浮動停駐列由其框架處理）。
    DWORD old_states = 0;
    for (MfcListNode *node = frame->control_bars.head; node;) {
        MfcWindow *bar = node->data;
        node = node->next;
        MFC_ENSURE(bar);
        const UINT id = (UINT)GetDlgCtrlID(bar->handle);
        if (id - frame_id_control_bar_first > 0x1f)
            continue;
        const DWORD mask = 1u << (id - frame_id_control_bar_first);
        if (frame_bar_is_visible(bar))
            old_states |= mask;
        if (!frame_bar_is_dock_bar(bar) || id != frame_id_dock_bar_float)
            MfcFrameWindowShowControlBar(frame, bar, (state->control_bar_states & mask) != 0, TRUE);
    }
    state->control_bar_states = old_states;
    const HWND handle = frame->window.handle;
    if (preview) {
        frame->close_proc = state->close_proc;
        MfcFrameWindowShowOwnedWindows(frame, FALSE);
        HWND pane = GetDlgItem(handle, (int)state->main_pane);
        ShowWindow(pane, SW_HIDE);
        state->menu = frame->menu_bar_state == frame_mbs_visible ? GetMenu(handle) : frame->menu;
        if (state->menu) {
            InvalidateRect(handle, NULL, TRUE);
            frame->window.vtable->set_menu(&frame->window, NULL);
            frame->idle_flags &= ~frame_idle_menu;
        }
        state->accelerators = frame->accelerators;
        frame->accelerators = NULL;
        MfcFrameWindowLoadAccelTable(frame, MAKEINTRESOURCEW(frame_idr_preview_accel));
        if (state->main_pane != frame_id_pane_first)
            pane = GetDlgItem(handle, frame_id_pane_first);
        if (pane)
            SetWindowLongW(pane, GWL_ID, frame_id_pane_save);
        return;
    }
    frame->close_proc = NULL;
    const HWND saved = GetDlgItem(handle, frame_id_pane_save);
    if (saved) {
        HWND current = GetDlgItem(handle, frame_id_pane_first);
        if (current)
            SetWindowLongW(current, GWL_ID, frame_id_pane_save);
        SetWindowLongW(saved, GWL_ID, frame_id_pane_first);
    }
    if (state->menu) {
        InvalidateRect(handle, NULL, TRUE);
        if (frame->menu_bar_state == frame_mbs_visible)
            SetMenu(handle, state->menu);
        else if (frame->menu_bar_state == frame_mbs_hidden)
            frame->menu = state->menu;
    }
    if (active->notify_hook)
        active->notify_hook->vtable->on_doc_activate(active->notify_hook, TRUE);
    frame_table(frame)->recalc_layout(frame, TRUE);
    ShowWindow(state->main_pane != frame_id_pane_first ? GetDlgItem(handle, (int)state->main_pane) : saved, SW_SHOW);
    frame->accelerators = state->accelerators;
    MfcFrameWindowShowOwnedWindows(frame, TRUE);
}

// ---- DDE（shell 以 DDE 開啟文件） ----

void __attribute__((thiscall)) MfcFrameWindowOnDDEInitiate(MfcFrameWindow *frame, MfcWindow *client, UINT application,
                                                          UINT topic) {
    MfcWinApp *app = current_app();
    if (!client || !client->handle || !app || !application || !topic || (ATOM)application != app->app_atom ||
        (ATOM)topic != app->system_topic_atom)
        return;
    // 回覆 WM_DDE_ACK 時對方會刪除這兩個 atom，先各加一次參考。
    WCHAR name[0x103];
    GlobalGetAtomNameW(app->app_atom, name, ARRAYSIZE(name));
    GlobalAddAtomW(name);
    GlobalGetAtomNameW(app->system_topic_atom, name, ARRAYSIZE(name));
    GlobalAddAtomW(name);
    SendMessageW(client->handle, WM_DDE_ACK, (WPARAM)frame->window.handle, MAKELONG(app->app_atom, app->system_topic_atom));
}

typedef struct FrameDdeCopy { MfcString *text; const WCHAR *source; } FrameDdeCopy;

static void frame_dde_copy(void *context) {
    FrameDdeCopy *copy = context;
    string_set(copy->text, copy->source, copy->source ? string_length(copy->source, string_wide) : 0, string_wide);
}

void __attribute__((thiscall)) MfcFrameWindowOnDDEExecute(MfcFrameWindow *frame, MfcWindow *client, LPARAM lparam) {
    if (!client || !client->handle)
        return;
    UINT_PTR unused = 0, data = (UINT_PTR)lparam;
    UnpackDDElParam(WM_DDE_EXECUTE, lparam, &unused, &data);
    const WCHAR *command = GlobalLock((HGLOBAL)data);
    MfcString text;
    MfcStringInit(&text);
    FrameDdeCopy copy = {&text, command};
    // 複製命令失敗（記憶體不足）時以空命令繼續，仍須回覆 WM_DDE_ACK。
    MfcException *exception = mfc_call_guarded(frame_dde_copy, &copy, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    GlobalUnlock((HGLOBAL)data);
    PostMessageW(client->handle, WM_DDE_ACK, (WPARAM)frame->window.handle,
                 ReuseDDElParam(lparam, WM_DDE_EXECUTE, WM_DDE_ACK, 0x8000, data));
    MfcWinApp *app = current_app();
    if (MfcWindowIsEnabled(&frame->window) && app) {
        WCHAR *buffer = string_prepare(&text, 0, string_wide);
        MfcString converted = {0};
        MfcAppChar *command_text = (MfcAppChar *)mfc_app_text_from_wide(&converted, buffer);
        frame_app_table(app)->on_dde(app, command_text);
        mfc_app_text_release(&converted);
        string_release_buffer(&text, -1, string_wide);
    }
    MfcStringDestroy(&text);
}

void __attribute__((thiscall)) MfcFrameWindowOnDDETerminate(MfcFrameWindow *frame, MfcWindow *client) {
    if (client && client->handle)
        PostMessageW(client->handle, WM_DDE_TERMINATE, (WPARAM)frame->window.handle, 0);
}

// ---- Windows 7 工作列（進度與覆疊圖示） ----

static const CLSID frame_clsid_taskbar_list = {0x56fdf344, 0xfd6d, 0x11d0, {0x95, 0x8a, 0x00, 0x60, 0x97, 0xc9, 0xa0, 0x90}};
static const IID frame_iid_taskbar_list = {0x56fdf342, 0xfd6d, 0x11d0, {0x95, 0x8a, 0x00, 0x60, 0x97, 0xc9, 0xa0, 0x90}};
static const IID frame_iid_taskbar_list3 = {0xea1afb91, 0x9e28, 0x4b86, {0x90, 0xe9, 0x9e, 0x9f, 0x8a, 0x5e, 0xef, 0xaf}};

static IUnknown *app_taskbar(MfcWinApp *app, IUnknown **slot, const IID *iid) {
    if (!app->windows7 || !app->taskbar_enabled)
        return NULL;
    if (*slot)
        return *slot;
    if (!app->com_initialized) {
        if (FAILED(CoInitialize(NULL)))
            return *slot;
        app->com_initialized = TRUE;
    }
    CoCreateInstance(&frame_clsid_taskbar_list, NULL, CLSCTX_INPROC_SERVER, iid, (void **)slot);
    return *slot;
}

IUnknown *__attribute__((thiscall)) MfcAppGetTaskbarList(MfcWinApp *app) {
    return app_taskbar(app, &app->taskbar, &frame_iid_taskbar_list);
}

IUnknown *__attribute__((thiscall)) MfcAppGetTaskbarList3(MfcWinApp *app) {
    return app_taskbar(app, &app->taskbar3, &frame_iid_taskbar_list3);
}

typedef HRESULT (WINAPI *FrameSetProgressValue)(IUnknown *, HWND, ULONGLONG, ULONGLONG);
typedef HRESULT (WINAPI *FrameSetProgressState)(IUnknown *, HWND, int);
typedef HRESULT (WINAPI *FrameSetOverlayIcon)(IUnknown *, HWND, HICON, LPCWSTR);

static IUnknown *frame_taskbar3(void) {
    MfcWinApp *app = current_app();
    if (!app || !app->windows7)
        return NULL;
    IUnknown *taskbar = MfcAppGetTaskbarList3(app);
    MFC_ENSURE(taskbar);
    return taskbar;
}

void __attribute__((thiscall)) MfcFrameWindowSetProgressBarRange(MfcFrameWindow *frame, int minimum, int maximum) {
    frame->progress_min = minimum;
    frame->progress_max = maximum;
}

void __attribute__((thiscall)) MfcFrameWindowSetProgressBarPosition(MfcFrameWindow *frame, int position) {
    IUnknown *taskbar = frame_taskbar3();
    if (taskbar)
        ((FrameSetProgressValue)virtual_slot(taskbar, 9))(taskbar, frame->window.handle,
                                                          (ULONGLONG)(LONGLONG)(position - frame->progress_min),
                                                          (ULONGLONG)(LONGLONG)(frame->progress_max - frame->progress_min));
}

void __attribute__((thiscall)) MfcFrameWindowSetProgressBarState(MfcFrameWindow *frame, int flags) {
    IUnknown *taskbar = frame_taskbar3();
    if (taskbar)
        ((FrameSetProgressState)virtual_slot(taskbar, 10))(taskbar, frame->window.handle, flags);
}

BOOL __attribute__((thiscall)) MfcFrameWindowSetTaskbarOverlayIconHandle(MfcFrameWindow *frame, HICON icon,
                                                                        LPCWSTR description) {
    IUnknown *taskbar = frame_taskbar3();
    return taskbar && SUCCEEDED(((FrameSetOverlayIcon)virtual_slot(taskbar, 18))(taskbar, frame->window.handle, icon,
                                                                                description));
}

BOOL __attribute__((thiscall)) MfcFrameWindowSetTaskbarOverlayIcon(MfcFrameWindow *frame, UINT id, LPCWSTR description) {
    MfcWinApp *app = current_app();
    if (!app || !app->windows7)
        return FALSE;
    HICON icon = LoadImageW(AfxGetModuleState()->resource, MAKEINTRESOURCEW(LOWORD(id)), IMAGE_ICON, 16, 16, LR_SHARED);
    if (!icon)
        return FALSE;
    const BOOL result = MfcFrameWindowSetTaskbarOverlayIconHandle(frame, icon, description);
    DestroyIcon(icon);
    return result;
}

// ---- 訊息對應與虛擬表 ----

const MfcMessageMap *WINAPI MfcFrameWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_INITMENU, 0, 0, 0, 34, MfcFrameWindowOnInitMenu},
        {WM_INITMENUPOPUP, 0, 0, 0, 35, MfcFrameWindowOnInitMenuPopup},
        {WM_MENUSELECT, 0, 0, 0, 53, MfcFrameWindowOnMenuSelect},
        {WM_MENUCHAR, 0, 0, 0, 15, MfcFrameWindowOnMenuChar},
        {frame_wm_pop_message_string, 0, 0, 0, 14, MfcFrameWindowOnPopMessageString},
        {frame_wm_set_message_string, 0, 0, 0, 14, MfcFrameWindowOnSetMessageString},
        {frame_wm_help_prompt_addr, 0, 0, 0, 14, MfcFrameWindowOnHelpPromptAddr},
        {mfc_idle_update_command_ui, 0, 0, 0, 19, MfcFrameWindowOnIdleUpdateCmdUI},
        {WM_ENTERIDLE, 0, 0, 0, 27, MfcFrameWindowOnEnterIdle},
        {WM_HSCROLL, 0, 0, 0, 43, MfcFrameWindowOnHScroll},
        {WM_VSCROLL, 0, 0, 0, 43, MfcFrameWindowOnVScroll},
        {WM_SETFOCUS, 0, 0, 0, 36, MfcFrameWindowOnSetFocus},
        {WM_CREATE, 0, 0, 0, 13, MfcFrameWindowOnCreate},
        {WM_DESTROY, 0, 0, 0, 19, MfcFrameWindowOnDestroy},
        {WM_CLOSE, 0, 0, 0, 19, MfcFrameWindowOnClose},
        {WM_SIZE, 0, 0, 0, 26, MfcFrameWindowOnSize},
        {WM_ERASEBKGND, 0, 0, 0, 1, MfcFrameWindowOnEraseBkgnd},
        {WM_ACTIVATE, 0, 0, 0, 42, MfcFrameWindowOnActivate},
        {WM_NCACTIVATE, 0, 0, 0, 2, MfcFrameWindowOnNcActivate},
        {WM_SYSCOMMAND, 0, 0, 0, 31, MfcFrameWindowOnSysCommand},
        {WM_DROPFILES, 0, 0, 0, 17, MfcFrameWindowOnDropFiles},
        {WM_QUERYENDSESSION, 0, 0, 0, 30, MfcFrameWindowOnQueryEndSession},
        {WM_ENDSESSION, 0, 0, 0, 20, MfcFrameWindowOnEndSession},
        {WM_SETCURSOR, 0, 0, 0, 5, MfcFrameWindowOnSetCursor},
        {WM_ENABLE, 0, 0, 0, 20, MfcFrameWindowOnEnable},
        {WM_QUERYNEWPALETTE, 0, 0, 0, 30, MfcFrameWindowOnQueryNewPalette},
        {WM_PALETTECHANGED, 0, 0, 0, 36, MfcFrameWindowOnPaletteChanged},
        {mfc_wm_commandhelp, 0, 0, 0, 14, MfcFrameWindowOnCommandHelp},
        {mfc_wm_helphittest, 0, 0, 0, 14, MfcFrameWindowOnHelpHitTest},
        {mfc_wm_activate_top_level, 0, 0, 0, 14, MfcFrameWindowOnActivateTopLevel},
        {WM_COMMAND, 0xffffffffu, 0xe801, 0xe801, 66, MfcFrameWindowOnUpdateControlBarMenu},
        {WM_COMMAND, 0, 0xe801, 0xe801, 61, MfcFrameWindowOnBarCheck},
        {WM_COMMAND, 0xffffffffu, 0xe800, 0xe800, 66, MfcFrameWindowOnUpdateControlBarMenu},
        {WM_COMMAND, 0, 0xe800, 0xe800, 61, MfcFrameWindowOnBarCheck},
        {WM_COMMAND, 0xffffffffu, 0xe804, 0xe804, 66, MfcFrameWindowOnUpdateControlBarMenu},
        {WM_COMMAND, 0, 0xe804, 0xe804, 61, MfcFrameWindowOnBarCheck},
        {WM_COMMAND, 0xffffffffu, 0xe701, 0xe701, 66, MfcFrameWindowOnUpdateKeyIndicator},
        {WM_COMMAND, 0xffffffffu, 0xe702, 0xe702, 66, MfcFrameWindowOnUpdateKeyIndicator},
        {WM_COMMAND, 0xffffffffu, 0xe703, 0xe703, 66, MfcFrameWindowOnUpdateKeyIndicator},
        {WM_COMMAND, 0xffffffffu, 0xe706, 0xe706, 66, MfcFrameWindowOnUpdateKeyIndicator},
        {WM_COMMAND, 0xffffffffu, frame_id_context_help, frame_id_context_help, 66, MfcFrameWindowOnUpdateContextHelp},
        {WM_NOTIFY, 0xfdee, 0, 0xffff, 65, MfcFrameWindowOnToolTipText},
        {WM_NOTIFY, 0xfdf8, 0, 0xffff, 65, MfcFrameWindowOnToolTipText},
        {WM_NOTIFY, 0xfcb7, 0, 0xffff, 65, MfcFrameWindowOnChevronPushed},
        {WM_DDE_INITIATE, 0, 0, 0, 38, MfcFrameWindowOnDDEInitiate},
        {WM_DDE_EXECUTE, 0, 0, 0, 40, MfcFrameWindowOnDDEExecute},
        {WM_DDE_TERMINATE, 0, 0, 0, 36, MfcFrameWindowOnDDETerminate},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcFrameWindowMessageMap(const void *object) {
    (void)object;
    return MfcFrameWindowThisMessageMap();
}

// 框架視窗共用的 CWnd 槽：不含執行期類別、刪除、訊息對應與 PreCreateWindow，供衍生框架覆寫。
#define MFC_FRAME_WINDOW_METHODS \
    .on_command_message = (MfcCommandMessage)MfcFrameWindowOnCmdMsg, \
    .pre_translate = MfcFrameWindowPreTranslateMessage, \
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0, \
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo, \
    .begin_modal_state = MfcFrameWindowBeginModalState, .end_modal_state = MfcFrameWindowEndModalState, \
    MFC_WINDOW_SHARED_METHODS, \
    .post_nc_destroy = MfcFrameWindowPostNcDestroy, \
    .get_menu = MfcFrameWindowGetMenu, .set_menu = MfcFrameWindowSetMenu, .on_command = MfcFrameWindowOnCommand, \
    .is_frame = MfcFrameIsFrame

// CFrameWnd 新增的虛擬槽：不含 RecalcLayout，供衍生框架覆寫。
#define MFC_FRAME_SLOTS \
    .create_frame = MfcFrameWindowCreate, .load_frame = MfcFrameWindowLoadFrame, \
    .get_active_document = MfcFrameWindowGetActiveDocument, .get_active_frame = frame_get_active_frame, \
    .get_message_string = MfcFrameWindowGetMessageString, \
    .activate_frame = MfcFrameWindowActivateFrame, .get_tracking_id = frame_get_tracking_id, \
    .set_menu_bar_visibility = MfcFrameWindowSetMenuBarVisibility, \
    .get_menu_bar_visibility = frame_get_menu_bar_visibility, \
    .set_menu_bar_state = MfcFrameWindowSetMenuBarState, .get_menu_bar_state = frame_get_menu_bar_state, \
    .on_set_preview_mode = MfcFrameWindowOnSetPreviewMode, .get_message_bar = MfcFrameWindowGetMessageBar, \
    .negotiate_border_space = MfcFrameWindowNegotiateBorderSpace, .on_create_client = MfcFrameWindowOnCreateClient, \
    .on_update_frame_title = MfcFrameWindowOnUpdateFrameTitle, .on_update_frame_menu = MfcFrameWindowOnUpdateFrameMenu, \
    .get_default_accelerator = MfcFrameWindowGetDefaultAccelerator, \
    .delay_update_frame_menu = MfcFrameWindowDelayUpdateFrameMenu, .exit_help_mode = MfcFrameWindowExitHelpMode, \
    .on_show_menu_bar = frame_menu_bar_notification, .on_hide_menu_bar = frame_menu_bar_notification

static const MfcFrameWindowVtable frame_vtable = {
    .window = {
        .runtime_class = MfcFrameWindowGetRuntimeClass, .destroy = delete_frame,
        .message_map = MfcFrameWindowMessageMap, .pre_create = MfcFrameWindowPreCreateWindow,
        MFC_FRAME_WINDOW_METHODS,
    },
    MFC_FRAME_SLOTS, .recalc_layout = MfcFrameWindowRecalcLayout,
};
