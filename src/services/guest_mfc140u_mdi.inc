// ---- CMDIFrameWnd／CMDIChildWnd：多文件介面框架（MDI client、子框架啟用、共用選單與「視窗」選單） ----
//
// MDI 框架在 CFrameWnd 之後多一個 MDI client 視窗（m_hWndMDIClient，+0x120）；子框架多共用選單（+0x120）與
// 「暫時停用」旗標（+0x124）。子框架以 WM_MDICREATE 交給 MDI client 建立，啟用、選單與標題的切換都經由 MDI client
// 的訊息完成；子視窗的 CREATESTRUCT.lpCreateParams 指向 MDICREATESTRUCT，建立內容放在其 lParam。

enum {
    mdi_wm_create = 0x220, mdi_wm_destroy = 0x221, mdi_wm_activate = 0x222, mdi_wm_next = 0x224, mdi_wm_tile = 0x226,
    mdi_wm_cascade = 0x227, mdi_wm_icon_arrange = 0x228, mdi_wm_get_active = 0x229, mdi_wm_set_menu = 0x230,
    mdi_wm_refresh_menu = 0x234,
    mdi_client_style = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | MDIS_ALLCHILDSTYLES,
    mdi_first_child_id = 0xff00, mdi_window_command_first = 0xe130, mdi_window_command_last = 0xe13f,
    mdi_id_window_new = 0xe130, mdi_id_window_arrange = 0xe131, mdi_id_window_cascade = 0xe132,
    mdi_id_window_tile_horz = 0xe133, mdi_id_window_tile_vert = 0xe134, mdi_idp_command_failure = 0xf109,
    mdi_new_child_style = WS_OVERLAPPEDWINDOW | frame_ws_add_to_title, mdi_title_capacity = 516,
};

_Static_assert(offsetof(MfcMultiDocTemplate, shared_menu) == 0x88 && offsetof(MfcMultiDocTemplate, accelerators) == 0x8c,
               "x86 CMultiDocTemplate shared menu");

void MfcDefault_zero_0(void);

static const MfcMdiFrameWindowVtable mdi_frame_vtable;
static const MfcMdiChildWindowVtable mdi_child_vtable;

static const MfcMdiFrameWindowVtable *mdi_frame_table(const MfcMdiFrameWindow *frame) {
    return (const MfcMdiFrameWindowVtable *)frame->frame.window.vtable;
}

static const MfcMdiChildWindowVtable *mdi_child_table(const MfcMdiChildWindow *child) {
    return (const MfcMdiChildWindowVtable *)child->frame.window.vtable;
}

static DWORD mdi_style(const MfcFrameWindow *frame) { return MfcWindowGetStyle(&frame->window); }

// 兩種 MDI 框架都沒有自己的解構函式：解構即 CFrameWnd 的解構。
static MfcWindow *__attribute__((thiscall)) mdi_delete(MfcWindow *window, UINT flags) {
    MfcFrameWindowDestruct((MfcFrameWindow *)window);
    if (flags & 1)
        free(window);
    return window;
}

// ---- CMDIFrameWnd：建構與 MDI client ----

MfcMdiFrameWindow *__attribute__((thiscall)) MfcMdiFrameWindowConstruct(MfcMdiFrameWindow *frame) {
    MfcFrameWindowConstruct(&frame->frame);
    frame->frame.window.vtable = &mdi_frame_vtable.frame.window;
    frame->client = NULL;
    return frame;
}

void *__cdecl MfcCMDIFrameWndCreateObject(void) {
    MfcMdiFrameWindow *frame = MfcOperatorNew(sizeof(*frame));
    return frame ? MfcMdiFrameWindowConstruct(frame) : NULL;
}

static const MfcRuntimeClass *__attribute__((thiscall)) mdi_frame_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CMDIFrameWnd;
}

BOOL __attribute__((thiscall)) MfcMdiFrameWindowPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    (void)window;
    MFC_ENSURE(create);
    if (!create->lpszClass) {
        AfxEndDeferRegisterClass(mfc_reg_mdiframe);
        create->lpszClass = mfc_class_mdi_frame;
    }
    return TRUE;
}

// MDI client 佔用框架的第一個窗格 ID；框架要求的捲軸改由 MDI client 擁有。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowCreateClient(MfcMdiFrameWindow *frame, CREATESTRUCTW *create,
                                                            MfcMenu *window_menu) {
    MFC_ENSURE(create);
    CLIENTCREATESTRUCT client = {window_menu ? window_menu->handle : NULL, mdi_first_child_id};
    DWORD style = mdi_client_style;
    const DWORD scroll = (DWORD)create->style & (WS_HSCROLL | WS_VSCROLL);
    if (scroll) {
        style |= scroll;
        MfcWindowModifyStyle(&frame->frame.window, scroll, 0, SWP_FRAMECHANGED | SWP_NOREDRAW);
    }
    frame->client = CreateWindowExW(0, L"mdiclient", NULL, style, 0, 0, 0, 0, frame->frame.window.handle,
                                    (HMENU)(UINT_PTR)frame_id_pane_first, AfxGetModuleState()->instance, &client);
    if (!frame->client)
        return FALSE;
    BringWindowToTop(frame->client);
    return TRUE;
}

// 還沒有共用選單（LoadFrame 在建立完成後才記下）時，依介面慣例取選單列倒數第二個彈出選單作為「視窗」選單。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowOnCreateClient(MfcFrameWindow *frame, CREATESTRUCTW *create,
                                                              MfcCreateContext *context) {
    (void)context;
    MfcMenu *window_menu = NULL;
    if (!frame->default_menu) {
        MfcMenu *bar = frame->window.vtable->get_menu(&frame->window);
        const int count = bar && bar->handle ? GetMenuItemCount(bar->handle) : 0;
        const HMENU popup = count >= 2 ? GetSubMenu(bar->handle, count - 2) : NULL;
        window_menu = popup ? MfcMenuFromHandle(popup) : NULL;
    }
    MfcMdiFrameWindow *mdi = (MfcMdiFrameWindow *)frame;
    return mdi_frame_table(mdi)->create_client(mdi, create, window_menu);
}

BOOL __attribute__((thiscall)) MfcMdiFrameWindowLoadFrame(MfcFrameWindow *frame, UINT id, DWORD style, MfcWindow *parent,
                                                         MfcCreateContext *context) {
    if (!MfcFrameWindowLoadFrame(frame, id, style, parent, context))
        return FALSE;
    // 框架自己的選單列即共用選單：最後一個子框架停用或框架銷毀時以它還原。
    frame->default_menu = GetMenu(frame->window.handle);
    return TRUE;
}

LRESULT __attribute__((thiscall)) MfcMdiFrameWindowDefWindowProc(MfcWindow *window, UINT message, WPARAM wparam,
                                                                LPARAM lparam) {
    return DefFrameProcW(window->handle, ((MfcMdiFrameWindow *)window)->client, message, wparam, lparam);
}

// ---- CMDIFrameWnd：作用中子框架 ----

// 隱藏中的「暫時停用」子框架（見 ActivateFrame）雖仍是 MDI client 的作用中視窗，但不算作用中。
MfcMdiChildWindow *__attribute__((thiscall)) MfcMdiFrameWindowGetActive(const MfcMdiFrameWindow *frame, BOOL *maximized) {
    if (!frame->client) {
        if (maximized)
            *maximized = FALSE;
        return NULL;
    }
    const HWND active = (HWND)SendMessageW(frame->client, mdi_wm_get_active, 0, (LPARAM)maximized);
    MfcMdiChildWindow *child = (MfcMdiChildWindow *)MfcWindowFromHandlePermanent(active);
    if (child && child->pseudo_inactive && !(mdi_style(&child->frame) & WS_VISIBLE)) {
        child = NULL;
        if (maximized)
            *maximized = FALSE;
    }
    return child;
}

MfcFrameWindow *__attribute__((thiscall)) MfcMdiFrameWindowGetActiveFrame(MfcFrameWindow *frame) {
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)frame, NULL);
    return child ? &child->frame : frame;
}

// ---- CMDIFrameWnd：訊息前置轉譯與命令路由 ----

// 子框架先轉譯；之後是框架的快速鍵，最後（非預覽列印時）才是 MDI 系統快速鍵（Ctrl+F4、Ctrl+F6）。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowPreTranslateMessage(MfcWindow *window, MSG *message) {
    MfcMdiFrameWindow *frame = (MfcMdiFrameWindow *)window;
    MFC_ENSURE(message);
    if (message->message == WM_LBUTTONDOWN || message->message == WM_NCLBUTTONDOWN)
        AfxCancelModes(message->hwnd);
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    MfcOleFrameHook *hook = frame->frame.notify_hook;
    if (hook && hook->vtable->on_pre_translate_message(hook, message))
        return TRUE;
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive(frame, NULL);
    if (child && child->frame.window.vtable->pre_translate(&child->frame.window, message))
        return TRUE;
    if (message->message < WM_KEYFIRST || message->message > WM_KEYLAST)
        return FALSE;
    if (frame->frame.accelerators && TranslateAcceleratorW(window->handle, frame->frame.accelerators, message))
        return TRUE;
    if (!frame->frame.active_view && (message->message == WM_KEYDOWN || message->message == WM_SYSKEYDOWN))
        return TranslateMDISysAccel(frame->client, message) != 0;
    return FALSE;
}

typedef struct MdiChildCommandCall {
    MfcWindow *child;
    UINT id;
    int code;
    void *extra;
    MfcCommandHandlerInfo *info;
    BOOL result;
} MdiChildCommandCall;

static void mdi_route_child_command(void *context) {
    MdiChildCommandCall *call = context;
    call->result = call->child->vtable->on_command_message(call->child, call->id, call->code, call->extra, call->info);
}

// 命令先交給作用中子框架（路由框架仍是 MDI 框架），子框架不處理才走框架自己的路由。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowOnCmdMsg(MfcFrameWindow *frame, UINT id, int code, void *extra,
                                                        MfcCommandHandlerInfo *info) {
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)frame, NULL);
    if (child) {
        MfcPushRoutingFrame push;
        frame_push_routing(&push, &frame->window);
        MdiChildCommandCall call = {&child->frame.window, id, code, extra, info, FALSE};
        const void *throw_info = NULL;
        MfcException *exception = mfc_call_guarded(mdi_route_child_command, &call, &throw_info);
        frame_pop_routing(&push);
        if (exception)
            mfc_rethrow(exception, throw_info);
        if (call.result)
            return TRUE;
    }
    return MfcFrameWindowOnCmdMsg(frame, id, code, extra, info);
}

// WM_COMMAND 先送進作用中子框架的視窗程序；框架也不處理時，系統命令與「視窗」選單的子視窗項目（0xf000 以上，
// 不含控制項通知）交給 DefFrameProc。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowOnCommand(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)window, NULL);
    if (child && MfcAfxCallWindowProc(&child->frame.window, child->frame.window.handle, WM_COMMAND, wparam, lparam))
        return TRUE;
    if (MfcFrameWindowOnCommand(window, wparam, lparam))
        return TRUE;
    if (!lparam && (LOWORD(wparam) & 0xf000) == 0xf000) {
        window->vtable->default_proc(window, WM_COMMAND, wparam, 0);
        return TRUE;
    }
    return FALSE;
}

LRESULT __attribute__((thiscall)) MfcMdiFrameWindowOnCommandHelp(MfcFrameWindow *frame, WPARAM wparam, LPARAM lparam) {
    if (!lparam && MfcFrameIsTracking(frame))
        lparam = frame_hid_command + (LPARAM)frame_table(frame)->get_tracking_id(frame);
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)frame, NULL);
    if (child &&
        MfcAfxCallWindowProc(&child->frame.window, child->frame.window.handle, mfc_wm_commandhelp, wparam, lparam))
        return TRUE;
    if (MfcFrameWindowOnCommandHelp(frame, wparam, lparam))
        return TRUE;
    MfcWinApp *app = current_app();
    if (!lparam || !app)
        return FALSE;
    frame_app_table(app)->win_help_internal(app, (DWORD_PTR)lparam, HELP_CONTEXT);
    return TRUE;
}

// ---- CMDIFrameWnd：選單與標題 ----

void __attribute__((thiscall)) MfcMdiFrameWindowOnUpdateFrameMenu(MfcFrameWindow *frame, HMENU menu) {
    MfcMdiFrameWindow *mdi = (MfcMdiFrameWindow *)frame;
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive(mdi, NULL);
    if (child) {
        mdi_child_table(child)->on_update_child_menu(child, TRUE, &child->frame.window, menu);
        return;
    }
    SendMessageW(mdi->client, mdi_wm_set_menu, (WPARAM)(menu ? menu : frame->default_menu), 0);
}

// 選單立即換上；閒置時只補重繪選單列（OnIdleUpdateCmdUI）。
void __attribute__((thiscall)) MfcMdiFrameWindowDelayUpdateFrameMenu(MfcFrameWindow *frame, HMENU menu) {
    frame_table(frame)->on_update_frame_menu(frame, menu);
    frame->idle_flags |= frame_idle_menu;
}

void __attribute__((thiscall)) MfcMdiFrameWindowOnIdleUpdateCmdUI(MfcFrameWindow *frame) {
    if (frame->idle_flags & frame_idle_menu) {
        DrawMenuBar(frame->window.handle);
        frame->idle_flags &= ~frame_idle_menu;
    }
    MfcFrameWindowOnIdleUpdateCmdUI(frame);
}

// 由右向左找出含有視窗命令（ID_WINDOW_NEW～0xe13f）的彈出選單，MDI client 在其末端列出子視窗。
HMENU __attribute__((thiscall)) MfcMdiFrameWindowGetWindowMenuPopup(MfcMdiFrameWindow *frame, HMENU bar) {
    (void)frame;
    if (!bar)
        return NULL;
    for (int index = GetMenuItemCount(bar) - 1; index >= 0; --index) {
        const HMENU popup = GetSubMenu(bar, index);
        if (!popup)
            continue;
        const int count = GetMenuItemCount(popup);
        for (int item = 0; item < count; ++item) {
            const UINT id = GetMenuItemID(popup, item);
            if (id >= mdi_window_command_first && id <= mdi_window_command_last)
                return popup;
        }
    }
    return NULL;
}

// 子框架非最大化時框架標題帶上作用中文件（或子框架）的名稱；最大化時子框架標題已由 MDI 併入框架標題列。
void __attribute__((thiscall)) MfcMdiFrameWindowOnUpdateFrameTitle(MfcFrameWindow *frame, BOOL add_to_title) {
    if (!(mdi_style(frame) & frame_ws_add_to_title))
        return;
    if (frame->notify_hook && frame->notify_hook->vtable->on_update_frame_title(frame->notify_hook))
        return;
    MfcDocument *document = frame_table(frame)->get_active_document(frame);
    MfcMdiChildWindow *child = add_to_title ? MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)frame, NULL) : NULL;
    const BOOL restored = child && !(mdi_style(&child->frame) & WS_MAXIMIZE);
    if (restored) {
        if (!document)
            document = frame_table(&child->frame)->get_active_document(&child->frame);
        if (document) {
            MfcFrameWindowUpdateFrameTitleForDocument(frame, document->title.characters);
            return;
        }
    }
    const MfcString *title = restored ? &child->frame.title : NULL;
    MfcFrameWindowUpdateFrameTitleForDocument(frame, title && string_data(title)->length ? title->characters : NULL);
}

// MDI 框架的選單列只能保持可見：已隱藏時拒絕切換，可見度也只接受 AFX_MBV_KEEPVISIBLE。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowSetMenuBarState(MfcFrameWindow *frame, DWORD state) {
    if (frame->menu_bar_state == frame_mbs_hidden)
        return FALSE;
    return MfcFrameWindowSetMenuBarState(frame, state);
}

void __attribute__((thiscall)) MfcMdiFrameWindowSetMenuBarVisibility(MfcFrameWindow *frame, DWORD visibility) {
    (void)frame;
    if (visibility != frame_mbv_keep_visible)
        AfxThrowInvalidArgException();
}

// ---- CMDIFrameWnd：訊息處理常式 ----

void __attribute__((thiscall)) MfcMdiFrameWindowOnDestroy(MfcFrameWindow *frame) {
    MfcFrameWindowOnDestroy(frame);
    if (frame->default_menu && GetMenu(frame->window.handle) != frame->default_menu)
        SendMessageW(((MfcMdiFrameWindow *)frame)->client, mdi_wm_set_menu, (WPARAM)frame->default_menu, 0);
}

// 預覽列印期間吃掉 Alt+-（子框架系統選單）；其餘交給 DefFrameProc。
LRESULT __attribute__((thiscall)) MfcMdiFrameWindowOnMenuChar(MfcFrameWindow *frame, UINT character, UINT flags,
                                                             MfcMenu *menu) {
    (void)flags;
    (void)menu;
    if (frame->close_proc && character == '-')
        return 0;
    return MfcWindowDefault(&frame->window);
}

// MDI client 由 RecalcLayout 依控制列配置，不交給 DefFrameProc 撐滿整個用戶區。
void __attribute__((thiscall)) MfcMdiFrameWindowOnSize(MfcFrameWindow *frame, UINT type, int cx, int cy) {
    (void)cx;
    (void)cy;
    if (type != SIZE_MINIMIZED)
        frame_table(frame)->recalc_layout(frame, TRUE);
}

// ID_WINDOW_NEW：以作用中文件的範本為同一份文件再開一個子框架。
void __attribute__((thiscall)) MfcMdiFrameWindowOnWindowNew(MfcFrameWindow *frame) {
    MfcMdiChildWindow *child = MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)frame, NULL);
    MfcDocument *document = child ? frame_table(&child->frame)->get_active_document(&child->frame) : NULL;
    MfcDocTemplate *doc_template = document ? document->doc_template : NULL;
    if (!doc_template) {
        MfcAfxMessageBoxResource(mdi_idp_command_failure, MB_OK, (UINT)-1);
        return;
    }
    MfcFrameWindow *created = doc_template->vtable->create_new_frame(doc_template, document, &child->frame);
    if (created)
        doc_template->vtable->initial_update_frame(doc_template, created, document, TRUE);
}

void __attribute__((thiscall)) MfcMdiFrameWindowOnUpdateMDIWindowCmd(MfcFrameWindow *frame, MfcCommandUi *ui) {
    MFC_ENSURE(ui);
    ui->vtable->enable(ui, MfcMdiFrameWindowGetActive((MfcMdiFrameWindow *)frame, NULL) != NULL);
}

// ID_WINDOW_ARRANGE／CASCADE／TILE_HORZ／TILE_VERT 對應 MDI client 的排列訊息。
BOOL __attribute__((thiscall)) MfcMdiFrameWindowOnMDIWindowCmd(MfcFrameWindow *frame, UINT id) {
    UINT message;
    WPARAM how = 0;
    switch (id) {
    case mdi_id_window_arrange: message = mdi_wm_icon_arrange; break;
    case mdi_id_window_cascade: message = mdi_wm_cascade; break;
    case mdi_id_window_tile_horz: message = mdi_wm_tile; how = MDITILE_HORIZONTAL; break;
    case mdi_id_window_tile_vert: message = mdi_wm_tile; how = MDITILE_VERTICAL; break;
    default: return FALSE;
    }
    SendMessageW(((MfcMdiFrameWindow *)frame)->client, message, how, 0);
    return TRUE;
}

// 不經文件範本建立子框架：指定共用選單與快速鍵，標題取資源字串的第二段（文件名稱）。
MfcMdiChildWindow *__attribute__((thiscall)) MfcMdiFrameWindowCreateNewChild(MfcMdiFrameWindow *frame,
                                                                            const MfcRuntimeClass *runtime, UINT resource,
                                                                            HMENU menu, HACCEL accelerators) {
    MfcMdiChildWindow *child = MfcRuntimeClassCreateObject(runtime);
    if (!child)
        return NULL;
    MfcCreateContext context = {.current_frame = &frame->frame};
    child->frame.accelerators = accelerators;
    child->shared_menu = menu;
    if (!frame_table(&child->frame)->load_frame(&child->frame, resource, mdi_new_child_style, NULL, &context))
        return NULL;
    MfcString full, title;
    MfcStringInit(&full);
    MfcStringInit(&title);
    if (string_load_resource(&full, resource))
        AfxExtractSubString(&title, full.characters, 1, L'\n');
    string_set(&child->frame.title, title.characters, string_data(&title)->length, string_wide);
    MfcStringDestroy(&title);
    MfcStringDestroy(&full);
    MfcFrameWindowInitialUpdateFrame(&child->frame, NULL, TRUE);
    return child;
}

// ---- CMDIChildWnd：建構與所屬框架 ----

MfcMdiChildWindow *__attribute__((thiscall)) MfcMdiChildWindowConstruct(MfcMdiChildWindow *child) {
    MfcFrameWindowConstruct(&child->frame);
    child->frame.window.vtable = &mdi_child_vtable.frame.window;
    child->shared_menu = NULL;
    child->pseudo_inactive = FALSE;
    return child;
}

void *__cdecl MfcCMDIChildWndCreateObject(void) {
    MfcMdiChildWindow *child = MfcOperatorNew(sizeof(*child));
    return child ? MfcMdiChildWindowConstruct(child) : NULL;
}

static const MfcRuntimeClass *__attribute__((thiscall)) mdi_child_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CMDIChildWnd;
}

// 子框架的父視窗是 MDI client，再上一層才是 MDI 框架。
MfcMdiFrameWindow *__attribute__((thiscall)) MfcMdiChildWindowGetMDIFrame(MfcMdiChildWindow *child) {
    return (MfcMdiFrameWindow *)MfcWindowFromHandle(GetParent(GetParent(child->frame.window.handle)));
}

void __attribute__((thiscall)) MfcMdiChildWindowSetHandles(MfcMdiChildWindow *child, HMENU menu, HACCEL accelerators) {
    child->shared_menu = menu;
    child->frame.accelerators = accelerators;
}

LRESULT __attribute__((thiscall)) MfcMdiChildWindowDefWindowProc(MfcWindow *window, UINT message, WPARAM wparam,
                                                                LPARAM lparam) {
    return DefMDIChildProcW(window->handle, message, wparam, lparam);
}

MfcWindow *__attribute__((thiscall)) MfcMdiChildWindowGetMessageBar(MfcFrameWindow *frame) {
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame((MfcMdiChildWindow *)frame);
    return mdi ? frame_table(&mdi->frame)->get_message_bar(&mdi->frame) : NULL;
}

// ---- CMDIChildWnd：建立 ----

// MDI client 先以隱藏、非最大化建立子框架，再依原樣式顯示並啟用；沒有指定框架時用執行緒主視窗。
BOOL __attribute__((thiscall)) MfcMdiChildWindowCreate(MfcMdiChildWindow *child, LPCWSTR cls, LPCWSTR title, DWORD style,
                                                      const RECT *rect, MfcMdiFrameWindow *parent,
                                                      MfcCreateContext *context) {
    if (!parent) {
        MfcWinThread *thread = AfxGetModuleThreadState()->current_thread;
        parent = thread ? (MfcMdiFrameWindow *)thread->main_window : NULL;
        if (!parent)
            AfxThrowInvalidArgException();
    }
    frame_table(&parent->frame)->recalc_layout(&parent->frame, TRUE);
    MfcWindow *window = &child->frame.window;
    CREATESTRUCTW create = {
        .lpCreateParams = context, .hInstance = AfxGetModuleState()->instance, .hwndParent = parent->frame.window.handle,
        .cy = rect_extent(rect->top, rect->bottom), .cx = rect_extent(rect->left, rect->right), .y = rect->top,
        .x = rect->left, .style = (LONG)style, .lpszName = title, .lpszClass = cls,
    };
    if (!window->vtable->pre_create(window, &create)) {
        window->vtable->post_nc_destroy(window);
        return FALSE;
    }
    MDICREATESTRUCTW mdi = {create.lpszClass, create.lpszName, create.hInstance, create.x, create.y, create.cx, create.cy,
                            (DWORD)create.style & ~(DWORD)(WS_MAXIMIZE | WS_VISIBLE), (LPARAM)create.lpCreateParams};
    MfcAfxHookWindowCreate(window);
    const HWND handle = (HWND)SendMessageW(parent->client, mdi_wm_create, 0, (LPARAM)&mdi);
    if (!MfcAfxUnhookWindowCreate()) {
        // 建立鉤子沒有接上這個物件：物件交給 PostNcDestroy 回收，不再使用。
        window->vtable->post_nc_destroy(window);
        return FALSE;
    }
    if (!handle)
        return FALSE;
    if (create.style & WS_VISIBLE) {
        BringWindowToTop(handle);
        MfcWindowShow(window, create.style & WS_MINIMIZE   ? SW_SHOWMINIMIZED
                              : create.style & WS_MAXIMIZE ? SW_SHOWMAXIMIZED
                                                           : SW_SHOWNORMAL);
        SendMessageW(parent->client, mdi_wm_activate, (WPARAM)handle, 0);
        SendMessageW(parent->client, mdi_wm_refresh_menu, 0, 0);
    }
    return TRUE;
}

typedef struct MdiChildLoadCall {
    MfcMdiChildWindow *child;
    UINT id;
    DWORD style;
    MfcMdiFrameWindow *parent;
    MfcCreateContext *context;
    MfcString full, title;
    BOOL result;
} MdiChildLoadCall;

static void mdi_child_load_body(void *context) {
    MdiChildLoadCall *call = context;
    MfcFrameWindow *frame = &call->child->frame;
    if (string_load_resource(&call->full, call->id))
        AfxExtractSubString(&call->title, call->full.characters, 0, L'\n');
    LPCWSTR cls = MfcFrameWindowGetIconWndClass(frame, call->style, call->id);
    call->result = mdi_child_table(call->child)->create_child(call->child, cls, call->title.characters, call->style,
                                                              &MfcFrameRectDefault, call->parent, call->context) != 0;
}

// 子框架一律是子視窗；文件範本是多文件範本時帶入其共用選單與快速鍵。
BOOL __attribute__((thiscall)) MfcMdiChildWindowLoadFrame(MfcFrameWindow *frame, UINT id, DWORD style, MfcWindow *parent,
                                                         MfcCreateContext *context) {
    MfcMdiChildWindow *child = (MfcMdiChildWindow *)frame;
    frame->help_id = id;
    if (context && context->new_doc_template) {
        const MfcMultiDocTemplate *multi = (const MfcMultiDocTemplate *)context->new_doc_template;
        child->shared_menu = multi->shared_menu;
        frame->accelerators = multi->accelerators;
    }
    MdiChildLoadCall call = {.child = child, .id = id, .style = style | WS_CHILD, .parent = (MfcMdiFrameWindow *)parent,
                             .context = context};
    MfcStringInit(&call.full);
    MfcStringInit(&call.title);
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(mdi_child_load_body, &call, &throw_info);
    MfcStringDestroy(&call.title);
    MfcStringDestroy(&call.full);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

// MDI client 建立子視窗時只帶 WS_EX_MDICHILD；以 PreCreateWindow 的結果補上延伸樣式（例如 WS_EX_CLIENTEDGE）。
BOOL __attribute__((thiscall)) MfcMdiChildWindowOnNcCreate(MfcFrameWindow *frame, CREATESTRUCTW *create) {
    if (!MfcWindowDefault(&frame->window))
        return FALSE;
    MFC_ENSURE(create);
    frame->window.vtable->pre_create(&frame->window, create);
    SetWindowLongW(frame->window.handle, GWL_EXSTYLE, (LONG)create->dwExStyle);
    return TRUE;
}

int __attribute__((thiscall)) MfcMdiChildWindowOnCreate(MfcFrameWindow *frame, CREATESTRUCTW *create) {
    MFC_ENSURE(create);
    const MDICREATESTRUCTW *mdi = create->lpCreateParams;
    return MfcFrameWindowOnCreateHelper(frame, create, mdi ? (MfcCreateContext *)mdi->lParam : NULL);
}

// ---- CMDIChildWnd：啟用、顯示與銷毀 ----

// 只有作用中的（非分頁）子框架或沒有作用中子框架時調整 MDI client 的凹陷邊框：最大化且本身沒有凹陷邊框的
// 子框架佔滿 MDI client，此時拿掉 client 的邊框避免雙層外框。邊框改變時傳回 TRUE 並取回新的用戶區。
BOOL __attribute__((thiscall)) MfcMdiChildWindowUpdateClientEdge(MfcMdiChildWindow *child, RECT *client_rect) {
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame(child);
    if (!mdi)
        return FALSE;
    MfcMdiChildWindow *active = MfcMdiFrameWindowGetActive(mdi, NULL);
    if (active && (active != child || mdi_child_table(active)->is_tabbed_mdi_child(active)))
        return FALSE;
    const HWND client = mdi->client;
    const LONG old_style = GetWindowLongW(client, GWL_EXSTYLE);
    LONG new_style = old_style | WS_EX_CLIENTEDGE;
    if (active && !(MfcWindowGetExStyle(&child->frame.window) & WS_EX_CLIENTEDGE) &&
        (mdi_style(&child->frame) & WS_MAXIMIZE))
        new_style = old_style & ~WS_EX_CLIENTEDGE;
    if (new_style == old_style)
        return FALSE;
    RedrawWindow(client, NULL, NULL, RDW_INVALIDATE | RDW_FRAME);
    SetWindowLongW(client, GWL_EXSTYLE, new_style);
    SetWindowPos(client, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    if (client_rect)
        GetClientRect(client, client_rect);
    return TRUE;
}

// 未指定顯示方式時沿用目前的最大化／最小化狀態；隱藏作用中的子框架會改啟用下一個，沒有其他子框架可接手時
// 標記為「暫時停用」，之後重新顯示再交給 MDI client。
void __attribute__((thiscall)) MfcMdiChildWindowActivateFrame(MfcFrameWindow *frame, int command) {
    MfcMdiChildWindow *child = (MfcMdiChildWindow *)frame;
    const BOOL was_visible = (mdi_style(frame) & WS_VISIBLE) != 0;
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame(child);
    MFC_ENSURE(mdi);
    if (command == -1) {
        BOOL maximized = FALSE;
        MfcMdiFrameWindowGetActive(mdi, &maximized);
        const DWORD style = mdi_style(frame);
        if (maximized || (style & WS_MAXIMIZE))
            command = SW_SHOWMAXIMIZED;
        else if (style & WS_MINIMIZE)
            command = SW_SHOWMINIMIZED;
    }
    MfcFrameWindowActivateFrame(frame, command);
    SendMessageW(mdi->client, mdi_wm_refresh_menu, 0, 0);
    const BOOL visible = (mdi_style(frame) & WS_VISIBLE) != 0;
    if (visible == was_visible)
        return;
    const HWND handle = frame->window.handle;
    if (visible) {
        if (child->pseudo_inactive)
            SendMessageW(mdi->client, mdi_wm_activate, 0, (LPARAM)handle);
        return;
    }
    if ((HWND)SendMessageW(mdi->client, mdi_wm_get_active, 0, 0) != handle)
        return;
    SendMessageW(mdi->client, mdi_wm_next, 0, 0);
    if ((HWND)SendMessageW(mdi->client, mdi_wm_get_active, 0, 0) != handle)
        return;
    SendMessageW(mdi->client, mdi_wm_activate, (WPARAM)handle, 0);
    child->pseudo_inactive = TRUE;
}

// WM_MDIDESTROY 期間暫時拿掉框架的 WS_VISIBLE，避免 MDI client 重新排列時逐步重繪；
// 送出後子框架物件可能已刪除，只再使用框架。
BOOL __attribute__((thiscall)) MfcMdiChildWindowDestroyWindow(MfcWindow *window) {
    if (!window->handle)
        return FALSE;
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame((MfcMdiChildWindow *)window);
    MFC_ENSURE(mdi);
    const HWND frame = mdi->frame.window.handle, handle = window->handle;
    const LONG style = SetWindowLongW(frame, GWL_STYLE, GetWindowLongW(frame, GWL_STYLE) & ~WS_VISIBLE);
    SendMessageW(GetParent(handle), mdi_wm_destroy, (WPARAM)handle, 0);
    if (IsWindow(frame)) {
        SetWindowLongW(frame, GWL_STYLE, style);
        frame_table(&mdi->frame)->on_update_frame_title(&mdi->frame, TRUE);
    }
    return TRUE;
}

// 啟用：換上子框架的選單並把子視窗清單掛在其「視窗」彈出選單；停用且沒有其他子框架接手：還原框架的共用選單；
// 其餘情況只要求 MDI client 重新整理選單。
void __attribute__((thiscall)) MfcMdiChildWindowOnUpdateFrameMenu(MfcMdiChildWindow *child, BOOL activate,
                                                                 MfcWindow *activated, HMENU menu) {
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame(child);
    MFC_ENSURE(mdi);
    if (!menu && activate) {
        MfcDocument *document = frame_table(&child->frame)->get_active_document(&child->frame);
        if (document)
            menu = document->vtable->get_default_menu(document);
    }
    if (!menu)
        menu = child->shared_menu;
    if (menu && activate)
        SendMessageW(mdi->client, mdi_wm_set_menu, (WPARAM)menu,
                     (LPARAM)mdi_frame_table(mdi)->get_window_menu_popup(mdi, menu));
    else if (menu && !activated)
        SendMessageW(mdi->client, mdi_wm_set_menu, (WPARAM)mdi->frame.default_menu, 0);
    else
        SendMessageW(mdi->client, mdi_wm_refresh_menu, 0, 0);
}

// 就地編輯伺服器的通知鉤可接手文件啟用；接手時不更新標題與選單。
void __attribute__((thiscall)) MfcMdiChildWindowOnMDIActivate(MfcFrameWindow *frame, BOOL activate, MfcWindow *activated,
                                                             MfcWindow *deactivated) {
    (void)deactivated;
    MfcMdiChildWindow *child = (MfcMdiChildWindow *)frame;
    child->pseudo_inactive = FALSE;
    MfcMdiChildWindowUpdateClientEdge(child, NULL);
    MfcView *view = frame->active_view;
    if (!activate && view)
        frame_view_table(view)->on_activate_view(view, FALSE, view, view);
    MfcOleFrameHook *hook = frame->notify_hook;
    const BOOL hooked = hook && hook->vtable->on_doc_activate(hook, activate);
    // 最後一個子框架停用（沒有接手者）時不把文件名稱加進框架標題。
    if (!hooked)
        frame_table(frame)->on_update_frame_title(frame, activate || activated);
    if (activate && view) {
        MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame(child);
        if (mdi && mdi->frame.window.handle == GetActiveWindow())
            frame_view_table(view)->on_activate_view(view, TRUE, view, view);
    }
    if (hooked)
        return;
    mdi_child_table(child)->on_update_child_menu(child, activate, activated, NULL);
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame(child);
    if (mdi)
        DrawMenuBar(mdi->frame.window.handle);
}

// 點擊非作用中的子框架時先在 MDI client 中啟用它。
int __attribute__((thiscall)) MfcMdiChildWindowOnMouseActivate(MfcFrameWindow *frame, MfcWindow *desktop, UINT hit,
                                                              UINT message) {
    (void)desktop;
    (void)hit;
    (void)message;
    const int result = (int)MfcWindowDefault(&frame->window);
    if (result == MA_NOACTIVATE || result == MA_NOACTIVATEANDEAT)
        return result;
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame((MfcMdiChildWindow *)frame);
    MFC_ENSURE(mdi);
    if ((MfcFrameWindow *)MfcMdiFrameWindowGetActive(mdi, NULL) != frame)
        SendMessageW(GetParent(frame->window.handle), mdi_wm_activate, (WPARAM)frame->window.handle, 0);
    return result;
}

// 非作用中標題列的繪製由 DefMDIChildProc 決定，不套用框架的「保持作用中」處理。
BOOL __attribute__((thiscall)) MfcMdiChildWindowOnNcActivate(MfcFrameWindow *frame, BOOL active) {
    (void)active;
    return (BOOL)MfcWindowDefault(&frame->window);
}

void __attribute__((thiscall)) MfcMdiChildWindowOnSize(MfcFrameWindow *frame, UINT type, int cx, int cy) {
    MfcFrameWindowOnSize(frame, type, cx, cy);
    // 最大化／還原會改變框架標題的組成。
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame((MfcMdiChildWindow *)frame);
    if (mdi)
        frame_table(&mdi->frame)->on_update_frame_title(&mdi->frame, TRUE);
}

// MDI client 邊框改變時，最大化的子框架依新的用戶區重新計算外框。
void __attribute__((thiscall)) MfcMdiChildWindowOnWindowPosChanging(MfcFrameWindow *frame, WINDOWPOS *position) {
    MFC_ENSURE(position);
    if (!(position->flags & SWP_NOSIZE)) {
        RECT rect = {0, 0, 0, 0};
        if (MfcMdiChildWindowUpdateClientEdge((MfcMdiChildWindow *)frame, &rect) && (mdi_style(frame) & WS_MAXIMIZE)) {
            AdjustWindowRectEx(&rect, mdi_style(frame), FALSE, MfcWindowGetExStyle(&frame->window));
            position->x = rect.left;
            position->y = rect.top;
            position->cx = rect.right - rect.left;
            position->cy = rect.bottom - rect.top;
        }
    }
    MfcWindowDefault(&frame->window);
}

void __attribute__((thiscall)) MfcMdiChildWindowOnDestroy(MfcFrameWindow *frame) {
    MfcMdiChildWindowUpdateClientEdge((MfcMdiChildWindow *)frame, NULL);
    MfcFrameWindowOnDestroy(frame);
}

// 只回應送給自己的工具提示通知；框架上的工具列由 MDI 框架處理。
BOOL __attribute__((thiscall)) MfcMdiChildWindowOnToolTipText(MfcFrameWindow *frame, UINT id, NMHDR *header,
                                                             LRESULT *result) {
    const MSG *current = MfcWindowGetCurrentMessage();
    if (!current || current->hwnd != frame->window.handle)
        return FALSE;
    return MfcFrameWindowOnToolTipText(frame, id, header, result);
}

// ---- CMDIChildWnd：標題與前置轉譯 ----

// 子框架標題：文件名稱（沒有文件時是框架標題）加上視窗編號「:n」；框架標題同時更新。
void __attribute__((thiscall)) MfcMdiChildWindowOnUpdateFrameTitle(MfcFrameWindow *frame, BOOL add_to_title) {
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame((MfcMdiChildWindow *)frame);
    MFC_ENSURE(mdi);
    frame_table(&mdi->frame)->on_update_frame_title(&mdi->frame, add_to_title);
    if (!(mdi_style(frame) & frame_ws_add_to_title))
        return;
    MfcDocument *document = frame_table(frame)->get_active_document(frame);
    if (!add_to_title)
        return;
    WCHAR text[mdi_title_capacity];
    wcsncpy_s(text, ARRAYSIZE(text), document ? document->title.characters : frame->title.characters, _TRUNCATE);
    if (frame->window_number > 0) {
        WCHAR number[17];
        const int extra = swprintf_s(number, ARRAYSIZE(number), L":%d", frame->window_number);
        const size_t length = wcslen(text);
        if (extra > 0 && length + (size_t)extra < ARRAYSIZE(text))
            memcpy(text + length, number, ((size_t)extra + 1) * sizeof(WCHAR));
    }
    AfxSetWindowText(frame->window.handle, text);
}

// 快速鍵以 MDI 框架為目標視窗，產生的 WM_COMMAND 再由框架路由回作用中的子框架。
BOOL __attribute__((thiscall)) MfcMdiChildWindowPreTranslateMessage(MfcWindow *window, MSG *message) {
    MFC_ENSURE(message);
    if (message->message == WM_LBUTTONDOWN || message->message == WM_NCLBUTTONDOWN)
        AfxCancelModes(message->hwnd);
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    if (message->message < WM_KEYFIRST || message->message > WM_KEYLAST)
        return FALSE;
    MfcFrameWindow *frame = (MfcFrameWindow *)window;
    const HACCEL accelerators = frame_table(frame)->get_default_accelerator(frame);
    if (!accelerators)
        return FALSE;
    MfcMdiFrameWindow *mdi = MfcMdiChildWindowGetMDIFrame((MfcMdiChildWindow *)window);
    return mdi && TranslateAcceleratorW(mdi->frame.window.handle, accelerators, message);
}

// ---- 訊息對應與虛擬表 ----

const MfcMessageMap *WINAPI MfcMdiFrameWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {mfc_idle_update_command_ui, 0, 0, 0, 19, MfcMdiFrameWindowOnIdleUpdateCmdUI},
        {WM_COMMAND, 0xffffffffu, mdi_id_window_arrange, mdi_id_window_arrange, 66, MfcMdiFrameWindowOnUpdateMDIWindowCmd},
        {WM_COMMAND, 0xffffffffu, mdi_id_window_cascade, mdi_id_window_cascade, 66, MfcMdiFrameWindowOnUpdateMDIWindowCmd},
        {WM_COMMAND, 0xffffffffu, mdi_id_window_tile_horz, mdi_id_window_tile_horz, 66,
         MfcMdiFrameWindowOnUpdateMDIWindowCmd},
        {WM_COMMAND, 0xffffffffu, mdi_id_window_tile_vert, mdi_id_window_tile_vert, 66,
         MfcMdiFrameWindowOnUpdateMDIWindowCmd},
        {WM_SIZE, 0, 0, 0, 26, MfcMdiFrameWindowOnSize},
        {WM_COMMAND, 0, mdi_id_window_arrange, mdi_id_window_arrange, 61, MfcMdiFrameWindowOnMDIWindowCmd},
        {WM_COMMAND, 0, mdi_id_window_cascade, mdi_id_window_cascade, 61, MfcMdiFrameWindowOnMDIWindowCmd},
        {WM_COMMAND, 0, mdi_id_window_tile_horz, mdi_id_window_tile_horz, 61, MfcMdiFrameWindowOnMDIWindowCmd},
        {WM_COMMAND, 0, mdi_id_window_tile_vert, mdi_id_window_tile_vert, 61, MfcMdiFrameWindowOnMDIWindowCmd},
        {WM_COMMAND, 0xffffffffu, mdi_id_window_new, mdi_id_window_new, 66, MfcMdiFrameWindowOnUpdateMDIWindowCmd},
        {WM_COMMAND, 0, mdi_id_window_new, mdi_id_window_new, 58, MfcMdiFrameWindowOnWindowNew},
        {WM_DESTROY, 0, 0, 0, 19, MfcMdiFrameWindowOnDestroy},
        {mfc_wm_commandhelp, 0, 0, 0, 14, MfcMdiFrameWindowOnCommandHelp},
        {WM_MENUCHAR, 0, 0, 0, 15, MfcMdiFrameWindowOnMenuChar},
        {0},
    };
    static const MfcMessageMap map = {MfcFrameWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcMdiFrameWindowMessageMap(const void *object) {
    (void)object;
    return MfcMdiFrameWindowThisMessageMap();
}

const MfcMessageMap *WINAPI MfcMdiChildWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_MOUSEACTIVATE, 0, 0, 0, 12, MfcMdiChildWindowOnMouseActivate},
        {WM_NCACTIVATE, 0, 0, 0, 2, MfcMdiChildWindowOnNcActivate},
        {WM_MDIACTIVATE, 0, 0, 0, 32, MfcMdiChildWindowOnMDIActivate},
        {WM_SIZE, 0, 0, 0, 26, MfcMdiChildWindowOnSize},
        {WM_WINDOWPOSCHANGING, 0, 0, 0, 52, MfcMdiChildWindowOnWindowPosChanging},
        {WM_NCCREATE, 0, 0, 0, 13, MfcMdiChildWindowOnNcCreate},
        {WM_CREATE, 0, 0, 0, 13, MfcMdiChildWindowOnCreate},
        {WM_DESTROY, 0, 0, 0, 19, MfcMdiChildWindowOnDestroy},
        {WM_NOTIFY, 0xfdee, 0, 0xffff, 65, MfcMdiChildWindowOnToolTipText},
        {WM_NOTIFY, 0xfdf8, 0, 0xffff, 65, MfcMdiChildWindowOnToolTipText},
        {0},
    };
    static const MfcMessageMap map = {MfcFrameWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcMdiChildWindowMessageMap(const void *object) {
    (void)object;
    return MfcMdiChildWindowThisMessageMap();
}

// 以框架視窗的共用槽為底，再覆寫 MDI 專屬的槽（後出現的初始值生效）。
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcMdiFrameWindowVtable mdi_frame_vtable = {
    .frame = {
        .window = {
            .runtime_class = mdi_frame_runtime_class, .destroy = mdi_delete,
            .message_map = MfcMdiFrameWindowMessageMap, .pre_create = MfcMdiFrameWindowPreCreateWindow,
            MFC_FRAME_WINDOW_METHODS,
            .on_command_message = (MfcCommandMessage)MfcMdiFrameWindowOnCmdMsg,
            .on_command = MfcMdiFrameWindowOnCommand, .pre_translate = MfcMdiFrameWindowPreTranslateMessage,
            .default_proc = MfcMdiFrameWindowDefWindowProc,
        },
        MFC_FRAME_SLOTS, .recalc_layout = MfcFrameWindowRecalcLayout,
        .load_frame = MfcMdiFrameWindowLoadFrame, .get_active_frame = MfcMdiFrameWindowGetActiveFrame,
        .set_menu_bar_visibility = MfcMdiFrameWindowSetMenuBarVisibility,
        .set_menu_bar_state = MfcMdiFrameWindowSetMenuBarState, .on_create_client = MfcMdiFrameWindowOnCreateClient,
        .on_update_frame_title = MfcMdiFrameWindowOnUpdateFrameTitle,
        .on_update_frame_menu = MfcMdiFrameWindowOnUpdateFrameMenu,
        .delay_update_frame_menu = MfcMdiFrameWindowDelayUpdateFrameMenu,
    },
    .create_client = MfcMdiFrameWindowCreateClient, .get_window_menu_popup = MfcMdiFrameWindowGetWindowMenuPopup,
};

static const MfcMdiChildWindowVtable mdi_child_vtable = {
    .frame = {
        .window = {
            .runtime_class = mdi_child_runtime_class, .destroy = mdi_delete,
            .message_map = MfcMdiChildWindowMessageMap, .pre_create = MfcFrameWindowPreCreateWindow,
            MFC_FRAME_WINDOW_METHODS,
            .destroy_window = MfcMdiChildWindowDestroyWindow, .pre_translate = MfcMdiChildWindowPreTranslateMessage,
            .default_proc = MfcMdiChildWindowDefWindowProc,
        },
        MFC_FRAME_SLOTS, .recalc_layout = MfcFrameWindowRecalcLayout,
        .load_frame = MfcMdiChildWindowLoadFrame, .activate_frame = MfcMdiChildWindowActivateFrame,
        .get_tracking_id = MfcMdiChildGetTrackingId, .get_message_bar = MfcMdiChildWindowGetMessageBar,
        .on_update_frame_title = MfcMdiChildWindowOnUpdateFrameTitle,
    },
    .create_child = MfcMdiChildWindowCreate, .on_update_child_menu = MfcMdiChildWindowOnUpdateFrameMenu,
    .is_tabbed_mdi_child = (BOOL (__attribute__((thiscall)) *)(MfcMdiChildWindow *))MfcDefault_zero_0,
};
#pragma GCC diagnostic pop
