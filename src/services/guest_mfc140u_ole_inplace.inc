// ---- 伺服器就地編輯：AfxMergeMenus／AfxUnmergeMenus、COleIPFrameWnd、COleDocIPFrameWnd、COleCntrFrameWnd（x86 MFC 14） ----
// 版面與虛擬表槽位依參考映像核對；行為依 OLE 就地啟用規格與本專案既有 CFrameWnd 實作撰寫。
// 就地框架是伺服器自己的子視窗，貼在容器的視窗裡；容器的框架與文件視窗以 COleCntrFrameWnd 代理，
// 讓伺服器的控制列可以停駐在容器框架上。

typedef struct MfcOleCntrFrameWnd MfcOleCntrFrameWnd;

void MfcDefault_one_8(void);
void MfcDefault_ret_0(void);
void MfcDefault_ret_12(void);

typedef struct MfcOleIPFrameWnd {
    MfcFrameWindow frame;
    BOOL ui_active;
    OLEINPLACEFRAMEINFO frame_info;
    IOleInPlaceFrame *ole_frame;
    IOleInPlaceUIWindow *ole_doc_frame;
    MfcOleCntrFrameWnd *main_frame, *doc_frame;
    HMENU shared_menu;
    OLEMENUGROUPWIDTHS menu_widths;
    HOLEMENU ole_menu;
    RECT position, clip;
    BOOL inside_recalc, preview_mode;
    HMENU help_popup;
    HMENU reserved;
} MfcOleIPFrameWnd;

struct MfcOleCntrFrameWnd {
    MfcFrameWindow frame;
    MfcOleIPFrameWnd *in_place_frame;
};

_Static_assert(sizeof(MfcOleIPFrameWnd) == 408 && offsetof(MfcOleIPFrameWnd, ui_active) == 0x120 &&
                   offsetof(MfcOleIPFrameWnd, ole_frame) == 0x138 && offsetof(MfcOleIPFrameWnd, main_frame) == 0x140 &&
                   offsetof(MfcOleIPFrameWnd, menu_widths) == 0x14c && offsetof(MfcOleIPFrameWnd, position) == 0x168 &&
                   offsetof(MfcOleIPFrameWnd, preview_mode) == 0x18c && offsetof(MfcOleIPFrameWnd, help_popup) == 0x190,
               "x86 COleIPFrameWnd");
_Static_assert(sizeof(MfcOleCntrFrameWnd) == 296 && offsetof(MfcOleCntrFrameWnd, in_place_frame) == 0x120,
               "x86 COleCntrFrameWnd");

typedef struct MfcOleIPFrameWndVtable {
    MfcFrameWindowVtable frame;
    BOOL (MFC_THISCALL *on_create_control_bars)(MfcOleIPFrameWnd *, MfcFrameWindow *, MfcFrameWindow *);
    BOOL (MFC_THISCALL *on_create_control_bars_window)(MfcOleIPFrameWnd *, MfcWindow *, MfcWindow *);
    void (MFC_THISCALL *reposition_frame)(MfcOleIPFrameWnd *, const RECT *, const RECT *);
    LRESULT (MFC_THISCALL *on_set_message_string)(MfcOleIPFrameWnd *, WPARAM, LPARAM);
    BOOL (MFC_THISCALL *build_shared_menu)(MfcOleIPFrameWnd *);
    void (MFC_THISCALL *destroy_shared_menu)(MfcOleIPFrameWnd *);
    HMENU (MFC_THISCALL *get_in_place_menu)(MfcOleIPFrameWnd *);
    void (MFC_THISCALL *on_request_position_change)(MfcOleIPFrameWnd *, const RECT *);
} MfcOleIPFrameWndVtable;

_Static_assert(offsetof(MfcOleIPFrameWndVtable, on_create_control_bars) == 114 * 4 &&
                   offsetof(MfcOleIPFrameWndVtable, on_request_position_change) == 121 * 4,
               "COleIPFrameWnd 虛擬表槽位");

enum {
    ip_repos_query = 1,
    ip_frame_huge = 0x3fffffff,
    ip_wm_recalc_parent = 0x368,
    ip_wm_resize_child = 0x369,
    ip_adjust_outside = 1,
};

static const MfcOleIPFrameWndVtable *ip_frame_table(const MfcOleIPFrameWnd *frame) {
    return (const MfcOleIPFrameWndVtable *)frame->frame.window.vtable;
}

static MfcDocument *ip_frame_document(MfcOleIPFrameWnd *frame) {
    return frame_table(&frame->frame)->get_active_document(&frame->frame);
}

// COleServerDoc 的非虛擬成員（定義在伺服器文件段）。
void MFC_THISCALL MfcOleServerDocRequestPositionChange(MfcOleServerDoc *document, const RECT *rect);

// 就地框架的作用中文件一律是 COleServerDoc；有 ActiveX 文件伺服器時版面由容器的檢視決定。
static MfcCommandTarget *server_doc_object_server(const MfcDocument *document) {
    return ((const MfcOleServerDoc *)document)->doc_object_server;
}

// ---- AfxMergeMenus／AfxUnmergeMenus ----

// 依 OLE 選單群組把來源選單的頂層項目插入共用選單：index 0 放容器群組（檔案、容器、視窗），
// 1 放物件群組（編輯、物件、說明）。來源選單中的分隔線代表換到下一個同側群組，
// 跳過的另一側群組寬度取自 widths；結束時 widths 記錄插入的項目數。
// 要求合併說明選單且容器只有一個說明選單時，伺服器的說明子選單改掛在容器的說明選單底下，
// 標題加上應用程式名稱，並回傳這個子選單供拆除時辨認。
HMENU WINAPI AfxMergeMenus(HMENU shared, HMENU source, LONG *widths, int index, BOOL merge_help) {
    HMENU help_popup = NULL;
    BOOL help_merged = FALSE;
    const int count = GetMenuItemCount(source);
    int position = index == 1 ? widths[0] : 0;
    LONG group = 0;
    for (int item = 0; item < count && index <= 5; ++item) {
        HMENU popup = GetSubMenu(source, item);
        const UINT state = GetMenuState(source, item, MF_BYPOSITION);
        if (!popup && (state & MF_SEPARATOR)) {
            widths[index] = group;
            group = 0;
            if (index < 5)
                position += widths[index + 1];
            index += 2;
            continue;
        }
        HMENU help_target = NULL;
        if (merge_help && index == 5 && widths[5] == 1)
            help_target = GetSubMenu(shared, position);
        WCHAR text[256];
        const int length = GetMenuStringW(source, item, text, ARRAYSIZE(text), MF_BYPOSITION);
        if (popup) {
            if (help_target) {
                MfcString converted = {0};
                const WCHAR *application = mfc_app_text_to_wide(&converted, AfxGetModuleState()->application_name);
                WCHAR title[ARRAYSIZE(text) + 260];
                int used = 0;
                if (application && *application) {
                    lstrcpynW(title, application, 260);
                    used = lstrlenW(title);
                    title[used++] = L' ';
                }
                lstrcpynW(title + used, text, ARRAYSIZE(title) - used);
                AppendMenuW(help_target, MF_POPUP, (UINT_PTR)popup, title);
                mfc_app_text_release(&converted);
                widths[index] = 0;
                ++widths[index - 1];
                help_merged = TRUE;
                help_popup = popup;
            } else if (GetMenuItemCount(popup) != 0) {
                InsertMenuW(shared, position++, (state & 0xff) | MF_BYPOSITION | MF_POPUP, (UINT_PTR)popup, text);
                ++group;
            }
        } else if (length > 0) {
            InsertMenuW(shared, position++, state | MF_BYPOSITION, GetMenuItemID(source, item), text);
            ++group;
        }
    }
    if (!help_merged && index <= 5)
        widths[index] = group;
    return help_popup;
}

// 從共用選單移除來源選單的子選單（只移除參照，不銷毀）。說明子選單掛在容器的說明選單底下時，
// 由後往前先在各子選單內找到並拆下它，之後才比對其餘項目。
void WINAPI AfxUnmergeMenus(HMENU shared, HMENU source, HMENU help_popup) {
    const int source_count = GetMenuItemCount(source);
    for (int item = GetMenuItemCount(shared) - 1; item >= 0; --item) {
        HMENU popup = GetSubMenu(shared, item);
        if (!popup)
            continue;
        if (help_popup) {
            const int count = GetMenuItemCount(popup);
            for (int index = 0; index < count; ++index) {
                if (GetSubMenu(popup, index) == help_popup) {
                    RemoveMenu(popup, index, MF_BYPOSITION);
                    help_popup = NULL;
                    break;
                }
            }
            continue;
        }
        for (int index = 0; index < source_count; ++index) {
            if (GetSubMenu(source, index) == popup) {
                RemoveMenu(shared, item, MF_BYPOSITION);
                break;
            }
        }
    }
}

// ---- COleCntrFrameWnd：容器框架／文件視窗的代理，讓伺服器控制列能停駐在容器上 ----

static const MfcFrameWindowVtable cntr_frame_vtable;

MfcOleCntrFrameWnd *MFC_THISCALL MfcOleCntrFrameWndConstruct(MfcOleCntrFrameWnd *frame, MfcOleIPFrameWnd *in_place) {
    MfcFrameWindowConstruct(&frame->frame);
    frame->frame.window.vtable = &cntr_frame_vtable.window;
    frame->in_place_frame = in_place;
    // 代理框架不屬於本執行緒的框架清單；容器視窗由容器自己管理。
    MfcFrameWindowRemoveFrameWnd(&frame->frame);
    return frame;
}

void MFC_THISCALL MfcOleCntrFrameWndDestruct(MfcOleCntrFrameWnd *frame) {
    frame->frame.window.vtable = &cntr_frame_vtable.window;
    MfcFrameWindowAddFrameWnd(&frame->frame);
    MfcWindowDetach(&frame->frame.window);
    MfcFrameWindowDestruct(&frame->frame);
}

static MfcWindow *MFC_THISCALL cntr_frame_delete(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcOleCntrFrameWndDestruct, sizeof(MfcOleCntrFrameWnd));
}

typedef struct CntrCommandCall {
    MfcOleIPFrameWnd *in_place;
    UINT id;
    int code;
    void *extra;
    MfcCommandHandlerInfo *info;
    BOOL result;
} CntrCommandCall;

static void cntr_command_guarded(void *context) {
    CntrCommandCall *call = context;
    MfcWindow *window = &call->in_place->frame.window;
    call->result = window->vtable->on_command_message(window, call->id, call->code, call->extra, call->info);
}

// 容器控制列的命令交給就地框架處理；路由期間目前框架指向代理本身。
BOOL MFC_THISCALL MfcOleCntrFrameWndOnCmdMsg(MfcOleCntrFrameWnd *frame, UINT id, int code, void *extra,
                                             MfcCommandHandlerInfo *info) {
    MfcPushRoutingFrame push;
    frame_push_routing(&push, &frame->frame.window);
    CntrCommandCall call = {frame->in_place_frame, id, code, extra, info, FALSE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(cntr_command_guarded, &call, &throw_info);
    frame_pop_routing(&push);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

// 版面重算改成重新協商框線空間：代理對應的是容器框架或文件視窗。
void MFC_THISCALL MfcOleCntrFrameWndRecalcLayout(MfcFrameWindow *proxy, BOOL notify) {
    (void)notify;
    MfcOleCntrFrameWnd *frame = (MfcOleCntrFrameWnd *)proxy;
    if (frame->frame.in_recalc_layout)
        return;
    frame->frame.idle_flags &= ~(frame_idle_layout | frame_idle_notify);
    frame->frame.in_recalc_layout = TRUE;
    MfcOleIPFrameWnd *in_place = frame->in_place_frame;
    MfcDocument *document = ip_frame_document(in_place);
    MfcWinThread *thread = AfxGetThread();
    MFC_ENSURE(thread);
    if (document && thread->active_window == &in_place->frame.window) {
        const MfcOleDocumentVtable *methods = OLE_DOC_VTABLE(document);
        if (frame == in_place->main_frame)
            methods->on_resize_border((MfcOleServerDoc *)document, NULL, (IOleInPlaceUIWindow *)in_place->ole_frame,
                                      TRUE);
        if (frame == in_place->doc_frame)
            methods->on_resize_border((MfcOleServerDoc *)document, NULL, in_place->ole_doc_frame, FALSE);
    }
    frame->frame.in_recalc_layout = FALSE;
}

void MFC_THISCALL MfcOleCntrFrameWndOnIdleUpdateCmdUI(MfcOleCntrFrameWnd *frame) {
    if (frame->frame.idle_flags & frame_idle_layout)
        frame_table(&frame->frame)->recalc_layout(&frame->frame, (frame->frame.idle_flags & frame_idle_notify) != 0);
    for (MfcListNode *node = frame->frame.control_bars.head; node; node = node->next) {
        MfcWindow *bar = node->data;
        MfcAfxCallWindowProc(bar, bar->handle, mfc_idle_update_command_ui, TRUE, 0);
    }
}

// ---- COleIPFrameWnd：建構與解構 ----

static const MfcOleIPFrameWndVtable ip_frame_vtable;
static const MfcOleIPFrameWndVtable doc_ip_frame_vtable;

static void ip_frame_initialize(MfcOleIPFrameWnd *frame) {
    frame->ui_active = FALSE;
    memset(&frame->frame_info, 0, sizeof(frame->frame_info));
    frame->frame_info.cb = sizeof(frame->frame_info);
    frame->ole_frame = NULL;
    frame->ole_doc_frame = NULL;
    frame->main_frame = frame->doc_frame = NULL;
    frame->shared_menu = NULL;
    memset(&frame->menu_widths, 0, sizeof(frame->menu_widths));
    frame->ole_menu = NULL;
    SetRectEmpty(&frame->position);
    SetRectEmpty(&frame->clip);
    frame->inside_recalc = FALSE;
    frame->preview_mode = FALSE;
    frame->help_popup = NULL;
}

MfcOleIPFrameWnd *MFC_THISCALL MfcOleIPFrameWndConstruct(MfcOleIPFrameWnd *frame) {
    MfcFrameWindowConstruct(&frame->frame);
    frame->frame.window.vtable = &ip_frame_vtable.frame.window;
    ip_frame_initialize(frame);
    return frame;
}

void MFC_THISCALL MfcOleIPFrameWndDestruct(MfcOleIPFrameWnd *frame) {
    frame->frame.window.vtable = &ip_frame_vtable.frame.window;
    if (frame->main_frame)
        frame->main_frame->frame.window.vtable->destroy(&frame->main_frame->frame.window, 1);
    if (frame->doc_frame)
        frame->doc_frame->frame.window.vtable->destroy(&frame->doc_frame->frame.window, 1);
    if (frame->shared_menu)
        DestroyMenu(frame->shared_menu);
    ole_release(&frame->ole_frame);
    ole_release(&frame->ole_doc_frame);
    MfcFrameWindowDestruct(&frame->frame);
}

static MfcWindow *MFC_THISCALL ip_frame_delete(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcOleIPFrameWndDestruct, sizeof(MfcOleIPFrameWnd));
}

void *__cdecl MfcCOleIPFrameWndCreateObject(void) {
    MfcOleIPFrameWnd *frame = MfcOperatorNew(sizeof(*frame));
    return frame ? MfcOleIPFrameWndConstruct(frame) : NULL;
}

static const MfcRuntimeClass *MFC_THISCALL ip_frame_runtime_class(const MfcWindow *window) {
    (void)window;
    return MfcClassCOleIPFrameWnd();
}

// COleDocIPFrameWnd：ActiveX 文件伺服器用的就地框架，版面與基底相同。
MfcOleIPFrameWnd *MFC_THISCALL MfcOleDocIPFrameWndConstruct(MfcOleIPFrameWnd *frame) {
    MfcOleIPFrameWndConstruct(frame);
    frame->help_popup = NULL;
    frame->frame.window.vtable = &doc_ip_frame_vtable.frame.window;
    return frame;
}

void MFC_THISCALL MfcOleDocIPFrameWndDestruct(MfcOleIPFrameWnd *frame) {
    frame->frame.window.vtable = &doc_ip_frame_vtable.frame.window;
    MfcOleIPFrameWndDestruct(frame);
}

static MfcWindow *MFC_THISCALL doc_ip_frame_delete(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcOleDocIPFrameWndDestruct, sizeof(MfcOleIPFrameWnd));
}

void *__cdecl MfcCOleDocIPFrameWndCreateObject(void) {
    MfcOleIPFrameWnd *frame = MfcOperatorNew(sizeof(*frame));
    return frame ? MfcOleDocIPFrameWndConstruct(frame) : NULL;
}

static const MfcRuntimeClass *MFC_THISCALL doc_ip_frame_runtime_class(const MfcWindow *window) {
    (void)window;
    return MfcClassCOleDocIPFrameWnd();
}

// ---- COleIPFrameWnd：共用選單 ----

HMENU MFC_THISCALL MfcOleIPFrameWndGetInPlaceMenu(MfcOleIPFrameWnd *frame) {
    MfcDocument *document = ip_frame_document(frame);
    return document && document->doc_template ? document->doc_template->in_place_server_menu : NULL;
}

// 容器先插入自己的群組，再把伺服器的就地選單併進物件群組，最後建立 OLE 選單描述元供訊息分派。
static BOOL ip_frame_build_shared_menu(MfcOleIPFrameWnd *frame, BOOL always_merge_help) {
    HMENU in_place = ip_frame_table(frame)->get_in_place_menu(frame);
    frame->shared_menu = CreateMenu();
    if (!frame->shared_menu)
        return FALSE;
    memset(&frame->menu_widths, 0, sizeof(frame->menu_widths));
    if (!frame->ole_frame ||
        frame->ole_frame->lpVtbl->InsertMenus(frame->ole_frame, frame->shared_menu, &frame->menu_widths) != S_OK) {
        DestroyMenu(frame->shared_menu);
        frame->shared_menu = NULL;
        return FALSE;
    }
    if (!in_place)
        return TRUE;
    const BOOL merge_help = always_merge_help || frame->menu_widths.width[5] != 0;
    frame->help_popup = AfxMergeMenus(frame->shared_menu, in_place, frame->menu_widths.width, 1, merge_help);
    frame->ole_menu = OleCreateMenuDescriptor(frame->shared_menu, &frame->menu_widths);
    return frame->ole_menu != NULL;
}

BOOL MFC_THISCALL MfcOleIPFrameWndBuildSharedMenu(MfcOleIPFrameWnd *frame) {
    return ip_frame_build_shared_menu(frame, FALSE);
}

BOOL MFC_THISCALL MfcOleDocIPFrameWndBuildSharedMenu(MfcOleIPFrameWnd *frame) {
    return ip_frame_build_shared_menu(frame, TRUE);
}

// 兩種就地框架共用：拆回伺服器子選單、請容器移除它的群組，再銷毀共用選單與描述元。
void MFC_THISCALL MfcOleIPFrameWndDestroySharedMenu(MfcOleIPFrameWnd *frame) {
    if (!frame->shared_menu)
        return;
    HMENU in_place = ip_frame_table(frame)->get_in_place_menu(frame);
    if (!in_place)
        return;
    AfxUnmergeMenus(frame->shared_menu, in_place, frame->help_popup);
    if (frame->ole_frame)
        frame->ole_frame->lpVtbl->RemoveMenus(frame->ole_frame, frame->shared_menu);
    DestroyMenu(frame->shared_menu);
    frame->shared_menu = NULL;
    if (frame->ole_menu) {
        OleDestroyMenuDescriptor(frame->ole_menu);
        frame->ole_menu = NULL;
    }
    frame->help_popup = NULL;
}

// ---- COleIPFrameWnd：建立、控制列與說明 ----

// 子視窗樣式建立，不在框架清單外另設選單；成功後載入同一資源識別碼的加速鍵。
BOOL MFC_THISCALL MfcOleIPFrameWndLoadFrame(MfcFrameWindow *frame, UINT id, DWORD style, MfcWindow *parent,
                                            MfcCreateContext *context) {
    static const RECT empty = {0, 0, 0, 0};
    frame->help_id = id;
    if (!MfcWindowCreate(&frame->window, NULL, NULL, style, &empty, parent, id, context))
        return FALSE;
    MfcFrameWindowLoadAccelTable(frame, MAKEINTRESOURCEW(id));
    return TRUE;
}

BOOL MFC_THISCALL MfcOleIPFrameWndOnCreateControlBars(MfcOleIPFrameWnd *frame, MfcFrameWindow *main,
                                                      MfcFrameWindow *document) {
    return ip_frame_table(frame)->on_create_control_bars_window(frame, main ? &main->window : NULL,
                                                                document ? &document->window : NULL);
}

int MFC_THISCALL MfcOleIPFrameWndOnCreate(MfcOleIPFrameWnd *frame, CREATESTRUCTW *create) {
    if (MfcFrameWindowOnCreate(&frame->frame, create) < 0)
        return -1;
    MfcWindowModifyExStyle(&frame->frame.window, WS_EX_CLIENTEDGE, 0, 0);
    // 框架建立時排入的「就緒」狀態列訊息不送到容器的狀態列。
    MSG message;
    PeekMessageW(&message, frame->frame.window.handle, frame_wm_set_message_string, frame_wm_set_message_string,
                 PM_REMOVE | PM_NOYIELD);
    return 0;
}

void MFC_THISCALL MfcOleIPFrameWndOnDestroy(MfcOleIPFrameWnd *frame) {
    MfcDocument *document = ip_frame_document(frame);
    if (document) {
        MfcDocumentDisconnectViews(document);
        document->vtable->close(document);
    }
    if (frame->main_frame)
        MfcFrameWindowDestroyDockBars(&frame->main_frame->frame);
    if (frame->doc_frame)
        MfcFrameWindowDestroyDockBars(&frame->doc_frame->frame);
    MfcFrameWindowOnDestroy(&frame->frame);
}

// 控制列可能在自己、容器框架代理或文件視窗代理上，找到擁有者才切換或更新選單勾選。
static MfcFrameWindow *ip_frame_bar_owner(MfcOleIPFrameWnd *frame, UINT id) {
    if (MfcFrameWindowGetControlBar(&frame->frame, id))
        return &frame->frame;
    if (frame->main_frame && MfcFrameWindowGetControlBar(&frame->main_frame->frame, id))
        return &frame->main_frame->frame;
    if (frame->doc_frame && MfcFrameWindowGetControlBar(&frame->doc_frame->frame, id))
        return &frame->doc_frame->frame;
    return NULL;
}

BOOL MFC_THISCALL MfcOleIPFrameWndOnBarCheck(MfcOleIPFrameWnd *frame, UINT id) {
    MfcFrameWindow *owner = ip_frame_bar_owner(frame, id);
    return owner ? MfcFrameWindowOnBarCheck(owner, id) : FALSE;
}

void MFC_THISCALL MfcOleIPFrameWndOnUpdateControlBarMenu(MfcOleIPFrameWnd *frame, MfcCommandUi *ui) {
    MfcFrameWindow *owner = ip_frame_bar_owner(frame, ui->id);
    if (owner)
        MfcFrameWindowOnUpdateControlBarMenu(owner, ui);
    else
        ui->continue_routing = TRUE;
}

static BOOL ip_frame_container_help(MfcOleIPFrameWnd *frame, BOOL enter) {
    if (frame->ole_frame && frame->ole_frame->lpVtbl->ContextSensitiveHelp(frame->ole_frame, enter) != S_OK)
        return FALSE;
    if (frame->ole_doc_frame &&
        frame->ole_doc_frame->lpVtbl->ContextSensitiveHelp(frame->ole_doc_frame, enter) != S_OK)
        return FALSE;
    return TRUE;
}

// Shift+F1：先讓容器進入說明模式，再由伺服器頂層框架執行說明模式迴圈，結束後通知容器離開。
void MFC_THISCALL MfcOleIPFrameWndOnContextHelp(MfcOleIPFrameWnd *frame) {
    if (frame->frame.help_mode == frame_help_active || !MfcFrameWindowCanEnterHelpMode(&frame->frame))
        return;
    const BOOL previous = frame->frame.help_mode;
    frame->frame.help_mode = frame_help_active;
    if (!ip_frame_container_help(frame, TRUE)) {
        frame->frame.help_mode = frame_help_inactive;
        return;
    }
    frame->frame.help_mode = previous;
    MfcFrameWindow *top = frame_top_level(&frame->frame);
    if (top != &frame->frame)
        top->help_mode = frame_help_active;
    MfcFrameWindowOnContextHelp(&frame->frame);
    if (top != &frame->frame)
        top->help_mode = frame->frame.help_mode;
    if (frame->frame.help_mode == frame_help_inactive)
        ip_frame_container_help(frame, FALSE);
}

// ---- COleIPFrameWnd：版面 ----

static MfcWindow *ip_frame_view(const MfcOleIPFrameWnd *frame) {
    HWND view = GetDlgItem(frame->frame.window.handle, frame_id_pane_first);
    return view ? MfcWindowFromHandle(view) : NULL;
}

// 把框架放在容器指定的物件位置上：先量出控制列需要的框線，讓檢視的工作區恰好等於物件位置，
// 再裁到容器的裁切矩形；控制列以框架座標重新排列。
static void ip_frame_recalc(MfcOleIPFrameWnd *frame, UINT view_adjust, UINT frame_adjust) {
    MfcWindow *window = &frame->frame.window;
    HWND parent_handle = GetParent(window->handle);
    MfcWindow *parent = parent_handle ? MfcWindowFromHandle(parent_handle) : NULL;
    RECT used = {0, 0, 0, 0};
    RECT huge = {0, 0, ip_frame_huge, ip_frame_huge};
    MfcWindowRepositionBars(window, 0, 0xffff, frame_id_pane_first, ip_repos_query, &used, &huge, TRUE);
    RECT rect = frame->position;
    rect.left -= used.left;
    rect.top -= used.top;
    rect.right += huge.right - used.right;
    rect.bottom += huge.bottom - used.bottom;
    MfcWindow *view = ip_frame_view(frame);
    if (view) {
        RECT position = frame->position;
        view->vtable->calc_window_rect(view, &position, view_adjust);
        rect.left += position.left - frame->position.left;
        rect.top += position.top - frame->position.top;
        rect.right += position.right - frame->position.right;
        rect.bottom += position.bottom - frame->position.bottom;
    }
    window->vtable->calc_window_rect(window, &rect, frame_adjust);
    RECT visible;
    IntersectRect(&visible, &rect, &frame->clip);
    MfcRepositionWindow(NULL, window->handle, &visible);
    if (parent)
        MfcWindowClientToScreenRect(parent, &rect);
    MfcWindowScreenToClientRect(window, &rect);
    MfcWindowRepositionBars(window, 0, 0xffff, frame_id_pane_first, 0, NULL, &rect, TRUE);
}

void MFC_THISCALL MfcOleIPFrameWndRecalcLayout(MfcFrameWindow *window_frame, BOOL notify) {
    (void)notify;
    MfcOleIPFrameWnd *frame = (MfcOleIPFrameWnd *)window_frame;
    MfcDocument *document = ip_frame_document(frame);
    const UINT frame_adjust = document && server_doc_object_server(document) ? 1 : 0;
    ip_frame_recalc(frame, ip_adjust_outside, frame_adjust);
}

// ActiveX 文件伺服器佔滿容器的檢視區，不另加檢視框線；一般就地編輯則加上框線。
void MFC_THISCALL MfcOleDocIPFrameWndRecalcLayout(MfcFrameWindow *window_frame, BOOL notify) {
    (void)notify;
    MfcOleIPFrameWnd *frame = (MfcOleIPFrameWnd *)window_frame;
    MfcDocument *document = ip_frame_document(frame);
    const UINT adjust = document && server_doc_object_server(document) ? 0 : 1;
    ip_frame_recalc(frame, adjust, adjust);
}

void MFC_THISCALL MfcOleIPFrameWndRepositionFrame(MfcOleIPFrameWnd *frame, const RECT *position, const RECT *clip) {
    if (frame->inside_recalc)
        return;
    frame->inside_recalc = TRUE;
    frame->position = *position;
    frame->clip = *clip;
    frame_table(&frame->frame)->recalc_layout(&frame->frame, TRUE);
    frame->inside_recalc = FALSE;
}

LRESULT MFC_THISCALL MfcOleIPFrameWndOnRecalcParent(MfcOleIPFrameWnd *frame, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    const RECT position = frame->position, clip = frame->clip;
    ip_frame_table(frame)->reposition_frame(frame, &position, &clip);
    if (lparam)
        *(RECT *)lparam = frame->position;
    return TRUE;
}

// 兩種就地框架共用：ActiveX 文件伺服器的位置由容器決定，不轉送要求。
void MFC_THISCALL MfcOleIPFrameWndOnRequestPositionChange(MfcOleIPFrameWnd *frame, const RECT *rect) {
    MfcDocument *document = ip_frame_document(frame);
    MFC_ENSURE(document);
    if (!server_doc_object_server(document))
        MfcOleServerDocRequestPositionChange((MfcOleServerDoc *)document, rect);
}

// 子視窗（例如尺寸調整列）要求新大小：換成容器座標的物件位置後請容器重新配置。
LRESULT MFC_THISCALL MfcOleIPFrameWndOnResizeChild(MfcOleIPFrameWnd *frame, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    if (!ip_frame_document(frame) || !lparam)
        return 0;
    RECT rect = *(const RECT *)lparam;
    MfcWindowClientToScreenRect(&frame->frame.window, &rect);
    HWND parent_handle = GetParent(frame->frame.window.handle);
    MfcWindow *parent = parent_handle ? MfcWindowFromHandle(parent_handle) : NULL;
    if (parent)
        MfcWindowScreenToClientRect(parent, &rect);
    MfcWindow *view = ip_frame_view(frame);
    if (view) {
        RECT position = frame->position;
        view->vtable->calc_window_rect(view, &position, ip_adjust_outside);
        rect.left += frame->position.left - position.left;
        rect.top += frame->position.top - position.top;
        rect.right += frame->position.right - position.right;
        rect.bottom += frame->position.bottom - position.bottom;
    }
    ip_frame_table(frame)->on_request_position_change(frame, &rect);
    return 0;
}

// ---- COleIPFrameWnd：訊息 ----

// 狀態列文字送到容器框架的狀態列。
LRESULT MFC_THISCALL MfcOleIPFrameWndOnSetMessageString(MfcOleIPFrameWnd *frame, WPARAM wparam, LPARAM lparam) {
    if (frame->ole_frame) {
        MfcString text;
        MfcStringInit(&text);
        const WCHAR *message = (const WCHAR *)lparam;
        if (!message && wparam) {
            frame_table(&frame->frame)->get_message_string(&frame->frame, (UINT)wparam, &text);
            message = document_text(&text);
        } else if (!message) {
            message = L"";
        }
        frame->ole_frame->lpVtbl->SetStatusText(frame->ole_frame, message);
        MfcStringDestroy(&text);
    }
    const UINT previous = frame->frame.last_message_id;
    frame->frame.last_message_id = frame->frame.tracking_id = (UINT)wparam;
    return previous;
}

static LRESULT MFC_THISCALL ip_frame_set_message_string_message(MfcOleIPFrameWnd *frame, WPARAM wparam,
                                                                LPARAM lparam) {
    return ip_frame_table(frame)->on_set_message_string(frame, wparam, lparam);
}

// 移動或縮放期間確保閒置處理會執行，讓控制列狀態跟上。
void MFC_THISCALL MfcOleIPFrameWndOnWindowPosChanging(MfcOleIPFrameWnd *frame, WINDOWPOS *position) {
    (void)position;
    MSG message;
    if (!PeekMessageW(&message, NULL, frame_wm_kick_idle, frame_wm_kick_idle, PM_NOREMOVE))
        PostThreadMessageW(GetCurrentThreadId(), frame_wm_kick_idle, 0, 0);
    MfcWindowDefault(&frame->frame.window);
}

void MFC_THISCALL MfcOleIPFrameWndOnIdleUpdateCmdUI(MfcOleIPFrameWnd *frame) {
    MfcFrameWindowOnIdleUpdateCmdUI(&frame->frame);
    if (frame->main_frame)
        MfcOleCntrFrameWndOnIdleUpdateCmdUI(frame->main_frame);
    if (frame->doc_frame)
        MfcOleCntrFrameWndOnIdleUpdateCmdUI(frame->doc_frame);
}

// 伺服器自己的加速鍵優先；屬於伺服器加速鍵表的按鍵不再交給容器，其餘按鍵交給容器翻譯。
BOOL MFC_THISCALL MfcOleIPFrameWndPreTranslateMessage(MfcWindow *window, MSG *message) {
    MfcOleIPFrameWnd *frame = (MfcOleIPFrameWnd *)window;
    if (MfcFrameWindowPreTranslateMessage(window, message))
        return TRUE;
    if (message->message < WM_KEYFIRST || message->message > WM_KEYLAST)
        return FALSE;
    HACCEL accelerators = frame_table(&frame->frame)->get_default_accelerator(&frame->frame);
    if (accelerators && IsAccelerator(accelerators, CopyAcceleratorTableW(accelerators, NULL, 0), message, NULL))
        return TRUE;
    if (!frame->ole_frame)
        return FALSE;
    OLEINPLACEFRAMEINFO info = frame->frame_info;
    return OleTranslateAccelerator(frame->ole_frame, &info, message) == S_OK;
}

// ---- 訊息對應與虛擬表 ----

const MfcMessageMap *WINAPI MfcOleIPFrameWndThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_SIZE, 0, 0, 0, 26, MfcDefault_ret_12},  // 就地框架的大小由容器決定，WM_SIZE 不重排
        {ip_wm_recalc_parent, 0, 0, 0, 14, MfcOleIPFrameWndOnRecalcParent},
        {mfc_idle_update_command_ui, 0, 0, 0, 19, MfcOleIPFrameWndOnIdleUpdateCmdUI},
        {WM_WINDOWPOSCHANGING, 0, 0, 0, 52, MfcOleIPFrameWndOnWindowPosChanging},
        {WM_CREATE, 0, 0, 0, 13, MfcOleIPFrameWndOnCreate},
        {WM_DESTROY, 0, 0, 0, 19, MfcOleIPFrameWndOnDestroy},
        {ip_wm_resize_child, 0, 0, 0, 14, MfcOleIPFrameWndOnResizeChild},
        {frame_wm_set_message_string, 0, 0, 0, 14, ip_frame_set_message_string_message},
        {WM_COMMAND, 0xffffffffu, 0xe801, 0xe801, 66, MfcOleIPFrameWndOnUpdateControlBarMenu},
        {WM_COMMAND, 0, 0xe801, 0xe801, 61, MfcOleIPFrameWndOnBarCheck},
        {WM_COMMAND, 0xffffffffu, 0xe800, 0xe800, 66, MfcOleIPFrameWndOnUpdateControlBarMenu},
        {WM_COMMAND, 0, 0xe800, 0xe800, 61, MfcOleIPFrameWndOnBarCheck},
        {0},
    };
    static const MfcMessageMap map = {MfcFrameWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL ip_frame_message_map(const void *object) {
    (void)object;
    return MfcOleIPFrameWndThisMessageMap();
}

const MfcMessageMap *WINAPI MfcOleDocIPFrameWndThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {{0}};
    static const MfcMessageMap map = {MfcOleIPFrameWndThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL doc_ip_frame_message_map(const void *object) {
    (void)object;
    return MfcOleDocIPFrameWndThisMessageMap();
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcFrameWindowVtable cntr_frame_vtable = {
    .window = {
        .runtime_class = MfcFrameWindowGetRuntimeClass, .destroy = cntr_frame_delete,
        .message_map = MfcFrameWindowMessageMap, .pre_create = MfcFrameWindowPreCreateWindow,
        MFC_FRAME_WINDOW_METHODS,
        .on_command_message = (MfcCommandMessage)MfcOleCntrFrameWndOnCmdMsg,
        .post_nc_destroy = (MfcWindowAction)MfcDefault_ret_0,  // 代理物件由就地框架刪除
    },
    MFC_FRAME_SLOTS, .recalc_layout = MfcOleCntrFrameWndRecalcLayout,
};

#define MFC_OLE_IP_FRAME_SLOTS                                                                                         \
    .on_create_control_bars = MfcOleIPFrameWndOnCreateControlBars,                                                    \
    .on_create_control_bars_window = (void *)MfcDefault_one_8,                                                        \
    .reposition_frame = MfcOleIPFrameWndRepositionFrame, .on_set_message_string = MfcOleIPFrameWndOnSetMessageString, \
    .build_shared_menu = MfcOleIPFrameWndBuildSharedMenu, .destroy_shared_menu = MfcOleIPFrameWndDestroySharedMenu,   \
    .get_in_place_menu = MfcOleIPFrameWndGetInPlaceMenu,                                                              \
    .on_request_position_change = MfcOleIPFrameWndOnRequestPositionChange

static const MfcOleIPFrameWndVtable ip_frame_vtable = {
    .frame = {
        .window = {
            .runtime_class = ip_frame_runtime_class, .destroy = ip_frame_delete,
            .message_map = ip_frame_message_map, .pre_create = MfcFrameWindowPreCreateWindow,
            MFC_FRAME_WINDOW_METHODS,
            .pre_translate = MfcOleIPFrameWndPreTranslateMessage,
        },
        MFC_FRAME_SLOTS, .recalc_layout = MfcOleIPFrameWndRecalcLayout, .load_frame = MfcOleIPFrameWndLoadFrame,
    },
    MFC_OLE_IP_FRAME_SLOTS,
};

static const MfcOleIPFrameWndVtable doc_ip_frame_vtable = {
    .frame = {
        .window = {
            .runtime_class = doc_ip_frame_runtime_class, .destroy = doc_ip_frame_delete,
            .message_map = doc_ip_frame_message_map, .pre_create = MfcFrameWindowPreCreateWindow,
            MFC_FRAME_WINDOW_METHODS,
            .pre_translate = MfcOleIPFrameWndPreTranslateMessage,
        },
        MFC_FRAME_SLOTS, .recalc_layout = MfcOleDocIPFrameWndRecalcLayout, .load_frame = MfcOleIPFrameWndLoadFrame,
    },
    MFC_OLE_IP_FRAME_SLOTS, .build_shared_menu = MfcOleDocIPFrameWndBuildSharedMenu,
};
#pragma GCC diagnostic pop
