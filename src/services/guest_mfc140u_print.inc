// ---- 列印與預覽列印：CPrintInfo、CPrintPreviewState、CView 的列印流程、CPreviewView 與 CDialogBar ----
// 預覽工具列（0x7803）、列印中對話方塊（0x7802）、放大鏡游標與頁碼字串由 mfc140u 自帶的標準資源提供。
// 列印到印表機走 GDI 的 StartDoc／StartPage／EndPage；預覽以 CPreviewDC 把列印檢視的輸出縮放到螢幕。

enum {
    print_idd_printing = 0x7802, print_idd_preview_bar = 0x7803, print_help_setup = 0x7009,
    print_cursor_magnify = 0x7902, print_idw_preview_bar = 0xe802, print_id_pane_first = 0xe900,
    print_id_file_print = 0xe107, print_id_file_print_direct = 0xe108,
    print_id_preview_close = 0xe300, print_id_preview_numpage = 0xe301, print_id_preview_next = 0xe302,
    print_id_preview_prev = 0xe303, print_id_preview_print = 0xe304, print_id_preview_zoom_in = 0xe305,
    print_id_preview_zoom_out = 0xe306,
    print_ids_one_page = 0xf041, print_ids_two_page = 0xf042, print_ids_page_number = 0xf043,
    print_ids_page_desc = 0xf044, print_ids_default_ext = 0xf045, print_ids_default_file = 0xf046,
    print_ids_filter = 0xf047, print_ids_caption = 0xf048,
    print_idp_failed_start = 0xf106, print_idp_command_failure = 0xf109,
    print_item_document = 201, print_item_printer = 202, print_item_port = 203, print_item_page = 204,
    print_flag_may_bother_user = 1, print_flag_prompt_user = 2, print_shell_print_to = 3,
    print_initial_flags = PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION,
    print_unknown_last_page = 0xffff, print_text_size = 80,
    print_reg_commctls_new = 0xfc000,
    preview_margin = 8, preview_shadow = 3, preview_line_divisor = 10,
    preview_zoom_out = 0, preview_zoom_middle = 1, preview_zoom_in = 2,
    preview_bar_style = 0x2000 | 0x0800,
    preview_view_style = WS_CHILD | WS_VISIBLE | WS_BORDER,
    // COleIPFrameWnd：容器框架的 IOleInPlaceFrame／UIWindow、主框架與文件框架視窗、預覽模式旗標。
    ip_frame_ole_frame = 0x138, ip_frame_ole_doc_frame = 0x13c, ip_frame_main_frame = 0x140,
    ip_frame_doc_frame = 0x144, ip_frame_preview_mode = 0x18c,
    // COleServerDoc 的虛擬槽：OnDocWindowActivate 與 OnResizeBorder。
    server_doc_window_activate_slot = 94, server_doc_resize_border_slot = 101,
    in_place_ui_get_border_slot = 5,
};

// CPreviewView::PAGE_INFO（x86 0x28）：頁框在螢幕上的位置、未縮放大小、目前與縮小檢視的縮放比例（分子、分母）。
typedef struct MfcPreviewPageInfo {
    RECT screen;
    SIZE unscaled, scale_ratio, zoom_out_ratio;
} MfcPreviewPageInfo;

// CDialogBar（x86 0xd8）：以對話方塊範本建立的控制列。
typedef struct MfcDialogBar {
    MfcControlBar bar;
    SIZE default_size;
    MfcOccDialogInfo *occ_info;
    LPCWSTR template_name;
} MfcDialogBar;

typedef struct MfcDialogBarVtable {
    MfcControlBarVtable bar;
    BOOL (MFC_THISCALL *create_id)(MfcDialogBar *, MfcWindow *, UINT, UINT, UINT);
    BOOL (MFC_THISCALL *create)(MfcDialogBar *, MfcWindow *, LPCWSTR, UINT, UINT);
} MfcDialogBarVtable;

// CPreviewView（x86 0x168）：原檢視、列印檢視、預覽 DC 與印表機 DC、工具列、兩頁的頁面資訊與縮放狀態。
typedef struct MfcPreviewView {
    MfcScrollView scroll;
    MfcView *orig_view, *print_view;
    MfcPreviewDC *preview_dc;
    MfcDC print_dc;
    IUnknown *in_place_ui_window;
    MfcPrintPreviewState *state;
    MfcDialogBar *toolbar;
    MfcPreviewPageInfo *page_info;
    MfcPreviewPageInfo page_info_array[2];
    BOOL page_number_displayed;
    UINT zoom_out_pages, zoom_state, max_pages, current_page, pages;
    int second_page_offset;
    HCURSOR magnify_cursor;
    SIZE printer_ppi;
    POINT center_point;
    MfcPrintInfo *preview_info;
} MfcPreviewView;

typedef struct MfcPreviewViewVtable {
    MfcScrollViewVtable scroll;
    SIZE *(MFC_THISCALL *calc_scale_ratio)(MfcPreviewView *, SIZE *, SIZE, SIZE);
    void (MFC_THISCALL *position_page)(MfcPreviewView *, UINT);
    void (MFC_THISCALL *on_display_page_number)(MfcPreviewView *, UINT, UINT);
} MfcPreviewViewVtable;

_Static_assert(sizeof(MfcPreviewPageInfo) == 0x28 && offsetof(MfcPreviewPageInfo, zoom_out_ratio) == 0x20,
               "x86 CPreviewView::PAGE_INFO");
_Static_assert(sizeof(MfcDialogBar) == 0xd8 && offsetof(MfcDialogBar, default_size) == 0xc8 &&
               offsetof(MfcDialogBar, template_name) == 0xd4, "x86 CDialogBar");
_Static_assert(sizeof(MfcControlBarVtable) == 107 * 4 && offsetof(MfcDialogBarVtable, create) == 108 * 4,
               "x86 CDialogBar vtable");
_Static_assert(sizeof(MfcPreviewView) == 0x168 && offsetof(MfcPreviewView, print_view) == preview_print_view_offset &&
               offsetof(MfcPreviewView, print_dc) == 0xc4 && offsetof(MfcPreviewView, state) == preview_state_offset &&
               offsetof(MfcPreviewView, page_info_array) == 0xe4 && offsetof(MfcPreviewView, page_number_displayed) == 0x134 &&
               offsetof(MfcPreviewView, zoom_state) == 0x13c && offsetof(MfcPreviewView, magnify_cursor) == 0x150 &&
               offsetof(MfcPreviewView, center_point) == 0x15c && offsetof(MfcPreviewView, preview_info) == 0x164,
               "x86 CPreviewView");
_Static_assert(offsetof(MfcPreviewViewVtable, calc_scale_ratio) == 112 * 4 &&
               offsetof(MfcPreviewViewVtable, on_display_page_number) == 114 * 4, "x86 CPreviewView vtable");
_Static_assert(offsetof(MfcAuxData, pixels_x) == 0x18 && offsetof(MfcWinApp, command_info) == 0x94 &&
               offsetof(MfcWinApp, preview_pages) == 0x9c && offsetof(MfcCommandLineInfo, command) == 0x14 &&
               offsetof(MfcCommandLineInfo, printer_name) == 0x1c && sizeof(MfcCreateContext) == 0x14,
               "x86 printing state");

MfcPreviewView *MFC_THISCALL MfcPreviewViewConstruct(MfcPreviewView *view);
void MFC_THISCALL MfcPreviewViewOnPreviewClose(MfcPreviewView *view);
BOOL MFC_THISCALL MfcPreviewViewSetPrintView(MfcPreviewView *view, MfcView *print_view);
MfcDialogBar *MFC_THISCALL MfcDialogBarConstruct(MfcDialogBar *bar);

static PRINTDLGW *print_dialog_data(const MfcPrintInfo *info) { return ((MfcPrintDialog *)info->dialog)->pd; }

static const MfcPreviewViewVtable *preview_methods(const MfcPreviewView *view) {
    return (const MfcPreviewViewVtable *)view->scroll.view.window.vtable;
}

static const MfcDialogBarVtable *dialog_bar_methods(const MfcDialogBar *bar) {
    return (const MfcDialogBarVtable *)bar->bar.window.vtable;
}

static MfcWindow *preview_window(MfcPreviewView *view) { return &view->scroll.view.window; }

static PRINTDLGW *preview_print_data(const MfcPreviewView *view) { return print_dialog_data(view->preview_info); }

// 檢視所在的框架；不在框架內時退回目前執行緒的主視窗（AfxGetMainWnd）。
static MfcFrameWindow *print_frame_of(MfcView *view) {
    MfcFrameWindow *frame = AfxDynamicDownCast(MfcClassCFrameWnd(), MfcWindowGetParentFrame(&view->window));
    return frame ? frame : (MfcFrameWindow *)view_main_window();
}

static void print_assign(MfcString *string, const MfcString *source) {
    string_set(string, source->characters, string_data(source)->length, string_wide);
}

static void print_delete_object(void *object) {
    if (object)
        ((MfcWindow *)object)->vtable->destroy(object, 1);
}

// CDC::SelectObject（CGdiObject 版）：屬性 DC 與輸出 DC 不同時兩者都選入，回傳輸出 DC 原本的物件。
static HGDIOBJ print_select_object(MfcDC *dc, HGDIOBJ object) {
    HGDIOBJ old = NULL;
    if (dc->handle && dc->handle != dc->attribute)
        old = SelectObject(dc->handle, object);
    if (dc->attribute)
        old = SelectObject(dc->attribute, object);
    return old;
}

static void server_doc_window_activate(void *document, BOOL activate) {
    ((void (MFC_THISCALL *)(void *, BOOL))virtual_slot(document, server_doc_window_activate_slot))(document, activate);
}

// ---- CPrintInfo、CPrintPreviewState、PAGE_INFO ----

MfcPrintInfo *MFC_THISCALL MfcPrintInfoConstruct(MfcPrintInfo *info) {
    MfcStringInit(&info->page_desc);
    SetRectEmpty(&info->draw);
    info->dialog = MfcPrintDialogConstruct(mfc_allocate(sizeof(MfcPrintDialog)), FALSE, print_initial_flags, NULL);
    PRINTDLGW *data = print_dialog_data(info);
    data->nMinPage = 1;
    data->nMaxPage = print_unknown_last_page;
    info->job_number = (UINT)-1;
    info->current_page = 1;
    info->continue_printing = TRUE;
    info->user_data = NULL;
    info->preview = info->direct = info->doc_object = FALSE;
    info->flags = 0;
    info->offset_page = 0;
    info->preview_pages = 0;
    return info;
}

// 印表機 DC 由 CPrintInfo 擁有：解構時刪除，再刪除列印對話方塊。
void MFC_THISCALL MfcPrintInfoDestruct(MfcPrintInfo *info) {
    MfcPrintDialog *dialog = info->dialog;
    if (dialog && dialog->pd->hDC) {
        DeleteDC(dialog->pd->hDC);
        dialog->pd->hDC = NULL;
    }
    print_delete_object(dialog);
    MfcStringDestroy(&info->page_desc);
}

static BOOL CALLBACK print_preview_close_proc(MfcFrameWindow *frame) {
    MfcWindow *pane = MfcWindowFromHandle(GetDlgItem(frame->window.handle, print_id_pane_first));
    if (pane)
        MfcPreviewViewOnPreviewClose((MfcPreviewView *)pane);
    return FALSE;
}

// 預覽期間主窗格為 AFX_IDW_PANE_FIRST、只保留狀態列，框架關閉時改為關閉預覽。
MfcPrintPreviewState *MFC_THISCALL MfcPrintPreviewStateConstruct(MfcPrintPreviewState *state) {
    state->main_pane = print_id_pane_first;
    state->menu = NULL;
    state->control_bar_states = 1u << (0xe801 - 0xe800);
    state->view_active_old = NULL;
    state->close_proc = (void (CALLBACK *)(MfcFrameWindow *))(void *)print_preview_close_proc;
    state->accelerators = NULL;
    return state;
}

MfcPreviewPageInfo *MFC_THISCALL MfcPreviewPageInfoConstruct(MfcPreviewPageInfo *info) {
    mfc_zero(info, sizeof(*info));
    return info;
}

// ---- CView：列印準備與預覽 ----

// 確定頁碼範圍與印表機 DC：一般列印詢問使用者；預覽、直接列印或 DocObject 先用預設印表機。
BOOL MFC_THISCALL MfcViewDoPreparePrinting(MfcView *view, MfcPrintInfo *info) {
    (void)view;
    PRINTDLGW *data = print_dialog_data(info);
    if (data->nMinPage > data->nMaxPage)
        data->nMaxPage = data->nMinPage;
    MfcWinApp *app = current_app();
    if (!info->preview && !info->direct && (!info->doc_object || (info->flags & print_flag_prompt_user))) {
        data->nFromPage = data->nMinPage;
        data->nToPage = data->nMaxPage;
        if (MfcAppDoPrintDialog(app, info->dialog) != IDOK)
            return FALSE;
    } else {
        if (!data->hDC) {
            if (!MfcAppGetPrinterDeviceDefaults(app, data) &&
                (!info->doc_object || (info->flags & print_flag_may_bother_user)) &&
                MfcAppDoPrintDialog(app, info->dialog) != IDOK)
                return FALSE;
            if (!data->hDC && !MfcPrintDialogCreatePrinterDC(info->dialog))
                return FALSE;
        }
        data->nFromPage = data->nMinPage;
        data->nToPage = data->nMaxPage;
    }
    if (!data->hDC)
        return FALSE;
    info->preview_pages = app->preview_pages;
    if (!string_load_resource(&info->page_desc, print_ids_page_desc))
        AfxThrowInvalidArgException();
    return TRUE;
}

static BOOL dialog_bar_create(MfcDialogBar *bar, MfcWindow *parent, UINT resource) {
    return bar && dialog_bar_methods(bar)->create(bar, parent, MAKEINTRESOURCEW(resource), preview_bar_style,
                                                  print_idw_preview_bar);
}

// OLE 就地編輯：工具列放在容器的文件框架（沒有時用主框架），並依容器 UI 視窗的邊框重新配置伺服器邊界。
static BOOL preview_create_in_place_bar(MfcView *view, MfcPreviewView *preview, UINT resource, BYTE *ip) {
    void *document = AfxDynamicDownCast(MfcClassCOleServerDoc(), view->document);
    if (!document)
        return FALSE;
    MfcFrameWindow *doc_frame = *(MfcFrameWindow **)(ip + ip_frame_doc_frame);
    MfcFrameWindow *main_frame = *(MfcFrameWindow **)(ip + ip_frame_main_frame);
    MfcFrameWindow *container = doc_frame ? doc_frame : main_frame;
    server_doc_window_activate(document, FALSE);
    if (!container || !dialog_bar_create(preview->toolbar, &container->window, resource))
        return FALSE;
    preview->toolbar->bar.auto_delete = TRUE;
    preview->toolbar->bar.in_place_owner = (MfcWindow *)ip;
    static const GUID in_place_ui_window = {0x00000115, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
    RECT border = {0, 0, 0, 0};
    IUnknown *ui = NULL;
    BOOL frame = FALSE;
    IUnknown *ole_doc_frame = *(IUnknown **)(ip + ip_frame_ole_doc_frame);
    IUnknown *ole_frame = *(IUnknown **)(ip + ip_frame_ole_frame);
    if (!doc_frame || !ole_doc_frame ||
        FAILED(ole_doc_frame->lpVtbl->QueryInterface(ole_doc_frame, &in_place_ui_window, (void **)&ui))) {
        if (main_frame && ole_frame)
            ole_frame->lpVtbl->QueryInterface(ole_frame, &in_place_ui_window, (void **)&ui);
        frame = TRUE;
    }
    if (ui) {
        ((HRESULT (STDMETHODCALLTYPE *)(IUnknown *, RECT *))virtual_slot(ui, in_place_ui_get_border_slot))(ui, &border);
        ((void (MFC_THISCALL *)(void *, const RECT *, IUnknown *, BOOL))virtual_slot(
            document, server_doc_resize_border_slot))(document, &border, ui, frame);
    }
    *(BOOL *)(ip + ip_frame_preview_mode) = TRUE;
    if (ui)
        ui->lpVtbl->Release(ui);
    return TRUE;
}

// 建立預覽檢視取代主窗格：框架進入預覽模式、建立工具列與檢視，再由列印檢視準備第一頁。
BOOL MFC_THISCALL MfcViewDoPrintPreview(MfcView *view, UINT resource, MfcView *print_view,
                                        const MfcRuntimeClass *preview_class, MfcPrintPreviewState *state) {
    MfcFrameWindow *parent = print_frame_of(view);
    MFC_ENSURE(parent);
    MfcCreateContext context;
    mfc_zero(&context, sizeof(context));
    context.current_frame = parent;
    context.current_document = view->document;
    context.last_view = view;
    MfcPreviewView *preview = MfcRuntimeClassCreateObject(preview_class);
    if (!preview)
        return FALSE;
    preview->state = state;
    const MfcFrameWindowVtable *frame_methods = frame_table(parent);
    frame_methods->on_set_preview_mode(parent, TRUE, state);
    void *block = MfcOperatorNew(sizeof(MfcDialogBar));
    preview->toolbar = block ? MfcDialogBarConstruct(block) : NULL;
    BYTE *ip = AfxDynamicDownCast(MfcClassCOleIPFrameWnd(), frame_methods->get_active_frame(parent));
    BOOL created;
    if (ip) {
        created = preview_create_in_place_bar(view, preview, resource, ip);
    } else {
        created = dialog_bar_create(preview->toolbar, &parent->window, resource);
        if (created)
            preview->toolbar->bar.auto_delete = TRUE;
    }
    if (!created) {
        frame_methods->on_set_preview_mode(parent, FALSE, state);
        print_delete_object(preview->toolbar);
        preview->toolbar = NULL;
        preview->state = NULL;
        print_delete_object(preview);
        return FALSE;
    }
    const RECT empty = {0, 0, 0, 0};
    MfcWindow *window = preview_window(preview);
    if (!window->vtable->create(window, NULL, NULL, preview_view_style, &empty, &parent->window, print_id_pane_first,
                                &context)) {
        frame_methods->on_set_preview_mode(parent, FALSE, state);
        preview->state = NULL;
        print_delete_object(preview);
        return FALSE;
    }
    state->view_active_old = parent->active_view;
    MfcView *active = frame_methods->get_active_frame(parent)->active_view;
    if (active)
        view_methods(active)->on_activate_view(active, FALSE, active, active);
    if (!MfcPreviewViewSetPrintView(preview, print_view)) {
        MfcPreviewViewOnPreviewClose(preview);
        return TRUE;
    }
    MfcFrameWindowSetActiveView(parent, &preview->scroll.view, TRUE);
    SendMessageW(preview->toolbar->bar.window.handle, bar_wm_idle_update_cmd_ui, TRUE, 0);
    frame_methods->recalc_layout(parent, TRUE);
    UpdateWindow(parent->window.handle);
    return TRUE;
}

typedef struct PrintPreviewCall {
    MfcView *view;
    MfcPrintPreviewState *state;
    BOOL result;
} PrintPreviewCall;

static void print_preview_body(void *context) {
    PrintPreviewCall *call = context;
    call->result = MfcViewDoPrintPreview(call->view, print_idd_preview_bar, call->view, MfcClassCPreviewView(),
                                         call->state);
}

// ID_FILE_PRINT_PREVIEW：預覽狀態成功時由預覽檢視擁有，失敗或例外時在這裡釋放。
void MFC_THISCALL MfcViewOnFilePrintPreview(MfcView *view) {
    void *block = MfcOperatorNew(sizeof(MfcPrintPreviewState));
    PrintPreviewCall call = {view, block ? MfcPrintPreviewStateConstruct(block) : NULL, FALSE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(print_preview_body, &call, &throw_info);
    if (exception) {
        MfcOperatorDelete(call.state);
        mfc_rethrow(exception, throw_info);
    }
    if (!call.result) {
        MfcAfxMessageBoxResource(print_idp_command_failure, MB_OK, (UINT)-1);
        MfcOperatorDelete(call.state);
    }
}

// ---- CView::OnFilePrint：列印中對話方塊、中止程序與逐頁輸出 ----

// _AFX_WIN_STATE::m_bUserAbort：程序範圍的使用者取消旗標。
static volatile BOOL print_user_abort;

static BOOL CALLBACK print_abort_proc(HDC dc, int code) {
    (void)dc;
    (void)code;
    MSG message;
    while (!print_user_abort && PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE)) {
        if (!AfxPumpMessage())
            return FALSE;
    }
    return !print_user_abort;
}

static const MfcDialogVtable printing_dialog_vtable;

static void printing_dialog_construct(MfcDialog *dialog, MfcWindow *parent) {
    MfcDialogConstruct(dialog);
    dialog->window.vtable = &printing_dialog_vtable.window;
    MfcDialogCreateId(dialog, print_idd_printing, parent);
    print_user_abort = FALSE;
}

static BOOL MFC_THISCALL printing_dialog_on_init(MfcDialog *dialog) {
    MFC_APP_VARIANT(SetWindowText)(dialog->window.handle, AfxGetModuleState()->application_name);
    MfcWindowCenter(&dialog->window, NULL);
    return MfcDialogOnInitDialog(dialog);
}

static void MFC_THISCALL printing_dialog_on_cancel(MfcDialog *dialog) {
    print_user_abort = TRUE;
    MfcDialogEndDialog(dialog, IDCANCEL);
}

static MfcWindow *MFC_THISCALL delete_printing_dialog(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcDialogDestroy, sizeof(MfcDialog));
}

// EndPage 失敗時查詢列印工作：被重新排程（JOB_STATUS_RESTART）的工作不算錯誤。
static BOOL print_job_restarted(const MfcPrintInfo *info) {
    MfcString device;
    MfcPrintDialogGetDeviceName(info->dialog, &device);
    BOOL restarted = FALSE;
    HANDLE printer = NULL;
    if (OpenPrinterW(device.characters, &printer, NULL)) {
        DWORD needed = 0;
        if (GetJobW(printer, info->job_number, 1, NULL, 0, &needed) || GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
            BYTE *buffer = needed ? malloc(needed) : NULL;
            if (buffer) {
                if (GetJobW(printer, info->job_number, 1, buffer, needed, &needed))
                    restarted = (((const JOB_INFO_1W *)buffer)->Status & JOB_STATUS_RESTART) != 0;
                free(buffer);
            }
        }
        ClosePrinter(printer);
    }
    MfcStringDestroy(&device);
    return restarted;
}

typedef struct PrintJob {
    MfcView *view;
    MfcPrintInfo info;
    MfcString output, title, port, page_format;
    MfcDC dc;
    MfcDialog status;
    MfcWindow *main;
    BOOL status_created, main_disabled;
} PrintJob;

// 列印到檔案：以 CFileDialog 選擇輸出路徑。
static BOOL print_choose_output_file(PrintJob *job) {
    MfcString text[4];
    static const UINT ids[4] = {print_ids_default_ext, print_ids_default_file, print_ids_filter, print_ids_caption};
    for (int index = 0; index < 4; ++index) {
        MfcStringInit(&text[index]);
        string_load_resource(&text[index], ids[index]);
    }
    MfcFileDialog dialog;
    MfcFileDialogConstruct(&dialog, FALSE, text[0].characters, text[1].characters,
                           OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT, text[2].characters, NULL, 0, TRUE);
    dialog.ofn->lpstrTitle = text[3].characters;
    const BOOL chosen = ((const MfcDialogVtable *)dialog.dialog.window.vtable)->do_modal(&dialog.dialog) == IDOK;
    if (chosen) {
        MfcString path;
        MfcFileDialogGetPathName(&dialog, &path);
        print_assign(&job->output, &path);
        MfcStringDestroy(&path);
    }
    MfcFileDialogDestruct(&dialog);
    for (int index = 0; index < 4; ++index)
        MfcStringDestroy(&text[index]);
    return chosen;
}

static void print_end_job(PrintJob *job) {
    if (job->main_disabled) {
        EnableWindow(job->main->handle, TRUE);
        job->main_disabled = FALSE;
    }
    view_methods(job->view)->on_end_printing(job->view, &job->dc, &job->info);
    job->status.window.vtable->destroy_window(&job->status.window);
    MfcDCDetach(&job->dc);
}

static void print_job_run(void *context) {
    PrintJob *job = context;
    MfcView *view = job->view;
    MfcPrintInfo *info = &job->info;
    PRINTDLGW *data = print_dialog_data(info);
    const MfcViewVtable *methods = view_methods(view);
    const MSG *current = AfxGetCurrentMessage();
    if (current && LOWORD(current->wParam) == print_id_file_print_direct) {
        MfcWinApp *app = current_app();
        MfcCommandLineInfo *command = app ? app->command_info : NULL;
        if (command && command->command == print_shell_print_to) {
            data->hDC = CreateDCW(command->driver_name.characters, command->printer_name.characters,
                                  command->port_name.characters, NULL);
            if (!data->hDC) {
                MfcAfxMessageBoxResource(print_idp_failed_start, MB_OK, (UINT)-1);
                return;
            }
        }
        info->direct = TRUE;
    }
    if (!methods->on_prepare_printing(view, info))
        return;
    if ((data->Flags & PD_PRINTTOFILE) && !info->doc_object && !print_choose_output_file(job))
        return;
    if (view->document) {
        print_assign(&job->title, &view->document->title);
    } else {
        MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
        if (!frame)
            AfxThrowInvalidArgException();
        MfcWindowGetWindowTextString(&frame->window, &job->title);
    }
    DOCINFOW document = {sizeof(document), job->title.characters, NULL, NULL, 0};
    if (!string_data(&job->output)->length) {
        MfcString port;
        MfcPrintDialogGetPortName(info->dialog, &port);
        print_assign(&job->port, &port);
        MfcStringDestroy(&port);
    } else {
        document.lpszOutput = job->output.characters;
        AfxGetFileTitle(job->output.characters, MfcStringGetBufferSetLengthW(&job->port, MAX_PATH), MAX_PATH);
        MfcStringReleaseBufferW(&job->port, -1);
    }
    if (!info->doc_object) {
        MfcDCAttach(&job->dc, data->hDC);
        job->dc.printing = TRUE;
    }
    methods->on_begin_printing(view, &job->dc, info);
    if (!info->doc_object)
        SetAbortProc(job->dc.handle, print_abort_proc);
    job->main = view_main_window();
    if (job->main) {
        EnableWindow(job->main->handle, FALSE);
        job->main_disabled = TRUE;
    }
    printing_dialog_construct(&job->status, &view->window);
    job->status_created = TRUE;
    const HWND status = job->status.window.handle;
    SetDlgItemTextW(status, print_item_document, job->title.characters);
    MfcString device;
    MfcPrintDialogGetDeviceName(info->dialog, &device);
    SetDlgItemTextW(status, print_item_printer, device.characters);
    MfcStringDestroy(&device);
    SetDlgItemTextW(status, print_item_port, job->port.characters);
    ShowWindow(status, SW_SHOW);
    UpdateWindow(status);
    if (!info->doc_object) {
        info->job_number = (UINT)StartDocW(job->dc.handle, &document);
        if ((int)info->job_number == SP_ERROR) {
            print_end_job(job);
            MfcAfxMessageBoxResource(print_idp_failed_start, MB_OK, (UINT)-1);
            return;
        }
    }
    UINT end = data->nToPage, start = data->nFromPage;
    end = end < data->nMinPage ? data->nMinPage : end > data->nMaxPage ? data->nMaxPage : end;
    start = start < data->nMinPage ? data->nMinPage : start > data->nMaxPage ? data->nMaxPage : start;
    const int step = end >= start ? 1 : -1;
    UINT loop_end = end == print_unknown_last_page ? print_unknown_last_page : end + (UINT)step;
    string_load_resource(&job->page_format, print_ids_page_number);
    BOOL error = FALSE;
    if (info->doc_object) {
        methods->on_prepare_dc(view, &job->dc, info);
        methods->on_print(view, &job->dc, info);
    } else {
        for (info->current_page = start; info->current_page != loop_end; info->current_page += (UINT)step) {
            methods->on_prepare_dc(view, &job->dc, info);
            if (!info->continue_printing)
                break;
            WCHAR text[1025];
            wsprintfW(text, job->page_format.characters, info->current_page);
            text[print_text_size - 1] = 0;
            SetDlgItemTextW(status, print_item_page, text);
            SetRect(&info->draw, 0, 0, GetDeviceCaps(job->dc.attribute, HORZRES),
                    GetDeviceCaps(job->dc.attribute, VERTRES));
            DPtoLP(job->dc.attribute, (POINT *)&info->draw, 2);
            if (StartPage(job->dc.handle) < 0) {
                error = TRUE;
                break;
            }
            methods->on_prepare_dc(view, &job->dc, info);
            methods->on_print(view, &job->dc, info);
            // OnPrint 期間可能才得知總頁數：正向列印時把迴圈終點縮到最後一頁。
            if (end >= start && loop_end > (UINT)data->nMaxPage + (UINT)step)
                loop_end = (UINT)data->nMaxPage + (UINT)step;
            if (EndPage(job->dc.handle) < 0 && GetLastError() && !print_job_restarted(info)) {
                error = TRUE;
                break;
            }
            if (!print_abort_proc(job->dc.handle, 0)) {
                error = TRUE;
                break;
            }
        }
        if (!error)
            EndDoc(job->dc.handle);
        else
            AbortDoc(job->dc.handle);
    }
    print_end_job(job);
}

void MFC_THISCALL MfcViewOnFilePrint(MfcView *view) {
    PrintJob job;
    mfc_zero(&job, sizeof(job));
    job.view = view;
    MfcPrintInfoConstruct(&job.info);
    MfcStringInit(&job.output);
    MfcStringInit(&job.title);
    MfcStringInit(&job.port);
    MfcStringInit(&job.page_format);
    MfcDCConstruct(&job.dc);
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(print_job_run, &job, &throw_info);
    if (job.main_disabled)
        EnableWindow(job.main->handle, TRUE);
    if (job.status_created)
        MfcDialogDestroy(&job.status);
    MfcDCDetach(&job.dc);
    MfcDCDestruct(&job.dc);
    MfcStringDestroy(&job.page_format);
    MfcStringDestroy(&job.port);
    MfcStringDestroy(&job.title);
    MfcStringDestroy(&job.output);
    MfcPrintInfoDestruct(&job.info);
    if (exception)
        mfc_rethrow(exception, throw_info);
}

// ---- CPreviewView：建構、解構與列印檢視連結 ----

static const MfcPreviewViewVtable preview_view_vtable;

MfcPreviewView *MFC_THISCALL MfcPreviewViewConstruct(MfcPreviewView *view) {
    MfcScrollViewConstruct(&view->scroll);
    view->scroll.view.window.vtable = &preview_view_vtable.scroll.view.window;
    MfcDCConstruct(&view->print_dc);
    mfc_zero(view->page_info_array, sizeof(view->page_info_array));
    view->printer_ppi.cx = view->printer_ppi.cy = 0;
    view->center_point.x = view->center_point.y = 0;
    view->toolbar = NULL;
    view->print_view = view->orig_view = NULL;
    view->preview_info = NULL;
    view->preview_dc = NULL;
    view->state = NULL;
    view->in_place_ui_window = NULL;
    view->magnify_cursor = NULL;
    view->page_number_displayed = FALSE;
    view->zoom_state = preview_zoom_out;
    view->zoom_out_pages = view->current_page = view->pages = 0;
    view->second_page_offset = 0;
    view->page_info = view->page_info_array;
    view->max_pages = 2;
    view->scroll.center = TRUE;
    view->scroll.map_mode = MM_TEXT;
    return view;
}

// 印表機 DC 只解除連結（由列印資訊刪除）；預覽狀態只釋放記憶體，內容屬於框架。
void MFC_THISCALL MfcPreviewViewDestruct(MfcPreviewView *view) {
    view->scroll.view.window.vtable = &preview_view_vtable.scroll.view.window;
    MfcDCDetach(&view->print_dc);
    if (view->preview_info) {
        MfcPrintInfoDestruct(view->preview_info);
        MfcOperatorDelete(view->preview_info);
    }
    MfcOperatorDelete(view->state);
    if (view->preview_dc)
        ((void *(MFC_THISCALL *)(MfcDC *, UINT))view->preview_dc->dc.vtable->destroy)(&view->preview_dc->dc, 1);
    if (view->magnify_cursor) {
        SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
        DestroyCursor(view->magnify_cursor);
    }
    MfcDCDestruct(&view->print_dc);
    MfcScrollViewDestruct(&view->scroll);
}

static MfcWindow *MFC_THISCALL delete_preview_view(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcPreviewViewDestruct, sizeof(MfcPreviewView));
}

void *__cdecl MfcCPreviewViewCreateObject(void) {
    return MfcPreviewViewConstruct(mfc_allocate(sizeof(MfcPreviewView)));
}

static const MfcRuntimeClass *MFC_THISCALL preview_view_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CPreviewView;
}

int MFC_THISCALL MfcPreviewViewOnCreate(MfcPreviewView *view, CREATESTRUCTW *create) {
    const int result = MfcViewOnCreate(&view->scroll.view, create);
    if (result == -1)
        return -1;
    view->orig_view = ((MfcCreateContext *)create->lpCreateParams)->last_view;
    return result;
}

static BOOL preview_page_scroll_fits(const PRINTDLGW *data) {
    return data->nMaxPage < 0x8000 && (UINT)data->nMaxPage - data->nMinPage <= 0x7fff;
}

// 縮小檢視時垂直捲軸代表頁碼：範圍為最小～最大頁，一次一頁。
static void preview_set_page_range(MfcPreviewView *view, const PRINTDLGW *data) {
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE, data->nMinPage, data->nMaxPage, 1, 0, 0};
    if (!MfcWindowSetScrollInfo(preview_window(view), SB_VERT, &info, FALSE))
        MfcWindowSetScrollRange(preview_window(view), SB_VERT, data->nMinPage, data->nMaxPage, FALSE);
}

void MFC_THISCALL MfcPreviewViewSetCurrentPage(MfcPreviewView *view, UINT page, BOOL clear_ratios);

BOOL MFC_THISCALL MfcPreviewViewSetPrintView(MfcPreviewView *view, MfcView *print_view) {
    view->print_view = print_view;
    MfcPrintInfo *info = MfcPrintInfoConstruct(mfc_allocate(sizeof(MfcPrintInfo)));
    view->preview_info = info;
    MfcPrintDialog *dialog = info->dialog;
    dialog->dialog.help_id = print_help_setup;
    dialog->pd->Flags = (dialog->pd->Flags | PD_PRINTSETUP) & ~(DWORD)PD_RETURNDC;
    info->preview = TRUE;
    view->preview_dc = MfcPreviewDCConstruct(mfc_allocate(sizeof(MfcPreviewDC)));
    if (!view_methods(print_view)->on_prepare_printing(print_view, info))
        return FALSE;
    MfcDC *preview = &view->preview_dc->dc;
    const HDC printer = dialog->pd->hDC;
    MfcDCAttach(&view->print_dc, printer);
    preview->vtable->set_attribute_dc(preview, printer);
    preview->printing = TRUE;
    view->print_dc.printing = TRUE;
    view->print_dc.vtable->save_dc(&view->print_dc);
    const HWND handle = preview_window(view)->handle;
    const HDC screen = GetDC(handle);
    preview->vtable->set_output_dc(preview, screen);
    view_methods(print_view)->on_begin_printing(print_view, preview, info);
    preview->vtable->release_output_dc(preview);
    ReleaseDC(handle, screen);
    view->print_dc.vtable->restore_dc(&view->print_dc, -1);
    view->printer_ppi.cx = GetDeviceCaps(view->print_dc.attribute, LOGPIXELSX);
    view->printer_ppi.cy = GetDeviceCaps(view->print_dc.attribute, LOGPIXELSY);
    UINT pages = info->preview_pages;
    if (!pages)
        pages = 1;
    else if (pages > view->max_pages)
        pages = view->max_pages;
    view->pages = view->zoom_out_pages = pages;
    const SIZE one = {1, 1};
    MfcScrollViewSetScrollSizes(&view->scroll, MM_TEXT, one, &MfcScrollViewSizeDefault, &MfcScrollViewSizeDefault);
    const PRINTDLGW *data = dialog->pd;
    if (preview_page_scroll_fits(data))
        preview_set_page_range(view, data);
    else
        ShowScrollBar(handle, SB_VERT, FALSE);
    MfcPreviewViewSetCurrentPage(view, info->current_page, TRUE);
    return TRUE;
}

// ---- CPreviewView：頁面配置與縮放比例 ----

void MFC_THISCALL MfcPreviewViewSetCurrentPage(MfcPreviewView *view, UINT page, BOOL clear_ratios) {
    const PRINTDLGW *data = preview_print_data(view);
    if (page > data->nMaxPage)
        page = data->nMaxPage;
    if (page < data->nMinPage)
        page = data->nMinPage;
    view->current_page = page;
    if (view->zoom_state == preview_zoom_out)
        MfcWindowSetScrollPos(preview_window(view), SB_VERT, (int)page, TRUE);
    if (clear_ratios) {
        for (UINT index = 0; index < view->max_pages; ++index)
            view->page_info[index].scale_ratio.cx = 0;
    }
    InvalidateRect(preview_window(view)->handle, NULL, TRUE);
}

// 一頁可用的螢幕大小：四周留邊界，兩頁並排時中間再留一份；第二頁的水平位移同時更新。
SIZE *MFC_THISCALL MfcPreviewViewCalcPageDisplaySize(MfcPreviewView *view, SIZE *out) {
    SIZE window = {0, 0}, bars = {0, 0};
    MfcScrollViewGetTrueClientSize(&view->scroll, &window, &bars);
    const PRINTDLGW *data = preview_print_data(view);
    if (view->zoom_state == preview_zoom_out && data->nMaxPage != print_unknown_last_page &&
        data->nMaxPage != data->nMinPage)
        window.cx -= bars.cx;
    view->second_page_offset = (window.cx - preview_margin) / 2;
    window.cx = view->pages == 2 ? (window.cx - 3 * preview_margin) / 2 : window.cx - 2 * preview_margin;
    window.cy -= 2 * preview_margin;
    *out = window;
    return out;
}

// 依較受限的方向決定縮放比例（分子為螢幕長度、分母為頁面長度）。
SIZE *MFC_THISCALL MfcPreviewViewCalcScaleRatio(MfcPreviewView *view, SIZE *out, SIZE screen, SIZE actual) {
    (void)view;
    if (MulDiv(actual.cx, screen.cy, actual.cy) > screen.cx) {
        out->cx = screen.cx;
        out->cy = actual.cx;
    } else {
        out->cx = screen.cy;
        out->cy = actual.cy;
    }
    return out;
}

void MFC_THISCALL MfcPreviewViewSetScaledSize(MfcPreviewView *view, UINT page) {
    MfcPreviewPageInfo *info = &view->page_info[page];
    const SIZE zoom = info->zoom_out_ratio;
    SIZE window;
    MfcPreviewViewCalcPageDisplaySize(view, &window);
    switch (view->zoom_state) {
    case preview_zoom_out:
        info->scale_ratio = zoom;
        break;
    case preview_zoom_middle:
        info->scale_ratio.cy = zoom.cy;
        info->scale_ratio.cx = zoom.cx < zoom.cy ? (zoom.cx + zoom.cy) / 2 : (3 * zoom.cx - zoom.cy) / 2;
        break;
    case preview_zoom_in:
        if (zoom.cx < zoom.cy) {
            info->scale_ratio.cx = info->scale_ratio.cy = 1;
        } else {
            info->scale_ratio.cy = zoom.cy;
            info->scale_ratio.cx = 2 * zoom.cx - zoom.cy;
        }
        break;
    default:
        break;
    }
    const int width = MulDiv(info->unscaled.cx, info->scale_ratio.cx, info->scale_ratio.cy);
    const int height = MulDiv(info->unscaled.cy, info->scale_ratio.cx, info->scale_ratio.cy);
    SetRect(&info->screen, preview_margin, preview_margin, width + preview_margin + preview_shadow,
            height + preview_margin + preview_shadow);
    const int frame_width = info->screen.right - info->screen.left;
    const int frame_height = info->screen.bottom - info->screen.top;
    if (view->zoom_state == preview_zoom_out) {
        OffsetRect(&info->screen, (window.cx - frame_width) / 2 - 1, (window.cy - frame_height) / 2 - 1);
        if (page == 1)
            OffsetRect(&info->screen, view->second_page_offset, 0);
    } else {
        const SIZE total = {frame_width + 2 * preview_margin, frame_height + 2 * preview_margin};
        MfcScrollViewSetScrollSizes(&view->scroll, MM_TEXT, total, &window, &MfcScrollViewSizeDefault);
    }
}

// 實體頁面大小換算成螢幕像素後計算縮小檢視比例，再依目前縮放狀態定位頁框。
void MFC_THISCALL MfcPreviewViewPositionPage(MfcPreviewView *view, UINT page) {
    SIZE window;
    MfcPreviewViewCalcPageDisplaySize(view, &window);
    MfcPreviewPageInfo *info = &view->page_info[page];
    view->print_dc.vtable->escape(&view->print_dc, GETPHYSPAGESIZE, 0, NULL, &info->unscaled);
    info->unscaled.cx = MulDiv(info->unscaled.cx, MfcAfxData.pixels_x, view->printer_ppi.cx);
    info->unscaled.cy = MulDiv(info->unscaled.cy, MfcAfxData.pixels_y, view->printer_ppi.cy);
    preview_methods(view)->calc_scale_ratio(view, &info->zoom_out_ratio, window, info->unscaled);
    MfcPreviewViewSetScaledSize(view, page);
}

// ---- CPreviewView：繪製 ----

void MFC_THISCALL MfcPreviewViewOnPrepareDC(MfcView *base, void *dc, void *print_info) {
    MfcPreviewView *view = (MfcPreviewView *)base;
    if (view->zoom_state == preview_zoom_out)
        MfcViewOnPrepareDC(base, dc, print_info);
    else if (view->page_info[0].scale_ratio.cx)
        MfcScrollViewOnPrepareDC(base, dc, print_info);
}

// 狀態列顯示「第 n 頁」或「第 n～m 頁」，格式取自 CPrintInfo::m_strPageDesc 以換行分隔的段落。
void MFC_THISCALL MfcPreviewViewOnDisplayPageNumber(MfcPreviewView *view, UINT page, UINT shown) {
    const UINT last = page + shown - 1;
    MfcWinThread *thread = AfxGetThread();
    MfcWindow *main = thread ? thread->main_window : NULL;
    MfcString part;
    MfcStringInit(&part);
    if (AfxExtractSubString(&part, view->preview_info->page_desc.characters, shown != 1 ? 1 : 0, L'\n')) {
        WCHAR text[1025];
        const int length = shown == 1 ? wsprintfW(text, part.characters, page)
                                      : wsprintfW(text, part.characters, page, last);
        text[print_text_size - 1] = 0;
        if (length > 0 && main)
            SendMessageW(main->handle, view_wm_set_message_string, 0, (LPARAM)text);
    }
    MfcStringDestroy(&part);
}

// 逐頁畫出頁框、陰影與白色頁面，再讓列印檢視經 CPreviewDC 以縮放比例輸出該頁內容。
void MFC_THISCALL MfcPreviewViewOnDraw(MfcView *base, void *dc_object) {
    MfcPreviewView *view = (MfcPreviewView *)base;
    MfcDC *dc = dc_object;
    if (!view->print_view || !view->print_dc.handle)
        return;
    POINT origin = {0, 0};
    GetViewportOrgEx(dc->attribute, &origin);
    const HPEN frame_pen = CreatePen(PS_SOLID, 2, GetSysColor(COLOR_WINDOWFRAME));
    const HPEN shadow_pen = CreatePen(PS_SOLID, 3, GetSysColor(COLOR_BTNSHADOW));
    MfcPrintInfo *info = view->preview_info;
    const PRINTDLGW *data = print_dialog_data(info);
    MfcDC *preview = &view->preview_dc->dc;
    const MfcViewVtable *print_methods = view_methods(view->print_view);
    info->continue_printing = TRUE;
    for (UINT page = 0; page < view->pages; ++page) {
        const int saved = view->print_dc.vtable->save_dc(&view->print_dc);
        preview->vtable->set_output_dc(preview, dc->handle);
        const UINT number = view->current_page + page;
        info->current_page = number;
        if (number >= view->current_page && number <= data->nMaxPage)
            print_methods->on_prepare_dc(view->print_view, preview, info);
        SetRect(&info->draw, 0, 0, GetDeviceCaps(preview->attribute, HORZRES), GetDeviceCaps(preview->attribute, VERTRES));
        DPtoLP(preview->attribute, (POINT *)&info->draw, 2);
        dc->vtable->save_dc(dc);
        MfcPreviewPageInfo *page_info = &view->page_info[page];
        if (!page_info->scale_ratio.cx) {
            preview_methods(view)->position_page(view, page);
            if (view->zoom_state != preview_zoom_out) {
                POINT scroll;
                MfcScrollViewGetDeviceScrollPosition(&view->scroll, &scroll);
                origin.x = -scroll.x;
                origin.y = -scroll.y;
                if (view->scroll.center) {
                    RECT client;
                    GetClientRect(preview_window(view)->handle, &client);
                    if (view->scroll.total_dev.cx < client.right - client.left)
                        origin.x = (client.right - client.left - view->scroll.total_dev.cx) / 2;
                    if (view->scroll.total_dev.cy < client.bottom - client.top)
                        origin.y = (client.bottom - client.top - view->scroll.total_dev.cy) / 2;
                }
            }
        }
        const RECT frame = page_info->screen;
        POINT ignored;
        dc->vtable->set_map_mode(dc, MM_TEXT);
        dc->vtable->set_viewport_org(dc, &ignored, origin.x, origin.y);
        MfcDCSetWindowOrg(dc, &ignored, 0, 0);
        dc->vtable->select_stock_object(dc, HOLLOW_BRUSH);
        print_select_object(dc, frame_pen);
        Rectangle(dc->handle, frame.left, frame.top, frame.right, frame.bottom);
        print_select_object(dc, shadow_pen);
        MfcDCMoveTo(dc, &ignored, frame.right + 1, frame.top + 3);
        MfcDCLineTo(dc, frame.right + 1, frame.bottom + 1);
        MfcDCMoveTo(dc, &ignored, frame.left + 3, frame.bottom + 1);
        MfcDCLineTo(dc, frame.right + 1, frame.bottom + 1);
        const RECT paper = {frame.left + 1, frame.top + 1, frame.right - 2, frame.bottom - 2};
        FillRect(dc->handle, &paper, (HBRUSH)GetStockObject(WHITE_BRUSH));
        dc->vtable->restore_dc(dc, -1);
        if (!info->continue_printing || number > data->nMaxPage) {
            preview->vtable->release_output_dc(preview);
            view->print_dc.vtable->restore_dc(&view->print_dc, saved);
            // 最後一頁之後已沒有內容：退回前一頁重新顯示。
            if (!page && view->current_page > 1)
                MfcPreviewViewSetCurrentPage(view, view->current_page - 1, TRUE);
            break;
        }
        preview_methods(view)->on_display_page_number(view, view->current_page, page + 1);
        MfcPreviewDCSetScaleRatio(view->preview_dc, page_info->scale_ratio.cx, page_info->scale_ratio.cy);
        POINT offset = {0, 0};
        preview->vtable->escape(preview, GETPRINTINGOFFSET, 0, NULL, &offset);
        MfcPreviewDCPrinterDPtoScreenDP(view->preview_dc, &offset);
        const SIZE top_left = {origin.x + frame.left + offset.x + 1, origin.y + frame.top + offset.y + 1};
        MfcPreviewDCSetTopLeftOffset(view->preview_dc, top_left);
        MfcPreviewDCClipToPage(view->preview_dc);
        print_methods->on_print(view->print_view, preview, info);
        preview->vtable->release_output_dc(preview);
        view->print_dc.vtable->restore_dc(&view->print_dc, saved);
    }
    DeleteObject(frame_pen);
    DeleteObject(shadow_pen);
}

// ---- CPreviewView：訊息處理 ----

void MFC_THISCALL MfcPreviewViewOnActivateView(MfcView *base, BOOL activate, MfcView *activated, MfcView *deactivated) {
    (void)activated;
    (void)deactivated;
    MfcPreviewView *view = (MfcPreviewView *)base;
    if (!activate || !view->toolbar)
        return;
    MfcWindow *focus = MfcWindowFromHandle(GetFocus());
    const HWND bar = view->toolbar->bar.window.handle;
    if (focus && !IsWindow(bar))
        return;
    // 焦點不在工具列內時移到「列印」按鈕，讓鍵盤操作預覽命令。
    if (!IsChild(bar, focus ? focus->handle : NULL)) {
        MfcWindow *button = view_dialog_item(&view->toolbar->bar.window, print_id_preview_print);
        if (button)
            MfcWindowSetFocus(button);
    }
}

void MFC_THISCALL MfcPreviewViewOnSize(MfcPreviewView *view, UINT type, int cx, int cy) {
    if (view->zoom_state == preview_zoom_out) {
        for (UINT index = 0; index < view->max_pages; ++index)
            view->page_info[index].scale_ratio.cx = 0;
        MfcWindowDefault(preview_window(view));
        return;
    }
    view->scroll.page_dev.cx = cx;
    view->scroll.page_dev.cy = cy;
    view->scroll.line_dev.cx = cx / preview_line_divisor;
    view->scroll.line_dev.cy = cy / preview_line_divisor;
    MfcScrollViewOnSize(&view->scroll, type, cx, cy);
}

BOOL MFC_THISCALL MfcPreviewViewOnEraseBkgnd(MfcPreviewView *view, MfcDC *dc) {
    (void)view;
    const HBRUSH brush = CreateSolidBrush(GetSysColor(COLOR_APPWORKSPACE));
    if (!brush)
        AfxThrowResourceException();
    const HGDIOBJ old = print_select_object(dc, brush);
    RECT rect = {0, 0, 0, 0};
    dc->vtable->get_clip_box(dc, &rect);
    PatBlt(dc->handle, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, PATCOPY);
    if (old)
        print_select_object(dc, old);
    DeleteObject(brush);
    return TRUE;
}

void MFC_THISCALL MfcPreviewViewOnHScroll(MfcPreviewView *view, UINT code, UINT position, MfcWindow *bar) {
    if (view->zoom_state != preview_zoom_out)
        MfcScrollViewOnHScroll(&view->scroll, code, position, bar);
}

// 縮小檢視時垂直捲軸切換頁碼：一行一頁，一頁為頁數範圍的十分之一。
void MFC_THISCALL MfcPreviewViewOnVScroll(MfcPreviewView *view, UINT code, UINT position, MfcWindow *bar) {
    if (view->zoom_state != preview_zoom_out) {
        MfcScrollViewOnVScroll(&view->scroll, code, position, bar);
        return;
    }
    const PRINTDLGW *data = preview_print_data(view);
    const UINT step = ((UINT)data->nMaxPage - data->nMinPage + 9) / 10;
    switch (code) {
    case SB_LINEUP:
        MfcPreviewViewSetCurrentPage(view, view->current_page - 1, TRUE);
        break;
    case SB_LINEDOWN:
        MfcPreviewViewSetCurrentPage(view, view->current_page + 1, TRUE);
        break;
    case SB_PAGEUP:
        MfcPreviewViewSetCurrentPage(view, view->current_page - step, TRUE);
        break;
    case SB_PAGEDOWN:
        MfcPreviewViewSetCurrentPage(view, view->current_page + step, TRUE);
        break;
    case SB_THUMBPOSITION:
        MfcPreviewViewSetCurrentPage(view, position, TRUE);
        break;
    case SB_TOP:
        MfcPreviewViewSetCurrentPage(view, data->nMinPage, TRUE);
        break;
    case SB_BOTTOM:
        MfcPreviewViewSetCurrentPage(view, data->nMaxPage, TRUE);
        break;
    default:
        break;
    }
}

// 找出點落在哪一頁，並把點換算成未縮放頁面上的座標（以頁框左上角為原點）。
BOOL MFC_THISCALL MfcPreviewViewFindPageRect(MfcPreviewView *view, POINT *point, UINT *page) {
    if (view->zoom_state != preview_zoom_out) {
        POINT scroll;
        MfcScrollViewGetDeviceScrollPosition(&view->scroll, &scroll);
        point->x += scroll.x;
        point->y += scroll.y;
    }
    RECT client = {0, 0, 0, 0};
    GetClientRect(preview_window(view)->handle, &client);
    for (*page = 0; *page < view->pages; ++*page) {
        const MfcPreviewPageInfo *info = &view->page_info[*page];
        RECT rect = info->screen;
        if (view->zoom_state != preview_zoom_out) {
            int dx = (client.right - client.left - (rect.right - rect.left) - 2 * preview_margin) / 2 - 1;
            int dy = (client.bottom - client.top - (rect.bottom - rect.top) - 2 * preview_margin) / 2 - 1;
            OffsetRect(&rect, dx > 0 ? dx : 0, dy > 0 ? dy : 0);
        }
        if (PtInRect(&rect, *point)) {
            point->x = MulDiv(point->x - info->screen.left, info->scale_ratio.cy, info->scale_ratio.cx);
            point->y = MulDiv(point->y - info->screen.top, info->scale_ratio.cy, info->scale_ratio.cx);
            return TRUE;
        }
    }
    return FALSE;
}

void MFC_THISCALL MfcPreviewViewDoZoom(MfcPreviewView *view, UINT page, POINT point);

void MFC_THISCALL MfcPreviewViewSetZoomState(MfcPreviewView *view, UINT state, UINT page, POINT point) {
    if (view->zoom_state != state) {
        view->zoom_state = state;
        MfcPreviewViewDoZoom(view, page, point);
    }
}

void MFC_THISCALL MfcPreviewViewOnLButtonDown(MfcPreviewView *view, UINT flags, POINT point) {
    (void)flags;
    UINT page;
    if (MfcPreviewViewFindPageRect(view, &point, &page))
        MfcPreviewViewSetZoomState(view, view->zoom_state == preview_zoom_in ? preview_zoom_out : view->zoom_state + 1,
                                   page, point);
}

BOOL MFC_THISCALL MfcPreviewViewOnSetCursor(MfcPreviewView *view, MfcWindow *window, UINT hit, UINT message) {
    (void)window;
    (void)message;
    if (hit != HTCLIENT)
        return (BOOL)MfcWindowDefault(preview_window(view));
    POINT point = {0, 0};
    GetCursorPos(&point);
    ScreenToClient(preview_window(view)->handle, &point);
    UINT page;
    if (view->zoom_state != preview_zoom_in && MfcPreviewViewFindPageRect(view, &point, &page)) {
        if (!view->magnify_cursor) {
            const HINSTANCE module = AfxFindResourceHandle(MAKEINTRESOURCEW(print_cursor_magnify), (LPCWSTR)RT_GROUP_CURSOR);
            view->magnify_cursor = LoadCursorW(module, MAKEINTRESOURCEW(print_cursor_magnify));
        }
        SetCursor(view->magnify_cursor);
    } else {
        SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
    }
    return FALSE;
}

void MFC_THISCALL MfcPreviewViewOnNextPage(MfcPreviewView *view) {
    MfcPreviewViewSetCurrentPage(view, view->current_page + 1, TRUE);
}

void MFC_THISCALL MfcPreviewViewOnPrevPage(MfcPreviewView *view) {
    MfcPreviewViewSetCurrentPage(view, view->current_page - 1, TRUE);
}

// 一頁／兩頁切換，並記在應用程式供下次預覽沿用。
void MFC_THISCALL MfcPreviewViewOnNumPageChange(MfcPreviewView *view) {
    view->pages = 3 - view->pages;
    current_app()->preview_pages = view->pages;
    view->zoom_out_pages = view->pages;
    MfcPreviewViewSetCurrentPage(view, view->current_page, TRUE);
}

void MFC_THISCALL MfcPreviewViewOnZoomIn(MfcPreviewView *view) {
    if (view->zoom_state != preview_zoom_in) {
        const POINT origin = {0, 0};
        MfcPreviewViewSetZoomState(view, view->zoom_state + 1, 0, origin);
    }
}

void MFC_THISCALL MfcPreviewViewOnZoomOut(MfcPreviewView *view) {
    if (view->zoom_state != preview_zoom_out) {
        const POINT origin = {0, 0};
        MfcPreviewViewSetZoomState(view, view->zoom_state - 1, 0, origin);
    }
}

// 放大時只顯示被點選的那一頁，並以點選位置為中心捲動；縮回時恢復頁數與頁碼捲軸。
void MFC_THISCALL MfcPreviewViewDoZoom(MfcPreviewView *view, UINT page, POINT point) {
    const HWND handle = preview_window(view)->handle;
    if (view->zoom_state == preview_zoom_out) {
        view->pages = view->zoom_out_pages;
        ShowScrollBar(handle, SB_HORZ, FALSE);
        const PRINTDLGW *data = preview_print_data(view);
        const BOOL fits = preview_page_scroll_fits(data);
        ShowScrollBar(handle, SB_VERT, fits);
        if (fits)
            preview_set_page_range(view, data);
        MfcPreviewViewSetCurrentPage(view, view->current_page, TRUE);
        return;
    }
    view->pages = 1;
    view->page_info[0].zoom_out_ratio = view->page_info[page].zoom_out_ratio;
    view->page_info[0].unscaled = view->page_info[page].unscaled;
    MfcPreviewViewSetCurrentPage(view, view->current_page + page, FALSE);
    MfcPreviewViewSetScaledSize(view, 0);
    const MfcPreviewPageInfo *info = &view->page_info[page];
    point.x = MulDiv(point.x, info->scale_ratio.cx, info->scale_ratio.cy) + view->page_info[0].screen.left;
    point.y = MulDiv(point.y, info->scale_ratio.cx, info->scale_ratio.cy) + view->page_info[0].screen.top;
    MfcScrollViewCenterOnPoint(&view->scroll, point);
}

// 結束預覽：就地編輯時先撤下容器上的工具列，再交給原檢視的 OnEndPrintPreview 恢復框架（之後此物件可能已銷毀）。
void MFC_THISCALL MfcPreviewViewOnPreviewClose(MfcPreviewView *view) {
    MfcFrameWindow *frame = print_frame_of(&view->scroll.view);
    MfcDialogBar *bar = view->toolbar;
    if (bar && bar->bar.in_place_owner) {
        BYTE *ip = AfxDynamicDownCast(MfcClassCOleIPFrameWnd(), frame);
        void *document = AfxDynamicDownCast(MfcClassCOleServerDoc(), view->scroll.view.document);
        if (ip && document) {
            bar->bar.window.vtable->destroy_window(&bar->bar.window);
            view->toolbar = NULL;
            *(BOOL *)(ip + ip_frame_preview_mode) = FALSE;
            server_doc_window_activate(document, TRUE);
        }
    }
    if (view->toolbar)
        view->toolbar->bar.window.vtable->destroy_window(&view->toolbar->bar.window);
    view->toolbar = NULL;
    view->preview_info->current_page = view->current_page;
    const POINT origin = {0, 0};
    view_methods(view->orig_view)->on_end_print_preview(view->orig_view, view->preview_dc, view->preview_info, origin,
                                                       view);
}

void MFC_THISCALL MfcPreviewViewOnPreviewPrint(MfcPreviewView *view) {
    MfcView *orig = view->orig_view;
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&orig->window);
    if (!frame)
        AfxThrowInvalidArgException();
    MfcPreviewViewOnPreviewClose(view);
    SendMessageW(frame->window.handle, WM_COMMAND, print_id_file_print, 0);
}

void MFC_THISCALL MfcPreviewViewOnUpdateNextPage(MfcPreviewView *view, MfcCommandUi *ui) {
    ui->vtable->enable(ui, view->current_page + view->pages - 1 < preview_print_data(view)->nMaxPage);
}

void MFC_THISCALL MfcPreviewViewOnUpdatePrevPage(MfcPreviewView *view, MfcCommandUi *ui) {
    ui->vtable->enable(ui, view->current_page > preview_print_data(view)->nMinPage);
}

void MFC_THISCALL MfcPreviewViewOnUpdateZoomIn(MfcPreviewView *view, MfcCommandUi *ui) {
    ui->vtable->enable(ui, view->zoom_state != preview_zoom_in);
}

void MFC_THISCALL MfcPreviewViewOnUpdateZoomOut(MfcPreviewView *view, MfcCommandUi *ui) {
    ui->vtable->enable(ui, view->zoom_state != preview_zoom_out);
}

// 按鈕文字顯示切換後的頁數；只有縮小檢視、允許兩頁且有第二頁時可用。
void MFC_THISCALL MfcPreviewViewOnUpdateNumPageChange(MfcPreviewView *view, MfcCommandUi *ui) {
    const UINT pages = view->zoom_state == preview_zoom_out ? view->pages : view->zoom_out_pages;
    MfcString text;
    MfcStringInit(&text);
    if (!string_load_resource(&text, pages == 1 ? print_ids_two_page : print_ids_one_page)) {
        MfcStringDestroy(&text);
        AfxThrowInvalidArgException();
    }
    ui->vtable->set_text(ui, text.characters);
    MfcStringDestroy(&text);
    ui->vtable->enable(ui, view->zoom_state == preview_zoom_out && view->max_pages != 1 &&
                               (preview_print_data(view)->nMaxPage > 1 || view->pages > 1));
}

const MfcMessageMap *WINAPI MfcPreviewViewThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_SIZE, 0, 0, 0, 26, MfcPreviewViewOnSize},
        {WM_CREATE, 0, 0, 0, 13, MfcPreviewViewOnCreate},
        {WM_COMMAND, 0, print_id_preview_close, print_id_preview_close, 58, MfcPreviewViewOnPreviewClose},
        {WM_COMMAND, 0, print_id_preview_numpage, print_id_preview_numpage, 58, MfcPreviewViewOnNumPageChange},
        {WM_COMMAND, 0, print_id_preview_next, print_id_preview_next, 58, MfcPreviewViewOnNextPage},
        {WM_COMMAND, 0, print_id_preview_prev, print_id_preview_prev, 58, MfcPreviewViewOnPrevPage},
        {WM_COMMAND, 0, print_id_preview_print, print_id_preview_print, 58, MfcPreviewViewOnPreviewPrint},
        {WM_COMMAND, 0, print_id_preview_zoom_in, print_id_preview_zoom_in, 58, MfcPreviewViewOnZoomIn},
        {WM_COMMAND, 0, print_id_preview_zoom_out, print_id_preview_zoom_out, 58, MfcPreviewViewOnZoomOut},
        {WM_COMMAND, 0xffffffffu, print_id_preview_numpage, print_id_preview_numpage, 66, MfcPreviewViewOnUpdateNumPageChange},
        {WM_COMMAND, 0xffffffffu, print_id_preview_next, print_id_preview_next, 66, MfcPreviewViewOnUpdateNextPage},
        {WM_COMMAND, 0xffffffffu, print_id_preview_prev, print_id_preview_prev, 66, MfcPreviewViewOnUpdatePrevPage},
        {WM_COMMAND, 0xffffffffu, print_id_preview_zoom_in, print_id_preview_zoom_in, 66, MfcPreviewViewOnUpdateZoomIn},
        {WM_COMMAND, 0xffffffffu, print_id_preview_zoom_out, print_id_preview_zoom_out, 66, MfcPreviewViewOnUpdateZoomOut},
        {WM_VSCROLL, 0, 0, 0, 43, MfcPreviewViewOnVScroll},
        {WM_HSCROLL, 0, 0, 0, 43, MfcPreviewViewOnHScroll},
        {WM_LBUTTONDOWN, 0, 0, 0, 54, MfcPreviewViewOnLButtonDown},
        {WM_ERASEBKGND, 0, 0, 0, 1, MfcPreviewViewOnEraseBkgnd},
        {WM_SETCURSOR, 0, 0, 0, 5, MfcPreviewViewOnSetCursor},
        {0},
    };
    static const MfcMessageMap map = {MfcScrollViewThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL preview_view_message_map(const void *object) {
    (void)object;
    return MfcPreviewViewThisMessageMap();
}

// ---- CDialogBar ----

static const MfcDialogBarVtable dialog_bar_vtable;

MfcDialogBar *MFC_THISCALL MfcDialogBarConstruct(MfcDialogBar *bar) {
    MfcControlBarConstruct(&bar->bar);
    bar->bar.window.vtable = &dialog_bar_vtable.bar.window;
    bar->default_size.cx = bar->default_size.cy = 0;
    bar->template_name = NULL;
    bar->occ_info = NULL;
    return bar;
}

void MFC_THISCALL MfcDialogBarDestruct(MfcDialogBar *bar) {
    bar->bar.window.vtable = &dialog_bar_vtable.bar.window;
    MfcControlBarDestroyWindow(&bar->bar.window);
    MfcControlBarDestruct(&bar->bar);
}

static MfcWindow *MFC_THISCALL delete_dialog_bar(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcDialogBarDestruct, sizeof(MfcDialogBar));
}

static const MfcRuntimeClass *MFC_THISCALL dialog_bar_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CDialogBar;
}

// 以非模態對話方塊範本建立控制列：範本須是隱藏的子視窗；預設大小取範本大小，之後由框架版面重新配置。
BOOL MFC_THISCALL MfcDialogBarCreate(MfcDialogBar *bar, MfcWindow *parent, LPCWSTR name, UINT style, UINT id) {
    MfcWindow *window = &bar->bar.window;
    bar->bar.bar_style = style & bar_all_styles;
    CREATESTRUCTW create;
    mfc_zero(&create, sizeof(create));
    create.lpszClass = mfc_class_control_bar;
    create.style = (LONG)(style | WS_CHILD);
    create.hMenu = (HMENU)(UINT_PTR)id;
    create.hInstance = AfxGetModuleState()->instance;
    create.hwndParent = parent ? parent->handle : NULL;
    if (!window->vtable->pre_create(window, &create))
        return FALSE;
    bar->template_name = name;
    AfxEndDeferRegisterClass(mfc_reg_commctls);
    AfxEndDeferRegisterClass(print_reg_commctls_new);
    const BOOL created = MfcWindowCreateDlg(window, name, parent);
    bar->template_name = NULL;
    if (!created)
        return FALSE;
    SetWindowLongW(window->handle, GWL_ID, (LONG)id);
    RECT rect = {0, 0, 0, 0};
    GetWindowRect(window->handle, &rect);
    bar->default_size.cx = rect.right - rect.left;
    bar->default_size.cy = rect.bottom - rect.top;
    MfcWindowModifyStyle(window, 0, WS_CLIPSIBLINGS, 0);
    if (!MfcWindowExecuteDlgInit(window, name))
        return FALSE;
    SetWindowPos(window->handle, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return TRUE;
}

static BOOL MFC_THISCALL dialog_bar_create_id(MfcDialogBar *bar, MfcWindow *parent, UINT resource, UINT style, UINT id) {
    return dialog_bar_methods(bar)->create(bar, parent, MAKEINTRESOURCEW(resource), style, id);
}

SIZE *MFC_THISCALL MfcDialogBarCalcFixedLayout(MfcControlBar *base, SIZE *out, BOOL stretch, BOOL horizontal) {
    const MfcDialogBar *bar = (const MfcDialogBar *)base;
    if (!stretch) {
        *out = bar->default_size;
    } else if (horizontal) {
        out->cx = bar_default_extent;
        out->cy = bar->default_size.cy;
    } else {
        out->cx = bar->default_size.cx;
        out->cy = bar_default_extent;
    }
    return out;
}

// WM_INITDIALOG：建立範本中的 OLE 控制項後載入動態版面；OLE 控制項建立失敗時不載入。
LRESULT MFC_THISCALL MfcDialogBarHandleInitDialog(MfcDialogBar *bar, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    MfcWindow *window = &bar->bar.window;
    MfcWindowDefault(window);
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    if (occ && bar->occ_info &&
        !occ->vtable->create_dialog_controls(occ, window, bar->template_name, bar->occ_info))
        return 0;
    MfcWindowLoadDynamicLayoutResource(window, bar->template_name);
    return 0;
}

void MFC_THISCALL MfcDialogBarOnUpdateCmdUI(MfcControlBar *bar, MfcFrameWindow *target, BOOL disable) {
    MfcWindowUpdateDialogControls(&bar->window, target, disable);
}

BOOL MFC_THISCALL MfcDialogBarSetOccDialogInfo(MfcWindow *window, MfcOccDialogInfo *info) {
    ((MfcDialogBar *)window)->occ_info = info;
    return TRUE;
}

const MfcMessageMap *WINAPI MfcDialogBarThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_INITDIALOG, 0, 0, 0, 14, MfcDialogBarHandleInitDialog},
        {0},
    };
    static const MfcMessageMap map = {MfcControlBarThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL dialog_bar_message_map(const void *object) {
    (void)object;
    return MfcDialogBarThisMessageMap();
}

// ---- vtable ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

static const MfcDialogVtable printing_dialog_vtable = {
    .window = {
        .runtime_class = MfcDialogGetRuntimeClass, .destroy = delete_printing_dialog,
        .on_command_message = MfcDialogOnCmdMsg, .message_map = MfcDialogMessageMap,
        .pre_translate = MfcDialogPreTranslateMessage, .check_auto_center = MfcDialogCheckAutoCenter,
        .set_occ_dialog_info = MfcDialogSetOccDialogInfo, .get_occ_dialog_info = MfcDialogGetOccDialogInfo,
        MFC_WINDOW_COMMON_METHODS,
    },
    .create_id = MfcDialogCreateId, .create = MfcDialogCreate,
    .create_indirect_handle = MfcDialogCreateIndirectHandle, .create_indirect = MfcDialogCreateIndirect,
    .do_modal = MfcDialogDoModal, .on_init_dialog = printing_dialog_on_init, .on_set_font = MfcDialogOnSetFontVirtual,
    .on_ok = MfcDialogOnOK, .on_cancel = printing_dialog_on_cancel, .pre_init_dialog = MfcDialogPreInitDialog,
};

static const MfcPreviewViewVtable preview_view_vtable = {
    .scroll = {
        .view = {
            .window = {
                .runtime_class = preview_view_runtime_class, .destroy = delete_preview_view,
                .message_map = preview_view_message_map,
                MFC_VIEW_WINDOW_METHODS,
                .calc_window_rect = MfcScrollViewCalcWindowRect,
            },
            MFC_VIEW_SLOTS,
            .on_scroll = MfcScrollViewOnScroll, .on_scroll_by = MfcScrollViewOnScrollBy,
            .on_prepare_dc = MfcPreviewViewOnPrepareDC, .on_activate_view = MfcPreviewViewOnActivateView,
            .on_draw = MfcPreviewViewOnDraw,
        },
        .get_wheel_scroll_distance = MfcScrollViewGetWheelScrollDistance,
    },
    .calc_scale_ratio = MfcPreviewViewCalcScaleRatio, .position_page = MfcPreviewViewPositionPage,
    .on_display_page_number = MfcPreviewViewOnDisplayPageNumber,
};

static const MfcDialogBarVtable dialog_bar_vtable = {
    .bar = {
        .window = {
            .runtime_class = dialog_bar_runtime_class, .destroy = delete_dialog_bar,
            .message_map = dialog_bar_message_map,
            MFC_CONTROL_BAR_WINDOW_METHODS,
            .set_occ_dialog_info = MfcDialogBarSetOccDialogInfo,
        },
        MFC_CONTROL_BAR_COMMON_SLOTS,
        .calc_fixed_layout = MfcDialogBarCalcFixedLayout, .calc_dynamic_layout = MfcControlBarCalcDynamicLayout,
        .on_update_cmd_ui = MfcDialogBarOnUpdateCmdUI,
        .do_paint = MfcControlBarDoPaint, .draw_borders = MfcControlBarDrawBorders,
        .is_dock_bar = (BOOL (MFC_THISCALL *)(const MfcControlBar *))MfcDefault_zero_0,
        .on_bar_style_change = (void (MFC_THISCALL *)(MfcControlBar *, DWORD, DWORD))MfcDefault_ret_8,
    },
    .create_id = dialog_bar_create_id, .create = MfcDialogBarCreate,
};

#pragma GCC diagnostic pop
