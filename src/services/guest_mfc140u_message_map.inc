// CWnd／CCmdTarget 的訊息路由：訊息對應分派（OnWndMsg）、命令路由（OnCmdMsg）、子控制項反射、
// CCmdUI 家族、CMenu、AUX_DATA（afxData）與 CWnd 預設訊息處理常式。
// 分派語義依 x86 MFC 14 的 AfxSig 編號與參數拆解（ABI 事實），以通用 thiscall 呼叫處理常式。

enum {
    mfc_reflect_base = 0xbc00,
    mfc_ocm_base = 0x2000,
    mfc_wm_ctlcolor = 0x0019,
    mfc_wm_activate_top_level = 0x036e,
    mfc_wm_command_help = 0x0365,
    mfc_wm_tablet_query_gesture = 0x02cc,
    mfc_cn_command = 0,
    mfc_cn_update_command_ui = -1,
    mfc_cn_event = -2,
    mfc_cn_ole_command = -3,
    mfc_id_help = 0xe146,
    mfc_id_default_help = 0xe147,
    mfc_idp_internal_failure = 0xf108,
    mfc_lock_window_message_cache = 7,
    mfc_message_cache_size = 512,
    mfc_tooltip_always_tip = 0x40000000,
    mfc_control_bar_set_status_text = 106,
    mfc_drop_target_revoke = 22,
    mfc_dispid_ambient_locale = -705,
};

void MfcDefault_ret_4(void);
void MfcDefault_one_0(void);
void MfcDefault_one_8(void);
void MfcDefault_zero_8(void);
void MfcDefault_zero_12(void);
void MfcDefault_zero_16(void);
void MfcDefault_zero_20(void);

BOOL __attribute__((thiscall)) MfcWindowOnWndMsg(MfcWindow *, UINT, WPARAM, LPARAM, LRESULT *);
BOOL __attribute__((thiscall)) MfcWindowOnCommand(MfcWindow *, WPARAM, LPARAM);
BOOL __attribute__((thiscall)) MfcWindowOnNotify(MfcWindow *, WPARAM, LPARAM, LRESULT *);
LRESULT __attribute__((thiscall)) MfcWindowWindowProc(MfcWindow *, UINT, WPARAM, LPARAM);
BOOL __attribute__((thiscall)) MfcCommandTargetOnCmdMsg(void *, UINT, int, void *, MfcCommandHandlerInfo *);
const MfcMessageMap *WINAPI MfcWindowThisMessageMap(void);
void WINAPI MfcWindowCancelToolTips(BOOL keys);

// AFX_CTLCOLOR 與 AFX_NOTIFY：MFC 內部把 WM_CTLCOLOR* 與 WM_NOTIFY 轉成的參數區塊。
typedef struct MfcControlColor { HWND window; HDC dc; UINT type; } MfcControlColor;
typedef struct MfcNotify { LRESULT *result; NMHDR *header; } MfcNotify;
// CDataExchange 的前段（UpdateData 建在堆疊上傳給 DoDataExchange）。
typedef struct MfcDataExchange { BOOL save; MfcWindow *window; UINT last_control; BOOL edit_last_control; } MfcDataExchange;

_Static_assert(sizeof(MfcControlColor) == 12 && sizeof(MfcNotify) == 8 && sizeof(MfcDataExchange) == 16,
               "x86 AFX_CTLCOLOR, AFX_NOTIFY and CDataExchange");

typedef void *(__attribute__((thiscall)) *MfcDeletingDestructor)(void *, UINT);

// CObject 衍生物件的 delete：呼叫第 1 個虛擬函式（scalar deleting destructor）。
static void delete_cobject(void *object) {
    if (object)
        ((MfcDeletingDestructor)(*(void *const *const *)object)[1])(object, 1);
}

static void *virtual_slot(const void *object, unsigned index) { return (*(void *const *const *)object)[index]; }

typedef UINT_PTR (__attribute__((thiscall)) *MfcHandler0)(void *);
typedef UINT_PTR (__attribute__((thiscall)) *MfcHandler1)(void *, UINT_PTR);
typedef UINT_PTR (__attribute__((thiscall)) *MfcHandler2)(void *, UINT_PTR, UINT_PTR);
typedef UINT_PTR (__attribute__((thiscall)) *MfcHandler3)(void *, UINT_PTR, UINT_PTR, UINT_PTR);
typedef UINT_PTR (__attribute__((thiscall)) *MfcHandler4)(void *, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR);

// 單一繼承的成員函式指標就是程式位址；thiscall 由被呼叫端清堆疊，參數個數必須與簽章一致。
static LRESULT invoke_handler(const void *method, void *target, unsigned count,
                              UINT_PTR a, UINT_PTR b, UINT_PTR c, UINT_PTR d) {
    const uintptr_t code = (uintptr_t)method;
    switch (count) {
    case 0: return (LRESULT)((MfcHandler0)code)(target);
    case 1: return (LRESULT)((MfcHandler1)code)(target, a);
    case 2: return (LRESULT)((MfcHandler2)code)(target, a, b);
    case 3: return (LRESULT)((MfcHandler3)code)(target, a, b, c);
    default: return (LRESULT)((MfcHandler4)code)(target, a, b, c, d);
    }
}

static MfcWindow *main_window(void) {
    MfcWinThread *thread = AfxGetThread();
    return thread && thread->vtable && thread->vtable->get_main_window ? thread->vtable->get_main_window(thread) : NULL;
}

static BOOL route_command(void *target, UINT id, int code, void *extra, MfcCommandHandlerInfo *info) {
    const MfcCommandTargetVtable *table = ((MfcCommandTarget *)target)->vtable;
    const MfcCommandMessage route = table && table->on_command_message ? table->on_command_message : MfcCommandTargetOnCmdMsg;
    return route(target, id, code, extra, info);
}

static LRESULT window_procedure(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam) {
    const MfcWindowVtable *table = window->vtable;
    return (table && table->window_proc ? table->window_proc : MfcWindowWindowProc)(window, message, wparam, lparam);
}

static void window_text_to_string(HWND handle, MfcString *text) {
    const int length = GetWindowTextLengthW(handle);
    WCHAR *buffer = string_prepare(text, length, string_wide);
    string_set_length(text, length, string_wide);
    GetWindowTextW(handle, buffer, length + 1);
    string_release_buffer(text, -1, string_wide);
}

// ---- AUX_DATA（afxData）：系統度量、色彩、游標與選單圓點點陣圖 ----

typedef struct MfcAuxData {
    int vscroll_width, hscroll_height, icon_width, icon_height, border_width, border_height;
    int pixels_x, pixels_y;
    HBRUSH window_frame_brush, button_face_brush;
    COLORREF button_face, button_shadow, button_highlight, button_text, window_frame;
    HCURSOR wait_cursor, arrow_cursor, help_cursor;
    HFONT status_font, tooltip_font;
    HBITMAP menu_dot;
} MfcAuxData;

_Static_assert(sizeof(MfcAuxData) == 84 && offsetof(MfcAuxData, window_frame_brush) == 32 &&
               offsetof(MfcAuxData, button_face) == 40 && offsetof(MfcAuxData, window_frame) == 56 &&
               offsetof(MfcAuxData, wait_cursor) == 60 && offsetof(MfcAuxData, status_font) == 72 &&
               offsetof(MfcAuxData, menu_dot) == 80, "x86 AUX_DATA");

MfcAuxData MfcAfxData;
static UINT mfc_drag_list_message;
static BOOL mfc_got_scroll_lines;

static void aux_update_metrics(MfcAuxData *data) {
    data->icon_width = GetSystemMetrics(SM_CXICON);
    data->icon_height = GetSystemMetrics(SM_CYICON);
    data->vscroll_width = GetSystemMetrics(SM_CXVSCROLL) + 1;
    data->hscroll_height = GetSystemMetrics(SM_CYHSCROLL) + 1;
    HDC screen = GetDC(NULL);
    data->pixels_x = GetDeviceCaps(screen, LOGPIXELSX);
    data->pixels_y = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(NULL, screen);
}

static void aux_update_colors(MfcAuxData *data) {
    data->button_face = GetSysColor(COLOR_BTNFACE);
    data->button_shadow = GetSysColor(COLOR_BTNSHADOW);
    data->button_highlight = GetSysColor(COLOR_BTNHIGHLIGHT);
    data->button_text = GetSysColor(COLOR_BTNTEXT);
    data->window_frame = GetSysColor(COLOR_WINDOWFRAME);
    data->button_face_brush = GetSysColorBrush(COLOR_BTNFACE);
    data->window_frame_brush = GetSysColorBrush(COLOR_WINDOWFRAME);
}

static void aux_data_attach(void) {
    MfcAuxData *data = &MfcAfxData;
    aux_update_metrics(data);
    data->window_frame_brush = data->button_face_brush = NULL;
    aux_update_colors(data);
    data->wait_cursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32514));
    data->arrow_cursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    data->border_width = data->border_height = 2;
    data->menu_dot = NULL;
    data->help_cursor = NULL;
    mfc_drag_list_message = RegisterWindowMessageW(L"commctrl_DragListMsg");
}

static void aux_data_detach(void) {
    if (MfcAfxData.menu_dot)
        DeleteObject(MfcAfxData.menu_dot);
    MfcAfxData.menu_dot = NULL;
}

// _AfxLoadDotBitmap：依核取記號大小畫置中的 2/4/4/4/2 圓點（單色、高位元組在前）。
static void load_dot_bitmap(void) {
    static const BYTE dot[5] = {0x06, 0x0f, 0x0f, 0x0f, 0x06};
    const LONG dimensions = GetMenuCheckMarkDimensions();
    int width = LOWORD(dimensions), height = HIWORD(dimensions);
    MFC_ENSURE(width > 4 && height > 5);
    if (width > 32)
        width = 32;
    const int words = (width + 15) >> 4;
    int shift = (width - 4) / 2 + words * 16 - width;
    if (shift > 12)
        shift = 12;
    if (height > 32)
        height = 32;
    BYTE bits[32 * 2 * sizeof(WORD)];
    memset(bits, 0xff, sizeof(bits));
    BYTE *out = &bits[words * 2 * ((height - 6) >> 1)];
    for (int row = 0; row < 5; ++row) {
        const WORD value = (WORD)~((DWORD)dot[row] << shift);
        out[0] = HIBYTE(value);
        out[1] = LOBYTE(value);
        out += words * 2;
    }
    MfcAfxData.menu_dot = CreateBitmap(width, height, 1, 1, bits);
    if (!MfcAfxData.menu_dot)
        MfcAfxData.menu_dot = LoadBitmapW(NULL, MAKEINTRESOURCEW(32739));
}

// ---- AfxFindMessageEntry 與訊息快取 ----

const MfcMessageMapEntry *WINAPI AfxFindMessageEntry(const MfcMessageMapEntry *entry, UINT message, UINT code, UINT id) {
    for (; entry->signature; ++entry)
        if (entry->message == message && entry->code == code && id >= entry->first_id && id <= entry->last_id)
            return entry;
    return NULL;
}

typedef struct MfcMessageCacheEntry {
    UINT message;
    const MfcMessageMapEntry *entry;
    const MfcMessageMap *map;
} MfcMessageCacheEntry;

static MfcMessageCacheEntry mfc_message_cache[mfc_message_cache_size];

// 擴充 DLL 卸載後它的訊息對應表位址不再有效，清空整個查表快取。
void WINAPI AfxResetMsgCache(void) {
    AfxLockGlobals(mfc_lock_window_message_cache);
    memset(mfc_message_cache, 0, sizeof(mfc_message_cache));
    AfxUnlockGlobals(mfc_lock_window_message_cache);
}

// 依起始訊息對應與訊息編號快取查表結果（含查無）；註冊訊息比對 *(UINT *)nSig。
static const MfcMessageMapEntry *find_window_entry(const MfcMessageMap *start, UINT message) {
    MfcMessageCacheEntry *cache = &mfc_message_cache[((UINT)(uintptr_t)start ^ message) & (mfc_message_cache_size - 1)];
    AfxLockGlobals(mfc_lock_window_message_cache);
    if (cache->message == message && cache->map == start) {
        const MfcMessageMapEntry *entry = cache->entry;
        AfxUnlockGlobals(mfc_lock_window_message_cache);
        return entry;
    }
    cache->message = message;
    cache->map = start;
    const MfcMessageMapEntry *found = NULL;
    for (const MfcMessageMap *map = start; map && map->base && !found; map = map->base()) {
        if (message < 0xc000) {
            found = AfxFindMessageEntry(map->entries, message, 0, 0);
            continue;
        }
        for (const MfcMessageMapEntry *entry = map->entries;
             (entry = AfxFindMessageEntry(entry, 0xc000, 0, 0)) != NULL; ++entry) {
            if (*(const UINT *)(uintptr_t)entry->signature == message) {
                found = entry;
                break;
            }
        }
    }
    cache->entry = found;
    AfxUnlockGlobals(mfc_lock_window_message_cache);
    return found;
}

// ---- CMenu ----

const MfcRuntimeClass *__attribute__((thiscall)) MfcMenuGetRuntimeClass(const MfcMenu *menu) {
    (void)menu;
    return &mfc_class_CMenu;
}

MfcMenu *WINAPI MfcMenuFromHandle(HMENU handle) { return handle_from(mfc_map_menu, handle); }
MfcMenu *WINAPI MfcMenuFromHandlePermanent(HMENU handle) { return handle_lookup_permanent(mfc_map_menu, handle); }

BOOL __attribute__((thiscall)) MfcMenuAttach(MfcMenu *menu, HMENU handle) {
    if (!handle)
        return FALSE;
    menu->handle = handle;
    handle_set_permanent(mfc_map_menu, handle, menu);
    return TRUE;
}

HMENU __attribute__((thiscall)) MfcMenuDetach(MfcMenu *menu) {
    const HMENU handle = menu->handle;
    if (handle)
        handle_remove_permanent(mfc_map_menu, handle);
    menu->handle = NULL;
    return handle;
}

BOOL __attribute__((thiscall)) MfcMenuDestroyMenu(MfcMenu *menu) {
    return menu->handle ? DestroyMenu(MfcMenuDetach(menu)) : FALSE;
}

static MfcMenu *__attribute__((thiscall)) menu_destroy(MfcMenu *menu, UINT flags) {
    MfcMenuDestroyMenu(menu);
    if (flags & 1)
        MfcOperatorDelete(menu);
    return menu;
}

static const MfcMenuVtable menu_vtable = {
    .runtime_class = MfcMenuGetRuntimeClass, .destroy = menu_destroy,
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},
    .draw_item = (void (__attribute__((thiscall)) *)(MfcMenu *, DRAWITEMSTRUCT *))MfcDefault_ret_4,
    .measure_item = (void (__attribute__((thiscall)) *)(MfcMenu *, MEASUREITEMSTRUCT *))MfcDefault_ret_4,
};

void *__cdecl MfcCMenuCreateObject(void) {
    MfcMenu *menu = MfcOperatorNew(sizeof(*menu));
    if (menu)
        *menu = (MfcMenu){.vtable = &menu_vtable};
    return menu;
}

int __attribute__((thiscall)) MfcMenuGetMenuString(const MfcMenu *menu, UINT item, MfcString *text, UINT flags) {
    const int length = GetMenuStringW(menu->handle, item, NULL, 0, flags);
    if (length > 0) {
        WCHAR *buffer = string_prepare(text, length + 1, string_wide);
        string_set_length(text, length + 1, string_wide);
        GetMenuStringW(menu->handle, item, buffer, length + 1, flags);
        string_release_buffer(text, -1, string_wide);
    } else {
        string_empty(text, string_wide);
    }
    return length;
}

// TrackPopupMenu 期間記住追蹤中的視窗與選單，WM_MEASUREITEM 由此找回彈出式選單。
static BOOL track_popup_menu(const MfcMenu *menu, UINT flags, int x, int y, const MfcWindow *owner,
                             const RECT *rect, TPMPARAMS *parameters, BOOL extended) {
    MfcThreadState *state = AfxGetThreadState();
    const HWND saved_window = state->tracking_window;
    const HMENU saved_menu = state->tracking_menu;
    state->tracking_window = owner ? owner->handle : NULL;
    state->tracking_menu = menu->handle;
    const BOOL result = extended
        ? TrackPopupMenuEx(menu->handle, flags, x, y, state->tracking_window, parameters)
        : TrackPopupMenu(menu->handle, flags, x, y, 0, state->tracking_window, rect);
    state->tracking_window = saved_window;
    state->tracking_menu = saved_menu;
    return result;
}

BOOL __attribute__((thiscall)) MfcMenuTrackPopupMenu(MfcMenu *menu, UINT flags, int x, int y,
                                                    MfcWindow *owner, const RECT *rect) {
    return track_popup_menu(menu, flags, x, y, owner, rect, NULL, FALSE);
}

BOOL __attribute__((thiscall)) MfcMenuTrackPopupMenuEx(MfcMenu *menu, UINT flags, int x, int y,
                                                      MfcWindow *owner, TPMPARAMS *parameters) {
    return track_popup_menu(menu, flags, x, y, owner, NULL, parameters, TRUE);
}

// ---- CCmdTarget::OnCmdMsg 與 _AfxDispatchCmdMsg ----

static BOOL null_guid_equal(const GUID *left, const GUID *right) {
    return (!left && !right) || (left && right && IsEqualGUID(left, right));
}

static BOOL dispatch_command(void *target, UINT id, const void *method, void *extra, UINT signature,
                             MfcCommandHandlerInfo *info) {
    if (info) {
        info->target = target;
        info->method = method;
        return TRUE;
    }
    BOOL result = TRUE;
    MfcNotify *notify = extra;
    MfcCommandUi *ui = extra;
    switch (signature) {
    case 58: invoke_handler(method, target, 0, 0, 0, 0, 0); break;
    case 59: result = (BOOL)invoke_handler(method, target, 0, 0, 0, 0, 0); break;
    case 60: invoke_handler(method, target, 1, id, 0, 0, 0); break;
    case 61: result = (BOOL)invoke_handler(method, target, 1, id, 0, 0, 0); break;
    case 62:
        MFC_ENSURE(notify);
        invoke_handler(method, target, 2, (UINT_PTR)notify->header, (UINT_PTR)notify->result, 0, 0);
        break;
    case 63:
        MFC_ENSURE(notify);
        result = (BOOL)invoke_handler(method, target, 2, (UINT_PTR)notify->header, (UINT_PTR)notify->result, 0, 0);
        break;
    case 64:
        MFC_ENSURE(notify);
        invoke_handler(method, target, 3, id, (UINT_PTR)notify->header, (UINT_PTR)notify->result, 0);
        break;
    case 65:
        MFC_ENSURE(notify);
        result = (BOOL)invoke_handler(method, target, 3, id, (UINT_PTR)notify->header, (UINT_PTR)notify->result, 0);
        break;
    case 66:
    case 67:
        MFC_ENSURE(ui);
        invoke_handler(method, target, signature == 66 ? 1 : 2, (UINT_PTR)ui, id, 0, 0);
        result = !ui->continue_routing;
        ui->continue_routing = FALSE;
        break;
    case 68: invoke_handler(method, target, 1, (UINT_PTR)extra, 0, 0, 0); break;
    case 69: result = (BOOL)invoke_handler(method, target, 1, (UINT_PTR)extra, 0, 0, 0); break;
    default: return FALSE;
    }
    return result;
}

BOOL __attribute__((thiscall)) MfcCommandTargetOnCmdMsg(void *object, UINT id, int code, void *extra,
                                                       MfcCommandHandlerInfo *info) {
    MfcCommandTarget *target = object;
    if (code == mfc_cn_event) {
        MfcOccManager *occ = AfxGetModuleState()->occ_manager;
        MFC_ENSURE(occ);
        return occ->vtable->on_event(occ, target, id, extra, info);
    }
    if (code == mfc_cn_ole_command) {
        MFC_ENSURE(extra);
        MfcOleCommandUi *ui = extra;
        const GUID *group = ui->command_group;
        BOOL result = FALSE;
        const MfcOleCommandMap *map = target->vtable->command_map ? target->vtable->command_map(target)
                                                                  : MfcCommandTargetThisOleCommandMap();
        for (; map && map->base && !result; map = map->base()) {
            for (const MfcOleCommandEntry *entry = map->entries; entry->ole_id && entry->command_id && !result; ++entry) {
                if (id == entry->ole_id && null_guid_equal(group, entry->group)) {
                    ui->ui.id = entry->command_id;
                    result = TRUE;
                }
            }
        }
        return result;
    }
    UINT message = 0;
    if (code != mfc_cn_update_command_ui) {
        message = HIWORD(code);
        code = LOWORD(code);
    }
    if (!message)
        message = WM_COMMAND;
    const MfcMessageMap *map = target->vtable->message_map ? target->vtable->message_map(target)
                                                           : MfcCommandTargetThisMessageMap();
    for (; map && map->base; map = map->base()) {
        const MfcMessageMapEntry *entry = AfxFindMessageEntry(map->entries, message, (UINT)code, id);
        if (entry)
            return dispatch_command(target, id, entry->method, extra, entry->signature, info);
    }
    return FALSE;
}

static void app_wait_cursor(int action) {
    MfcWinApp *app = current_app();
    if (app)
        mfc_app_vtable(app)->wait_cursor(app, action);
}

void __attribute__((thiscall)) MfcCommandTargetBeginWaitCursor(MfcCommandTarget *target) {
    (void)target;
    app_wait_cursor(1);
}

void __attribute__((thiscall)) MfcCommandTargetEndWaitCursor(MfcCommandTarget *target) {
    (void)target;
    app_wait_cursor(-1);
}

void __attribute__((thiscall)) MfcCommandTargetRestoreWaitCursor(MfcCommandTarget *target) {
    (void)target;
    app_wait_cursor(0);
}

// GetRoutingFrame／GetRoutingView 與其靜態版本共用：讀執行緒狀態的路由框架與檢視。
MfcWindow *WINAPI MfcCommandTargetGetRoutingFrame(void) { return AfxGetThreadState()->routing_frame; }
MfcWindow *WINAPI MfcCommandTargetGetRoutingView(void) { return AfxGetThreadState()->routing_view; }

// ---- CCmdUI 與 CTestCmdUI ----

void __attribute__((thiscall)) MfcCommandUiEnable(MfcCommandUi *ui, BOOL on);
void __attribute__((thiscall)) MfcCommandUiSetCheck(MfcCommandUi *ui, int check);
void __attribute__((thiscall)) MfcCommandUiSetRadio(MfcCommandUi *ui, BOOL on);
void __attribute__((thiscall)) MfcCommandUiSetText(MfcCommandUi *ui, LPCWSTR text);
void __attribute__((thiscall)) MfcTestCommandUiEnable(MfcCommandUi *ui, BOOL on);

static const MfcCommandUiVtable command_ui_vtable = {
    MfcCommandUiEnable, MfcCommandUiSetCheck, MfcCommandUiSetRadio, MfcCommandUiSetText,
};

static const MfcCommandUiVtable test_command_ui_vtable = {
    MfcTestCommandUiEnable,
    (void (__attribute__((thiscall)) *)(MfcCommandUi *, int))MfcDefault_ret_4,
    (void (__attribute__((thiscall)) *)(MfcCommandUi *, BOOL))MfcDefault_ret_4,
    (void (__attribute__((thiscall)) *)(MfcCommandUi *, LPCWSTR))MfcDefault_ret_4,
};

MfcCommandUi *__attribute__((thiscall)) MfcCommandUiConstruct(MfcCommandUi *ui) {
    *ui = (MfcCommandUi){.vtable = &command_ui_vtable};
    return ui;
}

MfcTestCommandUi *__attribute__((thiscall)) MfcTestCommandUiConstruct(MfcTestCommandUi *ui) {
    MfcCommandUiConstruct(&ui->ui);
    ui->ui.vtable = &test_command_ui_vtable;
    ui->enabled = TRUE;
    return ui;
}

void __attribute__((thiscall)) MfcTestCommandUiEnable(MfcCommandUi *ui, BOOL on) {
    ((MfcTestCommandUi *)ui)->enabled = on;
    ui->enable_changed = TRUE;
}

void __attribute__((thiscall)) MfcCommandUiEnable(MfcCommandUi *ui, BOOL on) {
    if (ui->menu) {
        if (ui->sub_menu)
            return;
        MFC_ENSURE(ui->index < ui->index_max);
        EnableMenuItem(ui->menu->handle, ui->index, MF_BYPOSITION | (on ? MF_ENABLED : MF_DISABLED | MF_GRAYED));
    } else {
        MFC_ENSURE(ui->other);
        // 停用持有焦點的控制項前先把焦點移到下一個控制項。
        if (!on && GetFocus() == ui->other->handle) {
            MfcWindow *parent = MfcWindowFromHandle(GetParent(ui->other->handle));
            if (parent)
                SendMessageW(parent->handle, WM_NEXTDLGCTL, 0, FALSE);
        }
        MfcWindowEnable(ui->other, on);
    }
    ui->enable_changed = TRUE;
}

void __attribute__((thiscall)) MfcCommandUiSetCheck(MfcCommandUi *ui, int check) {
    if (ui->menu) {
        if (ui->sub_menu)
            return;
        MFC_ENSURE(ui->index < ui->index_max);
        CheckMenuItem(ui->menu->handle, ui->index, MF_BYPOSITION | (check ? MF_CHECKED : MF_UNCHECKED));
    } else {
        MFC_ENSURE(ui->other);
        if (SendMessageW(ui->other->handle, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON)
            SendMessageW(ui->other->handle, BM_SETCHECK, (WPARAM)check, 0);
    }
}

void __attribute__((thiscall)) MfcCommandUiSetRadio(MfcCommandUi *ui, BOOL on) {
    ui->vtable->set_check(ui, on ? 1 : 0);
    if (!ui->menu || ui->sub_menu)
        return;
    MFC_ENSURE(ui->index < ui->index_max);
    if (!MfcAfxData.menu_dot)
        load_dot_bitmap();
    if (MfcAfxData.menu_dot)
        SetMenuItemBitmaps(ui->menu->handle, ui->index, MF_BYPOSITION, NULL, MfcAfxData.menu_dot);
}

void WINAPI AfxSetWindowText(HWND control, LPCWSTR text) {
    MFC_ENSURE(control);
    MFC_ENSURE(text);
    const int length = lstrlenW(text);
    WCHAR old[256] = {0};
    // 文字不變時不重設，減少控制項閃爍。
    if (length > 256 || GetWindowTextW(control, old, 256) != length || lstrcmpW(old, text) != 0)
        SetWindowTextW(control, text);
}

void __attribute__((thiscall)) MfcCommandUiSetText(MfcCommandUi *ui, LPCWSTR text) {
    MFC_ENSURE(text);
    if (ui->menu) {
        if (ui->sub_menu)
            return;
        MFC_ENSURE(ui->index < ui->index_max);
        MENUITEMINFOW item = {.cbSize = sizeof(item), .fMask = MIIM_STRING, .dwTypeData = (LPWSTR)text};
        SetMenuItemInfoW(ui->menu->handle, ui->index, TRUE, &item);
    } else {
        MFC_ENSURE(ui->other);
        AfxSetWindowText(ui->other->handle, text);
    }
}

BOOL __attribute__((thiscall)) MfcCommandUiDoUpdate(MfcCommandUi *ui, void *target, BOOL disable_without_handler) {
    if (!ui->id || LOWORD(ui->id) == 0xffff)
        return TRUE;
    MFC_ENSURE(target);
    ui->enable_changed = FALSE;
    const BOOL result = route_command(target, ui->id, mfc_cn_update_command_ui, ui, NULL);
    if (disable_without_handler && !ui->enable_changed) {
        MfcCommandHandlerInfo info = {NULL, NULL};
        const BOOL handler = route_command(target, ui->id, mfc_cn_command, ui, &info);
        ui->vtable->enable(ui, handler);
    }
    return result;
}

_Static_assert(sizeof(MENUITEMINFOW) == 0x30, "x86 MENUITEMINFOW");

// ---- 子控制項反射 ----

BOOL __attribute__((thiscall)) MfcWindowReflectChildNotify(MfcWindow *window, UINT message, WPARAM wparam,
                                                          LPARAM lparam, LRESULT *result) {
    switch (message) {
    case WM_HSCROLL:
    case WM_VSCROLL:
    case WM_PARENTNOTIFY:
    case WM_DRAWITEM:
    case WM_MEASUREITEM:
    case WM_DELETEITEM:
    case WM_VKEYTOITEM:
    case WM_CHARTOITEM:
    case WM_COMPAREITEM:
        return MfcWindowOnWndMsg(window, mfc_reflect_base + message, wparam, lparam, result);
    case WM_COMMAND:
        if (MfcCommandTargetOnCmdMsg(window, 0, (int)MAKELONG(HIWORD(wparam), mfc_reflect_base + WM_COMMAND), NULL, NULL)) {
            if (result)
                *result = 1;
            return TRUE;
        }
        return FALSE;
    case WM_NOTIFY: {
        NMHDR *header = (NMHDR *)lparam;
        MfcNotify notify = {result, header};
        return MfcCommandTargetOnCmdMsg(window, 0, (int)MAKELONG(header->code, mfc_reflect_base + WM_NOTIFY), &notify, NULL);
    }
    default:
        if (message >= WM_CTLCOLORMSGBOX && message <= WM_CTLCOLORSTATIC) {
            MfcControlColor color = {NULL, (HDC)wparam, message - WM_CTLCOLORMSGBOX};
            LRESULT local = 0;
            LRESULT *out = result ? result : &local;
            BOOL handled = MfcWindowOnWndMsg(window, mfc_reflect_base + mfc_wm_ctlcolor, 0, (LPARAM)&color, out);
            if (!*out)
                handled = FALSE;
            return handled;
        }
        return FALSE;
    }
}

BOOL __attribute__((thiscall)) MfcWindowOnChildNotify(MfcWindow *window, UINT message, WPARAM wparam,
                                                     LPARAM lparam, LRESULT *result) {
    if (window->control_site) {
        // OLE 控制項先收到原始 OCM_ 訊息；WM_CTLCOLOR* 回傳 NULL 表示繼續路由。
        const LRESULT value = SendMessageW(window->handle, mfc_ocm_base + message, wparam, lparam);
        if (message >= WM_CTLCOLORMSGBOX && message <= WM_CTLCOLORSTATIC && !value)
            return FALSE;
        if (result)
            *result = value;
        return TRUE;
    }
    return MfcWindowReflectChildNotify(window, message, wparam, lparam, result);
}

BOOL WINAPI MfcWindowReflectLastMsg(HWND child, LRESULT *result) {
    MfcWindow *window = MfcWindowFromHandlePermanent(child);
    if (window)
        return MfcWindowSendChildNotifyLastMsg(window, result);
    MfcWindow *parent = MfcWindowFromHandlePermanent(GetParent(child));
    MfcControlContainer *container = parent ? parent->control_container : NULL;
    MfcControlSite *site = container ? MfcPointerMapGetValueAt((const MfcMap *)container->site_map, child) : NULL;
    if (!site)
        return FALSE;
    MfcWindow temporary;
    MfcWindowInit(&temporary);
    temporary.handle = child;
    temporary.control_site = site;
    const LRESULT handled = MfcWindowSendChildNotifyLastMsg(&temporary, result);
    temporary.handle = NULL;
    temporary.control_site = NULL;
    MfcWindowDestroy(&temporary);
    return handled != 0;
}

// ---- CWnd::OnWndMsg ----

// _AfxHandleActivate：頂層父視窗改變時送 WM_ACTIVATETOPLEVEL。
static void handle_activate(MfcWindow *window, WPARAM state, MfcWindow *other) {
    if (MfcWindowGetStyle(window) & WS_CHILD)
        return;
    MfcWindow *top = MfcWindowGetTopLevelParent(window);
    if (!top)
        return;
    MfcWindow *other_top = other && IsWindow(other->handle) ? MfcWindowGetTopLevelParent(other) : NULL;
    if (other && IsWindow(other->handle) && other_top && other_top->handle == top->handle)
        return;
    HWND windows[2] = {window->handle, other ? other->handle : NULL};
    SendMessageW(top->handle, mfc_wm_activate_top_level, state, (LPARAM)windows);
}

// _AfxHandleSetCursor：在停用區按滑鼠時把最後作用中的彈出視窗帶到前景。
static BOOL handle_set_cursor(MfcWindow *window, UINT hit, UINT message) {
    if (hit != (UINT)HTERROR || (message != WM_LBUTTONDOWN && message != WM_MBUTTONDOWN && message != WM_RBUTTONDOWN))
        return FALSE;
    MfcWindow *top = MfcWindowGetTopLevelParent(window);
    MfcWindow *last = top ? MfcWindowFromHandle(GetLastActivePopup(top->handle)) : NULL;
    if (!last || last->handle == GetForegroundWindow() || !MfcWindowIsEnabled(last))
        return FALSE;
    SetForegroundWindow(last->handle);
    return TRUE;
}

#define MFC_LO(value) ((UINT_PTR)LOWORD(value))
#define MFC_HI(value) ((UINT_PTR)HIWORD(value))
#define MFC_SLO(value) ((UINT_PTR)(INT_PTR)(short)LOWORD(value))
#define MFC_SHI(value) ((UINT_PTR)(INT_PTR)(short)HIWORD(value))
#define MFC_WND(value) ((UINT_PTR)MfcWindowFromHandle((HWND)(value)))
#define MFC_DC(value) ((UINT_PTR)MfcDCFromHandle((HDC)(value)))
#define MFC_MENU(value) ((UINT_PTR)MfcMenuFromHandle((HMENU)(value)))
#define MFC_GDI(value) ((UINT_PTR)MfcGdiObjectFromHandle((HGDIOBJ)(value)))
#define MFC_CALL(count, a, b, c, d) invoke_handler(method, window, count, (UINT_PTR)(a), (UINT_PTR)(b), \
                                                   (UINT_PTR)(c), (UINT_PTR)(d))

// AFX_CTLCOLOR 分派：暫時 CDC／CWnd 只借用控制代碼，不登錄也不釋放。
static LRESULT dispatch_control_color(MfcWindow *window, const void *method, const MfcControlColor *color, BOOL reflect) {
    MfcDC dc;
    MfcDCConstruct(&dc);
    dc.handle = color->dc;
    LRESULT result;
    if (reflect) {
        result = MFC_CALL(2, &dc, color->type, 0, 0);
    } else {
        MfcWindow temporary;
        MfcWindowInit(&temporary);
        temporary.handle = color->window;
        MfcWindow *control = MfcWindowFromHandlePermanent(color->window);
        if (!control) {
            MfcControlContainer *container = window->control_container;
            if (container)
                temporary.control_site = MfcPointerMapGetValueAt((const MfcMap *)container->site_map, color->window);
            control = &temporary;
        }
        result = MFC_CALL(3, &dc, control, color->type, 0);
        temporary.handle = NULL;
        temporary.control_site = NULL;
        MfcWindowDestroy(&temporary);
    }
    dc.handle = NULL;
    MfcDCDestruct(&dc);
    return result;
}

// 依 AfxSig 拆解 wParam／lParam 呼叫處理常式；回傳 FALSE 表示訊息應繼續交給預設處理。
static BOOL dispatch_window_entry(MfcWindow *window, const MfcMessageMapEntry *entry, WPARAM w, LPARAM l,
                                  LRESULT *result) {
    const void *method = entry->method;
    LRESULT r = 0;
    switch (entry->signature) {
    case 1: r = MFC_CALL(1, MFC_DC(w), 0, 0, 0); break;
    case 2: case 3: case 4: r = MFC_CALL(1, w, 0, 0, 0); break;
    case 5: r = MFC_CALL(3, MFC_WND(w), MFC_LO(l), MFC_HI(l), 0); break;
    case 6: r = MFC_CALL(2, MFC_WND(w), l, 0, 0); break;
    case 7: r = MFC_CALL(1, l, 0, 0, 0); break;
    case 8: r = dispatch_control_color(window, method, (const MfcControlColor *)l, FALSE); break;
    case 9: r = dispatch_control_color(window, method, (const MfcControlColor *)l, TRUE); break;
    case 10: r = MFC_CALL(3, MFC_LO(w), MFC_WND(l), MFC_HI(w), 0); break;
    case 11: r = MFC_CALL(2, MFC_LO(w), MFC_HI(w), 0, 0); break;
    case 12: r = MFC_CALL(3, MFC_WND(w), MFC_LO(l), MFC_HI(l), 0); break;
    case 13: r = MFC_CALL(1, l, 0, 0, 0); break;
    case 14: r = MFC_CALL(2, w, l, 0, 0); break;
    case 15: r = MFC_CALL(3, MFC_LO(w), MFC_HI(w), MFC_MENU(l), 0); break;
    case 16: case 18: case 22: case 31: case 46: case 51: case 77: case 84: case 85:
        MFC_CALL(2, w, l, 0, 0);
        break;
    case 17: case 20: case 21: MFC_CALL(1, w, 0, 0, 0); break;
    case 19: MFC_CALL(0, 0, 0, 0, 0); break;
    case 23: MFC_CALL(2, MFC_LO(w), MFC_HI(w), 0, 0); break;
    case 24: MFC_CALL(2, MFC_SLO(l), MFC_SHI(l), 0, 0); break;
    case 25: case 26: MFC_CALL(3, w, MFC_LO(l), MFC_HI(l), 0); break;
    case 27: MFC_CALL(2, w, MFC_WND(l), 0, 0); break;
    case 28: case 29: r = MFC_CALL(1, w, 0, 0, 0); break;
    case 30: case 41: case 50: case 89: r = MFC_CALL(0, 0, 0, 0, 0); break;
    case 32: MFC_CALL(3, window->handle == (HWND)l, MFC_WND(l), MFC_WND(w), 0); break;
    case 33: MFC_CALL(1, MFC_DC(w), 0, 0, 0); break;
    case 34: MFC_CALL(1, MFC_MENU(w), 0, 0, 0); break;
    case 35: MFC_CALL(3, MFC_MENU(w), MFC_SLO(l), MFC_SHI(l), 0); break;
    case 36: MFC_CALL(1, MFC_WND(w), 0, 0, 0); break;
    case 37: MFC_CALL(1, MFC_WND(l), 0, 0, 0); break;
    case 38: MFC_CALL(3, MFC_WND(w), MFC_LO(l), MFC_HI(l), 0); break;
    case 39: MFC_CALL(3, MFC_WND(w), MFC_SLO(l), MFC_SHI(l), 0); break;
    case 40: case 93: MFC_CALL(2, MFC_WND(w), l, 0, 0); break;
    case 42: MFC_CALL(3, MFC_LO(w), MFC_WND(l), MFC_HI(w), 0); break;
    case 43: MFC_CALL(3, MFC_SLO(w), MFC_SHI(w), MFC_WND(l), 0); break;
    case 44: MFC_CALL(2, MFC_SLO(w), MFC_SHI(w), 0, 0); break;
    case 45: case 52: MFC_CALL(1, l, 0, 0, 0); break;
    case 47: case 55: case 83:
        MFC_CALL(2, w, l, 0, 0);
        r = TRUE;
        break;
    case 48: case 80: case 90: case 92: case 94: r = MFC_CALL(2, w, l, 0, 0); break;
    case 49: case 71: case 91: r = MFC_CALL(2, MFC_SLO(l), MFC_SHI(l), 0, 0); break;
    case 53: MFC_CALL(3, MFC_LO(w), MFC_HI(w), l, 0); break;
    case 54: MFC_CALL(3, w, MFC_SLO(l), MFC_SHI(l), 0); break;
    case 56:
        r = MFC_CALL(4, MFC_LO(w), MFC_SHI(w), MFC_SLO(l), MFC_SHI(l));
        if (!r)
            return FALSE;
        break;
    case 57: MFC_CALL(4, MFC_LO(w), MFC_SHI(w), MFC_SLO(l), MFC_SHI(l)); break;
    case 70:
        r = MFC_CALL(0, 0, 0, 0, 0);
        if (r)
            return FALSE;
        break;
    case 72: r = MFC_CALL(2, MFC_WND(w), l, 0, 0); break;
    case 73: MFC_CALL(2, w, MFC_MENU(l), 0, 0); break;
    case 74: r = MFC_CALL(2, w, MFC_MENU(l), 0, 0); break;
    case 75: case 87: r = MFC_CALL(1, l, 0, 0, 0); break;
    case 76: MFC_CALL(2, MFC_MENU(w), l, 0, 0); break;
    case 78:
        MFC_CALL(4, MFC_WND(w), MFC_HI(l) & 0x0fff, MFC_HI(l) & 0xf000, MFC_LO(l));
        r = TRUE;
        break;
    case 79: MFC_CALL(2, w & 0xff, l, 0, 0); break;
    case 81:
        MFC_CALL(4, MFC_LO(w), MFC_HI(w), MFC_SLO(l), MFC_SHI(l));
        r = TRUE;
        break;
    case 82:
        MFC_CALL(4, MFC_SLO(w), MFC_HI(w), MFC_SLO(l), MFC_SHI(l));
        r = TRUE;
        break;
    case 86: r = MFC_CALL(2, MFC_DC(w), l, 0, 0); break;
    case 88: MFC_CALL(2, MFC_GDI(w), MFC_LO(l), 0, 0); break;
    default:
        // 58～69 是命令／通知簽章，不經 OnWndMsg 呼叫；未知簽章同樣視為已處理。
        break;
    }
    *result = r;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcWindowOnWndMsg(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam,
                                                LRESULT *out) {
    LRESULT result = 0;
    const MfcWindowVtable *table = window->vtable;
    if (message == WM_COMMAND) {
        const BOOL handled = table && table->on_command ? table->on_command(window, wparam, lparam)
                                                        : MfcWindowOnCommand(window, wparam, lparam);
        if (!handled)
            return FALSE;
        result = 1;
        goto done;
    }
    // WM_CREATE 時的動態版面初始化屬 CMFCDynamicLayout 家族；目前不會建立該物件。
    if (message == WM_NOTIFY) {
        const NMHDR *header = (const NMHDR *)lparam;
        if (!header || !header->hwndFrom)
            return FALSE;
        const BOOL handled = table && table->on_notify ? table->on_notify(window, wparam, lparam, &result)
                                                       : MfcWindowOnNotify(window, wparam, lparam, &result);
        if (!handled)
            return FALSE;
        goto done;
    }
    if (message == WM_ACTIVATE)
        handle_activate(window, wparam, MfcWindowFromHandle((HWND)lparam));
    if (message == WM_SETCURSOR && handle_set_cursor(window, (UINT)(int)(short)LOWORD(lparam), HIWORD(lparam))) {
        result = 1;
        goto done;
    }
    MfcControlContainer *container = window->control_container;
    if (container && container->windowless_controls > 0 &&
        ((message >= WM_MOUSEFIRST && message <= 0x0209) || (message >= WM_KEYFIRST && message <= WM_IME_KEYLAST) ||
         (message >= WM_IME_SETCONTEXT && message <= WM_IME_KEYUP)) &&
        container->vtable->handle_windowless_message(container, message, wparam, lparam, &result))
        goto done;
    if (message == WM_SIZE && window->dynamic_layout && table && table->resize_dynamic_layout)
        table->resize_dynamic_layout(window);

    const MfcMessageMap *start = table && table->message_map ? table->message_map(window) : MfcWindowThisMessageMap();
    const MfcMessageMapEntry *entry = start ? find_window_entry(start, message) : NULL;
    if (!entry)
        return FALSE;
    if (message >= 0xc000)
        result = invoke_handler(entry->method, window, 2, wparam, (UINT_PTR)lparam, 0, 0);
    else if (!dispatch_window_entry(window, entry, wparam, lparam, &result))
        return FALSE;
done:
    if (out)
        *out = result;
    return TRUE;
}

LRESULT __attribute__((thiscall)) MfcWindowWindowProc(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam) {
    LRESULT result = 0;
    const MfcWindowVtable *table = window->vtable;
    const BOOL handled = table && table->window_message ? table->window_message(window, message, wparam, lparam, &result)
                                                        : MfcWindowOnWndMsg(window, message, wparam, lparam, &result);
    if (handled)
        return result;
    return (table && table->default_proc ? table->default_proc : MfcWindowDefWindowProc)(window, message, wparam, lparam);
}

BOOL __attribute__((thiscall)) MfcWindowOnCommand(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    const UINT id = LOWORD(wparam);
    const HWND control = (HWND)lparam;
    int code = HIWORD(wparam);
    if (!control) {
        if (!id)
            return FALSE;
        // 命令可能在送達前已被停用：先以 CTestCmdUI 詢問。
        MfcTestCommandUi state;
        MfcTestCommandUiConstruct(&state);
        state.ui.id = id;
        route_command(window, id, mfc_cn_update_command_ui, &state, NULL);
        if (!state.enabled)
            return TRUE;
        code = mfc_cn_command;
    } else {
        if (AfxGetThreadState()->lockout_notify_window == window->handle)
            return TRUE;
        if (MfcWindowReflectLastMsg(control, NULL))
            return TRUE;
        if (!id)
            return FALSE;
    }
    return route_command(window, id, code, NULL, NULL);
}

BOOL __attribute__((thiscall)) MfcWindowOnNotify(MfcWindow *window, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    (void)wparam;
    NMHDR *header = (NMHDR *)lparam;
    const HWND control = header->hwndFrom;
    const UINT id = (UINT)GetDlgCtrlID(control);
    if (AfxGetThreadState()->lockout_notify_window == window->handle)
        return TRUE;
    if (MfcWindowReflectLastMsg(control, result))
        return TRUE;
    MfcNotify notify = {result, header};
    return route_command(window, id, (int)MAKELONG(header->code, WM_NOTIFY), &notify, NULL);
}

// ---- 訊息工具 ----

const MSG *WINAPI MfcWindowGetCurrentMessage(void) {
    MfcThreadState *state = AfxGetThreadState();
    const DWORD position = GetMessagePos();
    state->last_sent_message.time = (DWORD)GetMessageTime();
    state->last_sent_message.pt = (POINT){(SHORT)LOWORD(position), (SHORT)HIWORD(position)};
    return &state->last_sent_message;
}

void WINAPI MfcWindowSendMessageToDescendants(HWND parent, UINT message, WPARAM wparam, LPARAM lparam,
                                              BOOL deep, BOOL permanent_only) {
    for (HWND child = GetTopWindow(parent); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (permanent_only) {
            MfcWindow *window = MfcWindowFromHandlePermanent(child);
            if (window)
                MfcAfxCallWindowProc(window, window->handle, message, wparam, lparam);
        } else {
            SendMessageW(child, message, wparam, lparam);
        }
        if (deep && GetTopWindow(child))
            MfcWindowSendMessageToDescendants(child, message, wparam, lparam, deep, permanent_only);
    }
}

static void forward_current_message(MfcWindow *window) {
    if (MfcWindowGetStyle(window) & WS_CHILD)
        return;
    const MSG *current = MfcWindowGetCurrentMessage();
    MfcWindowSendMessageToDescendants(window->handle, current->message, current->wParam, current->lParam, TRUE, TRUE);
}

void WINAPI MfcWindowCancelToolTips(BOOL keys) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    MfcWindow *tip = state->tool_tip;
    if (tip && tip->handle)
        SendMessageW(tip->handle, TTM_ACTIVATE, FALSE, 0);
    MfcWindow *status = state->last_status;
    if (keys && status && GetKeyState(VK_LBUTTON) >= 0)
        ((void (__attribute__((thiscall)) *)(MfcWindow *, INT_PTR))virtual_slot(status, mfc_control_bar_set_status_text))(
            status, -1);
}

BOOL __attribute__((thiscall)) MfcWindowPreTranslateMessage(MfcWindow *window, MSG *message) {
    const MfcModuleState *module = window->module ? window->module : AfxGetModuleState();
    void (WINAPI *filter)(MSG *, MfcWindow *) = (void (WINAPI *)(MSG *, MfcWindow *))module->tooltip_filter;
    if (filter)
        filter(message, window);
    return FALSE;
}

BOOL __attribute__((thiscall)) MfcWindowIsDialogMessage(MfcWindow *window, MSG *message) {
    if (window->flags & MFC_WF_OLECTLCONTAINER) {
        MfcOccManager *occ = AfxGetModuleState()->occ_manager;
        if (occ)
            return occ->vtable->is_dialog_message(occ, window, message);
    }
    return IsDialogMessageW(window->handle, message);
}

BOOL __attribute__((thiscall)) MfcWindowPreTranslateInput(MfcWindow *window, MSG *message) {
    if ((message->message < WM_KEYFIRST || message->message > 0x0109) &&
        (message->message < WM_MOUSEFIRST || message->message > 0x0209))
        return FALSE;
    return MfcWindowIsDialogMessage(window, message);
}

// ---- 視窗文字、對話方塊項目與焦點 ----

int __attribute__((thiscall)) MfcWindowGetWindowTextLength(const MfcWindow *window) {
    MFC_ENSURE(IsWindow(window->handle) || window->control_site);
    MfcControlSite *site = window->control_site;
    if (!site)
        return GetWindowTextLengthW(window->handle);
    MfcString text;
    MfcStringInit(&text);
    site->vtable->get_window_text(site, &text);
    const int length = MfcStringGetLength(&text);
    MfcStringDestroy(&text);
    return length;
}

void __attribute__((thiscall)) MfcWindowGetWindowTextString(const MfcWindow *window, MfcString *text) {
    MFC_ENSURE(IsWindow(window->handle) || window->control_site);
    MfcControlSite *site = window->control_site;
    if (site)
        site->vtable->get_window_text(site, text);
    else
        window_text_to_string(window->handle, text);
}

void __attribute__((thiscall)) MfcWindowSetWindowText(MfcWindow *window, LPCWSTR text) {
    MFC_ENSURE(window);
    MFC_ENSURE(IsWindow(window->handle) || window->control_site);
    MfcControlSite *site = window->control_site;
    if (site)
        site->vtable->set_window_text(site, text);
    else
        SetWindowTextW(window->handle, text);
}

int __attribute__((thiscall)) MfcWindowGetDialogItemTextString(const MfcWindow *window, int id, MfcString *text) {
    string_empty(text, string_wide);
    if (!window->control_container) {
        const HWND item = GetDlgItem(window->handle, id);
        if (item)
            window_text_to_string(item, text);
    } else {
        MfcWindow *item = MfcWindowGetDialogItem(window, id);
        if (item)
            MfcWindowGetWindowTextString(item, text);
    }
    return MfcStringGetLength(text);
}

void __attribute__((thiscall)) MfcWindowSetDialogItemText(MfcWindow *window, int id, LPCWSTR text) {
    MfcControlContainer *container = window->control_container;
    if (container)
        container->vtable->set_dialog_item_text(container, id, text);
    else
        SetDlgItemTextW(window->handle, id, text);
}

LRESULT __attribute__((thiscall)) MfcWindowSendDialogItemMessage(MfcWindow *window, int id, UINT message,
                                                                WPARAM wparam, LPARAM lparam) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->send_dialog_item_message(container, id, message, wparam, lparam)
                     : SendDlgItemMessageW(window->handle, id, message, wparam, lparam);
}

void __attribute__((thiscall)) MfcWindowCheckDialogButton(MfcWindow *window, int id, UINT check) {
    MfcControlContainer *container = window->control_container;
    if (container)
        container->vtable->check_dialog_button(container, id, check);
    else
        CheckDlgButton(window->handle, id, check);
}

MfcWindow *__attribute__((thiscall)) MfcWindowSetFocus(MfcWindow *window) {
    MfcControlSite *site = window->control_site;
    if (site)
        return site->vtable->set_focus(site);
    MfcWindow *parent = MfcWindowFromHandle(GetParent(window->handle));
    if (parent && parent->control_container)
        parent->control_container->focus_site = NULL;
    return MfcWindowFromHandle(SetFocus(window->handle));
}

MfcMenu *__attribute__((thiscall)) MfcWindowGetMenu(const MfcWindow *window) {
    return MfcMenuFromHandle(GetMenu(window->handle));
}

void __attribute__((thiscall)) MfcWindowActivateTopParent(MfcWindow *window) {
    const HWND active = GetForegroundWindow();
    if (active && (active == window->handle || IsChild(active, window->handle)))
        return;
    MfcWindow *top = MfcWindowGetTopLevelParent(window);
    MFC_ENSURE(top);
    SetForegroundWindow(top->handle);
}

// ---- UpdateData 與 UpdateDialogControls ----

typedef struct MfcDataExchangeCall { MfcWindow *window; MfcDataExchange *exchange; } MfcDataExchangeCall;

static void data_exchange_call(void *context) {
    MfcDataExchangeCall *call = context;
    const MfcWindowVtable *table = call->window->vtable;
    if (table && table->do_data_exchange)
        table->do_data_exchange(call->window, call->exchange);
}

BOOL __attribute__((thiscall)) MfcWindowUpdateData(MfcWindow *window, BOOL save) {
    MfcDataExchange exchange = {save, window, 0, FALSE};
    MfcThreadState *state = AfxGetThreadState();
    const HWND saved_lockout = state->lockout_notify_window;
    state->lockout_notify_window = window->handle;
    MfcDataExchangeCall call = {window, &exchange};
    MfcException *exception = mfc_call_guarded(data_exchange_call, &call, NULL);
    BOOL ok = TRUE;
    if (exception) {
        ok = FALSE;
        // 驗證失敗（CUserException）時使用者已收到提示；其他例外先回報內部錯誤。兩者都在此刪除。
        const MfcRuntimeClass *runtime = exception->vtable->runtime_class(exception);
        if (!MfcClassIsDerivedFrom(runtime, &mfc_class_CUserException))
            exception->vtable->report_error(exception, MB_ICONEXCLAMATION, mfc_idp_internal_failure);
        MfcExceptionDelete(exception);
    }
    state->lockout_notify_window = saved_lockout;
    return ok;
}

void __attribute__((thiscall)) MfcWindowUpdateDialogControls(MfcWindow *window, void *target, BOOL disable_without_handler) {
    MfcCommandUi state;
    MfcCommandUiConstruct(&state);
    MfcWindow temporary;
    MfcWindowInit(&temporary);
    for (HWND child = GetTopWindow(window->handle); child; child = GetWindow(child, GW_HWNDNEXT)) {
        temporary.handle = child;
        state.id = (UINT)GetDlgCtrlID(child);
        state.other = &temporary;
        MfcWindow *permanent = MfcWindowFromHandlePermanent(child);
        if (permanent && MfcCommandTargetOnCmdMsg(permanent, 0, (int)MAKELONG(0xffff, mfc_reflect_base + WM_COMMAND),
                                                  &state, NULL))
            continue;
        if (MfcCommandTargetOnCmdMsg(window, state.id, mfc_cn_update_command_ui, &state, NULL))
            continue;
        BOOL disable = disable_without_handler;
        if (disable) {
            if (!(SendMessageW(child, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON)) {
                disable = FALSE;
            } else {
                const UINT style = MfcWindowGetStyle(&temporary) & 0x0f;
                if (style == BS_AUTOCHECKBOX || style == BS_AUTO3STATE || style == BS_GROUPBOX || style == BS_AUTORADIOBUTTON)
                    disable = FALSE;
            }
        }
        MfcCommandUiDoUpdate(&state, target, disable);
    }
    temporary.handle = NULL;
    MfcWindowDestroy(&temporary);
}

// ---- 觸控與手勢 ----

BOOL __attribute__((thiscall)) MfcWindowRegisterTouchWindow(MfcWindow *window, BOOL enable, ULONG flags) {
    window->touch_registered = FALSE;
    if (!enable)
        return UnregisterTouchWindow(window ? window->handle : NULL);
    window->touch_registered = RegisterTouchWindow(window->handle, flags);
    return window->touch_registered;
}

BOOL __attribute__((thiscall)) MfcWindowIsTouchWindow(const MfcWindow *window) {
    return IsTouchWindow(window ? window->handle : NULL, NULL);
}

BOOL __attribute__((thiscall)) MfcWindowOnTouchInputs(MfcWindow *window, UINT count, TOUCHINPUT *inputs) {
    for (UINT index = 0; index < count; ++index) {
        POINT point = {inputs[index].x / 100, inputs[index].y / 100};
        ScreenToClient(window->handle, &point);
        if (!window->vtable->on_touch_input(window, point, (int)index, (int)count, &inputs[index]))
            return FALSE;
    }
    return TRUE;
}

LRESULT __attribute__((thiscall)) MfcWindowOnTouchMessage(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    const UINT count = LOWORD(wparam);
    if (!count)
        return MfcWindowDefault(window);
    TOUCHINPUT *inputs = mfc_allocate(count * sizeof(*inputs));
    if (!GetTouchInputInfo((HTOUCHINPUT)lparam, count, inputs, sizeof(*inputs))) {
        MfcOperatorDelete(inputs);
        return MfcWindowDefault(window);
    }
    const BOOL handled = window->vtable->on_touch_inputs(window, count, inputs);
    MfcOperatorDelete(inputs);
    CloseTouchInputHandle((HTOUCHINPUT)lparam);
    return handled ? 0 : MfcWindowDefault(window);
}

LRESULT __attribute__((thiscall)) MfcWindowOnGesture(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    if (!window->gesture_info)
        window->gesture_info = mfc_allocate(sizeof(GESTUREINFO));
    GESTUREINFO *info = window->gesture_info;
    memset(info, 0, sizeof(*info));
    info->cbSize = sizeof(*info);
    if (!GetGestureInfo((HGESTUREINFO)lparam, info) || info->hwndTarget != window->handle) {
        memset(info, 0, sizeof(*info));
        return MfcWindowDefault(window);
    }
    POINT point = {info->ptsLocation.x, info->ptsLocation.y};
    ScreenToClient(window->handle, &point);
    const MfcWindowVtable *table = window->vtable;
    BOOL default_processing = TRUE;
    switch (info->dwID) {
    case GID_BEGIN:
        window->gesture_from = point;
        window->gesture_argument = info->ullArguments;
        return MfcWindowDefault(window);
    case GID_END:
        window->gesture_from = (POINT){-1, -1};
        window->gesture_argument = 0;
        memset(info, 0, sizeof(*info));
        return MfcWindowDefault(window);
    case GID_ZOOM:
        default_processing = !table->on_gesture_zoom(
            window, point, (long)((DWORD)info->ullArguments - (DWORD)window->gesture_argument));
        break;
    case GID_PAN:
        default_processing = !table->on_gesture_pan(window, window->gesture_from, point);
        break;
    case GID_ROTATE: {
        const double angle = (double)(LONGLONG)info->ullArguments / 65535.0 * 4.0 * 3.14159265 - 2.0 * 3.14159265;
        default_processing = !table->on_gesture_rotate(window, point, angle);
        break;
    }
    case GID_TWOFINGERTAP:
        default_processing = !table->on_gesture_two_finger_tap(window, point);
        break;
    case GID_PRESSANDTAP:
        default_processing = !table->on_gesture_press_and_tap(window, point, (long)(DWORD)info->ullArguments);
        break;
    default:
        break;
    }
    if (!default_processing)
        CloseGestureInfoHandle((HGESTUREINFO)lparam);
    window->gesture_from = point;
    window->gesture_argument = info->ullArguments;
    return default_processing ? MfcWindowDefault(window) : 0;
}

LRESULT __attribute__((thiscall)) MfcWindowOnTabletQuerySystemGestureStatus(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    POINT point = {(SHORT)LOWORD(lparam), (SHORT)HIWORD(lparam)};
    ScreenToClient(window->handle, &point);
    return (LRESULT)window->vtable->get_gesture_status(window, point);
}

// ---- CWnd 預設訊息處理常式 ----

LRESULT __attribute__((thiscall)) MfcWindowOnNTCtlColor(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    MfcControlColor color = {(HWND)lparam, (HDC)wparam,
                             AfxGetThreadState()->last_sent_message.message - WM_CTLCOLORMSGBOX};
    return window_procedure(window, mfc_wm_ctlcolor, 0, (LPARAM)&color);
}

HBRUSH __attribute__((thiscall)) MfcWindowOnCtlColor(MfcWindow *window, MfcDC *dc, MfcWindow *control, UINT type) {
    (void)dc;
    (void)type;
    LRESULT result;
    if (control && MfcWindowSendChildNotifyLastMsg(control, &result))
        return (HBRUSH)result;
    return (HBRUSH)MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnSetFocus(MfcWindow *window, MfcWindow *previous) {
    (void)previous;
    MfcControlContainer *container = window->control_container;
    if (!container || !container->vtable->handle_set_focus(container))
        MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnDrawItem(MfcWindow *window, int id, DRAWITEMSTRUCT *item) {
    (void)id;
    if (item->CtlType == ODT_MENU) {
        MfcMenu *menu = MfcMenuFromHandlePermanent((HMENU)item->hwndItem);
        if (menu) {
            menu->vtable->draw_item(menu, item);
            return;
        }
    } else if (MfcWindowReflectLastMsg(item->hwndItem, NULL)) {
        return;
    }
    MfcWindowDefault(window);
}

// _AfxFindPopupMenuFromID：遞迴尋找含指定命令的彈出式選單（只回傳永久 CMenu）。
static MfcMenu *find_popup_menu(HMENU menu, UINT id) {
    const int count = GetMenuItemCount(menu);
    for (int index = 0; index < count; ++index) {
        const HMENU popup = GetSubMenu(menu, index);
        if (popup) {
            MfcMenu *found = find_popup_menu(popup, id);
            if (found)
                return found;
        } else if (GetMenuItemID(menu, index) == id) {
            return MfcMenuFromHandlePermanent(menu);
        }
    }
    return NULL;
}

void __attribute__((thiscall)) MfcWindowOnMeasureItem(MfcWindow *window, int id, MEASUREITEMSTRUCT *item) {
    (void)id;
    if (item->CtlType == ODT_MENU) {
        MfcThreadState *state = AfxGetThreadState();
        const MfcWindowVtable *table = window->vtable;
        MfcMenu *menu = state->tracking_window == window->handle ? MfcMenuFromHandle(state->tracking_menu)
            : table && table->get_menu ? table->get_menu(window) : MfcWindowGetMenu(window);
        MFC_ENSURE(menu);
        menu = find_popup_menu(menu->handle, item->itemID);
        if (menu)
            menu->vtable->measure_item(menu, item);
    } else {
        MfcWindow *child = MfcWindowGetDescendant(window->handle, (int)item->CtlID, TRUE);
        if (child && MfcWindowSendChildNotifyLastMsg(child, NULL))
            return;
    }
    MfcWindowDefault(window);
}

int __attribute__((thiscall)) MfcWindowOnCompareItem(MfcWindow *window, int id, COMPAREITEMSTRUCT *item) {
    (void)id;
    LRESULT result;
    if (MfcWindowReflectLastMsg(item->hwndItem, &result))
        return (int)result;
    return (int)MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnDeleteItem(MfcWindow *window, int id, DELETEITEMSTRUCT *item) {
    (void)id;
    if (!MfcWindowReflectLastMsg(item->hwndItem, NULL))
        MfcWindowDefault(window);
}

// OnCharToItem 與 OnVKeyToItem 共用同一份程式（MFC 以 ICF 折疊）。
int __attribute__((thiscall)) MfcWindowOnCharToItem(MfcWindow *window, UINT key, MfcWindow *list, UINT index) {
    (void)key;
    (void)index;
    LRESULT result;
    if (list && MfcWindowSendChildNotifyLastMsg(list, &result))
        return (int)result;
    return (int)MfcWindowDefault(window);
}

LRESULT __attribute__((thiscall)) MfcWindowOnDragList(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    const DRAGLISTINFO *info = (const DRAGLISTINFO *)lparam;
    LRESULT result;
    if (MfcWindowReflectLastMsg(info->hWnd, &result))
        return (int)result;
    return (int)MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnEnterIdle(MfcWindow *window, UINT reason, MfcWindow *who) {
    (void)reason;
    (void)who;
    // OLE 就地啟用時可能大量投遞 WM_ENTERIDLE；一次處理完排隊中的同類訊息。
    MSG message;
    while (PeekMessageW(&message, NULL, WM_ENTERIDLE, WM_ENTERIDLE, PM_REMOVE))
        DispatchMessageW(&message);
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnParentNotify(MfcWindow *window, UINT message, LPARAM lparam) {
    if ((LOWORD(message) == WM_CREATE || LOWORD(message) == WM_DESTROY) && MfcWindowReflectLastMsg((HWND)lparam, NULL))
        return;
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnSysColorChange(MfcWindow *window) {
    MfcWinApp *app = current_app();
    if (app && app->thread.main_window == window)
        aux_update_colors(&MfcAfxData);
    if (!(MfcWindowGetStyle(window) & WS_CHILD))
        MfcWindowSendMessageToDescendants(window->handle, WM_SYSCOLORCHANGE, 0, 0, TRUE, TRUE);
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnDisplayChange(MfcWindow *window, UINT depth, int width, int height) {
    (void)depth;
    (void)width;
    (void)height;
    if (main_window() == window)
        aux_update_metrics(&MfcAfxData);
    forward_current_message(window);
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnSettingChange(MfcWindow *window, UINT flags, LPCWSTR section) {
    (void)flags;
    (void)section;
    mfc_got_scroll_lines = FALSE;
    MfcControlContainer *container = window->control_container;
    if (container)
        container->vtable->broadcast_ambient_change(container, mfc_dispid_ambient_locale);
    MfcWindowOnDisplayChange(window, 0, 0, 0);
}

void WINAPI AfxGlobalFree(HGLOBAL memory) {
    if (!memory)
        return;
    for (UINT locks = GlobalFlags(memory) & GMEM_LOCKCOUNT; locks; --locks)
        GlobalUnlock(memory);
    GlobalFree(memory);
}

// CWinApp::DevModeChange：目前印表機的 DEVMODE 改變時重新取得。
void __attribute__((thiscall)) MfcAppDevModeChange(MfcWinApp *app, LPWSTR device) {
    if (!app->device_names)
        return;
    const DEVNAMES *names = GlobalLock(app->device_names);
    if (!names)
        return;
    const BOOL current = lstrcmpW((const WCHAR *)names + names->wDeviceOffset, device) == 0;
    GlobalUnlock(app->device_names);
    if (!current)
        return;
    HANDLE printer;
    if (!OpenPrinterW(device, &printer, NULL))
        return;
    if (app->device_mode)
        AfxGlobalFree(app->device_mode);
    const LONG size = DocumentPropertiesW(NULL, printer, device, NULL, NULL, 0);
    app->device_mode = size > 0 ? GlobalAlloc(GHND, (SIZE_T)size) : NULL;
    DEVMODEW *mode = app->device_mode ? GlobalLock(app->device_mode) : NULL;
    const BOOL filled = mode && DocumentPropertiesW(NULL, printer, device, mode, NULL, DM_OUT_BUFFER) == IDOK;
    if (mode)
        GlobalUnlock(app->device_mode);
    if (!filled) {
        AfxGlobalFree(app->device_mode);
        app->device_mode = NULL;
    }
    ClosePrinter(printer);
}

void __attribute__((thiscall)) MfcWindowOnDevModeChange(MfcWindow *window, LPWSTR device) {
    MfcWinApp *app = current_app();
    if (app && app->thread.main_window == window)
        MfcAppDevModeChange(app, device);
    forward_current_message(window);
}

BOOL __attribute__((thiscall)) MfcWindowOnHelpInfo(MfcWindow *window, HELPINFO *info) {
    (void)info;
    if (!(MfcWindowGetStyle(window) & WS_CHILD)) {
        MfcWindow *main = main_window();
        if (main && GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0) {
            SendMessageW(main->handle, WM_COMMAND, mfc_id_help, 0);
            return TRUE;
        }
    }
    return MfcWindowDefault(window) != 0;
}

static BOOL send_command_help(HWND handle) {
    for (; handle; handle = MfcGetParentOwner(handle))
        if (SendMessageW(handle, mfc_wm_command_help, 0, 0))
            return TRUE;
    return FALSE;
}

void __attribute__((thiscall)) MfcWindowOnHelp(MfcWindow *window) {
    if (send_command_help(GetCapture()) || send_command_help(GetFocus()))
        return;
    MfcWindow *top = MfcWindowGetTopLevelParent(window);
    MFC_ENSURE(top);
    if (send_command_help(GetLastActivePopup(top->handle)))
        return;
    SendMessageW(window->handle, WM_COMMAND, mfc_id_default_help, 0);
}

void __attribute__((thiscall)) MfcWindowOnHelpFinder(MfcWindow *window) {
    (void)window;
    MfcWinApp *app = current_app();
    MFC_ENSURE(app);
    mfc_app_vtable(app)->win_help_internal(app, 0, HELP_FINDER);
}

LRESULT __attribute__((thiscall)) MfcWindowOnActivateTopLevel(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    (void)window;
    (void)lparam;
    if (LOWORD(wparam) == WA_INACTIVE) {
        const MfcModuleThreadState *state = AfxGetModuleThreadState();
        if (state->last_info && !(state->last_info->uFlags & mfc_tooltip_always_tip))
            MfcWindowCancelToolTips(TRUE);
    }
    return 0;
}

LRESULT __attribute__((thiscall)) MfcWindowOnGetObject(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    if (!window->accessibility_enabled)
        return MfcWindowDefault(window);
    LRESULT result = 0;
    const MfcWindowVtable *table = window->vtable;
    if (!table->create_accessible_proxy || FAILED(table->create_accessible_proxy(window, wparam, lparam, &result)))
        return MfcWindowDefault(window);
    return result;
}

typedef struct MfcPaintCall { MfcControlContainer *container; MfcPaintDC *dc; } MfcPaintCall;
static void paint_windowless_controls(void *context) {
    MfcPaintCall *call = context;
    call->container->vtable->on_paint(call->container, call->dc);
}

void __attribute__((thiscall)) MfcWindowOnPaint(MfcWindow *window) {
    MfcControlContainer *container = window->control_container;
    if (container) {
        MfcPaintDC dc;
        MfcPaintDCConstruct(&dc, window);
        MfcPaintCall call = {container, &dc};
        const void *info = NULL;
        MfcException *exception = mfc_call_guarded(paint_windowless_controls, &call, &info);
        MfcPaintDCDestruct(&dc);
        if (exception)
            mfc_rethrow(exception, info);
    }
    MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcWindowOnDestroy(MfcWindow *window) {
    delete_cobject(window->control_container);
    window->control_container = NULL;
    window_disconnect_accessible_proxy(window);
    if (window->standard_accessible) {
        IAccessible *accessible = window->standard_accessible;
        window->standard_accessible = NULL;
        accessible->lpVtbl->Release(accessible);
    }
    if (window->touch_registered)
        MfcWindowRegisterTouchWindow(window, FALSE, 0);
    delete_cobject(window->render_target);
    window->render_target = NULL;
    MfcWindowDefault(window);
}

// ---- 訊息對應與 CWnd vtable ----

const MfcMessageMap *WINAPI MfcWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_CTLCOLORSTATIC, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_CTLCOLOREDIT, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_CTLCOLORBTN, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_CTLCOLORLISTBOX, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_CTLCOLORDLG, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_CTLCOLORMSGBOX, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_CTLCOLORSCROLLBAR, 0, 0, 0, 14, MfcWindowOnNTCtlColor},
        {WM_SETFOCUS, 0, 0, 0, 36, MfcWindowOnSetFocus},
        {WM_DRAWITEM, 0, 0, 0, 47, MfcWindowOnDrawItem},
        {WM_MEASUREITEM, 0, 0, 0, 47, MfcWindowOnMeasureItem},
        {mfc_wm_ctlcolor, 0, 0, 0, 8, MfcWindowOnCtlColor},
        {WM_COMPAREITEM, 0, 0, 0, 48, MfcWindowOnCompareItem},
        {WM_ENTERIDLE, 0, 0, 0, 27, MfcWindowOnEnterIdle},
        {WM_HSCROLL, 0, 0, 0, 43, MfcWindowOnScroll},
        {WM_VSCROLL, 0, 0, 0, 43, MfcWindowOnScroll},
        {WM_DELETEITEM, 0, 0, 0, 47, MfcWindowOnDeleteItem},
        {WM_CHARTOITEM, 0, 0, 0, 10, MfcWindowOnCharToItem},
        {WM_VKEYTOITEM, 0, 0, 0, 10, MfcWindowOnCharToItem},
        {WM_NCDESTROY, 0, 0, 0, 19, MfcWindowOnNcDestroy},
        {WM_PARENTNOTIFY, 0, 0, 0, 31, MfcWindowOnParentNotify},
        {WM_SYSCOLORCHANGE, 0, 0, 0, 19, MfcWindowOnSysColorChange},
        {WM_DEVMODECHANGE, 0, 0, 0, 45, MfcWindowOnDevModeChange},
        {WM_HELP, 0, 0, 0, 7, MfcWindowOnHelpInfo},
        {WM_SETTINGCHANGE, 0, 0, 0, 46, MfcWindowOnSettingChange},
        {WM_DESTROY, 0, 0, 0, 19, MfcWindowOnDestroy},
        {mfc_wm_activate_top_level, 0, 0, 0, 14, MfcWindowOnActivateTopLevel},
        {WM_DISPLAYCHANGE, 0, 0, 0, 26, MfcWindowOnDisplayChange},
        {0xc000, 0, 0, 0, (UINT)(uintptr_t)&mfc_drag_list_message, MfcWindowOnDragList},
        {WM_GETOBJECT, 0, 0, 0, 14, MfcWindowOnGetObject},
        {WM_TOUCH, 0, 0, 0, 14, MfcWindowOnTouchMessage},
        {mfc_wm_tablet_query_gesture, 0, 0, 0, 14, MfcWindowOnTabletQuerySystemGestureStatus},
        {WM_GESTURE, 0, 0, 0, 14, MfcWindowOnGesture},
        {0},
    };
    static const MfcMessageMap map = {MfcCommandTargetThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcWindowMessageMap(const void *object) {
    (void)object;
    return MfcWindowThisMessageMap();
}

void *__cdecl MfcCWndCreateObject(void) {
    MfcWindow *window = MfcOperatorNew(sizeof(*window));
    return window ? MfcWindowInit(window) : NULL;
}

BOOL WINAPI AfxOleCanExitApp(void) {
    const MfcModuleState *state = AfxGetModuleState();
    return state->object_count == 0;
}

// CWnd 的共用預設方法（不含衍生類別常覆寫的 GetRuntimeClass、解構、OnCmdMsg、訊息對應、
// PreTranslateMessage、CheckAutoCenter 與 OLE 對話方塊資訊），CWnd 與衍生類別共用同一組入口。
void __attribute__((thiscall)) MfcWindowResizeDynamicLayout(MfcWindow *window);
BOOL __attribute__((thiscall)) MfcWindowSetOccDialogInfo(MfcWindow *window, MfcOccDialogInfo *info);
MfcOccDialogInfo *__attribute__((thiscall)) MfcWindowGetOccDialogInfo(MfcWindow *window);

// CWnd 的 OLE 控制項容器預設：不自行提供容器與站台（交給 COccManager 建立），環境屬性向容器查詢。
BOOL __attribute__((thiscall)) MfcWindowCreateControlContainer(MfcWindow *window, MfcControlContainer **out) {
    (void)window;
    MFC_ENSURE(out);
    *out = NULL;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcWindowCreateControlSite(MfcWindow *window, MfcControlContainer *container,
                                                          MfcControlSite **out, UINT id, REFCLSID clsid) {
    (void)window;
    (void)container;
    (void)id;
    (void)clsid;
    MFC_ENSURE(out);
    *out = NULL;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcWindowOnAmbientProperty(MfcWindow *window, MfcControlSite *site, DISPID id,
                                                          VARIANT *value) {
    MfcControlContainer *container = window->control_container;
    return container && container->vtable->get_ambient_property(container, site, id, value);
}

// MFC_WINDOW_SHARED_METHODS 不含 PreCreateWindow、GetMenu／SetMenu、OnCommand、PostNcDestroy 與 IsFrameWnd，
// 讓 CFrameWnd 等衍生類別覆寫這些槽時不重複指定初始值；一般類別使用 MFC_WINDOW_COMMON_METHODS。
#define MFC_WINDOW_COMMON_METHODS \
    MFC_WINDOW_SHARED_METHODS, \
    .post_nc_destroy = MfcWindowDefaultLifecycle, .pre_create = MfcWindowPreCreate, \
    .get_menu = MfcWindowGetMenu, .set_menu = MfcWindowSetMenu, .on_command = MfcWindowOnCommand, \
    .is_frame = MfcWindowIsFrame

#define MFC_WINDOW_SHARED_METHODS \
    MFC_WINDOW_BASE_METHODS, \
    .destroy_window = MfcWindowDestroyWindow, .window_proc = MfcWindowWindowProc

// MFC_WINDOW_BASE_METHODS 再除去 DestroyWindow 與 WindowProc，供 CControlBar 一類同時覆寫這兩槽的類別使用。
#define MFC_WINDOW_BASE_METHODS \
    .on_final_release = MfcWindowOnFinalRelease, \
    MFC_COMMAND_TARGET_COM_METHODS, \
    .interface_map = MfcWindowInterfaceMap, \
    .pre_subclass = MfcWindowDefaultLifecycle, \
    .create = MfcWindowCreate, .create_rect = MfcWindowCreateRect, .create_ex = MfcWindowCreateEx, \
    .calc_window_rect = MfcWindowCalcWindowRect, \
    .tool_hit_test = MfcWindowOnToolHitTest, .get_scrollbar_control = MfcWindowGetScrollBarControl, \
    .continue_modal = MfcWindowContinueModal, .end_modal_loop = MfcWindowEndModalLoop, \
    .on_notify = MfcWindowOnNotify, \
    .super_proc_slot = MfcWindowGetSuperProcSlot, \
    .do_data_exchange = (void (__attribute__((thiscall)) *)(MfcWindow *, void *))MfcDefault_ret_4, \
    .on_ambient_property = MfcWindowOnAmbientProperty, \
    .create_control_container = MfcWindowCreateControlContainer, .create_control_site = MfcWindowCreateControlSite, \
    .window_message = MfcWindowOnWndMsg, .default_proc = MfcWindowDefWindowProc, \
    .child_notify = MfcWindowOnChildNotify, \
    .on_touch_inputs = MfcWindowOnTouchInputs, \
    .on_touch_input = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, POINT, int, int, TOUCHINPUT *))MfcDefault_zero_20, \
    .get_gesture_status = (DWORD (__attribute__((thiscall)) *)(MfcWindow *, POINT))MfcDefault_one_8, \
    .on_gesture_zoom = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, POINT, long))MfcDefault_zero_12, \
    .on_gesture_pan = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, POINT, POINT))MfcDefault_zero_16, \
    .on_gesture_rotate = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, POINT, double))MfcDefault_zero_16, \
    .on_gesture_two_finger_tap = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, POINT))MfcDefault_zero_8, \
    .on_gesture_press_and_tap = (BOOL (__attribute__((thiscall)) *)(MfcWindow *, POINT, long))MfcDefault_zero_12, \
    .resize_dynamic_layout = MfcWindowResizeDynamicLayout, \
    .draw_iconic_preview = (void *)MfcWindowDrawIconicPreview, .ensure_standard_object = MfcWindowEnsureStdObj, \
    .get_acc_parent = MfcWindow_get_accParent, .get_acc_child_count = MfcWindow_get_accChildCount, \
    .get_acc_child = MfcWindow_get_accChild, .get_acc_name = MfcWindow_get_accName, \
    .get_acc_value = MfcWindow_get_accValue, .get_acc_description = MfcWindow_get_accDescription, \
    .get_acc_role = MfcWindow_get_accRole, .get_acc_state = MfcWindow_get_accState, \
    .get_acc_help = MfcWindow_get_accHelp, .get_acc_help_topic = MfcWindow_get_accHelpTopic, \
    .get_acc_keyboard_shortcut = MfcWindow_get_accKeyboardShortcut, .get_acc_focus = MfcWindow_get_accFocus, \
    .get_acc_selection = MfcWindow_get_accSelection, .get_acc_default_action = MfcWindow_get_accDefaultAction, \
    .acc_select = MfcWindow_accSelect, .acc_location = MfcWindow_accLocation, \
    .acc_navigate = MfcWindow_accNavigate, .acc_hit_test = MfcWindow_accHitTest, \
    .acc_do_default_action = MfcWindow_accDoDefaultAction, .put_acc_name = MfcWindow_put_accName, \
    .put_acc_value = MfcWindow_put_accName, \
    .set_proxy = MfcWindowSetProxy, .create_accessible_proxy = MfcWindowCreateAccessibleProxy

static const MfcWindowVtable default_window_vtable = {
    .runtime_class = MfcWindowGetRuntimeClass, .destroy = delete_window,
    .on_command_message = MfcCommandTargetOnCmdMsg, .message_map = MfcWindowMessageMap,
    .pre_translate = MfcWindowPreTranslateMessage,
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0,
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo,
    MFC_WINDOW_COMMON_METHODS,
};
