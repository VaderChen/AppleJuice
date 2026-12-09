// ---- 通用對話方塊：CCommonDialog 與色彩、字型、尋找取代、列印、版面設定、檔案及資料夾選取 ----
// 傳統樣式交給 comdlg32，並以 _AfxCommDlgProc 掛勾把通知轉回 MFC 的虛擬函式；Vista 樣式的 CFileDialog
// 改用 IFileDialog，事件經巢狀 COM 部件（XFileDialogEvents／XFileDialogControlEvents）回到同一組虛擬函式。

#include <shobjidl.h>

void MfcDefault_zero_0(void);
void MfcDefault_zero_4(void);
void MfcDefault_zero_12(void);
void MfcDefault_ret_0(void);
void MfcDefault_ret_4(void);
void MfcDefault_ret_8(void);
void MfcDefault_ret_12(void);

enum {
    common_help_file_open = 0x7004, common_help_file_save = 0x7005, common_help_font = 0x7006,
    common_help_color = 0x7007, common_help_print = 0x7008, common_help_print_setup = 0x7009,
    common_help_find = 0x700a, common_help_replace = 0x700b,
    common_psh_help = 0x040e,        // 對話方塊的「說明」按鈕（pshHelp）
    common_psh_print_setup = 0x0400, // 列印對話方塊的「設定」按鈕（psh1）
    common_max_path = 260, common_max_title = 256, common_find_length = 128,
    common_charformat2_size = 0x74,
};

static const GUID common_iid_file_dialog = {0x42f85136, 0xdb7e, 0x439c, {0x85, 0xf1, 0xe4, 0x07, 0x5d, 0x13, 0x5f, 0xc8}};
static const GUID common_iid_file_open_dialog = {0xd57c7288, 0xd4ad, 0x4768, {0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}};
static const GUID common_iid_file_save_dialog = {0x84bccd23, 0x5fde, 0x4cdb, {0xae, 0xa4, 0xaf, 0x64, 0xb8, 0x3d, 0x78, 0xab}};
static const GUID common_iid_file_dialog_customize = {0xe6fdd21a, 0x163f, 0x4975, {0x9c, 0x8c, 0xa6, 0x9f, 0x1b, 0xa3, 0x70, 0x34}};
static const GUID common_iid_file_dialog_events = {0x973510db, 0x7d7f, 0x452b, {0x89, 0x75, 0x74, 0xa8, 0x58, 0x28, 0xd3, 0x54}};
static const GUID common_iid_file_dialog_control_events = {0x36116642, 0xd713, 0x4b97, {0x9b, 0x83, 0x74, 0x84, 0xa9, 0xd0, 0x04, 0x33}};
static const GUID common_iid_shell_item = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
static const GUID common_iid_shell_item2 = {0x7e9fb0d3, 0x919f, 0x4307, {0xab, 0x2e, 0x9b, 0x18, 0x60, 0x31, 0x0c, 0x93}};
static const GUID common_iid_property_store = {0x886d8eeb, 0x8cf2, 0x4446, {0x8d, 0x02, 0xcd, 0xba, 0x1d, 0xbd, 0xcf, 0x99}};
static const GUID common_iid_property_description_list = {0x1f9fc1d0, 0xc39b, 0x4b26, {0x81, 0x7f, 0x01, 0x19, 0x67, 0xd3, 0x44, 0x0e}};
static const GUID common_iid_print_dialog_callback = {0x5852a2c3, 0x6530, 0x11d1, {0xb6, 0xa3, 0x00, 0x00, 0xf8, 0x75, 0x7b, 0xf9}};
static const GUID common_iid_object_with_site = {0xfc4801a3, 0x2ba9, 0x11cf, {0xa2, 0x29, 0x00, 0xaa, 0x00, 0x3d, 0x73, 0x52}};
static const GUID common_clsid_file_open_dialog = {0xdc1c5a9c, 0xe88a, 0x4dde, {0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}};
static const GUID common_clsid_file_save_dialog = {0xc0b4e2f3, 0xba21, 0x4773, {0x8d, 0xba, 0x33, 0x5e, 0xc9, 0x46, 0xeb, 0x8b}};

// CHARFORMATW（0x5c 位元組）；cbSize 至少 0x74 時是 CHARFORMAT2W，wWeight 緊接在 0x5c。
typedef struct MfcCharFormat {
    UINT size;
    DWORD mask, effects;
    LONG height, offset;
    COLORREF color;
    BYTE charset, pitch_and_family;
    WCHAR face[LF_FACESIZE];
} MfcCharFormat;
_Static_assert(sizeof(MfcCharFormat) == 0x5c && offsetof(MfcCharFormat, face) == 0x1a &&
               offsetof(MfcCharFormat, charset) == 0x18, "x86 CHARFORMATW");

static const DWORD common_cfm_bold = 0x1, common_cfm_italic = 0x2, common_cfm_underline = 0x4,
                   common_cfm_strikeout = 0x8, common_cfm_weight = 0x400000, common_cfm_charset = 0x8000000,
                   common_cfm_face = 0x20000000, common_cfm_color = 0x40000000, common_cfm_size = 0x80000000;
static const DWORD common_cfe_bold = 0x1, common_cfe_italic = 0x2, common_cfe_underline = 0x4,
                   common_cfe_strikeout = 0x8;

// ---- 巢狀 COM 部件的介面表 ----

typedef struct MfcPrintCallbackVtable {
    HRESULT (WINAPI *query_interface)(void *, const GUID *, void **);
    ULONG (WINAPI *add_ref)(void *);
    ULONG (WINAPI *release)(void *);
    HRESULT (WINAPI *init_done)(void *);
    HRESULT (WINAPI *selection_change)(void *);
    HRESULT (WINAPI *handle_message)(void *, HWND, UINT, WPARAM, LPARAM, LRESULT *);
} MfcPrintCallbackVtable;

typedef struct MfcObjectSiteVtable {
    HRESULT (WINAPI *query_interface)(void *, const GUID *, void **);
    ULONG (WINAPI *add_ref)(void *);
    ULONG (WINAPI *release)(void *);
    HRESULT (WINAPI *set_site)(void *, IUnknown *);
    HRESULT (WINAPI *get_site)(void *, const GUID *, void **);
} MfcObjectSiteVtable;

// IFileDialogEvents 的七個方法之後，MFC 另外附加 OnHelp。
typedef struct MfcFileEventsVtable {
    HRESULT (WINAPI *query_interface)(void *, const GUID *, void **);
    ULONG (WINAPI *add_ref)(void *);
    ULONG (WINAPI *release)(void *);
    HRESULT (WINAPI *on_file_ok)(void *, IFileDialog *);
    HRESULT (WINAPI *on_folder_changing)(void *, IFileDialog *, IShellItem *);
    HRESULT (WINAPI *on_folder_change)(void *, IFileDialog *);
    HRESULT (WINAPI *on_selection_change)(void *, IFileDialog *);
    HRESULT (WINAPI *on_share_violation)(void *, IFileDialog *, IShellItem *, FDE_SHAREVIOLATION_RESPONSE *);
    HRESULT (WINAPI *on_type_change)(void *, IFileDialog *);
    HRESULT (WINAPI *on_overwrite)(void *, IFileDialog *, IShellItem *, FDE_OVERWRITE_RESPONSE *);
    HRESULT (WINAPI *on_help)(void *, IFileDialog *);
} MfcFileEventsVtable;

typedef struct MfcFileControlEventsVtable {
    HRESULT (WINAPI *query_interface)(void *, const GUID *, void **);
    ULONG (WINAPI *add_ref)(void *);
    ULONG (WINAPI *release)(void *);
    HRESULT (WINAPI *on_item_selected)(void *, IFileDialogCustomize *, DWORD, DWORD);
    HRESULT (WINAPI *on_button_clicked)(void *, IFileDialogCustomize *, DWORD);
    HRESULT (WINAPI *on_check_button_toggled)(void *, IFileDialogCustomize *, DWORD, BOOL);
    HRESULT (WINAPI *on_control_activating)(void *, IFileDialogCustomize *, DWORD);
} MfcFileControlEventsVtable;

// ---- 類別配置（x86 MFC 14；CDialog 含 ULONGLONG，依 8 位元組對齊）----

typedef struct MfcColorDialog { MfcDialog dialog; CHOOSECOLORW cc; } MfcColorDialog;
typedef struct MfcFontDialog { MfcDialog dialog; CHOOSEFONTW cf; LOGFONTW lf; WCHAR style[64]; } MfcFontDialog;
typedef struct MfcFindReplaceDialog {
    MfcDialog dialog;
    FINDREPLACEW fr;
    WCHAR find_what[common_find_length];
    WCHAR replace_with[common_find_length];
} MfcFindReplaceDialog;
// m_pd 是參考：一般建構時指向 m_pdActual，AttachOnSetup 的副本指向原對話方塊的 PRINTDLG。
typedef struct MfcPrintDialog { MfcDialog dialog; PRINTDLGW *pd; PRINTDLGW actual; } MfcPrintDialog;
typedef struct MfcPageSetupDialog { MfcDialog dialog; PAGESETUPDLGW psd; } MfcPageSetupDialog;
typedef struct MfcPrintDialogEx {
    MfcDialog dialog;
    const MfcPrintCallbackVtable *callback;
    const MfcObjectSiteVtable *object_site;
    PRINTDLGEXW pdex;
    IUnknown *site;
} MfcPrintDialogEx;
typedef struct MfcFileDialog {
    MfcDialog dialog;
    OPENFILENAMEW *ofn;
    BOOL vista, pick_folders, pick_non_file_system;
    DWORD cookie;
    IFileDialog *shell;
    IFileDialogCustomize *customize;
    BOOL open;
    MfcString filter;
    WCHAR file_title[common_max_title];
    WCHAR file_name[common_max_path];
    OPENFILENAMEW *ofn_temp;
    BOOL types_set;
    const MfcFileEventsVtable *events;
    const MfcFileControlEventsVtable *control_events;
} MfcFileDialog;

_Static_assert(sizeof(MfcColorDialog) == 0xd0 && offsetof(MfcColorDialog, cc) == 0xa8, "x86 CColorDialog");
_Static_assert(sizeof(MfcFontDialog) == 0x1c0 && offsetof(MfcFontDialog, lf) == 0xe4 &&
               offsetof(MfcFontDialog, style) == 0x140, "x86 CFontDialog");
_Static_assert(sizeof(MfcFindReplaceDialog) == 0x2d0 && offsetof(MfcFindReplaceDialog, find_what) == 0xd0 &&
               offsetof(MfcFindReplaceDialog, replace_with) == 0x1d0, "x86 CFindReplaceDialog");
_Static_assert(sizeof(MfcPrintDialog) == 0xf0 && offsetof(MfcPrintDialog, actual) == 0xac &&
               sizeof(PRINTDLGW) == 0x42, "x86 CPrintDialog");
_Static_assert(sizeof(MfcPageSetupDialog) == 0x100 && offsetof(MfcPageSetupDialog, psd) == 0xa8 &&
               offsetof(PAGESETUPDLGW, rtMargin) == 0x2c, "x86 CPageSetupDialog");
_Static_assert(sizeof(MfcPrintDialogEx) == 0x108 && offsetof(MfcPrintDialogEx, pdex) == 0xb0 &&
               offsetof(MfcPrintDialogEx, site) == 0x104 && offsetof(PRINTDLGEXW, lpCallback) == 0x40,
               "x86 CPrintDialogEx");
_Static_assert(sizeof(MfcFileDialog) == 0x4e8 && offsetof(MfcFileDialog, shell) == 0xbc &&
               offsetof(MfcFileDialog, filter) == 0xc8 && offsetof(MfcFileDialog, file_title) == 0xcc &&
               offsetof(MfcFileDialog, file_name) == 0x2cc && offsetof(MfcFileDialog, ofn_temp) == 0x4d4 &&
               offsetof(MfcFileDialog, events) == 0x4dc && offsetof(MfcFileDialog, control_events) == 0x4e0,
               "x86 CFileDialog");

typedef struct MfcColorDialogVtable {
    MfcDialogVtable dialog;
    BOOL (MFC_THISCALL *on_color_ok)(MfcColorDialog *);
} MfcColorDialogVtable;
typedef struct MfcFindReplaceDialogVtable {
    MfcDialogVtable dialog;
    BOOL (MFC_THISCALL *create)(MfcFindReplaceDialog *, BOOL, LPCWSTR, LPCWSTR, DWORD, MfcWindow *);
} MfcFindReplaceDialogVtable;
typedef struct MfcPrintDialogVtable {
    MfcDialogVtable dialog;
    MfcPrintDialog *(MFC_THISCALL *attach_on_setup)(MfcPrintDialog *);
} MfcPrintDialogVtable;
typedef struct MfcPageSetupDialogVtable {
    MfcDialogVtable dialog;
    UINT (MFC_THISCALL *pre_draw_page)(MfcPageSetupDialog *, WORD, WORD, LPPAGESETUPDLGW);
    UINT (MFC_THISCALL *on_draw_page)(MfcPageSetupDialog *, MfcDC *, UINT, RECT *);
} MfcPageSetupDialogVtable;
typedef struct MfcFileDialogVtable {
    MfcDialogVtable dialog;
    void (MFC_THISCALL *update_ofn)(MfcFileDialog *);
    UINT (MFC_THISCALL *on_share_violation)(MfcFileDialog *, LPCWSTR);
    BOOL (MFC_THISCALL *on_file_name_ok)(MfcFileDialog *);
    void (MFC_THISCALL *on_lb_sel_changed)(MfcFileDialog *, UINT, UINT, UINT);
    void (MFC_THISCALL *on_init_done)(MfcFileDialog *);
    void (MFC_THISCALL *on_file_name_change)(MfcFileDialog *);
    void (MFC_THISCALL *on_folder_change)(MfcFileDialog *);
    void (MFC_THISCALL *on_type_change)(MfcFileDialog *);
    void (MFC_THISCALL *on_item_selected)(MfcFileDialog *, DWORD, DWORD);
    void (MFC_THISCALL *on_button_clicked)(MfcFileDialog *, DWORD);
    void (MFC_THISCALL *on_check_button_toggled)(MfcFileDialog *, DWORD, BOOL);
    void (MFC_THISCALL *on_control_activating)(MfcFileDialog *, DWORD);
} MfcFileDialogVtable;

_Static_assert(sizeof(MfcColorDialogVtable) == 102 * 4 && sizeof(MfcFindReplaceDialogVtable) == 102 * 4 &&
               sizeof(MfcPrintDialogVtable) == 102 * 4 && sizeof(MfcPageSetupDialogVtable) == 103 * 4 &&
               sizeof(MfcFileDialogVtable) == 113 * 4 && offsetof(MfcFileDialogVtable, on_file_name_ok) == 103 * 4,
               "x86 common dialog vtables");

static const MfcDialogVtable common_dialog_vtable, font_dialog_vtable, print_dialog_ex_vtable;
static const MfcColorDialogVtable color_dialog_vtable;
static const MfcFindReplaceDialogVtable find_replace_dialog_vtable;
static const MfcPrintDialogVtable print_dialog_vtable;
static const MfcPageSetupDialogVtable page_setup_dialog_vtable;
static const MfcFileDialogVtable file_dialog_vtable, folder_picker_dialog_vtable;
static const MfcPrintCallbackVtable print_dialog_ex_callback_vtable;
static const MfcObjectSiteVtable print_dialog_ex_site_vtable;
static const MfcFileEventsVtable file_dialog_events_vtable;
static const MfcFileControlEventsVtable file_dialog_control_events_vtable;

// ---- 路徑與字串輔助 ----

// 路徑最後一段（檔名）開始的位置；沒有可移除的部分時傳回字串長度。
// 前導的一或兩個反斜線（根目錄或 UNC 前綴）不算分隔；「X:」之後若緊接反斜線，保留到該反斜線為止。
static size_t common_file_spec_start(const WCHAR *path) {
    size_t at = 0, spec = 0;
    for (int lead = 0; lead < 2 && path[at] == L'\\'; ++lead)
        spec = ++at;
    while (path[at]) {
        if (path[at] == L'\\') {
            spec = at;
        } else if (path[at] == L':') {
            spec = ++at;
            if (!path[at])
                break;
            if (path[at] == L'\\')
                spec = at + 1;
        }
        ++at;
    }
    return path[spec] ? spec : at;
}

static void common_remove_file_spec(WCHAR *path) { path[common_file_spec_start(path)] = 0; }

// 檔名在完整路徑中的位置：去掉檔名後的資料夾長度，再跳過其後的一個反斜線。
static size_t common_file_offset(const WCHAR *path) {
    size_t offset = common_file_spec_start(path);
    if (path[offset] == L'\\')
        ++offset;
    return offset;
}

// 最後一個路徑元件：分隔字元（\、/、:）之後還有非分隔字元時，從其後開始。
static const WCHAR *common_find_file_name(const WCHAR *path) {
    const WCHAR *name = path;
    for (const WCHAR *at = path; *at; ++at)
        if ((*at == L'\\' || *at == L'/' || *at == L':') && at[1] && at[1] != L'\\' && at[1] != L'/')
            name = at + 1;
    return name;
}

// 副檔名的「.」位置（最後一個反斜線或空白之後）；沒有副檔名時指向結尾的 NUL。
static WCHAR *common_find_extension(const WCHAR *path) {
    const WCHAR *dot = NULL, *at = path;
    for (; *at; ++at) {
        if (*at == L'\\' || *at == L' ')
            dot = NULL;
        else if (*at == L'.')
            dot = at;
    }
    return (WCHAR *)(dot ? dot : at);
}

static MfcString *common_string_result(MfcString *out, const WCHAR *text) {
    MfcStringInit(out);
    if (text && *text)
        string_assign_pointer(out, text);
    return out;
}

// 取副檔名（不含「.」）；沒有副檔名時為空字串。
static void common_extension_of(MfcString *out, const WCHAR *path) {
    const WCHAR *extension = common_find_extension(path);
    string_assign_pointer(out, *extension == L'.' ? extension + 1 : L"");
}

// DEVNAMES 的驅動程式、裝置與連接埠名稱（欄位 0、1、2）。與 MFC 相同，鎖定後不解除。
static MfcString *common_device_string(MfcString *out, HGLOBAL names, unsigned field) {
    MfcStringInit(out);
    const WORD *offsets = names ? GlobalLock(names) : NULL;
    if (offsets)
        string_assign_pointer(out, (const WCHAR *)offsets + offsets[field]);
    return out;
}

static DEVMODEW *common_device_mode(HGLOBAL mode) { return mode ? GlobalLock(mode) : NULL; }

// SHCreateItemFromParsingName 與 PSGetPropertyDescriptionListFromString 在首次需要時才載入。
typedef HRESULT (WINAPI *MfcCreateShellItemProc)(PCWSTR, IBindCtx *, REFIID, void **);
typedef HRESULT (WINAPI *MfcPropertyListProc)(PCWSTR, REFIID, void **);

static FARPROC common_resolve(FARPROC *procedure, LONG *resolved, const WCHAR *module_name, const char *name) {
    if (!__atomic_load_n(resolved, __ATOMIC_ACQUIRE)) {
        const HMODULE module = LoadLibraryW(module_name);
        const FARPROC found = module ? GetProcAddress(module, name) : NULL;
        __atomic_store_n(procedure, found, __ATOMIC_RELAXED);
        __atomic_store_n(resolved, 1, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(procedure, __ATOMIC_RELAXED);
}

static HRESULT common_create_shell_item(const WCHAR *path, const GUID *iid, void **out) {
    static FARPROC procedure;
    static LONG resolved;
    *out = NULL;
    const MfcCreateShellItemProc create = (MfcCreateShellItemProc)(void *)common_resolve(
        &procedure, &resolved, L"shell32.dll", "SHCreateItemFromParsingName");
    return create ? create(path, NULL, iid, out) : E_NOTIMPL;
}

static HRESULT common_property_list(const WCHAR *text, void **out) {
    static FARPROC procedure;
    static LONG resolved;
    *out = NULL;
    const MfcPropertyListProc parse = (MfcPropertyListProc)(void *)common_resolve(
        &procedure, &resolved, L"propsys.dll", "PSGetPropertyDescriptionListFromString");
    return parse ? parse(text, &common_iid_property_description_list, out) : E_NOTIMPL;
}

// ---- CCommonDialog ----

void MFC_THISCALL MfcCommonDialogOnOK(MfcDialog *dialog) {
    if (MfcWindowUpdateData(&dialog->window, TRUE))
        MfcWindowDefault(&dialog->window);
}

// OnCancel 與 OnPaint 都只交給通用對話方塊自己的預設程序（MFC 兩者共用同一個入口）。
void MFC_THISCALL MfcCommonDialogOnCancel(MfcDialog *dialog) { MfcWindowDefault(&dialog->window); }

BOOL MFC_THISCALL MfcCommonDialogOnHelpInfo(MfcDialog *dialog, HELPINFO *info) {
    (void)info;
    return MfcWindowDefault(&dialog->window) != 0;
}

const MfcMessageMap *WINAPI MfcCommonDialogThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_HELP, 0, 0, 0, 7, MfcCommonDialogOnHelpInfo},
        {WM_PAINT, 0, 0, 0, 19, MfcCommonDialogOnCancel},
        {0},
    };
    static const MfcMessageMap map = {MfcDialogThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL common_dialog_message_map(const void *object) {
    (void)object;
    return MfcCommonDialogThisMessageMap();
}

// CColorDialog、CFontDialog、CFindReplaceDialog、CPrintDialog、CPageSetupDialog 與 CPrintDialogEx 共用的解構。
void MFC_THISCALL MfcCommonDialogDestruct(MfcDialog *dialog) {
    dialog->window.vtable = &common_dialog_vtable.window;
    MfcDialogDestroy(dialog);
}

#define COMMON_DIALOG_DELETE(name, type)                                                         \
    static MfcWindow *MFC_THISCALL name(MfcWindow *window, UINT flags) {                         \
        return object_delete(window, flags, (MfcObjectDestructor)MfcCommonDialogDestruct, sizeof(type)); \
    }
COMMON_DIALOG_DELETE(delete_common_dialog, MfcDialog)
COMMON_DIALOG_DELETE(delete_color_dialog, MfcColorDialog)
COMMON_DIALOG_DELETE(delete_font_dialog, MfcFontDialog)
COMMON_DIALOG_DELETE(delete_find_replace_dialog, MfcFindReplaceDialog)
COMMON_DIALOG_DELETE(delete_print_dialog, MfcPrintDialog)
COMMON_DIALOG_DELETE(delete_page_setup_dialog, MfcPageSetupDialog)
COMMON_DIALOG_DELETE(delete_print_dialog_ex, MfcPrintDialogEx)
#undef COMMON_DIALOG_DELETE

// ---- comdlg32 掛勾程序 ----

static UINT common_msg_lbselchange, common_msg_share_violation, common_msg_file_ok, common_msg_color_ok,
    common_msg_help, common_msg_set_rgb;

static UINT common_message(const UINT *slot) { return __atomic_load_n(slot, __ATOMIC_RELAXED); }

UINT_PTR CALLBACK MfcAfxCommDlgProc(HWND handle, UINT message, WPARAM wparam, LPARAM lparam) {
    if (!handle)
        return 0;
    MfcThreadState *thread = AfxGetThreadState();
    // Explorer 樣式的 CFileDialog 不經 CBT 掛勾，在第一個掛勾訊息時才接上 MFC 物件。
    if (thread->alternate_window_init && !MfcWindowFromHandlePermanent(handle)) {
        MfcWindowSubclass(thread->alternate_window_init, handle);
        thread->alternate_window_init = NULL;
    }
    if (message == WM_INITDIALOG) {
        __atomic_store_n(&common_msg_lbselchange, RegisterWindowMessageW(LBSELCHSTRINGW), __ATOMIC_RELAXED);
        __atomic_store_n(&common_msg_share_violation, RegisterWindowMessageW(SHAREVISTRINGW), __ATOMIC_RELAXED);
        __atomic_store_n(&common_msg_file_ok, RegisterWindowMessageW(FILEOKSTRINGW), __ATOMIC_RELAXED);
        __atomic_store_n(&common_msg_color_ok, RegisterWindowMessageW(COLOROKSTRINGW), __ATOMIC_RELAXED);
        __atomic_store_n(&common_msg_help, RegisterWindowMessageW(HELPMSGSTRINGW), __ATOMIC_RELAXED);
        __atomic_store_n(&common_msg_set_rgb, RegisterWindowMessageW(SETRGBSTRINGW), __ATOMIC_RELAXED);
        return (UINT_PTR)MfcAfxDlgProc(handle, message, wparam, lparam);
    }
    const UINT help = common_message(&common_msg_help);
    if ((help && message == help) || (message == WM_COMMAND && LOWORD(wparam) == common_psh_help)) {
        SendMessageW(handle, WM_COMMAND, mfc_id_help, 0);
        return 1;
    }
    if (message < 0xc000)
        return 0;
    MfcWindow *window = MfcWindowFromHandlePermanent(handle);
    if (!window)
        return 0;
    if (MfcObjectIsKindOf(window, &mfc_class_CFileDialog)) {
        MfcFileDialog *file = (MfcFileDialog *)window;
        // Explorer 樣式改以 WM_NOTIFY（CDN_*）通知，這些註冊訊息只屬於舊樣式。
        if (file->ofn->Flags & OFN_EXPLORER)
            return 0;
        const MfcFileDialogVtable *table = (const MfcFileDialogVtable *)window->vtable;
        if (message == common_message(&common_msg_share_violation))
            return table->on_share_violation(file, (LPCWSTR)lparam);
        if (message == common_message(&common_msg_file_ok)) {
            file->ofn_temp = (OPENFILENAMEW *)lparam;
            const BOOL refused = table->on_file_name_ok(file);
            file->ofn_temp = NULL;
            return refused;
        }
        if (message == common_message(&common_msg_lbselchange))
            table->on_lb_sel_changed(file, (UINT)wparam, LOWORD(lparam), HIWORD(lparam));
        return 0;
    }
    if (message == common_message(&common_msg_color_ok) && MfcObjectIsKindOf(window, &mfc_class_CColorDialog))
        return ((const MfcColorDialogVtable *)window->vtable)->on_color_ok((MfcColorDialog *)window);
    return 0;
}

// ---- CColorDialog ----

static COLORREF common_custom_colors[16] = {
    0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
    0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
};

COLORREF *WINAPI MfcColorDialogGetSavedCustomColors(void) { return common_custom_colors; }

MfcColorDialog *MFC_THISCALL MfcColorDialogConstruct(MfcColorDialog *dialog, COLORREF initial, DWORD flags,
                                                     MfcWindow *parent) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->dialog.window.vtable = &color_dialog_vtable.dialog.window;
    mfc_zero(&dialog->cc, sizeof(dialog->cc));
    dialog->dialog.help_id = common_help_color;
    dialog->cc.lStructSize = sizeof(dialog->cc);
    dialog->cc.lpCustColors = MfcColorDialogGetSavedCustomColors();
    dialog->cc.Flags = flags | CC_ENABLEHOOK;
    dialog->cc.lpfnHook = MfcAfxCommDlgProc;
    dialog->cc.rgbResult = initial;
    if (initial)
        dialog->cc.Flags |= CC_RGBINIT;
    return dialog;
}

INT_PTR MFC_THISCALL MfcColorDialogDoModal(MfcDialog *dialog) {
    MfcColorDialog *color = (MfcColorDialog *)dialog;
    color->cc.hwndOwner = MfcDialogPreModal(dialog);
    const INT_PTR result = ChooseColorW(&color->cc);
    MfcDialogPostModal(dialog);
    return result ? result : IDCANCEL;
}

void MFC_THISCALL MfcColorDialogSetCurrentColor(MfcColorDialog *dialog, COLORREF color) {
    SendMessageW(dialog->dialog.window.handle, common_message(&common_msg_set_rgb), 0, (LPARAM)color);
}

// ---- CFontDialog ----

static void font_dialog_init(MfcFontDialog *dialog, DWORD flags, MfcDC *printer, MfcWindow *parent) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->dialog.window.vtable = &font_dialog_vtable.window;
    mfc_zero(&dialog->cf, sizeof(dialog->cf));
    mfc_zero(&dialog->lf, sizeof(dialog->lf));
    mfc_zero(dialog->style, sizeof(dialog->style));
    dialog->dialog.help_id = common_help_font;
    dialog->cf.lStructSize = sizeof(dialog->cf);
    dialog->cf.lpszStyle = dialog->style;
    dialog->cf.Flags = flags | CF_ENABLEHOOK;
    dialog->cf.lpfnHook = MfcAfxCommDlgProc;
    (void)printer;
}

static void font_dialog_printer(MfcFontDialog *dialog, MfcDC *printer) {
    if (printer) {
        dialog->cf.hDC = printer->handle;
        dialog->cf.Flags |= CF_PRINTERFONTS;
    }
}

MfcFontDialog *MFC_THISCALL MfcFontDialogConstruct(MfcFontDialog *dialog, LOGFONTW *initial, DWORD flags,
                                                   MfcDC *printer, MfcWindow *parent) {
    font_dialog_init(dialog, flags, printer, parent);
    if (initial) {
        dialog->cf.lpLogFont = initial;
        dialog->cf.Flags |= CF_INITTOLOGFONTSTRUCT;
        memcpy(&dialog->lf, initial, sizeof(dialog->lf));
    } else {
        dialog->cf.lpLogFont = &dialog->lf;
    }
    font_dialog_printer(dialog, printer);
    return dialog;
}

DWORD MFC_THISCALL MfcFontDialogFillInLogFont(MfcFontDialog *dialog, const MfcCharFormat *format) {
    LOGFONTW *font = &dialog->lf;
    const DWORD mask = format->mask;
    DWORD flags = 0;
    if (mask & common_cfm_size) {
        // yHeight 以 twip（1/1440 英吋）表示，換成螢幕的字元高度（負值表示字元高度而非儲存格高度）。
        const HDC screen = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
        if (!screen)
            AfxThrowInvalidArgException();
        font->lfHeight = (GetDeviceCaps(screen, LOGPIXELSY) * format->height) / -1440;
        DeleteDC(screen);
    } else {
        font->lfHeight = 0;
    }
    font->lfWidth = font->lfEscapement = font->lfOrientation = 0;
    if ((mask & (common_cfm_bold | common_cfm_italic)) == (common_cfm_bold | common_cfm_italic)) {
        font->lfWeight = (format->effects & common_cfe_bold) ? FW_BOLD : FW_NORMAL;
        font->lfItalic = (format->effects & common_cfe_italic) != 0;
    } else {
        flags |= CF_NOSTYLESEL;
        font->lfWeight = FW_DONTCARE;
        font->lfItalic = FALSE;
    }
    const DWORD effects = common_cfm_underline | common_cfm_strikeout | common_cfm_color;
    if ((mask & effects) == effects) {
        flags |= CF_EFFECTS;
        font->lfUnderline = (format->effects & common_cfe_underline) != 0;
        font->lfStrikeOut = (format->effects & common_cfe_strikeout) != 0;
    } else {
        font->lfUnderline = font->lfStrikeOut = FALSE;
    }
    if (mask & common_cfm_charset)
        font->lfCharSet = format->charset;
    else
        flags |= CF_NOSCRIPTSEL;
    font->lfOutPrecision = font->lfClipPrecision = font->lfQuality = 0;
    if (format->size >= common_charformat2_size) {
        if (mask & common_cfm_weight)
            font->lfWeight = *(const WORD *)((const BYTE *)format + sizeof(MfcCharFormat));
        if (mask & common_cfm_face) {
            font->lfPitchAndFamily = format->pitch_and_family;
            copy_truncated(font->lfFaceName, LF_FACESIZE, format->face);
        }
    } else {
        font->lfPitchAndFamily = format->pitch_and_family;
        copy_truncated(font->lfFaceName, LF_FACESIZE, format->face);
    }
    if (!(mask & common_cfm_face)) {
        font->lfPitchAndFamily = 0;
        font->lfFaceName[0] = 0;
    }
    return flags;
}

MfcFontDialog *MFC_THISCALL MfcFontDialogConstructCharFormat(MfcFontDialog *dialog, const MfcCharFormat *format,
                                                             DWORD flags, MfcDC *printer, MfcWindow *parent) {
    font_dialog_init(dialog, flags, printer, parent);
    dialog->cf.Flags |= CF_INITTOLOGFONTSTRUCT | MfcFontDialogFillInLogFont(dialog, format);
    dialog->cf.lpLogFont = &dialog->lf;
    font_dialog_printer(dialog, printer);
    if (format->mask & common_cfm_color)
        dialog->cf.rgbColors = format->color;
    return dialog;
}

INT_PTR MFC_THISCALL MfcFontDialogDoModal(MfcDialog *dialog) {
    MfcFontDialog *font = (MfcFontDialog *)dialog;
    font->cf.hwndOwner = MfcDialogPreModal(dialog);
    const INT_PTR result = ChooseFontW(&font->cf);
    MfcDialogPostModal(dialog);
    if (result == IDOK) {
        if (font->cf.lpLogFont && font->cf.lpLogFont != &font->lf)
            memcpy(&font->lf, font->cf.lpLogFont, sizeof(font->lf));
        return IDOK;
    }
    return result ? result : IDCANCEL;
}

void MFC_THISCALL MfcFontDialogGetCurrentFont(MfcFontDialog *dialog, LOGFONTW *font) {
    if (dialog->dialog.window.handle)
        SendMessageW(dialog->dialog.window.handle, WM_CHOOSEFONT_GETLOGFONT, 0, (LPARAM)font);
    else
        memcpy(font, &dialog->lf, sizeof(*font));
}

void MFC_THISCALL MfcFontDialogGetCharFormat(const MfcFontDialog *dialog, MfcCharFormat *format) {
    const LOGFONTW *font = dialog->cf.lpLogFont;
    const DWORD flags = dialog->cf.Flags;
    format->effects = 0;
    format->mask = 0;
    if (!(flags & CF_NOSTYLESEL)) {
        format->mask = common_cfm_bold | common_cfm_italic;
        format->effects = (font->lfWeight == FW_BOLD ? common_cfe_bold : 0) | (font->lfItalic ? common_cfe_italic : 0);
    }
    if (!(flags & CF_NOSIZESEL)) {
        format->mask |= common_cfm_size;
        format->height = dialog->cf.iPointSize * 2; // 十分之一點 → twip
    }
    if (!(flags & CF_NOFACESEL)) {
        format->mask |= common_cfm_face;
        format->pitch_and_family = font->lfPitchAndFamily;
        copy_truncated(format->face, LF_FACESIZE, font->lfFaceName);
    }
    if (flags & CF_EFFECTS) {
        format->mask |= common_cfm_underline | common_cfm_strikeout | common_cfm_color;
        format->effects |= (font->lfUnderline ? common_cfe_underline : 0) | (font->lfStrikeOut ? common_cfe_strikeout : 0);
        format->color = dialog->cf.rgbColors;
    }
    if (!(flags & CF_NOSCRIPTSEL)) {
        format->charset = font->lfCharSet;
        format->mask |= common_cfm_charset;
    }
    format->offset = 0;
}

// ---- CFindReplaceDialog ----

MfcFindReplaceDialog *MFC_THISCALL MfcFindReplaceDialogConstruct(MfcFindReplaceDialog *dialog) {
    MfcDialogConstructId(&dialog->dialog, 0, NULL);
    dialog->dialog.window.vtable = &find_replace_dialog_vtable.dialog.window;
    mfc_zero(&dialog->fr, sizeof(dialog->fr));
    dialog->find_what[0] = dialog->replace_with[0] = 0;
    dialog->fr.Flags = FR_ENABLEHOOK;
    dialog->fr.lpfnHook = MfcAfxCommDlgProc;
    dialog->fr.lStructSize = sizeof(dialog->fr);
    dialog->fr.lpstrFindWhat = dialog->find_what;
    return dialog;
}

BOOL MFC_THISCALL MfcFindReplaceDialogCreate(MfcFindReplaceDialog *dialog, BOOL find_only, LPCWSTR find_what,
                                             LPCWSTR replace_with, DWORD flags, MfcWindow *parent) {
    dialog->dialog.help_id = find_only ? common_help_find : common_help_replace;
    dialog->fr.wFindWhatLen = common_find_length;
    dialog->fr.wReplaceWithLen = common_find_length;
    dialog->fr.lpstrReplaceWith = dialog->replace_with;
    dialog->fr.Flags |= flags;
    MfcWindow *owner = parent ? parent : main_window();
    dialog->fr.hwndOwner = owner ? owner->handle : NULL;
    if (find_what)
        copy_truncated(dialog->find_what, common_find_length, find_what);
    if (replace_with)
        copy_truncated(dialog->replace_with, common_find_length, replace_with);
    // 非強制回應：CBT 掛勾把 comdlg32 建立的視窗接到這個物件，PostNcDestroy 時刪除自己。
    MfcAfxHookWindowCreate(&dialog->dialog.window);
    const HWND created = find_only ? FindTextW(&dialog->fr) : ReplaceTextW(&dialog->fr);
    if (!MfcAfxUnhookWindowCreate())
        dialog->dialog.window.vtable->post_nc_destroy(&dialog->dialog.window);
    return created != NULL;
}

// FINDMSGSTRING 的 lParam 指向物件內的 FINDREPLACE，回推物件位址。
MfcFindReplaceDialog *WINAPI MfcFindReplaceDialogGetNotifier(LPARAM lparam) {
    return (MfcFindReplaceDialog *)((BYTE *)lparam - offsetof(MfcFindReplaceDialog, fr));
}

// ---- 印表機 DC 與 DEVNAMES ----

HDC WINAPI AfxCreateDC(HGLOBAL names, HGLOBAL mode) {
    if (!names)
        return NULL;
    const WORD *offsets = GlobalLock(names);
    DEVMODEW *device_mode = mode ? GlobalLock(mode) : NULL;
    HDC dc = NULL;
    if (offsets) {
        const WCHAR *base = (const WCHAR *)offsets;
        dc = CreateDCW(base + offsets[0], base + offsets[1], base + offsets[2], device_mode);
        GlobalUnlock(names);
    }
    if (device_mode)
        GlobalUnlock(mode);
    return dc;
}

// ---- CPrintDialog ----

MfcPrintDialog *MFC_THISCALL MfcPrintDialogConstruct(MfcPrintDialog *dialog, BOOL setup_only, DWORD flags,
                                                     MfcWindow *parent) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->dialog.window.vtable = &print_dialog_vtable.dialog.window;
    dialog->pd = &dialog->actual;
    mfc_zero(&dialog->actual, sizeof(dialog->actual));
    dialog->actual.lStructSize = sizeof(dialog->actual);
    dialog->actual.Flags = flags | PD_ENABLEPRINTHOOK | PD_ENABLESETUPHOOK;
    if (AfxHelpEnabled())
        dialog->actual.Flags |= PD_SHOWHELP;
    dialog->actual.lpfnPrintHook = MfcAfxCommDlgProc;
    dialog->actual.lpfnSetupHook = MfcAfxCommDlgProc;
    if (setup_only) {
        dialog->dialog.help_id = common_help_print_setup;
        dialog->actual.Flags |= PD_PRINTSETUP;
    } else {
        dialog->dialog.help_id = common_help_print;
        dialog->actual.Flags |= PD_RETURNDC;
    }
    dialog->actual.Flags &= ~PD_RETURNIC;
    return dialog;
}

// 只在 AttachOnSetup 使用：共用另一個對話方塊的 PRINTDLG。
MfcPrintDialog *MFC_THISCALL MfcPrintDialogConstructReference(MfcPrintDialog *dialog, PRINTDLGW *shared) {
    MfcDialogConstructId(&dialog->dialog, 0, NULL);
    dialog->dialog.window.vtable = &print_dialog_vtable.dialog.window;
    dialog->pd = shared;
    return dialog;
}

static const MfcPrintDialogVtable *print_dialog_table(const MfcPrintDialog *dialog) {
    return (const MfcPrintDialogVtable *)dialog->dialog.window.vtable;
}

INT_PTR MFC_THISCALL MfcPrintDialogDoModal(MfcDialog *dialog) {
    MfcPrintDialog *print = (MfcPrintDialog *)dialog;
    print->pd->hwndOwner = MfcDialogPreModal(dialog);
    const INT_PTR result = PrintDlgW(print->pd);
    MfcDialogPostModal(dialog);
    return result ? result : IDCANCEL;
}

HDC MFC_THISCALL MfcPrintDialogCreatePrinterDC(MfcPrintDialog *dialog) {
    dialog->pd->hDC = AfxCreateDC(dialog->pd->hDevNames, dialog->pd->hDevMode);
    return dialog->pd->hDC;
}

BOOL MFC_THISCALL MfcPrintDialogGetDefaults(MfcPrintDialog *dialog) {
    dialog->pd->Flags |= PD_RETURNDEFAULT;
    return PrintDlgW(dialog->pd);
}

DEVMODEW *MFC_THISCALL MfcPrintDialogGetDevMode(const MfcPrintDialog *dialog) {
    return common_device_mode(dialog->pd->hDevMode);
}

int MFC_THISCALL MfcPrintDialogGetCopies(const MfcPrintDialog *dialog) {
    if (dialog->pd->Flags & PD_USEDEVMODECOPIES) {
        const DEVMODEW *mode = MfcPrintDialogGetDevMode(dialog);
        if (!mode)
            AfxThrowInvalidArgException();
        return mode->dmCopies;
    }
    return dialog->pd->nCopies;
}

MfcString *MFC_THISCALL MfcPrintDialogGetDriverName(const MfcPrintDialog *dialog, MfcString *out) {
    return common_device_string(out, dialog->pd->hDevNames, 0);
}

MfcString *MFC_THISCALL MfcPrintDialogGetDeviceName(const MfcPrintDialog *dialog, MfcString *out) {
    return common_device_string(out, dialog->pd->hDevNames, 1);
}

MfcString *MFC_THISCALL MfcPrintDialogGetPortName(const MfcPrintDialog *dialog, MfcString *out) {
    return common_device_string(out, dialog->pd->hDevNames, 2);
}

MfcPrintDialog *MFC_THISCALL MfcPrintDialogAttachOnSetup(MfcPrintDialog *dialog) {
    MfcPrintDialog *setup = mfc_allocate(sizeof(MfcPrintDialog));
    MfcPrintDialogConstructReference(setup, dialog->pd);
    setup->dialog.window.handle = NULL;
    setup->dialog.parent = dialog->dialog.parent;
    setup->dialog.help_id = common_help_print_setup;
    return setup;
}

// 「設定」按鈕：comdlg32 會建立印表機設定對話方塊，先以 AttachOnSetup 的物件掛勾接住它。
void MFC_THISCALL MfcPrintDialogOnPrintSetup(MfcPrintDialog *dialog) {
    MfcPrintDialog *setup = print_dialog_table(dialog)->attach_on_setup(dialog);
    if (setup)
        MfcAfxHookWindowCreate(&setup->dialog.window);
    MfcWindowDefault(&dialog->dialog.window);
    MfcAfxUnhookWindowCreate();
    if (setup)
        setup->dialog.window.vtable->destroy(&setup->dialog.window, 1);
}

const MfcMessageMap *WINAPI MfcPrintDialogThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_COMMAND, 0, common_psh_print_setup, common_psh_print_setup, 58, MfcPrintDialogOnPrintSetup},
        {0},
    };
    static const MfcMessageMap map = {MfcCommonDialogThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL print_dialog_message_map(const void *object) {
    (void)object;
    return MfcPrintDialogThisMessageMap();
}

// ---- CPageSetupDialog ----

UINT_PTR CALLBACK MfcPageSetupDialogPaintHookProc(HWND handle, UINT message, WPARAM wparam, LPARAM lparam);

MfcPageSetupDialog *MFC_THISCALL MfcPageSetupDialogConstruct(MfcPageSetupDialog *dialog, DWORD flags,
                                                             MfcWindow *parent) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->dialog.window.vtable = &page_setup_dialog_vtable.dialog.window;
    mfc_zero(&dialog->psd, sizeof(dialog->psd));
    dialog->psd.lStructSize = sizeof(dialog->psd);
    dialog->psd.Flags = flags | PSD_ENABLEPAGESETUPHOOK | PSD_ENABLEPAGEPAINTHOOK;
    dialog->psd.lpfnPageSetupHook = MfcAfxCommDlgProc;
    dialog->psd.lpfnPagePaintHook = MfcPageSetupDialogPaintHookProc;
    if (AfxHelpEnabled())
        dialog->psd.Flags |= PSD_SHOWHELP;
    return dialog;
}

INT_PTR MFC_THISCALL MfcPageSetupDialogDoModal(MfcDialog *dialog) {
    MfcPageSetupDialog *setup = (MfcPageSetupDialog *)dialog;
    setup->psd.hwndOwner = MfcDialogPreModal(dialog);
    const INT_PTR result = PageSetupDlgW(&setup->psd);
    MfcDialogPostModal(dialog);
    return result ? result : IDCANCEL;
}

// 版面預覽的繪製掛勾：WM_PSD_PAGESETUPDLG 交給 PreDrawPage，其餘六個繪製階段交給 OnDrawPage。
UINT_PTR CALLBACK MfcPageSetupDialogPaintHookProc(HWND handle, UINT message, WPARAM wparam, LPARAM lparam) {
    if (!handle)
        return 0;
    MfcPageSetupDialog *dialog = AfxDynamicDownCast(&mfc_class_CPageSetupDialog,
                                                    MfcWindowFromHandlePermanent(GetParent(handle)));
    if (!dialog)
        return 0;
    const MfcPageSetupDialogVtable *table = (const MfcPageSetupDialogVtable *)dialog->dialog.window.vtable;
    if (message == WM_PSD_PAGESETUPDLG)
        return table->pre_draw_page(dialog, LOWORD(wparam), HIWORD(wparam), (LPPAGESETUPDLGW)lparam);
    if (message >= WM_PSD_FULLPAGERECT && message <= WM_PSD_YAFULLPAGERECT)
        return table->on_draw_page(dialog, MfcDCFromHandle((HDC)wparam), message, (RECT *)lparam);
    return 0;
}

HDC MFC_THISCALL MfcPageSetupDialogCreatePrinterDC(MfcPageSetupDialog *dialog) {
    return AfxCreateDC(dialog->psd.hDevNames, dialog->psd.hDevMode);
}

void MFC_THISCALL MfcPageSetupDialogGetMargins(const MfcPageSetupDialog *dialog, RECT *margins, RECT *minimum) {
    if (margins)
        *margins = dialog->psd.rtMargin;
    if (minimum)
        *minimum = dialog->psd.rtMinMargin;
}

DEVMODEW *MFC_THISCALL MfcPageSetupDialogGetDevMode(const MfcPageSetupDialog *dialog) {
    return common_device_mode(dialog->psd.hDevMode);
}

MfcString *MFC_THISCALL MfcPageSetupDialogGetDriverName(const MfcPageSetupDialog *dialog, MfcString *out) {
    return common_device_string(out, dialog->psd.hDevNames, 0);
}

MfcString *MFC_THISCALL MfcPageSetupDialogGetDeviceName(const MfcPageSetupDialog *dialog, MfcString *out) {
    return common_device_string(out, dialog->psd.hDevNames, 1);
}

MfcString *MFC_THISCALL MfcPageSetupDialogGetPortName(const MfcPageSetupDialog *dialog, MfcString *out) {
    return common_device_string(out, dialog->psd.hDevNames, 2);
}

// ---- CPrintDialogEx ----

#define PRINT_EX_FROM_CALLBACK(iface) ((MfcPrintDialogEx *)((BYTE *)(iface) - offsetof(MfcPrintDialogEx, callback)))
#define PRINT_EX_FROM_SITE(iface) ((MfcPrintDialogEx *)((BYTE *)(iface) - offsetof(MfcPrintDialogEx, object_site)))

MfcPrintDialogEx *MFC_THISCALL MfcPrintDialogExConstruct(MfcPrintDialogEx *dialog, DWORD flags, MfcWindow *parent) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->site = NULL;
    dialog->dialog.window.vtable = &print_dialog_ex_vtable.window;
    dialog->callback = &print_dialog_ex_callback_vtable;
    dialog->object_site = &print_dialog_ex_site_vtable;
    mfc_zero(&dialog->pdex, sizeof(dialog->pdex));
    dialog->pdex.nStartPage = START_PAGE_GENERAL;
    dialog->pdex.lStructSize = sizeof(dialog->pdex);
    dialog->pdex.Flags = flags & ~PD_RETURNIC;
    return dialog;
}

// IPrintDialogCallback 與 IObjectWithSite 都是物件自身的介面，不另計參考（MFC 的 AddRef／Release 固定回傳 1）。
HRESULT WINAPI MfcPrintDialogExQueryInterface(void *iface, const GUID *id, void **out) {
    if (!out)
        return E_POINTER;
    MfcPrintDialogEx *dialog = PRINT_EX_FROM_CALLBACK(iface);
    if (IsEqualGUID(id, &mfc_iid_unknown) || IsEqualGUID(id, &common_iid_print_dialog_callback)) {
        *out = &dialog->callback;
        return S_OK;
    }
    if (IsEqualGUID(id, &common_iid_object_with_site)) {
        *out = &dialog->object_site;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI print_ex_fixed_count(void *iface) {
    (void)iface;
    return 1;
}

static HRESULT WINAPI print_ex_no_action(void *iface) {
    (void)iface;
    return S_FALSE;
}

static HRESULT WINAPI print_ex_site_query(void *iface, const GUID *id, void **out) {
    return MfcPrintDialogExQueryInterface(&PRINT_EX_FROM_SITE(iface)->callback, id, out);
}

HRESULT WINAPI MfcPrintDialogExSetSite(void *iface, IUnknown *site) {
    MfcPrintDialogEx *dialog = PRINT_EX_FROM_SITE(iface);
    if (dialog->site)
        dialog->site->lpVtbl->Release(dialog->site);
    dialog->site = site;
    if (site)
        site->lpVtbl->AddRef(site);
    return S_OK;
}

HRESULT WINAPI MfcPrintDialogExGetSite(void *iface, const GUID *id, void **out) {
    if (!out)
        return E_POINTER;
    MfcPrintDialogEx *dialog = PRINT_EX_FROM_SITE(iface);
    if (dialog->site)
        return dialog->site->lpVtbl->QueryInterface(dialog->site, id, out);
    *out = NULL;
    return E_FAIL;
}

// PrintDlgEx 的一般頁沒有自己的視窗程序：訊息由回呼轉給 MFC 的 OnWndMsg，未處理時讓 comdlg32 走預設行為。
HRESULT WINAPI MfcPrintDialogExHandleMessage(void *iface, HWND handle, UINT message, WPARAM wparam, LPARAM lparam,
                                             LRESULT *result) {
    MfcPrintDialogEx *dialog = PRINT_EX_FROM_CALLBACK(iface);
    MfcWindow *window = &dialog->dialog.window;
    if (!window->handle)
        MfcWindowAttach(window, handle);
    MSG *last = &AfxGetThreadState()->last_sent_message;
    last->hwnd = handle;
    last->message = message;
    last->wParam = wparam;
    last->lParam = lparam;
    last->time = GetMessageTime();
    const DWORD position = GetMessagePos();
    last->pt.x = (short)LOWORD(position);
    last->pt.y = (short)HIWORD(position);
    const BOOL handled = window->vtable->window_message(window, message, wparam, lparam, result);
    if (handled && message == WM_NOTIFY) {
        SetWindowLongW(GetParent(handle), DWLP_MSGRESULT, (LONG)*result);
        return S_OK;
    }
    if (message == WM_INITDIALOG && handled && *result)
        return S_FALSE;
    return handled ? S_OK : S_FALSE;
}

LRESULT MFC_THISCALL MfcPrintDialogExHandleInitDialog(MfcPrintDialogEx *dialog, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    MfcDialog *base = &dialog->dialog;
    const MfcDialogVtable *table = (const MfcDialogVtable *)base->window.vtable;
    table->pre_init_dialog(base);
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    if (occ && base->occ_info) {
        const BOOL created = base->dialog_init
            ? occ->vtable->create_dialog_controls_data(occ, &base->window, base->dialog_init, base->occ_info)
            : occ->vtable->create_dialog_controls(occ, &base->window, base->template_name, base->occ_info);
        if (!created) {
            MfcDialogEndDialog(base, -1);
            return FALSE;
        }
    }
    LRESULT result = table->on_init_dialog(base);
    if (result && (base->window.flags & MFC_WF_OLECTLCONTAINER)) {
        MfcWindow *first = MfcWindowFromHandle(GetNextDlgTabItem(base->window.handle, NULL, FALSE));
        if (first) {
            MfcWindowSetFocus(first);
            result = FALSE;
        }
    }
    return result;
}

// PrintDlgEx 自己建立視窗，不經 CBT 掛勾；這裡只處理擁有者停用與無模式狀態。
HWND MFC_THISCALL MfcPrintDialogExPreModal(MfcPrintDialogEx *dialog) {
    if (AfxGetModuleState()->application)
        MfcAppDoEnableModeless(FALSE);
    MfcWindow *parent = dialog->dialog.parent;
    return MfcWindowGetSafeOwnerHandle(parent ? parent->handle : NULL, &dialog->dialog.top_window);
}

void MFC_THISCALL MfcPrintDialogExPostModal(MfcPrintDialogEx *dialog) {
    MfcWindowDetach(&dialog->dialog.window);
    if (IsWindow(dialog->dialog.top_window))
        EnableWindow(dialog->dialog.top_window, TRUE);
    dialog->dialog.top_window = NULL;
    if (AfxGetModuleState()->application)
        MfcAppDoEnableModeless(TRUE);
}

INT_PTR MFC_THISCALL MfcPrintDialogExDoModal(MfcDialog *dialog) {
    MfcPrintDialogEx *print = (MfcPrintDialogEx *)dialog;
    print->pdex.hwndOwner = MfcPrintDialogExPreModal(print);
    print->pdex.lpCallback = (IUnknown *)(void *)&print->callback;
    const HRESULT result = PrintDlgExW(&print->pdex);
    MfcPrintDialogExPostModal(print);
    return result;
}

HDC MFC_THISCALL MfcPrintDialogExCreatePrinterDC(MfcPrintDialogEx *dialog) {
    dialog->pdex.hDC = AfxCreateDC(dialog->pdex.hDevNames, dialog->pdex.hDevMode);
    return dialog->pdex.hDC;
}

BOOL MFC_THISCALL MfcPrintDialogExGetDefaults(MfcPrintDialogEx *dialog) {
    dialog->pdex.Flags |= PD_RETURNDEFAULT;
    if (!dialog->dialog.window.handle) {
        MfcWindow *parent = dialog->dialog.parent;
        dialog->pdex.hwndOwner = MfcWindowGetSafeOwnerHandle(parent ? parent->handle : NULL, &dialog->dialog.top_window);
    }
    return SUCCEEDED(PrintDlgExW(&dialog->pdex));
}

DEVMODEW *MFC_THISCALL MfcPrintDialogExGetDevMode(const MfcPrintDialogEx *dialog) {
    return common_device_mode(dialog->pdex.hDevMode);
}

int MFC_THISCALL MfcPrintDialogExGetCopies(const MfcPrintDialogEx *dialog) {
    if (dialog->pdex.Flags & PD_USEDEVMODECOPIES) {
        const DEVMODEW *mode = MfcPrintDialogExGetDevMode(dialog);
        if (!mode)
            AfxThrowInvalidArgException();
        return mode->dmCopies;
    }
    return (int)dialog->pdex.nCopies;
}

MfcString *MFC_THISCALL MfcPrintDialogExGetDriverName(const MfcPrintDialogEx *dialog, MfcString *out) {
    return common_device_string(out, dialog->pdex.hDevNames, 0);
}

MfcString *MFC_THISCALL MfcPrintDialogExGetDeviceName(const MfcPrintDialogEx *dialog, MfcString *out) {
    return common_device_string(out, dialog->pdex.hDevNames, 1);
}

MfcString *MFC_THISCALL MfcPrintDialogExGetPortName(const MfcPrintDialogEx *dialog, MfcString *out) {
    return common_device_string(out, dialog->pdex.hDevNames, 2);
}

const MfcMessageMap *WINAPI MfcPrintDialogExThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_INITDIALOG, 0, 0, 0, 14, MfcPrintDialogExHandleInitDialog},
        {0},
    };
    static const MfcMessageMap map = {MfcCommonDialogThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL print_dialog_ex_message_map(const void *object) {
    (void)object;
    return MfcPrintDialogExThisMessageMap();
}

static const MfcPrintCallbackVtable print_dialog_ex_callback_vtable = {
    MfcPrintDialogExQueryInterface, print_ex_fixed_count, print_ex_fixed_count,
    print_ex_no_action, print_ex_no_action, MfcPrintDialogExHandleMessage,
};

static const MfcObjectSiteVtable print_dialog_ex_site_vtable = {
    print_ex_site_query, print_ex_fixed_count, print_ex_fixed_count, MfcPrintDialogExSetSite, MfcPrintDialogExGetSite,
};

#undef PRINT_EX_FROM_CALLBACK
#undef PRINT_EX_FROM_SITE

// ---- CFileDialog ----

static const MfcFileDialogVtable *file_dialog_table(const MfcFileDialog *dialog) {
    return (const MfcFileDialogVtable *)dialog->dialog.window.vtable;
}

MfcFileDialog *MFC_THISCALL MfcFileDialogConstruct(MfcFileDialog *dialog, BOOL open, LPCWSTR default_extension,
                                                   LPCWSTR file_name, DWORD flags, LPCWSTR filter,
                                                   MfcWindow *parent, DWORD size, BOOL vista) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->dialog.window.vtable = &file_dialog_vtable.dialog.window;
    MfcStringInit(&dialog->filter);
    dialog->events = NULL;
    dialog->control_events = NULL;
    dialog->shell = NULL;
    dialog->customize = NULL;
    dialog->cookie = 0;
    OSVERSIONINFOW version = {.dwOSVersionInfoSize = sizeof(version)};
    GetVersionExW(&version);
    dialog->vista = version.dwMajorVersion >= 6 ? vista : FALSE;
    dialog->pick_folders = dialog->pick_non_file_system = FALSE;
    if (!size)
        size = sizeof(OPENFILENAMEW);
    dialog->ofn = malloc(size);
    if (!dialog->ofn)
        AfxThrowMemoryException();
    mfc_zero(dialog->ofn, size);
    dialog->file_name[0] = dialog->file_title[0] = 0;
    dialog->ofn_temp = NULL;
    dialog->types_set = FALSE;
    dialog->open = open;
    dialog->dialog.help_id = open ? common_help_file_open : common_help_file_save;
    OPENFILENAMEW *ofn = dialog->ofn;
    ofn->lStructSize = size;
    ofn->lpstrFile = dialog->file_name;
    ofn->nMaxFile = common_max_path;
    ofn->lpstrDefExt = default_extension;
    ofn->lpstrFileTitle = dialog->file_title;
    ofn->nMaxFileTitle = common_max_title;
    ofn->Flags |= flags | OFN_ENABLEHOOK | OFN_EXPLORER;
    if (flags & OFN_ENABLETEMPLATE)
        ofn->Flags &= ~OFN_ENABLESIZING;
    ofn->hInstance = AfxGetModuleState()->resource;
    ofn->lpfnHook = MfcAfxCommDlgProc;
    if (file_name)
        copy_truncated(dialog->file_name, common_max_path, file_name);
    if (filter) {
        // 篩選字串以「|」分隔，換成 comdlg32 要求的 NUL 分隔。
        string_assign_pointer(&dialog->filter, filter);
        WCHAR *text = string_prepare(&dialog->filter, 0, string_wide);
        const int length = string_data(&dialog->filter)->length;
        for (int index = 0; index < length; ++index)
            if (text[index] == L'|')
                text[index] = 0;
        ofn->lpstrFilter = text;
    }
    if (dialog->vista == TRUE) {
        if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
            dialog->vista = FALSE;
            return dialog;
        }
        dialog->events = &file_dialog_events_vtable;
        dialog->control_events = &file_dialog_control_events_vtable;
        IFileDialog *shell = NULL;
        if (FAILED(CoCreateInstance(open ? &common_clsid_file_open_dialog : &common_clsid_file_save_dialog, NULL,
                                    CLSCTX_INPROC_SERVER, &common_iid_file_dialog, (void **)&shell)) || !shell) {
            dialog->vista = FALSE;
            return dialog;
        }
        dialog->shell = shell;
        IFileDialogCustomize *customize = NULL;
        if (FAILED(shell->lpVtbl->QueryInterface(shell, &common_iid_file_dialog_customize, (void **)&customize)))
            AfxThrowInvalidArgException();
        dialog->customize = customize;
        DWORD cookie = 0;
        if (FAILED(shell->lpVtbl->Advise(shell, (IFileDialogEvents *)(void *)&dialog->events, &cookie)))
            AfxThrowInvalidArgException();
        dialog->cookie = cookie;
    }
    return dialog;
}

void MFC_THISCALL MfcFileDialogDestruct(MfcFileDialog *dialog) {
    dialog->dialog.window.vtable = &file_dialog_vtable.dialog.window;
    free(dialog->ofn);
    dialog->ofn = NULL;
    if (dialog->vista == TRUE && dialog->shell) {
        if (FAILED(dialog->shell->lpVtbl->Unadvise(dialog->shell, dialog->cookie)))
            AfxThrowInvalidArgException();
        if (dialog->customize)
            dialog->customize->lpVtbl->Release(dialog->customize);
        dialog->shell->lpVtbl->Release(dialog->shell);
        CoUninitialize();
    }
    MfcStringDestroy(&dialog->filter);
    MfcCommonDialogDestruct(&dialog->dialog);
}

static MfcWindow *MFC_THISCALL delete_file_dialog(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcFileDialogDestruct, sizeof(MfcFileDialog));
}

MfcFileDialog *MFC_THISCALL MfcFolderPickerDialogConstruct(MfcFileDialog *dialog, LPCWSTR folder, DWORD flags,
                                                           MfcWindow *parent, DWORD size, BOOL non_file_system) {
    MfcFileDialogConstruct(dialog, TRUE, NULL, folder, flags, NULL, parent, size, TRUE);
    dialog->dialog.window.vtable = &folder_picker_dialog_vtable.dialog.window;
    dialog->pick_folders = TRUE;
    dialog->pick_non_file_system = non_file_system;
    return dialog;
}

void MFC_THISCALL MfcFolderPickerDialogDestruct(MfcFileDialog *dialog) {
    dialog->dialog.window.vtable = &folder_picker_dialog_vtable.dialog.window;
    MfcFileDialogDestruct(dialog);
}

static MfcWindow *MFC_THISCALL delete_folder_picker_dialog(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcFolderPickerDialogDestruct, sizeof(MfcFileDialog));
}

// 篩選字串的「名稱\0樣式\0」組數；specs 不為 NULL 時一併填入（指向原字串，不另外複製）。
static UINT file_filter_pairs(const WCHAR *filter, COMDLG_FILTERSPEC *specs) {
    UINT count = 0;
    while (*filter) {
        const WCHAR *name = filter;
        filter += wcslen(filter) + 1;
        const WCHAR *spec = filter;
        if (*filter)
            filter += wcslen(filter) + 1;
        if (specs) {
            specs[count].pszName = name;
            specs[count].pszSpec = spec;
        }
        ++count;
    }
    return count;
}

// 與 OPENFILENAME 旗標同值的 FILEOPENDIALOGOPTIONS，逐一同步到 IFileDialog。
static const DWORD file_dialog_shared_options[] = {
    OFN_ALLOWMULTISELECT, OFN_CREATEPROMPT, OFN_DONTADDTORECENT, OFN_FILEMUSTEXIST, OFN_FORCESHOWHIDDEN,
    OFN_NOCHANGEDIR, OFN_NODEREFERENCELINKS, OFN_NOREADONLYRETURN, OFN_NOTESTFILECREATE, OFN_NOVALIDATE,
    OFN_OVERWRITEPROMPT, OFN_PATHMUSTEXIST, OFN_SHAREAWARE,
};

void MFC_THISCALL MfcFileDialogApplyOFNToShellDialog(MfcFileDialog *dialog) {
    if (dialog->vista != TRUE)
        return;
    IFileDialog *shell = dialog->shell;
    const OPENFILENAMEW *ofn = dialog->ofn;
    if (ofn->lpstrTitle && FAILED(shell->lpVtbl->SetTitle(shell, ofn->lpstrTitle)))
        AfxThrowInvalidArgException();
    if (ofn->lpstrDefExt && FAILED(shell->lpVtbl->SetDefaultExtension(shell, ofn->lpstrDefExt)))
        AfxThrowInvalidArgException();
    if (ofn->lpstrFilter && *ofn->lpstrFilter) {
        const UINT count = file_filter_pairs(ofn->lpstrFilter, NULL);
        COMDLG_FILTERSPEC *specs = mfc_allocate(count * sizeof(*specs));
        file_filter_pairs(ofn->lpstrFilter, specs);
        HRESULT result = S_OK;
        // 檔案類型只能設定一次（IFileDialog 第二次會失敗），重新顯示時只更新選取的類型。
        if (!dialog->types_set) {
            result = shell->lpVtbl->SetFileTypes(shell, count, specs);
            if (SUCCEEDED(result))
                dialog->types_set = TRUE;
        }
        mfc_release(specs);
        if (FAILED(result) ||
            FAILED(shell->lpVtbl->SetFileTypeIndex(shell, ofn->nFilterIndex > 1 ? ofn->nFilterIndex : 1)))
            AfxThrowInvalidArgException();
    }
    if (ofn->lpstrFile || ofn->lpstrInitialDir) {
        MfcString folder;
        MfcStringInit(&folder);
        HRESULT result = S_OK;
        if (ofn->lpstrFile) {
            const size_t start = common_file_spec_start(ofn->lpstrFile);
            string_set(&folder, ofn->lpstrFile, (int)start, string_wide);
            result = shell->lpVtbl->SetFileName(shell, ofn->lpstrFile + common_file_offset(ofn->lpstrFile));
        }
        if (SUCCEEDED(result) && ofn->lpstrInitialDir && !string_data(&folder)->length)
            string_assign_pointer(&folder, ofn->lpstrInitialDir);
        if (SUCCEEDED(result) && string_data(&folder)->length) {
            IShellItem *item = NULL;
            // 資料夾不存在或無法解析時保留對話方塊的預設位置，不視為錯誤。
            if (SUCCEEDED(common_create_shell_item(folder.characters, &common_iid_shell_item, (void **)&item)) && item) {
                result = shell->lpVtbl->SetFolder(shell, item);
                item->lpVtbl->Release(item);
            }
        }
        MfcStringDestroy(&folder);
        if (FAILED(result))
            AfxThrowInvalidArgException();
    }
    FILEOPENDIALOGOPTIONS options = 0;
    if (FAILED(shell->lpVtbl->GetOptions(shell, &options)))
        AfxThrowInvalidArgException();
    for (size_t index = 0; index < ARRAYSIZE(file_dialog_shared_options); ++index) {
        const DWORD bit = file_dialog_shared_options[index];
        options = (options & ~bit) | (ofn->Flags & bit);
    }
    options &= ~FOS_HIDEPINNEDPLACES;
    if (ofn->lStructSize >= sizeof(OPENFILENAMEW) && (ofn->FlagsEx & OFN_EX_NOPLACESBAR))
        options |= FOS_HIDEPINNEDPLACES;
    options &= ~FOS_PICKFOLDERS;
    if (dialog->pick_folders || dialog->pick_non_file_system)
        options |= FOS_PICKFOLDERS;
    options |= FOS_FORCEFILESYSTEM;
    if (dialog->pick_non_file_system)
        options &= ~FOS_FORCEFILESYSTEM;
    if (FAILED(shell->lpVtbl->SetOptions(shell, options)))
        AfxThrowInvalidArgException();
}

static HRESULT file_display_name(IShellItem *item, WCHAR **name) {
    *name = NULL;
    return item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, name);
}

// 安全截斷複製：目的緩衝區為 NULL 或容量為 0 時不寫入。
static void file_copy(WCHAR *target, UINT capacity, const WCHAR *source) {
    if (target && capacity)
        copy_truncated(target, capacity, source);
}

MfcString *MFC_THISCALL MfcFileDialogGetPathName(const MfcFileDialog *dialog, MfcString *out);

// 使用者按下確定後，把 IFileDialog 的結果寫回 OPENFILENAME，讓 GetPathName 等沿用傳統欄位。
void MFC_THISCALL MfcFileDialogUpdateOFNFromShellDialog(MfcFileDialog *dialog) {
    if (dialog->vista != TRUE)
        return;
    IFileDialog *shell = dialog->shell;
    OPENFILENAMEW *ofn = dialog->ofn;
    IShellItem *result = NULL;
    if (SUCCEEDED(shell->lpVtbl->GetResult(shell, &result)) && result) {
        IFileSaveDialog *save = NULL;
        if (SUCCEEDED(shell->lpVtbl->QueryInterface(shell, &common_iid_file_save_dialog, (void **)&save)) && save) {
            IPropertyStore *store = NULL;
            if (SUCCEEDED(save->lpVtbl->GetProperties(save, &store)) && store) {
                save->lpVtbl->ApplyProperties(save, result, store, dialog->dialog.window.handle, NULL);
                store->lpVtbl->Release(store);
            }
            save->lpVtbl->Release(save);
        }
        WCHAR *path = NULL;
        if (SUCCEEDED(file_display_name(result, &path)) && path) {
            file_copy(ofn->lpstrFile, ofn->nMaxFile, path);
            file_copy(ofn->lpstrFileTitle, ofn->nMaxFileTitle, path + common_file_offset(path));
            if (ofn->lpstrFile) {
                const size_t length = wcslen(ofn->lpstrFile);
                if (length + 1 < ofn->nMaxFile)
                    ofn->lpstrFile[length + 1] = 0;
            }
            CoTaskMemFree(path);
        }
        result->lpVtbl->Release(result);
    } else if ((ofn->Flags & OFN_ALLOWMULTISELECT) && ofn->lpstrFile && ofn->nMaxFile >= 2) {
        // 多選：先寫入第一個項目的資料夾，再依序寫入每個檔名，以 NUL 分隔、雙 NUL 結尾。
        IFileOpenDialog *open = NULL;
        if (SUCCEEDED(shell->lpVtbl->QueryInterface(shell, &common_iid_file_open_dialog, (void **)&open)) && open) {
            IShellItemArray *items = NULL;
            if (SUCCEEDED(open->lpVtbl->GetResults(open, &items)) && items) {
                IEnumShellItems *list = NULL;
                if (SUCCEEDED(items->lpVtbl->EnumItems(items, &list)) && list) {
                    WCHAR *const begin = ofn->lpstrFile;
                    WCHAR *const last = begin + ofn->nMaxFile - 1;
                    WCHAR *cursor = begin;
                    IShellItem *item = NULL;
                    ULONG fetched = 0;
                    if (list->lpVtbl->Next(list, 1, &item, &fetched) == S_OK && item) {
                        WCHAR *path = NULL;
                        if (SUCCEEDED(file_display_name(item, &path)) && path) {
                            common_remove_file_spec(path);
                            copy_truncated(begin, ofn->nMaxFile, path);
                            cursor = begin + wcslen(begin) + 1;
                            CoTaskMemFree(path);
                        }
                        for (;;) {
                            if (SUCCEEDED(file_display_name(item, &path)) && path) {
                                if (cursor < last) {
                                    copy_truncated(cursor, (UINT)(last - cursor), path + common_file_offset(path));
                                    cursor += wcslen(cursor) + 1;
                                }
                                CoTaskMemFree(path);
                            }
                            item->lpVtbl->Release(item);
                            item = NULL;
                            if (cursor >= last - 1 || list->lpVtbl->Next(list, 1, &item, &fetched) != S_OK || !item)
                                break;
                        }
                    }
                    if (cursor < last) {
                        *cursor = 0;
                    } else {
                        last[-1] = 0;
                        last[0] = 0;
                    }
                    list->lpVtbl->Release(list);
                }
                items->lpVtbl->Release(items);
            }
            open->lpVtbl->Release(open);
        }
    }
    // 依完整路徑推回檔名與副檔名在 lpstrFile 中的位移。
    MfcString path;
    MfcFileDialogGetPathName(dialog, &path);
    const WCHAR *text = path.characters;
    const size_t length = (size_t)string_data(&path)->length;
    const size_t name_length = wcslen(common_find_file_name(text));
    const WCHAR *extension = common_find_extension(text);
    const size_t extension_length = *extension == L'.' ? wcslen(extension + 1) : 0;
    ofn->nFileOffset = (WORD)(length - name_length);
    ofn->nFileExtension = (WORD)(length - extension_length);
    MfcStringDestroy(&path);
}

INT_PTR MFC_THISCALL MfcFileDialogDoModal(MfcDialog *dialog) {
    MfcFileDialog *file = (MfcFileDialog *)dialog;
    OPENFILENAMEW *ofn = file->ofn;
    // 只保留第一個字串（初始檔名），清掉其後的舊結果，避免多選結果殘留。
    const size_t used = wcslen(ofn->lpstrFile) + 1;
    if (used < ofn->nMaxFile)
        mfc_zero(ofn->lpstrFile + used, (ofn->nMaxFile - used) * sizeof(WCHAR));
    const HWND focus = GetFocus();
    ofn->hwndOwner = MfcDialogPreModal(dialog);
    MfcAfxUnhookWindowCreate();
    BOOL enable_owner = FALSE;
    if (ofn->hwndOwner && IsWindowEnabled(ofn->hwndOwner)) {
        enable_owner = TRUE;
        EnableWindow(ofn->hwndOwner, FALSE);
    }
    MfcThreadState *thread = AfxGetThreadState();
    if (file->vista != TRUE && (ofn->Flags & OFN_EXPLORER))
        thread->alternate_window_init = &dialog->window;
    else
        MfcAfxHookWindowCreate(&dialog->window);
    INT_PTR result;
    if (file->vista == TRUE) {
        MfcFileDialogApplyOFNToShellDialog(file);
        result = file->shell->lpVtbl->Show(file->shell, ofn->hwndOwner) == S_OK ? IDOK : IDCANCEL;
    } else {
        result = file->open ? GetOpenFileNameW(ofn) : GetSaveFileNameW(ofn);
    }
    thread->alternate_window_init = NULL;
    if (enable_owner)
        EnableWindow(ofn->hwndOwner, TRUE);
    if (IsWindow(focus))
        SetFocus(focus);
    MfcDialogPostModal(dialog);
    return result ? result : IDCANCEL;
}

BOOL MFC_THISCALL MfcFileDialogOnNotify(MfcWindow *window, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    if (MfcWindowOnNotify(window, wparam, lparam, result))
        return TRUE;
    MfcFileDialog *file = (MfcFileDialog *)window;
    const MfcFileDialogVtable *table = file_dialog_table(file);
    const OFNOTIFYW *notify = (const OFNOTIFYW *)lparam;
    switch ((int)notify->hdr.code) {
    case CDN_INITDONE: table->on_init_done(file); return TRUE;
    case CDN_SELCHANGE: table->on_file_name_change(file); return TRUE;
    case CDN_FOLDERCHANGE: table->on_folder_change(file); return TRUE;
    case CDN_SHAREVIOLATION: *result = table->on_share_violation(file, notify->pszFile); return TRUE;
    case CDN_HELP:
        if (!SendMessageW(window->handle, WM_COMMAND, mfc_id_help, 0))
            SendMessageW(window->handle, mfc_wm_commandhelp, 0, 0);
        return TRUE;
    case CDN_FILEOK: *result = table->on_file_name_ok(file); return TRUE;
    case CDN_TYPECHANGE: table->on_type_change(file); return TRUE;
    default: return FALSE;
    }
}

// Explorer 樣式的掛勾對話方塊是 comdlg32 視窗的子視窗，置中的是外層對話方塊。
void MFC_THISCALL MfcFileDialogOnInitDone(MfcFileDialog *dialog) {
    MfcWindow *outer = MfcWindowFromHandle(GetParent(dialog->dialog.window.handle));
    if (outer)
        MfcWindowCenter(outer, NULL);
}

// 傳統樣式向外層對話方塊送 CDM_*；結果小於 0 表示失敗。
static BOOL file_dialog_query(const MfcFileDialog *dialog, UINT message, MfcString *out) {
    const HWND outer = dialog->dialog.window.handle ? GetParent(dialog->dialog.window.handle) : NULL;
    if (!outer)
        return FALSE;
    WCHAR *buffer = string_prepare(out, common_max_path, string_wide);
    const LRESULT result = SendMessageW(outer, message, common_max_path, (LPARAM)buffer);
    if (result < 0) {
        string_empty(out, string_wide);
        return FALSE;
    }
    buffer[common_max_path - 1] = 0;
    string_set_length(out, (int)wcslen(buffer), string_wide);
    return TRUE;
}

MfcString *MFC_THISCALL MfcFileDialogGetPathName(const MfcFileDialog *dialog, MfcString *out) {
    const OPENFILENAMEW *ofn = dialog->ofn;
    if (dialog->vista == TRUE) {
        if (!dialog->dialog.window.handle)
            return common_string_result(out, ofn->lpstrFile);
        MfcStringInit(out);
        IShellItem *item = NULL;
        IFileDialog *shell = dialog->shell;
        if (SUCCEEDED(shell->lpVtbl->GetCurrentSelection(shell, &item)) && item) {
            SFGAOF attributes = 0;
            // 選取的是資料夾（非資料流）時沒有檔案路徑。
            const BOOL folder = item->lpVtbl->GetAttributes(item, SFGAO_STREAM, &attributes) == S_FALSE &&
                                item->lpVtbl->GetAttributes(item, SFGAO_FOLDER, &attributes) == S_OK;
            WCHAR *path = NULL;
            if (!folder && SUCCEEDED(file_display_name(item, &path)) && path) {
                string_assign_pointer(out, path);
                CoTaskMemFree(path);
            }
            item->lpVtbl->Release(item);
        }
        return out;
    }
    if ((ofn->Flags & OFN_EXPLORER) && dialog->dialog.window.handle) {
        MfcStringInit(out);
        if (file_dialog_query(dialog, CDM_GETSPEC, out) && string_data(out)->length &&
            file_dialog_query(dialog, CDM_GETFILEPATH, out))
            return out;
        MfcStringDestroy(out);
    }
    return common_string_result(out, ofn->lpstrFile);
}

MfcString *MFC_THISCALL MfcFileDialogGetFileName(const MfcFileDialog *dialog, MfcString *out) {
    const OPENFILENAMEW *ofn = dialog->ofn;
    if (dialog->vista == TRUE) {
        if (!dialog->dialog.window.handle)
            return common_string_result(out, ofn->lpstrFileTitle);
        MfcStringInit(out);
        WCHAR *name = NULL;
        if (SUCCEEDED(dialog->shell->lpVtbl->GetFileName(dialog->shell, &name)) && name) {
            string_assign_pointer(out, name);
            CoTaskMemFree(name);
        }
        return out;
    }
    if ((ofn->Flags & OFN_EXPLORER) && dialog->dialog.window.handle) {
        MfcStringInit(out);
        if (file_dialog_query(dialog, CDM_GETSPEC, out))
            return out;
        MfcStringDestroy(out);
    }
    return common_string_result(out, ofn->lpstrFileTitle);
}

MfcString *MFC_THISCALL MfcFileDialogGetFileExt(const MfcFileDialog *dialog, MfcString *out) {
    const OPENFILENAMEW *ofn = dialog->ofn;
    if (dialog->vista == TRUE) {
        MfcString source;
        if (dialog->dialog.window.handle)
            MfcFileDialogGetFileName(dialog, &source);
        else
            MfcFileDialogGetPathName(dialog, &source);
        MfcStringInit(out);
        common_extension_of(out, source.characters);
        MfcStringDestroy(&source);
        return out;
    }
    if ((ofn->Flags & OFN_EXPLORER) && dialog->dialog.window.handle) {
        MfcString spec;
        MfcStringInit(&spec);
        MfcStringInit(out);
        if (file_dialog_query(dialog, CDM_GETSPEC, &spec))
            common_extension_of(out, spec.characters);
        MfcStringDestroy(&spec);
        return out;
    }
    // 傳統掛勾的 FILEOKSTRING 期間，OPENFILENAME 以暫存副本為準。
    const OPENFILENAMEW *current = dialog->ofn_temp ? dialog->ofn_temp : ofn;
    return common_string_result(out, current->nFileExtension ? current->lpstrFile + current->nFileExtension : NULL);
}

MfcString *MFC_THISCALL MfcFileDialogGetFileTitle(const MfcFileDialog *dialog, MfcString *out) {
    MfcFileDialogGetFileName(dialog, out);
    if (string_data(out)->length) {
        WCHAR *text = string_prepare(out, 0, string_wide);
        *common_find_extension(text) = 0;
        string_set_length(out, (int)wcslen(text), string_wide);
    }
    return out;
}

MfcString *MFC_THISCALL MfcFileDialogGetFolderPath(const MfcFileDialog *dialog, MfcString *out) {
    MfcStringInit(out);
    if (dialog->vista == TRUE) {
        IShellItem *folder = NULL;
        if (SUCCEEDED(dialog->shell->lpVtbl->GetFolder(dialog->shell, &folder)) && folder) {
            WCHAR *path = NULL;
            if (SUCCEEDED(file_display_name(folder, &path)) && path) {
                string_assign_pointer(out, path);
                CoTaskMemFree(path);
            }
            folder->lpVtbl->Release(folder);
        }
        return out;
    }
    file_dialog_query(dialog, CDM_GETFOLDERPATH, out);
    return out;
}

// 多選結果：Explorer 樣式為「資料夾\0檔名\0檔名\0\0」，舊樣式為「資料夾 檔名 檔名」。
MfcString *MFC_THISCALL MfcFileDialogGetNextPathName(const MfcFileDialog *dialog, MfcString *out, void **position) {
    const OPENFILENAMEW *ofn = dialog->ofn;
    const BOOL explorer = (ofn->Flags & OFN_EXPLORER) != 0;
    const WCHAR delimiter = explorer ? 0 : L' ';
    const WCHAR *files = ofn->lpstrFile;
    const WCHAR *cursor = *position;
    if (cursor == files) {
        if (!(ofn->Flags & OFN_ALLOWMULTISELECT)) {
            *position = NULL;
            return common_string_result(out, files);
        }
        while (*cursor != delimiter && *cursor)
            ++cursor;
        ++cursor;
        if (!*cursor) {
            *position = NULL;
            return common_string_result(out, files);
        }
    }
    size_t base_length = wcslen(files);
    if (!explorer) {
        base_length = 0;
        while (files[base_length] != delimiter && files[base_length])
            ++base_length;
    }
    const WCHAR *name = cursor;
    while (*cursor != delimiter && *cursor)
        ++cursor;
    const size_t name_length = (size_t)(cursor - name);
    if (!explorer && !*cursor) {
        *position = NULL;
    } else {
        ++cursor;
        *position = *cursor ? (void *)cursor : NULL;
    }
    WCHAR path[common_max_path];
    size_t at = 0;
    const BOOL qualified = (name_length >= 2 && name[1] == L':') ||
                           (name_length && (wmemchr(name, L'\\', name_length) || wmemchr(name, L'/', name_length)));
    if (!qualified) {
        for (size_t index = 0; index < base_length && at + 1 < common_max_path; ++index)
            path[at++] = files[index];
        const BOOL drive_root = base_length == 3 && files[1] == L':' && files[2] == L'\\';
        if (!drive_root && at + 1 < common_max_path)
            path[at++] = L'\\';
    }
    for (size_t index = 0; index < name_length && at + 1 < common_max_path; ++index)
        path[at++] = name[index];
    path[at] = 0;
    return common_string_result(out, path);
}

void MFC_THISCALL MfcFileDialogSetTemplate(MfcFileDialog *dialog, LPCWSTR win3_template, LPCWSTR explorer_template) {
    if (dialog->vista == TRUE)
        AfxThrowNotSupportedException();
    dialog->ofn->lpTemplateName = (dialog->ofn->Flags & OFN_EXPLORER) ? explorer_template : win3_template;
    dialog->ofn->Flags |= OFN_ENABLETEMPLATE;
}

static HWND file_dialog_outer(const MfcFileDialog *dialog) {
    return dialog->dialog.window.handle ? GetParent(dialog->dialog.window.handle) : NULL;
}

void MFC_THISCALL MfcFileDialogSetControlText(MfcFileDialog *dialog, int id, LPCWSTR text) {
    if (dialog->vista == TRUE) {
        if (FAILED(dialog->customize->lpVtbl->SetControlLabel(dialog->customize, (DWORD)id, text)))
            AfxThrowInvalidArgException();
        return;
    }
    SendMessageW(file_dialog_outer(dialog), CDM_SETCONTROLTEXT, (WPARAM)id, (LPARAM)text);
}

void MFC_THISCALL MfcFileDialogHideControl(MfcFileDialog *dialog, int id) {
    if (dialog->vista == TRUE) {
        if (FAILED(dialog->customize->lpVtbl->SetControlState(dialog->customize, (DWORD)id, CDCS_INACTIVE)))
            AfxThrowInvalidArgException();
        return;
    }
    SendMessageW(file_dialog_outer(dialog), CDM_HIDECONTROL, (WPARAM)id, 0);
}

void MFC_THISCALL MfcFileDialogSetDefExt(MfcFileDialog *dialog, LPCWSTR extension) {
    if (dialog->vista == TRUE) {
        if (FAILED(dialog->shell->lpVtbl->SetDefaultExtension(dialog->shell, extension)))
            AfxThrowInvalidArgException();
        return;
    }
    SendMessageW(file_dialog_outer(dialog), CDM_SETDEFEXT, 0, (LPARAM)extension);
}

IFileOpenDialog *MFC_THISCALL MfcFileDialogGetIFileOpenDialog(MfcFileDialog *dialog) {
    IFileOpenDialog *open = NULL;
    if (dialog->vista == TRUE)
        dialog->shell->lpVtbl->QueryInterface(dialog->shell, &common_iid_file_open_dialog, (void **)&open);
    return open;
}

IFileSaveDialog *MFC_THISCALL MfcFileDialogGetIFileSaveDialog(MfcFileDialog *dialog) {
    IFileSaveDialog *save = NULL;
    if (dialog->vista == TRUE)
        dialog->shell->lpVtbl->QueryInterface(dialog->shell, &common_iid_file_save_dialog, (void **)&save);
    return save;
}

IFileDialogCustomize *MFC_THISCALL MfcFileDialogGetIFileDialogCustomize(MfcFileDialog *dialog) {
    IFileDialogCustomize *customize = NULL;
    if (dialog->vista == TRUE)
        dialog->shell->lpVtbl->QueryInterface(dialog->shell, &common_iid_file_dialog_customize, (void **)&customize);
    return customize;
}

// 另存新檔時指定要收集的屬性（例如「作者;標題」），並以目前選取的檔案預先填入屬性值。
BOOL MFC_THISCALL MfcFileDialogSetProperties(MfcFileDialog *dialog, LPCWSTR list) {
    if (dialog->vista != TRUE)
        return FALSE;
    IFileSaveDialog *save = MfcFileDialogGetIFileSaveDialog(dialog);
    if (!save)
        return FALSE;
    IPropertyDescriptionList *descriptions = NULL;
    if (FAILED(common_property_list(list, (void **)&descriptions)) || !descriptions) {
        save->lpVtbl->Release(save);
        return FALSE;
    }
    BOOL applied = FALSE;
    if (SUCCEEDED(save->lpVtbl->SetCollectedProperties(save, descriptions, TRUE))) {
        MfcString path;
        MfcFileDialogGetPathName(dialog, &path);
        IShellItem2 *item = NULL;
        if (SUCCEEDED(common_create_shell_item(path.characters, &common_iid_shell_item2, (void **)&item)) && item) {
            IPropertyStore *store = NULL;
            if (SUCCEEDED(item->lpVtbl->GetPropertyStore(item, GPS_HANDLERPROPERTIESONLY, &common_iid_property_store,
                                                         (void **)&store)) && store) {
                save->lpVtbl->SetProperties(save, store);
                store->lpVtbl->Release(store);
            }
            item->lpVtbl->Release(item);
        }
        MfcStringDestroy(&path);
        applied = TRUE;
    }
    descriptions->lpVtbl->Release(descriptions);
    save->lpVtbl->Release(save);
    return applied;
}

void MFC_THISCALL MfcFileDialogAddPlaceItem(MfcFileDialog *dialog, IShellItem *item, FDAP where) {
    if (dialog->vista && FAILED(dialog->shell->lpVtbl->AddPlace(dialog->shell, item, where)))
        AfxThrowInvalidArgException();
}

void MFC_THISCALL MfcFileDialogAddPlacePath(MfcFileDialog *dialog, LPCWSTR path, FDAP where) {
    if (!dialog->vista)
        return;
    IShellItem *item = NULL;
    if (FAILED(common_create_shell_item(path, &common_iid_shell_item, (void **)&item)) || !item)
        AfxThrowInvalidArgException();
    MfcFileDialogAddPlaceItem(dialog, item, where);
    item->lpVtbl->Release(item);
}

IShellItem *MFC_THISCALL MfcFileDialogGetResult(MfcFileDialog *dialog) {
    if (!dialog->vista)
        return NULL;
    IShellItem *item = NULL;
    if (SUCCEEDED(dialog->shell->lpVtbl->GetResult(dialog->shell, &item)) && item)
        return item;
    // 對話方塊已關閉時，改由 OPENFILENAME 中保存的路徑建立殼層項目。
    MfcString path;
    MfcFileDialogGetPathName(dialog, &path);
    const HRESULT created = common_create_shell_item(path.characters, &common_iid_shell_item, (void **)&item);
    MfcStringDestroy(&path);
    if (FAILED(created) || !item)
        AfxThrowInvalidArgException();
    return item;
}

IShellItemArray *MFC_THISCALL MfcFileDialogGetResults(MfcFileDialog *dialog) {
    if (!dialog->vista)
        return NULL;
    IFileOpenDialog *open = NULL;
    if (FAILED(dialog->shell->lpVtbl->QueryInterface(dialog->shell, &common_iid_file_open_dialog, (void **)&open)) || !open)
        AfxThrowInvalidArgException();
    IShellItemArray *items = NULL;
    const HRESULT result = open->lpVtbl->GetResults(open, &items);
    open->lpVtbl->Release(open);
    if (FAILED(result))
        AfxThrowInvalidArgException();
    return items;
}

// ---- IFileDialogCustomize 包裝：傳統樣式回傳 E_NOTIMPL ----

#define FILE_CUSTOMIZE_CALL(dialog, call)                                                    \
    do {                                                                                     \
        if (!(dialog)->vista)                                                                \
            return E_NOTIMPL;                                                                \
        IFileDialogCustomize *customize = MfcFileDialogGetIFileDialogCustomize(dialog);      \
        if (!customize)                                                                      \
            return E_NOINTERFACE;                                                            \
        const HRESULT result = customize->lpVtbl->call;                                      \
        customize->lpVtbl->Release(customize);                                               \
        return result;                                                                       \
    } while (0)

HRESULT MFC_THISCALL MfcFileDialogEnableOpenDropDown(MfcFileDialog *d, DWORD id) {
    FILE_CUSTOMIZE_CALL(d, EnableOpenDropDown(customize, id));
}
HRESULT MFC_THISCALL MfcFileDialogAddMenu(MfcFileDialog *d, DWORD id, const MfcString *label) {
    FILE_CUSTOMIZE_CALL(d, AddMenu(customize, id, label->characters));
}
HRESULT MFC_THISCALL MfcFileDialogAddPushButton(MfcFileDialog *d, DWORD id, const MfcString *label) {
    FILE_CUSTOMIZE_CALL(d, AddPushButton(customize, id, label->characters));
}
HRESULT MFC_THISCALL MfcFileDialogAddComboBox(MfcFileDialog *d, DWORD id) {
    FILE_CUSTOMIZE_CALL(d, AddComboBox(customize, id));
}
HRESULT MFC_THISCALL MfcFileDialogAddRadioButtonList(MfcFileDialog *d, DWORD id) {
    FILE_CUSTOMIZE_CALL(d, AddRadioButtonList(customize, id));
}
HRESULT MFC_THISCALL MfcFileDialogAddCheckButton(MfcFileDialog *d, DWORD id, const MfcString *label, BOOL checked) {
    FILE_CUSTOMIZE_CALL(d, AddCheckButton(customize, id, label->characters, checked));
}
HRESULT MFC_THISCALL MfcFileDialogAddEditBox(MfcFileDialog *d, DWORD id, const MfcString *text) {
    FILE_CUSTOMIZE_CALL(d, AddEditBox(customize, id, text->characters));
}
HRESULT MFC_THISCALL MfcFileDialogAddSeparator(MfcFileDialog *d, DWORD id) {
    FILE_CUSTOMIZE_CALL(d, AddSeparator(customize, id));
}
HRESULT MFC_THISCALL MfcFileDialogAddText(MfcFileDialog *d, DWORD id, const MfcString *text) {
    FILE_CUSTOMIZE_CALL(d, AddText(customize, id, text->characters));
}
HRESULT MFC_THISCALL MfcFileDialogSetControlLabel(MfcFileDialog *d, DWORD id, const MfcString *label) {
    FILE_CUSTOMIZE_CALL(d, SetControlLabel(customize, id, label->characters));
}
HRESULT MFC_THISCALL MfcFileDialogGetControlState(MfcFileDialog *d, DWORD id, CDCONTROLSTATEF *state) {
    FILE_CUSTOMIZE_CALL(d, GetControlState(customize, id, state));
}
HRESULT MFC_THISCALL MfcFileDialogSetControlState(MfcFileDialog *d, DWORD id, CDCONTROLSTATEF state) {
    FILE_CUSTOMIZE_CALL(d, SetControlState(customize, id, state));
}
HRESULT MFC_THISCALL MfcFileDialogSetEditBoxText(MfcFileDialog *d, DWORD id, const MfcString *text) {
    FILE_CUSTOMIZE_CALL(d, SetEditBoxText(customize, id, text->characters));
}
HRESULT MFC_THISCALL MfcFileDialogGetCheckButtonState(MfcFileDialog *d, DWORD id, BOOL *checked) {
    FILE_CUSTOMIZE_CALL(d, GetCheckButtonState(customize, id, checked));
}
HRESULT MFC_THISCALL MfcFileDialogSetCheckButtonState(MfcFileDialog *d, DWORD id, BOOL checked) {
    FILE_CUSTOMIZE_CALL(d, SetCheckButtonState(customize, id, checked));
}
HRESULT MFC_THISCALL MfcFileDialogAddControlItem(MfcFileDialog *d, DWORD id, DWORD item, const MfcString *label) {
    FILE_CUSTOMIZE_CALL(d, AddControlItem(customize, id, item, label->characters));
}
HRESULT MFC_THISCALL MfcFileDialogRemoveControlItem(MfcFileDialog *d, DWORD id, DWORD item) {
    FILE_CUSTOMIZE_CALL(d, RemoveControlItem(customize, id, item));
}
HRESULT MFC_THISCALL MfcFileDialogGetControlItemState(MfcFileDialog *d, DWORD id, DWORD item, CDCONTROLSTATEF *state) {
    FILE_CUSTOMIZE_CALL(d, GetControlItemState(customize, id, item, state));
}
HRESULT MFC_THISCALL MfcFileDialogSetControlItemState(MfcFileDialog *d, DWORD id, DWORD item, CDCONTROLSTATEF state) {
    FILE_CUSTOMIZE_CALL(d, SetControlItemState(customize, id, item, state));
}
HRESULT MFC_THISCALL MfcFileDialogGetSelectedControlItem(MfcFileDialog *d, DWORD id, DWORD *item) {
    FILE_CUSTOMIZE_CALL(d, GetSelectedControlItem(customize, id, item));
}
HRESULT MFC_THISCALL MfcFileDialogSetSelectedControlItem(MfcFileDialog *d, DWORD id, DWORD item) {
    FILE_CUSTOMIZE_CALL(d, SetSelectedControlItem(customize, id, item));
}
HRESULT MFC_THISCALL MfcFileDialogStartVisualGroup(MfcFileDialog *d, DWORD id, const MfcString *label) {
    FILE_CUSTOMIZE_CALL(d, StartVisualGroup(customize, id, label->characters));
}
HRESULT MFC_THISCALL MfcFileDialogEndVisualGroup(MfcFileDialog *d) {
    FILE_CUSTOMIZE_CALL(d, EndVisualGroup(customize));
}
HRESULT MFC_THISCALL MfcFileDialogMakeProminent(MfcFileDialog *d, DWORD id) {
    FILE_CUSTOMIZE_CALL(d, MakeProminent(customize, id));
}
HRESULT MFC_THISCALL MfcFileDialogSetControlItemText(MfcFileDialog *d, DWORD id, DWORD item, const MfcString *label) {
    FILE_CUSTOMIZE_CALL(d, SetControlItemText(customize, id, item, label->characters));
}

#undef FILE_CUSTOMIZE_CALL

HRESULT MFC_THISCALL MfcFileDialogGetEditBoxText(MfcFileDialog *dialog, DWORD id, MfcString *text) {
    if (!dialog->vista)
        return E_NOTIMPL;
    IFileDialogCustomize *customize = MfcFileDialogGetIFileDialogCustomize(dialog);
    if (!customize)
        return E_NOINTERFACE;
    string_empty(text, string_wide);
    WCHAR *value = NULL;
    const HRESULT result = customize->lpVtbl->GetEditBoxText(customize, id, &value);
    if (SUCCEEDED(result) && value) {
        if (*value)
            string_assign_pointer(text, value);
        CoTaskMemFree(value);
    }
    customize->lpVtbl->Release(customize);
    return result;
}

// ---- XFileDialogEvents／XFileDialogControlEvents ----

#define FILE_FROM_EVENTS(iface) ((MfcFileDialog *)((BYTE *)(iface) - offsetof(MfcFileDialog, events)))
#define FILE_FROM_CONTROLS(iface) ((MfcFileDialog *)((BYTE *)(iface) - offsetof(MfcFileDialog, control_events)))

static MfcFileDialog *file_events_enter(MfcFileDialog *dialog, MfcStateScope *scope) {
    MfcMaintainState(scope, dialog->dialog.window.module);
    return dialog;
}

static HRESULT WINAPI file_events_query(void *iface, const GUID *id, void **out) {
    return MfcCommandTargetExternalQuery((MfcCommandTarget *)FILE_FROM_EVENTS(iface), id, out);
}
static ULONG WINAPI file_events_add_ref(void *iface) {
    return MfcCommandTargetExternalAddRef((MfcCommandTarget *)FILE_FROM_EVENTS(iface));
}
static ULONG WINAPI file_events_release(void *iface) {
    return MfcCommandTargetExternalRelease((MfcCommandTarget *)FILE_FROM_EVENTS(iface));
}
static HRESULT WINAPI file_controls_query(void *iface, const GUID *id, void **out) {
    return MfcCommandTargetExternalQuery((MfcCommandTarget *)FILE_FROM_CONTROLS(iface), id, out);
}
static ULONG WINAPI file_controls_add_ref(void *iface) {
    return MfcCommandTargetExternalAddRef((MfcCommandTarget *)FILE_FROM_CONTROLS(iface));
}
static ULONG WINAPI file_controls_release(void *iface) {
    return MfcCommandTargetExternalRelease((MfcCommandTarget *)FILE_FROM_CONTROLS(iface));
}

// 按下確定：先把結果寫回 OPENFILENAME，再讓 OnFileNameOK 決定是否拒絕（S_FALSE 讓對話方塊保持開啟）。
HRESULT WINAPI MfcFileDialogEventsOnFileOk(void *iface, IFileDialog *shell) {
    (void)shell;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    const MfcFileDialogVtable *table = file_dialog_table(dialog);
    table->update_ofn(dialog);
    const BOOL refused = table->on_file_name_ok(dialog);
    MfcRestoreState(&scope);
    return refused ? S_FALSE : S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnFolderChanging(void *iface, IFileDialog *shell, IShellItem *folder) {
    (void)shell;
    (void)folder;
    MfcStateScope scope;
    file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnFolderChange(void *iface, IFileDialog *shell) {
    (void)shell;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    file_dialog_table(dialog)->on_folder_change(dialog);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnSelectionChange(void *iface, IFileDialog *shell) {
    (void)shell;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    file_dialog_table(dialog)->on_file_name_change(dialog);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnShareViolation(void *iface, IFileDialog *shell, IShellItem *item,
                                                   FDE_SHAREVIOLATION_RESPONSE *response) {
    (void)shell;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    WCHAR *path = NULL;
    if (!item || FAILED(file_display_name(item, &path)) || !path) {
        MfcRestoreState(&scope);
        AfxThrowInvalidArgException();
    }
    MfcString name;
    common_string_result(&name, path);
    CoTaskMemFree(path);
    const UINT answer = file_dialog_table(dialog)->on_share_violation(dialog, name.characters);
    // OFN_SHAREWARN／OFN_SHARENOWARN／OFN_SHAREFALLTHROUGH 依序對應 FDESVR_DEFAULT／ACCEPT／REFUSE。
    if (response && answer <= 2)
        *response = (FDE_SHAREVIOLATION_RESPONSE)answer;
    MfcStringDestroy(&name);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnTypeChange(void *iface, IFileDialog *shell) {
    (void)shell;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    UINT index = 0;
    dialog->shell->lpVtbl->GetFileTypeIndex(dialog->shell, &index);
    dialog->ofn->nFilterIndex = index;
    file_dialog_table(dialog)->on_type_change(dialog);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnOverwrite(void *iface, IFileDialog *shell, IShellItem *item,
                                              FDE_OVERWRITE_RESPONSE *response) {
    (void)shell;
    (void)item;
    (void)response;
    MfcStateScope scope;
    file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogEventsOnHelp(void *iface, IFileDialog *shell) {
    (void)shell;
    MfcStateScope scope;
    file_events_enter(FILE_FROM_EVENTS(iface), &scope);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogControlEventsOnItemSelected(void *iface, IFileDialogCustomize *customize, DWORD id,
                                                        DWORD item) {
    (void)customize;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_CONTROLS(iface), &scope);
    file_dialog_table(dialog)->on_item_selected(dialog, id, item);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogControlEventsOnButtonClicked(void *iface, IFileDialogCustomize *customize, DWORD id) {
    (void)customize;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_CONTROLS(iface), &scope);
    file_dialog_table(dialog)->on_button_clicked(dialog, id);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogControlEventsOnCheckButtonToggled(void *iface, IFileDialogCustomize *customize, DWORD id,
                                                              BOOL checked) {
    (void)customize;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_CONTROLS(iface), &scope);
    file_dialog_table(dialog)->on_check_button_toggled(dialog, id, checked);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcFileDialogControlEventsOnControlActivating(void *iface, IFileDialogCustomize *customize, DWORD id) {
    (void)customize;
    MfcStateScope scope;
    MfcFileDialog *dialog = file_events_enter(FILE_FROM_CONTROLS(iface), &scope);
    file_dialog_table(dialog)->on_control_activating(dialog, id);
    MfcRestoreState(&scope);
    return S_OK;
}

#undef FILE_FROM_EVENTS
#undef FILE_FROM_CONTROLS

static const MfcFileEventsVtable file_dialog_events_vtable = {
    file_events_query, file_events_add_ref, file_events_release,
    MfcFileDialogEventsOnFileOk, MfcFileDialogEventsOnFolderChanging, MfcFileDialogEventsOnFolderChange,
    MfcFileDialogEventsOnSelectionChange, MfcFileDialogEventsOnShareViolation, MfcFileDialogEventsOnTypeChange,
    MfcFileDialogEventsOnOverwrite, MfcFileDialogEventsOnHelp,
};

static const MfcFileControlEventsVtable file_dialog_control_events_vtable = {
    file_controls_query, file_controls_add_ref, file_controls_release,
    MfcFileDialogControlEventsOnItemSelected, MfcFileDialogControlEventsOnButtonClicked,
    MfcFileDialogControlEventsOnCheckButtonToggled, MfcFileDialogControlEventsOnControlActivating,
};

const MfcInterfaceMap *WINAPI MfcFileDialogThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&common_iid_file_dialog_events, offsetof(MfcFileDialog, events)},
        {&common_iid_file_dialog_control_events, offsetof(MfcFileDialog, control_events)},
        {NULL, -1},
    };
    static const MfcInterfaceMap map = {MfcWindowThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL file_dialog_interface_map(const void *object) {
    (void)object;
    return MfcFileDialogThisInterfaceMap();
}

// ---- 虛擬函式表 ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

#define COMMON_DIALOG_WINDOW(runtime, delete_function, map_function)                                         \
    .runtime_class = (const MfcRuntimeClass *(MFC_THISCALL *)(const MfcWindow *))(void *)(runtime),          \
    .destroy = delete_function, .on_command_message = MfcDialogOnCmdMsg, .message_map = map_function,         \
    .pre_translate = MfcDialogPreTranslateMessage, .check_auto_center = MfcDialogCheckAutoCenter,             \
    .set_occ_dialog_info = MfcDialogSetOccDialogInfo, .get_occ_dialog_info = MfcDialogGetOccDialogInfo,       \
    MFC_WINDOW_COMMON_METHODS

#define COMMON_DIALOG_METHODS                                                                                 \
    .create_id = MfcDialogCreateId, .create = MfcDialogCreate,                                                \
    .create_indirect_handle = MfcDialogCreateIndirectHandle, .create_indirect = MfcDialogCreateIndirect,       \
    .do_modal = MfcDialogDoModal, .on_init_dialog = MfcDialogOnInitDialog,                                     \
    .on_set_font = MfcDialogOnSetFontVirtual, .on_ok = MfcCommonDialogOnOK, .on_cancel = MfcCommonDialogOnCancel, \
    .pre_init_dialog = MfcDialogPreInitDialog

static const MfcDialogVtable common_dialog_vtable = {
    .window = {COMMON_DIALOG_WINDOW(MfcClassCCommonDialog, delete_common_dialog, common_dialog_message_map)},
    COMMON_DIALOG_METHODS,
};

static const MfcColorDialogVtable color_dialog_vtable = {
    .dialog = {
        .window = {COMMON_DIALOG_WINDOW(MfcClassCColorDialog, delete_color_dialog, common_dialog_message_map)},
        COMMON_DIALOG_METHODS,
        .do_modal = MfcColorDialogDoModal,
    },
    .on_color_ok = (BOOL (MFC_THISCALL *)(MfcColorDialog *))(void *)MfcDefault_zero_0,
};

static const MfcDialogVtable font_dialog_vtable = {
    .window = {COMMON_DIALOG_WINDOW(MfcClassCFontDialog, delete_font_dialog, common_dialog_message_map)},
    COMMON_DIALOG_METHODS,
    .do_modal = MfcFontDialogDoModal,
};

static const MfcFindReplaceDialogVtable find_replace_dialog_vtable = {
    .dialog = {
        .window = {
            COMMON_DIALOG_WINDOW(MfcClassCFindReplaceDialog, delete_find_replace_dialog, common_dialog_message_map),
            .post_nc_destroy = MfcFrameWindowPostNcDestroy,
        },
        COMMON_DIALOG_METHODS,
    },
    .create = MfcFindReplaceDialogCreate,
};

static const MfcPrintDialogVtable print_dialog_vtable = {
    .dialog = {
        .window = {COMMON_DIALOG_WINDOW(MfcClassCPrintDialog, delete_print_dialog, print_dialog_message_map)},
        COMMON_DIALOG_METHODS,
        .do_modal = MfcPrintDialogDoModal,
    },
    .attach_on_setup = MfcPrintDialogAttachOnSetup,
};

static const MfcPageSetupDialogVtable page_setup_dialog_vtable = {
    .dialog = {
        .window = {COMMON_DIALOG_WINDOW(MfcClassCPageSetupDialog, delete_page_setup_dialog, common_dialog_message_map)},
        COMMON_DIALOG_METHODS,
        .do_modal = MfcPageSetupDialogDoModal,
    },
    .pre_draw_page = (UINT (MFC_THISCALL *)(MfcPageSetupDialog *, WORD, WORD, LPPAGESETUPDLGW))(void *)MfcDefault_zero_12,
    .on_draw_page = (UINT (MFC_THISCALL *)(MfcPageSetupDialog *, MfcDC *, UINT, RECT *))(void *)MfcDefault_zero_12,
};

// PrintDlgEx 的一般頁由 comdlg32 自行處理預設行為，DefWindowProc 固定回傳 0。
static const MfcDialogVtable print_dialog_ex_vtable = {
    .window = {
        COMMON_DIALOG_WINDOW(MfcClassCPrintDialogEx, delete_print_dialog_ex, print_dialog_ex_message_map),
        .default_proc = (MfcDefaultWindowProc)(void *)MfcDefault_zero_12,
    },
    COMMON_DIALOG_METHODS,
    .do_modal = MfcPrintDialogExDoModal,
};

#define FILE_DIALOG_VIRTUALS                                                                                  \
    .update_ofn = MfcFileDialogUpdateOFNFromShellDialog,                                                      \
    .on_share_violation = (UINT (MFC_THISCALL *)(MfcFileDialog *, LPCWSTR))(void *)MfcDefault_zero_4,         \
    .on_file_name_ok = (BOOL (MFC_THISCALL *)(MfcFileDialog *))(void *)MfcDefault_zero_0,                     \
    .on_lb_sel_changed = (void (MFC_THISCALL *)(MfcFileDialog *, UINT, UINT, UINT))(void *)MfcDefault_ret_12,  \
    .on_init_done = MfcFileDialogOnInitDone,                                                                  \
    .on_file_name_change = (void (MFC_THISCALL *)(MfcFileDialog *))(void *)MfcDefault_ret_0,                  \
    .on_folder_change = (void (MFC_THISCALL *)(MfcFileDialog *))(void *)MfcDefault_ret_0,                     \
    .on_type_change = (void (MFC_THISCALL *)(MfcFileDialog *))(void *)MfcDefault_ret_0,                       \
    .on_item_selected = (void (MFC_THISCALL *)(MfcFileDialog *, DWORD, DWORD))(void *)MfcDefault_ret_8,       \
    .on_button_clicked = (void (MFC_THISCALL *)(MfcFileDialog *, DWORD))(void *)MfcDefault_ret_4,             \
    .on_check_button_toggled = (void (MFC_THISCALL *)(MfcFileDialog *, DWORD, BOOL))(void *)MfcDefault_ret_8, \
    .on_control_activating = (void (MFC_THISCALL *)(MfcFileDialog *, DWORD))(void *)MfcDefault_ret_4

static const MfcFileDialogVtable file_dialog_vtable = {
    .dialog = {
        .window = {
            COMMON_DIALOG_WINDOW(MfcClassCFileDialog, delete_file_dialog, common_dialog_message_map),
            .interface_map = file_dialog_interface_map, .on_notify = MfcFileDialogOnNotify,
        },
        COMMON_DIALOG_METHODS,
        .do_modal = MfcFileDialogDoModal,
    },
    FILE_DIALOG_VIRTUALS,
};

static const MfcFileDialogVtable folder_picker_dialog_vtable = {
    .dialog = {
        .window = {
            COMMON_DIALOG_WINDOW(MfcClassCFolderPickerDialog, delete_folder_picker_dialog, common_dialog_message_map),
            .interface_map = file_dialog_interface_map, .on_notify = MfcFileDialogOnNotify,
        },
        COMMON_DIALOG_METHODS,
        .do_modal = MfcFileDialogDoModal,
    },
    FILE_DIALOG_VIRTUALS,
};

#undef FILE_DIALOG_VIRTUALS
#undef COMMON_DIALOG_METHODS
#undef COMMON_DIALOG_WINDOW
#pragma GCC diagnostic pop
