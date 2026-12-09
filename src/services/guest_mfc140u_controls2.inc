// ---- 第二批控制項包裝：CStatic、CButton／CBitmapButton、CComboBox／CComboBoxEx、CEdit、CScrollBar、
//      CAnimateCtrl、CDateTimeCtrl、CIPAddressCtrl、CProgressCtrl、CSliderCtrl、CSpinButtonCtrl、CTabCtrl、
//      CRichEditCtrl，以及 AfxInitRichEdit 系列 ----
// 與第一批相同：物件由應用程式的 inline 建構函式建立，虛擬函式一律經物件目前的 vtable 呼叫；解構時換回本 DLL
// 的類別 vtable 再銷毀視窗。控制項行為本身由客體 user32／comctl32／RichEdit 視窗類別承擔，這裡只負責 MFC 的
// 參數整理、結構大小欄、狀態轉換與虛擬函式反射。

enum {
    control_reg_updown = 0x40, control_reg_tab = 0x100, control_reg_progress = 0x200, control_reg_trackbar = 0x1000,
    control_reg_animate = 0x2000, control_reg_ipaddress = 0x4000, control_reg_comboex = 0x10000,
    control_reg_date = 0x20000,                                  // AfxEndDeferRegisterClass 的通用控制項位元
    ole_date_valid = 0, ole_date_invalid = 1, ole_date_null = 2, // COleDateTime::DateTimeStatus
    filter_slot_begin_busy = 22, filter_slot_end_busy = 23,      // COleMessageFilter::BeginBusyState／EndBusyState
    rich_edit_unicode_codepage = 1200,                           // GetTextLengthEx 未指定碼頁時使用 UTF-16
    bitmap_button_resize = SWP_NOMOVE | SWP_NOZORDER | SWP_NOREDRAW | SWP_NOACTIVATE,
};

typedef BOOL (MFC_THISCALL *MfcTextControlCreateMethod)(MfcWindow *, const WCHAR *, DWORD, const RECT *, MfcWindow *, UINT);

// CStatic 與 CButton：Create（含文字）在槽 91，DrawItem 在槽 92。
typedef struct MfcTextControlVtable {
    MfcWindowVtable window;
    MfcTextControlCreateMethod create;
    MfcControlDrawMethod draw_item;
} MfcTextControlVtable;

// CScrollBar 只新增 Create；CAnimateCtrl、CDateTimeCtrl、CIPAddressCtrl、CProgressCtrl、CSliderCtrl、
// CSpinButtonCtrl 再加上 CreateEx（槽 92），沿用工具列控制項的 MfcCommonControlVtable。

// CComboBox（sizeof 0x80）：Create、DrawItem、MeasureItem、CompareItem、DeleteItem；CComboBoxEx 再加 CreateEx。
typedef struct MfcComboBoxVtable {
    MfcWindowVtable window;
    MfcControlCreateMethod create;
    MfcControlDrawMethod draw_item;
    void (MFC_THISCALL *measure_item)(MfcWindow *, MEASUREITEMSTRUCT *);
    int (MFC_THISCALL *compare_item)(MfcWindow *, COMPAREITEMSTRUCT *);
    void (MFC_THISCALL *delete_item)(MfcWindow *, DELETEITEMSTRUCT *);
} MfcComboBoxVtable;

typedef struct MfcComboBoxExVtable {
    MfcComboBoxVtable combo;
    BOOL (MFC_THISCALL *create_ex)(MfcWindow *, DWORD, DWORD, const RECT *, MfcWindow *, UINT);
} MfcComboBoxExVtable;

_Static_assert(offsetof(MfcTextControlVtable, draw_item) == 92 * 4 && offsetof(MfcCommonControlVtable, create_ex) == 92 * 4 &&
               offsetof(MfcComboBoxVtable, delete_item) == 95 * 4 && offsetof(MfcComboBoxExVtable, create_ex) == 96 * 4,
               "x86 control vtable slots");

// CBitmapButton（sizeof 0xa0）：一般、按下、焦點與停用四張 CBitmap。
typedef struct MfcBitmapButton {
    MfcWindow window;
    MfcGdiObject normal, selected, focus, disabled;
} MfcBitmapButton;

_Static_assert(offsetof(MfcBitmapButton, normal) == 0x80 && offsetof(MfcBitmapButton, disabled) == 0x98 &&
               sizeof(MfcBitmapButton) == 0xa0, "x86 CBitmapButton");
_Static_assert(offsetof(MfcWinThread, message_filter) == 0x40, "CWinThread::m_pMessageFilter");
_Static_assert(sizeof(CHARFORMATW) == 0x5c && sizeof(CHARFORMAT2W) == 0x74 && sizeof(PARAFORMAT) == 0x9c &&
               sizeof(PARAFORMAT2) == 0xbc && sizeof(TCITEMW) == 0x1c, "RichEdit／Tab 結構大小");

#define CONTROL_RUNTIME_CLASS(name) \
    static const MfcRuntimeClass *MFC_THISCALL name##_runtime_class(const MfcWindow *control) { \
        (void)control; \
        return &mfc_class_##name; \
    }

// 解構函式與 scalar deleting destructor：換回類別 vtable、銷毀視窗，再交給基底解構。
#define CONTROL_DESTRUCTOR(name, function, table) \
    void MFC_THISCALL function(MfcWindow *control) { control_destruct(control, table); } \
    static MfcWindow *MFC_THISCALL name##_delete(MfcWindow *control, UINT flags) { \
        function(control); \
        if (flags & 1) \
            MfcOperatorDelete(control); \
        return control; \
    }

static BOOL control_create_class(MfcWindow *control, const WCHAR *class_name, const WCHAR *text, DWORD style, const RECT *rect,
                                 MfcWindow *parent, UINT id) {
    return control->vtable->create(control, class_name, text, style, rect, parent, id, NULL);
}

static BOOL control_create_common(MfcWindow *control, LONG register_bit, const WCHAR *class_name, DWORD style, const RECT *rect,
                                  MfcWindow *parent, UINT id) {
    AfxEndDeferRegisterClass(register_bit);
    return control_create_class(control, class_name, NULL, style, rect, parent, id);
}

static const MfcTextControlVtable static_vtable, button_vtable;
static const MfcCommonControlVtable scroll_bar_vtable, animate_vtable, date_time_vtable, ip_address_vtable, progress_vtable,
    slider_vtable, spin_button_vtable;
static const MfcComboBoxVtable combo_box_vtable;
static const MfcComboBoxExVtable combo_box_ex_vtable;
static const MfcWindowVtable edit_vtable, rich_edit_vtable;
static const MfcHeaderCtrlVtable tab_ctrl_vtable;

CONTROL_RUNTIME_CLASS(CStatic)
CONTROL_RUNTIME_CLASS(CButton)
CONTROL_RUNTIME_CLASS(CComboBox)
CONTROL_RUNTIME_CLASS(CComboBoxEx)
CONTROL_RUNTIME_CLASS(CEdit)
CONTROL_RUNTIME_CLASS(CScrollBar)
CONTROL_RUNTIME_CLASS(CAnimateCtrl)
CONTROL_RUNTIME_CLASS(CDateTimeCtrl)
CONTROL_RUNTIME_CLASS(CIPAddressCtrl)
CONTROL_RUNTIME_CLASS(CProgressCtrl)
CONTROL_RUNTIME_CLASS(CSliderCtrl)
CONTROL_RUNTIME_CLASS(CSpinButtonCtrl)
CONTROL_RUNTIME_CLASS(CTabCtrl)
CONTROL_RUNTIME_CLASS(CRichEditCtrl)

CONTROL_DESTRUCTOR(static_ctrl, MfcStaticDestruct, &static_vtable.window)
CONTROL_DESTRUCTOR(button, MfcButtonDestruct, &button_vtable.window)
CONTROL_DESTRUCTOR(edit, MfcEditDestruct, &edit_vtable)
CONTROL_DESTRUCTOR(scroll_bar, MfcScrollBarDestruct, &scroll_bar_vtable.window)
CONTROL_DESTRUCTOR(animate, MfcAnimateCtrlDestruct, &animate_vtable.window)
CONTROL_DESTRUCTOR(date_time, MfcDateTimeCtrlDestruct, &date_time_vtable.window)
CONTROL_DESTRUCTOR(ip_address, MfcIPAddressCtrlDestruct, &ip_address_vtable.window)
CONTROL_DESTRUCTOR(progress, MfcProgressCtrlDestruct, &progress_vtable.window)
CONTROL_DESTRUCTOR(slider, MfcSliderCtrlDestruct, &slider_vtable.window)
CONTROL_DESTRUCTOR(spin_button, MfcSpinButtonCtrlDestruct, &spin_button_vtable.window)
CONTROL_DESTRUCTOR(tab_ctrl, MfcTabCtrlDestruct, &tab_ctrl_vtable.window)
CONTROL_DESTRUCTOR(rich_edit, MfcRichEditCtrlDestruct, &rich_edit_vtable)
CONTROL_DESTRUCTOR(combo_box, MfcComboBoxDestruct, &combo_box_vtable.window)

// CComboBoxEx 的解構先以自己的 vtable 銷毀視窗，再交給 CComboBox 的解構（視窗已不存在時不再重複銷毀）。
void MFC_THISCALL MfcComboBoxExDestruct(MfcWindow *combo) {
    combo->vtable = &combo_box_ex_vtable.combo.window;
    MfcWindowDestroyWindow(combo);
    MfcComboBoxDestruct(combo);
}

static MfcWindow *MFC_THISCALL combo_box_ex_delete(MfcWindow *combo, UINT flags) {
    MfcComboBoxExDestruct(combo);
    if (flags & 1)
        MfcOperatorDelete(combo);
    return combo;
}

// ---- 建立函式 ----

BOOL MFC_THISCALL MfcStaticCreate(MfcWindow *control, const WCHAR *text, DWORD style, const RECT *rect, MfcWindow *parent,
                                  UINT id) {
    return control_create_class(control, L"STATIC", text, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcButtonCreate(MfcWindow *control, const WCHAR *text, DWORD style, const RECT *rect, MfcWindow *parent,
                                  UINT id) {
    return control_create_class(control, L"BUTTON", text, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcComboBoxCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_class(control, L"COMBOBOX", NULL, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcEditCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_class(control, L"EDIT", NULL, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcScrollBarCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_class(control, L"SCROLLBAR", NULL, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcComboBoxExCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_comboex, WC_COMBOBOXEXW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcAnimateCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_animate, ANIMATE_CLASSW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcDateTimeCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_date, DATETIMEPICK_CLASSW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcIPAddressCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_ipaddress, WC_IPADDRESSW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcProgressCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_progress, PROGRESS_CLASSW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcSliderCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_trackbar, TRACKBAR_CLASSW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcSpinButtonCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_updown, UPDOWN_CLASSW, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcTabCtrlCreate(MfcWindow *control, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    return control_create_common(control, control_reg_tab, WC_TABCONTROLW, style, rect, parent, id);
}

// ---- 擁有者繪製反射 ----

// CButton 與 CStatic（同一份程式）：反射回來的 WM_DRAWITEM 交給槽 92 的 DrawItem。
BOOL MFC_THISCALL MfcButtonOnChildNotify(MfcWindow *control, UINT message, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    return control_child_draw(control, 92, message, wparam, lparam, result);
}

BOOL MFC_THISCALL MfcComboBoxOnChildNotify(MfcWindow *combo, UINT message, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    const MfcComboBoxVtable *table = (const MfcComboBoxVtable *)combo->vtable;
    switch (message) {
    case WM_DRAWITEM:
        table->draw_item(combo, (DRAWITEMSTRUCT *)lparam);
        return TRUE;
    case WM_MEASUREITEM:
        table->measure_item(combo, (MEASUREITEMSTRUCT *)lparam);
        return TRUE;
    case WM_DELETEITEM:
        table->delete_item(combo, (DELETEITEMSTRUCT *)lparam);
        return TRUE;
    case WM_COMPAREITEM: {
        const LRESULT order = table->compare_item(combo, (COMPAREITEMSTRUCT *)lparam);
        if (result)
            *result = order;
        return TRUE;
    }
    default:
        return MfcWindowOnChildNotify(combo, message, wparam, lparam, result);
    }
}

// ---- CComboBox／CComboBoxEx ----

// 依項目長度配置後取回文字；索引無效（CB_ERR）時與配置負長度相同，丟出 CInvalidArgException。
void MFC_THISCALL MfcComboBoxGetLBText(const MfcWindow *combo, int index, MfcString *text) {
    const int length = (int)SendMessageW(combo->handle, CB_GETLBTEXTLEN, (WPARAM)index, 0);
    if (length < 0)
        AfxThrowInvalidArgException();
    WCHAR *buffer = string_prepare(text, length, string_wide);
    string_set_length(text, length, string_wide);
    SendMessageW(combo->handle, CB_GETLBTEXT, (WPARAM)index, (LPARAM)buffer);
    string_release_buffer(text, -1, string_wide);
}

int MFC_THISCALL MfcComboBoxExDeleteItem(MfcWindow *combo, int index) {
    return (int)SendMessageW(combo->handle, CBEM_DELETEITEM, (WPARAM)index, 0);
}

BOOL MFC_THISCALL MfcComboBoxExGetItem(MfcWindow *combo, COMBOBOXEXITEMW *item) {
    return (BOOL)SendMessageW(combo->handle, CBEM_GETITEMW, 0, (LPARAM)item);
}

int MFC_THISCALL MfcComboBoxExInsertItem(MfcWindow *combo, const COMBOBOXEXITEMW *item) {
    return (int)SendMessageW(combo->handle, CBEM_INSERTITEMW, 0, (LPARAM)item);
}

BOOL MFC_THISCALL MfcComboBoxExSetItem(MfcWindow *combo, const COMBOBOXEXITEMW *item) {
    return (BOOL)SendMessageW(combo->handle, CBEM_SETITEMW, 0, (LPARAM)item);
}

// ---- CBitmapButton ----

static BOOL bitmap_button_load(MfcGdiObject *bitmap, const WCHAR *name) {
    return MfcGdiObjectAttach(bitmap, LoadBitmapW(AfxFindResourceHandle(name, (LPCWSTR)RT_BITMAP), name));
}

// 一般狀態的點陣圖必須載入成功；其餘三張只在有給名稱時載入，任一失敗即傳回 FALSE（已載入的保留）。
BOOL MFC_THISCALL MfcBitmapButtonLoadBitmaps(MfcBitmapButton *button, const WCHAR *normal, const WCHAR *selected,
                                             const WCHAR *focus, const WCHAR *disabled) {
    MfcGdiObjectDeleteObject(&button->normal);
    MfcGdiObjectDeleteObject(&button->selected);
    MfcGdiObjectDeleteObject(&button->focus);
    MfcGdiObjectDeleteObject(&button->disabled);
    if (!bitmap_button_load(&button->normal, normal))
        return FALSE;
    BOOL loaded = TRUE;
    if (selected && !bitmap_button_load(&button->selected, selected))
        loaded = FALSE;
    if (focus && !bitmap_button_load(&button->focus, focus))
        loaded = FALSE;
    if (disabled && !bitmap_button_load(&button->disabled, disabled))
        loaded = FALSE;
    return loaded;
}

// 按鈕大小改成一般狀態點陣圖的大小，不移動、不改 Z 順序也不重繪。
void MFC_THISCALL MfcBitmapButtonSizeToContent(MfcBitmapButton *button) {
    BITMAP info = {0};
    GetObjectW(button->normal.handle, sizeof(info), &info);
    MfcWindowSetPosition(&button->window, NULL, -1, -1, info.bmWidth, info.bmHeight, bitmap_button_resize);
}

static void bitmap_button_name(MfcString *name, const MfcString *base, WCHAR suffix) {
    MfcStringInit(name);
    string_assign(name, base, string_wide);
    string_append_char(name, suffix, string_wide);
}

// 接管對話方塊上的按鈕，依按鈕文字加上 U／D／F／X 字尾載入四張點陣圖；一般狀態載入成功才調整大小並傳回 TRUE。
BOOL MFC_THISCALL MfcBitmapButtonAutoLoad(MfcBitmapButton *button, UINT id, MfcWindow *parent) {
    if (!MfcWindowSubclassItem(&button->window, id, parent))
        return FALSE;
    MfcString text, up, down, focus, disabled;
    MfcStringInit(&text);
    MfcWindowGetWindowTextString(&button->window, &text);
    bitmap_button_name(&up, &text, L'U');
    bitmap_button_name(&down, &text, L'D');
    bitmap_button_name(&focus, &text, L'F');
    bitmap_button_name(&disabled, &text, L'X');
    MfcBitmapButtonLoadBitmaps(button, up.characters, down.characters, focus.characters, disabled.characters);
    MfcStringDestroy(&up);
    MfcStringDestroy(&down);
    MfcStringDestroy(&focus);
    MfcStringDestroy(&disabled);
    MfcStringDestroy(&text);
    if (!button->normal.handle)
        return FALSE;
    MfcBitmapButtonSizeToContent(button);
    return TRUE;
}

// 依按下、焦點、停用的順序挑第一個有對應點陣圖的狀態，否則用一般點陣圖，原尺寸貼到項目矩形左上角。
void MFC_THISCALL MfcBitmapButtonDrawItem(MfcBitmapButton *button, DRAWITEMSTRUCT *item) {
    const MfcGdiObject *bitmap = &button->normal;
    if ((item->itemState & ODS_SELECTED) && button->selected.handle)
        bitmap = &button->selected;
    else if ((item->itemState & ODS_FOCUS) && button->focus.handle)
        bitmap = &button->focus;
    else if ((item->itemState & ODS_DISABLED) && button->disabled.handle)
        bitmap = &button->disabled;
    const HDC memory = CreateCompatibleDC(item->hDC);
    if (!memory)
        return;
    const HGDIOBJ previous = SelectObject(memory, bitmap->handle);
    if (previous) {
        const RECT area = item->rcItem;
        BitBlt(item->hDC, area.left, area.top, area.right - area.left, area.bottom - area.top, memory, 0, 0, SRCCOPY);
        SelectObject(memory, previous);
    }
    DeleteDC(memory);
}

// ---- CIPAddressCtrl／CProgressCtrl／CSliderCtrl／CSpinButtonCtrl ----

// 四個欄位依網路順序由高位元組到低位元組拆出；傳回值是非空白欄位數。
int MFC_THISCALL MfcIPAddressCtrlGetAddress(const MfcWindow *control, BYTE *field0, BYTE *field1, BYTE *field2,
                                            BYTE *field3) {
    DWORD address = 0;
    const int filled = (int)SendMessageW(control->handle, IPM_GETADDRESS, 0, (LPARAM)&address);
    *field0 = (BYTE)FIRST_IPADDRESS(address);
    *field1 = (BYTE)SECOND_IPADDRESS(address);
    *field2 = (BYTE)THIRD_IPADDRESS(address);
    *field3 = (BYTE)FOURTH_IPADDRESS(address);
    return filled;
}

void MFC_THISCALL MfcProgressCtrlGetRange(const MfcWindow *control, int *lower, int *upper) {
    PBRANGE range = {0};
    SendMessageW(control->handle, PBM_GETRANGE, FALSE, (LPARAM)&range);
    *lower = range.iLow;
    *upper = range.iHigh;
}

void MFC_THISCALL MfcSliderCtrlGetRange(const MfcWindow *control, int *minimum, int *maximum) {
    *minimum = (int)SendMessageW(control->handle, TBM_GETRANGEMIN, 0, 0);
    *maximum = (int)SendMessageW(control->handle, TBM_GETRANGEMAX, 0, 0);
}

void MFC_THISCALL MfcSliderCtrlSetRange(MfcWindow *control, int minimum, int maximum, BOOL redraw) {
    SendMessageW(control->handle, TBM_SETRANGEMIN, (WPARAM)redraw, minimum);
    SendMessageW(control->handle, TBM_SETRANGEMAX, (WPARAM)redraw, maximum);
}

void MFC_THISCALL MfcSliderCtrlGetSelection(const MfcWindow *control, int *minimum, int *maximum) {
    *minimum = (int)SendMessageW(control->handle, TBM_GETSELSTART, 0, 0);
    *maximum = (int)SendMessageW(control->handle, TBM_GETSELEND, 0, 0);
}

void MFC_THISCALL MfcSliderCtrlSetSelection(MfcWindow *control, int minimum, int maximum) {
    SendMessageW(control->handle, TBM_SETSELSTART, FALSE, minimum);
    SendMessageW(control->handle, TBM_SETSELEND, FALSE, maximum);
}

// 上下限各占 16 位元（有號），高位字是下限。
void MFC_THISCALL MfcSpinButtonCtrlGetRange(const MfcWindow *control, int *lower, int *upper) {
    const DWORD range = (DWORD)SendMessageW(control->handle, UDM_GETRANGE, 0, 0);
    *lower = (short)HIWORD(range);
    *upper = (short)LOWORD(range);
}

// ---- CDateTimeCtrl 與 COleDateTime／CTime 的 SYSTEMTIME 轉換 ----

// COleDateTime(SYSTEMTIME)：轉成 VARIANT 日期後轉回比對年月日時分秒，換算失敗或欄位不一致即為無效值。
static void ole_date_from_system(MfcOleDateTime *date, const SYSTEMTIME *time) {
    double value = 0;
    SYSTEMTIME check = {0};
    BOOL valid = SystemTimeToVariantTime((SYSTEMTIME *)time, &value) && VariantTimeToSystemTime(value, &check);
    valid = valid && time->wYear == check.wYear && time->wMonth == check.wMonth && time->wDay == check.wDay &&
            time->wHour == check.wHour && time->wMinute == check.wMinute && time->wSecond == check.wSecond;
    date->value = value;
    date->status = valid ? ole_date_valid : ole_date_invalid;
}

static BOOL ole_date_to_system(const MfcOleDateTime *date, SYSTEMTIME *time) {
    return date->status == ole_date_valid && VariantTimeToSystemTime(date->value, time);
}

// CTime(SYSTEMTIME, nDST)：1900 年以前為 0；其餘視為本地時間經 _mktime64 換算，欄位越界或無法換算丟出
// CInvalidArgException。
static MfcTime time_from_system(const SYSTEMTIME *time, int daylight) {
    if (time->wYear < 1900)
        return (MfcTime){0};
    if (time->wMonth < 1 || time->wMonth > 12 || time->wDay < 1 || time->wDay > 31 || time->wHour > 23 ||
        time->wMinute > 59 || time->wSecond > 59)
        AfxThrowInvalidArgException();
    struct tm parts = {
        .tm_sec = time->wSecond, .tm_min = time->wMinute, .tm_hour = time->wHour, .tm_mday = time->wDay,
        .tm_mon = time->wMonth - 1, .tm_year = time->wYear - 1900, .tm_isdst = daylight,
    };
    const __time64_t value = _mktime64(&parts);
    if (value == -1)
        AfxThrowInvalidArgException();
    return (MfcTime){value};
}

// CTime::GetAsSystemTime：以本地時間拆成 SYSTEMTIME，毫秒為 0。
static BOOL time_to_system(const MfcTime *time, SYSTEMTIME *out) {
    struct tm parts;
    if (_localtime64_s(&parts, &time->value))
        return FALSE;
    out->wYear = (WORD)(parts.tm_year + 1900);
    out->wMonth = (WORD)(parts.tm_mon + 1);
    out->wDayOfWeek = (WORD)parts.tm_wday;
    out->wDay = (WORD)parts.tm_mday;
    out->wHour = (WORD)parts.tm_hour;
    out->wMinute = (WORD)parts.tm_min;
    out->wSecond = (WORD)parts.tm_sec;
    out->wMilliseconds = 0;
    return TRUE;
}

// 控制項無值（GDT_NONE）時日期狀態為 null，其他失敗為無效；一律傳回 TRUE。
BOOL MFC_THISCALL MfcDateTimeCtrlGetTimeOle(const MfcWindow *control, MfcOleDateTime *date) {
    SYSTEMTIME time = {0};
    const LRESULT state = SendMessageW(control->handle, DTM_GETSYSTEMTIME, 0, (LPARAM)&time);
    if (state == GDT_VALID)
        ole_date_from_system(date, &time);
    else
        date->status = state == GDT_NONE ? ole_date_null : ole_date_invalid;
    return TRUE;
}

DWORD MFC_THISCALL MfcDateTimeCtrlGetTime(const MfcWindow *control, MfcTime *out) {
    SYSTEMTIME time = {0};
    const DWORD state = (DWORD)SendMessageW(control->handle, DTM_GETSYSTEMTIME, 0, (LPARAM)&time);
    if (state == GDT_VALID)
        *out = time_from_system(&time, -1);
    return state;
}

BOOL MFC_THISCALL MfcDateTimeCtrlSetTimeSystem(MfcWindow *control, SYSTEMTIME *time) {
    return (BOOL)SendMessageW(control->handle, DTM_SETSYSTEMTIME, time ? GDT_VALID : GDT_NONE, (LPARAM)time);
}

// 只有有效且能換成 SYSTEMTIME 的日期設為值，否則清成無值（DTS_SHOWNONE 樣式下顯示未勾選）。
BOOL MFC_THISCALL MfcDateTimeCtrlSetTimeOle(MfcWindow *control, const MfcOleDateTime *date) {
    SYSTEMTIME time = {0};
    const WPARAM state = date->status == ole_date_valid && ole_date_to_system(date, &time) ? GDT_VALID : GDT_NONE;
    return (BOOL)SendMessageW(control->handle, DTM_SETSYSTEMTIME, state, (LPARAM)&time);
}

BOOL MFC_THISCALL MfcDateTimeCtrlSetTime(MfcWindow *control, const MfcTime *value) {
    SYSTEMTIME time = {0};
    const WPARAM state = value && time_to_system(value, &time) ? GDT_VALID : GDT_NONE;
    return (BOOL)SendMessageW(control->handle, DTM_SETSYSTEMTIME, state, (LPARAM)&time);
}

// 範圍的每一端只在控制項回報有設定（GDTR_MIN／GDTR_MAX）時填入，未設定的 COleDateTime 端標為 null。
DWORD MFC_THISCALL MfcDateTimeCtrlGetRangeOle(const MfcWindow *control, MfcOleDateTime *minimum, MfcOleDateTime *maximum) {
    SYSTEMTIME range[2] = {{0}};
    const DWORD flags = (DWORD)SendMessageW(control->handle, DTM_GETRANGE, 0, (LPARAM)range);
    if (minimum) {
        if (flags & GDTR_MIN)
            ole_date_from_system(minimum, &range[0]);
        else
            minimum->status = ole_date_null;
    }
    if (maximum) {
        if (flags & GDTR_MAX)
            ole_date_from_system(maximum, &range[1]);
        else
            maximum->status = ole_date_null;
    }
    return flags;
}

DWORD MFC_THISCALL MfcDateTimeCtrlGetRange(const MfcWindow *control, MfcTime *minimum, MfcTime *maximum) {
    SYSTEMTIME range[2] = {{0}};
    const DWORD flags = (DWORD)SendMessageW(control->handle, DTM_GETRANGE, 0, (LPARAM)range);
    if (minimum && (flags & GDTR_MIN))
        *minimum = time_from_system(&range[0], -1);
    if (maximum && (flags & GDTR_MAX))
        *maximum = time_from_system(&range[1], -1);
    return flags;
}

// null 或無法換算的端不設限制。
BOOL MFC_THISCALL MfcDateTimeCtrlSetRangeOle(MfcWindow *control, const MfcOleDateTime *minimum,
                                             const MfcOleDateTime *maximum) {
    SYSTEMTIME range[2] = {{0}};
    WPARAM flags = 0;
    if (minimum && minimum->status != ole_date_null && ole_date_to_system(minimum, &range[0]))
        flags |= GDTR_MIN;
    if (maximum && maximum->status != ole_date_null && ole_date_to_system(maximum, &range[1]))
        flags |= GDTR_MAX;
    return (BOOL)SendMessageW(control->handle, DTM_SETRANGE, flags, (LPARAM)range);
}

BOOL MFC_THISCALL MfcDateTimeCtrlSetRange(MfcWindow *control, const MfcTime *minimum, const MfcTime *maximum) {
    SYSTEMTIME range[2] = {{0}};
    WPARAM flags = 0;
    if (minimum && time_to_system(minimum, &range[0]))
        flags |= GDTR_MIN;
    if (maximum && time_to_system(maximum, &range[1]))
        flags |= GDTR_MAX;
    return (BOOL)SendMessageW(control->handle, DTM_SETRANGE, flags, (LPARAM)range);
}

// ---- CTabCtrl ----

LONG MFC_THISCALL MfcTabCtrlInsertItemState(MfcWindow *tab, UINT mask, int index, const WCHAR *text, int image, LPARAM data,
                                            DWORD state, DWORD state_mask) {
    TCITEMW item = {.mask = mask, .dwState = state, .dwStateMask = state_mask, .pszText = (WCHAR *)text, .iImage = image,
                    .lParam = data};
    return (LONG)SendMessageW(tab->handle, TCM_INSERTITEMW, (WPARAM)index, (LPARAM)&item);
}

LONG MFC_THISCALL MfcTabCtrlInsertItem(MfcWindow *tab, UINT mask, int index, const WCHAR *text, int image, LPARAM data) {
    return MfcTabCtrlInsertItemState(tab, mask, index, text, image, data, 0, 0);
}

DWORD MFC_THISCALL MfcTabCtrlGetItemState(const MfcWindow *tab, int index, DWORD mask) {
    TCITEMW item = {.mask = TCIF_STATE, .dwStateMask = mask};
    SendMessageW(tab->handle, TCM_GETITEMW, (WPARAM)index, (LPARAM)&item);
    return item.dwState;
}

BOOL MFC_THISCALL MfcTabCtrlSetItemState(MfcWindow *tab, int index, DWORD mask, DWORD state) {
    TCITEMW item = {.mask = TCIF_STATE, .dwState = state, .dwStateMask = mask};
    return (BOOL)SendMessageW(tab->handle, TCM_SETITEMW, (WPARAM)index, (LPARAM)&item);
}

// 影像清單若由 MFC 的 CImageList 長期包裝，銷毀前先從控制項卸下，避免控制項持有即將失效的清單。
void MFC_THISCALL MfcTabCtrlOnDestroy(MfcWindow *tab) {
    const HIMAGELIST images = (HIMAGELIST)SendMessageW(tab->handle, TCM_GETIMAGELIST, 0, 0);
    if (images && MfcImageListFromHandlePermanent(images))
        SendMessageW(tab->handle, TCM_SETIMAGELIST, 0, 0);
    MfcWindowOnDestroy(tab);
}

const MfcMessageMap *WINAPI MfcTabCtrlThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_DESTROY, 0, 0, 0, 19, MfcTabCtrlOnDestroy},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL tab_ctrl_message_map(const void *object) {
    (void)object;
    return MfcTabCtrlThisMessageMap();
}

// ---- AfxInitRichEdit 系列：依版本載入系統目錄中的 RichEdit 程式庫，整個程序只載入一次 ----

static HMODULE rich_edit_libraries[3];

static BOOL rich_edit_load(unsigned slot, const WCHAR *name) {
    if (__atomic_load_n(&rich_edit_libraries[slot], __ATOMIC_ACQUIRE))
        return TRUE;
    WCHAR path[MAX_PATH + 1];
    const UINT length = GetSystemDirectoryW(path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return FALSE;
    UINT at = length;
    if (path[at - 1] != L'\\')
        path[at++] = L'\\';
    for (const WCHAR *from = name; *from; ++from) {
        if (at >= MAX_PATH)
            return FALSE;
        path[at++] = *from;
    }
    path[at] = 0;
    const HMODULE module = LoadLibraryW(path);
    if (!module)
        return FALSE;
    HMODULE expected = NULL;
    if (!__atomic_compare_exchange_n(&rich_edit_libraries[slot], &expected, module, FALSE, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE))
        FreeLibrary(module);                                     // 其他執行緒已先載入
    return TRUE;
}

BOOL WINAPI AfxInitRichEdit(void) { return rich_edit_load(0, L"RICHED32.DLL"); }
BOOL WINAPI AfxInitRichEdit2(void) { return rich_edit_load(1, L"RICHED20.DLL"); }
BOOL WINAPI AfxInitRichEdit5(void) { return rich_edit_load(2, L"MSFTEDIT.DLL"); }

// ---- CRichEditCtrl ----

BOOL MFC_THISCALL MfcRichEditCtrlCreate(MfcWindow *edit, DWORD style, const RECT *rect, MfcWindow *parent, UINT id) {
    if (!AfxInitRichEdit5())
        return FALSE;
    return control_create_class(edit, MSFTEDIT_CLASS, NULL, style, rect, parent, id);
}

BOOL MFC_THISCALL MfcRichEditCtrlCreateEx(MfcWindow *edit, DWORD ex_style, DWORD style, const RECT *rect, MfcWindow *parent,
                                          UINT id) {
    BOOL created = MfcRichEditCtrlCreate(edit, style, rect, parent, id);
    if (created && ex_style)
        created = MfcWindowModifyExStyle(edit, 0, ex_style, 0);
    return created;
}

// 詢問剪貼簿格式時若執行緒有 OLE 訊息篩選器，前後標示忙碌，讓其他程序的呼叫先等待。
BOOL MFC_THISCALL MfcRichEditCtrlCanPaste(const MfcWindow *edit, UINT format) {
    MfcWinThread *thread = AfxGetModuleThreadState()->current_thread;
    void *filter = thread ? thread->message_filter : NULL;
    typedef void (MFC_THISCALL *BusyState)(void *);
    if (filter)
        ((BusyState)virtual_slot(filter, filter_slot_begin_busy))(filter);
    const BOOL can = (BOOL)SendMessageW(edit->handle, EM_CANPASTE, (WPARAM)format, 0);
    if (filter)
        ((BusyState)virtual_slot(filter, filter_slot_end_busy))(filter);
    return can;
}

// CHARFORMAT／PARAFORMAT 系列：由 MFC 填好 cbSize 再交給控制項；wParam 決定作用範圍（預設、選取、選取的字詞）。
static DWORD rich_edit_char_format(const MfcWindow *edit, UINT message, WPARAM scope, void *format, UINT size) {
    *(UINT *)format = size;
    return (DWORD)SendMessageW(edit->handle, message, scope, (LPARAM)format);
}

DWORD MFC_THISCALL MfcRichEditCtrlGetDefaultCharFormat(const MfcWindow *edit, CHARFORMATW *format) {
    return rich_edit_char_format(edit, EM_GETCHARFORMAT, SCF_DEFAULT, format, sizeof(CHARFORMATW));
}

DWORD MFC_THISCALL MfcRichEditCtrlGetDefaultCharFormat2(const MfcWindow *edit, CHARFORMAT2W *format) {
    return rich_edit_char_format(edit, EM_GETCHARFORMAT, SCF_DEFAULT, format, sizeof(CHARFORMAT2W));
}

DWORD MFC_THISCALL MfcRichEditCtrlGetSelectionCharFormat(const MfcWindow *edit, CHARFORMATW *format) {
    return rich_edit_char_format(edit, EM_GETCHARFORMAT, SCF_SELECTION, format, sizeof(CHARFORMATW));
}

DWORD MFC_THISCALL MfcRichEditCtrlGetSelectionCharFormat2(const MfcWindow *edit, CHARFORMAT2W *format) {
    return rich_edit_char_format(edit, EM_GETCHARFORMAT, SCF_SELECTION, format, sizeof(CHARFORMAT2W));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetDefaultCharFormat(MfcWindow *edit, CHARFORMATW *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETCHARFORMAT, SCF_DEFAULT, format, sizeof(CHARFORMATW));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetDefaultCharFormat2(MfcWindow *edit, CHARFORMAT2W *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETCHARFORMAT, SCF_DEFAULT, format, sizeof(CHARFORMAT2W));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetSelectionCharFormat(MfcWindow *edit, CHARFORMATW *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETCHARFORMAT, SCF_SELECTION, format, sizeof(CHARFORMATW));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetSelectionCharFormat2(MfcWindow *edit, CHARFORMAT2W *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETCHARFORMAT, SCF_SELECTION, format, sizeof(CHARFORMAT2W));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetWordCharFormat(MfcWindow *edit, CHARFORMATW *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETCHARFORMAT, SCF_SELECTION | SCF_WORD, format, sizeof(CHARFORMATW));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetWordCharFormat2(MfcWindow *edit, CHARFORMAT2W *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETCHARFORMAT, SCF_SELECTION | SCF_WORD, format, sizeof(CHARFORMAT2W));
}

DWORD MFC_THISCALL MfcRichEditCtrlGetParaFormat(const MfcWindow *edit, PARAFORMAT *format) {
    return rich_edit_char_format(edit, EM_GETPARAFORMAT, 0, format, sizeof(PARAFORMAT));
}

DWORD MFC_THISCALL MfcRichEditCtrlGetParaFormat2(const MfcWindow *edit, PARAFORMAT2 *format) {
    return rich_edit_char_format(edit, EM_GETPARAFORMAT, 0, format, sizeof(PARAFORMAT2));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetParaFormat(MfcWindow *edit, PARAFORMAT *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETPARAFORMAT, 0, format, sizeof(PARAFORMAT));
}

BOOL MFC_THISCALL MfcRichEditCtrlSetParaFormat2(MfcWindow *edit, PARAFORMAT2 *format) {
    return (BOOL)rich_edit_char_format(edit, EM_SETPARAFORMAT, 0, format, sizeof(PARAFORMAT2));
}

IUnknown *MFC_THISCALL MfcRichEditCtrlGetIRichEditOle(const MfcWindow *edit) {
    IUnknown *ole = NULL;
    SendMessageW(edit->handle, EM_GETOLEINTERFACE, 0, (LPARAM)&ole);
    return ole;
}

int MFC_THISCALL MfcRichEditCtrlGetLine(const MfcWindow *edit, int line, WCHAR *buffer) {
    return (int)SendMessageW(edit->handle, EM_GETLINE, (WPARAM)line, (LPARAM)buffer);
}

// 指定長度的版本把容量（以 int 寫入緩衝區開頭）交給控制項；容量放不下一個 int 時丟出 CInvalidArgException。
int MFC_THISCALL MfcRichEditCtrlGetLineLimited(const MfcWindow *edit, int line, WCHAR *buffer, int capacity) {
    if (capacity <= 0 || (unsigned)capacity * sizeof(WCHAR) < sizeof(int))
        AfxThrowInvalidArgException();
    *(int *)buffer = capacity;
    return (int)SendMessageW(edit->handle, EM_GETLINE, (WPARAM)line, (LPARAM)buffer);
}

int MFC_THISCALL MfcRichEditCtrlLineIndex(const MfcWindow *edit, int line) {
    return (int)SendMessageW(edit->handle, EM_LINEINDEX, (WPARAM)line, 0);
}

int MFC_THISCALL MfcRichEditCtrlLineLength(const MfcWindow *edit, int line) {
    return (int)SendMessageW(edit->handle, EM_LINELENGTH, (WPARAM)line, 0);
}

void MFC_THISCALL MfcRichEditCtrlLineScroll(MfcWindow *edit, int lines, int characters) {
    SendMessageW(edit->handle, EM_LINESCROLL, (WPARAM)characters, lines);
}

void MFC_THISCALL MfcRichEditCtrlGetSel(const MfcWindow *edit, LONG *start, LONG *end) {
    CHARRANGE range = {0};
    SendMessageW(edit->handle, EM_EXGETSEL, 0, (LPARAM)&range);
    *start = range.cpMin;
    *end = range.cpMax;
}

void MFC_THISCALL MfcRichEditCtrlSetSel(MfcWindow *edit, LONG start, LONG end) {
    CHARRANGE range = {start, end};
    SendMessageW(edit->handle, EM_EXSETSEL, 0, (LPARAM)&range);
}

// 依選取範圍配置（每個字元預留兩格，與多位元組版本共用的大小規則）後取回選取文字。
MfcString *MFC_THISCALL MfcRichEditCtrlGetSelText(const MfcWindow *edit, MfcString *out) {
    CHARRANGE range = {0};
    SendMessageW(edit->handle, EM_EXGETSEL, 0, (LPARAM)&range);
    const int capacity = (range.cpMax - range.cpMin) * 2 + 2;
    MfcStringInit(out);
    WCHAR *buffer = string_prepare(out, capacity, string_wide);
    string_set_length(out, capacity, string_wide);
    buffer[0] = 0;
    SendMessageW(edit->handle, EM_GETSELTEXT, 0, (LPARAM)buffer);
    string_release_buffer(out, -1, string_wide);
    return out;
}

LONG MFC_THISCALL MfcRichEditCtrlGetTextLengthEx(const MfcWindow *edit, DWORD flags, UINT codepage) {
    GETTEXTLENGTHEX query = {flags, codepage == (UINT)-1 ? rich_edit_unicode_codepage : codepage};
    return (LONG)SendMessageW(edit->handle, EM_GETTEXTLENGTHEX, (WPARAM)&query, 0);
}

int MFC_THISCALL MfcRichEditCtrlGetTextRange(const MfcWindow *edit, int first, int last, MfcString *text) {
    TEXTRANGEW range = {{first, last}, string_prepare(text, (last - first) * 2 + 2, string_wide)};
    const int length = (int)SendMessageW(edit->handle, EM_GETTEXTRANGE, 0, (LPARAM)&range);
    string_release_buffer(text, length, string_wide);
    return length;
}

void MFC_THISCALL MfcRichEditCtrlPasteSpecial(MfcWindow *edit, UINT format, DWORD aspect, HMETAFILE metafile) {
    REPASTESPECIAL special = {aspect, (DWORD_PTR)metafile};
    SendMessageW(edit->handle, EM_PASTESPECIAL, (WPARAM)format, (LPARAM)&special);
}

// ---- 本 DLL 的類別 vtable ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

#define TEXT_CONTROL_VTABLE(name, get_class, remove, draw) \
    static const MfcTextControlVtable name = { \
        .window = { \
            CONTROL_WINDOW_METHODS(get_class, remove, MfcWindowMessageMap), \
            .child_notify = MfcButtonOnChildNotify, \
        }, \
        .create = MfcButtonCreate, .draw_item = draw, \
    }

#define COMMON_CONTROL_VTABLE(name, get_class, remove, create_method) \
    static const MfcCommonControlVtable name = { \
        .window = {CONTROL_WINDOW_METHODS(get_class, remove, MfcWindowMessageMap)}, \
        .create = create_method, .create_ex = MfcControlCreateExThroughCreate, \
    }

static const MfcTextControlVtable static_vtable = {
    .window = {
        CONTROL_WINDOW_METHODS(CStatic_runtime_class, static_ctrl_delete, MfcWindowMessageMap),
        .child_notify = MfcButtonOnChildNotify,
    },
    .create = MfcStaticCreate, .draw_item = control_draw_nothing,
};
TEXT_CONTROL_VTABLE(button_vtable, CButton_runtime_class, button_delete, control_draw_nothing);

static const MfcCommonControlVtable scroll_bar_vtable = {
    .window = {CONTROL_WINDOW_METHODS(CScrollBar_runtime_class, scroll_bar_delete, MfcWindowMessageMap)},
    .create = MfcScrollBarCreate,
};
COMMON_CONTROL_VTABLE(animate_vtable, CAnimateCtrl_runtime_class, animate_delete, MfcAnimateCtrlCreate);
COMMON_CONTROL_VTABLE(date_time_vtable, CDateTimeCtrl_runtime_class, date_time_delete, MfcDateTimeCtrlCreate);
COMMON_CONTROL_VTABLE(ip_address_vtable, CIPAddressCtrl_runtime_class, ip_address_delete, MfcIPAddressCtrlCreate);
COMMON_CONTROL_VTABLE(progress_vtable, CProgressCtrl_runtime_class, progress_delete, MfcProgressCtrlCreate);
COMMON_CONTROL_VTABLE(slider_vtable, CSliderCtrl_runtime_class, slider_delete, MfcSliderCtrlCreate);
COMMON_CONTROL_VTABLE(spin_button_vtable, CSpinButtonCtrl_runtime_class, spin_button_delete, MfcSpinButtonCtrlCreate);

static const MfcComboBoxVtable combo_box_vtable = {
    .window = {
        CONTROL_WINDOW_METHODS(CComboBox_runtime_class, combo_box_delete, MfcWindowMessageMap),
        .child_notify = MfcComboBoxOnChildNotify,
    },
    .create = MfcComboBoxCreate, .draw_item = control_draw_nothing, .measure_item = control_measure_nothing,
    .compare_item = control_compare_equal, .delete_item = control_delete_nothing,
};

static const MfcComboBoxExVtable combo_box_ex_vtable = {
    .combo = {
        .window = {
            CONTROL_WINDOW_METHODS(CComboBoxEx_runtime_class, combo_box_ex_delete, MfcWindowMessageMap),
            .child_notify = MfcComboBoxOnChildNotify,
        },
        .create = MfcComboBoxExCreate, .draw_item = control_draw_nothing, .measure_item = control_measure_nothing,
        .compare_item = control_compare_equal, .delete_item = control_delete_nothing,
    },
    .create_ex = MfcControlCreateExThroughCreate,
};

static const MfcWindowVtable edit_vtable = {
    CONTROL_WINDOW_METHODS(CEdit_runtime_class, edit_delete, MfcWindowMessageMap),
};

static const MfcWindowVtable rich_edit_vtable = {
    CONTROL_WINDOW_METHODS(CRichEditCtrl_runtime_class, rich_edit_delete, MfcWindowMessageMap),
};

static const MfcHeaderCtrlVtable tab_ctrl_vtable = {
    .window = {
        CONTROL_WINDOW_METHODS(CTabCtrl_runtime_class, tab_ctrl_delete, tab_ctrl_message_map),
        .child_notify = MfcHeaderCtrlOnChildNotify,
    },
    .create = MfcTabCtrlCreate, .create_ex = MfcControlCreateExThroughCreate, .draw_item = control_draw_nothing,
};

#pragma GCC diagnostic pop
#undef TEXT_CONTROL_VTABLE
#undef COMMON_CONTROL_VTABLE
#undef CONTROL_RUNTIME_CLASS
#undef CONTROL_DESTRUCTOR
#undef CONTROL_WINDOW_METHODS
