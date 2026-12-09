// ---- CToolTipCtrl 與 CWnd 工具提示：以通用控制項 tooltips_class32 顯示命中的工具並轉送滑鼠事件 ----

enum {
    tooltip_info_size = 48, // TTTOOLINFOW 含 lpReserved
    tooltip_old_info_size = TTTOOLINFOW_V2_SIZE,
    tooltip_wf_tracking = 0x400,
    tooltip_wf_any = MFC_WF_TOOLTIPS | tooltip_wf_tracking,
    tooltip_ttf_not_button = (int)0x80000000u, tooltip_ttf_always_tip = 0x40000000,
    tooltip_text_limit = 0x400, // UpdateTipText 接受的最長文字
    tooltip_text_capacity = 1024,
};

_Static_assert(sizeof(TOOLINFOW) >= tooltip_old_info_size, "TOOLINFOW");

// CToolTipCtrl（sizeof 160）：保留 TTM_ADDTOOL 文字副本的 CMapStringToPtr。
typedef struct MfcToolTipCtrl {
    MfcWindow window;
    MfcMap strings;
    DWORD reserved;
} MfcToolTipCtrl;

_Static_assert(sizeof(MfcToolTipCtrl) == 160 && offsetof(MfcToolTipCtrl, strings) == 0x80, "x86 CToolTipCtrl");

typedef struct MfcToolTipCtrlVtable {
    MfcWindowVtable window;
    BOOL (__attribute__((thiscall)) *create)(MfcToolTipCtrl *, MfcWindow *, DWORD);
    BOOL (__attribute__((thiscall)) *create_ex)(MfcToolTipCtrl *, MfcWindow *, DWORD, DWORD);
} MfcToolTipCtrlVtable;

_Static_assert(offsetof(MfcToolTipCtrlVtable, create) == 91 * 4, "CToolTipCtrl::Create slot");

// TTTOOLINFOW 之後接 256 字元文字緩衝區（CToolInfo）。
typedef struct MfcToolInfo {
    TOOLINFOW info;
    WCHAR text[256];
} MfcToolInfo;

_Static_assert(offsetof(MfcToolInfo, text) == 0x30, "x86 CToolInfo");

// GetText 的緩衝區尾端哨兵，用來偵測控制項寫出超過容量。
static const WCHAR tooltip_sentinel[5] = {'M', 0, 'F', 'C', 0};

static const MfcToolTipCtrlVtable tooltip_vtable;

MfcToolTipCtrl *__attribute__((thiscall)) MfcToolTipCtrlConstruct(MfcToolTipCtrl *tip) {
    MfcWindowInit(&tip->window);
    tip->window.vtable = &tooltip_vtable.window;
    MfcMapStringToPtrConstruct(&tip->strings, 10);
    tip->reserved = 0;
    return tip;
}

void __attribute__((thiscall)) MfcToolTipCtrlDestruct(MfcToolTipCtrl *tip) {
    tip->window.vtable = &tooltip_vtable.window;
    MfcWindowDestroyWindow(&tip->window);
    MfcStringMapDestruct(&tip->strings);
    MfcWindowDestroy(&tip->window);
}

static MfcWindow *__attribute__((thiscall)) delete_tooltip(MfcWindow *window, UINT flags) {
    MfcToolTipCtrlDestruct((MfcToolTipCtrl *)window);
    if (flags & 1)
        free(window);
    return window;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcToolTipCtrlGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CToolTipCtrl;
}

// 工具識別碼為 0 時以視窗本身當工具（TTF_IDISHWND），由其父視窗接收通知。
void __attribute__((thiscall)) MfcToolTipCtrlFillInToolInfo(const MfcToolTipCtrl *tip, TOOLINFOW *info,
                                                            MfcWindow *window, UINT_PTR id) {
    (void)tip;
    mfc_zero(info, tooltip_old_info_size);
    info->cbSize = tooltip_old_info_size;
    const HWND handle = window ? window->handle : NULL;
    if (!id) {
        info->hwnd = GetParent(handle);
        info->uFlags = TTF_IDISHWND;
        info->uId = (UINT_PTR)handle;
    } else {
        info->hwnd = handle;
        info->uFlags = 0;
        info->uId = id;
    }
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlCreate(MfcToolTipCtrl *tip, MfcWindow *parent, DWORD style) {
    AfxEndDeferRegisterClass(mfc_reg_bar);
    const HWND owner = parent ? parent->handle : NULL;
    const BOOL result = MfcWindowCreateEx(&tip->window, 0, TOOLTIPS_CLASSW, NULL, WS_POPUP | style, CW_USEDEFAULT,
                                          CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, owner, NULL, NULL);
    if (result)
        tip->window.owner = owner;
    return result;
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlCreateEx(MfcToolTipCtrl *tip, MfcWindow *parent, DWORD style,
                                                      DWORD ex_style) {
    const MfcToolTipCtrlVtable *table = (const MfcToolTipCtrlVtable *)tip->window.vtable;
    return table->create(tip, parent, style) && MfcWindowModifyExStyle(&tip->window, 0, ex_style, 0);
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlDestroyToolTipCtrl(MfcToolTipCtrl *tip) {
    const BOOL owned = AfxGetModuleState() == tip->window.module;
    if (owned) {
        tip->window.vtable->destroy_window(&tip->window);
        tip->window.vtable->destroy(&tip->window, 1);
    }
    return owned;
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlAddToolId(MfcToolTipCtrl *tip, MfcWindow *window, UINT text_id,
                                                       const RECT *rect, UINT_PTR id) {
    TOOLINFOW info;
    MfcToolTipCtrlFillInToolInfo(tip, &info, window, id);
    if (rect)
        info.rect = *rect;
    info.hinst = AfxFindResourceHandle(MAKEINTRESOURCEW((text_id >> 4) + 1), (LPCWSTR)RT_STRING);
    info.lpszText = MAKEINTRESOURCEW(text_id);
    return (BOOL)SendMessageW(tip->window.handle, TTM_ADDTOOLW, 0, (LPARAM)&info);
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlAddToolText(MfcToolTipCtrl *tip, MfcWindow *window, LPCWSTR text,
                                                         const RECT *rect, UINT_PTR id) {
    TOOLINFOW info;
    MfcToolTipCtrlFillInToolInfo(tip, &info, window, id);
    if (rect)
        info.rect = *rect;
    info.lpszText = (LPWSTR)text;
    return (BOOL)SendMessageW(tip->window.handle, TTM_ADDTOOLW, 0, (LPARAM)&info);
}

void __attribute__((thiscall)) MfcToolTipCtrlDelTool(MfcToolTipCtrl *tip, MfcWindow *window, UINT_PTR id) {
    TOOLINFOW info;
    MfcToolTipCtrlFillInToolInfo(tip, &info, window, id);
    SendMessageW(tip->window.handle, TTM_DELTOOLW, 0, (LPARAM)&info);
}

// 先在緩衝區尾端放哨兵；控制項寫出後哨兵被破壞代表超出容量，視為記憶體錯誤。
void __attribute__((thiscall)) MfcToolTipCtrlGetText(const MfcToolTipCtrl *tip, MfcString *text, MfcWindow *window,
                                                     UINT_PTR id) {
    TOOLINFOW info;
    MfcToolTipCtrlFillInToolInfo(tip, &info, window, id);
    WCHAR *buffer = string_prepare(text, tooltip_text_capacity + ARRAYSIZE(tooltip_sentinel), string_wide);
    mfc_zero(buffer, tooltip_text_capacity * sizeof(WCHAR));
    mfc_move(buffer + tooltip_text_capacity, tooltip_sentinel, sizeof(tooltip_sentinel));
    info.lpszText = buffer;
    SendMessageW(tip->window.handle, TTM_GETTEXTW, 0, (LPARAM)&info);
    if (memcmp(tooltip_sentinel, buffer + tooltip_text_capacity, sizeof(tooltip_sentinel)))
        AfxThrowMemoryException();
    string_set_length(text, (int)wcslen(buffer), string_wide);
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlGetToolInfo(const MfcToolTipCtrl *tip, MfcToolInfo *info,
                                                         MfcWindow *window, UINT_PTR id) {
    MfcToolTipCtrlFillInToolInfo(tip, &info->info, window, id);
    info->info.lpszText = info->text;
    return (BOOL)SendMessageW(tip->window.handle, TTM_GETTOOLINFOW, 0, (LPARAM)info);
}

BOOL __attribute__((thiscall)) MfcToolTipCtrlHitTest(const MfcToolTipCtrl *tip, MfcWindow *window, POINT point,
                                                     TOOLINFOW *info) {
    TTHITTESTINFOW hit;
    mfc_zero(&hit, sizeof(hit));
    hit.ti.cbSize = tooltip_old_info_size;
    hit.hwnd = window ? window->handle : NULL;
    hit.pt = point;
    if (!SendMessageW(tip->window.handle, TTM_HITTESTW, 0, (LPARAM)&hit))
        return FALSE;
    mfc_move(info, &hit.ti, tooltip_old_info_size);
    return TRUE;
}

void __attribute__((thiscall)) MfcToolTipCtrlSetToolRect(MfcToolTipCtrl *tip, MfcWindow *window, UINT_PTR id,
                                                         const RECT *rect) {
    TOOLINFOW info;
    MfcToolTipCtrlFillInToolInfo(tip, &info, window, id);
    if (!rect)
        AfxThrowInvalidArgException();
    info.rect = *rect;
    SendMessageW(tip->window.handle, TTM_NEWTOOLRECTW, 0, (LPARAM)&info);
}

void __attribute__((thiscall)) MfcToolTipCtrlUpdateTipText(MfcToolTipCtrl *tip, LPCWSTR text, MfcWindow *window,
                                                           UINT_PTR id) {
    if (!IsWindow(tip->window.handle) || !window)
        AfxThrowInvalidArgException();
    if (text != LPSTR_TEXTCALLBACKW && text && wcslen(text) > tooltip_text_limit)
        AfxThrowInvalidArgException();
    TOOLINFOW info;
    MfcToolTipCtrlFillInToolInfo(tip, &info, window, id);
    info.lpszText = (LPWSTR)text;
    SendMessageW(tip->window.handle, TTM_UPDATETIPTEXTW, 0, (LPARAM)&info);
}

void __attribute__((thiscall)) MfcToolTipCtrlUpdateTipTextId(MfcToolTipCtrl *tip, UINT text_id, MfcWindow *window,
                                                             UINT_PTR id) {
    MfcString text;
    MfcStringInit(&text);
    if (!AfxFindStringResourceHandle(text_id) || !string_load_resource(&text, text_id)) {
        MfcStringDestroy(&text);
        AfxThrowInvalidArgException();
    }
    MfcToolTipCtrlUpdateTipText(tip, (LPCWSTR)text.characters, window, id);
    MfcStringDestroy(&text);
}

// TTM_ADDTOOL：一般文字工具改指向對應表保存的永久副本，讓呼叫端可釋放原字串。
LRESULT __attribute__((thiscall)) MfcToolTipCtrlOnAddTool(MfcToolTipCtrl *tip, WPARAM wparam, LPARAM lparam) {
    const TOOLINFOW *source = (const TOOLINFOW *)lparam;
    TOOLINFOW info;
    mfc_zero(&info, sizeof(info));
    if (source->cbSize) {
        if (source->cbSize <= sizeof(info))
            mfc_move(&info, source, source->cbSize);
    }
    if (!info.hinst && info.lpszText != LPSTR_TEXTCALLBACKW && info.lpszText) {
        void *value = NULL;
        if (!MfcStringMapLookup(&tip->strings, info.lpszText, &value))
            MfcStringMapSetAt(&tip->strings, info.lpszText, NULL);
        const WCHAR *key = NULL;
        MfcStringMapLookupKey(&tip->strings, info.lpszText, &key);
        info.lpszText = (LPWSTR)key;
    }
    return tip->window.vtable->default_proc(&tip->window, TTM_ADDTOOLW, wparam, (LPARAM)&info);
}

LRESULT __attribute__((thiscall)) MfcToolTipCtrlOnDisableModal(MfcToolTipCtrl *tip, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    SendMessageW(tip->window.handle, TTM_ACTIVATE, FALSE, 0);
    return FALSE;
}

void __attribute__((thiscall)) MfcToolTipCtrlOnEnable(MfcToolTipCtrl *tip, BOOL enable) {
    SendMessageW(tip->window.handle, TTM_ACTIVATE, enable, 0);
}

// _AfxChildWindowFromPoint：第一個包含螢幕座標點、可見且非靜態識別碼的子視窗。
static HWND tooltip_child_from_point(HWND parent, POINT point) {
    ClientToScreen(parent, &point);
    for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (GetDlgCtrlID(child) == 0xffff || !(GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE))
            continue;
        RECT bounds = {0, 0, 0, 0};
        GetWindowRect(child, &bounds);
        if (PtInRect(&bounds, point))
            return child;
    }
    return NULL;
}

// TTM_WINDOWFROMPOINT：下拉式方塊的編輯框改回報方塊本身；停用的子視窗也能命中。
LRESULT __attribute__((thiscall)) MfcToolTipCtrlOnWindowFromPoint(MfcToolTipCtrl *tip, WPARAM wparam, LPARAM lparam) {
    (void)tip;
    (void)wparam;
    POINT point = *(const POINT *)lparam;
    const HWND window = WindowFromPoint(point);
    if (!window)
        return 0;
    const HWND parent = GetParent(window);
    if (parent && frame_is_combo_box(parent, CBS_DROPDOWN))
        return (LRESULT)(UINT_PTR)parent;
    ScreenToClient(window, &point);
    const HWND child = tooltip_child_from_point(window, point);
    if (child && !IsWindowEnabled(child))
        return (LRESULT)(UINT_PTR)child;
    return (LRESULT)(UINT_PTR)window;
}

const MfcMessageMap *WINAPI MfcToolTipCtrlThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {frame_wm_disable_modal, 0, 0, 0, 14, MfcToolTipCtrlOnDisableModal},
        {TTM_WINDOWFROMPOINT, 0, 0, 0, 14, MfcToolTipCtrlOnWindowFromPoint},
        {TTM_ADDTOOLW, 0, 0, 0, 14, MfcToolTipCtrlOnAddTool},
        {WM_ENABLE, 0, 0, 0, 20, MfcToolTipCtrlOnEnable},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcToolTipCtrlMessageMap(const void *object) {
    (void)object;
    return MfcToolTipCtrlThisMessageMap();
}

static const MfcToolTipCtrlVtable tooltip_vtable = {
    .window = {
        .runtime_class = MfcToolTipCtrlGetRuntimeClass, .destroy = delete_tooltip,
        .on_command_message = MfcCommandTargetOnCmdMsg, .message_map = MfcToolTipCtrlMessageMap,
        .pre_translate = MfcWindowPreTranslateMessage,
        .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0,
        .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo,
        MFC_WINDOW_COMMON_METHODS,
    },
    .create = MfcToolTipCtrlCreate, .create_ex = MfcToolTipCtrlCreateEx,
};

// ---- CWnd 工具提示 ----

void WINAPI MfcWindowFilterToolTipMessageStatic(MSG *message, MfcWindow *window);

BOOL __attribute__((thiscall)) MfcWindowEnableToolTipsInternal(MfcWindow *window, BOOL enable, UINT flag) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    MfcWindow *tip = state->tool_tip;
    if (enable) {
        if (!(window->flags & flag)) {
            MfcModuleState *module = window->module ? window->module : AfxGetModuleState();
            module->tooltip_filter = (void *)MfcWindowFilterToolTipMessageStatic;
            window->flags |= flag;
        }
        return TRUE;
    }
    if (!(window->flags & flag))
        return TRUE;
    if (state->last_hit == window)
        MfcWindowCancelToolTips(TRUE);
    if (tip && tip->handle) {
        TOOLINFOW info;
        mfc_zero(&info, sizeof(info));
        info.cbSize = tooltip_old_info_size;
        info.uFlags = TTF_IDISHWND;
        info.hwnd = window->handle;
        info.uId = (UINT_PTR)window->handle;
        SendMessageW(tip->handle, TTM_DELTOOLW, 0, (LPARAM)&info);
    }
    window->flags &= ~flag;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcWindowEnableToolTips(MfcWindow *window, BOOL enable) {
    return MfcWindowEnableToolTipsInternal(window, enable, MFC_WF_TOOLTIPS);
}

BOOL __attribute__((thiscall)) MfcWindowEnableTrackingToolTips(MfcWindow *window, BOOL enable) {
    return MfcWindowEnableToolTipsInternal(window, enable, tooltip_wf_tracking);
}

// 依 TTM_WINDOWFROMPOINT 換算目標視窗與滑鼠座標後以 TTM_RELAYEVENT 轉送。
static void tooltip_relay_message(MfcWindow *tip, const MSG *source) {
    MSG message = *source;
    message.hwnd = (HWND)SendMessageW(tip->handle, TTM_WINDOWFROMPOINT, 0, (LPARAM)&message.pt);
    POINT point = source->pt;
    if (message.message - WM_MOUSEFIRST <= 0x209 - WM_MOUSEFIRST)
        ScreenToClient(message.hwnd, &point);
    message.lParam = MAKELONG(point.x, point.y);
    SendMessageW(tip->handle, TTM_RELAYEVENT, 0, (LPARAM)&message);
}

static MfcWindow *tooltip_parent(MfcWindow *window) { return MfcWindowFromHandle(GetParent(window->handle)); }

// 滑鼠移動或放開時找出命中的工具：命中改變才重新登錄工具與啟用提示，否則只轉送或更新追蹤位置；
// 按下滑鼠或按鍵時收起提示。整個應用程式共用一個屬於最上層擁有者的工具提示控制項。
void __attribute__((thiscall)) MfcWindowFilterToolTipMessage(MfcWindow *window, MSG *message) {
    const UINT code = message->message;
    const BOOL motion = code == WM_MOUSEMOVE || code == WM_NCMOUSEMOVE || code == WM_LBUTTONUP ||
                        code == WM_RBUTTONUP || code == WM_MBUTTONUP;
    if (motion && GetKeyState(VK_LBUTTON) >= 0 && GetKeyState(VK_RBUTTON) >= 0 && GetKeyState(VK_MBUTTON) >= 0) {
        MfcModuleThreadState *state = AfxGetModuleThreadState();
        MfcWindow *owner = MfcWindowFromHandle(message->hwnd);
        while (owner && !(owner->flags & tooltip_wf_any))
            owner = tooltip_parent(owner);
        if (owner != window) {
            if (!owner) {
                state->last_hit = NULL;
                state->last_hit_id = -1;
            }
            return;
        }
        MfcWindow *tip = state->tool_tip;
        MfcWindow *parent_owner = MfcWindowGetParentOwner(window);
        const HWND parent_handle = parent_owner ? parent_owner->handle : NULL;
        if (tip && tip->owner != parent_handle) {
            tip->vtable->destroy_window(tip);
            tip->vtable->destroy(tip, 1);
            state->tool_tip = tip = NULL;
        }
        if (!tip) {
            MfcToolTipCtrl *created = MfcToolTipCtrlConstruct(MfcOperatorNew(sizeof(MfcToolTipCtrl)));
            if (!MfcToolTipCtrlCreate(created, parent_owner, TTS_ALWAYSTIP)) {
                created->window.vtable->destroy(&created->window, 1);
                return;
            }
            tip = &created->window;
            SendMessageW(tip->handle, TTM_ACTIVATE, FALSE, 0);
            state->tool_tip = tip;
        }
        POINT point = message->pt;
        ScreenToClient(window->handle, &point);
        TOOLINFOW hit;
        mfc_zero(&hit, sizeof(hit));
        hit.cbSize = tooltip_old_info_size;
        const INT_PTR hit_id = window->vtable->tool_hit_test(window, point, &hit);
        MfcWindow *hit_window = hit_id == -1 ? NULL : window;
        if (state->last_hit_id != hit_id || state->last_hit != hit_window) {
            if (hit_id != -1) {
                TOOLINFOW info = hit;
                info.uFlags &= ~(UINT)(tooltip_ttf_not_button | tooltip_ttf_always_tip);
                if (window->flags & tooltip_wf_tracking)
                    info.uFlags |= TTF_TRACK;
                SendMessageW(tip->handle, TTM_ADDTOOLW, 0, (LPARAM)&info);
                if ((hit.uFlags & tooltip_ttf_always_tip) || MfcWindowIsTopParentActive(window)) {
                    SendMessageW(tip->handle, TTM_ACTIVATE, TRUE, 0);
                    if (window->flags & tooltip_wf_tracking)
                        SendMessageW(tip->handle, TTM_TRACKACTIVATE, TRUE, (LPARAM)&info);
                    SetWindowPos(tip->handle, HWND_TOP, 0, 0, 0, 0,
                                 SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE | SWP_NOOWNERZORDER);
                }
            } else {
                SendMessageW(tip->handle, TTM_ACTIVATE, FALSE, 0);
            }
            tooltip_relay_message(tip, message);
            if (state->last_info && state->last_info->cbSize >= tooltip_old_info_size)
                SendMessageW(tip->handle, TTM_DELTOOLW, 0, (LPARAM)state->last_info);
            state->last_hit = hit_window;
            state->last_hit_id = hit_id;
            if (!state->last_info) {
                state->last_info = MfcOperatorNew(tooltip_info_size);
                mfc_zero(state->last_info, tooltip_info_size);
            }
            mfc_move(state->last_info, &hit, tooltip_old_info_size);
        } else if (window->flags & tooltip_wf_tracking) {
            POINT cursor = {0, 0};
            GetCursorPos(&cursor);
            SendMessageW(tip->handle, TTM_TRACKPOSITION, 0, MAKELPARAM(cursor.x, cursor.y));
        } else if (hit_id != -1) {
            tooltip_relay_message(tip, message);
        }
        // OnToolHitTest 覆寫以 malloc 配置的文字由此釋放。
        if (hit.lpszText != LPSTR_TEXTCALLBACKW && !hit.hinst)
            free(hit.lpszText);
        return;
    }
    if (!(window->flags & tooltip_wf_any))
        return;
    MfcWindow *owner = MfcWindowFromHandle(message->hwnd);
    while (owner && owner != window && !(owner->flags & tooltip_wf_any))
        owner = tooltip_parent(owner);
    if (owner != window)
        return;
    const BOOL keys = (code >= WM_KEYFIRST && code <= WM_KEYLAST) || (code >= WM_SYSKEYDOWN && code <= WM_SYSDEADCHAR);
    const BOOL press = code == WM_LBUTTONDOWN || code == WM_LBUTTONDBLCLK || code == WM_RBUTTONDOWN ||
                       code == WM_RBUTTONDBLCLK || code == WM_MBUTTONDOWN || code == WM_MBUTTONDBLCLK ||
                       code == WM_NCLBUTTONDOWN || code == WM_NCLBUTTONDBLCLK || code == WM_NCRBUTTONDOWN ||
                       code == WM_NCRBUTTONDBLCLK || code == WM_NCMBUTTONDOWN || code == WM_NCMBUTTONDBLCLK;
    if (!(window->flags & tooltip_wf_tracking) && (keys || press))
        MfcWindowCancelToolTips(keys);
}

// 模組狀態的工具提示篩選入口（CWnd::_FilterToolTipMessage）。
void WINAPI MfcWindowFilterToolTipMessageStatic(MSG *message, MfcWindow *window) {
    MfcWindowFilterToolTipMessage(window, message);
}

// 由畫刷顏色設定背景並套用文字顏色；編輯框、訊息方塊與捲軸不處理，清單方塊只處理下拉式方塊的空隙。
BOOL WINAPI MfcWindowGrayCtlColor(HDC dc, HWND window, UINT type, HBRUSH brush, COLORREF text) {
    if (!dc || !brush || type == CTLCOLOR_EDIT || type == CTLCOLOR_MSGBOX || type == CTLCOLOR_SCROLLBAR)
        return FALSE;
    if (type == CTLCOLOR_LISTBOX && !frame_is_combo_box(window, CBS_DROPDOWN))
        return FALSE;
    LOGBRUSH logical = {0, 0, 0};
    GetObjectW(brush, sizeof(logical), &logical);
    SetBkColor(dc, logical.lbColor);
    SetTextColor(dc, text == (COLORREF)-1 ? GetSysColor(COLOR_WINDOWTEXT) : text);
    return TRUE;
}

// 最上層父視窗（或其最後啟用的彈出視窗）是否為前景視窗。
BOOL __attribute__((thiscall)) MfcWindowIsTopParentActive(const MfcWindow *window) {
    MfcWindow *top = MfcWindowGetTopLevelParent((MfcWindow *)window);
    if (!top)
        AfxThrowInvalidArgException();
    MfcWindow *foreground = MfcWindowFromHandle(GetForegroundWindow());
    return foreground == MfcWindowFromHandle(GetLastActivePopup(top->handle));
}
