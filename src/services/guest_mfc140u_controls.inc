// ---- 通用控制項包裝：CListBox／CCheckListBox、CListCtrl、CTreeCtrl、CHeaderCtrl，
//      以及多個控制項類別共用的 CreateEx 與 OnChildNotify 入口 ----
// 應用程式以標頭內嵌的建構函式建立這些物件，並在自己的模組保留 vtable 複本；本 DLL 的成員一律經物件
// 目前的 vtable 呼叫虛擬函式（槽位與 x86 MFC 相同）。解構時換回本 DLL 的類別 vtable，讓視窗銷毀期間
// 送達的訊息不再回到已解構的衍生類別。實際的清單、樹狀與標頭行為都由客體 comctl32／user32 控制項承擔。

enum {
    control_reg_treeview = 0x80, control_reg_listview = 0x400, // AfxEndDeferRegisterClass 的通用控制項位元
    control_slot_create = 91,
    checklist_notify_change = 40,                              // CLBN_CHKCHANGE
    checklist_ids_uncheck = 0xf2e1,                            // 協助工具預設動作：取消核取、核取、不確定（依序）
    checklist_part_checkbox = 3,                               // BP_CHECKBOX
    checklist_state_unchecked = 1, checklist_state_checked = 5, checklist_state_mixed = 9,
    checklist_state_disabled_offset = 3,                       // *NORMAL → *DISABLED
    checklist_fallback_box = 13,                               // 沒有視覺樣式時的核取方塊邊長
    checklist_box_margin = 2,                                  // 核取方塊左右留白
    control_text_step = 128,                                   // 取回項目文字時每次加大的字元數
};

typedef BOOL (MFC_THISCALL *MfcControlCreateMethod)(MfcWindow *, DWORD, const RECT *, MfcWindow *, UINT);
typedef void (MFC_THISCALL *MfcControlDrawMethod)(MfcWindow *, DRAWITEMSTRUCT *);

// CListBox（sizeof 0x80）新增的虛擬函式：Create、DrawItem、MeasureItem、CompareItem、DeleteItem、VKeyToItem、CharToItem。
typedef struct MfcListBoxVtable {
    MfcWindowVtable window;
    MfcControlCreateMethod create;
    MfcControlDrawMethod draw_item;
    void (MFC_THISCALL *measure_item)(MfcWindow *, MEASUREITEMSTRUCT *);
    int (MFC_THISCALL *compare_item)(MfcWindow *, COMPAREITEMSTRUCT *);
    void (MFC_THISCALL *delete_item)(MfcWindow *, DELETEITEMSTRUCT *);
    int (MFC_THISCALL *vkey_to_item)(MfcWindow *, UINT, UINT);
    int (MFC_THISCALL *char_to_item)(MfcWindow *, UINT, UINT);
} MfcListBoxVtable;

_Static_assert(offsetof(MfcListBoxVtable, create) == control_slot_create * 4 &&
               offsetof(MfcListBoxVtable, char_to_item) == 97 * 4, "x86 CListBox vtable");
_Static_assert(offsetof(MfcWindowVtable, create) == 0x5c, "CWnd::Create slot");

// CCheckListBox（sizeof 0x88）：文字高度快取與核取樣式（BS_CHECKBOX／BS_AUTOCHECKBOX／BS_3STATE／BS_AUTO3STATE）。
typedef struct MfcCheckListBox {
    MfcWindow window;
    int text_height;
    UINT check_style;
} MfcCheckListBox;

_Static_assert(offsetof(MfcCheckListBox, text_height) == 0x80 && sizeof(MfcCheckListBox) == 0x88, "x86 CCheckListBox");

typedef struct MfcCheckListBoxVtable {
    MfcListBoxVtable list;
    RECT *(MFC_THISCALL *check_position)(MfcCheckListBox *, RECT *, RECT, RECT);
} MfcCheckListBoxVtable;

_Static_assert(offsetof(MfcCheckListBoxVtable, check_position) == 98 * 4, "CCheckListBox::OnGetCheckPosition slot");

// 每個項目的核取狀態；清單方塊的項目資料欄存放這個區塊，應用程式看到的項目資料是 user_data。
typedef struct MfcCheckListData {
    int check;
    BOOL enabled;
    DWORD_PTR user_data;
} MfcCheckListData;

_Static_assert(sizeof(MfcCheckListData) == 12, "x86 AFX_CHECK_DATA");

// CListCtrl 與 CStatusBarCtrl 的 DrawItem 在槽 91；CHeaderCtrl 與 CTabCtrl 先有 Create／CreateEx，DrawItem 在槽 93。
typedef struct MfcListCtrlVtable {
    MfcWindowVtable window;
    MfcControlDrawMethod draw_item;
} MfcListCtrlVtable;

typedef struct MfcHeaderCtrlVtable {
    MfcWindowVtable window;
    MfcControlCreateMethod create;
    BOOL (MFC_THISCALL *create_ex)(MfcWindow *, DWORD, DWORD, const RECT *, MfcWindow *, UINT);
    MfcControlDrawMethod draw_item;
} MfcHeaderCtrlVtable;

_Static_assert(offsetof(MfcListCtrlVtable, draw_item) == 91 * 4 && offsetof(MfcHeaderCtrlVtable, draw_item) == 93 * 4,
               "DrawItem slots");

static MfcControlCreateMethod control_create_slot(const MfcWindow *control) {
    return ((const MfcControlCreateMethod *)control->vtable)[control_slot_create];
}

static void control_destruct(MfcWindow *control, const MfcWindowVtable *table) {
    control->vtable = table;
    MfcWindowDestroyWindow(control);
    MfcWindowDestroy(control);
}

// CAnimateCtrl、CComboBoxEx、CHeaderCtrl、CHotKeyCtrl、CIPAddressCtrl、CNetAddressCtrl、CPagerCtrl、CProgressCtrl、
// CSliderCtrl、CSpinButtonCtrl、CTabCtrl 共用：經類別的虛擬 Create 建立，成功後再補上延伸樣式。
BOOL MFC_THISCALL MfcControlCreateExThroughCreate(MfcWindow *control, DWORD ex_style, DWORD style, const RECT *rect,
                                                  MfcWindow *parent, UINT id) {
    BOOL created = control_create_slot(control)(control, style, rect, parent, id);
    if (created && ex_style)
        created = MfcWindowModifyExStyle(control, 0, ex_style, 0);
    return created;
}

static BOOL control_child_draw(MfcWindow *control, unsigned slot, UINT message, WPARAM wparam, LPARAM lparam,
                               LRESULT *result) {
    if (message != WM_DRAWITEM)
        return MfcWindowOnChildNotify(control, message, wparam, lparam, result);
    ((const MfcControlDrawMethod *)control->vtable)[slot](control, (DRAWITEMSTRUCT *)lparam);
    return TRUE;
}

// CListCtrl 與 CStatusBarCtrl：反射回來的 WM_DRAWITEM 交給槽 91 的 DrawItem。
BOOL MFC_THISCALL MfcListCtrlOnChildNotify(MfcWindow *control, UINT message, WPARAM wparam, LPARAM lparam,
                                           LRESULT *result) {
    return control_child_draw(control, 91, message, wparam, lparam, result);
}

// CHeaderCtrl 與 CTabCtrl：反射回來的 WM_DRAWITEM 交給槽 93 的 DrawItem。
BOOL MFC_THISCALL MfcHeaderCtrlOnChildNotify(MfcWindow *control, UINT message, WPARAM wparam, LPARAM lparam,
                                             LRESULT *result) {
    return control_child_draw(control, 93, message, wparam, lparam, result);
}

// 沒有覆寫時的虛擬函式預設：繪製、量測與刪除不做事，比較視為相等。
static void MFC_THISCALL control_draw_nothing(MfcWindow *control, DRAWITEMSTRUCT *item) { (void)control; (void)item; }
static void MFC_THISCALL control_measure_nothing(MfcWindow *control, MEASUREITEMSTRUCT *item) { (void)control; (void)item; }
static void MFC_THISCALL control_delete_nothing(MfcWindow *control, DELETEITEMSTRUCT *item) { (void)control; (void)item; }
static int MFC_THISCALL control_compare_equal(MfcWindow *control, COMPAREITEMSTRUCT *item) {
    (void)control;
    (void)item;
    return 0;
}

// CListBox::VKeyToItem／CharToItem 的預設（與 CWnd::OnShowWindow 等共用）：交回目前訊息的預設處理。
int MFC_THISCALL MfcListBoxDefaultToItem(MfcWindow *list, UINT key, UINT index) {
    (void)key;
    (void)index;
    return (int)MfcWindowDefault(list);
}

// 以 WM_GETTEXT 類訊息取回可變長度文字：緩衝區不夠時加大後重取。
typedef int (*ControlTextQuery)(const MfcWindow *control, void *context, WCHAR *buffer, int capacity);

static MfcString *control_query_text(MfcString *out, const MfcWindow *control, void *context, ControlTextQuery query) {
    MfcStringInit(out);
    for (int capacity = control_text_step;; capacity += control_text_step) {
        WCHAR *buffer = string_prepare(out, capacity, string_wide);
        buffer[0] = 0;
        const int length = query(control, context, buffer, capacity);
        if (length < capacity - 1) {
            buffer[capacity - 1] = 0;
            string_release_buffer(out, -1, string_wide);
            return out;
        }
    }
}

// ---- CListBox ----

static const MfcListBoxVtable list_box_vtable;

static const MfcListBoxVtable *list_box_table(const MfcWindow *list) { return (const MfcListBoxVtable *)list->vtable; }

const MfcRuntimeClass *MFC_THISCALL MfcListBoxGetRuntimeClass(const MfcWindow *list) {
    (void)list;
    return &mfc_class_CListBox;
}

BOOL MFC_THISCALL MfcListBoxCreate(MfcWindow *list, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return list->vtable->create(list, L"LISTBOX", NULL, style, rect, parent, id, NULL);
}

void MFC_THISCALL MfcListBoxDestruct(MfcWindow *list) { control_destruct(list, &list_box_vtable.window); }

static MfcWindow *MFC_THISCALL delete_list_box(MfcWindow *list, UINT flags) {
    MfcListBoxDestruct(list);
    if (flags & 1)
        MfcOperatorDelete(list);
    return list;
}

void MFC_THISCALL MfcListBoxGetText(const MfcWindow *list, int index, MfcString *text) {
    const int length = (int)SendMessageW(list->handle, LB_GETTEXTLEN, (WPARAM)index, 0);
    if (length < 0) {
        string_empty(text, string_wide);
        return;
    }
    WCHAR *buffer = string_prepare(text, length, string_wide);
    string_set_length(text, length, string_wide);
    buffer[0] = 0;
    SendMessageW(list->handle, LB_GETTEXT, (WPARAM)index, (LPARAM)buffer);
    string_release_buffer(text, -1, string_wide);
}

UINT MFC_THISCALL MfcListBoxItemFromPoint(const MfcWindow *list, POINT point, BOOL *outside) {
    const DWORD value = (DWORD)SendMessageW(list->handle, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y));
    *outside = HIWORD(value) != 0;
    return LOWORD(value);
}

// 擁有者繪製與鍵盤對應訊息反射回清單方塊本身的虛擬函式。
BOOL MFC_THISCALL MfcListBoxOnChildNotify(MfcWindow *list, UINT message, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    const MfcListBoxVtable *table = list_box_table(list);
    LRESULT value;
    switch (message) {
    case WM_DRAWITEM:
        table->draw_item(list, (DRAWITEMSTRUCT *)lparam);
        return TRUE;
    case WM_MEASUREITEM:
        table->measure_item(list, (MEASUREITEMSTRUCT *)lparam);
        return TRUE;
    case WM_DELETEITEM:
        table->delete_item(list, (DELETEITEMSTRUCT *)lparam);
        return TRUE;
    case WM_COMPAREITEM:
        value = table->compare_item(list, (COMPAREITEMSTRUCT *)lparam);
        break;
    case WM_VKEYTOITEM:
        value = table->vkey_to_item(list, LOWORD(wparam), HIWORD(wparam));
        break;
    case WM_CHARTOITEM:
        value = table->char_to_item(list, LOWORD(wparam), HIWORD(wparam));
        break;
    default:
        return MfcWindowOnChildNotify(list, message, wparam, lparam, result);
    }
    if (result)
        *result = value;
    return TRUE;
}

// ---- CCheckListBox ----

static const MfcCheckListBoxVtable check_list_box_vtable;

static const MfcCheckListBoxVtable *check_list_table(const MfcCheckListBox *list) {
    return (const MfcCheckListBoxVtable *)list->window.vtable;
}

const MfcRuntimeClass *MFC_THISCALL MfcCheckListBoxGetRuntimeClass(const MfcWindow *list) {
    (void)list;
    return &mfc_class_CCheckListBox;
}

void MFC_THISCALL MfcCheckListBoxDestruct(MfcCheckListBox *list) {
    control_destruct(&list->window, &check_list_box_vtable.list.window);
}

static MfcWindow *MFC_THISCALL delete_check_list_box(MfcWindow *list, UINT flags) {
    MfcCheckListBoxDestruct((MfcCheckListBox *)list);
    if (flags & 1)
        MfcOperatorDelete(list);
    return list;
}

// 不經本類別訊息對應、直接交給原始清單方塊程序（取得或寫入真正的項目資料）。
static LRESULT checklist_raw(MfcCheckListBox *list, UINT message, WPARAM wparam, LPARAM lparam) {
    return list->window.vtable->default_proc(&list->window, message, wparam, lparam);
}

static BOOL checklist_has_strings(const MfcCheckListBox *list) { return (MfcWindowGetStyle(&list->window) & LBS_HASSTRINGS) != 0; }

static BOOL checklist_valid_data(LRESULT value) { return value != 0 && value != LB_ERR; }

static MfcCheckListData *checklist_new_data(DWORD_PTR user_data) {
    MfcCheckListData *data = mfc_allocate(sizeof(*data));
    data->check = 0;
    data->enabled = TRUE;
    data->user_data = user_data;
    return data;
}

// 取得或建立項目的核取資料；索引無效時傳回 NULL。
static MfcCheckListData *checklist_item_data(MfcCheckListBox *list, int index) {
    const LRESULT value = checklist_raw(list, LB_GETITEMDATA, (WPARAM)index, 0);
    if (value == LB_ERR)
        return NULL;
    return value ? (MfcCheckListData *)value : checklist_new_data(0);
}

static ULONG_PTR checklist_unwrap(ULONG_PTR value) {
    return checklist_valid_data((LRESULT)value) ? ((const MfcCheckListData *)value)->user_data : value;
}

// 核取方塊大小：有視覺樣式時取主題的 BP_CHECKBOX 實際大小，否則使用傳統 13×13；第一次取得後整個程序共用。
static SIZE checklist_box_size(MfcCheckListBox *list) {
    static LONG cached_cx, cached_cy;
    SIZE size = {InterlockedCompareExchange(&cached_cx, 0, 0), InterlockedCompareExchange(&cached_cy, 0, 0)};
    if (size.cx > 0 && size.cy > 0)
        return size;
    size.cx = size.cy = checklist_fallback_box;
    if (HIWORD(mfc_comctl_version()) >= 6 && IsAppThemed()) {
        const HTHEME theme = OpenThemeData(list->window.handle, L"Button");
        if (theme) {
            const HDC dc = GetDC(list->window.handle);
            const HFONT font = (HFONT)SendMessageW(list->window.handle, WM_GETFONT, 0, 0);
            const HGDIOBJ saved = font && dc ? SelectObject(dc, font) : NULL;
            SIZE part = {0, 0};
            if (SUCCEEDED(GetThemePartSize(theme, dc, checklist_part_checkbox, checklist_state_checked, NULL, TS_TRUE, &part)) &&
                part.cx > 0 && part.cy > 0)
                size = part;
            if (saved)
                SelectObject(dc, saved);
            if (dc)
                ReleaseDC(list->window.handle, dc);
            CloseThemeData(theme);
        }
    }
    InterlockedExchange(&cached_cx, size.cx);
    InterlockedExchange(&cached_cy, size.cy);
    return size;
}

void MFC_THISCALL MfcCheckListBoxSetCheckStyle(MfcCheckListBox *list, UINT style) { list->check_style = style; }

static int checklist_modulus(const MfcCheckListBox *list) { return list->check_style == BS_AUTO3STATE ? 3 : 2; }

static BOOL checklist_manual_style(const MfcCheckListBox *list) {
    return list->check_style == BS_CHECKBOX || list->check_style == BS_3STATE;
}

int MFC_THISCALL MfcCheckListBoxGetCheck(MfcCheckListBox *list, int index) {
    const LRESULT value = checklist_raw(list, LB_GETITEMDATA, (WPARAM)index, 0);
    return checklist_valid_data(value) ? ((const MfcCheckListData *)value)->check : 0;
}

BOOL MFC_THISCALL MfcCheckListBoxIsEnabled(MfcCheckListBox *list, int index) {
    const LRESULT value = checklist_raw(list, LB_GETITEMDATA, (WPARAM)index, 0);
    return checklist_valid_data(value) ? ((const MfcCheckListData *)value)->enabled : TRUE;
}

static int checklist_next_check(MfcCheckListBox *list, int index) {
    const int modulus = checklist_modulus(list);
    const int check = MfcCheckListBoxGetCheck(list, index);
    return (check == modulus ? check : check + 1) % modulus;
}

void MFC_THISCALL MfcCheckListBoxInvalidateCheck(MfcCheckListBox *list, int index) {
    RECT rect = {0, 0, 0, 0};
    SendMessageW(list->window.handle, LB_GETITEMRECT, (WPARAM)index, (LPARAM)&rect);
    rect.right = rect.left + checklist_box_size(list).cx + checklist_box_margin;
    InvalidateRect(list->window.handle, &rect, FALSE);
}

void MFC_THISCALL MfcCheckListBoxInvalidateItem(MfcCheckListBox *list, int index) {
    RECT rect = {0, 0, 0, 0};
    SendMessageW(list->window.handle, LB_GETITEMRECT, (WPARAM)index, (LPARAM)&rect);
    InvalidateRect(list->window.handle, &rect, FALSE);
}

// 兩態樣式不接受不確定狀態，但仍通知協助工具重新讀取。
void MFC_THISCALL MfcCheckListBoxSetCheck(MfcCheckListBox *list, int index, int check) {
    if (check != 2 || (list->check_style != BS_CHECKBOX && list->check_style != BS_AUTOCHECKBOX)) {
        MfcCheckListData *data = checklist_item_data(list, index);
        if (!data)
            return;
        data->check = check;
        checklist_raw(list, LB_SETITEMDATA, (WPARAM)index, (LPARAM)data);
        MfcCheckListBoxInvalidateCheck(list, index);
    }
    NotifyWinEvent(EVENT_OBJECT_STATECHANGE, list->window.handle, OBJID_CLIENT, index + 1);
}

void MFC_THISCALL MfcCheckListBoxEnable(MfcCheckListBox *list, int index, BOOL enabled) {
    MfcCheckListData *data = checklist_item_data(list, index);
    if (!data)
        return;
    data->enabled = enabled;
    checklist_raw(list, LB_SETITEMDATA, (WPARAM)index, (LPARAM)data);
    MfcCheckListBoxInvalidateItem(list, index);
}

RECT *MFC_THISCALL MfcCheckListBoxOnGetCheckPosition(MfcCheckListBox *list, RECT *out, RECT item, RECT box) {
    (void)list;
    (void)item;
    *out = box;
    return out;
}

int MFC_THISCALL MfcCheckListBoxCalcMinimumItemHeight(MfcCheckListBox *list) {
    int height = checklist_box_size(list).cy + 1;
    if ((MfcWindowGetStyle(&list->window) & (LBS_OWNERDRAWFIXED | LBS_HASSTRINGS)) == (LBS_OWNERDRAWFIXED | LBS_HASSTRINGS)) {
        const HDC dc = GetDC(list->window.handle);
        if (dc) {
            const HFONT font = (HFONT)SendMessageW(list->window.handle, WM_GETFONT, 0, 0);
            const HGDIOBJ saved = font ? SelectObject(dc, font) : NULL;
            TEXTMETRICW metrics;
            if (GetTextMetricsW(dc, &metrics)) {
                list->text_height = metrics.tmHeight + metrics.tmExternalLeading;
                if (list->text_height > height)
                    height = list->text_height;
            }
            if (saved)
                SelectObject(dc, saved);
            ReleaseDC(list->window.handle, dc);
        }
    }
    return height;
}

// 找出點所在的項目，並判斷是否落在項目左側的核取方塊區。
int MFC_THISCALL MfcCheckListBoxCheckFromPoint(MfcCheckListBox *list, POINT point, BOOL *in_check) {
    const HWND handle = list->window.handle;
    *in_check = FALSE;
    const int box = checklist_box_size(list).cx + checklist_box_margin;
    const int count = (int)SendMessageW(handle, LB_GETCOUNT, 0, 0);
    const int top = (int)SendMessageW(handle, LB_GETTOPINDEX, 0, 0);
    if ((MfcWindowGetStyle(&list->window) & (LBS_OWNERDRAWFIXED | LBS_MULTICOLUMN)) == LBS_OWNERDRAWFIXED) {
        const int height = (int)SendMessageW(handle, LB_GETITEMHEIGHT, 0, 0);
        if (height <= 0 || point.y < 0)
            return -1;
        const int index = top + point.y / height;
        if (index >= count)
            return -1;
        *in_check = point.x < box;
        return index;
    }
    for (int index = top; index < count; ++index) {
        RECT rect = {0, 0, 0, 0};
        SendMessageW(handle, LB_GETITEMRECT, (WPARAM)index, (LPARAM)&rect);
        if (PtInRect(&rect, point)) {
            *in_check = point.x < rect.left + box;
            return index;
        }
    }
    return -1;
}

static void checklist_notify_parent(MfcCheckListBox *list) {
    const HWND handle = list->window.handle;
    SendMessageW(GetParent(handle), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(handle), checklist_notify_change), (LPARAM)handle);
}

// 多重選取時把同一核取狀態套用到所有已選取且啟用的項目。
void MFC_THISCALL MfcCheckListBoxSetSelectionCheck(MfcCheckListBox *list, int check) {
    const int count = (int)SendMessageW(list->window.handle, LB_GETSELCOUNT, 0, 0);
    if (count <= 0)
        return;
    int *selected = mfc_allocate((size_t)count * sizeof(int));
    const int found = (int)SendMessageW(list->window.handle, LB_GETSELITEMS, (WPARAM)count, (LPARAM)selected);
    for (int i = 0; i < found && i < count; ++i)
        if (MfcCheckListBoxIsEnabled(list, selected[i])) {
            MfcCheckListBoxSetCheck(list, selected[i], check);
            MfcCheckListBoxInvalidateCheck(list, selected[i]);
        }
    MfcOperatorDelete(selected);
}

static BOOL checklist_selected(const MfcCheckListBox *list, int index) {
    return (MfcWindowGetStyle(&list->window) & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) &&
           SendMessageW(list->window.handle, LB_GETSEL, (WPARAM)index, 0) > 0;
}

void MFC_THISCALL MfcCheckListBoxOnLButtonDown(MfcCheckListBox *list, UINT flags, POINT point) {
    (void)flags;
    SetFocus(list->window.handle);
    BOOL in_check = FALSE;
    const int index = MfcCheckListBoxCheckFromPoint(list, point, &in_check);
    if (!MfcCheckListBoxIsEnabled(list, index))
        return;
    if (checklist_manual_style(list) || !in_check) {
        MfcWindowDefault(&list->window);
        return;
    }
    const int check = checklist_next_check(list, index);
    MfcCheckListBoxSetCheck(list, index, check);
    MfcCheckListBoxInvalidateCheck(list, index);
    if (checklist_selected(list, index))
        MfcCheckListBoxSetSelectionCheck(list, check);
    else
        MfcWindowDefault(&list->window);
    checklist_notify_parent(list);
}

void MFC_THISCALL MfcCheckListBoxOnLButtonDblClk(MfcCheckListBox *list, UINT flags, POINT point) {
    BOOL in_check = FALSE;
    MfcCheckListBoxCheckFromPoint(list, point, &in_check);
    if (in_check)
        MfcCheckListBoxOnLButtonDown(list, flags, point);
    else
        MfcWindowDefault(&list->window);
}

// 空白鍵切換插入號所在項目的核取；多重選取清單同時切換選取狀態。
void MFC_THISCALL MfcCheckListBoxOnKeyDown(MfcCheckListBox *list, UINT key, UINT repeat, UINT flags) {
    (void)repeat;
    (void)flags;
    const HWND handle = list->window.handle;
    const int index = key == VK_SPACE ? (int)SendMessageW(handle, LB_GETCARETINDEX, 0, 0) : LB_ERR;
    if (index == LB_ERR || checklist_manual_style(list)) {
        MfcWindowDefault(&list->window);
        return;
    }
    const DWORD style = MfcWindowGetStyle(&list->window);
    if (!MfcCheckListBoxIsEnabled(list, index)) {
        SendMessageW(handle, LB_SETSEL, FALSE, (LPARAM)index);
        return;
    }
    if (style & LBS_MULTIPLESEL) {
        const BOOL selected = SendMessageW(handle, LB_GETSEL, (WPARAM)index, 0) > 0;
        if (selected) {
            MfcCheckListBoxSetCheck(list, index, checklist_next_check(list, index));
            checklist_notify_parent(list);
        }
        SendMessageW(handle, LB_SETSEL, !selected, (LPARAM)index);
        return;
    }
    const int check = checklist_next_check(list, index);
    MfcCheckListBoxSetCheck(list, index, check);
    MfcCheckListBoxInvalidateCheck(list, index);
    if (style & LBS_EXTENDEDSEL)
        MfcCheckListBoxSetSelectionCheck(list, check);
    checklist_notify_parent(list);
}

int MFC_THISCALL MfcCheckListBoxOnCreate(MfcCheckListBox *list, CREATESTRUCTW *create) {
    (void)create;
    if (MfcWindowDefault(&list->window) == -1)
        return -1;
    if ((MfcWindowGetStyle(&list->window) & (LBS_OWNERDRAWFIXED | LBS_HASSTRINGS)) == (LBS_OWNERDRAWFIXED | LBS_HASSTRINGS))
        SendMessageW(list->window.handle, LB_SETITEMHEIGHT, 0, MAKELPARAM(MfcCheckListBoxCalcMinimumItemHeight(list), 0));
    return 0;
}

void MFC_THISCALL MfcCheckListBoxOnSetFont(MfcCheckListBox *list, MfcGdiObject *font, BOOL redraw) {
    (void)font;
    (void)redraw;
    MfcWindowDefault(&list->window);
    if ((MfcWindowGetStyle(&list->window) & (LBS_OWNERDRAWFIXED | LBS_HASSTRINGS)) == (LBS_OWNERDRAWFIXED | LBS_HASSTRINGS))
        SendMessageW(list->window.handle, LB_SETITEMHEIGHT, 0, MAKELPARAM(MfcCheckListBoxCalcMinimumItemHeight(list), 0));
}

// 新增／插入項目：沒有字串的清單以核取資料包住應用程式的項目值。
static LRESULT checklist_add_item(MfcCheckListBox *list, UINT message, WPARAM wparam, LPARAM lparam) {
    MfcCheckListData *data = NULL;
    if (!checklist_has_strings(list)) {
        data = checklist_new_data((DWORD_PTR)lparam);
        lparam = (LPARAM)data;
    }
    const LRESULT result = checklist_raw(list, message, wparam, lparam);
    if (result < 0 && data)
        MfcOperatorDelete(data);
    return result;
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBAddString(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    return checklist_add_item(list, LB_ADDSTRING, wparam, lparam);
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBInsertString(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    return checklist_add_item(list, LB_INSERTSTRING, wparam, lparam);
}

// 沒有字串的清單依應用程式的項目值搜尋：從 start 的下一項開始，到底後回到開頭。
static LRESULT checklist_find_value(MfcCheckListBox *list, WPARAM start, LPARAM value) {
    const int count = (int)checklist_raw(list, LB_GETCOUNT, 0, 0);
    if (count <= 0)
        return LB_ERR;
    const int first = (int)start < 0 || (int)start >= count ? 0 : (int)start + 1;
    for (int step = 0; step < count; ++step) {
        const int index = (first + step) % count;
        if (checklist_unwrap((ULONG_PTR)checklist_raw(list, LB_GETITEMDATA, (WPARAM)index, 0)) == (ULONG_PTR)value)
            return index;
    }
    return LB_ERR;
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBFindString(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    if (checklist_has_strings(list))
        return checklist_raw(list, LB_FINDSTRING, wparam, lparam);
    return checklist_find_value(list, wparam, lparam);
}

// 排序清單的完全比對經 WM_COMPAREITEM（由 PreCompareItem 換成應用程式的值），交給原始程序處理。
LRESULT MFC_THISCALL MfcCheckListBoxOnLBFindStringExact(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    if (MfcWindowGetStyle(&list->window) & (LBS_HASSTRINGS | LBS_SORT))
        return checklist_raw(list, LB_FINDSTRINGEXACT, wparam, lparam);
    return checklist_find_value(list, wparam, lparam);
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBSelectString(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    if (checklist_has_strings(list))
        return checklist_raw(list, LB_SELECTSTRING, wparam, lparam);
    const LRESULT index = checklist_find_value(list, wparam, lparam);
    if (index == LB_ERR)
        return LB_ERR;
    if (MfcWindowGetStyle(&list->window) & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL))
        SendMessageW(list->window.handle, LB_SETSEL, TRUE, index);
    else
        SendMessageW(list->window.handle, LB_SETCURSEL, (WPARAM)index, 0);
    return index;
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBGetItemData(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    const LRESULT value = checklist_raw(list, LB_GETITEMDATA, wparam, lparam);
    if (value == LB_ERR)
        return LB_ERR;
    return value ? (LRESULT)((const MfcCheckListData *)value)->user_data : 0;
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBSetItemData(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    MfcCheckListData *data = checklist_item_data(list, (int)wparam);
    if (!data)
        return LB_ERR;
    data->user_data = (DWORD_PTR)lparam;
    return checklist_raw(list, LB_SETITEMDATA, wparam, (LPARAM)data);
}

// 沒有字串的清單以項目值取代文字；把複製出的核取資料換回應用程式的值。
LRESULT MFC_THISCALL MfcCheckListBoxOnLBGetText(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    const LRESULT result = checklist_raw(list, LB_GETTEXT, wparam, lparam);
    if (result != LB_ERR && lparam && !checklist_has_strings(list))
        *(DWORD_PTR *)lparam = checklist_unwrap(*(const DWORD_PTR *)lparam);
    return result;
}

LRESULT MFC_THISCALL MfcCheckListBoxOnLBSetItemHeight(MfcCheckListBox *list, WPARAM wparam, LPARAM lparam) {
    int height = LOWORD(lparam);
    const int minimum = MfcCheckListBoxCalcMinimumItemHeight(list);
    if (minimum > height)
        height = minimum;
    return checklist_raw(list, LB_SETITEMHEIGHT, wparam, MAKELPARAM(height, 0));
}

// 預設繪製（LBS_OWNERDRAWFIXED＋LBS_HASSTRINGS）：停用項目以灰字、選取項目以醒目色繪出文字。
void MFC_THISCALL MfcCheckListBoxDrawItem(MfcCheckListBox *list, DRAWITEMSTRUCT *item) {
    const HDC dc = item->hDC;
    if ((int)item->itemID >= 0 && (item->itemAction & (ODA_DRAWENTIRE | ODA_SELECT))) {
        const int height = (int)SendMessageW(list->window.handle, LB_GETITEMHEIGHT, item->itemID, 0);
        const BOOL disabled = !IsWindowEnabled(list->window.handle) || !MfcCheckListBoxIsEnabled(list, (int)item->itemID);
        COLORREF text = disabled ? RGB(0x80, 0x80, 0x80) : GetSysColor(COLOR_WINDOWTEXT);
        COLORREF back = GetSysColor(COLOR_WINDOW);
        if (text == back)
            text = RGB(0xc0, 0xc0, 0xc0);
        if (!disabled && (item->itemState & ODS_SELECTED)) {
            text = GetSysColor(COLOR_HIGHLIGHTTEXT);
            back = GetSysColor(COLOR_HIGHLIGHT);
        }
        const COLORREF saved_text = SetTextColor(dc, text);
        const COLORREF saved_back = SetBkColor(dc, back);
        if (!list->text_height)
            MfcCheckListBoxCalcMinimumItemHeight(list);
        MfcString caption;
        MfcStringInit(&caption);
        MfcListBoxGetText(&list->window, (int)item->itemID, &caption);
        int offset = (height - list->text_height) / 2;
        if (offset < 0)
            offset = 0;
        ExtTextOutW(dc, item->rcItem.left, item->rcItem.top + offset, ETO_OPAQUE, &item->rcItem, caption.characters,
                    (UINT)string_data(&caption)->length, NULL);
        MfcStringDestroy(&caption);
        SetTextColor(dc, saved_text);
        SetBkColor(dc, saved_back);
    }
    if (item->itemAction & ODA_FOCUS)
        DrawFocusRect(dc, &item->rcItem);
}

// 核取方塊的位置：項目左側留 1 像素、垂直置中；衍生類別可經 OnGetCheckPosition 改變。
static RECT checklist_box_rect(MfcCheckListBox *list, const DRAWITEMSTRUCT *item, int item_height, SIZE box) {
    RECT check = item->rcItem;
    int offset = (item_height - box.cy) / 2;
    if (offset < 0)
        offset = 0;
    check.left += 1;
    check.top += 1 + offset;
    check.right = check.left + box.cx;
    check.bottom = check.top + box.cy;
    RECT area = item->rcItem;
    area.right = area.left + box.cx + checklist_box_margin;
    RECT placed;
    check_list_table(list)->check_position(list, &placed, area, check);
    return placed;
}

// 以目前背景色清除核取區（含右側留白），避免切換狀態時留下舊像素。
static void checklist_erase_box(HDC dc, const DRAWITEMSTRUCT *item, SIZE box) {
    RECT area = item->rcItem;
    area.right = area.left + box.cx + checklist_box_margin + 1;
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &area, NULL, 0, NULL);
}

static BOOL checklist_item_disabled(MfcCheckListBox *list, const DRAWITEMSTRUCT *item) {
    return !IsWindowEnabled(list->window.handle) || !MfcCheckListBoxIsEnabled(list, (int)item->itemID);
}

// 有視覺樣式時以 Button 主題的 BP_CHECKBOX 繪製；成功時把文字區右移。
BOOL MFC_THISCALL MfcCheckListBoxPreDrawItemThemed(MfcCheckListBox *list, MfcDC *dc, DRAWITEMSTRUCT *item, int check,
                                                    int item_height) {
    if (!IsAppThemed())
        return FALSE;
    const HTHEME theme = OpenThemeData(list->window.handle, L"Button");
    if (!theme)
        return FALSE;
    int state = check == 1 ? checklist_state_checked : check == 2 ? checklist_state_mixed : checklist_state_unchecked;
    if (checklist_item_disabled(list, item))
        state += checklist_state_disabled_offset;
    BOOL drawn = FALSE;
    SIZE box = {0, 0};
    if (SUCCEEDED(GetThemePartSize(theme, dc->handle, checklist_part_checkbox, state, NULL, TS_TRUE, &box))) {
        const RECT placed = checklist_box_rect(list, item, item_height, box);
        checklist_erase_box(dc->handle, item, box);
        if (SUCCEEDED(DrawThemeBackground(theme, dc->handle, checklist_part_checkbox, state, &placed, NULL))) {
            item->rcItem.left += box.cx + 3;
            drawn = TRUE;
        }
    }
    CloseThemeData(theme);
    return drawn;
}

// 沒有視覺樣式時以 DrawFrameControl 的傳統核取方塊繪製三種狀態。
void MFC_THISCALL MfcCheckListBoxPreDrawItemNonThemed(MfcCheckListBox *list, MfcDC *dc, DRAWITEMSTRUCT *item, int check,
                                                      int item_height) {
    const SIZE box = checklist_box_size(list);
    RECT placed = checklist_box_rect(list, item, item_height, box);
    UINT state = DFCS_BUTTONCHECK;
    if (check == 1)
        state |= DFCS_CHECKED;
    else if (check == 2)
        state = DFCS_BUTTON3STATE | DFCS_CHECKED;
    if (checklist_item_disabled(list, item))
        state |= DFCS_INACTIVE;
    const DWORD layout = GetLayout(dc->handle);
    if (layout != GDI_ERROR && layout)
        SetLayout(dc->handle, 0);
    checklist_erase_box(dc->handle, item, box);
    DrawFrameControl(dc->handle, &placed, DFC_BUTTON, state);
    if (layout != GDI_ERROR && layout)
        SetLayout(dc->handle, layout);
    item->rcItem.left += box.cx + 3;
}

// 把項目資料換回應用程式的值，再交給（可能被覆寫的）DrawItem。
void MFC_THISCALL MfcCheckListBoxPreDrawItemHelper(MfcCheckListBox *list, DRAWITEMSTRUCT *item) {
    item->itemData = checklist_unwrap(item->itemData);
    check_list_table(list)->list.draw_item(&list->window, item);
}

void MFC_THISCALL MfcCheckListBoxPreDrawItem(MfcCheckListBox *list, DRAWITEMSTRUCT *source) {
    DRAWITEMSTRUCT item = *source;
    if ((int)item.itemID >= 0 && (item.itemAction & (ODA_DRAWENTIRE | ODA_SELECT))) {
        const int height = (int)SendMessageW(list->window.handle, LB_GETITEMHEIGHT, item.itemID, 0);
        MfcDC *dc = MfcDCFromHandle(item.hDC);
        const BOOL disabled = checklist_item_disabled(list, &item);
        const COLORREF back = GetSysColor((item.itemState & ODS_SELECTED) && !disabled ? COLOR_HIGHLIGHT : COLOR_WINDOW);
        const COLORREF saved = SetBkColor(item.hDC, back);
        const int check = MfcCheckListBoxGetCheck(list, (int)item.itemID);
        if (HIWORD(mfc_comctl_version()) < 6 || !MfcCheckListBoxPreDrawItemThemed(list, dc, &item, check, height))
            MfcCheckListBoxPreDrawItemNonThemed(list, dc, &item, check, height);
        SetBkColor(item.hDC, saved);
    }
    MfcCheckListBoxPreDrawItemHelper(list, &item);
}

void MFC_THISCALL MfcCheckListBoxPreMeasureItem(MfcCheckListBox *list, MEASUREITEMSTRUCT *source) {
    const int minimum = MfcCheckListBoxCalcMinimumItemHeight(list);
    MEASUREITEMSTRUCT item = *source;
    item.itemWidth = (UINT)-1;
    item.itemHeight = (UINT)minimum;
    if (MfcWindowGetStyle(&list->window) & LBS_OWNERDRAWVARIABLE)
        item.itemData = checklist_unwrap((ULONG_PTR)checklist_raw(list, LB_GETITEMDATA, item.itemID, 0));
    check_list_table(list)->list.measure_item(&list->window, &item);
    source->itemHeight = item.itemHeight > (UINT)minimum ? item.itemHeight : (UINT)minimum;
    source->itemWidth = item.itemWidth;
}

int MFC_THISCALL MfcCheckListBoxPreCompareItem(MfcCheckListBox *list, COMPAREITEMSTRUCT *source) {
    COMPAREITEMSTRUCT item = *source;
    item.itemData1 = checklist_unwrap(item.itemData1);
    item.itemData2 = checklist_unwrap(item.itemData2);
    return check_list_table(list)->list.compare_item(&list->window, &item);
}

// 刪除項目時釋放核取資料，應用程式只看到自己的項目值。
void MFC_THISCALL MfcCheckListBoxPreDeleteItem(MfcCheckListBox *list, DELETEITEMSTRUCT *source) {
    DELETEITEMSTRUCT item = *source;
    if (!item.itemData) {
        const LRESULT value = checklist_raw(list, LB_GETITEMDATA, item.itemID, 0);
        if (value != LB_ERR)
            item.itemData = (ULONG_PTR)value;
    }
    if (checklist_valid_data((LRESULT)item.itemData)) {
        MfcCheckListData *data = (MfcCheckListData *)item.itemData;
        item.itemData = data->user_data;
        MfcOperatorDelete(data);
    }
    check_list_table(list)->list.delete_item(&list->window, &item);
}

BOOL MFC_THISCALL MfcCheckListBoxOnChildNotify(MfcCheckListBox *list, UINT message, WPARAM wparam, LPARAM lparam,
                                               LRESULT *result) {
    switch (message) {
    case WM_DRAWITEM:
        MfcCheckListBoxPreDrawItem(list, (DRAWITEMSTRUCT *)lparam);
        return TRUE;
    case WM_MEASUREITEM:
        MfcCheckListBoxPreMeasureItem(list, (MEASUREITEMSTRUCT *)lparam);
        return TRUE;
    case WM_COMPAREITEM: {
        const int value = MfcCheckListBoxPreCompareItem(list, (COMPAREITEMSTRUCT *)lparam);
        if (result)
            *result = value;
        return TRUE;
    }
    case WM_DELETEITEM:
        MfcCheckListBoxPreDeleteItem(list, (DELETEITEMSTRUCT *)lparam);
        return TRUE;
    default:
        return MfcListBoxOnChildNotify(&list->window, message, wparam, lparam, result);
    }
}

// 擁有者繪製固定高度是必要條件；沒有指定可變高度時補上固定高度。
BOOL MFC_THISCALL MfcCheckListBoxCreate(MfcCheckListBox *list, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    if (!(style & LBS_OWNERDRAWVARIABLE))
        style |= LBS_OWNERDRAWFIXED;
    return MfcListBoxCreate(&list->window, style, rect, parent, id);
}

// ---- CCheckListBox 協助工具：子項目是核取按鈕 ----

static BOOL checklist_child_item(MfcCheckListBox *list, VARIANT child) {
    return child.vt == VT_I4 && child.lVal > 0 && child.lVal <= (LONG)SendMessageW(list->window.handle, LB_GETCOUNT, 0, 0);
}

HRESULT MFC_THISCALL MfcCheckListBox_get_accRole(MfcCheckListBox *list, VARIANT child, VARIANT *role) {
    if (!checklist_child_item(list, child))
        return MfcWindow_get_accRole(&list->window, child, role);
    role->vt = VT_I4;
    role->lVal = ROLE_SYSTEM_CHECKBUTTON;
    return S_OK;
}

HRESULT MFC_THISCALL MfcCheckListBox_get_accState(MfcCheckListBox *list, VARIANT child, VARIANT *state) {
    const HRESULT status = MfcWindow_get_accState(&list->window, child, state);
    if (SUCCEEDED(status) && state->vt == VT_I4 && child.vt == VT_I4 && child.lVal) {
        const int check = MfcCheckListBoxGetCheck(list, child.lVal - 1);
        if (check == 1)
            state->lVal |= STATE_SYSTEM_CHECKED;
        else if (check == 2)
            state->lVal |= STATE_SYSTEM_MIXED;
    }
    return status;
}

// 預設動作名稱描述按下後的狀態；沒有字串資源時使用內建英文名稱。
HRESULT MFC_THISCALL MfcCheckListBox_get_accDefaultAction(MfcCheckListBox *list, VARIANT child, BSTR *action) {
    if (!checklist_child_item(list, child))
        return MfcWindow_get_accDefaultAction(&list->window, child, action);
    static const WCHAR *const fallback[] = {L"Uncheck", L"Check", L"Mixed"};
    const int next = checklist_next_check(list, child.lVal - 1);
    MfcString name;
    MfcStringInit(&name);
    if (!string_load_resource(&name, checklist_ids_uncheck + (UINT)next) || !string_data(&name)->length)
        string_set(&name, fallback[next], string_length(fallback[next], string_wide), string_wide);
    *action = SysAllocString(name.characters);
    MfcStringDestroy(&name);
    return *action ? S_OK : E_OUTOFMEMORY;
}

HRESULT MFC_THISCALL MfcCheckListBox_accDoDefaultAction(MfcCheckListBox *list, VARIANT child) {
    if (!checklist_child_item(list, child))
        return MfcWindow_accDoDefaultAction(&list->window, child);
    const int index = child.lVal - 1;
    const int check = checklist_next_check(list, index);
    MfcCheckListBoxSetCheck(list, index, check);
    if (checklist_selected(list, index))
        MfcCheckListBoxSetSelectionCheck(list, check);
    checklist_notify_parent(list);
    SendMessageW(list->window.handle, LB_SETSEL, TRUE, (LPARAM)index);
    return S_OK;
}

const MfcMessageMap *WINAPI MfcCheckListBoxThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_LBUTTONDOWN, 0, 0, 0, 54, MfcCheckListBoxOnLButtonDown},
        {WM_KEYDOWN, 0, 0, 0, 25, MfcCheckListBoxOnKeyDown},
        {WM_CREATE, 0, 0, 0, 13, MfcCheckListBoxOnCreate},
        {WM_LBUTTONDBLCLK, 0, 0, 0, 54, MfcCheckListBoxOnLButtonDblClk},
        {WM_SETFONT, 0, 0, 0, 88, MfcCheckListBoxOnSetFont},
        {LB_ADDSTRING, 0, 0, 0, 14, MfcCheckListBoxOnLBAddString},
        {LB_FINDSTRING, 0, 0, 0, 14, MfcCheckListBoxOnLBFindString},
        {LB_FINDSTRINGEXACT, 0, 0, 0, 14, MfcCheckListBoxOnLBFindStringExact},
        {LB_GETITEMDATA, 0, 0, 0, 14, MfcCheckListBoxOnLBGetItemData},
        {LB_GETTEXT, 0, 0, 0, 14, MfcCheckListBoxOnLBGetText},
        {LB_INSERTSTRING, 0, 0, 0, 14, MfcCheckListBoxOnLBInsertString},
        {LB_SELECTSTRING, 0, 0, 0, 14, MfcCheckListBoxOnLBSelectString},
        {LB_SETITEMDATA, 0, 0, 0, 14, MfcCheckListBoxOnLBSetItemData},
        {LB_SETITEMHEIGHT, 0, 0, 0, 14, MfcCheckListBoxOnLBSetItemHeight},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL check_list_box_message_map(const void *object) {
    (void)object;
    return MfcCheckListBoxThisMessageMap();
}

// ---- CListCtrl ----

static const MfcListCtrlVtable list_ctrl_vtable;

const MfcRuntimeClass *MFC_THISCALL MfcListCtrlGetRuntimeClass(const MfcWindow *list) {
    (void)list;
    return &mfc_class_CListCtrl;
}

void MFC_THISCALL MfcListCtrlDestruct(MfcWindow *list) { control_destruct(list, &list_ctrl_vtable.window); }

static MfcWindow *MFC_THISCALL delete_list_ctrl(MfcWindow *list, UINT flags) {
    MfcListCtrlDestruct(list);
    if (flags & 1)
        MfcOperatorDelete(list);
    return list;
}

BOOL MFC_THISCALL MfcListCtrlCreate(MfcWindow *list, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    AfxEndDeferRegisterClass(control_reg_listview);
    return list->vtable->create(list, WC_LISTVIEWW, NULL, style, rect, parent, id, NULL);
}

BOOL MFC_THISCALL MfcListCtrlCreateEx(MfcWindow *list, DWORD ex_style, DWORD style, const RECT *rect, MfcWindow *parent,
                                      UINT id) {
    BOOL created = MfcListCtrlCreate(list, style, rect, parent, id);
    if (created && ex_style)
        created = MfcWindowModifyExStyle(list, 0, ex_style, 0);
    return created;
}

// 把控制項指向的 HIMAGELIST 包裝成新的 CImageList（由呼叫端刪除）。
static MfcImageList *control_wrap_image_list(HIMAGELIST handle) {
    if (!handle)
        return NULL;
    MfcImageList *list = MfcImageListConstruct(mfc_allocate(sizeof(MfcImageList)));
    MfcImageListAttach(list, handle);
    return list;
}

MfcImageList *MFC_THISCALL MfcListCtrlCreateDragImage(MfcWindow *list, int item, POINT *origin) {
    return control_wrap_image_list((HIMAGELIST)SendMessageW(list->handle, LVM_CREATEDRAGIMAGE, (WPARAM)item, (LPARAM)origin));
}

MfcWindow *MFC_THISCALL MfcListCtrlGetHeaderCtrl(const MfcWindow *list) {
    const HWND header = (HWND)SendMessageW(list->handle, LVM_GETHEADER, 0, 0);
    return header ? MfcWindowFromHandle(header) : NULL;
}

int MFC_THISCALL MfcListCtrlGetCheck(const MfcWindow *list, int item) {
    const UINT state = (UINT)SendMessageW(list->handle, LVM_GETITEMSTATE, (WPARAM)item, LVIS_STATEIMAGEMASK);
    return (int)(state >> 12) - 1;
}

BOOL MFC_THISCALL MfcListCtrlSetCheck(MfcWindow *list, int item, BOOL check) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.stateMask = LVIS_STATEIMAGEMASK;
    entry.state = INDEXTOSTATEIMAGEMASK(check ? 2 : 1);
    return (BOOL)SendMessageW(list->handle, LVM_SETITEMSTATE, (WPARAM)item, (LPARAM)&entry);
}

BOOL MFC_THISCALL MfcListCtrlGetColumnOrderArray(const MfcWindow *list, int *order, int count) {
    if (count == -1) {
        const MfcWindow *header = MfcListCtrlGetHeaderCtrl(list);
        if (!header)
            return FALSE;
        count = (int)SendMessageW(header->handle, HDM_GETITEMCOUNT, 0, 0);
        if (count == -1)
            return FALSE;
    }
    return (BOOL)SendMessageW(list->handle, LVM_GETCOLUMNORDERARRAY, (WPARAM)count, (LPARAM)order);
}

BOOL MFC_THISCALL MfcListCtrlSetColumnOrderArray(MfcWindow *list, int count, int *order) {
    return (BOOL)SendMessageW(list->handle, LVM_SETCOLUMNORDERARRAY, (WPARAM)count, (LPARAM)order);
}

DWORD_PTR MFC_THISCALL MfcListCtrlGetItemData(const MfcWindow *list, int item) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = LVIF_PARAM;
    entry.iItem = item;
    SendMessageW(list->handle, LVM_GETITEMW, 0, (LPARAM)&entry);
    return (DWORD_PTR)entry.lParam;
}

BOOL MFC_THISCALL MfcListCtrlGetItemRect(const MfcWindow *list, int item, RECT *rect, UINT code) {
    rect->left = (LONG)code;
    return (BOOL)SendMessageW(list->handle, LVM_GETITEMRECT, (WPARAM)item, (LPARAM)rect);
}

BOOL MFC_THISCALL MfcListCtrlGetSubItemRect(const MfcWindow *list, int item, int sub_item, int area, RECT *rect) {
    rect->top = sub_item;
    rect->left = area;
    return (BOOL)SendMessageW(list->handle, LVM_GETSUBITEMRECT, (WPARAM)item, (LPARAM)rect);
}

int MFC_THISCALL MfcListCtrlGetItemTextBuffer(const MfcWindow *list, int item, int sub_item, WCHAR *text, int length) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.iSubItem = sub_item;
    entry.cchTextMax = length;
    entry.pszText = text;
    return (int)SendMessageW(list->handle, LVM_GETITEMTEXTW, (WPARAM)item, (LPARAM)&entry);
}

typedef struct ListItemTextQuery {
    int item, sub_item;
} ListItemTextQuery;

static int list_item_text_query(const MfcWindow *list, void *context, WCHAR *buffer, int capacity) {
    const ListItemTextQuery *query = context;
    return MfcListCtrlGetItemTextBuffer(list, query->item, query->sub_item, buffer, capacity);
}

MfcString *MFC_THISCALL MfcListCtrlGetItemText(const MfcWindow *list, MfcString *out, int item, int sub_item) {
    ListItemTextQuery query = {item, sub_item};
    return control_query_text(out, list, &query, list_item_text_query);
}

int MFC_THISCALL MfcListCtrlHitTest(const MfcWindow *list, POINT point, UINT *flags) {
    LVHITTESTINFO info;
    mfc_zero(&info, sizeof(info));
    info.pt = point;
    const int item = (int)SendMessageW(list->handle, LVM_HITTEST, 0, (LPARAM)&info);
    if (flags)
        *flags = info.flags;
    return item;
}

int MFC_THISCALL MfcListCtrlInsertColumn(MfcWindow *list, int column, const WCHAR *heading, int format, int width,
                                         int sub_item) {
    LVCOLUMNW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = LVCF_FMT | LVCF_TEXT;
    entry.fmt = format;
    entry.pszText = (WCHAR *)heading;
    if (width != -1) {
        entry.mask |= LVCF_WIDTH;
        entry.cx = width;
    }
    if (sub_item != -1) {
        entry.mask |= LVCF_SUBITEM;
        entry.iSubItem = sub_item;
    }
    return (int)SendMessageW(list->handle, LVM_INSERTCOLUMNW, (WPARAM)column, (LPARAM)&entry);
}

int MFC_THISCALL MfcListCtrlInsertItem(MfcWindow *list, UINT mask, int item, const WCHAR *text, UINT state, UINT state_mask,
                                       int image, LPARAM param) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = mask;
    entry.iItem = item;
    entry.state = state;
    entry.stateMask = state_mask;
    entry.pszText = (WCHAR *)text;
    entry.iImage = image;
    entry.lParam = param;
    return (int)SendMessageW(list->handle, LVM_INSERTITEMW, 0, (LPARAM)&entry);
}

BOOL MFC_THISCALL MfcListCtrlSetItemIndent(MfcWindow *list, int item, int sub_item, UINT mask, const WCHAR *text, int image,
                                           UINT state, UINT state_mask, LPARAM param, int indent) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = mask;
    entry.iItem = item;
    entry.iSubItem = sub_item;
    entry.state = state;
    entry.stateMask = state_mask;
    entry.pszText = (WCHAR *)text;
    entry.iImage = image;
    entry.lParam = param;
    entry.iIndent = indent;
    return (BOOL)SendMessageW(list->handle, LVM_SETITEMW, 0, (LPARAM)&entry);
}

BOOL MFC_THISCALL MfcListCtrlSetItem(MfcWindow *list, int item, int sub_item, UINT mask, const WCHAR *text, int image,
                                     UINT state, UINT state_mask, LPARAM param) {
    return MfcListCtrlSetItemIndent(list, item, sub_item, mask & ~(UINT)LVIF_INDENT, text, image, state, state_mask, param, 0);
}

BOOL MFC_THISCALL MfcListCtrlSetItemState(MfcWindow *list, int item, UINT state, UINT mask) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.state = state;
    entry.stateMask = mask;
    return (BOOL)SendMessageW(list->handle, LVM_SETITEMSTATE, (WPARAM)item, (LPARAM)&entry);
}

BOOL MFC_THISCALL MfcListCtrlSetItemText(MfcWindow *list, int item, int sub_item, const WCHAR *text) {
    LVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.iSubItem = sub_item;
    entry.pszText = (WCHAR *)text;
    return (BOOL)SendMessageW(list->handle, LVM_SETITEMTEXTW, (WPARAM)item, (LPARAM)&entry);
}

BOOL MFC_THISCALL MfcListCtrlSetItemCountEx(MfcWindow *list, int count, DWORD flags) {
    return (BOOL)SendMessageW(list->handle, LVM_SETITEMCOUNT, (WPARAM)count, (LPARAM)flags);
}

// SetIconSpacing(int, int) 與 SetIconSpacing(CSize) 共用：兩者在堆疊上同樣是寬、高兩個 32 位元值。
SIZE *MFC_THISCALL MfcListCtrlSetIconSpacing(MfcWindow *list, SIZE *out, int cx, int cy) {
    const DWORD previous = (DWORD)SendMessageW(list->handle, LVM_SETICONSPACING, 0, MAKELONG(cx, cy));
    out->cx = (short)LOWORD(previous);
    out->cy = (short)HIWORD(previous);
    return out;
}

static BOOL list_set_background(MfcWindow *list, ULONG source, HBITMAP bitmap, WCHAR *url, BOOL tile, int x_percent,
                                int y_percent) {
    LVBKIMAGEW image;
    mfc_zero(&image, sizeof(image));
    image.ulFlags = source | (tile ? LVBKIF_STYLE_TILE : LVBKIF_STYLE_NORMAL);
    image.hbm = bitmap;
    image.pszImage = url;
    image.xOffsetPercent = x_percent;
    image.yOffsetPercent = y_percent;
    return (BOOL)SendMessageW(list->handle, LVM_SETBKIMAGEW, 0, (LPARAM)&image);
}

BOOL MFC_THISCALL MfcListCtrlSetBkImageUrl(MfcWindow *list, WCHAR *url, BOOL tile, int x_percent, int y_percent) {
    return list_set_background(list, LVBKIF_SOURCE_URL, NULL, url, tile, x_percent, y_percent);
}

BOOL MFC_THISCALL MfcListCtrlSetBkImageBitmap(MfcWindow *list, HBITMAP bitmap, BOOL tile, int x_percent, int y_percent) {
    return list_set_background(list, LVBKIF_SOURCE_HBITMAP, bitmap, NULL, tile, x_percent, y_percent);
}

// CListCtrl 與 CListView 共用：只拿掉由 CImageList 永久物件管理的影像清單，避免控制項銷毀時釋放它。
void MFC_THISCALL MfcListCtrlRemoveImageList(MfcWindow *list, int type) {
    const HIMAGELIST images = (HIMAGELIST)SendMessageW(list->handle, LVM_GETIMAGELIST, (WPARAM)type, 0);
    if (images && MfcImageListFromHandlePermanent(images))
        SendMessageW(list->handle, LVM_SETIMAGELIST, (WPARAM)type, 0);
}

void MFC_THISCALL MfcListCtrlOnNcDestroy(MfcWindow *list) {
    MfcListCtrlRemoveImageList(list, LVSIL_NORMAL);
    MfcListCtrlRemoveImageList(list, LVSIL_SMALL);
    MfcListCtrlRemoveImageList(list, LVSIL_STATE);
    MfcWindowOnNcDestroy(list);
}

const MfcMessageMap *WINAPI MfcListCtrlThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_NCDESTROY, 0, 0, 0, 19, MfcListCtrlOnNcDestroy},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL list_ctrl_message_map(const void *object) {
    (void)object;
    return MfcListCtrlThisMessageMap();
}

// ---- CTreeCtrl ----

static const MfcWindowVtable tree_ctrl_vtable;

const MfcRuntimeClass *MFC_THISCALL MfcTreeCtrlGetRuntimeClass(const MfcWindow *tree) {
    (void)tree;
    return &mfc_class_CTreeCtrl;
}

void MFC_THISCALL MfcTreeCtrlDestruct(MfcWindow *tree) { control_destruct(tree, &tree_ctrl_vtable); }

static MfcWindow *MFC_THISCALL delete_tree_ctrl(MfcWindow *tree, UINT flags) {
    MfcTreeCtrlDestruct(tree);
    if (flags & 1)
        MfcOperatorDelete(tree);
    return tree;
}

BOOL MFC_THISCALL MfcTreeCtrlCreate(MfcWindow *tree, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    AfxEndDeferRegisterClass(control_reg_treeview);
    return tree->vtable->create(tree, WC_TREEVIEWW, NULL, style, rect, parent, id, NULL);
}

BOOL MFC_THISCALL MfcTreeCtrlCreateEx(MfcWindow *tree, DWORD ex_style, DWORD style, const RECT *rect, MfcWindow *parent,
                                      UINT id) {
    BOOL created = MfcTreeCtrlCreate(tree, style, rect, parent, id);
    if (created && ex_style)
        created = MfcWindowModifyExStyle(tree, 0, ex_style, 0);
    return created;
}

MfcImageList *MFC_THISCALL MfcTreeCtrlCreateDragImage(MfcWindow *tree, HTREEITEM item) {
    return control_wrap_image_list((HIMAGELIST)SendMessageW(tree->handle, TVM_CREATEDRAGIMAGE, 0, (LPARAM)item));
}

// 以 TVITEMEXW 讀取指定欄位；回傳 TVM_GETITEM 的結果。
static BOOL tree_get_item(const MfcWindow *tree, HTREEITEM item, UINT mask, UINT state_mask, TVITEMEXW *entry) {
    mfc_zero(entry, sizeof(*entry));
    entry->mask = TVIF_HANDLE | mask;
    entry->hItem = item;
    entry->stateMask = state_mask;
    return (BOOL)SendMessageW(tree->handle, TVM_GETITEMW, 0, (LPARAM)entry);
}

BOOL MFC_THISCALL MfcTreeCtrlGetCheck(const MfcWindow *tree, HTREEITEM item) {
    TVITEMEXW entry;
    tree_get_item(tree, item, TVIF_STATE, TVIS_STATEIMAGEMASK, &entry);
    return (BOOL)((entry.state >> 12) - 1);
}

BOOL MFC_THISCALL MfcTreeCtrlSetCheck(MfcWindow *tree, HTREEITEM item, BOOL check) {
    TVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = TVIF_HANDLE | TVIF_STATE;
    entry.hItem = item;
    entry.stateMask = TVIS_STATEIMAGEMASK;
    entry.state = INDEXTOSTATEIMAGEMASK(check ? 2 : 1);
    return (BOOL)SendMessageW(tree->handle, TVM_SETITEMW, 0, (LPARAM)&entry);
}

DWORD_PTR MFC_THISCALL MfcTreeCtrlGetItemData(const MfcWindow *tree, HTREEITEM item) {
    TVITEMEXW entry;
    tree_get_item(tree, item, TVIF_PARAM, 0, &entry);
    return (DWORD_PTR)entry.lParam;
}

int MFC_THISCALL MfcTreeCtrlGetItemExpandedImageIndex(const MfcWindow *tree, HTREEITEM item) {
    TVITEMEXW entry;
    tree_get_item(tree, item, TVIF_EXPANDEDIMAGE, 0, &entry);
    return entry.iExpandedImage;
}

BOOL MFC_THISCALL MfcTreeCtrlGetItemImage(const MfcWindow *tree, HTREEITEM item, int *image, int *selected_image) {
    TVITEMEXW entry;
    const BOOL found = tree_get_item(tree, item, TVIF_IMAGE | TVIF_SELECTEDIMAGE, 0, &entry);
    if (found) {
        *image = entry.iImage;
        *selected_image = entry.iSelectedImage;
    }
    return found;
}

BOOL MFC_THISCALL MfcTreeCtrlGetItemPartRect(MfcWindow *tree, HTREEITEM item, TVITEMPART part, RECT *rect) {
    TVGETITEMPARTRECTINFO info = {item, rect, part};
    return (BOOL)SendMessageW(tree->handle, TVM_GETITEMPARTRECT, 0, (LPARAM)&info);
}

BOOL MFC_THISCALL MfcTreeCtrlGetItemRect(const MfcWindow *tree, HTREEITEM item, RECT *rect, BOOL text_only) {
    *(HTREEITEM *)rect = item;
    return (BOOL)SendMessageW(tree->handle, TVM_GETITEMRECT, (WPARAM)text_only, (LPARAM)rect);
}

UINT MFC_THISCALL MfcTreeCtrlGetItemState(const MfcWindow *tree, HTREEITEM item, UINT state_mask) {
    TVITEMEXW entry;
    tree_get_item(tree, item, TVIF_STATE, state_mask, &entry);
    return entry.state & state_mask;
}

UINT MFC_THISCALL MfcTreeCtrlGetItemStateEx(const MfcWindow *tree, HTREEITEM item) {
    TVITEMEXW entry;
    tree_get_item(tree, item, TVIF_STATEEX, 0, &entry);
    return entry.uStateEx;
}

static int tree_item_text_query(const MfcWindow *tree, void *context, WCHAR *buffer, int capacity) {
    TVITEMW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = TVIF_HANDLE | TVIF_TEXT;
    entry.hItem = (HTREEITEM)context;
    entry.pszText = buffer;
    entry.cchTextMax = capacity;
    if (!SendMessageW(tree->handle, TVM_GETITEMW, 0, (LPARAM)&entry))
        return 0;
    int length = 0;
    while (length < capacity && buffer[length])
        ++length;
    return length;
}

MfcString *MFC_THISCALL MfcTreeCtrlGetItemText(const MfcWindow *tree, MfcString *out, HTREEITEM item) {
    return control_query_text(out, tree, item, tree_item_text_query);
}

HTREEITEM MFC_THISCALL MfcTreeCtrlHitTest(const MfcWindow *tree, POINT point, UINT *flags) {
    TVHITTESTINFO info;
    mfc_zero(&info, sizeof(info));
    info.pt = point;
    const HTREEITEM item = (HTREEITEM)SendMessageW(tree->handle, TVM_HITTEST, 0, (LPARAM)&info);
    if (flags)
        *flags = info.flags;
    return item;
}

HTREEITEM MFC_THISCALL MfcTreeCtrlInsertItem(MfcWindow *tree, UINT mask, const WCHAR *text, int image, int selected_image,
                                             UINT state, UINT state_mask, LPARAM param, HTREEITEM parent, HTREEITEM after) {
    TVINSERTSTRUCTW insert;
    mfc_zero(&insert, sizeof(insert));
    insert.hParent = parent;
    insert.hInsertAfter = after;
    insert.item.mask = mask;
    insert.item.pszText = (WCHAR *)text;
    insert.item.iImage = image;
    insert.item.iSelectedImage = selected_image;
    insert.item.state = state;
    insert.item.stateMask = state_mask;
    insert.item.lParam = param;
    return (HTREEITEM)SendMessageW(tree->handle, TVM_INSERTITEMW, 0, (LPARAM)&insert);
}

BOOL MFC_THISCALL MfcTreeCtrlItemHasChildren(const MfcWindow *tree, HTREEITEM item) {
    TVITEMEXW entry;
    tree_get_item(tree, item, TVIF_CHILDREN, 0, &entry);
    return entry.cChildren;
}

BOOL MFC_THISCALL MfcTreeCtrlSetItemEx(MfcWindow *tree, HTREEITEM item, UINT mask, const WCHAR *text, int image,
                                       int selected_image, UINT state, UINT state_mask, LPARAM param, UINT state_ex,
                                       HWND window, int expanded_image) {
    TVITEMEXW entry;
    mfc_zero(&entry, sizeof(entry));
    entry.mask = mask;
    entry.hItem = item;
    entry.pszText = (WCHAR *)text;
    entry.iImage = image;
    entry.iSelectedImage = selected_image;
    entry.state = state;
    entry.stateMask = state_mask;
    entry.lParam = param;
    entry.uStateEx = state_ex;
    entry.hwnd = window;
    entry.iExpandedImage = expanded_image;
    return (BOOL)SendMessageW(tree->handle, TVM_SETITEMW, 0, (LPARAM)&entry);
}

BOOL MFC_THISCALL MfcTreeCtrlSetItem(MfcWindow *tree, HTREEITEM item, UINT mask, const WCHAR *text, int image,
                                     int selected_image, UINT state, UINT state_mask, LPARAM param) {
    return MfcTreeCtrlSetItemEx(tree, item, mask & ~(UINT)(TVIF_STATEEX | TVIF_EXPANDEDIMAGE | TVIF_INTEGRAL), text, image,
                                selected_image, state, state_mask, param, 0, NULL, 0);
}

// CTreeCtrl 與 CTreeView 共用：只拿掉由 CImageList 永久物件管理的影像清單。
void MFC_THISCALL MfcTreeCtrlRemoveImageList(MfcWindow *tree, int type) {
    const HIMAGELIST images = (HIMAGELIST)SendMessageW(tree->handle, TVM_GETIMAGELIST, (WPARAM)type, 0);
    if (images && MfcImageListFromHandlePermanent(images))
        SendMessageW(tree->handle, TVM_SETIMAGELIST, (WPARAM)type, 0);
}

void MFC_THISCALL MfcTreeCtrlOnDestroy(MfcWindow *tree) {
    MfcTreeCtrlRemoveImageList(tree, TVSIL_NORMAL);
    MfcTreeCtrlRemoveImageList(tree, TVSIL_STATE);
    MfcWindowDefault(tree);
}

const MfcMessageMap *WINAPI MfcTreeCtrlThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_DESTROY, 0, 0, 0, 19, MfcTreeCtrlOnDestroy},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL tree_ctrl_message_map(const void *object) {
    (void)object;
    return MfcTreeCtrlThisMessageMap();
}

// ---- CHeaderCtrl ----

static const MfcHeaderCtrlVtable header_ctrl_vtable;

const MfcRuntimeClass *MFC_THISCALL MfcHeaderCtrlGetRuntimeClass(const MfcWindow *header) {
    (void)header;
    return &mfc_class_CHeaderCtrl;
}

void MFC_THISCALL MfcHeaderCtrlDestruct(MfcWindow *header) { control_destruct(header, &header_ctrl_vtable.window); }

static MfcWindow *MFC_THISCALL delete_header_ctrl(MfcWindow *header, UINT flags) {
    MfcHeaderCtrlDestruct(header);
    if (flags & 1)
        MfcOperatorDelete(header);
    return header;
}

BOOL MFC_THISCALL MfcHeaderCtrlCreate(MfcWindow *header, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    AfxEndDeferRegisterClass(control_reg_listview);
    return header->vtable->create(header, WC_HEADERW, NULL, style, rect, parent, id, NULL);
}

BOOL MFC_THISCALL MfcHeaderCtrlGetOrderArray(const MfcWindow *header, int *order, int count) {
    if (count < 0) {
        count = (int)SendMessageW(header->handle, HDM_GETITEMCOUNT, 0, 0);
        if (count < 0)
            return FALSE;
    }
    return (BOOL)SendMessageW(header->handle, HDM_GETORDERARRAY, (WPARAM)count, (LPARAM)order);
}

BOOL MFC_THISCALL MfcHeaderCtrlSetOrderArray(MfcWindow *header, int count, int *order) {
    return (BOOL)SendMessageW(header->handle, HDM_SETORDERARRAY, (WPARAM)count, (LPARAM)order);
}

// ---- 本 DLL 的類別 vtable（解構期間與 DLL 自行建立的物件使用） ----

#define CONTROL_WINDOW_METHODS(get_class, remove, map) \
    .runtime_class = get_class, .destroy = remove, .on_command_message = MfcCommandTargetOnCmdMsg, .message_map = map, \
    .pre_translate = MfcWindowPreTranslateMessage, \
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0, \
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo, \
    MFC_WINDOW_COMMON_METHODS

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

static const MfcListBoxVtable list_box_vtable = {
    .window = {
        CONTROL_WINDOW_METHODS(MfcListBoxGetRuntimeClass, delete_list_box, MfcWindowMessageMap),
        .child_notify = MfcListBoxOnChildNotify,
    },
    .create = MfcListBoxCreate, .draw_item = control_draw_nothing, .measure_item = control_measure_nothing,
    .compare_item = control_compare_equal, .delete_item = control_delete_nothing,
    .vkey_to_item = MfcListBoxDefaultToItem, .char_to_item = MfcListBoxDefaultToItem,
};

static const MfcCheckListBoxVtable check_list_box_vtable = {
    .list = {
        .window = {
            CONTROL_WINDOW_METHODS(MfcCheckListBoxGetRuntimeClass, delete_check_list_box, check_list_box_message_map),
            .child_notify = (MfcChildNotify)MfcCheckListBoxOnChildNotify,
            .get_acc_role = (HRESULT (__attribute__((thiscall)) *)(MfcWindow *, VARIANT, VARIANT *))MfcCheckListBox_get_accRole,
            .get_acc_state = (HRESULT (__attribute__((thiscall)) *)(MfcWindow *, VARIANT, VARIANT *))MfcCheckListBox_get_accState,
            .get_acc_default_action =
                (HRESULT (__attribute__((thiscall)) *)(MfcWindow *, VARIANT, BSTR *))MfcCheckListBox_get_accDefaultAction,
            .acc_do_default_action =
                (HRESULT (__attribute__((thiscall)) *)(MfcWindow *, VARIANT))MfcCheckListBox_accDoDefaultAction,
        },
        .create = (MfcControlCreateMethod)MfcCheckListBoxCreate,
        .draw_item = (MfcControlDrawMethod)MfcCheckListBoxDrawItem, .measure_item = control_measure_nothing,
        .compare_item = control_compare_equal, .delete_item = control_delete_nothing,
        .vkey_to_item = MfcListBoxDefaultToItem, .char_to_item = MfcListBoxDefaultToItem,
    },
    .check_position = MfcCheckListBoxOnGetCheckPosition,
};

static const MfcListCtrlVtable list_ctrl_vtable = {
    .window = {
        CONTROL_WINDOW_METHODS(MfcListCtrlGetRuntimeClass, delete_list_ctrl, list_ctrl_message_map),
        .child_notify = MfcListCtrlOnChildNotify,
    },
    .draw_item = control_draw_nothing,
};

static const MfcWindowVtable tree_ctrl_vtable = {
    CONTROL_WINDOW_METHODS(MfcTreeCtrlGetRuntimeClass, delete_tree_ctrl, tree_ctrl_message_map),
};

static const MfcHeaderCtrlVtable header_ctrl_vtable = {
    .window = {
        CONTROL_WINDOW_METHODS(MfcHeaderCtrlGetRuntimeClass, delete_header_ctrl, MfcWindowMessageMap),
        .child_notify = MfcHeaderCtrlOnChildNotify,
    },
    .create = MfcHeaderCtrlCreate, .create_ex = MfcControlCreateExThroughCreate, .draw_item = control_draw_nothing,
};

#pragma GCC diagnostic pop
// CONTROL_WINDOW_METHODS 由 guest_mfc140u_controls2.inc 沿用並在該檔結尾取消定義。
