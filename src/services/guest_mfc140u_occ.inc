// OLE 控制項容器（x86 MFC 14 版面）：COleControlSite、COleControlContainer、COccManager、CControlSiteFactoryMgr、
// COleControlSiteOrWnd、CControlCreationInfo、CEnumUnknown，以及 CWnd 的控制項建立、容器初始化與群組走訪。
// 控制項的建立、啟用、繪製與事件來源交給 ole32／oleaut32 的宿主實作與控制項本身；容器在客體完成站台狀態、
// 環境屬性、樣式與屬性對應、對話方塊範本拆分、焦點／擷取／助記鍵與無視窗訊息的分派。

// 本檔使用的 ICF 折疊預設成員（定義於 guest_mfc140u_defaults.inc）。
void MfcDefault_one_4(void);
void MfcDefault_one_12(void);
void MfcDefault_zero_4(void);
void MfcDefault_const_4_80004001(void);
void MfcDefault_const_8_80004001(void);
void MfcDefault_const_12_80004001(void);
void MfcDefault_const_16_80004001(void);
void MfcDefault_const_20_80004001(void);
void MfcDefault_const_24_80004001(void);

enum {
    occ_dispid_value = 0,
    occ_dispid_unknown = -1,
    occ_dispid_border_style = -504,
    occ_dispid_enabled = -514,
    occ_dispid_text = -517,
    occ_dispid_caption = -518,
    occ_dispid_appearance = -520,
    occ_ambient_back_color = -701,
    occ_ambient_display_name = -702,
    occ_ambient_font = -703,
    occ_ambient_fore_color = -704,
    occ_ambient_locale_id = -705,
    occ_ambient_message_reflect = -706,
    occ_ambient_scale_units = -707,
    occ_ambient_text_align = -708,
    occ_ambient_user_mode = -709,
    occ_ambient_ui_dead = -710,
    occ_ambient_show_grab_handles = -711,
    occ_ambient_show_hatching = -712,
    occ_ambient_display_as_default = -713,
    occ_ambient_supports_mnemonics = -714,
    occ_ambient_auto_clip = -715,
    occ_ambient_appearance = -716,
    occ_ambient_palette = -726,
    occ_handle_kind_none = 2,
    occ_misc_set_client_site_first = 0x20000,
    occ_style_mask = WS_GROUP | WS_TABSTOP,
    occ_offscreen = 32000,
    occ_dlginit_control = 0x0376,
    occ_dlginit_control_storage = 0x0377,
    occ_dlginit_control_bound = 0x037a,
    occ_dlginit_control_storage_bound = 0x037b,
    occ_dlginit_control_new = 0x0378,
    occ_dlginit_bound_offset = 4,
    occ_dispid_default_binding = (int)0x80010001,
    occ_dispid_do_click = -551,
    occ_wf_skip_control_parents = 0x0800,
    occ_wf_skip_system_dialog = 0x1000,
    occ_mnemonic_group_limit = 60,
    occ_mnemonic_attempts = 0x200,
    occ_rt_dlginit = 240,
    occ_cn_event = -2,
    occ_dm_set_def_id = 0x0401,
    occ_scale_units_string = 0xf1c0,
};

static const GUID occ_iid_bound_object_site = {0x9bfbbc01, 0xeff1, 0x101a, {0x84, 0xed, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07}};
static const GUID occ_iid_notify_db_events = {0xdb526cc0, 0xd188, 0x11cd, {0xad, 0x48, 0x00, 0xaa, 0x00, 0x3c, 0x9c, 0xb6}};
static const GUID occ_iid_rowset_notify = {0x0c733a83, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};

// CControlCreationInfo：m_hk 為 2（NullHandle）時以 CLSID 建立原生 ActiveX，其餘是受控控制項的控制代碼。
typedef struct MfcControlCreationInfo {
    int handle_kind;
    int handle;
    GUID clsid;
} MfcControlCreationInfo;

typedef struct MfcOleControlSite MfcOleControlSite;
typedef struct MfcDataBoundProperty MfcDataBoundProperty;

// COleControlSiteOrWnd：容器清單的項目；站台與一般子視窗共用，並記住自動選項按鈕旗標。
typedef struct MfcControlSiteOrWnd {
    HWND window;
    MfcOleControlSite *site;
    BOOL auto_radio;
} MfcControlSiteOrWnd;

// _AFX_OCC_DIALOG_INFO::ItemInfo：每個範本項目的控制項 ID 與是否為自動選項按鈕。
typedef struct MfcOccItemInfo {
    UINT id;
    BOOL auto_radio;
} MfcOccItemInfo;

// COleControlSite（sizeof 240）：控制項物件、就地介面、事件連線、樣式與資料繫結狀態，以及九個巢狀介面。
struct MfcOleControlSite {
    MfcCommandTarget target;
    MfcControlContainer *container;
    HWND window;
    MfcWindow *control_window;
    UINT id;
    RECT rect;
    GUID event_iid;
    IOleObject *object;
    IOleInPlaceObject *in_place_object;
    IOleInPlaceActiveObject *active_object;
    IOleInPlaceObjectWindowless *windowless_object;
    DWORD event_cookie, property_cookie;
    DWORD style_mask, style, misc_status;
    BOOL windowless;
    CONTROLINFO control_info;
    BOOL ignore_notify;
    DWORD db_events_cookie;
    void *data_source;
    MfcDataBoundProperty *bindings;
    union {
        MfcOleControlSite *dsc_site;
        UINT row_source_id;
    };
    DISPID default_dispid;
    UINT data_type;
    MfcString data_field;
    BOOL dirty;
    VARIANT value;
    MfcOleDispatchDriver driver;
    MfcDC *dc;
    const void *client_site_part, *in_place_site_part, *control_site_part, *ambient_part, *property_sink_part,
        *event_sink_part, *bound_site_part, *db_events_part, *rowset_part;
};

_Static_assert(sizeof(MfcControlCreationInfo) == 24 && sizeof(MfcControlSiteOrWnd) == 12 && sizeof(CONTROLINFO) == 16,
               "x86 CControlCreationInfo／COleControlSiteOrWnd");
_Static_assert(sizeof(MfcOleControlSite) == 240 && offsetof(MfcOleControlSite, container) == 32 &&
               offsetof(MfcOleControlSite, control_window) == 40 && offsetof(MfcOleControlSite, rect) == 48 &&
               offsetof(MfcOleControlSite, event_iid) == 64 && offsetof(MfcOleControlSite, object) == 80 &&
               offsetof(MfcOleControlSite, windowless_object) == 92 && offsetof(MfcOleControlSite, style_mask) == 104 &&
               offsetof(MfcOleControlSite, windowless) == 116 && offsetof(MfcOleControlSite, control_info) == 120 &&
               offsetof(MfcOleControlSite, ignore_notify) == 136 && offsetof(MfcOleControlSite, data_source) == 144 &&
               offsetof(MfcOleControlSite, dsc_site) == 152 && offsetof(MfcOleControlSite, default_dispid) == 156 &&
               offsetof(MfcOleControlSite, data_field) == 164 && offsetof(MfcOleControlSite, value) == 176 &&
               offsetof(MfcOleControlSite, driver) == 192 && offsetof(MfcOleControlSite, dc) == 200 &&
               offsetof(MfcOleControlSite, client_site_part) == 204 && offsetof(MfcOleControlSite, event_sink_part) == 224 &&
               offsetof(MfcOleControlSite, rowset_part) == 236,
               "x86 COleControlSite");
_Static_assert(offsetof(MfcOleControlSite, control_window) == offsetof(MfcControlSiteLinks, window) &&
               offsetof(MfcOleControlSite, object) == offsetof(MfcControlSiteLinks, object),
               "COleControlSite links");

typedef struct MfcOleControlSiteVtable {
    MfcCommandTargetVtable target;
    HRESULT (MFC_THISCALL *create_control_point)(MfcOleControlSite *, MfcWindow *, REFCLSID, LPCWSTR, DWORD,
                                                 const POINT *, const SIZE *, UINT, MfcFile *, BOOL, BSTR);
    HRESULT (MFC_THISCALL *create_control_rect)(MfcOleControlSite *, MfcWindow *, REFCLSID, LPCWSTR, DWORD,
                                                const RECT *, UINT, MfcFile *, BOOL, BSTR);
    BOOL (MFC_THISCALL *destroy_control)(MfcOleControlSite *);
    HRESULT (MFC_THISCALL *do_verb)(MfcOleControlSite *, LONG, MSG *);
    void (MFC_THISCALL *invoke_helper_v)(MfcOleControlSite *, DISPID, WORD, VARTYPE, void *, const BYTE *, va_list);
    void (MFC_THISCALL *set_property_v)(MfcOleControlSite *, DISPID, VARTYPE, va_list);
    void (__cdecl *invoke_helper)(MfcOleControlSite *, DISPID, WORD, VARTYPE, void *, const BYTE *, ...);
    void (MFC_THISCALL *get_property)(const MfcOleControlSite *, DISPID, VARTYPE, void *);
    void (__cdecl *set_property)(MfcOleControlSite *, DISPID, VARTYPE, ...);
    BOOL (__cdecl *safe_set_property)(MfcOleControlSite *, DISPID, VARTYPE, ...);
    DWORD (MFC_THISCALL *get_style)(const MfcOleControlSite *);
    DWORD (MFC_THISCALL *get_ex_style)(const MfcOleControlSite *);
    BOOL (MFC_THISCALL *modify_style)(MfcOleControlSite *, DWORD, DWORD, UINT);
    BOOL (MFC_THISCALL *modify_ex_style)(MfcOleControlSite *, DWORD, DWORD, UINT);
    void (MFC_THISCALL *set_window_text)(MfcOleControlSite *, LPCWSTR);
    void (MFC_THISCALL *get_window_text)(const MfcOleControlSite *, MfcString *);
    int (MFC_THISCALL *get_id)(const MfcOleControlSite *);
    int (MFC_THISCALL *set_id)(MfcOleControlSite *, int);
    void (MFC_THISCALL *move)(MfcOleControlSite *, int, int, int, int);
    BOOL (MFC_THISCALL *set_position)(MfcOleControlSite *, const MfcWindow *, int, int, int, int, UINT);
    BOOL (MFC_THISCALL *show)(MfcOleControlSite *, int);
    BOOL (MFC_THISCALL *is_enabled)(const MfcOleControlSite *);
    BOOL (MFC_THISCALL *enable)(MfcOleControlSite *, BOOL);
    MfcWindow *(MFC_THISCALL *set_focus_message)(MfcOleControlSite *, MSG *);
    MfcWindow *(MFC_THISCALL *set_focus)(MfcOleControlSite *);
    void (MFC_THISCALL *enable_dsc)(MfcOleControlSite *);
    void (MFC_THISCALL *bind_default_property)(MfcOleControlSite *, DISPID, VARTYPE, LPCWSTR, MfcWindow *);
    void (MFC_THISCALL *bind_property)(MfcOleControlSite *, DISPID, MfcWindow *);
    BOOL (MFC_THISCALL *quick_activate)(MfcOleControlSite *);
    HRESULT (MFC_THISCALL *create_control_common)(MfcOleControlSite *, MfcWindow *, REFCLSID,
                                                  const MfcControlCreationInfo *, LPCWSTR, DWORD, const POINT *,
                                                  const SIZE *, UINT, MfcFile *, BOOL, BSTR);
    HRESULT (MFC_THISCALL *create_or_load)(MfcOleControlSite *, REFCLSID, MfcFile *, BOOL, BSTR);
    HRESULT (MFC_THISCALL *create_or_load_info)(MfcOleControlSite *, const MfcControlCreationInfo *);
} MfcOleControlSiteVtable;

_Static_assert(sizeof(MfcOleControlSiteVtable) == 54 * 4 &&
               offsetof(MfcOleControlSiteVtable, destroy_control) == offsetof(MfcControlSiteVtable, destroy_control) &&
               offsetof(MfcOleControlSiteVtable, get_style) == offsetof(MfcControlSiteVtable, get_style) &&
               offsetof(MfcOleControlSiteVtable, set_window_text) == offsetof(MfcControlSiteVtable, set_window_text) &&
               offsetof(MfcOleControlSiteVtable, enable) == offsetof(MfcControlSiteVtable, enable) &&
               offsetof(MfcOleControlSiteVtable, set_focus) == offsetof(MfcControlSiteVtable, set_focus) &&
               offsetof(MfcOleControlSiteVtable, get_property) == 29 * 4 &&
               offsetof(MfcOleControlSiteVtable, quick_activate) == 50 * 4 &&
               offsetof(MfcOleControlSiteVtable, create_or_load_info) == 53 * 4,
               "x86 COleControlSite vtable");

// COleControlContainer 的完整虛擬表（CCmdTarget 之後第 22～41 槽）。
typedef struct MfcOleContainerVtable {
    MfcCommandTargetVtable target;
    void (MFC_THISCALL *broadcast_ambient_change)(MfcControlContainer *, DISPID);
    MfcOleControlSite *(MFC_THISCALL *find_item)(const MfcControlContainer *, UINT);
    BOOL (MFC_THISCALL *get_ambient_property)(MfcControlContainer *, MfcOleControlSite *, DISPID, VARIANT *);
    void (MFC_THISCALL *scroll_children)(MfcControlContainer *, int, int);
    void (MFC_THISCALL *on_ui_activate)(MfcControlContainer *, MfcOleControlSite *);
    void (MFC_THISCALL *on_ui_deactivate)(MfcControlContainer *, MfcOleControlSite *);
    void (MFC_THISCALL *check_dialog_button)(MfcControlContainer *, int, UINT);
    void (MFC_THISCALL *check_radio_button)(MfcControlContainer *, int, int, int);
    void (MFC_THISCALL *get_dialog_item_handle)(const MfcControlContainer *, int, HWND *);
    MfcWindow *(MFC_THISCALL *get_dialog_item)(const MfcControlContainer *, int);
    UINT (MFC_THISCALL *get_dialog_item_int)(const MfcControlContainer *, int, BOOL *, BOOL);
    int (MFC_THISCALL *get_dialog_item_text)(const MfcControlContainer *, int, LPWSTR, int);
    LRESULT (MFC_THISCALL *send_dialog_item_message)(MfcControlContainer *, int, UINT, WPARAM, LPARAM);
    void (MFC_THISCALL *set_dialog_item_int)(MfcControlContainer *, int, UINT, BOOL);
    void (MFC_THISCALL *set_dialog_item_text)(MfcControlContainer *, int, LPCWSTR);
    UINT (MFC_THISCALL *is_dialog_button_checked)(const MfcControlContainer *, int);
    BOOL (MFC_THISCALL *handle_set_focus)(MfcControlContainer *);
    BOOL (MFC_THISCALL *handle_windowless_message)(MfcControlContainer *, UINT, WPARAM, LPARAM, LRESULT *);
    BOOL (MFC_THISCALL *on_paint)(MfcControlContainer *, MfcDC *);
    BOOL (MFC_THISCALL *fill_list_sites_or_windows)(MfcControlContainer *, MfcOccDialogInfo *);
} MfcOleContainerVtable;

_Static_assert(sizeof(MfcOleContainerVtable) == 42 * 4 &&
               offsetof(MfcOleContainerVtable, get_ambient_property) == offsetof(MfcControlContainerVtable, get_ambient_property) &&
               offsetof(MfcOleContainerVtable, on_paint) == offsetof(MfcControlContainerVtable, on_paint) &&
               offsetof(MfcOleContainerVtable, handle_set_focus) == offsetof(MfcControlContainerVtable, handle_set_focus),
               "x86 COleControlContainer vtable");

// COccManager 的完整虛擬表；第 0 槽是 CNoTrackObject 的刪除解構函式。
typedef struct MfcOccManagerMethods {
    void *(MFC_THISCALL *destroy)(MfcOccManager *, UINT);
    BOOL (MFC_THISCALL *on_event)(MfcOccManager *, MfcCommandTarget *, UINT, MfcEvent *, MfcCommandHandlerInfo *);
    MfcControlContainer *(MFC_THISCALL *create_container)(MfcOccManager *, MfcWindow *);
    MfcOleControlSite *(MFC_THISCALL *create_site_info)(MfcOccManager *, MfcControlContainer *,
                                                       const MfcControlCreationInfo *);
    MfcOleControlSite *(MFC_THISCALL *create_site)(MfcOccManager *, MfcControlContainer *);
    const DLGTEMPLATE *(MFC_THISCALL *pre_create_dialog)(MfcOccManager *, MfcOccDialogInfo *, const DLGTEMPLATE *);
    void (MFC_THISCALL *post_create_dialog)(MfcOccManager *, MfcOccDialogInfo *);
    DLGTEMPLATE *(MFC_THISCALL *split_dialog_template)(MfcOccManager *, const DLGTEMPLATE *, DLGITEMTEMPLATE **);
    BOOL (MFC_THISCALL *create_dialog_controls_data)(MfcOccManager *, MfcWindow *, void *, MfcOccDialogInfo *);
    BOOL (MFC_THISCALL *create_dialog_controls)(MfcOccManager *, MfcWindow *, LPCWSTR, MfcOccDialogInfo *);
    BOOL (MFC_THISCALL *is_dialog_message)(MfcOccManager *, MfcWindow *, MSG *);
} MfcOccManagerMethods;

_Static_assert(sizeof(MfcOccManagerMethods) == sizeof(MfcOccManagerVtable) &&
               offsetof(MfcOccManagerMethods, pre_create_dialog) == offsetof(MfcOccManagerVtable, pre_create_dialog) &&
               offsetof(MfcOccManagerMethods, is_dialog_message) == offsetof(MfcOccManagerVtable, is_dialog_message),
               "x86 COccManager vtable");

static const MfcOleControlSiteVtable *site_methods(const MfcOleControlSite *site) {
    return (const MfcOleControlSiteVtable *)site->target.vtable;
}

static const MfcOleContainerVtable *container_methods(const MfcControlContainer *container) {
    return (const MfcOleContainerVtable *)(const void *)container->vtable;
}

static const MfcOccManagerMethods *occ_methods(const MfcOccManager *occ) {
    return (const MfcOccManagerMethods *)(const void *)occ->vtable;
}

static MfcMap *container_site_map(MfcControlContainer *container) { return (MfcMap *)(void *)container->site_map; }
static MfcList *container_list(const MfcControlContainer *container) {
    return (MfcList *)(void *)container->sites_or_windows;
}
static MfcCommandTarget *container_target(MfcControlContainer *container) { return (MfcCommandTarget *)(void *)container; }
static HWND container_handle(const MfcControlContainer *container) {
    return container && container->window ? container->window->handle : NULL;
}
static MfcOleControlSite *window_site(const MfcWindow *window) {
    return window ? (MfcOleControlSite *)(void *)window->control_site : NULL;
}

// 環境屬性先問容器視窗的 OnAmbientProperty（可覆寫）；未提供該槽的視窗類別直接向容器查詢。
static BOOL occ_window_ambient(MfcWindow *window, MfcOleControlSite *site, DISPID id, VARIANT *value) {
    if (window->vtable->on_ambient_property)
        return window->vtable->on_ambient_property(window, (MfcControlSite *)(void *)site, id, value);
    MfcControlContainer *container = window->control_container;
    return container && container_methods(container)->get_ambient_property(container, site, id, value);
}

// 站台與客體 COM 介面呼叫：IQuickActivate／IOleInPlaceObjectWindowless 依標頭定義，其餘以介面巨集呼叫。
static void occ_release(void *slot) { ole_release(slot); }

static HRESULT occ_query(IUnknown *unknown, REFIID id, void **out) {
    *out = NULL;
    return unknown ? unknown->lpVtbl->QueryInterface(unknown, id, out) : E_NOINTERFACE;
}

// HIMETRIC 與裝置像素的換算（MM_TEXT 裝置內容，依每英吋像素）。
static void occ_himetric_to_pixels(HDC dc, SIZE *size) {
    size->cx = MulDiv(size->cx, GetDeviceCaps(dc, LOGPIXELSX), 2540);
    size->cy = MulDiv(size->cy, GetDeviceCaps(dc, LOGPIXELSY), 2540);
}

static void occ_pixels_to_himetric(HDC dc, SIZE *size) {
    size->cx = MulDiv(size->cx, 2540, GetDeviceCaps(dc, LOGPIXELSX));
    size->cy = MulDiv(size->cy, 2540, GetDeviceCaps(dc, LOGPIXELSY));
}

// ---- COleControlSiteOrWnd ----

MfcControlSiteOrWnd *MFC_THISCALL MfcControlSiteOrWndConstruct(MfcControlSiteOrWnd *entry) {
    entry->window = NULL;
    entry->site = NULL;
    entry->auto_radio = FALSE;
    return entry;
}

MfcControlSiteOrWnd *MFC_THISCALL MfcControlSiteOrWndConstructSite(MfcControlSiteOrWnd *entry, MfcOleControlSite *site) {
    entry->window = NULL;
    entry->site = site;
    entry->auto_radio = FALSE;
    return entry;
}

MfcControlSiteOrWnd *MFC_THISCALL MfcControlSiteOrWndConstructWindow(MfcControlSiteOrWnd *entry, HWND window,
                                                                    BOOL auto_radio) {
    entry->window = window;
    entry->site = NULL;
    entry->auto_radio = auto_radio;
    return entry;
}

// 項目擁有站台：解構時以刪除解構函式釋放（站台的衍生類別可覆寫）。
void MFC_THISCALL MfcControlSiteOrWndDestruct(MfcControlSiteOrWnd *entry) {
    MfcOleControlSite *site = entry->site;
    entry->site = NULL;
    delete_cobject(site);
}

DWORD MFC_THISCALL MfcControlSiteOrWndGetStyle(const MfcControlSiteOrWnd *entry) {
    return entry->site ? site_methods(entry->site)->get_style(entry->site)
                       : (DWORD)GetWindowLongW(entry->window, GWL_STYLE);
}

static MfcControlSiteOrWnd *site_or_wnd_new(HWND window, MfcOleControlSite *site, BOOL auto_radio) {
    MfcControlSiteOrWnd *entry = mfc_allocate(sizeof(*entry));
    entry->window = window;
    entry->site = site;
    entry->auto_radio = auto_radio;
    return entry;
}

static void site_or_wnd_delete(MfcControlSiteOrWnd *entry) {
    if (!entry)
        return;
    MfcControlSiteOrWndDestruct(entry);
    MfcOperatorDelete(entry);
}

static HWND site_or_wnd_handle(const MfcControlSiteOrWnd *entry) {
    return entry->site ? entry->site->window : entry->window;
}

// ---- CControlCreationInfo ----

MfcControlCreationInfo *MFC_THISCALL MfcControlCreationInfoConstruct(MfcControlCreationInfo *info) {
    info->handle_kind = occ_handle_kind_none;
    info->handle = 0;
    memset(&info->clsid, 0, sizeof(info->clsid));
    return info;
}

BOOL MFC_THISCALL MfcControlCreationInfoIsManaged(const MfcControlCreationInfo *info) {
    return info->handle_kind != occ_handle_kind_none;
}

// ---- CControlSiteFactoryMgr、IControlSiteFactory ----

// IControlSiteFactory：第 0 槽解構、第 1 槽 CreateSite、第 2 槽 GetLicenseKey。
typedef struct MfcControlSiteFactory MfcControlSiteFactory;
typedef struct MfcControlSiteFactoryVtable {
    void *(MFC_THISCALL *destroy)(MfcControlSiteFactory *, UINT);
    MfcOleControlSite *(MFC_THISCALL *create_site)(MfcControlSiteFactory *, MfcControlContainer *,
                                                  const MfcControlCreationInfo *);
    BOOL (MFC_THISCALL *get_license_key)(MfcControlSiteFactory *, DWORD, BSTR *);
} MfcControlSiteFactoryVtable;
struct MfcControlSiteFactory {
    const MfcControlSiteFactoryVtable *vtable;
};

typedef struct MfcControlSiteFactoryManager {
    const void *vtable;
    MfcList factories;
    MfcControlSiteFactory *default_factory;
} MfcControlSiteFactoryManager;

_Static_assert(sizeof(MfcControlSiteFactoryManager) == 0x24 &&
               offsetof(MfcControlSiteFactoryManager, default_factory) == 0x20, "x86 CControlSiteFactoryMgr");

MfcOleControlSite *MFC_THISCALL MfcOleControlSiteConstruct(MfcOleControlSite *site, MfcControlContainer *container);

// 預設工廠只建立原生 COleControlSite；受控控制項由另行登錄的工廠承接。
static MfcOleControlSite *MFC_THISCALL default_site_factory_create(MfcControlSiteFactory *factory,
                                                                    MfcControlContainer *container,
                                                                    const MfcControlCreationInfo *info) {
    (void)factory;
    if (!info || MfcControlCreationInfoIsManaged(info))
        return NULL;
    return MfcOleControlSiteConstruct(mfc_allocate(sizeof(MfcOleControlSite)), container);
}

static BOOL MFC_THISCALL default_site_factory_license(MfcControlSiteFactory *factory, DWORD reserved, BSTR *key) {
    (void)factory, (void)reserved;
    if (key)
        *key = NULL;
    return FALSE;
}

static void *MFC_THISCALL default_site_factory_destroy(MfcControlSiteFactory *factory, UINT flags) {
    (void)flags;
    return factory;
}

static const MfcControlSiteFactoryVtable default_site_factory_vtable = {
    default_site_factory_destroy, default_site_factory_create, default_site_factory_license};

// 預設工廠沒有狀態，所有管理者共用同一個常駐物件（解構函式因此不釋放它）。
static MfcControlSiteFactory default_site_factory = {&default_site_factory_vtable};

void MFC_THISCALL MfcControlSiteFactoryManagerDestruct(MfcControlSiteFactoryManager *manager);

static void *MFC_THISCALL site_factory_manager_delete(MfcControlSiteFactoryManager *manager, UINT flags) {
    return object_delete(manager, flags, (MfcObjectDestructor)MfcControlSiteFactoryManagerDestruct, sizeof(*manager));
}

static const void *const site_factory_manager_vtable[1] = {site_factory_manager_delete};

BOOL MFC_THISCALL MfcControlSiteFactoryManagerRegister(MfcControlSiteFactoryManager *manager,
                                                       MfcControlSiteFactory *factory);

MfcControlSiteFactoryManager *MFC_THISCALL MfcControlSiteFactoryManagerConstruct(MfcControlSiteFactoryManager *manager) {
    manager->vtable = site_factory_manager_vtable;
    MfcPtrListConstruct(&manager->factories, 10);
    manager->default_factory = &default_site_factory;
    MfcControlSiteFactoryManagerRegister(manager, manager->default_factory);
    return manager;
}

void MFC_THISCALL MfcControlSiteFactoryManagerDestruct(MfcControlSiteFactoryManager *manager) {
    manager->vtable = site_factory_manager_vtable;
    MfcObListRemoveAll(&manager->factories);
    manager->default_factory = NULL;
}

// 依登錄順序排在清單尾端：預設工廠（只接原生控制項）永遠最先詢問，其後是各自登錄的工廠；重複登錄不再加入。
BOOL MFC_THISCALL MfcControlSiteFactoryManagerRegister(MfcControlSiteFactoryManager *manager,
                                                       MfcControlSiteFactory *factory) {
    MFC_ENSURE(factory);
    if (MfcObListFind(&manager->factories, factory, NULL))
        return FALSE;
    MfcObListAddTail(&manager->factories, factory);
    return TRUE;
}

BOOL MFC_THISCALL MfcControlSiteFactoryManagerUnregister(MfcControlSiteFactoryManager *manager,
                                                         MfcControlSiteFactory *factory) {
    MFC_ENSURE(factory);
    const POSITION position = MfcObListFind(&manager->factories, factory, NULL);
    if (!position)
        return FALSE;
    MfcObListRemoveAt(&manager->factories, position);
    return TRUE;
}

MfcOleControlSite *MFC_THISCALL MfcControlSiteFactoryManagerCreateSite(MfcControlSiteFactoryManager *manager,
                                                                      MfcControlContainer *container,
                                                                      const MfcControlCreationInfo *info) {
    for (MfcListNode *node = manager->factories.head; node; node = node->next) {
        MfcControlSiteFactory *factory = node->data;
        MfcOleControlSite *site = factory->vtable->create_site(factory, container, info);
        if (site)
            return site;
    }
    return NULL;
}

// 行程內唯一的工廠管理者，第一次使用時建立。
static MfcControlSiteFactoryManager occ_factory_manager;
static LONG occ_factory_manager_state;

static MfcControlSiteFactoryManager *site_factory_manager(void) {
    if (InterlockedCompareExchange(&occ_factory_manager_state, 1, 0) == 0) {
        MfcControlSiteFactoryManagerConstruct(&occ_factory_manager);
        InterlockedExchange(&occ_factory_manager_state, 2);
    }
    while (occ_factory_manager_state != 2)
        Sleep(0);
    return &occ_factory_manager;
}

BOOL WINAPI AfxRegisterSiteFactory(MfcControlSiteFactory *factory) {
    return MfcControlSiteFactoryManagerRegister(site_factory_manager(), factory);
}

BOOL WINAPI AfxUnregisterSiteFactory(MfcControlSiteFactory *factory) {
    return MfcControlSiteFactoryManagerUnregister(site_factory_manager(), factory);
}

// ---- CEnumUnknown ----

// IEnumUnknown：元素是介面指標；原始列舉器持有每個元素一份參考，取出時再為呼叫端各加一份。
static const MfcEnumArrayVtable enum_unknown_vtable;

MfcEnumArray *MFC_THISCALL MfcEnumUnknownConstruct(MfcEnumArray *array, IUnknown **elements, UINT count,
                                                   BOOL need_free) {
    MfcEnumArrayConstruct(array, sizeof(IUnknown *), elements, count, need_free);
    array->target.vtable = &enum_unknown_vtable.target;
    return array;
}

// 複製品共用原始陣列並鎖住原始列舉器，不重複釋放元素。
void MFC_THISCALL MfcEnumUnknownDestruct(MfcEnumArray *array) {
    array->target.vtable = &enum_unknown_vtable.target;
    if (!array->cloned_from) {
        IUnknown **items = (IUnknown **)(void *)array->elements;
        for (UINT index = 0; items && index < array->count; ++index)
            if (items[index])
                items[index]->lpVtbl->Release(items[index]);
    }
    MfcEnumArrayDestruct(array);
}

static void *MFC_THISCALL enum_unknown_delete(MfcEnumArray *array, UINT flags) {
    return object_delete(array, flags, (MfcObjectDestructor)MfcEnumUnknownDestruct, sizeof(MfcEnumArray));
}

// 元素的第一個欄位是介面指標（IUnknown*、IConnectionPoint* 或 CONNECTDATA::pUnk），交出前加一份參考；
// 連線點與連線列舉器共用這個語義。
BOOL MFC_THISCALL MfcEnumUnknownOnNext(MfcEnumArray *array, void *out) {
    if (!MfcEnumArrayOnNext(array, out))
        return FALSE;
    IUnknown *unknown = *(IUnknown **)out;
    if (unknown)
        unknown->lpVtbl->AddRef(unknown);
    return TRUE;
}

// 複製品仍是 CEnumUnknown，取出時同樣加參考，並保有 IEnumUnknown 的介面對應。
static MfcEnumArray *MFC_THISCALL enum_unknown_clone(MfcEnumArray *array) {
    MfcEnumArray *clone = MfcEnumUnknownConstruct(mfc_allocate(sizeof(MfcEnumArray)),
                                                  (IUnknown **)(void *)array->elements, array->count, FALSE);
    clone->position = array->position;
    return clone;
}

const MfcInterfaceMap *WINAPI MfcEnumUnknownThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{&IID_IEnumUnknown, offsetof(MfcEnumArray, enum_void)},
                                                   {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL enum_unknown_interface_map(const void *object) {
    (void)object;
    return MfcEnumUnknownThisInterfaceMap();
}

static const MfcEnumArrayVtable enum_unknown_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(enum_unknown_delete, enum_unknown_interface_map)},
    .on_next = MfcEnumUnknownOnNext, .on_skip = MfcEnumArrayOnSkip, .on_reset = MfcEnumArrayOnReset,
    .on_clone = enum_unknown_clone,
};

// ---- COleControlSite：建構、解構與事件連線 ----

static const MfcOleControlSiteVtable site_vtable;
static const void *const site_client_part_vtable[9], *const site_in_place_part_vtable[30],
    *const site_control_part_vtable[10], *const site_ambient_part_vtable[7], *const site_property_part_vtable[5],
    *const site_event_part_vtable[7], *const site_bound_part_vtable[4], *const site_db_events_part_vtable[10],
    *const site_rowset_part_vtable[6];

static void site_delete_data_source(MfcOleControlSite *site);
static void site_unbind_all(MfcOleControlSite *site);
static void site_release_default_binding(MfcOleControlSite *site);

MfcOleControlSite *MFC_THISCALL MfcOleControlSiteConstruct(MfcOleControlSite *site, MfcControlContainer *container) {
    MfcCommandTargetInit(&site->target);
    site->target.vtable = &site_vtable.target;
    site->container = container;
    site->window = NULL;
    site->control_window = NULL;
    site->id = (UINT)-1;
    SetRectEmpty(&site->rect);
    memset(&site->event_iid, 0, sizeof(site->event_iid));
    site->object = NULL;
    site->in_place_object = NULL;
    site->active_object = NULL;
    site->windowless_object = NULL;
    site->event_cookie = site->property_cookie = 0;
    site->style_mask = site->style = site->misc_status = 0;
    site->windowless = FALSE;
    memset(&site->control_info, 0, sizeof(site->control_info));
    site->control_info.cb = sizeof(site->control_info);
    site->ignore_notify = FALSE;
    site->db_events_cookie = 0;
    site->data_source = NULL;
    site->bindings = NULL;
    site->dsc_site = NULL;
    site->default_dispid = 0;
    site->data_type = VT_EMPTY;
    MfcStringInit(&site->data_field);
    site->dirty = FALSE;
    AfxVariantInit(&site->value);
    site->driver.dispatch = NULL;
    site->driver.auto_release = TRUE;
    site->dc = NULL;
    site->client_site_part = site_client_part_vtable;
    site->in_place_site_part = site_in_place_part_vtable;
    site->control_site_part = site_control_part_vtable;
    site->ambient_part = site_ambient_part_vtable;
    site->property_sink_part = site_property_part_vtable;
    site->event_sink_part = site_event_part_vtable;
    site->bound_site_part = site_bound_part_vtable;
    site->db_events_part = site_db_events_part_vtable;
    site->rowset_part = site_rowset_part_vtable;
    return site;
}

DWORD MFC_THISCALL MfcOleControlSiteConnectSink(MfcOleControlSite *site, REFIID iid, IUnknown *sink) {
    IConnectionPointContainer *points = NULL;
    if (!site->object ||
        FAILED(occ_query((IUnknown *)site->object, &IID_IConnectionPointContainer, (void **)&points)) || !points)
        return 0;
    DWORD cookie = 0;
    IConnectionPoint *point = NULL;
    if (SUCCEEDED(points->lpVtbl->FindConnectionPoint(points, iid, &point)) && point) {
        if (FAILED(point->lpVtbl->Advise(point, sink, &cookie)))
            cookie = 0;
        point->lpVtbl->Release(point);
    }
    points->lpVtbl->Release(points);
    return cookie;
}

void MFC_THISCALL MfcOleControlSiteDisconnectSink(MfcOleControlSite *site, REFIID iid, DWORD cookie) {
    IConnectionPointContainer *points = NULL;
    if (!cookie || !site->object ||
        FAILED(occ_query((IUnknown *)site->object, &IID_IConnectionPointContainer, (void **)&points)) || !points)
        return;
    IConnectionPoint *point = NULL;
    if (SUCCEEDED(points->lpVtbl->FindConnectionPoint(points, iid, &point)) && point) {
        point->lpVtbl->Unadvise(point, cookie);
        point->lpVtbl->Release(point);
    }
    points->lpVtbl->Release(points);
}

// 控制項的預設事件介面：先問 IProvideClassInfo2，再從類別型別資訊找「預設、來源、非受限」的實作介面。
BOOL MFC_THISCALL MfcOleControlSiteGetEventIID(MfcOleControlSite *site, GUID *iid) {
    memset(iid, 0, sizeof(*iid));
    IUnknown *object = (IUnknown *)site->object;
    if (!object)
        return FALSE;
    IProvideClassInfo2 *info2 = NULL;
    if (SUCCEEDED(occ_query(object, &IID_IProvideClassInfo2, (void **)&info2)) && info2) {
        if (FAILED(info2->lpVtbl->GetGUID(info2, GUIDKIND_DEFAULT_SOURCE_DISP_IID, iid)))
            memset(iid, 0, sizeof(*iid));
        info2->lpVtbl->Release(info2);
        if (!IsEqualGUID(iid, &GUID_NULL))
            return TRUE;
    }
    IProvideClassInfo *info = NULL;
    if (FAILED(occ_query(object, &IID_IProvideClassInfo, (void **)&info)) || !info)
        return FALSE;
    ITypeInfo *type = NULL;
    if (SUCCEEDED(info->lpVtbl->GetClassInfo(info, &type)) && type) {
        TYPEATTR *attributes = NULL;
        if (SUCCEEDED(type->lpVtbl->GetTypeAttr(type, &attributes)) && attributes) {
            for (UINT index = 0; index < attributes->cImplTypes && IsEqualGUID(iid, &GUID_NULL); ++index) {
                INT flags = 0;
                HREFTYPE reference = 0;
                ITypeInfo *source = NULL;
                if (FAILED(type->lpVtbl->GetImplTypeFlags(type, index, &flags)) ||
                    (flags & (IMPLTYPEFLAG_FDEFAULT | IMPLTYPEFLAG_FSOURCE | IMPLTYPEFLAG_FRESTRICTED)) !=
                        (IMPLTYPEFLAG_FDEFAULT | IMPLTYPEFLAG_FSOURCE) ||
                    FAILED(type->lpVtbl->GetRefTypeOfImplType(type, index, &reference)) ||
                    FAILED(type->lpVtbl->GetRefTypeInfo(type, reference, &source)) || !source)
                    continue;
                TYPEATTR *source_attributes = NULL;
                if (SUCCEEDED(source->lpVtbl->GetTypeAttr(source, &source_attributes)) && source_attributes) {
                    *iid = source_attributes->guid;
                    source->lpVtbl->ReleaseTypeAttr(source, source_attributes);
                }
                source->lpVtbl->Release(source);
            }
            type->lpVtbl->ReleaseTypeAttr(type, attributes);
        }
        type->lpVtbl->Release(type);
    }
    info->lpVtbl->Release(info);
    return !IsEqualGUID(iid, &GUID_NULL);
}

static IOleControl *site_ole_control(MfcOleControlSite *site) {
    IOleControl *control = NULL;
    if (FAILED(occ_query((IUnknown *)site->object, &IID_IOleControl, (void **)&control)))
        control = NULL;
    return control;
}

void MFC_THISCALL MfcOleControlSiteGetControlInfo(MfcOleControlSite *site) {
    memset(&site->control_info, 0, sizeof(site->control_info));
    site->control_info.cb = sizeof(site->control_info);
    MFC_ENSURE(site->object);
    IOleControl *control = site_ole_control(site);
    if (control) {
        if (FAILED(control->lpVtbl->GetControlInfo(control, &site->control_info))) {
            memset(&site->control_info, 0, sizeof(site->control_info));
            site->control_info.cb = sizeof(site->control_info);
        }
        control->lpVtbl->Release(control);
    }
}

void MFC_THISCALL MfcOleControlSiteFreezeEvents(MfcOleControlSite *site, BOOL freeze) {
    if (!site->object)
        return;
    IOleControl *control = site_ole_control(site);
    if (control) {
        control->lpVtbl->FreezeEvents(control, freeze);
        control->lpVtbl->Release(control);
    }
}

// 把站台矩形的大小以 HIMETRIC 交給控制項，再依控制項接受的實際大小調整矩形。
BOOL MFC_THISCALL MfcOleControlSiteSetExtent(MfcOleControlSite *site) {
    SIZE size = {site->rect.right - site->rect.left, site->rect.bottom - site->rect.top};
    const HDC screen = GetDC(NULL);
    occ_pixels_to_himetric(screen, &size);
    if (!site->object) {
        ReleaseDC(NULL, screen);
        AfxThrowInvalidArgException();
    }
    const HRESULT result = site->object->lpVtbl->SetExtent(site->object, DVASPECT_CONTENT, &size);
    if (SUCCEEDED(result) && SUCCEEDED(site->object->lpVtbl->GetExtent(site->object, DVASPECT_CONTENT, &size))) {
        occ_himetric_to_pixels(screen, &size);
        site->rect.right = site->rect.left + size.cx;
        site->rect.bottom = site->rect.top + size.cy;
    }
    ReleaseDC(NULL, screen);
    return SUCCEEDED(result);
}

// 事件與通知先給控制項的 CWnd 代理（CN_EVENT），未處理再交給容器視窗的事件接收對應。
BOOL MFC_THISCALL MfcOleControlSiteOnEvent(MfcOleControlSite *site, MfcEvent *event) {
    MfcWindow *control = site->control_window;
    if (control && control->vtable->on_command_message(control, site->id, occ_cn_event, event, NULL))
        return TRUE;
    MfcWindow *window = site->container ? site->container->window : NULL;
    MFC_ENSURE(window);
    return window->vtable->on_command_message(window, site->id, occ_cn_event, event, NULL);
}

// 控制項就地啟用後取得它的視窗，讓 CWnd 代理以永久對應指向該視窗；無視窗控制項只連結站台。
void MFC_THISCALL MfcOleControlSiteAttachWindow(MfcOleControlSite *site) {
    MFC_ENSURE(site->in_place_object);
    HWND handle = NULL;
    if (FAILED(site->in_place_object->lpVtbl->GetWindow(site->in_place_object, &handle)) || handle == site->window)
        return;
    site->window = handle;
    MfcWindow *control = site->control_window;
    if (!control)
        return;
    if (handle) {
        if (control->handle && control->handle != handle && MfcWindowFromHandlePermanent(control->handle) == control)
            MfcWindowDetach(control);
        if (MfcWindowFromHandlePermanent(handle) != control) {
            control->handle = NULL;
            if (!MfcWindowAttach(control, handle))
                control->handle = handle;
        }
    }
    control->control_site = (MfcControlSite *)site;
}

void MFC_THISCALL MfcOleControlSiteDetachWindow(MfcOleControlSite *site) {
    site->window = NULL;
    MfcWindow *control = site->control_window;
    if (!control)
        return;
    if (control->handle) {
        WNDPROC *super = control->vtable->super_proc_slot ? control->vtable->super_proc_slot(control) : NULL;
        if (IsWindow(control->handle) && super && *super)
            MfcWindowUnsubclass(control);
        MfcWindowDetach(control);
    }
    control->control_site = NULL;
}

void MFC_THISCALL MfcOleControlSiteDestruct(MfcOleControlSite *site) {
    site->target.vtable = &site_vtable.target;
    MfcControlContainer *container = site->container;
    if (container) {
        if (container->capture_site == (MfcControlSite *)site)
            container->capture_site = NULL;
        if (container->ui_active_site == (MfcControlSite *)site)
            container->ui_active_site = NULL;
        if (container->focus_site == (MfcControlSite *)site)
            container->focus_site = NULL;
    }
    site_delete_data_source(site);
    MfcOleControlSiteDetachWindow(site);
    MfcOleControlSiteDisconnectSink(site, &site->event_iid, site->event_cookie);
    MfcOleControlSiteDisconnectSink(site, &IID_IPropertyNotifySink, site->property_cookie);
    MfcOleControlSiteDisconnectSink(site, &occ_iid_notify_db_events, site->db_events_cookie);
    site->event_cookie = site->property_cookie = site->db_events_cookie = 0;
    occ_release(&site->windowless_object);
    if (site->in_place_object) {
        site->in_place_object->lpVtbl->InPlaceDeactivate(site->in_place_object);
        occ_release(&site->in_place_object);
    }
    occ_release(&site->active_object);
    if (site->object) {
        site->object->lpVtbl->SetClientSite(site->object, NULL);
        site->object->lpVtbl->Close(site->object, OLECLOSE_NOSAVE);
        occ_release(&site->object);
    }
    VariantClear(&site->value);
    site_unbind_all(site);
    site_release_default_binding(site);
    if (site->windowless && container) {
        --container->windowless_controls;
        site->windowless = FALSE;
    }
    MfcOleDispatchDriverReleaseDispatch(&site->driver);
    MfcStringDestroy(&site->data_field);
    MfcCommandTargetDestroy(&site->target);
}

static void *MFC_THISCALL site_delete(MfcOleControlSite *site, UINT flags) {
    return object_delete(site, flags, (MfcObjectDestructor)MfcOleControlSiteDestruct, sizeof(MfcOleControlSite));
}

// ---- COleControlSite：建立、載入、啟用與動詞 ----

// 依授權金鑰選擇 IClassFactory 或 IClassFactory2 建立控制項物件。
static HRESULT occ_create_instance(REFCLSID clsid, REFIID iid, void **out, BSTR license) {
    *out = NULL;
    HRESULT result;
    if (SysStringLen(license) == 0) {
        IClassFactory *factory = NULL;
        result = CoGetClassObject(clsid, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER, NULL, &IID_IClassFactory,
                                  (void **)&factory);
        if (SUCCEEDED(result)) {
            result = factory->lpVtbl->CreateInstance(factory, NULL, iid, out);
            factory->lpVtbl->Release(factory);
        }
    } else {
        IClassFactory2 *factory = NULL;
        result = CoGetClassObject(clsid, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER, NULL, &IID_IClassFactory2,
                                  (void **)&factory);
        if (SUCCEEDED(result)) {
            result = factory->lpVtbl->CreateInstanceLic(factory, NULL, NULL, iid, license, out);
            factory->lpVtbl->Release(factory);
        }
    }
    return result;
}

typedef struct OccStreamLoad {
    IPersistStreamInit *persist;
    MfcFile *file;
    HRESULT result;
} OccStreamLoad;

// CArchive 包成 IStream 交給 IPersistStreamInit::Load；封存或檔案例外由呼叫端轉成 HRESULT。
static void occ_stream_load_body(void *context) {
    OccStreamLoad *load = context;
    MfcArchive archive;
    MfcArchiveConstruct(&archive, load->file, 1, 0x1000, NULL);
    MfcArchiveStream stream;
    archive_stream_init(&stream, &archive);
    load->result = load->persist->lpVtbl->Load(load->persist, &stream.stream);
    MfcArchiveDestruct(&archive);
}

static HRESULT occ_load_stream(IPersistStreamInit *persist, MfcFile *file) {
    if (!file)
        return persist->lpVtbl->InitNew(persist);
    OccStreamLoad load = {persist, file, E_FAIL};
    MfcException *exception = mfc_call_guarded(occ_stream_load_body, &load, NULL);
    return exception ? ole_exception_result(exception) : load.result;
}

// 結構化儲存：沒有資料時建立暫存在記憶體的新複合檔；有資料時整份讀入 HGLOBAL 後開啟。
static HRESULT occ_load_storage(IPersistStorage *persist, MfcFile *file) {
    HRESULT result;
    ILockBytes *bytes = NULL;
    IStorage *storage = NULL;
    if (!file) {
        result = CreateILockBytesOnHGlobal(NULL, TRUE, &bytes);
        if (SUCCEEDED(result))
            result = StgCreateDocfileOnILockBytes(bytes, STGM_SHARE_EXCLUSIVE | STGM_CREATE | STGM_READWRITE, 0,
                                                  &storage);
        if (SUCCEEDED(result))
            result = persist->lpVtbl->InitNew(persist, storage);
    } else {
        const ULONGLONG length = file->vtable->get_length(file);
        if (length >= 0xffffffffULL)
            return E_OUTOFMEMORY;
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, length ? (SIZE_T)length : 1);
        void *data = memory ? GlobalLock(memory) : NULL;
        if (!data) {
            if (memory)
                GlobalFree(memory);
            return E_OUTOFMEMORY;
        }
        const UINT read = file->vtable->read(file, data, (UINT)length);
        GlobalUnlock(memory);
        if (read != (UINT)length) {
            GlobalFree(memory);
            return STG_E_READFAULT;
        }
        result = CreateILockBytesOnHGlobal(memory, TRUE, &bytes);
        if (FAILED(result))
            GlobalFree(memory);
        if (SUCCEEDED(result))
            result = StgOpenStorageOnILockBytes(bytes, NULL, STGM_SHARE_EXCLUSIVE | STGM_READWRITE, NULL, 0, &storage);
        if (SUCCEEDED(result))
            result = persist->lpVtbl->Load(persist, storage);
    }
    occ_release(&storage);
    occ_release(&bytes);
    return result;
}

typedef struct OccFileBuffer {
    MfcFile *file;
    void *start, *end;
    UINT count;
} OccFileBuffer;

static void occ_file_buffer_body(void *context) {
    OccFileBuffer *buffer = context;
    MfcFile *file = buffer->file;
    buffer->count = 0;
    if (file->vtable->get_buffer_ptr(file, 3, 0, NULL, NULL))
        buffer->count = file->vtable->get_buffer_ptr(file, 0, (UINT)-1, &buffer->start, &buffer->end);
    else
        buffer->start = NULL;
}

// 能直接取得緩衝區的 CFile（如 CMemFile）先試 IPersistMemory；否則依序試 IPersistStreamInit 與 IPersistStorage。
static HRESULT occ_load_persistence(MfcOleControlSite *site, MfcFile *file, BOOL storage) {
    IUnknown *object = (IUnknown *)site->object;
    if (!storage) {
        IPersistMemory *memory = NULL;
        if (file && SUCCEEDED(occ_query(object, &IID_IPersistMemory, (void **)&memory)) && memory) {
            OccFileBuffer buffer = {file, NULL, NULL, 0};
            MfcException *exception = mfc_call_guarded(occ_file_buffer_body, &buffer, NULL);
            HRESULT result = S_OK;
            if (exception)
                result = ole_exception_result(exception);
            else if (buffer.start)
                result = memory->lpVtbl->Load(memory, buffer.start, buffer.count);
            memory->lpVtbl->Release(memory);
            if (exception || buffer.start)
                return result;
        }
        IPersistStreamInit *stream = NULL;
        if (SUCCEEDED(occ_query(object, &IID_IPersistStreamInit, (void **)&stream)) && stream) {
            const HRESULT result = occ_load_stream(stream, file);
            stream->lpVtbl->Release(stream);
            return result;
        }
    }
    IPersistStorage *persist = NULL;
    if (SUCCEEDED(occ_query(object, &IID_IPersistStorage, (void **)&persist)) && persist) {
        const HRESULT result = occ_load_storage(persist, file);
        persist->lpVtbl->Release(persist);
        return result;
    }
    // 沒有任何持續化介面的控制項不需要初始化資料。
    return S_OK;
}

// 建立（或沿用已建立的）控制項物件、取得事件介面、快速啟用或設定用戶端站台，再載入或初始化持續資料。
// 快速啟用成功時回 S_FALSE（S_QUICKACTIVATED），呼叫端據此略過事件連線。
HRESULT MFC_THISCALL MfcOleControlSiteCreateOrLoad(MfcOleControlSite *site, REFCLSID clsid, MfcFile *file,
                                                   BOOL storage, BSTR license) {
    HRESULT result = S_OK;
    if (!site->object) {
        result = occ_create_instance(clsid, &IID_IOleObject, (void **)&site->object, license);
        if (FAILED(result)) {
            site->object = NULL;
            return result;
        }
    }
    MfcOleControlSiteGetEventIID(site, &site->event_iid);
    const BOOL quick = site_methods(site)->quick_activate(site);
    IOleClientSite *client = (IOleClientSite *)(void *)&site->client_site_part;
    BOOL client_set = quick;
    if (!quick) {
        site->object->lpVtbl->GetMiscStatus(site->object, DVASPECT_CONTENT, &site->misc_status);
        if (site->misc_status & occ_misc_set_client_site_first) {
            result = site->object->lpVtbl->SetClientSite(site->object, client);
            client_set = TRUE;
        }
    }
    if (SUCCEEDED(result))
        result = occ_load_persistence(site, file, storage);
    if (SUCCEEDED(result) && !client_set)
        result = site->object->lpVtbl->SetClientSite(site->object, client);
    if (FAILED(result)) {
        site->object->lpVtbl->Close(site->object, OLECLOSE_NOSAVE);
        occ_release(&site->object);
        return result;
    }
    return quick ? S_FALSE : result;
}

HRESULT MFC_THISCALL MfcOleControlSiteCreateControlCommon(MfcOleControlSite *site, MfcWindow *control, REFCLSID clsid,
                                                          const MfcControlCreationInfo *info, LPCWSTR name,
                                                          DWORD style, const POINT *point, const SIZE *size, UINT id,
                                                          MfcFile *persist, BOOL storage, BSTR license) {
    site->window = NULL;
    if (control) {
        site->control_window = control;
        control->control_site = (MfcControlSite *)site;
    }
    if (!AfxGetThreadState()->need_term && !AfxOleInit())
        return E_FAIL;
    const MfcOleControlSiteVtable *methods = site_methods(site);
    HRESULT result = MfcControlCreationInfoIsManaged(info) ? methods->create_or_load_info(site, info)
                                                            : methods->create_or_load(site, clsid, persist, storage,
                                                                                      license);
    if (FAILED(result))
        return result;
    MFC_ENSURE(site->object && point);
    const HRESULT loaded = result;
    site->id = id;
    SIZE extent;
    if (size) {
        extent = *size;
    } else {
        extent = (SIZE){0, 0};
        site->object->lpVtbl->GetExtent(site->object, DVASPECT_CONTENT, &extent);
        const HDC screen = GetDC(NULL);
        occ_himetric_to_pixels(screen, &extent);
        ReleaseDC(NULL, screen);
    }
    SetRect(&site->rect, point->x, point->y, point->x + extent.cx, point->y + extent.cy);
    site->style_mask = occ_style_mask;
    if (site->misc_status & OLEMISC_ACTSLIKEBUTTON)
        site->style_mask |= BS_DEFPUSHBUTTON;
    if (site->misc_status & OLEMISC_INVISIBLEATRUNTIME)
        style &= ~WS_VISIBLE;
    site->style = style & site->style_mask;
    if (loaded != S_FALSE) {
        site->event_cookie = MfcOleControlSiteConnectSink(site, &site->event_iid,
                                                          (IUnknown *)(void *)&site->event_sink_part);
        site->property_cookie = MfcOleControlSiteConnectSink(site, &IID_IPropertyNotifySink,
                                                             (IUnknown *)(void *)&site->property_sink_part);
    }
    site->db_events_cookie = MfcOleControlSiteConnectSink(site, &occ_iid_notify_db_events,
                                                          (IUnknown *)(void *)&site->db_events_part);
    MfcOleControlSiteSetExtent(site);
    result = site->object->lpVtbl->QueryInterface(site->object, &IID_IOleInPlaceObject,
                                                  (void **)&site->in_place_object);
    if (SUCCEEDED(result)) {
        if (style & WS_VISIBLE) {
            result = methods->do_verb(site, OLEIVERB_INPLACEACTIVATE, NULL);
        } else {
            // 隱藏的控制項先在畫面外啟用再隱藏，最後移回原位，避免啟用時閃現。
            OffsetRect(&site->rect, -occ_offscreen, -occ_offscreen);
            result = methods->do_verb(site, OLEIVERB_INPLACEACTIVATE, NULL);
            if (SUCCEEDED(result))
                result = methods->do_verb(site, OLEIVERB_HIDE, NULL);
            OffsetRect(&site->rect, occ_offscreen, occ_offscreen);
            if (SUCCEEDED(result))
                result = site->in_place_object->lpVtbl->SetObjectRects(site->in_place_object, &site->rect,
                                                                       &site->rect);
        }
    } else {
        site->in_place_object = NULL;
    }
    if (SUCCEEDED(result)) {
        if (site->container)
            site->container->focus_site = (MfcControlSite *)site;
        MfcOleControlSiteGetControlInfo(site);
    } else {
        occ_release(&site->in_place_object);
        MfcOleControlSiteDisconnectSink(site, &site->event_iid, site->event_cookie);
        MfcOleControlSiteDisconnectSink(site, &IID_IPropertyNotifySink, site->property_cookie);
        MfcOleControlSiteDisconnectSink(site, &occ_iid_notify_db_events, site->db_events_cookie);
        site->event_cookie = site->property_cookie = site->db_events_cookie = 0;
        occ_release(&site->object);
        return result;
    }
    MfcOleControlSiteAttachWindow(site);
    if (name)
        methods->set_window_text(site, name);
    methods->modify_style(site, 0, site->style | (style & (WS_DISABLED | WS_BORDER)), 0);
    return result;
}

HRESULT MFC_THISCALL MfcOleControlSiteCreateControlPoint(MfcOleControlSite *site, MfcWindow *control, REFCLSID clsid,
                                                         LPCWSTR name, DWORD style, const POINT *point,
                                                         const SIZE *size, UINT id, MfcFile *persist, BOOL storage,
                                                         BSTR license) {
    MfcControlCreationInfo info;
    MfcControlCreationInfoConstruct(&info);
    info.clsid = *clsid;
    return site_methods(site)->create_control_common(site, control, clsid, &info, name, style, point, size, id,
                                                     persist, storage, license);
}

HRESULT MFC_THISCALL MfcOleControlSiteCreateControlRect(MfcOleControlSite *site, MfcWindow *control, REFCLSID clsid,
                                                        LPCWSTR name, DWORD style, const RECT *rect, UINT id,
                                                        MfcFile *persist, BOOL storage, BSTR license) {
    const POINT point = {rect->left, rect->top};
    const SIZE size = {rect->right - rect->left, rect->bottom - rect->top};
    return site_methods(site)->create_control_point(site, control, clsid, name, style, &point, &size, id, persist,
                                                    storage, license);
}

HRESULT MFC_THISCALL MfcOleControlSiteCreateControlInfo(MfcOleControlSite *site, MfcWindow *control,
                                                        const MfcControlCreationInfo *info, DWORD style,
                                                        const POINT *point, const SIZE *size, UINT id) {
    return site_methods(site)->create_control_common(site, control, &info->clsid, info, NULL, style, point, size,
                                                     id, NULL, FALSE, NULL);
}

// 原生站台只承載 COM 控制項；受控控制項要由另行登錄的站台工廠建立的衍生站台處理。
HRESULT MFC_THISCALL MfcOleControlSiteCreateOrLoadInfo(MfcOleControlSite *site, const MfcControlCreationInfo *info) {
    (void)site, (void)info;
    return E_UNEXPECTED;
}

HRESULT MFC_THISCALL MfcOleControlSiteDoVerb(MfcOleControlSite *site, LONG verb, MSG *message) {
    MfcWindow *window = site->container ? site->container->window : NULL;
    MFC_ENSURE(site->object && window);
    return site->object->lpVtbl->DoVerb(site->object, verb, message,
                                        (IOleClientSite *)(void *)&site->client_site_part, 0, window->handle,
                                        &site->rect);
}

// 移除站台：先拿掉控制代碼對應並隱藏，再從容器清單刪除（清單項目擁有站台）；不在清單中的站台直接刪除。
BOOL MFC_THISCALL MfcOleControlSiteDestroyControl(MfcOleControlSite *site) {
    MfcControlContainer *container = site->container;
    if (site->window && container)
        MfcPointerMapRemoveKey(container_site_map(container), site->window);
    site_methods(site)->show(site, SW_HIDE);
    if (container) {
        MfcList *list = container_list(container);
        for (MfcListNode *node = list->head; node; node = node->next) {
            MfcControlSiteOrWnd *entry = node->data;
            if (entry && entry->site == site) {
                MfcObListRemoveAt(list, (POSITION)node);
                site_or_wnd_delete(entry);
                return TRUE;
            }
        }
    }
    site->target.vtable->destroy(&site->target, 1);
    return TRUE;
}

typedef struct OccAmbientValue {
    DISPID id;
    DWORD flag;
} OccAmbientValue;

// IQuickActivate：一次交出用戶端站台、通知接收器與環境屬性，控制項回報其雜項狀態與已建立的連線。
BOOL MFC_THISCALL MfcOleControlSiteQuickActivate(MfcOleControlSite *site) {
    MFC_ENSURE(site->object);
    IQuickActivate *quick = NULL;
    if (FAILED(occ_query((IUnknown *)site->object, &IID_IQuickActivate, (void **)&quick)) || !quick)
        return FALSE;
    MfcWindow *window = site->container ? site->container->window : NULL;
    if (!window) {
        quick->lpVtbl->Release(quick);
        AfxThrowInvalidArgException();
    }
    static const OccAmbientValue flags[] = {
        {occ_ambient_show_hatching, QACONTAINER_SHOWHATCHING},
        {occ_ambient_show_grab_handles, QACONTAINER_SHOWGRABHANDLES},
        {occ_ambient_user_mode, QACONTAINER_USERMODE},
        {occ_ambient_ui_dead, QACONTAINER_UIDEAD},
        {occ_ambient_supports_mnemonics, QACONTAINER_SUPPORTSMNEMONICS},
        {occ_ambient_display_as_default, QACONTAINER_DISPLAYASDEFAULT},
        {occ_ambient_auto_clip, QACONTAINER_AUTOCLIP},
        {occ_ambient_message_reflect, QACONTAINER_MESSAGEREFLECT},
    };
    QACONTAINER container;
    memset(&container, 0, sizeof(container));
    container.cbSize = sizeof(container);
    container.pClientSite = (IOleClientSite *)(void *)&site->client_site_part;
    container.pPropertyNotifySink = (IPropertyNotifySink *)(void *)&site->property_sink_part;
    container.pUnkEventSink = (IUnknown *)(void *)&site->event_sink_part;
    VARIANT value;
    AfxVariantInit(&value);
    for (size_t index = 0; index < sizeof(flags) / sizeof(flags[0]); ++index) {
        if (occ_window_ambient(window, site, flags[index].id, &value) &&
            V_VT(&value) == VT_BOOL && V_BOOL(&value))
            container.dwAmbientFlags |= flags[index].flag;
        VariantClear(&value);
    }
    if (occ_window_ambient(window, site, occ_ambient_fore_color, &value))
        container.colorFore = V_I4(&value);
    VariantClear(&value);
    if (occ_window_ambient(window, site, occ_ambient_back_color, &value))
        container.colorBack = V_I4(&value);
    VariantClear(&value);
    if (occ_window_ambient(window, site, occ_ambient_appearance, &value))
        container.dwAppearance = V_VT(&value) == VT_I2 ? (DWORD)(LONG)V_I2(&value) : (DWORD)V_I4(&value);
    VariantClear(&value);
    if (occ_window_ambient(window, site, occ_ambient_locale_id, &value))
        container.lcid = V_I4(&value);
    VariantClear(&value);
    if (occ_window_ambient(window, site, occ_ambient_font, &value) &&
        (V_VT(&value) == VT_DISPATCH || V_VT(&value) == VT_UNKNOWN) && V_UNKNOWN(&value) &&
        FAILED(occ_query(V_UNKNOWN(&value), &IID_IFont, (void **)&container.pFont)))
        container.pFont = NULL;
    VariantClear(&value);
    QACONTROL control;
    memset(&control, 0, sizeof(control));
    control.cbSize = sizeof(control);
    const HRESULT result = quick->lpVtbl->QuickActivate(quick, &container, &control);
    if (SUCCEEDED(result)) {
        site->misc_status = control.dwMiscStatus;
        site->event_cookie = control.dwEventCookie;
        site->property_cookie = control.dwPropNotifyCookie;
    }
    quick->lpVtbl->Release(quick);
    occ_release(&container.pFont);
    return SUCCEEDED(result);
}

// ---- COleControlSite：IDispatch 屬性與方法呼叫 ----

void MFC_THISCALL MfcOleControlSiteInvokeHelperV(MfcOleControlSite *site, DISPID id, WORD flags, VARTYPE result_type,
                                                 void *result, const BYTE *params, va_list arguments) {
    if (!site->driver.dispatch && site->object) {
        IDispatch *dispatch = NULL;
        if (SUCCEEDED(occ_query((IUnknown *)site->object, &IID_IDispatch, (void **)&dispatch)) && dispatch) {
            MfcOleDispatchDriverReleaseDispatch(&site->driver);
            site->driver.dispatch = dispatch;
            site->driver.auto_release = TRUE;
        }
    }
    if (site->driver.dispatch)
        MfcOleDispatchDriverInvokeHelperV(&site->driver, id, flags, result_type, result, params, arguments);
}

// VT_BYREF 改成 MFC 的參考參數標記；VT_MFCFORCEPUTREF（0x8000）或 VT_DISPATCH 以 PROPERTYPUTREF 設定。
void MFC_THISCALL MfcOleControlSiteSetPropertyV(MfcOleControlSite *site, DISPID id, VARTYPE type, va_list arguments) {
    VARTYPE kind = type;
    if (kind & VT_BYREF)
        kind = (VARTYPE)((kind & ~VT_BYREF) | 0x40);
    WORD flags;
    if (kind & 0x8000) {
        flags = DISPATCH_PROPERTYPUTREF;
        kind &= (VARTYPE)~0x8000;
    } else {
        flags = kind == VT_DISPATCH ? DISPATCH_PROPERTYPUTREF : DISPATCH_PROPERTYPUT;
    }
    const BYTE params[2] = {(BYTE)kind, 0};
    site_methods(site)->invoke_helper_v(site, id, flags, VT_EMPTY, NULL, params, arguments);
}

void __cdecl MfcOleControlSiteInvokeHelper(MfcOleControlSite *site, DISPID id, WORD flags, VARTYPE result_type,
                                           void *result, const BYTE *params, ...) {
    va_list arguments;
    va_start(arguments, params);
    site_methods(site)->invoke_helper_v(site, id, flags, result_type, result, params, arguments);
    va_end(arguments);
}

void MFC_THISCALL MfcOleControlSiteGetProperty(const MfcOleControlSite *site, DISPID id, VARTYPE type, void *value) {
    MfcOleControlSite *mutable_site = (MfcOleControlSite *)site;
    site_methods(site)->invoke_helper(mutable_site, id, DISPATCH_PROPERTYGET, type, value, NULL);
}

void __cdecl MfcOleControlSiteSetProperty(MfcOleControlSite *site, DISPID id, VARTYPE type, ...) {
    va_list arguments;
    va_start(arguments, type);
    site_methods(site)->set_property_v(site, id, type, arguments);
    va_end(arguments);
}

typedef struct OccPropertyCall {
    MfcOleControlSite *site;
    DISPID id;
    VARTYPE type;
    void *value;
    va_list arguments;
} OccPropertyCall;

static void occ_set_property_body(void *context) {
    OccPropertyCall *call = context;
    site_methods(call->site)->set_property_v(call->site, call->id, call->type, call->arguments);
}

static void occ_get_property_body(void *context) {
    OccPropertyCall *call = context;
    site_methods(call->site)->get_property(call->site, call->id, call->type, call->value);
}

BOOL __cdecl MfcOleControlSiteSafeSetProperty(MfcOleControlSite *site, DISPID id, VARTYPE type, ...) {
    OccPropertyCall call = {.site = site, .id = id, .type = type};
    va_start(call.arguments, type);
    MfcException *exception = mfc_call_guarded(occ_set_property_body, &call, NULL);
    va_end(call.arguments);
    if (exception)
        MfcExceptionDelete(exception);
    return exception == NULL;
}

// 讀取屬性並攔下例外；回傳例外物件讓呼叫端檢查原因（呼叫端負責刪除）。
static MfcException *site_try_get_property(MfcOleControlSite *site, DISPID id, VARTYPE type, void *value) {
    OccPropertyCall call = {.site = site, .id = id, .type = type, .value = value};
    return mfc_call_guarded(occ_get_property_body, &call, NULL);
}

static MfcException *site_try_set_property(MfcOleControlSite *site, DISPID id, VARTYPE type, ...) {
    OccPropertyCall call = {.site = site, .id = id, .type = type};
    va_start(call.arguments, type);
    MfcException *exception = mfc_call_guarded(occ_set_property_body, &call, NULL);
    va_end(call.arguments);
    return exception;
}

static BOOL site_get_property_quiet(MfcOleControlSite *site, DISPID id, VARTYPE type, void *value) {
    MfcException *exception = site_try_get_property(site, id, type, value);
    if (exception)
        MfcExceptionDelete(exception);
    return exception == NULL;
}

static BOOL safe_set_property_bool(MfcOleControlSite *site, DISPID id, VARTYPE type, int value) {
    return site_methods(site)->safe_set_property(site, id, type, value);
}

// ---- COleControlSite：視窗樣式、文字、位置、顯示、啟用與焦點 ----

// 樣式來自站台保存的 WS_GROUP／WS_TABSTOP（及預設按鈕）、視窗本身的可見／停用位元，
// 再以控制項的 Enabled 與 BorderStyle 屬性覆寫 WS_DISABLED 與 WS_BORDER。
DWORD MFC_THISCALL MfcOleControlSiteGetStyle(const MfcOleControlSite *site) {
    MfcOleControlSite *self = (MfcOleControlSite *)site;
    DWORD style = site->style;
    if (!site->windowless)
        style |= (DWORD)GetWindowLongW(site->window, GWL_STYLE) & (WS_VISIBLE | WS_DISABLED);
    BOOL enabled = TRUE;
    if (site_get_property_quiet(self, occ_dispid_enabled, VT_BOOL, &enabled))
        style = enabled ? style & ~WS_DISABLED : style | WS_DISABLED;
    short border = 0;
    if (site_get_property_quiet(self, occ_dispid_border_style, VT_I2, &border) && border == 1)
        style |= WS_BORDER;
    return style;
}

DWORD MFC_THISCALL MfcOleControlSiteGetExStyle(const MfcOleControlSite *site) {
    DWORD style = (DWORD)GetWindowLongW(site->window, GWL_EXSTYLE);
    short appearance = 0;
    if (site_get_property_quiet((MfcOleControlSite *)site, occ_dispid_appearance, VT_I2, &appearance) &&
        appearance == 1)
        style |= WS_EX_CLIENTEDGE;
    return style;
}

// WS_DISABLED／WS_BORDER 先嘗試對應到 Enabled／BorderStyle 屬性；控制項接受時就不再改動視窗樣式位元。
BOOL MFC_THISCALL MfcOleControlSiteModifyStyle(MfcOleControlSite *site, DWORD remove, DWORD add, UINT flags) {
    site->style = ((site->style & ~remove) | add) & site->style_mask;
    if (((remove | add) & WS_DISABLED) &&
        safe_set_property_bool(site, occ_dispid_enabled, VT_BOOL, (int)(~add & WS_DISABLED))) {
        remove &= ~WS_DISABLED;
        add &= ~WS_DISABLED;
    }
    if (((remove | add) & WS_BORDER) &&
        safe_set_property_bool(site, occ_dispid_border_style, VT_I2, (int)(add & WS_BORDER ? 1 : 0))) {
        remove &= ~WS_BORDER;
        add &= ~WS_BORDER;
    }
    return site->window ? MfcWindowModifyStyleHandle(site->window, remove, add, flags) : TRUE;
}

BOOL MFC_THISCALL MfcOleControlSiteModifyStyleEx(MfcOleControlSite *site, DWORD remove, DWORD add, UINT flags) {
    if (((remove | add) & WS_EX_CLIENTEDGE) &&
        safe_set_property_bool(site, occ_dispid_appearance, VT_I2, (int)(add & WS_EX_CLIENTEDGE ? 1 : 0))) {
        remove &= ~WS_EX_CLIENTEDGE;
        add &= ~WS_EX_CLIENTEDGE;
    }
    return site->window ? MfcWindowModifyExStyleHandle(site->window, remove, add, flags) : TRUE;
}

// 視窗文字對應到 Caption，控制項沒有 Caption 時改用 Text。
void MFC_THISCALL MfcOleControlSiteSetWindowText(MfcOleControlSite *site, LPCWSTR text) {
    MFC_ENSURE(text);
    const MfcOleControlSiteVtable *methods = site_methods(site);
    if (!methods->safe_set_property(site, occ_dispid_caption, VT_BSTR, text))
        methods->safe_set_property(site, occ_dispid_text, VT_BSTR, text);
}

void MFC_THISCALL MfcOleControlSiteGetWindowText(const MfcOleControlSite *site, MfcString *text) {
    MfcOleControlSite *self = (MfcOleControlSite *)site;
    if (!site_get_property_quiet(self, occ_dispid_caption, VT_BSTR, text))
        site_get_property_quiet(self, occ_dispid_text, VT_BSTR, text);
}

int MFC_THISCALL MfcOleControlSiteGetDlgCtrlID(const MfcOleControlSite *site) { return (int)site->id; }

int MFC_THISCALL MfcOleControlSiteSetDlgCtrlID(MfcOleControlSite *site, int id) {
    const int previous = (int)site->id;
    site->id = (UINT)id;
    return previous;
}

// 先以新矩形協商大小，控制項接受後以它回報的大小設定物件矩形；協商失敗則還原矩形。
void MFC_THISCALL MfcOleControlSiteMoveWindow(MfcOleControlSite *site, int x, int y, int width, int height) {
    MFC_ENSURE(site->in_place_object && site->object);
    const RECT previous = site->rect;
    SetRect(&site->rect, x, y, x + width, y + height);
    if (MfcOleControlSiteSetExtent(site)) {
        SetRect(&site->rect, x, y, x + (site->rect.right - site->rect.left), y + (site->rect.bottom - site->rect.top));
        site->in_place_object->lpVtbl->SetObjectRects(site->in_place_object, &site->rect, &site->rect);
    } else {
        site->rect = previous;
    }
}

// 隱藏、移動／縮放與顯示由站台轉成動詞與物件矩形，其餘旗標（Z 順序等）交給視窗本身。
BOOL MFC_THISCALL MfcOleControlSiteSetWindowPos(MfcOleControlSite *site, const MfcWindow *after, int x, int y, int cx,
                                                int cy, UINT flags) {
    const MfcOleControlSiteVtable *methods = site_methods(site);
    if (flags & SWP_HIDEWINDOW)
        methods->show(site, SW_HIDE);
    if ((flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE)) {
        const int left = flags & SWP_NOMOVE ? site->rect.left : x;
        const int top = flags & SWP_NOMOVE ? site->rect.top : y;
        const int width = flags & SWP_NOSIZE ? site->rect.right - site->rect.left : cx;
        const int height = flags & SWP_NOSIZE ? site->rect.bottom - site->rect.top : cy;
        methods->move(site, left, top, width, height);
    }
    if (flags & SWP_SHOWWINDOW)
        methods->show(site, SW_SHOW);
    flags = (flags & ~(SWP_HIDEWINDOW | SWP_SHOWWINDOW)) | SWP_NOMOVE | SWP_NOSIZE;
    return SetWindowPos(site->window, after ? after->handle : NULL, x, y, cx, cy, flags);
}

BOOL MFC_THISCALL MfcOleControlSiteShowWindow(MfcOleControlSite *site, int command) {
    const BOOL visible = IsWindowVisible(site->window);
    LONG verb = 0;
    switch (command) {
    case SW_HIDE:
        verb = OLEIVERB_HIDE;
        break;
    case SW_SHOWNORMAL:
    case SW_SHOWNOACTIVATE:
    case SW_SHOW:
        verb = OLEIVERB_SHOW;
        break;
    default:
        break;
    }
    if (verb)
        site_methods(site)->do_verb(site, verb, NULL);
    return visible;
}

BOOL MFC_THISCALL MfcOleControlSiteIsWindowEnabled(const MfcOleControlSite *site) {
    BOOL enabled = site->windowless ? TRUE : IsWindowEnabled(site->window);
    site_get_property_quiet((MfcOleControlSite *)site, occ_dispid_enabled, VT_BOOL, &enabled);
    return enabled;
}

// 回傳先前是否停用；控制項沒有 Enabled 屬性時改用視窗本身。
BOOL MFC_THISCALL MfcOleControlSiteEnableWindow(MfcOleControlSite *site, BOOL enable) {
    BOOL enabled = TRUE;
    MfcException *exception = site_try_get_property(site, occ_dispid_enabled, VT_BOOL, &enabled);
    if (!exception)
        exception = site_try_set_property(site, occ_dispid_enabled, VT_BOOL, enable);
    if (!exception)
        return !enabled;
    BOOL result = TRUE;
    if (MfcObjectIsKindOf(exception, &mfc_class_COleException) &&
        ((MfcOleException *)exception)->result == DISP_E_MEMBERNOTFOUND && !site->windowless)
        result = EnableWindow(site->window, enable);
    MfcExceptionDelete(exception);
    return result;
}

// 不參與 UI 啟用的控制項直接取得焦點；其餘以 OLEIVERB_UIACTIVATE 啟用，成功後成為容器的焦點站台。
MfcWindow *MFC_THISCALL MfcOleControlSiteSetFocusMessage(MfcOleControlSite *site, MSG *message) {
    if ((site->misc_status & OLEMISC_NOUIACTIVATE) && !site->windowless)
        return MfcWindowFromHandle(SetFocus(site->window));
    MfcWindow *previous = MfcWindowFromHandle(GetFocus());
    if (!(site->misc_status & OLEMISC_INVISIBLEATRUNTIME) &&
        SUCCEEDED(site_methods(site)->do_verb(site, OLEIVERB_UIACTIVATE, message)) && site->container)
        site->container->focus_site = (MfcControlSite *)site;
    return previous;
}

MfcWindow *MFC_THISCALL MfcOleControlSiteSetFocus(MfcOleControlSite *site) {
    return site_methods(site)->set_focus_message(site, NULL);
}

// ---- COleControlSite：預設按鈕與助記鍵 ----

BOOL MFC_THISCALL MfcOleControlSiteIsDefaultButton(const MfcOleControlSite *site) {
    return (site->misc_status & OLEMISC_ACTSLIKEBUTTON) && (site->style & BS_DEFPUSHBUTTON);
}

DWORD MFC_THISCALL MfcOleControlSiteGetDefBtnCode(const MfcOleControlSite *site) {
    if (!(site->misc_status & OLEMISC_ACTSLIKEBUTTON))
        return 0;
    return site->style & BS_DEFPUSHBUTTON ? DLGC_DEFPUSHBUTTON : DLGC_UNDEFPUSHBUTTON;
}

// 預設按鈕狀態改變時通知控制項重新讀取 DisplayAsDefault 環境屬性。
void MFC_THISCALL MfcOleControlSiteSetDefaultButton(MfcOleControlSite *site, BOOL is_default) {
    if (!(site->misc_status & OLEMISC_ACTSLIKEBUTTON) || !(site->style & BS_DEFPUSHBUTTON) == !is_default)
        return;
    site->style ^= BS_DEFPUSHBUTTON;
    if (!site->object)
        return;
    IOleControl *control = site_ole_control(site);
    if (control) {
        control->lpVtbl->OnAmbientPropertyChange(control, occ_ambient_display_as_default);
        control->lpVtbl->Release(control);
    }
}

// 比對控制項回報的助記鍵表：Alt 組合只對應 WM_SYSKEYDOWN／WM_SYSCHAR，字元鍵不分大小寫。
BOOL MFC_THISCALL MfcOleControlSiteIsMatchingMnemonic(MfcOleControlSite *site, MSG *message) {
    MFC_ENSURE(message);
    const int count = site->control_info.cAccel;
    if (!count || !site->control_info.hAccel)
        return FALSE;
    ACCEL *table = mfc_allocate((SIZE_T)count * sizeof(ACCEL));
    const int copied = CopyAcceleratorTableW(site->control_info.hAccel, table, count);
    const BOOL alt = message->message == WM_SYSKEYDOWN || message->message == WM_SYSCHAR;
    const BOOL character = message->message == WM_CHAR || message->message == WM_SYSCHAR;
    BOOL matched = FALSE;
    for (int index = 0; index < copied && !matched; ++index) {
        const BYTE modifiers = table[index].fVirt & (FALT | FCONTROL | FSHIFT);
        if (modifiers != (alt ? FALT : 0))
            continue;
        WORD key = table[index].key;
        WPARAM wanted = message->wParam;
        if (!(table[index].fVirt & FVIRTKEY) || character) {
            key = (WORD)(UINT_PTR)CharUpperW((LPWSTR)(UINT_PTR)key);
            wanted = (WPARAM)(UINT_PTR)CharUpperW((LPWSTR)(UINT_PTR)(WORD)wanted);
        }
        matched = key == (WORD)wanted;
    }
    MfcOperatorDelete(table);
    return matched;
}

void MFC_THISCALL MfcOleControlSiteSendMnemonic(MfcOleControlSite *site, MSG *message) {
    if (!(site->misc_status & OLEMISC_NOUIACTIVATE))
        site_methods(site)->set_focus(site);
    MFC_ENSURE(site->object);
    IOleControl *control = site_ole_control(site);
    if (control) {
        control->lpVtbl->OnMnemonic(control, message);
        control->lpVtbl->Release(control);
    }
}

// ---- COleControlSite 的巢狀介面 ----

// 介面方法進入時切到站台建立時的模組狀態（METHOD_PROLOGUE_EX 的語義）。
#define OCC_SITE_ENTER(field)                                                         \
    MfcOleControlSite *site = OLE_OWNER(MfcOleControlSite, part, field);              \
    MfcStateScope scope;                                                              \
    MfcMaintainState(&scope, site->target.module)
#define OCC_SITE_LEAVE() MfcRestoreState(&scope)

OLE_PART_UNKNOWN(site_client, MfcOleControlSite, client_site_part)
OLE_PART_UNKNOWN(site_in_place, MfcOleControlSite, in_place_site_part)
OLE_PART_UNKNOWN(site_control, MfcOleControlSite, control_site_part)
OLE_PART_UNKNOWN(site_ambient, MfcOleControlSite, ambient_part)

static IUnknown *site_container_unknown(MfcOleControlSite *site, REFIID iid) {
    void *out = NULL;
    if (!site->container || FAILED(MfcCommandTargetInternalQuery(container_target(site->container), iid, &out)))
        return NULL;
    return out;
}

// XOleClientSite
HRESULT WINAPI MfcOleControlSiteXOleClientSiteGetContainer(void *part, IOleContainer **container) {
    OCC_SITE_ENTER(client_site_part);
    HRESULT result = E_POINTER;
    if (container) {
        *container = (IOleContainer *)site_container_unknown(site, &IID_IOleContainer);
        result = *container ? S_OK : E_NOINTERFACE;
    }
    OCC_SITE_LEAVE();
    return result;
}

static void occ_attach_window_body(void *context) { MfcOleControlSiteAttachWindow(context); }

// 控制項要求顯示時，把它目前的視窗接到 CWnd 代理。
HRESULT WINAPI MfcOleControlSiteXOleClientSiteShowObject(void *part) {
    OCC_SITE_ENTER(client_site_part);
    HRESULT result = S_OK;
    if (site->in_place_object) {
        MfcException *exception = mfc_call_guarded(occ_attach_window_body, site, NULL);
        if (exception)
            result = ole_exception_result(exception);
    }
    OCC_SITE_LEAVE();
    return result;
}

static const void *const site_client_part_vtable[9] = {
    site_client_query, site_client_add_ref, site_client_release, MfcDefault_const_4_80004001,
    MfcDefault_const_16_80004001, MfcOleControlSiteXOleClientSiteGetContainer,
    MfcOleControlSiteXOleClientSiteShowObject, MfcDefault_zero_8, MfcDefault_const_4_80004001};

// XOleIPSite（IOleInPlaceSiteWindowless 與其基底介面）
HRESULT WINAPI MfcOleControlSiteXOleIPSiteGetWindow(void *part, HWND *window) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = E_POINTER;
    if (window) {
        *window = container_handle(site->container);
        result = *window ? S_OK : E_FAIL;
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteGetWindowContext(void *part, IOleInPlaceFrame **frame,
                                                           IOleInPlaceUIWindow **document, RECT *position,
                                                           RECT *clip, OLEINPLACEFRAMEINFO *info) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = E_POINTER;
    if (frame && document && position && clip && info) {
        *document = NULL;
        *frame = (IOleInPlaceFrame *)site_container_unknown(site, &IID_IOleInPlaceFrame);
        if (!*frame) {
            result = E_FAIL;
        } else {
            const HWND handle = container_handle(site->container);
            *position = site->rect;
            GetClientRect(handle, clip);
            info->fMDIApp = FALSE;
            info->hwndFrame = handle;
            info->haccel = NULL;
            info->cAccelEntries = 0;
            result = S_OK;
        }
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteOnUIActivate(void *part) {
    OCC_SITE_ENTER(in_place_site_part);
    MfcControlContainer *container = site->container;
    if (container)
        container_methods(container)->on_ui_activate(container, site);
    OCC_SITE_LEAVE();
    return container ? S_OK : E_UNEXPECTED;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteOnUIDeactivate(void *part, BOOL undoable) {
    (void)undoable;
    OCC_SITE_ENTER(in_place_site_part);
    MfcControlContainer *container = site->container;
    if (container)
        container_methods(container)->on_ui_deactivate(container, site);
    OCC_SITE_LEAVE();
    return container ? S_OK : E_UNEXPECTED;
}

// 停用時拆掉 CWnd 代理的視窗連結；無視窗控制項另外交還 IOleInPlaceObjectWindowless 與容器計數。
HRESULT WINAPI MfcOleControlSiteXOleIPSiteOnInPlaceDeactivate(void *part) {
    OCC_SITE_ENTER(in_place_site_part);
    MfcOleControlSiteDetachWindow(site);
    if (site->windowless) {
        occ_release(&site->windowless_object);
        if (site->container)
            --site->container->windowless_controls;
        site->windowless = FALSE;
    }
    OCC_SITE_LEAVE();
    return S_OK;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteDeactivateAndUndo(void *part) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = E_UNEXPECTED;
    if (site->in_place_object)
        result = site->in_place_object->lpVtbl->UIDeactivate(site->in_place_object);
    OCC_SITE_LEAVE();
    return SUCCEEDED(result) ? S_OK : result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteOnPosRectChange(void *part, const RECT *position) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = E_UNEXPECTED;
    const HWND handle = container_handle(site->container);
    if (!position) {
        result = E_POINTER;
    } else if (handle && site->in_place_object) {
        RECT clip;
        site->rect = *position;
        GetClientRect(handle, &clip);
        site->in_place_object->lpVtbl->SetObjectRects(site->in_place_object, &site->rect, &clip);
        result = S_OK;
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteOnInPlaceActivateEx(void *part, BOOL *no_redraw, DWORD flags) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = S_OK;
    if ((flags & ACTIVATE_WINDOWLESS) && !site->windowless) {
        result = occ_query((IUnknown *)site->object, &IID_IOleInPlaceObjectWindowless,
                           (void **)&site->windowless_object);
        if (SUCCEEDED(result) && site->windowless_object) {
            site->windowless = TRUE;
            if (site->container)
                ++site->container->windowless_controls;
        } else {
            site->windowless_object = NULL;
        }
    }
    if (no_redraw)
        *no_redraw = FALSE;
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteOnInPlaceDeactivateEx(void *part, BOOL no_redraw) {
    (void)no_redraw;
    return MfcOleControlSiteXOleIPSiteOnInPlaceDeactivate(part);
}

// 容器隨時都允許無視窗啟用與 UI 啟用要求。
HRESULT WINAPI MfcOleControlSiteXOleIPSiteCanWindowlessActivate(void *part) {
    (void)part;
    return S_OK;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteGetCapture(void *part) {
    OCC_SITE_ENTER(in_place_site_part);
    const BOOL captured = site->container && site->container->capture_site == (MfcControlSite *)site;
    OCC_SITE_LEAVE();
    return captured ? S_OK : S_FALSE;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteSetCapture(void *part, BOOL capture) {
    OCC_SITE_ENTER(in_place_site_part);
    MfcControlContainer *container = site->container;
    HRESULT result = E_UNEXPECTED;
    if (container) {
        if (capture) {
            SetCapture(container_handle(container));
            container->capture_site = (MfcControlSite *)site;
        } else if (container->capture_site == (MfcControlSite *)site) {
            container->capture_site = NULL;
            ReleaseCapture();
        }
        result = S_OK;
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteGetFocus(void *part) {
    OCC_SITE_ENTER(in_place_site_part);
    const BOOL focused = site->container && site->container->focus_site == (MfcControlSite *)site;
    OCC_SITE_LEAVE();
    return focused ? S_OK : S_FALSE;
}

// 無視窗控制項取得焦點：記為焦點站台後讓容器視窗取得鍵盤焦點（容器的 OnSetFocus 因此不轉給第一個子視窗）。
HRESULT WINAPI MfcOleControlSiteXOleIPSiteSetFocus(void *part, BOOL focus) {
    OCC_SITE_ENTER(in_place_site_part);
    MfcControlContainer *container = site->container;
    HRESULT result = E_UNEXPECTED;
    if (container) {
        if (focus) {
            container->focus_site = (MfcControlSite *)site;
            if (container->window)
                MfcWindowSetFocus(container->window);
        } else if (container->focus_site == (MfcControlSite *)site) {
            container->focus_site = NULL;
        }
        result = S_OK;
    }
    OCC_SITE_LEAVE();
    return result;
}

// 交給無視窗控制項的 DC 以站台矩形（及要求的矩形）裁切；需要時先請容器畫背景。
HRESULT WINAPI MfcOleControlSiteXOleIPSiteGetDC(void *part, const RECT *rect, DWORD flags, HDC *out) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = E_POINTER;
    if (out) {
        *out = NULL;
        const HWND handle = container_handle(site->container);
        MfcDC *object = NULL;
        HDC dc = NULL;
        result = E_FAIL;
        if (!site->dc && handle && (object = MfcOperatorNew(sizeof(MfcDC))) && (dc = GetDC(handle))) {
            RECT clip = site->rect;
            if (rect)
                IntersectRect(&clip, rect, &site->rect);
            const HRGN region = CreateRectRgnIndirect(&clip);
            if (region) {
                ExtSelectClipRgn(dc, region, RGN_AND);
                DeleteObject(region);
            }
            if (flags & OLEDC_PAINTBKGND)
                SendMessageW(handle, WM_ERASEBKGND, (WPARAM)dc, 0);
            MfcDCConstruct(object);
            MfcDCAttach(object, dc);
            site->dc = object;
            object = NULL;
            *out = dc;
            result = S_OK;
        }
        MfcOperatorDelete(object);
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteReleaseDC(void *part, HDC dc) {
    OCC_SITE_ENTER(in_place_site_part);
    HRESULT result = E_INVALIDARG;
    MfcDC *object = site->dc;
    if (object && object->handle == dc) {
        site->dc = NULL;
        ReleaseDC(container_handle(site->container), MfcDCDetach(object));
        MfcDCDestruct(object);
        MfcOperatorDelete(object);
        result = S_OK;
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXOleIPSiteInvalidateRect(void *part, const RECT *rect, BOOL erase) {
    OCC_SITE_ENTER(in_place_site_part);
    RECT area = site->rect;
    if (rect)
        IntersectRect(&area, rect, &site->rect);
    const HWND handle = container_handle(site->container);
    if (handle && !IsRectEmpty(&area))
        InvalidateRect(handle, &area, erase);
    OCC_SITE_LEAVE();
    return S_OK;
}

// 區域完全落在站台矩形內時直接失效該區域，否則退為整個站台矩形。
HRESULT WINAPI MfcOleControlSiteXOleIPSiteInvalidateRgn(void *part, HRGN region, BOOL erase) {
    MfcOleControlSite *site = OLE_OWNER(MfcOleControlSite, part, in_place_site_part);
    RECT box, inside;
    const HWND handle = container_handle(site->container);
    if (region && handle && GetRgnBox(region, &box) != ERROR && IntersectRect(&inside, &box, &site->rect) &&
        EqualRect(&inside, &box)) {
        InvalidateRgn(handle, region, erase);
        return S_OK;
    }
    return MfcOleControlSiteXOleIPSiteInvalidateRect(part, NULL, erase);
}

static const void *const site_in_place_part_vtable[30] = {
    site_in_place_query, site_in_place_add_ref, site_in_place_release,
    MfcOleControlSiteXOleIPSiteGetWindow, MfcDefault_const_8_80004001,
    MfcDefault_zero_4, MfcDefault_zero_4, MfcOleControlSiteXOleIPSiteOnUIActivate,
    MfcOleControlSiteXOleIPSiteGetWindowContext, MfcDefault_one_12, MfcOleControlSiteXOleIPSiteOnUIDeactivate,
    MfcOleControlSiteXOleIPSiteOnInPlaceDeactivate, MfcDefault_zero_4, MfcOleControlSiteXOleIPSiteDeactivateAndUndo,
    MfcOleControlSiteXOleIPSiteOnPosRectChange,
    MfcOleControlSiteXOleIPSiteOnInPlaceActivateEx, MfcOleControlSiteXOleIPSiteOnInPlaceDeactivateEx,
    MfcOleControlSiteXOleIPSiteCanWindowlessActivate,
    MfcOleControlSiteXOleIPSiteCanWindowlessActivate, MfcOleControlSiteXOleIPSiteGetCapture,
    MfcOleControlSiteXOleIPSiteSetCapture, MfcOleControlSiteXOleIPSiteGetFocus, MfcOleControlSiteXOleIPSiteSetFocus,
    MfcOleControlSiteXOleIPSiteGetDC, MfcOleControlSiteXOleIPSiteReleaseDC, MfcOleControlSiteXOleIPSiteInvalidateRect,
    MfcOleControlSiteXOleIPSiteInvalidateRgn, MfcDefault_const_20_80004001, MfcDefault_const_8_80004001,
    MfcDefault_const_20_80004001};

// XOleControlSite
HRESULT WINAPI MfcOleControlSiteXOleControlSiteOnControlInfoChanged(void *part) {
    OCC_SITE_ENTER(control_site_part);
    if (site->object)
        MfcOleControlSiteGetControlInfo(site);
    OCC_SITE_LEAVE();
    return S_OK;
}

static HRESULT WINAPI site_control_get_extended(void *part, IDispatch **extended) {
    (void)part;
    if (extended)
        *extended = NULL;
    return E_NOTIMPL;
}

static LONG occ_absolute(LONG value) { return value < 0 ? -value : value; }

// HIMETRIC 與容器像素互換；大小一律取絕對值，位置保留正負號。
HRESULT WINAPI MfcOleControlSiteXOleControlSiteTransformCoords(void *part, POINTL *himetric, POINTF *container,
                                                               DWORD flags) {
    OCC_SITE_ENTER(control_site_part);
    HRESULT result = S_OK;
    if (!himetric || !container) {
        OCC_SITE_LEAVE();
        return E_POINTER;
    }
    const HDC dc = GetDC(site->window);
    if (flags & XFORMCOORDS_HIMETRICTOCONTAINER) {
        SIZE size = {himetric->x, himetric->y};
        occ_himetric_to_pixels(dc, &size);
        if (flags & XFORMCOORDS_SIZE) {
            container->x = (float)occ_absolute(size.cx);
            container->y = (float)occ_absolute(size.cy);
        } else if (flags & XFORMCOORDS_POSITION) {
            container->x = (float)size.cx;
            container->y = (float)size.cy;
        } else {
            result = E_INVALIDARG;
        }
    } else if (flags & XFORMCOORDS_CONTAINERTOHIMETRIC) {
        SIZE size = {(LONG)container->x, (LONG)container->y};
        occ_pixels_to_himetric(dc, &size);
        if (flags & XFORMCOORDS_SIZE) {
            size.cx = occ_absolute(size.cx);
            size.cy = occ_absolute(size.cy);
        }
        himetric->x = size.cx;
        himetric->y = size.cy;
    } else {
        result = E_INVALIDARG;
    }
    ReleaseDC(site->window, dc);
    OCC_SITE_LEAVE();
    return result;
}

static const void *const site_control_part_vtable[10] = {
    site_control_query, site_control_add_ref, site_control_release,
    MfcOleControlSiteXOleControlSiteOnControlInfoChanged, MfcDefault_const_8_80004001, site_control_get_extended,
    MfcOleControlSiteXOleControlSiteTransformCoords, MfcDefault_const_12_80004001, MfcDefault_zero_8,
    MfcDefault_const_4_80004001};

// XAmbientProps：環境屬性由容器視窗的 OnAmbientProperty 決定（預設實作再轉給 COleControlContainer::GetAmbientProp）。
typedef struct OccAmbientCall {
    MfcWindow *window;
    MfcOleControlSite *site;
    DISPID id;
    VARIANT *value;
    BOOL handled;
} OccAmbientCall;

static void occ_ambient_body(void *context) {
    OccAmbientCall *call = context;
    call->handled = occ_window_ambient(call->window, call->site, call->id, call->value);
}

HRESULT WINAPI MfcOleControlSiteXAmbientPropsInvoke(void *part, DISPID id, REFIID iid, LCID locale, WORD flags,
                                                    DISPPARAMS *params, VARIANT *result, EXCEPINFO *exception_info,
                                                    UINT *argument_error) {
    (void)iid, (void)locale, (void)flags, (void)params, (void)exception_info, (void)argument_error;
    OCC_SITE_ENTER(ambient_part);
    HRESULT hr = E_UNEXPECTED;
    MfcWindow *window = site->container ? site->container->window : NULL;
    if (window) {
        VARIANT scratch;
        AfxVariantInit(&scratch);
        OccAmbientCall call = {window, site, id, result ? result : &scratch, FALSE};
        MfcException *exception = mfc_call_guarded(occ_ambient_body, &call, NULL);
        hr = exception ? ole_exception_result(exception) : call.handled ? S_OK : DISP_E_MEMBERNOTFOUND;
        VariantClear(&scratch);
    }
    OCC_SITE_LEAVE();
    return hr;
}

static const void *const site_ambient_part_vtable[7] = {
    site_ambient_query, site_ambient_add_ref, site_ambient_release, MfcDefault_const_8_80004001,
    MfcDefault_const_16_80004001, MfcDefault_const_24_80004001, MfcOleControlSiteXAmbientPropsInvoke};

// 通知接收器不參與站台的參考計數（站台由容器擁有），只回應自己的介面。
static HRESULT occ_sink_query(void *part, REFIID iid, REFIID own, const GUID *extra, void **out) {
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &mfc_iid_unknown) || IsEqualGUID(iid, own) || (extra && IsEqualGUID(iid, extra))) {
        *out = part;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

typedef struct OccEventCall {
    MfcOleControlSite *site;
    MfcEvent *event;
} OccEventCall;

static void occ_event_body(void *context) {
    OccEventCall *call = context;
    MfcOleControlSiteOnEvent(call->site, call->event);
}

// 把事件交給 OnEvent；處理過程擲出的例外轉成 HRESULT 回報給控制項。
static HRESULT site_fire_event(MfcOleControlSite *site, MfcEvent *event) {
    OccEventCall call = {site, event};
    MfcException *exception = mfc_call_guarded(occ_event_body, &call, NULL);
    if (exception)
        event->result = ole_exception_result(exception);
    return event->result;
}

// XPropertyNotifySink
static HRESULT WINAPI site_property_query(void *part, REFIID iid, void **out) {
    return occ_sink_query(part, iid, &IID_IPropertyNotifySink, NULL, out);
}

// 預設繫結屬性改變時重新讀取值並標記為已修改，待資料來源寫回目前列。
static void site_refresh_default_value(MfcOleControlSite *site) {
    VariantClear(&site->value);
    IDispatch *dispatch = NULL;
    if (FAILED(occ_query((IUnknown *)site->object, &IID_IDispatch, (void **)&dispatch)) || !dispatch)
        return;
    DISPPARAMS none = {NULL, NULL, 0, 0};
    EXCEPINFO exception;
    memset(&exception, 0, sizeof(exception));
    if (SUCCEEDED(dispatch->lpVtbl->Invoke(dispatch, site->default_dispid, &IID_NULL, 0, DISPATCH_PROPERTYGET, &none,
                                           &site->value, &exception, NULL)))
        site->dirty = TRUE;
    SysFreeString(exception.bstrSource);
    SysFreeString(exception.bstrDescription);
    SysFreeString(exception.bstrHelpFile);
    dispatch->lpVtbl->Release(dispatch);
}

HRESULT WINAPI MfcOleControlSiteXPropertyNotifySinkOnChanged(void *part, DISPID id) {
    OCC_SITE_ENTER(property_sink_part);
    HRESULT result = S_OK;
    if (!site->ignore_notify) {
        if (!site->data_source) {
            MfcEvent event = {.kind = event_kind_property_changed, .dispid = id, .result = S_OK};
            result = site_fire_event(site, &event);
        }
        if (result == S_OK && site->default_dispid && site->default_dispid == id)
            site_refresh_default_value(site);
    }
    OCC_SITE_LEAVE();
    return result;
}

HRESULT WINAPI MfcOleControlSiteXPropertyNotifySinkOnRequestEdit(void *part, DISPID id) {
    OCC_SITE_ENTER(property_sink_part);
    HRESULT result = S_OK;
    if (!site->ignore_notify && !site->data_source) {
        MfcEvent event = {.kind = event_kind_property_request, .dispid = id, .result = S_OK};
        result = site_fire_event(site, &event);
    }
    OCC_SITE_LEAVE();
    return result;
}

static const void *const site_property_part_vtable[5] = {
    site_property_query, MfcDefault_one_4, MfcDefault_zero_4, MfcOleControlSiteXPropertyNotifySinkOnChanged,
    MfcOleControlSiteXPropertyNotifySinkOnRequestEdit};

// XEventSink：控制項的預設來源介面；事件以 AFX_EVENT 轉給 OnEvent。
static HRESULT WINAPI site_event_query(void *part, REFIID iid, void **out) {
    MfcOleControlSite *site = OLE_OWNER(MfcOleControlSite, part, event_sink_part);
    return occ_sink_query(part, iid, &IID_IDispatch,
                          IsEqualGUID(&site->event_iid, &GUID_NULL) ? NULL : &site->event_iid, out);
}

HRESULT WINAPI MfcOleControlSiteXEventSinkInvoke(void *part, DISPID id, REFIID iid, LCID locale, WORD flags,
                                                 DISPPARAMS *params, VARIANT *result, EXCEPINFO *exception_info,
                                                 UINT *argument_error) {
    (void)iid, (void)locale, (void)flags;
    OCC_SITE_ENTER(event_sink_part);
    MfcEvent event = {.kind = event_kind_event, .dispid = id, .params = params, .exception = exception_info,
                      .argument_error = argument_error, .result = S_OK};
    const HRESULT hr = site_fire_event(site, &event);
    if (result)
        VariantClear(result);
    OCC_SITE_LEAVE();
    return hr;
}

static const void *const site_event_part_vtable[7] = {
    site_event_query, MfcDefault_one_4, MfcDefault_zero_4, MfcDefault_const_8_80004001,
    MfcDefault_const_16_80004001, MfcDefault_const_24_80004001, MfcOleControlSiteXEventSinkInvoke};

const MfcInterfaceMap *WINAPI MfcOleControlSiteThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&IID_IOleClientSite, offsetof(MfcOleControlSite, client_site_part)},
        {&IID_IOleWindow, offsetof(MfcOleControlSite, in_place_site_part)},
        {&IID_IOleInPlaceSite, offsetof(MfcOleControlSite, in_place_site_part)},
        {&IID_IOleInPlaceSiteEx, offsetof(MfcOleControlSite, in_place_site_part)},
        {&IID_IOleInPlaceSiteWindowless, offsetof(MfcOleControlSite, in_place_site_part)},
        {&IID_IOleControlSite, offsetof(MfcOleControlSite, control_site_part)},
        {&IID_IDispatch, offsetof(MfcOleControlSite, ambient_part)},
        {&occ_iid_bound_object_site, offsetof(MfcOleControlSite, bound_site_part)},
        {&occ_iid_notify_db_events, offsetof(MfcOleControlSite, db_events_part)},
        {&occ_iid_rowset_notify, offsetof(MfcOleControlSite, rowset_part)},
        {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL site_interface_map(const void *object) {
    (void)object;
    return MfcOleControlSiteThisInterfaceMap();
}

// ---- CWnd 的控制項屬性存取（OLE 控制項視窗轉給所屬站台，一般視窗不動作） ----

void __cdecl MfcWindowInvokeHelper(MfcWindow *window, DISPID id, WORD flags, VARTYPE type, void *result,
                                   const BYTE *params, ...) {
    MfcOleControlSite *site = window_site(window);
    if (!site)
        return;
    va_list arguments;
    va_start(arguments, params);
    site_methods(site)->invoke_helper_v(site, id, flags, type, result, params, arguments);
    va_end(arguments);
}

void MFC_THISCALL MfcWindowGetProperty(const MfcWindow *window, DISPID id, VARTYPE type, void *value) {
    if (window->control_site)
        MfcWindowInvokeHelper((MfcWindow *)window, id, DISPATCH_PROPERTYGET, type, value, NULL);
}

void __cdecl MfcWindowSetProperty(MfcWindow *window, DISPID id, VARTYPE type, ...) {
    MfcOleControlSite *site = window_site(window);
    if (!site)
        return;
    va_list arguments;
    va_start(arguments, type);
    site_methods(site)->set_property_v(site, id, type, arguments);
    va_end(arguments);
}

// 站台的文字截斷複製到呼叫端緩衝區（保證以 NUL 結尾），回傳實際複製的字元數。
int MFC_THISCALL MfcWindowGetWindowTextBuffer(const MfcWindow *window, LPWSTR text, int count) {
    MfcControlSite *site = window->control_site;
    if (!site)
        return GetWindowTextW(window->handle, text, count);
    MfcString value;
    MfcStringInit(&value);
    site->vtable->get_window_text(site, &value);
    int copied = 0;
    if (text && count > 0) {
        const int length = MfcStringGetLength(&value);
        copied = length < count - 1 ? length : count - 1;
        memcpy(text, value.characters, (size_t)copied * sizeof(WCHAR));
        text[copied] = 0;
    }
    MfcStringDestroy(&value);
    return copied;
}

// 從 start 開始沿兄弟視窗找第一個指定 ID 的子視窗（範本中同 ID 的項目依建立順序對應）。
HWND __cdecl AfxGetDlgItemStartFromHWND(int id, HWND start) {
    HWND window = start;
    while (window && GetDlgCtrlID(window) != id)
        window = GetWindow(window, GW_HWNDNEXT);
    return window;
}

// ---- COleControlContainer：建構、解構與站台清單 ----

static const MfcOleContainerVtable container_vtable;
static const void *const container_frame_part_vtable[15], *const container_ole_part_vtable[6];

static MfcOleControlSite *as_site(MfcControlSite *site) { return (MfcOleControlSite *)(void *)site; }

MfcControlContainer *MFC_THISCALL MfcOleControlContainerConstruct(MfcControlContainer *container, MfcWindow *window) {
    MfcCommandTargetInit(container_target(container));
    container->vtable = (const MfcControlContainerVtable *)(const void *)&container_vtable;
    container->window = window;
    MfcMapPtrToPtrConstruct(container_site_map(container), 10);
    MfcPtrListConstruct(container_list(container), 10);
    container->back_color = container->fore_color = (COLORREF)-1;
    container->font = NULL;
    container->ui_active_site = container->capture_site = container->focus_site = NULL;
    container->windowless_controls = 0;
    container->frame_interfaces[0] = (void *)container_frame_part_vtable;
    container->frame_interfaces[1] = (void *)container_ole_part_vtable;
    return container;
}

// 先刪除未擔任資料來源的站台（資料繫結的消費端會在解構時解除與來源的連結），再刪除其餘項目。
void MFC_THISCALL MfcOleControlContainerDestruct(MfcControlContainer *container) {
    container->vtable = (const MfcControlContainerVtable *)(const void *)&container_vtable;
    MfcList *list = container_list(container);
    for (MfcListNode *node = list->head, *next; node; node = next) {
        next = node->next;
        MfcControlSiteOrWnd *entry = node->data;
        if (entry && entry->site && !entry->site->data_source) {
            MfcObListRemoveAt(list, (POSITION)node);
            site_or_wnd_delete(entry);
        }
    }
    while (list->count)
        site_or_wnd_delete(MfcObListRemoveHead(list));
    MfcScalarMapRemoveAll(container_site_map(container));
    occ_release(&container->font);
    MfcObListDestruct(list);
    MfcScalarMapDestruct(container_site_map(container));
    MfcCommandTargetDestroy(container_target(container));
}

static void *MFC_THISCALL container_delete(MfcControlContainer *container, UINT flags) {
    return object_delete(container, flags, (MfcObjectDestructor)MfcOleControlContainerDestruct,
                         sizeof(MfcControlContainer));
}

// CWnd 與子視窗的站台互相連結：ID 0 依控制代碼查站台，否則依控制項 ID。
void MFC_THISCALL MfcOleControlContainerAttachControlSite(MfcControlContainer *container, MfcWindow *window, UINT id) {
    container_attach_site(container, window, id);
}

MfcOleControlSite *MFC_THISCALL MfcOleControlContainerFindItem(const MfcControlContainer *container, UINT id) {
    for (MfcListNode *node = container_list(container)->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        MFC_ENSURE(entry);
        if (entry->site && site_methods(entry->site)->get_id(entry->site) == (int)id)
            return entry->site;
    }
    return NULL;
}

// 站台由視窗的 CreateControlSite 決定；沒有覆寫時交給 COccManager（站台工廠）建立。
typedef struct OccCreateSiteCall {
    MfcOccManager *occ;
    MfcControlContainer *container;
    const MfcControlCreationInfo *info;
    MfcOleControlSite *site;
} OccCreateSiteCall;

static void occ_create_site_body(void *context) {
    OccCreateSiteCall *call = context;
    call->site = occ_methods(call->occ)->create_site_info(call->occ, call->container, call->info);
}

BOOL MFC_THISCALL MfcOleControlContainerCreateControlCommon(MfcControlContainer *container, MfcWindow *control,
                                                            REFCLSID clsid, const MfcControlCreationInfo *info,
                                                            LPCWSTR name, DWORD style, const POINT *point,
                                                            const SIZE *size, UINT id, MfcFile *persist, BOOL storage,
                                                            BSTR license, MfcOleControlSite **out) {
    MfcWindow *owner = container->window;
    MfcOleControlSite *site = NULL;
    const BOOL allowed = owner->vtable->create_control_site
        ? owner->vtable->create_control_site(owner, container, (MfcControlSite **)&site, id, clsid)
        : TRUE;
    if (allowed && !site) {
        MfcOccManager *occ = AfxGetModuleState()->occ_manager;
        MFC_ENSURE(occ);
        OccCreateSiteCall call = {occ, container, info, NULL};
        MfcException *exception = mfc_call_guarded(occ_create_site_body, &call, NULL);
        if (exception)
            MfcExceptionDelete(exception);
        else
            site = call.site;
    }
    if (!site)
        return FALSE;
    const HRESULT result = MfcControlCreationInfoIsManaged(info)
        ? MfcOleControlSiteCreateControlInfo(site, control, info, style, point, size, id)
        : site_methods(site)->create_control_point(site, control, clsid, name, style, point, size, id, persist,
                                                   storage, license);
    if (FAILED(result)) {
        site->target.vtable->destroy(&site->target, 1);
        return FALSE;
    }
    MfcObListAddTail(container_list(container), site_or_wnd_new(NULL, site, FALSE));
    if (site->window)
        *MfcPointerMapAt(container_site_map(container), site->window) = site;
    if (out)
        *out = site;
    return TRUE;
}

BOOL MFC_THISCALL MfcOleControlContainerCreateControlPoint(MfcControlContainer *container, MfcWindow *control,
                                                           REFCLSID clsid, LPCWSTR name, DWORD style,
                                                           const POINT *point, const SIZE *size, UINT id,
                                                           MfcFile *persist, BOOL storage, BSTR license,
                                                           MfcOleControlSite **out) {
    MfcControlCreationInfo info;
    MfcControlCreationInfoConstruct(&info);
    info.clsid = *clsid;
    return MfcOleControlContainerCreateControlCommon(container, control, clsid, &info, name, style, point, size, id,
                                                     persist, storage, license, out);
}

BOOL MFC_THISCALL MfcOleControlContainerCreateControlRect(MfcControlContainer *container, MfcWindow *control,
                                                          REFCLSID clsid, LPCWSTR name, DWORD style, const RECT *rect,
                                                          UINT id, MfcFile *persist, BOOL storage, BSTR license,
                                                          MfcOleControlSite **out) {
    const POINT point = {rect->left, rect->top};
    const SIZE size = {rect->right - rect->left, rect->bottom - rect->top};
    return MfcOleControlContainerCreateControlPoint(container, control, clsid, name, style, &point, &size, id,
                                                    persist, storage, license, out);
}

BOOL MFC_THISCALL MfcOleControlContainerCreateControlInfo(MfcControlContainer *container, MfcWindow *control,
                                                          const MfcControlCreationInfo *info, DWORD style,
                                                          const POINT *point, const SIZE *size, UINT id) {
    return MfcOleControlContainerCreateControlCommon(container, control, &info->clsid, info, NULL, style, point, size,
                                                     id, NULL, FALSE, NULL, NULL);
}

// 依對話方塊範本的項目順序合併清單：已存在的站台保留位置，其餘有 ID 的項目以實際子視窗插在對應位置。
// 同 ID 的子視窗從上一個項目的下一個兄弟視窗開始找，使重複 ID 依建立順序對應。
BOOL MFC_THISCALL MfcOleControlContainerFillListSitesOrWnds(MfcControlContainer *container, MfcOccDialogInfo *info) {
    if (!info)
        return FALSE;
    MfcList *list = container_list(container);
    const MfcOccItemInfo *items = info->item_info;
    MfcListNode *current = list->head;
    HWND previous = NULL;
    const HWND parent = container_handle(container);
    for (unsigned index = 0; index < info->count; ++index) {
        MfcControlSiteOrWnd *entry = current ? current->data : NULL;
        if (entry && entry->site && entry->site->id == items[index].id) {
            if (entry->site->window)
                previous = entry->site->window;
            current = current->next;
            continue;
        }
        if (!items[index].id)
            continue;
        const HWND start = previous ? GetWindow(previous, GW_HWNDNEXT) : GetWindow(parent, GW_CHILD);
        HWND window = AfxGetDlgItemStartFromHWND((int)items[index].id, start);
        if (!window)
            window = GetDlgItem(parent, (int)items[index].id);
        if (!IsWindow(window))
            continue;
        previous = window;
        MfcControlSiteOrWnd *added = site_or_wnd_new(window, NULL, items[index].auto_radio);
        if (current)
            MfcObListInsertBefore(list, (POSITION)current, added);
        else
            MfcObListAddTail(list, added);
    }
    return TRUE;
}

// ---- COleControlContainer：環境屬性 ----

// 環境字型：以容器視窗的字型（沒有時用系統 GUI 字型）建立 OLE 字型，大小換算成點數（CY 為萬分之一點）。
static void container_create_ole_font(MfcControlContainer *container, HFONT font) {
    occ_release(&container->font);
    if (!font)
        font = GetStockObject(DEFAULT_GUI_FONT);
    if (!font)
        font = GetStockObject(SYSTEM_FONT);
    if (!font)
        return;
    LOGFONTW logical;
    memset(&logical, 0, sizeof(logical));
    GetObjectW(font, sizeof(logical), &logical);
    const HWND window = container_handle(container);
    const HDC dc = GetWindowDC(window);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc)
        ReleaseDC(window, dc);
    FONTDESC description;
    memset(&description, 0, sizeof(description));
    description.cbSizeofstruct = sizeof(description);
    description.lpstrName = logical.lfFaceName;
    description.cySize.int64 = MulDiv(occ_absolute(logical.lfHeight), 720000, dpi > 0 ? dpi : 96);
    description.sWeight = (SHORT)logical.lfWeight;
    description.sCharset = logical.lfCharSet;
    description.fItalic = logical.lfItalic != 0;
    description.fUnderline = logical.lfUnderline != 0;
    description.fStrikethrough = logical.lfStrikeOut != 0;
    if (FAILED(OleCreateFontIndirect(&description, &IID_IFontDisp, &container->font)))
        container->font = NULL;
}

void MFC_THISCALL MfcOleControlContainerCreateOleFont(MfcControlContainer *container, MfcGdiObject *font) {
    container_create_ole_font(container, font ? (HFONT)font->handle : NULL);
}

static BOOL occ_bool_variant(VARIANT *value, BOOL flag) {
    V_VT(value) = VT_BOOL;
    V_BOOL(value) = flag ? VARIANT_TRUE : VARIANT_FALSE;
    return TRUE;
}

static BOOL occ_string_variant(VARIANT *value, const MfcString *text) {
    V_VT(value) = VT_BSTR;
    V_BSTR(value) = SysAllocStringLen(text->characters, (UINT)MfcStringGetLength(text));
    if (!V_BSTR(value))
        AfxThrowMemoryException();
    return TRUE;
}

// 容器回答的環境屬性：執行模式、無格線／把手、立體外觀與助記鍵支援；顏色取自容器視窗的靜態文字配色，
// 字型取自容器視窗；顯示名稱為空，比例單位名稱由應用程式的字串資源提供。
BOOL MFC_THISCALL MfcOleControlContainerGetAmbientProp(MfcControlContainer *container, MfcOleControlSite *site,
                                                       DISPID id, VARIANT *value) {
    switch (id) {
    case occ_ambient_appearance:
        V_VT(value) = VT_I2;
        V_I2(value) = 1;
        return TRUE;
    case occ_ambient_auto_clip:
    case occ_ambient_supports_mnemonics:
    case occ_ambient_user_mode:
    case occ_ambient_message_reflect:
        return occ_bool_variant(value, TRUE);
    case occ_ambient_show_hatching:
    case occ_ambient_show_grab_handles:
    case occ_ambient_ui_dead:
        return occ_bool_variant(value, FALSE);
    case occ_ambient_display_as_default:
        return occ_bool_variant(value, site && MfcOleControlSiteIsDefaultButton(site));
    case occ_ambient_locale_id:
        V_VT(value) = VT_I4;
        V_I4(value) = (LONG)GetThreadLocale();
        return TRUE;
    case occ_ambient_back_color:
    case occ_ambient_fore_color:
        if (container->back_color == (COLORREF)-1) {
            const HWND window = container_handle(container);
            const HDC dc = GetWindowDC(window);
            if (dc) {
                SendMessageW(window, WM_CTLCOLORSTATIC, (WPARAM)dc, (LPARAM)window);
                container->back_color = GetBkColor(dc);
                container->fore_color = GetTextColor(dc);
                ReleaseDC(window, dc);
            }
        }
        V_VT(value) = VT_I4;
        V_I4(value) = (LONG)(id == occ_ambient_back_color ? container->back_color : container->fore_color);
        return TRUE;
    case occ_ambient_font:
        if (!container->font)
            container_create_ole_font(container,
                                      (HFONT)SendMessageW(container_handle(container), WM_GETFONT, 0, 0));
        if (!container->font)
            return FALSE;
        V_VT(value) = VT_DISPATCH;
        ((IUnknown *)container->font)->lpVtbl->AddRef((IUnknown *)container->font);
        V_DISPATCH(value) = container->font;
        return TRUE;
    case occ_ambient_display_name:
    case occ_ambient_scale_units: {
        MfcString text;
        MfcStringInit(&text);
        if (id == occ_ambient_scale_units) {
            const HINSTANCE module = AfxFindStringResourceHandle(occ_scale_units_string);
            if (module)
                MfcStringLoadStringInstanceW(&text, module, occ_scale_units_string);
        }
        const BOOL done = occ_string_variant(value, &text);
        MfcStringDestroy(&text);
        return done;
    }
    default:
        return FALSE;
    }
}

void MFC_THISCALL MfcOleControlContainerBroadcastAmbientPropertyChange(MfcControlContainer *container, DISPID id) {
    for (MfcListNode *node = container_list(container)->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        IOleControl *control = NULL;
        if (entry->site && entry->site->object &&
            SUCCEEDED(occ_query((IUnknown *)entry->site->object, &IID_IOleControl, (void **)&control)) && control) {
            control->lpVtbl->OnAmbientPropertyChange(control, id);
            control->lpVtbl->Release(control);
        }
    }
}

void MFC_THISCALL MfcOleControlContainerFreezeAllEvents(MfcControlContainer *container, BOOL freeze) {
    for (MfcListNode *node = container_list(container)->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        if (entry->site)
            MfcOleControlSiteFreezeEvents(entry->site, freeze);
    }
}

// ---- COleControlContainer：捲動、使用中站台、對話方塊項目 ----

void MFC_THISCALL MfcOleControlContainerScrollChildren(MfcControlContainer *container, int dx, int dy) {
    for (MfcListNode *node = container_list(container)->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        MfcOleControlSite *site = entry->site;
        if (!site)
            continue;
        OffsetRect(&site->rect, dx, dy);
        if (site->in_place_object)
            site->in_place_object->lpVtbl->SetObjectRects(site->in_place_object, &site->rect, &site->rect);
    }
}

// 一次只有一個 UI 使用中站台：換成新站台前先讓舊的退出 UI 啟用。
void MFC_THISCALL MfcOleControlContainerOnUIActivate(MfcControlContainer *container, MfcOleControlSite *site) {
    MfcOleControlSite *active = as_site(container->ui_active_site);
    if (active && active != site && active->in_place_object)
        active->in_place_object->lpVtbl->UIDeactivate(active->in_place_object);
    container->ui_active_site = (MfcControlSite *)site;
}

void MFC_THISCALL MfcOleControlContainerOnUIDeactivate(MfcControlContainer *container, MfcOleControlSite *site) {
    if (container->ui_active_site == (MfcControlSite *)site)
        container->ui_active_site = NULL;
    if (container->focus_site == (MfcControlSite *)site)
        container->focus_site = NULL;
}

void MFC_THISCALL MfcOleControlContainerGetDlgItemHandle(const MfcControlContainer *container, int id, HWND *out) {
    HWND window = GetDlgItem(container_handle(container), id);
    if (!window) {
        MfcOleControlSite *site = container_methods(container)->find_item(container, (UINT)id);
        if (site)
            window = site->window;
    }
    *out = window;
}

MfcWindow *MFC_THISCALL MfcOleControlContainerGetDlgItem(const MfcControlContainer *container, int id) {
    HWND window = NULL;
    container_methods(container)->get_dialog_item_handle(container, id, &window);
    return MfcWindowFromHandle(window);
}

// OLE 控制項以 Value 屬性表示核取狀態，一般按鈕用 BM_SETCHECK／BM_GETCHECK。
void MFC_THISCALL MfcOleControlContainerCheckDlgButton(MfcControlContainer *container, int id, UINT check) {
    MfcWindow *window = container_methods(container)->get_dialog_item(container, id);
    if (!window)
        return;
    MfcOleControlSite *site = window_site(window);
    if (site)
        site_methods(site)->set_property(site, occ_dispid_value, VT_I4, (LONG)check);
    else
        SendMessageW(window->handle, BM_SETCHECK, check, 0);
}

UINT MFC_THISCALL MfcOleControlContainerIsDlgButtonChecked(const MfcControlContainer *container, int id) {
    MfcWindow *window = container_methods(container)->get_dialog_item(container, id);
    if (!window)
        return 0;
    MfcOleControlSite *site = window_site(window);
    if (!site)
        return (UINT)SendMessageW(window->handle, BM_GETCHECK, 0, 0);
    LONG value = 0;
    if (!site_get_property_quiet(site, occ_dispid_value, VT_I4, &value))
        value = 0;
    // VARIANT_TRUE 轉成 VT_I4 時只剩低 16 位元，視為已核取。
    return value == 0xffff ? 1u : (UINT)value;
}

void MFC_THISCALL MfcOleControlContainerCheckRadioButton(MfcControlContainer *container, int first, int last,
                                                         int check) {
    for (int id = first; id <= last; ++id)
        container_methods(container)->check_dialog_button(container, id, id == check);
}

int MFC_THISCALL MfcOleControlContainerGetDlgItemText(const MfcControlContainer *container, int id, LPWSTR text,
                                                      int count) {
    MfcWindow *window = container_methods(container)->get_dialog_item(container, id);
    return window ? MfcWindowGetWindowTextBuffer(window, text, count) : 0;
}

void MFC_THISCALL MfcOleControlContainerSetDlgItemText(MfcControlContainer *container, int id, LPCWSTR text) {
    MfcWindow *window = container_methods(container)->get_dialog_item(container, id);
    if (window)
        MfcWindowSetWindowText(window, text);
}

// 數值以十進位文字經 GetDlgItemText／SetDlgItemText 往返；前導空白後須是（可帶正負號的）數字才算轉換成功。
UINT MFC_THISCALL MfcOleControlContainerGetDlgItemInt(const MfcControlContainer *container, int id, BOOL *translated,
                                                      BOOL is_signed) {
    WCHAR text[256];
    if (!container_methods(container)->get_dialog_item_text(container, id, text, ARRAYSIZE(text))) {
        if (translated)
            *translated = FALSE;
        return 0;
    }
    const WCHAR *cursor = text;
    while (iswspace(*cursor))
        ++cursor;
    const WCHAR *digits = (*cursor == L'+' || *cursor == L'-') ? cursor + 1 : cursor;
    const BOOL valid = *digits >= L'0' && *digits <= L'9';
    if (translated)
        *translated = valid;
    if (!valid)
        return 0;
    return is_signed ? (UINT)wcstol(text, NULL, 10) : (UINT)wcstoul(text, NULL, 10);
}

void MFC_THISCALL MfcOleControlContainerSetDlgItemInt(MfcControlContainer *container, int id, UINT value,
                                                      BOOL is_signed) {
    WCHAR text[34];
    if (is_signed)
        swprintf_s(text, ARRAYSIZE(text), L"%ld", (long)(int)value);
    else
        swprintf_s(text, ARRAYSIZE(text), L"%lu", (unsigned long)value);
    container_methods(container)->set_dialog_item_text(container, id, text);
}

LRESULT MFC_THISCALL MfcOleControlContainerSendDlgItemMessage(MfcControlContainer *container, int id, UINT message,
                                                              WPARAM wparam, LPARAM lparam) {
    MfcWindow *window = container_methods(container)->get_dialog_item(container, id);
    return window ? SendMessageW(window->handle, message, wparam, lparam) : 0;
}

// ---- COleControlContainer：焦點、無視窗控制項的訊息與繪製 ----

BOOL MFC_THISCALL MfcOleControlContainerHandleSetFocus(MfcControlContainer *container) {
    return container->focus_site != NULL;
}

static BOOL occ_is_keyboard_message(UINT message) {
    return message == WM_CANCELMODE || message == WM_HELP || (message >= WM_KEYDOWN && message <= WM_SYSKEYUP) ||
           message == WM_SYSDEADCHAR || (message >= WM_IME_STARTCOMPOSITION && message <= WM_IME_COMPOSITION) ||
           (message >= WM_IME_SETCONTEXT && message <= WM_IME_CHAR) || message == WM_IME_KEYDOWN ||
           message == WM_IME_KEYUP;
}

static BOOL occ_windowless_dispatch(MfcOleControlSite *site, UINT message, WPARAM wparam, LPARAM lparam,
                                    LRESULT *result) {
    IOleInPlaceObjectWindowless *windowless = site ? site->windowless_object : NULL;
    return windowless && windowless->lpVtbl->OnWindowMessage(windowless, message, wparam, lparam, result) == S_OK;
}

// 無視窗控制項沒有自己的視窗：鍵盤與輸入法訊息交給有焦點的站台，滑鼠訊息交給擷取滑鼠的站台，
// 沒有擷取時交給游標所在矩形的無視窗站台。控制項回 S_OK 表示已處理。
BOOL MFC_THISCALL MfcOleControlContainerHandleWindowlessMessage(MfcControlContainer *container, UINT message,
                                                                WPARAM wparam, LPARAM lparam, LRESULT *result) {
    *result = 0;
    if (occ_is_keyboard_message(message))
        return occ_windowless_dispatch(as_site(container->focus_site), message, wparam, lparam, result);
    if (message < WM_MOUSEFIRST || message > WM_MBUTTONDBLCLK)
        return FALSE;
    MfcOleControlSite *target = as_site(container->capture_site);
    if (!target) {
        const POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        for (MfcListNode *node = container_list(container)->head; node && !target; node = node->next) {
            MfcControlSiteOrWnd *entry = node->data;
            if (entry->site && entry->site->windowless && PtInRect(&entry->site->rect, point))
                target = entry->site;
        }
    }
    return occ_windowless_dispatch(target, message, wparam, lparam, result);
}

// 無視窗控制項畫在容器的裝置內容上（位置由控制項依就地矩形決定）；任一個畫成功即回報已繪製。
BOOL MFC_THISCALL MfcOleControlContainerOnPaint(MfcControlContainer *container, MfcDC *dc) {
    BOOL painted = FALSE;
    for (MfcListNode *node = container_list(container)->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        IViewObject *view = NULL;
        if (!entry->site || !entry->site->windowless || !entry->site->object ||
            FAILED(occ_query((IUnknown *)entry->site->object, &IID_IViewObject, (void **)&view)) || !view)
            continue;
        if (SUCCEEDED(view->lpVtbl->Draw(view, DVASPECT_CONTENT, -1, NULL, NULL, NULL, dc ? dc->handle : NULL, NULL,
                                         NULL, NULL, 0)))
            painted = TRUE;
        view->lpVtbl->Release(view);
    }
    return painted;
}

// ---- COleControlContainer 的 IOleInPlaceFrame 與 IOleContainer ----

OLE_PART_UNKNOWN(container_frame, MfcControlContainer, frame_interfaces[0])
OLE_PART_UNKNOWN(container_ole, MfcControlContainer, frame_interfaces[1])

HRESULT WINAPI MfcOleControlContainerXOleIPFrameGetWindow(void *part, HWND *window) {
    MfcControlContainer *container = OLE_OWNER(MfcControlContainer, part, frame_interfaces[0]);
    *window = container_handle(container);
    return S_OK;
}

// UI 使用中站台記住目前的使用中物件（用於加速鍵轉譯）。
HRESULT WINAPI MfcOleControlContainerXOleIPFrameSetActiveObject(void *part, IOleInPlaceActiveObject *active,
                                                                LPCOLESTR name) {
    (void)name;
    MfcControlContainer *container = OLE_OWNER(MfcControlContainer, part, frame_interfaces[0]);
    MfcOleControlSite *site = as_site(container->ui_active_site);
    if (site) {
        IOleInPlaceActiveObject *previous = site->active_object;
        if (active)
            active->lpVtbl->AddRef(active);
        site->active_object = active;
        if (previous)
            previous->lpVtbl->Release(previous);
    }
    return S_OK;
}

static const void *const container_frame_part_vtable[15] = {
    container_frame_query, container_frame_add_ref, container_frame_release,
    MfcOleControlContainerXOleIPFrameGetWindow, MfcDefault_const_8_80004001, MfcDefault_const_8_80004001,
    MfcDefault_const_8_80004001, MfcDefault_const_8_80004001, MfcOleControlContainerXOleIPFrameSetActiveObject,
    MfcDefault_const_12_80004001, MfcDefault_const_16_80004001, MfcDefault_const_8_80004001,
    MfcDefault_const_8_80004001, MfcDefault_zero_8, MfcDefault_const_12_80004001};

typedef struct OccEnumObjects {
    MfcControlContainer *container;
    BOOL embeddings;
    IUnknown **items;
    UINT count;
    MfcEnumArray *enumerator;
} OccEnumObjects;

static void occ_enum_objects_body(void *context) {
    OccEnumObjects *call = context;
    MfcList *list = container_list(call->container);
    call->items = mfc_allocate(sizeof(IUnknown *) * (size_t)(list->count ? list->count : 1));
    for (MfcListNode *node = call->embeddings ? list->head : NULL; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        if (!entry->site || !entry->site->object)
            continue;
        IUnknown *object = (IUnknown *)entry->site->object;
        object->lpVtbl->AddRef(object);
        call->items[call->count++] = object;
    }
    call->enumerator = MfcEnumUnknownConstruct(mfc_allocate(sizeof(MfcEnumArray)), call->items, call->count, TRUE);
}

// 列出嵌入的控制項物件；不要求嵌入物件時交出空的列舉器。
HRESULT WINAPI MfcOleControlContainerXOleContainerEnumObjects(void *part, DWORD flags, IEnumUnknown **out) {
    MfcControlContainer *container = OLE_OWNER(MfcControlContainer, part, frame_interfaces[1]);
    *out = NULL;
    OccEnumObjects call = {container, (flags & OLECONTF_EMBEDDINGS) != 0, NULL, 0, NULL};
    MfcException *exception = mfc_call_guarded(occ_enum_objects_body, &call, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        if (!call.enumerator && call.items) {
            for (UINT index = 0; index < call.count; ++index)
                call.items[index]->lpVtbl->Release(call.items[index]);
            MfcOperatorDelete(call.items);
        }
        return E_OUTOFMEMORY;
    }
    *out = (IEnumUnknown *)(void *)&call.enumerator->enum_void;
    return S_OK;
}

static const void *const container_ole_part_vtable[6] = {
    container_ole_query, container_ole_add_ref, container_ole_release, MfcDefault_const_20_80004001,
    MfcOleControlContainerXOleContainerEnumObjects, MfcDefault_const_8_80004001};

// ---- COleControlContainer 的介面／調度對應與虛擬表 ----

const MfcInterfaceMap *WINAPI MfcOleControlContainerThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&IID_IOleInPlaceFrame, offsetof(MfcControlContainer, frame_interfaces[0])},
        {&IID_IOleContainer, offsetof(MfcControlContainer, frame_interfaces[1])},
        {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL container_interface_map(const void *object) {
    (void)object;
    return MfcOleControlContainerThisInterfaceMap();
}

// 容器本身不公開自動化成員，調度對應只接回 CCmdTarget。
const MfcDispatchMap *WINAPI MfcOleControlContainerThisDispatchMap(void) {
    static UINT count = UINT_MAX;
    static DWORD stock_properties = UINT32_MAX;
    static const MfcDispatchEntry entries[] = {{.id = DISPID_UNKNOWN, .offset = -1}};
    static const MfcDispatchMap map = {MfcCommandTargetThisDispatchMap, entries, &count, &stock_properties};
    return &map;
}

static const MfcDispatchMap *MFC_THISCALL container_dispatch_map(const void *object) {
    (void)object;
    return MfcOleControlContainerThisDispatchMap();
}

static const MfcOleContainerVtable container_vtable = {
    .target = {
        .runtime_class = (void *)MfcClassCCmdTarget, .destroy = (void *)container_delete,
        .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},
        .on_command_message = MfcCommandTargetOnCmdMsg,
        .on_final_release = (MfcFinalRelease)MfcCommandTargetOnFinalRelease,
        .is_invoke_allowed = MfcCommandTargetIsInvokeAllowed, .get_dispatch_iid = MfcCommandTargetGetDispatchIid,
        .get_type_info_count = MfcCommandTargetTypeInfoCount, .get_type_cache = MfcCommandTargetGetTypeCache,
        .get_type_library = MfcCommandTargetGetTypeLibrary, .message_map = MfcCommandTargetMessageMap,
        .command_map = MfcCommandTargetOleCommandMap, .dispatch_map = container_dispatch_map,
        .connection_map = MfcCommandTargetConnectionMap, .interface_map = container_interface_map,
        .event_sink_map = MfcCommandTargetEventSinkMap, .create_aggregates = MfcCommandTargetCreateAggregates,
        .get_interface_hook = MfcCommandTargetInterfaceHook,
        .extra_connection_points = MfcCommandTargetExtraConnectionPoints,
        .get_connection_hook = MfcCommandTargetConnectionHook},
    .broadcast_ambient_change = MfcOleControlContainerBroadcastAmbientPropertyChange,
    .find_item = MfcOleControlContainerFindItem,
    .get_ambient_property = MfcOleControlContainerGetAmbientProp,
    .scroll_children = MfcOleControlContainerScrollChildren,
    .on_ui_activate = MfcOleControlContainerOnUIActivate,
    .on_ui_deactivate = MfcOleControlContainerOnUIDeactivate,
    .check_dialog_button = MfcOleControlContainerCheckDlgButton,
    .check_radio_button = MfcOleControlContainerCheckRadioButton,
    .get_dialog_item_handle = MfcOleControlContainerGetDlgItemHandle,
    .get_dialog_item = MfcOleControlContainerGetDlgItem,
    .get_dialog_item_int = MfcOleControlContainerGetDlgItemInt,
    .get_dialog_item_text = MfcOleControlContainerGetDlgItemText,
    .send_dialog_item_message = MfcOleControlContainerSendDlgItemMessage,
    .set_dialog_item_int = MfcOleControlContainerSetDlgItemInt,
    .set_dialog_item_text = MfcOleControlContainerSetDlgItemText,
    .is_dialog_button_checked = MfcOleControlContainerIsDlgButtonChecked,
    .handle_set_focus = MfcOleControlContainerHandleSetFocus,
    .handle_windowless_message = MfcOleControlContainerHandleWindowlessMessage,
    .on_paint = MfcOleControlContainerOnPaint,
    .fill_list_sites_or_windows = MfcOleControlContainerFillListSitesOrWnds,
};

// ---- CWnd：容器清單的瀏覽 ----

BOOL MFC_THISCALL MfcWindowInitControlContainer(MfcWindow *window, BOOL from_resource);

static BOOL occ_entry_has_focus(const MfcControlContainer *container, const MfcControlSiteOrWnd *entry, HWND focus) {
    const HWND handle = site_or_wnd_handle(entry);
    return (handle && handle == focus) || (entry->site && (MfcControlSite *)entry->site == container->focus_site);
}

MfcListNode *MFC_THISCALL MfcWindowFindSiteOrWnd(const MfcWindow *window, const MfcControlSiteOrWnd *entry) {
    if (!window->control_container)
        return NULL;
    for (MfcListNode *node = container_list(window->control_container)->head; node; node = node->next)
        if (node->data == entry)
            return node;
    return NULL;
}

MfcListNode *MFC_THISCALL MfcWindowFindSiteOrWndWithFocus(const MfcWindow *window) {
    const MfcControlContainer *container = window->control_container;
    if (!container)
        return NULL;
    const HWND focus = GetFocus();
    for (MfcListNode *node = container_list(container)->head; node; node = node->next)
        if (occ_entry_has_focus(container, node->data, focus))
            return node;
    return NULL;
}

// 以子視窗找到容器清單中的項目（站台視窗或一般子視窗）。
MfcControlSiteOrWnd *WINAPI MfcAfxFindSiteOrWnd(MfcWindow *dialog, MfcWindow *window) {
    if (!dialog || !window || !dialog->control_container)
        return NULL;
    for (MfcListNode *node = container_list(dialog->control_container)->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        if ((entry->site && entry->site->window == window->handle) || entry->window == window->handle)
            return entry;
    }
    return NULL;
}

// 選項按鈕群組：WS_GROUP 標示群組開頭；靜態文字與隱藏、停用的項目不會取得焦點。
static BOOL occ_entry_skipped(const MfcControlSiteOrWnd *entry) {
    if (entry->window && (SendMessageW(entry->window, WM_GETDLGCODE, 0, 0) & DLGC_STATIC))
        return TRUE;
    return (MfcControlSiteOrWndGetStyle(entry) & (WS_VISIBLE | WS_DISABLED)) != WS_VISIBLE;
}

static BOOL occ_group_start(const MfcListNode *node) {
    return (MfcControlSiteOrWndGetStyle(node->data) & WS_GROUP) != 0;
}

static MfcListNode *occ_group_first(MfcListNode *node) {
    while (node->previous && !occ_group_start(node))
        node = node->previous;
    return node;
}

static MfcListNode *occ_group_last(MfcListNode *node) {
    while (node->next && !occ_group_start(node->next))
        node = node->next;
    return node;
}

// 往後找同群組下一個可取得焦點的項目；到群組尾端回到開頭一次，仍找不到時留在原位。
static MfcListNode *occ_group_next(MfcListNode *start) {
    MfcListNode *node = start;
    BOOL wrapped = FALSE;
    for (;;) {
        node = node->next;
        if (!node || occ_group_start(node)) {
            if (wrapped)
                return start;
            wrapped = TRUE;
            node = occ_group_first(start);
        }
        if (!occ_entry_skipped(node->data))
            return node;
    }
}

static MfcListNode *occ_group_previous(MfcListNode *start) {
    MfcListNode *node = start;
    BOOL wrapped = FALSE;
    for (;;) {
        if (occ_group_start(node) || !node->previous) {
            if (wrapped)
                return start;
            wrapped = TRUE;
            node = occ_group_last(start);
        } else {
            node = node->previous;
        }
        if (!occ_entry_skipped(node->data))
            return node;
    }
}

static MfcListNode *occ_group_anchor(const MfcWindow *window, const MfcControlSiteOrWnd *entry) {
    if (!window->control_container)
        return NULL;
    return entry ? MfcWindowFindSiteOrWnd(window, entry) : MfcWindowFindSiteOrWndWithFocus(window);
}

MfcControlSiteOrWnd *MFC_THISCALL MfcWindowGetNextDlgGroupItem(const MfcWindow *window, MfcControlSiteOrWnd *entry) {
    MfcListNode *node = occ_group_anchor(window, entry);
    return node ? occ_group_next(node)->data : NULL;
}

MfcControlSiteOrWnd *MFC_THISCALL MfcWindowGetPrevDlgGroupItem(const MfcWindow *window, MfcControlSiteOrWnd *entry) {
    MfcListNode *node = occ_group_anchor(window, entry);
    return node ? occ_group_previous(node)->data : NULL;
}

// Tab 順序：從目前項目（或焦點所在項目）循環找下一個可見、啟用且有 WS_TABSTOP 的項目。
// 對話方塊含可見且啟用的巢狀控制項父視窗時，交給系統的 Tab 處理。
MfcControlSiteOrWnd *MFC_THISCALL MfcWindowGetNextDlgTabItem(const MfcWindow *window, MfcControlSiteOrWnd *entry,
                                                            BOOL previous) {
    const MfcControlContainer *container = window->control_container;
    if (!container)
        return NULL;
    if (!(window->flags & occ_wf_skip_control_parents)) {
        for (HWND child = GetWindow(window->handle, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            if ((GetWindowLongW(child, GWL_EXSTYLE) & WS_EX_CONTROLPARENT) &&
                (GetWindowLongW(child, GWL_STYLE) & (WS_VISIBLE | WS_DISABLED)) == WS_VISIBLE)
                return NULL;
    }
    const MfcList *list = container_list(container);
    const HWND focus = entry ? NULL : GetFocus();
    MfcListNode *current = previous ? list->tail : list->head;
    while (current && !(entry ? current->data == entry : occ_entry_has_focus(container, current->data, focus)))
        current = previous ? current->previous : current->next;
    if (!current)
        return NULL;
    for (MfcListNode *node = current;;) {
        node = previous ? node->previous : node->next;
        if (!node)
            node = previous ? list->tail : list->head;
        MfcControlSiteOrWnd *candidate = node->data;
        if (node == current ||
            (MfcControlSiteOrWndGetStyle(candidate) & (WS_VISIBLE | WS_DISABLED | WS_TABSTOP)) ==
                (WS_VISIBLE | WS_TABSTOP))
            return candidate;
    }
}

// 自動選項按鈕取得核取前，清除同群組中原本已核取的那一個。
static BOOL occ_uncheck_radio(const MfcControlSiteOrWnd *entry) {
    if (!entry->auto_radio || SendMessageW(entry->window, BM_GETCHECK, 0, 0) != BST_CHECKED)
        return FALSE;
    SendMessageW(entry->window, BM_SETCHECK, BST_UNCHECKED, 0);
    return TRUE;
}

void MFC_THISCALL MfcWindowRemoveRadioCheckFromGroup(const MfcWindow *window, const MfcControlSiteOrWnd *entry) {
    if (!window->control_container || !entry || occ_uncheck_radio(entry))
        return;
    MfcListNode *found = MfcWindowFindSiteOrWnd(window, entry);
    if (!found)
        return;
    for (MfcListNode *node = found->next; node && !occ_group_start(node); node = node->next)
        if (occ_uncheck_radio(node->data))
            return;
    if (occ_group_start(found))
        return;
    for (MfcListNode *node = found->previous; node; node = node->previous)
        if (occ_uncheck_radio(node->data) || occ_group_start(node))
            return;
}

// ---- COccManager ----

void MfcDefault_zero_4(void);
void MFC_THISCALL MfcOccManagerBindControls(MfcOccManager *occ, MfcWindow *window);
typedef struct MfcDataBoundProperty MfcDataBoundProperty;
static MfcDataBoundProperty *bound_property_new(MfcDataBoundProperty *previous, DISPID dispid, WORD control);
static void bound_property_delete_chain(MfcDataBoundProperty *chain);

BOOL MFC_THISCALL MfcOccManagerOnEvent(MfcOccManager *occ, MfcCommandTarget *target, UINT id, MfcEvent *event,
                                      MfcCommandHandlerInfo *info) {
    (void)occ;
    return MfcCommandTargetOnEvent(target, id, event, info);
}

MfcControlContainer *MFC_THISCALL MfcOccManagerCreateContainer(MfcOccManager *occ, MfcWindow *window) {
    (void)occ;
    return MfcOleControlContainerConstruct(mfc_allocate(sizeof(MfcControlContainer)), window);
}

// 先問覆寫的單參數 CreateSite；受控控制項不能使用舊式站台。其餘交給已登錄的站台工廠。
MfcOleControlSite *MFC_THISCALL MfcOccManagerCreateSite(MfcOccManager *occ, MfcControlContainer *container,
                                                       const MfcControlCreationInfo *info) {
    MfcOleControlSite *site = occ_methods(occ)->create_site(occ, container);
    if (site) {
        if (!MfcControlCreationInfoIsManaged(info))
            return site;
        site->target.vtable->destroy(&site->target, 1);
        return NULL;
    }
    site = MfcControlSiteFactoryManagerCreateSite(site_factory_manager(), container, info);
    if (!site)
        AfxThrowInvalidArgException();
    return site;
}

// 對話方塊範本項目：固定欄位之後是類別、標題與建立資料，每個項目對齊 DWORD。
static const DLGITEMTEMPLATE *occ_align_item(const void *cursor) {
    return (const DLGITEMTEMPLATE *)(((uintptr_t)cursor + 3) & ~(uintptr_t)3);
}

static const DLGITEMTEMPLATE *occ_first_item(const DLGTEMPLATE *data) {
    const BYTE *cursor = MfcDialogTemplateGetFontSizeField(data);
    if (dialog_template_style(data) & DS_SETFONT) {
        cursor += dialog_template_font_header(data);
        cursor += (wcslen((const WCHAR *)cursor) + 1) * sizeof(WCHAR);
    }
    return occ_align_item(cursor);
}

static const WORD *occ_item_class(const DLGITEMTEMPLATE *item, BOOL extended) {
    return (const WORD *)((const BYTE *)item + (extended ? 24 : 18));
}

// 項目內容結尾（不含下一個項目前的對齊填充）；DLGITEMTEMPLATE 的建立資料長度含自身 WORD。
static const BYTE *occ_item_end(const DLGITEMTEMPLATE *item, BOOL extended) {
    const WORD *text = skip_name_or_ordinal(skip_name_or_ordinal(occ_item_class(item, extended)));
    WORD extra = *text;
    if (extra && !extended)
        extra = (WORD)(extra - 2);
    return (const BYTE *)text + sizeof(WORD) + extra;
}

static const DLGITEMTEMPLATE *occ_next_item(const DLGITEMTEMPLATE *item, BOOL extended) {
    return occ_align_item(occ_item_end(item, extended));
}

static DWORD occ_item_style(const DLGITEMTEMPLATE *item, BOOL extended) {
    return extended ? ((const DWORD *)(const void *)item)[2] : item->style;
}

static UINT occ_item_id(const DLGITEMTEMPLATE *item, BOOL extended) {
    return extended ? *(const DWORD *)(const void *)((const BYTE *)item + 20) : item->id;
}

// 類別名稱以 CLSID 字串（「{」開頭）表示的項目是 OLE 控制項，必須由容器建立。
static BOOL occ_item_is_control(const DLGITEMTEMPLATE *item, BOOL extended) {
    return *occ_item_class(item, extended) == L'{';
}

static BOOL occ_item_auto_radio(const DLGITEMTEMPLATE *item, BOOL extended) {
    const WORD *name = occ_item_class(item, extended);
    const BOOL button = name[0] == 0xffff ? name[1] == 0x0080 : !lstrcmpiW((const WCHAR *)name, WC_BUTTONW);
    return button && (occ_item_style(item, extended) & 0x0f) == BS_AUTORADIOBUTTON;
}

static DLGITEMTEMPLATE *const occ_item_list_end = (DLGITEMTEMPLATE *)(intptr_t)-1;

// 把 OLE 控制項項目從範本拆出：回傳只含一般控制項的新範本（GlobalAlloc），ole_items[i] 指向第 i 個
// 原始項目中的 OLE 控制項（一般控制項為 NULL），清單以 -1 結尾。範本沒有 OLE 控制項時回傳 NULL。
DLGTEMPLATE *MFC_THISCALL MfcOccManagerSplitDialogTemplate(MfcOccManager *occ, const DLGTEMPLATE *data,
                                                          DLGITEMTEMPLATE **ole_items) {
    (void)occ;
    MFC_ENSURE(data && ole_items);
    const BOOL extended = dialog_template_extended(data);
    const WORD count = dialog_template_items(data);
    const DLGITEMTEMPLATE *const first = occ_first_item(data);
    size_t kept = 0;
    BOOL controls = FALSE;
    const DLGITEMTEMPLATE *item = first;
    for (WORD index = 0; index < count; ++index) {
        const DLGITEMTEMPLATE *next = occ_next_item(item, extended);
        if (occ_item_is_control(item, extended))
            controls = TRUE;
        else
            kept += (size_t)((const BYTE *)next - (const BYTE *)item);
        item = next;
    }
    if (!controls) {
        ole_items[0] = occ_item_list_end;
        return NULL;
    }
    const size_t header = (size_t)((const BYTE *)first - (const BYTE *)data);
    BYTE *copy = GlobalAlloc(GMEM_FIXED, header + kept);
    if (!copy)
        AfxThrowMemoryException();
    mfc_move(copy, data, header);
    BYTE *cursor = copy + header;
    WORD written = 0;
    item = first;
    for (WORD index = 0; index < count; ++index) {
        const BYTE *end = occ_item_end(item, extended);
        const DLGITEMTEMPLATE *next = occ_align_item(end);
        if (occ_item_is_control(item, extended)) {
            ole_items[index] = (DLGITEMTEMPLATE *)item;
        } else {
            const size_t used = (size_t)(end - (const BYTE *)item);
            const size_t size = (size_t)((const BYTE *)next - (const BYTE *)item);
            mfc_move(cursor, item, used);
            for (size_t pad = used; pad < size; ++pad)
                cursor[pad] = 0;
            cursor += size;
            ++written;
            ole_items[index] = NULL;
        }
        item = next;
    }
    ole_items[count] = occ_item_list_end;
    *(WORD *)(void *)(copy + (extended ? 16 : 8)) = written;
    return (DLGTEMPLATE *)(void *)copy;
}

// 建立對話方塊前：拆出 OLE 控制項並記錄每個原始項目的 ID 與自動選項按鈕旗標，回傳實際交給系統的範本。
const DLGTEMPLATE *MFC_THISCALL MfcOccManagerPreCreateDialog(MfcOccManager *occ, MfcOccDialogInfo *info,
                                                            const DLGTEMPLATE *data) {
    MFC_ENSURE(info && data);
    const BOOL extended = dialog_template_extended(data);
    const WORD count = dialog_template_items(data);
    void **items = malloc((count + 1u) * sizeof(*items));
    if (!items)
        return NULL;
    for (unsigned index = 0; index <= count; ++index)
        items[index] = NULL;
    info->ole_items = items;
    info->new_template = occ_methods(occ)->split_dialog_template(occ, data, (DLGITEMTEMPLATE **)items);
    MfcOccItemInfo *records = malloc(count ? count * sizeof(*records) : sizeof(*records));
    if (!records)
        AfxThrowMemoryException();
    info->item_info = records;
    const DLGITEMTEMPLATE *item = occ_first_item(data);
    for (WORD index = 0; index < count; ++index) {
        records[index].id = occ_item_id(item, extended);
        records[index].auto_radio = occ_item_auto_radio(item, extended);
        item = occ_next_item(item, extended);
    }
    info->count = count;
    return info->new_template ? info->new_template : data;
}

void MFC_THISCALL MfcOccManagerPostCreateDialog(MfcOccManager *occ, MfcOccDialogInfo *info) {
    (void)occ;
    if (info->new_template)
        GlobalFree(info->new_template);
    free(info->ole_items);
    free(info->item_info);
    info->new_template = NULL;
    info->ole_items = NULL;
    info->item_info = NULL;
}

static BOOL occ_dlginit_creates_control(WORD message) {
    return message == occ_dlginit_control || message == occ_dlginit_control_storage ||
           message == occ_dlginit_control_bound || message == occ_dlginit_control_storage_bound ||
           message == occ_dlginit_control_new;
}

// DLGINIT 的一筆 OLE 控制項：依序是授權碼、（_BOUND 版）資料繫結區塊與持續性資料；建立後放在 after 之後。
BOOL MFC_THISCALL MfcOccManagerCreateDlgControl(MfcOccManager *occ, MfcWindow *window, HWND after, BOOL extended,
                                               DLGITEMTEMPLATE *item, WORD message, BYTE *data, DWORD length,
                                               HWND *out) {
    (void)occ;
    DLGITEMTEMPLATE converted;
    const DLGITEMTEMPLATE *source = item;
    if (extended) {
        const BYTE *raw = (const BYTE *)item;
        converted.style = *(const DWORD *)(const void *)(raw + 8);
        converted.dwExtendedStyle = *(const DWORD *)(const void *)(raw + 4);
        converted.x = *(const short *)(const void *)(raw + 12);
        converted.y = *(const short *)(const void *)(raw + 14);
        converted.cx = *(const short *)(const void *)(raw + 16);
        converted.cy = *(const short *)(const void *)(raw + 18);
        converted.id = *(const WORD *)(const void *)(raw + 20);
        source = &converted;
    }
    const WCHAR *class_name = (const WCHAR *)occ_item_class(item, extended);
    RECT rect = {source->x, source->y, source->x + source->cx, source->y + source->cy};
    MapDialogRect(window->handle, &rect);
    BSTR license = NULL;
    if (length >= sizeof(DWORD)) {
        const DWORD characters = *(const DWORD *)(const void *)data;
        data += sizeof(DWORD);
        length -= sizeof(DWORD);
        if (characters && characters <= length / sizeof(WCHAR)) {
            license = SysAllocStringLen((const WCHAR *)(const void *)data, characters);
            data += characters * sizeof(WCHAR);
            length -= characters * sizeof(WCHAR);
        }
    }
    MfcDataBoundProperty *bindings = NULL;
    const char *field = NULL;
    int field_length = 0;
    WORD row_source = 0;
    DISPID default_dispid = 0;
    UINT data_type = 0;
    if ((message == occ_dlginit_control_bound || message == occ_dlginit_control_storage_bound) &&
        length >= sizeof(DWORD)) {
        DWORD size = *(const DWORD *)(const void *)data;
        if (size > length)
            size = length;
        const BYTE *cursor = data + 12;
        DWORD remaining = size > 12 ? size - 12 : 0;
        while (remaining >= 6) {
            const DISPID dispid = *(const DISPID *)(const void *)cursor;
            const WORD control = *(const WORD *)(const void *)(cursor + 4);
            cursor += 6;
            remaining -= 6;
            if (dispid != occ_dispid_default_binding) {
                bindings = bound_property_new(bindings, dispid, control);
                continue;
            }
            if (remaining < 16)
                break;
            default_dispid = *(const DISPID *)(const void *)cursor;
            data_type = *(const UINT *)(const void *)(cursor + 4);
            cursor += 16;
            remaining -= 16;
            field = (const char *)cursor;
            while ((DWORD)field_length < remaining && field[field_length])
                ++field_length;
            const DWORD consumed = (DWORD)field_length < remaining ? (DWORD)field_length + 1 : remaining;
            cursor += consumed;
            remaining -= consumed;
            row_source = control;
        }
        data += size;
        length -= size;
        message = (WORD)(message - occ_dlginit_bound_offset);
    }
    CLSID clsid;
    const HRESULT result = class_name[0] == L'{' ? CLSIDFromString((LPOLESTR)class_name, &clsid)
                                                 : CLSIDFromProgID(class_name, &clsid);
    MfcMemFile file;
    MfcMemFileConstructBuffer(&file, data, length, 0);
    MfcOleControlSite *site = NULL;
    if (SUCCEEDED(result) && MfcWindowInitControlContainer(window, TRUE) &&
        MfcOleControlContainerCreateControlRect(window->control_container, NULL, &clsid, NULL, source->style, &rect,
                                                source->id, message != occ_dlginit_control_new ? &file.base : NULL,
                                                message == occ_dlginit_control_storage, license, &site) &&
        site) {
        MfcOleControlSiteFreezeEvents(site, TRUE);
        SetWindowPos(site->window, after, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
        site->bindings = bindings;
        bindings = NULL;
        string_set_converted(&site->data_field, field, field_length, sizeof(WCHAR));
        site->row_source_id = row_source;
        site->default_dispid = default_dispid;
        site->data_type = data_type;
    }
    if (license)
        SysFreeString(license);
    bound_property_delete_chain(bindings);
    MfcMemFileDestruct(&file);
    if (out)
        *out = site ? site->window : NULL;
    return site != NULL;
}

// 依 DLGINIT 資料建立 OLE 控制項；一般控制項已由系統建立，依子視窗順序前進以保持原範本的 Z 順序。
BOOL MFC_THISCALL MfcOccManagerCreateDlgControlsData(MfcOccManager *occ, MfcWindow *window, void *resource,
                                                    MfcOccDialogInfo *info) {
    if (!info->new_template)
        return TRUE;
    const HWND parent = window ? window->handle : NULL;
    const BOOL extended = dialog_template_extended(info->new_template);
    DLGITEMTEMPLATE **items = (DLGITEMTEMPLATE **)info->ole_items;
    if (resource) {
        BYTE *cursor = resource;
        unsigned index = 0;
        HWND after = NULL;
        while (*(const WORD *)(const void *)cursor) {
            const WORD message = ((const WORD *)(const void *)cursor)[1];
            const DWORD length = *(const DWORD *)(const void *)(cursor + 4);
            BYTE *payload = cursor + 8;
            if (occ_dlginit_creates_control(message)) {
                DLGITEMTEMPLATE *item = items[index];
                while (!item) {
                    after = after ? GetWindow(after, GW_HWNDNEXT) : GetWindow(parent, GW_CHILD);
                    item = items[++index];
                }
                ++index;
                if (item == occ_item_list_end)
                    return FALSE;
                HWND created = NULL;
                if (!MfcOccManagerCreateDlgControl(occ, window, after, extended, item, message, payload, length,
                                                   &created))
                    return FALSE;
                if (created) {
                    if (extended)
                        SetWindowContextHelpId(created, *(const DWORD *)(const void *)item);
                    if (GetParent(created) == parent)
                        after = created;
                }
            }
            cursor = payload + length;
        }
    }
    if (window->control_container)
        MfcOleControlContainerFreezeAllEvents(window->control_container, FALSE);
    MfcOccManagerBindControls(occ, window);
    return TRUE;
}

BOOL MFC_THISCALL MfcOccManagerCreateDlgControls(MfcOccManager *occ, MfcWindow *window, LPCWSTR name,
                                                MfcOccDialogInfo *info) {
    void *resource = NULL;
    if (name) {
        const LPCWSTR type = MAKEINTRESOURCEW(occ_rt_dlginit);
        HINSTANCE instance = AfxFindResourceHandle(name, type);
        HRSRC found = FindResourceW(instance, name, type);
        if (found) {
            HGLOBAL handle = LoadResource(instance, found);
            if (!handle)
                return FALSE;
            resource = LockResource(handle);
        }
    }
    const BOOL created = resource ? occ_methods(occ)->create_dialog_controls_data(occ, window, resource, info) : TRUE;
    if (window->control_container)
        container_methods(window->control_container)->fill_list_sites_or_windows(window->control_container, info);
    return created;
}

// ---- COccManager 的靜態輔助：預設按鈕、助記鍵與 UI 啟用 ----

static DWORD occ_dialog_code(const MfcWindow *window, MSG *message) {
    return window ? (DWORD)SendMessageW(window->handle, WM_GETDLGCODE, message ? message->wParam : 0,
                                        (LPARAM)message)
                  : 0;
}

static void occ_dialog_set_focus(MfcWindow *window) {
    if (occ_dialog_code(window, NULL) & DLGC_HASSETSEL)
        SendMessageW(window->handle, EM_SETSEL, 0, -1);
    MfcWindowSetFocus(window);
}

BOOL __cdecl MfcOccManagerIsLabelControlEntry(MfcControlSiteOrWnd *entry) {
    if (!entry)
        return FALSE;
    const HWND handle = site_or_wnd_handle(entry);
    if (handle ? !IsWindowEnabled(handle)
               : entry->site && (site_methods(entry->site)->get_style(entry->site) & WS_DISABLED))
        return FALSE;
    return entry->site && (entry->site->misc_status & OLEMISC_ACTSLIKELABEL);
}

BOOL __cdecl MfcOccManagerIsLabelControl(MfcWindow *window) {
    MFC_ENSURE(window);
    const MfcOleControlSite *site = window_site(window);
    return IsWindowEnabled(window->handle) && site && (site->misc_status & OLEMISC_ACTSLIKELABEL);
}

BOOL __cdecl MfcOccManagerIsMatchingMnemonicEntry(MfcControlSiteOrWnd *entry, MSG *message) {
    return entry->site && MfcOleControlSiteIsMatchingMnemonic(entry->site, message);
}

BOOL __cdecl MfcOccManagerIsMatchingMnemonic(MfcWindow *window, MSG *message) {
    MFC_ENSURE(window);
    MfcOleControlSite *site = window_site(window);
    return site && MfcOleControlSiteIsMatchingMnemonic(site, message);
}

void __cdecl MfcOccManagerSetDefaultButton(MfcWindow *window, BOOL make_default) {
    if (!window)
        return;
    MfcOleControlSite *site = window_site(window);
    if (site) {
        MfcOleControlSiteSetDefaultButton(site, make_default);
        return;
    }
    const DWORD wanted = make_default ? DLGC_UNDEFPUSHBUTTON : DLGC_DEFPUSHBUTTON;
    if (occ_dialog_code(window, NULL) & wanted)
        SendMessageW(window->handle, BM_SETSTYLE, make_default ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON, TRUE);
}

DWORD __cdecl MfcOccManagerGetDefBtnCode(MfcWindow *window) {
    if (!window)
        return 0;
    MfcOleControlSite *site = window_site(window);
    return site ? MfcOleControlSiteGetDefBtnCode(site)
                : occ_dialog_code(window, NULL) & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON);
}

// 焦點移到站台視窗（或其子視窗）時讓該控制項 UI 啟用，並把焦點留在目標視窗。
void __cdecl MfcOccManagerUIActivateControl(MfcWindow *window) {
    if (!window)
        return;
    MfcWindow *current = window;
    while (current && !current->control_container && !current->control_site)
        current = MfcWindowFromHandle(GetParent(current->handle));
    if (!current || current->control_container)
        return;
    MfcOleControlSite *site = window_site(current);
    site_methods(site)->set_focus(site);
    if (MfcWindowFromHandle(GetFocus()) != window && IsWindow(window->handle))
        MfcWindowSetFocus(window);
}

// 焦點離開 UI 啟用中的控制項（且新焦點不在其中）時，讓容器解除該控制項的 UI 啟用。
void __cdecl MfcOccManagerUIDeactivateIfNecessary(MfcWindow *old_focus, MfcWindow *new_focus) {
    if (!old_focus || !IsWindow(old_focus->handle) || old_focus == new_focus)
        return;
    MfcWindow *current = old_focus;
    while (current && !current->control_container)
        current = MfcWindowFromHandle(GetParent(current->handle));
    if (!current)
        return;
    MfcControlContainer *container = current->control_container;
    const MfcOleControlSite *active_site = (const MfcOleControlSite *)(const void *)container->ui_active_site;
    MfcWindow *active = NULL;
    if (active_site && !active_site->windowless) {
        active = MfcWindowFromHandle(active_site->window);
        if (!active)
            return;
    }
    if (new_focus && active && (new_focus == active || IsChild(active->handle, new_focus->handle)))
        return;
    container_methods(container)->on_ui_activate(container, NULL);
}

// 從 window 往上找到 dialog（或最近的 WS_EX_CONTROLPARENT 父視窗）的直接子控制項。
static MfcWindow *occ_child_control(MfcWindow *dialog, MfcWindow *window) {
    MfcWindow *result = NULL;
    while (window && window != dialog &&
           (GetWindowLongW(window->handle, GWL_STYLE) & (WS_CHILD | WS_POPUP)) == WS_CHILD) {
        result = window;
        window = MfcWindowFromHandle(GetParent(window->handle));
        if (!window || (GetWindowLongW(window->handle, GWL_EXSTYLE) & WS_EX_CONTROLPARENT))
            break;
    }
    return result;
}

enum { occ_next_visible = 1, occ_next_enabled = 2, occ_walk_limit = 0x4000 };

// 依 Z 順序取得下一個控制項：沒有下一個兄弟時回到上層繼續，走到尾端從頭開始；遇到符合條件的
// WS_EX_CONTROLPARENT 子容器時進入其中。flags 指定略過不可見或停用的子容器。
static MfcWindow *occ_next_control(MfcWindow *dialog, MfcWindow *current, UINT flags) {
    for (unsigned guard = 0; guard < occ_walk_limit; ++guard) {
        MfcWindow *const start = current;
        MfcWindow *next = NULL;
        while (current && current != dialog) {
            next = MfcWindowFromHandle(GetWindow(current->handle, GW_HWNDNEXT));
            if (next)
                break;
            current = occ_child_control(dialog, MfcWindowFromHandle(GetParent(current->handle)));
        }
        if (!next) {
            next = MfcWindowFromHandle(GetTopWindow(dialog->handle));
            if (!next)
                return dialog;
        }
        if (!(GetWindowLongW(next->handle, GWL_EXSTYLE) & WS_EX_CONTROLPARENT))
            return next;
        const BOOL skip = ((flags & occ_next_visible) && !IsWindowVisible(next->handle)) ||
                          ((flags & occ_next_enabled) && !IsWindowEnabled(next->handle));
        if (!skip) {
            dialog = next;
            current = NULL;
        } else if (next == start) {
            return NULL;
        } else {
            current = next;
        }
    }
    return NULL;
}

static UINT occ_original_default_id(MfcWindow *dialog) {
    const LRESULT result = SendMessageW(dialog->handle, DM_GETDEFID, 0, 0);
    return HIWORD(result) == DC_HASDEFID ? LOWORD(result) : IDOK;
}

// 先找直接子視窗，再走過巢狀控制項父視窗中的控制項。
static MfcWindow *occ_find_dialog_item(MfcWindow *dialog, UINT id) {
    MfcWindow *item = MfcWindowGetDialogItem(dialog, (int)id);
    if (item)
        return item;
    MfcWindow *const first = occ_next_control(dialog, NULL, occ_next_visible);
    if (!first || first == dialog)
        return NULL;
    MfcWindow *current = first;
    for (unsigned guard = 0; current && guard < occ_walk_limit; ++guard) {
        if ((UINT)GetDlgCtrlID(current->handle) == id)
            return current;
        current = occ_next_control(dialog, current, occ_next_visible);
        if (current == first)
            break;
    }
    return NULL;
}

static void occ_remove_default_buttons(MfcWindow *dialog, MfcWindow *start) {
    MfcWindow *const first = start && !(GetWindowLongW(start->handle, GWL_EXSTYLE) & WS_EX_CONTROLPARENT)
        ? occ_child_control(dialog, start)
        : occ_next_control(dialog, NULL, occ_next_visible | occ_next_enabled);
    MfcWindow *current = first;
    for (unsigned guard = 0; current && guard < occ_walk_limit; ++guard) {
        MfcOccManagerSetDefaultButton(current, FALSE);
        current = occ_next_control(dialog, current, 0);
        if (current == first)
            break;
    }
}

// 焦點改變後更新預設按鈕：按鈕取得焦點時成為預設按鈕，離開按鈕後恢復範本指定的預設按鈕。
static void occ_check_default_push_button(MfcWindow *dialog, MfcWindow *old_focus, MfcWindow *new_focus) {
    if (!new_focus || !IsChild(dialog->handle, new_focus->handle) ||
        (GetWindowLongW(new_focus->handle, GWL_EXSTYLE) & WS_EX_CONTROLPARENT))
        return;
    const DWORD new_code = MfcOccManagerGetDefBtnCode(new_focus);
    if (old_focus == new_focus) {
        if (!(new_code & DLGC_UNDEFPUSHBUTTON))
            return;
        MfcWindow *original = occ_find_dialog_item(dialog, occ_original_default_id(dialog));
        if (original && original != new_focus && (MfcOccManagerGetDefBtnCode(original) & DLGC_DEFPUSHBUTTON))
            occ_remove_default_buttons(dialog, original);
        MfcOccManagerSetDefaultButton(new_focus, TRUE);
        return;
    }
    if ((old_focus && MfcOccManagerGetDefBtnCode(old_focus)) || new_code)
        occ_remove_default_buttons(dialog, new_focus);
    if (new_code & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON)) {
        MfcOccManagerSetDefaultButton(new_focus, TRUE);
        return;
    }
    MfcWindow *original = occ_find_dialog_item(dialog, occ_original_default_id(dialog));
    if ((MfcOccManagerGetDefBtnCode(original) & DLGC_UNDEFPUSHBUTTON) && IsWindowEnabled(original->handle))
        MfcOccManagerSetDefaultButton(original, TRUE);
}

static BOOL occ_entry_enabled(const MfcControlSiteOrWnd *entry) {
    const HWND handle = site_or_wnd_handle(entry);
    if (handle)
        return IsWindowEnabled(handle);
    return entry->site && !(site_methods(entry->site)->get_style(entry->site) & WS_DISABLED);
}

// 從 start 之後找下一個助記鍵相符的項目：先在同一選項群組內，再循環走整份清單（略過停用項目）。
static MfcControlSiteOrWnd *occ_find_next_mnemonic(MfcWindow *dialog, MfcControlSiteOrWnd *start, MSG *message) {
    MfcControlSiteOrWnd *current = start;
    if (start) {
        const HWND handle = site_or_wnd_handle(start);
        MfcWindow *child = handle ? occ_child_control(dialog, MfcWindowFromHandle(handle)) : NULL;
        if (child)
            current = MfcAfxFindSiteOrWnd(dialog, child);
    }
    unsigned count = 0;
    for (MfcControlSiteOrWnd *item = MfcWindowGetNextDlgGroupItem(dialog, current); item;
         item = MfcWindowGetNextDlgGroupItem(dialog, item)) {
        if (item == start || ++count > occ_mnemonic_group_limit)
            break;
        if (MfcOccManagerIsMatchingMnemonicEntry(item, message))
            return item;
    }
    if (!dialog->control_container)
        return NULL;
    const MfcList *list = container_list(dialog->control_container);
    if (!list->head)
        return NULL;
    MfcControlSiteOrWnd *anchor = start;
    MfcListNode *cursor;
    if (start) {
        cursor = list->head;
        while (cursor && cursor->data != start)
            cursor = cursor->next;
        if (cursor)
            cursor = cursor->next;
    } else {
        anchor = list->head->data;
        cursor = list->head->next;
    }
    for (INT_PTR guard = 0; guard <= list->count; ++guard) {
        if (!cursor)
            cursor = list->head;
        MfcControlSiteOrWnd *entry = cursor->data;
        cursor = cursor->next;
        if (MfcOccManagerIsMatchingMnemonicEntry(entry, message) && occ_entry_enabled(entry))
            return entry;
        if (entry == anchor)
            break;
    }
    return NULL;
}

// 助記鍵的目標：標籤型控制項改把焦點交給其後的 Tab 項目；停用時繼續往後找，繞回第一個停用項目即停止。
static MfcControlSiteOrWnd *occ_next_mnemonic_entry(MfcWindow *dialog, MfcWindow *from, MSG *message) {
    MfcControlSiteOrWnd *start = MfcAfxFindSiteOrWnd(dialog, from);
    if (!start && dialog->control_container) {
        const MfcControlContainer *container = dialog->control_container;
        const HWND focus = GetFocus();
        for (MfcListNode *node = container_list(container)->head; node; node = node->next) {
            MfcControlSiteOrWnd *entry = node->data;
            if ((entry->site && (MfcControlSite *)entry->site == container->focus_site) ||
                (entry->window && entry->window == focus)) {
                start = entry;
                break;
            }
        }
    }
    MfcControlSiteOrWnd *first_disabled = NULL;
    for (unsigned attempt = 0; attempt < occ_mnemonic_attempts; ++attempt) {
        MfcControlSiteOrWnd *entry = occ_find_next_mnemonic(dialog, start, message);
        if (entry && MfcOccManagerIsLabelControlEntry(entry))
            entry = MfcWindowGetNextDlgTabItem(dialog, entry, FALSE);
        if (!entry)
            return NULL;
        if (occ_entry_enabled(entry))
            return entry;
        if (entry == first_disabled)
            return NULL;
        if (!first_disabled)
            first_disabled = entry;
        start = entry;
    }
    return NULL;
}

enum { occ_key_reject = 0, occ_key_handled = 1, occ_key_default = 2 };

static void occ_do_click_body(void *context) {
    MfcWindowInvokeHelper(context, occ_dispid_do_click, DISPATCH_METHOD, VT_EMPTY, NULL, NULL);
}

// Tab 與方向鍵移動焦點，Enter／Esc 觸發預設與取消按鈕；站台控制項由 OLE 控制項自行處理焦點與點按。
static int occ_dialog_key_down(MfcWindow *dialog, MfcWindow *focus, MfcWindow *target, MSG *message) {
    const DWORD code = occ_dialog_code(target, message);
    const WORD key = LOWORD(message->wParam);
    switch (key) {
    case VK_TAB: {
        if (code & DLGC_WANTTAB)
            return occ_key_default;
        const BOOL previous = GetKeyState(VK_SHIFT) < 0;
        MfcControlSiteOrWnd *item = MfcWindowGetNextDlgTabItem(dialog, NULL, previous);
        if (!item)
            return occ_key_default;
        if (item->site) {
            site_methods(item->site)->set_focus_message(item->site, message);
            return occ_key_handled;
        }
        MfcWindow *next = MfcWindowFromHandle(
            item->window ? item->window : GetNextDlgTabItem(dialog->handle, target ? target->handle : NULL, previous));
        if (next) {
            dialog->control_container->focus_site = NULL;
            occ_dialog_set_focus(next);
            MfcOccManagerUIDeactivateIfNecessary(focus, next);
        }
        return occ_key_handled;
    }
    case VK_LEFT:
    case VK_UP:
    case VK_RIGHT:
    case VK_DOWN: {
        if (occ_dialog_code(focus, message) & DLGC_WANTARROWS)
            return occ_key_default;
        const BOOL previous = key == VK_LEFT || key == VK_UP;
        MfcControlSiteOrWnd *item = previous ? MfcWindowGetPrevDlgGroupItem(dialog, NULL)
                                             : MfcWindowGetNextDlgGroupItem(dialog, NULL);
        if (!item)
            return occ_key_default;
        if (item->auto_radio)
            MfcWindowRemoveRadioCheckFromGroup(dialog, item);
        if (item->site) {
            site_methods(item->site)->set_focus_message(item->site, message);
            return occ_key_handled;
        }
        MfcWindow *next = MfcWindowFromHandle(
            item->window ? item->window : GetNextDlgGroupItem(dialog->handle, focus ? focus->handle : NULL, previous));
        if (!next)
            return occ_key_default;
        dialog->control_container->focus_site = NULL;
        occ_dialog_set_focus(next);
        if (item->auto_radio) {
            const LONG id = GetWindowLongW(next->handle, GWL_ID);
            SendMessageW(next->handle, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(dialog->handle, WM_COMMAND, MAKEWPARAM(LOWORD(id), BN_CLICKED), (LPARAM)next->handle);
            occ_dialog_set_focus(next);
        }
        return occ_key_handled;
    }
    case VK_RETURN:
    case VK_EXECUTE:
    case VK_ESCAPE:
    case VK_CANCEL: {
        MfcWindow *button;
        if (key == VK_RETURN || key == VK_EXECUTE) {
            if (code & DLGC_WANTALLKEYS)
                return occ_key_default;
            button = (MfcOccManagerGetDefBtnCode(focus) & DLGC_DEFPUSHBUTTON)
                ? focus
                : occ_find_dialog_item(dialog, occ_original_default_id(dialog));
        } else {
            button = occ_find_dialog_item(dialog, IDCANCEL);
        }
        if (!button)
            return occ_key_default;
        if (!IsWindowEnabled(button->handle)) {
            MessageBeep(0);
            return occ_key_default;
        }
        if (!button->control_site)
            return occ_key_default;
        MfcException *exception = mfc_call_guarded(occ_do_click_body, button, NULL);
        if (exception)
            MfcExceptionDelete(exception);
        return occ_key_handled;
    }
    default:
        return occ_key_default;
    }
}

// 字元訊息：把助記鍵交給相符的 OLE 控制項；Alt 組合（WM_SYSCHAR）只在按住 Alt 或沒有焦點時處理。
static int occ_dialog_character(MfcWindow *dialog, MfcWindow *focus, MfcWindow *target, MSG *message) {
    const WORD key = LOWORD(message->wParam);
    if (message->message == WM_SYSCHAR && ((!focus && GetKeyState(VK_MENU) >= 0) || key == L' '))
        return occ_key_default;
    const DWORD code = occ_dialog_code(target, message);
    if (message->message == WM_CHAR && (code & (DLGC_WANTCHARS | DLGC_WANTALLKEYS)))
        return occ_key_default;
    if (key == VK_TAB && (code & DLGC_WANTTAB))
        return occ_key_default;
    if (key == L' ')
        return occ_key_reject;
    MfcControlSiteOrWnd *entry = occ_next_mnemonic_entry(dialog, target, message);
    if (!entry || !entry->site)
        return occ_key_default;
    MfcOleControlSiteSendMnemonic(entry->site, message);
    return occ_key_handled;
}

// 含 OLE 控制項的對話方塊訊息：先讓 UI 啟用中的控制項轉譯快速鍵，再處理鍵盤瀏覽；其餘交給系統，
// 最後依焦點變化調整 UI 啟用與預設按鈕。
BOOL MFC_THISCALL MfcOccManagerIsDialogMessage(MfcOccManager *occ, MfcWindow *dialog, MSG *message) {
    (void)occ;
    MFC_ENSURE(dialog && message);
    const HWND dialog_handle = dialog->handle;
    const UINT code = message->message;
    const HWND focus_handle = GetFocus();
    MfcWindow *focus = MfcWindowFromHandle(focus_handle);
    if (focus && ((code >= 0x0100 && code <= 0x0109) || (code >= 0x0200 && code <= 0x0209))) {
        MfcWindow *owner = focus;
        while (owner && !owner->control_site) {
            MfcWindow *parent = MfcWindowFromHandle(GetParent(owner->handle));
            if (parent == dialog)
                break;
            owner = parent;
        }
        MfcOleControlSite *site = window_site(owner);
        if (site && site->active_object &&
            site->active_object->lpVtbl->TranslateAccelerator(site->active_object, message) == S_OK)
            return TRUE;
        if (site && (code == WM_KEYDOWN || code == WM_KEYUP || code == WM_CHAR)) {
            const WORD key = LOWORD(message->wParam);
            if ((key == VK_RETURN && (site->control_info.dwFlags & CTRLINFO_EATS_RETURN)) ||
                (key == VK_ESCAPE && (site->control_info.dwFlags & CTRLINFO_EATS_ESCAPE)))
                return FALSE;
        }
    }
    MfcWindow *target = MfcWindowFromHandle(message->hwnd);
    int result = occ_key_default;
    if (code == WM_KEYDOWN)
        result = occ_dialog_key_down(dialog, focus, target, message);
    else if (code == WM_CHAR || code == WM_SYSCHAR)
        result = occ_dialog_character(dialog, focus, target, message);
    if (result == occ_key_reject)
        return FALSE;
    BOOL handled = result == occ_key_handled;
    if (result == occ_key_default && !(dialog->flags & occ_wf_skip_system_dialog)) {
        handled = IsDialogMessageW(dialog_handle, message);
        if (handled) {
            MfcWindow *now = MfcWindowFromHandle(GetFocus());
            if (now != focus)
                MfcOccManagerUIActivateControl(now);
        }
    }
    if (IsWindow(focus_handle))
        MfcOccManagerUIDeactivateIfNecessary(focus, MfcWindowFromHandle(GetFocus()));
    if (IsWindow(dialog_handle))
        occ_check_default_push_button(dialog, focus, MfcWindowFromHandle(GetFocus()));
    return handled;
}

// COccManager 的虛擬表與行程預設實例；AfxEnableControlContainer(NULL) 安裝預設實例。
static void *MFC_THISCALL occ_manager_delete(MfcOccManager *occ, UINT flags);
static const MfcOccManagerMethods occ_manager_methods = {
    .destroy = occ_manager_delete,
    .on_event = MfcOccManagerOnEvent,
    .create_container = MfcOccManagerCreateContainer,
    .create_site_info = MfcOccManagerCreateSite,
    .create_site = (MfcOleControlSite *(MFC_THISCALL *)(MfcOccManager *, MfcControlContainer *))MfcDefault_zero_4,
    .pre_create_dialog = MfcOccManagerPreCreateDialog,
    .post_create_dialog = MfcOccManagerPostCreateDialog,
    .split_dialog_template = MfcOccManagerSplitDialogTemplate,
    .create_dialog_controls_data = MfcOccManagerCreateDlgControlsData,
    .create_dialog_controls = MfcOccManagerCreateDlgControls,
    .is_dialog_message = MfcOccManagerIsDialogMessage,
};

static MfcOccManager occ_default_manager = {(const MfcOccManagerVtable *)(const void *)&occ_manager_methods};

static void *MFC_THISCALL occ_manager_delete(MfcOccManager *occ, UINT flags) {
    if ((flags & 1) && occ != &occ_default_manager)
        MfcOperatorDelete(occ);
    return occ;
}

void __cdecl AfxEnableControlContainer(MfcOccManager *occ) {
    AfxGetModuleState()->occ_manager = occ ? occ : &occ_default_manager;
}

// ---- CWnd 的 OLE 控制項建立 ----

typedef struct OccCreateContainerCall {
    MfcOccManager *occ;
    MfcWindow *window;
    MfcControlContainer *container;
} OccCreateContainerCall;

static void occ_create_container_body(void *context) {
    OccCreateContainerCall *call = context;
    call->container = occ_methods(call->occ)->create_container(call->occ, call->window);
}

// 第一次需要時建立控制項容器（視窗覆寫的 CreateControlContainer 優先），並把 WS_CHILD 祖先都標成
// 控制項容器，讓其 IsDialogMessage 經由 COccManager 處理。
BOOL MFC_THISCALL MfcWindowInitControlContainer(MfcWindow *window, BOOL from_resource) {
    if (!window->control_container) {
        const BOOL allowed = window->vtable->create_control_container
            ? window->vtable->create_control_container(window, &window->control_container)
            : TRUE;
        MfcOccManager *occ = AfxGetModuleState()->occ_manager;
        if (allowed && !window->control_container && occ) {
            OccCreateContainerCall call = {occ, window, NULL};
            MfcException *exception = mfc_call_guarded(occ_create_container_body, &call, NULL);
            if (exception)
                MfcExceptionDelete(exception);
            else
                window->control_container = call.container;
        }
        if (!from_resource && window->control_container) {
            MfcOccDialogInfo *info =
                window->vtable->get_occ_dialog_info ? window->vtable->get_occ_dialog_info(window) : NULL;
            container_methods(window->control_container)->fill_list_sites_or_windows(window->control_container, info);
        }
    }
    if (window->control_container) {
        for (MfcWindow *current = window; current && !(current->flags & MFC_WF_OLECTLCONTAINER);) {
            __atomic_fetch_or(&current->flags, MFC_WF_OLECTLCONTAINER, __ATOMIC_RELEASE);
            MfcWindow *parent = MfcWindowFromHandle(GetParent(current->handle));
            if (!parent || !(GetWindowLongW(parent->handle, GWL_STYLE) & WS_CHILD))
                break;
            current = parent;
        }
    }
    return window->control_container != NULL;
}

BOOL MFC_THISCALL MfcWindowCreateControlPoint(MfcWindow *control, REFCLSID clsid, LPCWSTR name, DWORD style,
                                             const POINT *point, const SIZE *size, MfcWindow *parent, UINT id,
                                             MfcFile *persist, BOOL storage, BSTR license) {
    if (!parent || !MfcWindowInitControlContainer(parent, FALSE))
        return FALSE;
    return MfcOleControlContainerCreateControlPoint(parent->control_container, control, clsid, name, style, point,
                                                    size, id, persist, storage, license, NULL);
}

BOOL MFC_THISCALL MfcWindowCreateControlRect(MfcWindow *control, REFCLSID clsid, LPCWSTR name, DWORD style,
                                            const RECT *rect, MfcWindow *parent, UINT id, MfcFile *persist,
                                            BOOL storage, BSTR license) {
    const POINT point = {rect->left, rect->top};
    const SIZE size = {rect->right - rect->left, rect->bottom - rect->top};
    return MfcWindowCreateControlPoint(control, clsid, name, style, &point, &size, parent, id, persist, storage,
                                       license);
}

BOOL MFC_THISCALL MfcWindowCreateControlProgId(MfcWindow *control, LPCWSTR class_name, LPCWSTR name, DWORD style,
                                              const RECT *rect, MfcWindow *parent, UINT id, MfcFile *persist,
                                              BOOL storage, BSTR license) {
    CLSID clsid;
    if (FAILED(AfxGetClassIDFromString(class_name, &clsid)))
        return FALSE;
    return MfcWindowCreateControlRect(control, &clsid, name, style, rect, parent, id, persist, storage, license);
}

BOOL MFC_THISCALL MfcWindowCreateControlInfo(MfcWindow *control, const MfcControlCreationInfo *info, DWORD style,
                                            const POINT *point, const SIZE *size, MfcWindow *parent, UINT id) {
    if (!parent || !MfcWindowInitControlContainer(parent, FALSE))
        return FALSE;
    return MfcOleControlContainerCreateControlInfo(parent->control_container, control, info, style, point, size, id);
}

IUnknown *MFC_THISCALL MfcWindowGetControlUnknown(const MfcWindow *window) {
    const MfcOleControlSite *site = window_site(window);
    return site ? (IUnknown *)site->object : NULL;
}

// ---- 資料繫結：CDataBoundProperty、資料來源控制項與站台的資料通知介面 ----
// 資料來源控制項有兩種：提供 DataSource 的 OLE DB 控制項（列位置＋資料列集），以及只提供 IVBDSC 的舊式游標控制項。
// 預設屬性繫結（簡單繫結）把目前列的欄位值送到控制項屬性並寫回修改；游標繫結屬性（複雜繫結）把資料來源交給控制項。

enum {
    occ_dsc_reason_close = 1,
    occ_dsc_reason_commit = 2,
    occ_dsc_reason_delete = 3,
    occ_dsc_reason_edit = 4,
    occ_dsc_reason_insert = 5,
    occ_dsc_reason_modify = 6,
    occ_dsc_reason_move = 7,
    occ_dsc_state_ok_to_do = 1,
    occ_dsc_state_cancelled = 2,
    occ_dsc_state_sync_before = 3,
    occ_dsc_state_about_to_do = 4,
    occ_dsc_state_failed_to_do = 5,
    occ_dsc_state_sync_after = 6,
    occ_dsc_state_did_event = 7,
    occ_dbevent_current_row = 0x01,
    occ_dbevent_current_data = 0x02,
    occ_dbevent_bound_data = 0x80,
    occ_dbreason_inserted = 2,
    occ_dbreason_modified = 3,
    occ_dbreason_add_new = 20,
    occ_dbreason_set_column = 30,
    occ_dbreason_edit = 31,
    occ_cursor_kind_guid_name = 0,
    occ_cursor_kind_guid_number = 1,
    occ_cursor_kind_name = 2,
    occ_cursor_bind_default = 0,
    occ_cursor_bind_variant = 1,
    occ_cursor_type_column_id = 507,
    occ_cursor_fetch_callee_allocates = 1,
    occ_cursor_edit_none = 1,
    occ_cursor_begin_edit = 1,
    occ_cursor_info_value = 0x10,
    occ_cursor_bookmark_current = 1,
    occ_cursor_column_id_number = 7,
    occ_cursor_column_name_number = 16,
};

_Static_assert(DBREASON_ROW_ACTIVATE == 4 && DBREASON_ROW_DELETE == 6 && DBREASON_ROW_INSERT == 8 &&
                   DBREASON_ROW_UPDATE == 13 && DBREASON_ROWSET_CHANGED == 14 && DBEVENTPHASE_DIDEVENT == 4,
               "OLE DB 通知列舉");

// 舊式游標通知原因（1～31）對應的 DSCREASON；0 表示不轉成事件。
static const BYTE occ_dbreason_to_dsc[31] = {3, 5, 6, 0, 0, 7, 7, 7, 6, 6, 7, 7, 0, 0, 7, 7,
                                             0, 0, 7, 5, 7, 0, 6, 2, 1, 0, 0, 0, 0, 0, 4};

static const GUID occ_iid_data_source = {0x7c0ffab3, 0xcd84, 0x11d0, {0x94, 0x9a, 0x00, 0xa0, 0xc9, 0x11, 0x10, 0xed}};
static const GUID occ_iid_vb_dsc = {0x1ab42240, 0x8c70, 0x11ce, {0x94, 0x21, 0x00, 0xaa, 0x00, 0x62, 0xbe, 0x57}};
static const GUID occ_iid_cursor = {0x9f6aa700, 0xd188, 0x11cd, {0xad, 0x48, 0x00, 0xaa, 0x00, 0x3c, 0x9c, 0xb6}};
static const GUID occ_iid_cursor_move = {0xacff0690, 0xd188, 0x11cd, {0xad, 0x48, 0x00, 0xaa, 0x00, 0x3c, 0x9c, 0xb6}};
static const GUID occ_iid_cursor_update_row = {0xd14216a0, 0xd188, 0x11cd, {0xad, 0x48, 0x00, 0xaa, 0x00, 0x3c, 0x9c, 0xb6}};
static const GUID occ_iid_bound_object = {0x9bfbbc00, 0xeff1, 0x101a, {0x84, 0xed, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07}};
static const GUID occ_cursor_metadata_guid = {0xfe284700, 0xd188, 0x11cd, {0xad, 0x48, 0x00, 0xaa, 0x00, 0x3c, 0x9c, 0xb6}};

// 舊式游標介面（ICursor／ICursorMove／ICursorUpdateARow／IVBDSC／IBoundObject）的 x86 版面。
typedef struct OccCursorColumnId {
    GUID guid;
    DWORD kind;
    union {
        LONG number;
        LPOLESTR name;
    };
} OccCursorColumnId;

typedef struct OccCursorBinding {
    OccCursorColumnId column;
    ULONG data_offset, max_length, var_length_offset, info_offset;
    DWORD binding, data_type;
} OccCursorBinding;

typedef struct OccCursorFetch {
    ULONG requested;
    DWORD flags;
    void *data, *var_data;
    ULONG var_size, returned;
} OccCursorFetch;

typedef struct OccCursorBindParams {
    ULONG max_length;
    DWORD binding, data_type;
    ULONG var_length;
    DWORD info;
    void *data;
} OccCursorBindParams;

// 中繼資料游標的一列：欄位識別與 ANSI 欄名。
typedef struct OccCursorMetaRow {
    OccCursorColumnId id;
    DWORD id_info;
    LPSTR name;
    DWORD name_info, reserved;
} OccCursorMetaRow;

_Static_assert(sizeof(OccCursorColumnId) == 24 && sizeof(OccCursorBinding) == 48 && sizeof(OccCursorFetch) == 24 &&
                   sizeof(OccCursorBindParams) == 24 && sizeof(OccCursorMetaRow) == 40,
               "x86 舊式游標結構");

typedef struct OccCursor OccCursor;
typedef struct OccCursorVtbl {
    HRESULT(WINAPI *QueryInterface)(OccCursor *, REFIID, void **);
    ULONG(WINAPI *AddRef)(OccCursor *);
    ULONG(WINAPI *Release)(OccCursor *);
    HRESULT(WINAPI *GetColumnsCursor)(OccCursor *, REFIID, IUnknown **, ULONG *);
    HRESULT(WINAPI *SetBindings)(OccCursor *, ULONG, OccCursorBinding *, ULONG, DWORD);
    HRESULT(WINAPI *GetBindings)(OccCursor *, ULONG *, OccCursorBinding **, ULONG *);
    HRESULT(WINAPI *GetNextRows)(OccCursor *, LARGE_INTEGER, OccCursorFetch *);
    HRESULT(WINAPI *Requery)(OccCursor *);
    HRESULT(WINAPI *Move)(OccCursor *, ULONG, void *, LARGE_INTEGER, OccCursorFetch *);
} OccCursorVtbl;
struct OccCursor {
    const OccCursorVtbl *lpVtbl;
};

typedef struct OccCursorUpdate OccCursorUpdate;
typedef struct OccCursorUpdateVtbl {
    HRESULT(WINAPI *QueryInterface)(OccCursorUpdate *, REFIID, void **);
    ULONG(WINAPI *AddRef)(OccCursorUpdate *);
    ULONG(WINAPI *Release)(OccCursorUpdate *);
    HRESULT(WINAPI *BeginUpdate)(OccCursorUpdate *, DWORD);
    HRESULT(WINAPI *SetColumn)(OccCursorUpdate *, OccCursorColumnId *, OccCursorBindParams *);
    HRESULT(WINAPI *GetColumn)(OccCursorUpdate *, OccCursorColumnId *, OccCursorBindParams *, DWORD *);
    HRESULT(WINAPI *GetEditMode)(OccCursorUpdate *, DWORD *);
    HRESULT(WINAPI *Update)(OccCursorUpdate *, void *, void *, void *);
} OccCursorUpdateVtbl;
struct OccCursorUpdate {
    const OccCursorUpdateVtbl *lpVtbl;
};

typedef struct OccVbDsc OccVbDsc;
typedef struct OccVbDscVtbl {
    HRESULT(WINAPI *QueryInterface)(OccVbDsc *, REFIID, void **);
    ULONG(WINAPI *AddRef)(OccVbDsc *);
    ULONG(WINAPI *Release)(OccVbDsc *);
    HRESULT(WINAPI *CancelUnload)(OccVbDsc *, BOOL *);
    HRESULT(WINAPI *Error)(OccVbDsc *, DWORD, BOOL *);
    HRESULT(WINAPI *CreateCursor)(OccVbDsc *, OccCursor **);
} OccVbDscVtbl;
struct OccVbDsc {
    const OccVbDscVtbl *lpVtbl;
};

typedef struct OccBoundObject OccBoundObject;
typedef struct OccBoundObjectVtbl {
    HRESULT(WINAPI *QueryInterface)(OccBoundObject *, REFIID, void **);
    ULONG(WINAPI *AddRef)(OccBoundObject *);
    ULONG(WINAPI *Release)(OccBoundObject *);
    HRESULT(WINAPI *OnSourceChanged)(OccBoundObject *, DISPID, BOOL, BOOL *);
    HRESULT(WINAPI *IsDirty)(OccBoundObject *, DISPID);
} OccBoundObjectVtbl;
struct OccBoundObject {
    const OccBoundObjectVtbl *lpVtbl;
};

// DBNOTIFYREASON：原因碼與兩個 VARIANT 參數。
typedef struct OccDbNotifyReason {
    DWORD reason;
    DWORD padding;
    VARIANT first, second;
} OccDbNotifyReason;

_Static_assert(sizeof(OccDbNotifyReason) == 40, "x86 DBNOTIFYREASON");

// CDataBoundProperty（sizeof 28）：游標繫結屬性的單向鏈結，新項目放在鏈頭。
struct MfcDataBoundProperty {
    MfcOleControlSite *client_site;
    WORD control_id;
    DISPID dispid;
    MfcOleControlSite *dsc_site;
    BOOL owner_transfer_out;
    DWORD reserved;
    MfcDataBoundProperty *next;
};

_Static_assert(sizeof(MfcDataBoundProperty) == 28 && offsetof(MfcDataBoundProperty, dispid) == 8 &&
                   offsetof(MfcDataBoundProperty, dsc_site) == 12 && offsetof(MfcDataBoundProperty, next) == 24,
               "x86 CDataBoundProperty");

typedef struct OccDscLink {
    struct OccDscLink *next;
    void *item;
} OccDscLink;

typedef struct OccDscColumn {
    WCHAR *name;
    DBORDINAL ordinal;
    BOOL readable;
    OccCursorColumnId cursor_id;
    OccDscLink *sites;
} OccDscColumn;

typedef struct OccDscCell {
    VARIANT value;
    DBSTATUS status;
    DWORD padding;
} OccDscCell;

typedef struct MfcDataSourceControl MfcDataSourceControl;

// 列位置改變的接收端：生命期跟隨資料來源控制項，解構前先取消連線。
typedef struct OccDscPositionSink {
    const void *const *vtable;
    MfcDataSourceControl *dsc;
} OccDscPositionSink;

struct MfcDataSourceControl {
    MfcOleControlSite *site;
    DataSource *data_source;
    IRowPosition *row_position;
    IRowset *rowset;
    IAccessor *accessor;
    IRowsetChange *rowset_change;
    HACCESSOR row_accessor;
    HROW current_row;
    DWORD rowset_cookie, position_cookie;
    OccDscPositionSink position_sink;
    OccCursor *cursor_move;
    OccCursorUpdate *cursor_update;
    ULONG column_count;
    OccDscColumn *columns;
    OccDscCell *cells;
    VARIANT *cursor_values;
    OccCursorBinding *cursor_bindings;
    ULONG cursor_value_count;
    OccDscLink *cursor_properties;
    BOOL updating;
};

static void *dsc_allocate(size_t count, size_t size) {
    void *memory = calloc(count ? count : 1, size);
    if (!memory)
        AfxThrowMemoryException();
    return memory;
}

static void dsc_link_add(OccDscLink **list, void *item) {
    OccDscLink *link = dsc_allocate(1, sizeof(*link));
    link->item = item;
    while (*list)
        list = &(*list)->next;
    *list = link;
}

static BOOL dsc_link_remove(OccDscLink **list, const void *item) {
    for (; *list; list = &(*list)->next) {
        if ((*list)->item == item) {
            OccDscLink *link = *list;
            *list = link->next;
            free(link);
            return TRUE;
        }
    }
    return FALSE;
}

static void dsc_link_clear(OccDscLink **list) {
    while (*list) {
        OccDscLink *link = *list;
        *list = link->next;
        free(link);
    }
}

static WCHAR *dsc_copy_text(const WCHAR *text) {
    const size_t length = text ? wcslen(text) : 0;
    WCHAR *copy = dsc_allocate(length + 1, sizeof(WCHAR));
    if (length)
        memcpy(copy, text, length * sizeof(WCHAR));
    return copy;
}

static WCHAR *dsc_copy_ansi(const char *text) {
    const int length = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
    WCHAR *copy = dsc_allocate(length > 0 ? (size_t)length : 1, sizeof(WCHAR));
    if (length > 0)
        MultiByteToWideChar(CP_ACP, 0, text, -1, copy, length);
    return copy;
}

// 站台的預設繫結欄位尚未解析時存放列來源控制項 ID（小整數），解析後才是資料來源站台指標。
static MfcOleControlSite *site_bound_dsc(const MfcOleControlSite *site) {
    return (UINT_PTR)site->dsc_site >= 0x10000 ? site->dsc_site : NULL;
}

static HRESULT dsc_update_cursor(MfcDataSourceControl *dsc);
static IUnknown *dsc_cursor(MfcDataSourceControl *dsc, BOOL *owned);
static void dsc_bind_property(MfcDataSourceControl *dsc, MfcDataBoundProperty *property, BOOL bind);

// ---- CDataBoundProperty ----

MfcDataBoundProperty *MFC_THISCALL MfcDataBoundPropertyConstruct(MfcDataBoundProperty *property,
                                                                MfcDataBoundProperty *previous, DISPID dispid,
                                                                WORD control) {
    property->client_site = NULL;
    property->control_id = control;
    property->dispid = dispid;
    property->dsc_site = NULL;
    property->owner_transfer_out = FALSE;
    property->reserved = 0;
    property->next = previous;
    return property;
}

MfcDataBoundProperty *MFC_THISCALL MfcDataBoundPropertyGetNext(MfcDataBoundProperty *property) {
    return property->next;
}

void MFC_THISCALL MfcDataBoundPropertySetClientSite(MfcDataBoundProperty *property, MfcOleControlSite *site) {
    property->client_site = site;
}

static MfcDataBoundProperty *bound_property_new(MfcDataBoundProperty *previous, DISPID dispid, WORD control) {
    return MfcDataBoundPropertyConstruct(dsc_allocate(1, sizeof(MfcDataBoundProperty)), previous, dispid, control);
}

static void bound_property_delete_chain(MfcDataBoundProperty *chain) {
    while (chain) {
        MfcDataBoundProperty *next = chain->next;
        free(chain);
        chain = next;
    }
}

// 取得資料來源給繫結屬性：OLE DB 來源回傳 DataSource（借用參照），舊式游標回傳新參照。
static IUnknown *bound_property_cursor(MfcDataBoundProperty *property, BOOL *owned) {
    *owned = FALSE;
    MfcOleControlSite *source = property->dsc_site;
    if (!source)
        return NULL;
    site_methods(source)->enable_dsc(source);
    MfcDataSourceControl *dsc = source->data_source;
    if (!dsc)
        return NULL;
    dsc_bind_property(dsc, property, TRUE);
    return dsc_cursor(dsc, owned);
}

IUnknown *MFC_THISCALL MfcDataBoundPropertyGetCursor(MfcDataBoundProperty *property) {
    BOOL owned;
    return bound_property_cursor(property, &owned);
}

// 通知控制項繫結來源已改變：實作 IBoundObject 的控制項自行處理，其餘以屬性設定交出資料來源。
void MFC_THISCALL MfcDataBoundPropertyNotify(MfcDataBoundProperty *property) {
    if (property->dispid == occ_dispid_default_binding)
        return;
    MfcOleControlSite *client = property->client_site;
    MFC_ENSURE(client);
    if (!client->object)
        return;
    OccBoundObject *bound = NULL;
    if (SUCCEEDED(occ_query((IUnknown *)client->object, &occ_iid_bound_object, (void **)&bound)) && bound) {
        bound->lpVtbl->OnSourceChanged(bound, property->dispid, property->dsc_site != NULL,
                                       &property->owner_transfer_out);
        bound->lpVtbl->Release(bound);
        return;
    }
    BOOL owned;
    IUnknown *cursor = bound_property_cursor(property, &owned);
    if (!cursor)
        return;
    const VARTYPE type = property->dsc_site && property->dsc_site->data_source ? (VARTYPE)(VT_UNKNOWN | 0x8000)
                                                                               : (VARTYPE)VT_UNKNOWN;
    site_methods(client)->set_property(client, property->dispid, type, cursor);
    if (owned)
        cursor->lpVtbl->Release(cursor);
}

void MFC_THISCALL MfcDataBoundPropertySetDSCSite(MfcDataBoundProperty *property, MfcOleControlSite *site) {
    if (property->dsc_site == site)
        return;
    property->dsc_site = site;
    MfcDataBoundPropertyNotify(property);
}

void MFC_THISCALL MfcDataBoundPropertyRemoveSource(MfcDataBoundProperty *property) {
    property->dsc_site = NULL;
    MfcDataBoundPropertyNotify(property);
}

// ---- 資料來源控制項：欄位、目前列與控制項值 ----

static void dsc_clear_cells(MfcDataSourceControl *dsc) {
    for (ULONG index = 0; dsc->cells && index < dsc->column_count; ++index) {
        VariantClear(&dsc->cells[index].value);
        dsc->cells[index].status = DBSTATUS_S_ISNULL;
    }
    for (ULONG index = 0; dsc->cursor_values && index < dsc->cursor_value_count; ++index)
        VariantClear(&dsc->cursor_values[index]);
}

static void dsc_free_cursor_id(OccCursorColumnId *id) {
    if (id->kind != occ_cursor_kind_guid_number && id->name)
        CoTaskMemFree(id->name);
    memset(id, 0, sizeof(*id));
}

static BOOL dsc_copy_cursor_id(OccCursorColumnId *target, const OccCursorColumnId *source) {
    memset(target, 0, sizeof(*target));
    target->kind = source->kind;
    if (source->kind == occ_cursor_kind_guid_name || source->kind == occ_cursor_kind_guid_number)
        target->guid = source->guid;
    if (source->kind == occ_cursor_kind_guid_number) {
        target->number = source->number;
        return TRUE;
    }
    if (source->kind != occ_cursor_kind_guid_name && source->kind != occ_cursor_kind_name)
        return FALSE;
    const size_t length = source->name ? wcslen(source->name) : 0;
    target->name = CoTaskMemAlloc((length + 1) * sizeof(WCHAR));
    if (!target->name)
        return FALSE;
    if (length)
        memcpy(target->name, source->name, length * sizeof(WCHAR));
    target->name[length] = 0;
    return TRUE;
}

// 欄位與其繫結站台一起釋放；站台清單回傳給呼叫端以便重新繫結。
static OccDscLink *dsc_free_columns(MfcDataSourceControl *dsc) {
    OccDscLink *sites = NULL;
    dsc_clear_cells(dsc);
    for (ULONG index = 0; dsc->columns && index < dsc->column_count; ++index) {
        OccDscColumn *column = &dsc->columns[index];
        while (column->sites) {
            OccDscLink *link = column->sites;
            column->sites = link->next;
            link->next = sites;
            sites = link;
        }
        free(column->name);
        dsc_free_cursor_id(&column->cursor_id);
    }
    free(dsc->columns);
    free(dsc->cells);
    dsc->columns = NULL;
    dsc->cells = NULL;
    dsc->column_count = 0;
    return sites;
}

static void dsc_free_cursor_bindings(MfcDataSourceControl *dsc) {
    for (ULONG index = 0; dsc->cursor_values && index < dsc->cursor_value_count; ++index)
        VariantClear(&dsc->cursor_values[index]);
    free(dsc->cursor_values);
    free(dsc->cursor_bindings);
    dsc->cursor_values = NULL;
    dsc->cursor_bindings = NULL;
    dsc->cursor_value_count = 0;
}

static void dsc_release_row(MfcDataSourceControl *dsc) {
    if (dsc->current_row != DB_NULL_HROW && dsc->rowset)
        dsc->rowset->lpVtbl->ReleaseRows(dsc->rowset, 1, &dsc->current_row, NULL, NULL, NULL);
    dsc->current_row = DB_NULL_HROW;
}

// 每個可讀欄位以 VARIANT 加狀態繫結；無法轉成 VARIANT 的欄位排除後重建一次。
static HRESULT dsc_create_row_accessor(MfcDataSourceControl *dsc) {
    if (dsc->row_accessor && dsc->accessor)
        dsc->accessor->lpVtbl->ReleaseAccessor(dsc->accessor, dsc->row_accessor, NULL);
    dsc->row_accessor = 0;
    if (!dsc->accessor || !dsc->column_count)
        return S_FALSE;
    DBBINDING *bindings = dsc_allocate(dsc->column_count, sizeof(DBBINDING));
    DBBINDSTATUS *status = dsc_allocate(dsc->column_count, sizeof(DBBINDSTATUS));
    ULONG *columns = dsc_allocate(dsc->column_count, sizeof(ULONG));
    HRESULT result = E_FAIL;
    for (int attempt = 0; attempt < 2; ++attempt) {
        ULONG count = 0;
        for (ULONG index = 0; index < dsc->column_count; ++index) {
            if (!dsc->columns[index].readable)
                continue;
            DBBINDING *binding = &bindings[count];
            memset(binding, 0, sizeof(*binding));
            binding->iOrdinal = dsc->columns[index].ordinal;
            binding->obValue = index * sizeof(OccDscCell) + offsetof(OccDscCell, value);
            binding->obStatus = index * sizeof(OccDscCell) + offsetof(OccDscCell, status);
            binding->dwPart = DBPART_VALUE | DBPART_STATUS;
            binding->dwMemOwner = DBMEMOWNER_CLIENTOWNED;
            binding->eParamIO = DBPARAMIO_NOTPARAM;
            binding->cbMaxLen = sizeof(VARIANT);
            binding->wType = DBTYPE_VARIANT;
            columns[count++] = index;
        }
        if (!count) {
            result = S_FALSE;
            break;
        }
        memset(status, 0, dsc->column_count * sizeof(DBBINDSTATUS));
        result = dsc->accessor->lpVtbl->CreateAccessor(dsc->accessor, DBACCESSOR_ROWDATA, count, bindings,
                                                       dsc->column_count * sizeof(OccDscCell), &dsc->row_accessor,
                                                       status);
        if (result != DB_E_ERRORSOCCURRED)
            break;
        dsc->row_accessor = 0;
        for (ULONG index = 0; index < count; ++index)
            if (status[index] != DBBINDSTATUS_OK)
                dsc->columns[columns[index]].readable = FALSE;
    }
    if (FAILED(result))
        dsc->row_accessor = 0;
    free(columns);
    free(status);
    free(bindings);
    return result;
}

static void dsc_bind_site(MfcDataSourceControl *dsc, MfcOleControlSite *site, BOOL bind);

// 資料列集的欄位（略過書籤欄）建立成欄位表與讀取緩衝區；舊欄位上的站台依欄名重新繫結。
static HRESULT dsc_load_rowset_columns(MfcDataSourceControl *dsc) {
    OccDscLink *sites = dsc_free_columns(dsc);
    IColumnsInfo *info = NULL;
    DBORDINAL count = 0;
    DBCOLUMNINFO *infos = NULL;
    OLECHAR *strings = NULL;
    HRESULT result = occ_query((IUnknown *)dsc->rowset, &IID_IColumnsInfo, (void **)&info);
    if (SUCCEEDED(result) && info) {
        result = info->lpVtbl->GetColumnInfo(info, &count, &infos, &strings);
        info->lpVtbl->Release(info);
    } else if (SUCCEEDED(result))
        result = E_NOINTERFACE;
    if (SUCCEEDED(result) && infos) {
        ULONG data_columns = 0;
        for (DBORDINAL index = 0; index < count; ++index)
            if (infos[index].iOrdinal && !(infos[index].dwFlags & DBCOLUMNFLAGS_ISBOOKMARK))
                ++data_columns;
        dsc->columns = dsc_allocate(data_columns, sizeof(OccDscColumn));
        dsc->cells = dsc_allocate(data_columns, sizeof(OccDscCell));
        for (DBORDINAL index = 0; index < count; ++index) {
            if (!infos[index].iOrdinal || (infos[index].dwFlags & DBCOLUMNFLAGS_ISBOOKMARK))
                continue;
            OccDscColumn *column = &dsc->columns[dsc->column_count];
            column->name = dsc_copy_text(infos[index].pwszName);
            column->ordinal = infos[index].iOrdinal;
            column->readable = TRUE;
            dsc->cells[dsc->column_count].status = DBSTATUS_S_ISNULL;
            ++dsc->column_count;
        }
    }
    CoTaskMemFree(infos);
    CoTaskMemFree(strings);
    if (SUCCEEDED(result))
        result = dsc_create_row_accessor(dsc);
    while (sites) {
        OccDscLink *link = sites;
        sites = link->next;
        MfcOleControlSite *site = link->item;
        free(link);
        dsc_bind_site(dsc, site, TRUE);
    }
    return result;
}

static DWORD dsc_advise(IUnknown *source, REFIID iid, void *sink) {
    IConnectionPointContainer *points = NULL;
    if (FAILED(occ_query(source, &IID_IConnectionPointContainer, (void **)&points)) || !points)
        return 0;
    DWORD cookie = 0;
    IConnectionPoint *point = NULL;
    if (SUCCEEDED(points->lpVtbl->FindConnectionPoint(points, iid, &point)) && point) {
        if (FAILED(point->lpVtbl->Advise(point, (IUnknown *)sink, &cookie)))
            cookie = 0;
        point->lpVtbl->Release(point);
    }
    points->lpVtbl->Release(points);
    return cookie;
}

static void dsc_unadvise(IUnknown *source, REFIID iid, DWORD *cookie) {
    IConnectionPointContainer *points = NULL;
    if (*cookie && SUCCEEDED(occ_query(source, &IID_IConnectionPointContainer, (void **)&points)) && points) {
        IConnectionPoint *point = NULL;
        if (SUCCEEDED(points->lpVtbl->FindConnectionPoint(points, iid, &point)) && point) {
            point->lpVtbl->Unadvise(point, *cookie);
            point->lpVtbl->Release(point);
        }
        points->lpVtbl->Release(points);
    }
    *cookie = 0;
}

// OLE DB：由列位置取得資料列集，接上資料列集與列位置的通知，再建立欄位表。
static HRESULT dsc_rowset_metadata(MfcDataSourceControl *dsc) {
    IUnknown *unknown = NULL;
    HRESULT result = dsc->row_position->lpVtbl->GetRowset(dsc->row_position, &IID_IRowset, &unknown);
    if (SUCCEEDED(result) && !unknown)
        result = E_FAIL;
    if (FAILED(result))
        return result;
    result = occ_query(unknown, &IID_IRowset, (void **)&dsc->rowset);
    unknown->lpVtbl->Release(unknown);
    if (FAILED(result) || !dsc->rowset)
        return FAILED(result) ? result : E_NOINTERFACE;
    dsc->rowset_cookie = dsc_advise((IUnknown *)dsc->rowset, &IID_IRowsetNotify, (void *)&dsc->site->rowset_part);
    dsc->position_cookie = dsc_advise((IUnknown *)dsc->row_position, &IID_IRowPositionChange, &dsc->position_sink);
    if (FAILED(occ_query((IUnknown *)dsc->rowset, &IID_IRowsetChange, (void **)&dsc->rowset_change)))
        dsc->rowset_change = NULL;
    if (FAILED(occ_query((IUnknown *)dsc->rowset, &IID_IAccessor, (void **)&dsc->accessor)))
        dsc->accessor = NULL;
    return dsc_load_rowset_columns(dsc);
}

// 舊式游標：由中繼資料游標讀出每欄的識別與名稱。
static HRESULT dsc_cursor_metadata(MfcDataSourceControl *dsc) {
    IUnknown *unknown = NULL;
    ULONG rows = 0;
    HRESULT result = dsc->cursor_move->lpVtbl->GetColumnsCursor(dsc->cursor_move, &occ_iid_cursor, &unknown, &rows);
    if (FAILED(result) || !unknown)
        return FAILED(result) ? result : E_FAIL;
    OccCursor *metadata = (OccCursor *)(void *)unknown;
    OccCursorBinding bindings[2];
    memset(bindings, 0, sizeof(bindings));
    bindings[0].column.guid = bindings[1].column.guid = occ_cursor_metadata_guid;
    bindings[0].column.kind = bindings[1].column.kind = occ_cursor_kind_guid_number;
    bindings[0].column.number = occ_cursor_column_id_number;
    bindings[0].data_offset = offsetof(OccCursorMetaRow, id);
    bindings[0].var_length_offset = (ULONG)-1;
    bindings[0].info_offset = offsetof(OccCursorMetaRow, id_info);
    bindings[0].binding = occ_cursor_bind_default;
    bindings[0].data_type = occ_cursor_type_column_id;
    bindings[1].column.number = occ_cursor_column_name_number;
    bindings[1].data_offset = offsetof(OccCursorMetaRow, name);
    bindings[1].var_length_offset = (ULONG)-1;
    bindings[1].info_offset = offsetof(OccCursorMetaRow, name_info);
    bindings[1].binding = occ_cursor_bind_default;
    bindings[1].data_type = VT_LPSTR;
    result = metadata->lpVtbl->SetBindings(metadata, 2, bindings, sizeof(OccCursorMetaRow), 0);
    OccCursorFetch fetch = {rows, occ_cursor_fetch_callee_allocates, NULL, NULL, 0, 0};
    if (SUCCEEDED(result)) {
        LARGE_INTEGER skip;
        skip.QuadPart = 0;
        result = metadata->lpVtbl->GetNextRows(metadata, skip, &fetch);
    }
    if (SUCCEEDED(result) && fetch.data && fetch.returned) {
        OccDscLink *sites = dsc_free_columns(dsc);
        const OccCursorMetaRow *meta = fetch.data;
        dsc->columns = dsc_allocate(fetch.returned, sizeof(OccDscColumn));
        for (ULONG index = 0; index < fetch.returned; ++index) {
            OccDscColumn *column = &dsc->columns[dsc->column_count];
            if (!dsc_copy_cursor_id(&column->cursor_id, &meta[index].id))
                continue;
            column->name = meta[index].name ? dsc_copy_ansi(meta[index].name)
                                            : dsc_copy_text(column->cursor_id.kind != occ_cursor_kind_guid_number
                                                                ? column->cursor_id.name
                                                                : NULL);
            column->readable = TRUE;
            ++dsc->column_count;
        }
        while (sites) {
            OccDscLink *link = sites;
            sites = link->next;
            MfcOleControlSite *site = link->item;
            free(link);
            dsc_bind_site(dsc, site, TRUE);
        }
    }
    CoTaskMemFree(fetch.data);
    CoTaskMemFree(fetch.var_data);
    metadata->lpVtbl->Release(metadata);
    return result;
}

// CDataSourceControl::Initialize：先找 OLE DB 的列位置，否則以 IVBDSC 建立舊式游標。不可見的頂層視窗暫時在
// 螢幕外以不啟用方式顯示，讓需要可見才開啟資料的控制項完成連線，結束後還原位置與可見狀態。
static HRESULT dsc_initialize(MfcDataSourceControl *dsc) {
    MfcOleControlSite *site = dsc->site;
    IUnknown *object = (IUnknown *)site->object;
    if (!object)
        return E_FAIL;
    HWND anchor = site->window ? site->window : container_handle(site->container);
    HWND top = anchor ? GetAncestor(anchor, GA_ROOT) : NULL;
    RECT saved;
    const BOOL reveal = top && !IsWindowVisible(top) && GetWindowRect(top, &saved);
    if (reveal)
        SetWindowPos(top, NULL, occ_offscreen, occ_offscreen, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    HRESULT result = E_NOINTERFACE;
    if (SUCCEEDED(occ_query(object, &occ_iid_data_source, (void **)&dsc->data_source)) && dsc->data_source) {
        IUnknown *position = NULL;
        result = dsc->data_source->lpVtbl->getDataMember(dsc->data_source, NULL, &IID_IRowPosition, &position);
        if (SUCCEEDED(result) && position) {
            result = occ_query(position, &IID_IRowPosition, (void **)&dsc->row_position);
            position->lpVtbl->Release(position);
        } else if (SUCCEEDED(result))
            result = E_FAIL;
        if (SUCCEEDED(result) && dsc->row_position)
            result = dsc_rowset_metadata(dsc);
        else
            occ_release(&dsc->data_source);
    }
    if (!dsc->data_source) {
        OccVbDsc *vb = NULL;
        OccCursor *cursor = NULL;
        if (SUCCEEDED(occ_query(object, &occ_iid_vb_dsc, (void **)&vb)) && vb) {
            result = vb->lpVtbl->CreateCursor(vb, &cursor);
            vb->lpVtbl->Release(vb);
        }
        if (SUCCEEDED(result) && cursor) {
            result = cursor->lpVtbl->QueryInterface(cursor, &occ_iid_cursor_move, (void **)&dsc->cursor_move);
            cursor->lpVtbl->Release(cursor);
            if (SUCCEEDED(result) && dsc->cursor_move) {
                if (FAILED(dsc->cursor_move->lpVtbl->QueryInterface(dsc->cursor_move, &occ_iid_cursor_update_row,
                                                                    (void **)&dsc->cursor_update)))
                    dsc->cursor_update = NULL;
                result = dsc_cursor_metadata(dsc);
            }
        } else if (SUCCEEDED(result))
            result = E_FAIL;
    }
    if (reveal)
        SetWindowPos(top, NULL, saved.left, saved.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
    return result;
}

// 讀取目前列：指定列控制代碼時使用它，否則問列位置；仍未定位就讀第一列。目前列持有參照供寫回使用。
static HRESULT dsc_read_row(MfcDataSourceControl *dsc, HROW hint) {
    dsc_clear_cells(dsc);
    if (dsc->cursor_move) {
        if (!dsc->cursor_values || !dsc->cursor_value_count)
            return S_OK;
        BYTE bookmark = occ_cursor_bookmark_current;
        LARGE_INTEGER offset;
        offset.QuadPart = 0;
        OccCursorFetch fetch = {1, 0, dsc->cursor_values, NULL, 0, 0};
        return dsc->cursor_move->lpVtbl->Move(dsc->cursor_move, sizeof(bookmark), &bookmark, offset, &fetch);
    }
    if (!dsc->rowset)
        return S_FALSE;
    HROW row = DB_NULL_HROW;
    if (hint != DB_NULL_HROW) {
        row = hint;
        if (FAILED(dsc->rowset->lpVtbl->AddRefRows(dsc->rowset, 1, &row, NULL, NULL)))
            row = DB_NULL_HROW;
    } else if (dsc->row_position) {
        HCHAPTER chapter = DB_NULL_HCHAPTER;
        DBPOSITIONFLAGS flags = DBPOSITION_NOROW;
        if (FAILED(dsc->row_position->lpVtbl->GetRowPosition(dsc->row_position, &chapter, &row, &flags)))
            row = DB_NULL_HROW;
    }
    if (row == DB_NULL_HROW && hint == DB_NULL_HROW && dsc->current_row == DB_NULL_HROW) {
        DBCOUNTITEM fetched = 0;
        HROW *rows = &row;
        if (SUCCEEDED(dsc->rowset->lpVtbl->RestartPosition(dsc->rowset, DB_NULL_HCHAPTER)) &&
            (FAILED(dsc->rowset->lpVtbl->GetNextRows(dsc->rowset, DB_NULL_HCHAPTER, 0, 1, &fetched, &rows)) ||
             !fetched))
            row = DB_NULL_HROW;
    }
    dsc_release_row(dsc);
    dsc->current_row = row;
    if (row == DB_NULL_HROW || !dsc->row_accessor)
        return S_FALSE;
    const HRESULT result = dsc->rowset->lpVtbl->GetData(dsc->rowset, row, dsc->row_accessor, dsc->cells);
    if (FAILED(result))
        dsc_clear_cells(dsc);
    return result;
}

// 以 IDispatch 把值寫入控制項的預設繫結屬性；寫入期間略過控制項回報的屬性變更。
static void dsc_put_default_value(MfcOleControlSite *site, VARIANT *value) {
    IDispatch *dispatch = NULL;
    if (!site->object ||
        FAILED(occ_query((IUnknown *)site->object, &IID_IDispatch, (void **)&dispatch)) || !dispatch)
        return;
    if (site->data_type != VT_EMPTY && V_VT(value) != site->data_type && V_VT(value) != VT_EMPTY &&
        V_VT(value) != VT_NULL)
        VariantChangeType(value, value, 0, (VARTYPE)site->data_type);
    DISPID named = DISPID_PROPERTYPUT;
    DISPPARAMS params = {value, &named, 1, 1};
    EXCEPINFO exception;
    memset(&exception, 0, sizeof(exception));
    UINT argument_error = 0;
    site->ignore_notify = TRUE;
    dispatch->lpVtbl->Invoke(dispatch, site->default_dispid, &IID_NULL, 0, DISPATCH_PROPERTYPUT, &params, NULL,
                             &exception, &argument_error);
    site->ignore_notify = FALSE;
    SysFreeString(exception.bstrSource);
    SysFreeString(exception.bstrDescription);
    SysFreeString(exception.bstrHelpFile);
    dispatch->lpVtbl->Release(dispatch);
}

// CDataSourceControl::UpdateControls：依欄位與站台的繫結順序把目前列的值送到每個控制項（NULL 送空值）。
static HRESULT dsc_update_controls(MfcDataSourceControl *dsc) {
    dsc->updating = TRUE;
    ULONG slot = 0;
    for (ULONG index = 0; index < dsc->column_count; ++index) {
        for (OccDscLink *link = dsc->columns[index].sites; link; link = link->next, ++slot) {
            VARIANT value;
            VariantInit(&value);
            if (dsc->cursor_move) {
                if (slot < dsc->cursor_value_count)
                    VariantCopy(&value, &dsc->cursor_values[slot]);
            } else if (dsc->cells) {
                const OccDscCell *cell = &dsc->cells[index];
                if (cell->status == DBSTATUS_S_OK || cell->status == DBSTATUS_S_TRUNCATED)
                    VariantCopy(&value, (VARIANT *)&cell->value);
            }
            dsc_put_default_value(link->item, &value);
            VariantClear(&value);
        }
    }
    dsc->updating = FALSE;
    return S_OK;
}

// 單一欄位以一次性的 VARIANT 存取子寫入目前列。
static HRESULT dsc_write_cell(MfcDataSourceControl *dsc, const OccDscColumn *column, const VARIANT *value) {
    OccDscCell cell;
    memset(&cell, 0, sizeof(cell));
    HRESULT result = VariantCopy(&cell.value, (VARIANT *)value);
    if (FAILED(result))
        return result;
    cell.status = V_VT(&cell.value) == VT_EMPTY || V_VT(&cell.value) == VT_NULL ? DBSTATUS_S_ISNULL : DBSTATUS_S_OK;
    DBBINDING binding;
    memset(&binding, 0, sizeof(binding));
    binding.iOrdinal = column->ordinal;
    binding.obValue = offsetof(OccDscCell, value);
    binding.obStatus = offsetof(OccDscCell, status);
    binding.dwPart = DBPART_VALUE | DBPART_STATUS;
    binding.dwMemOwner = DBMEMOWNER_CLIENTOWNED;
    binding.eParamIO = DBPARAMIO_NOTPARAM;
    binding.cbMaxLen = sizeof(VARIANT);
    binding.wType = DBTYPE_VARIANT;
    HACCESSOR accessor = 0;
    DBBINDSTATUS status = DBBINDSTATUS_OK;
    result = dsc->accessor->lpVtbl->CreateAccessor(dsc->accessor, DBACCESSOR_ROWDATA, 1, &binding, sizeof(cell),
                                                   &accessor, &status);
    if (SUCCEEDED(result)) {
        result = dsc->rowset_change->lpVtbl->SetData(dsc->rowset_change, dsc->current_row, accessor, &cell);
        dsc->accessor->lpVtbl->ReleaseAccessor(dsc->accessor, accessor, NULL);
    }
    VariantClear(&cell.value);
    return result;
}

static HRESULT dsc_cursor_begin_edit(MfcDataSourceControl *dsc) {
    DWORD mode = 0;
    HRESULT result = dsc->cursor_update->lpVtbl->GetEditMode(dsc->cursor_update, &mode);
    if (SUCCEEDED(result) && mode == occ_cursor_edit_none)
        result = dsc->cursor_update->lpVtbl->BeginUpdate(dsc->cursor_update, occ_cursor_begin_edit);
    if (SUCCEEDED(result))
        dsc->updating = TRUE;
    return result;
}

// 舊式游標把空字串、空值與錯誤值視為 NULL。
static BOOL dsc_cursor_value_is_null(const VARIANT *value) {
    const VARTYPE type = V_VT(value);
    return type == VT_EMPTY || type == VT_NULL || type == VT_ERROR ||
           (type == VT_BSTR && (!V_BSTR(value) || !V_BSTR(value)[0]));
}

// CDataSourceControl::UpdateCursor：把控制項改過的預設繫結值寫回目前列；舊式游標另外確認游標繫結控制項的
// 修改，有任何修改時以 Update 送出。
static HRESULT dsc_update_cursor(MfcDataSourceControl *dsc) {
    HRESULT result = S_OK;
    if (!dsc->cursor_move) {
        const BOOL writable = dsc->rowset_change && dsc->accessor && dsc->current_row != DB_NULL_HROW;
        const BOOL nested = dsc->updating;
        for (ULONG index = 0; index < dsc->column_count; ++index) {
            for (OccDscLink *link = dsc->columns[index].sites; link; link = link->next) {
                MfcOleControlSite *site = link->item;
                if (!site->dirty)
                    continue;
                site->dirty = FALSE;
                dsc->updating = TRUE;
                if (!writable || !dsc->columns[index].readable)
                    continue;
                const HRESULT written = dsc_write_cell(dsc, &dsc->columns[index], &site->value);
                if (FAILED(written))
                    result = written;
            }
        }
        dsc->updating = nested;
        return result;
    }
    if (!dsc->cursor_update &&
        FAILED(dsc->cursor_move->lpVtbl->QueryInterface(dsc->cursor_move, &occ_iid_cursor_update_row,
                                                        (void **)&dsc->cursor_update)))
        dsc->cursor_update = NULL;
    if (!dsc->cursor_update)
        return S_OK;
    ULONG dirty = 0, slot = 0;
    for (ULONG index = 0; index < dsc->column_count; ++index) {
        for (OccDscLink *link = dsc->columns[index].sites; link; link = link->next, ++slot) {
            MfcOleControlSite *site = link->item;
            if (!site->dirty)
                continue;
            site->dirty = FALSE;
            if (++dirty == 1 && FAILED(result = dsc_cursor_begin_edit(dsc)))
                return result;
            VARIANT value;
            VariantInit(&value);
            VariantCopy(&value, &site->value);
            OccCursorBindParams params = {0, occ_cursor_bind_variant,
                                          slot < dsc->cursor_value_count && dsc->cursor_bindings
                                              ? dsc->cursor_bindings[slot].data_type
                                              : site->data_type,
                                          0, dsc_cursor_value_is_null(&value) ? (DWORD)-1 : occ_cursor_info_value,
                                          &value};
            dsc->cursor_update->lpVtbl->SetColumn(dsc->cursor_update, &dsc->columns[index].cursor_id, &params);
            VariantClear(&value);
        }
    }
    for (OccDscLink *link = dsc->cursor_properties; link; link = link->next) {
        MfcDataBoundProperty *property = link->item;
        OccBoundObject *bound = NULL;
        if (!property->client_site || !property->client_site->object ||
            FAILED(occ_query((IUnknown *)property->client_site->object, &occ_iid_bound_object, (void **)&bound)) ||
            !bound)
            continue;
        if (bound->lpVtbl->IsDirty(bound, property->dispid) == S_OK && ++dirty == 1 &&
            FAILED(result = dsc_cursor_begin_edit(dsc))) {
            bound->lpVtbl->Release(bound);
            return result;
        }
        bound->lpVtbl->Release(bound);
    }
    if (!dirty)
        return S_OK;
    result = dsc->cursor_update->lpVtbl->Update(dsc->cursor_update, NULL, NULL, NULL);
    dsc->updating = FALSE;
    return result;
}

// CDataSourceControl::BindProp（站台）：解除時先寫回修改；繫結時依預設繫結欄名找欄位（先比對大小寫，
// 再不分大小寫），找不到就清除站台對資料來源的參照。
static void dsc_bind_site(MfcDataSourceControl *dsc, MfcOleControlSite *site, BOOL bind) {
    if (!bind) {
        dsc_update_cursor(dsc);
        for (ULONG index = 0; index < dsc->column_count; ++index)
            dsc_link_remove(&dsc->columns[index].sites, site);
        return;
    }
    dsc_bind_site(dsc, site, FALSE);
    const WCHAR *field = site->data_field.characters ? site->data_field.characters : L"";
    for (int pass = 0; pass < 2; ++pass) {
        for (ULONG index = 0; index < dsc->column_count; ++index) {
            const WCHAR *name = dsc->columns[index].name ? dsc->columns[index].name : L"";
            if (pass ? lstrcmpiW(name, field) == 0 : wcscmp(name, field) == 0) {
                dsc_link_add(&dsc->columns[index].sites, site);
                return;
            }
        }
    }
    site->dsc_site = NULL;
}

// CDataSourceControl::BindProp（游標繫結屬性）。
static void dsc_bind_property(MfcDataSourceControl *dsc, MfcDataBoundProperty *property, BOOL bind) {
    if (bind) {
        dsc_bind_property(dsc, property, FALSE);
        dsc_link_add(&dsc->cursor_properties, property);
        return;
    }
    dsc_update_cursor(dsc);
    dsc_link_remove(&dsc->cursor_properties, property);
}

// CDataSourceControl::GetCursor：OLE DB 回傳 DataSource（資料列集可用時），舊式游標回傳 ICursor。
static IUnknown *dsc_cursor(MfcDataSourceControl *dsc, BOOL *owned) {
    *owned = FALSE;
    if (dsc->data_source)
        return dsc->rowset ? (IUnknown *)dsc->data_source : NULL;
    IUnknown *cursor = NULL;
    if (dsc->cursor_move) {
        if (FAILED(dsc->cursor_move->lpVtbl->QueryInterface(dsc->cursor_move, &occ_iid_cursor, (void **)&cursor)))
            cursor = NULL;
    } else {
        OccVbDsc *vb = NULL;
        if (SUCCEEDED(occ_query((IUnknown *)dsc->site->object, &occ_iid_vb_dsc, (void **)&vb)) && vb) {
            OccCursor *created = NULL;
            if (SUCCEEDED(vb->lpVtbl->CreateCursor(vb, &created)))
                cursor = (IUnknown *)(void *)created;
            vb->lpVtbl->Release(vb);
        }
    }
    *owned = cursor != NULL;
    return cursor;
}

// CDataSourceControl::BindColumns：OLE DB 直接重讀目前列；舊式游標依（欄位、站台）重設 VARIANT 繫結後重讀。
static void dsc_bind_columns(MfcDataSourceControl *dsc) {
    if (dsc->cursor_move) {
        dsc_free_cursor_bindings(dsc);
        ULONG count = 0;
        for (ULONG index = 0; index < dsc->column_count; ++index)
            for (OccDscLink *link = dsc->columns[index].sites; link; link = link->next)
                ++count;
        if (count) {
            dsc->cursor_bindings = dsc_allocate(count, sizeof(OccCursorBinding));
            dsc->cursor_values = dsc_allocate(count, sizeof(VARIANT));
            ULONG slot = 0;
            for (ULONG index = 0; index < dsc->column_count; ++index) {
                for (OccDscLink *link = dsc->columns[index].sites; link; link = link->next, ++slot) {
                    const MfcOleControlSite *site = link->item;
                    OccCursorBinding *binding = &dsc->cursor_bindings[slot];
                    binding->column = dsc->columns[index].cursor_id;
                    binding->data_offset = slot * sizeof(VARIANT);
                    binding->var_length_offset = (ULONG)-1;
                    binding->info_offset = (ULONG)-1;
                    binding->binding = occ_cursor_bind_variant;
                    binding->data_type = site->data_type;
                }
            }
            dsc->cursor_value_count = count;
        }
        dsc->cursor_move->lpVtbl->SetBindings(dsc->cursor_move, count, dsc->cursor_bindings,
                                              count * sizeof(VARIANT), 0);
    } else if (!dsc->rowset)
        return;
    dsc_read_row(dsc, DB_NULL_HROW);
    dsc_update_controls(dsc);
}

// 解構：取消通知；游標繫結屬性交回各自的站台解除（站台會刪除它）；預設繫結站台清除來源參照，再釋放資源。
static void dsc_destroy(MfcDataSourceControl *dsc) {
    if (dsc->rowset)
        dsc_unadvise((IUnknown *)dsc->rowset, &IID_IRowsetNotify, &dsc->rowset_cookie);
    if (dsc->row_position)
        dsc_unadvise((IUnknown *)dsc->row_position, &IID_IRowPositionChange, &dsc->position_cookie);
    for (unsigned guard = 0; dsc->cursor_properties && guard < 0x10000; ++guard) {
        MfcDataBoundProperty *property = dsc->cursor_properties->item;
        MfcOleControlSite *client = property->client_site;
        if (client) {
            site_methods(client)->bind_property(client, property->dispid, NULL);
            if (client->dsc_site == dsc->site)
                client->dsc_site = NULL;
        }
        dsc_link_remove(&dsc->cursor_properties, property);
    }
    dsc_link_clear(&dsc->cursor_properties);
    for (ULONG index = 0; index < dsc->column_count; ++index)
        for (OccDscLink *link = dsc->columns[index].sites; link; link = link->next) {
            MfcOleControlSite *site = link->item;
            if (site->dsc_site == dsc->site)
                site->dsc_site = NULL;
        }
    dsc_free_cursor_bindings(dsc);
    OccDscLink *sites = dsc_free_columns(dsc);
    dsc_link_clear(&sites);
    if (dsc->row_accessor && dsc->accessor)
        dsc->accessor->lpVtbl->ReleaseAccessor(dsc->accessor, dsc->row_accessor, NULL);
    dsc_release_row(dsc);
    occ_release(&dsc->accessor);
    occ_release(&dsc->rowset_change);
    occ_release(&dsc->rowset);
    occ_release(&dsc->row_position);
    occ_release(&dsc->data_source);
    occ_release(&dsc->cursor_update);
    occ_release(&dsc->cursor_move);
    free(dsc);
}

// 列位置改變：離開目前列前寫回修改，完成後讀取新列並更新控制項。
static HRESULT WINAPI dsc_position_query(void *part, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &mfc_iid_unknown) || IsEqualGUID(iid, &IID_IRowPositionChange)) {
        *out = part;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI dsc_position_changed(void *part, DBREASON reason, DBEVENTPHASE phase, BOOL cant_deny) {
    (void)reason, (void)cant_deny;
    MfcDataSourceControl *dsc = ((OccDscPositionSink *)part)->dsc;
    MfcStateScope scope;
    MfcMaintainState(&scope, dsc->site->target.module);
    if (phase == DBEVENTPHASE_ABOUTTODO)
        dsc_update_cursor(dsc);
    else if (phase == DBEVENTPHASE_DIDEVENT && !dsc->updating) {
        dsc->updating = TRUE;
        dsc_read_row(dsc, DB_NULL_HROW);
        dsc->updating = FALSE;
        dsc_update_controls(dsc);
    }
    MfcRestoreState(&scope);
    return S_OK;
}

static const void *const dsc_position_vtable[4] = {dsc_position_query, MfcDefault_one_4, MfcDefault_zero_4,
                                                   dsc_position_changed};

// ---- COleControlSite：資料繫結 ----

void MFC_THISCALL MfcOleControlSiteEnableDSC(MfcOleControlSite *site) {
    if (site->data_source)
        return;
    MfcDataSourceControl *dsc = dsc_allocate(1, sizeof(*dsc));
    dsc->site = site;
    dsc->current_row = DB_NULL_HROW;
    dsc->position_sink.vtable = dsc_position_vtable;
    dsc->position_sink.dsc = dsc;
    site->data_source = dsc;
    dsc_initialize(dsc);
}

static void site_delete_data_source(MfcOleControlSite *site) {
    MfcDataSourceControl *dsc = site->data_source;
    if (!dsc)
        return;
    site->data_source = NULL;
    dsc_destroy(dsc);
}

static void site_unbind_all(MfcOleControlSite *site) {
    MfcDataBoundProperty *binding = site->bindings;
    site->bindings = NULL;
    while (binding) {
        MfcDataBoundProperty *next = binding->next;
        MfcOleControlSite *source = binding->dsc_site;
        if (source && source->data_source)
            dsc_bind_property(source->data_source, binding, FALSE);
        free(binding);
        binding = next;
    }
}

static void site_release_default_binding(MfcOleControlSite *site) {
    MfcOleControlSite *source = site_bound_dsc(site);
    if (source && source->data_source)
        dsc_bind_site(source->data_source, site, FALSE);
    site->dsc_site = NULL;
}

// 預設屬性繫結：先解除舊來源（重新整理其餘控制項），再繫結新來源的指定欄位並讀取目前列。
void MFC_THISCALL MfcOleControlSiteBindDefaultProperty(MfcOleControlSite *site, DISPID dispid, VARTYPE type,
                                                       LPCWSTR field, MfcWindow *window) {
    MfcOleControlSite *previous = site_bound_dsc(site);
    if (previous) {
        if (previous->data_source) {
            dsc_bind_site(previous->data_source, site, FALSE);
            dsc_bind_columns(previous->data_source);
        }
        site->dsc_site = NULL;
    }
    MfcOleControlSite *source = window_site(window);
    if (!source)
        return;
    site_methods(source)->enable_dsc(source);
    site->dsc_site = source;
    site->default_dispid = dispid;
    site->data_type = type;
    MfcStringSetStringW(&site->data_field, field ? field : L"");
    MfcDataSourceControl *dsc = source->data_source;
    if (dsc) {
        dsc_bind_site(dsc, site, TRUE);
        dsc_bind_columns(dsc);
    }
}

// 游標繫結屬性：有來源時加入新的繫結並通知控制項；沒有來源時移除符合的繫結（DISPID 為 -1 時比對來源）。
void MFC_THISCALL MfcOleControlSiteBindProperty(MfcOleControlSite *site, DISPID dispid, MfcWindow *window) {
    MfcOleControlSite *source = window_site(window);
    if (source && dispid != DISPID_UNKNOWN) {
        MfcDataBoundProperty *binding = bound_property_new(site->bindings, dispid, 0);
        site->bindings = binding;
        binding->dsc_site = source;
        binding->client_site = site;
        site_methods(source)->enable_dsc(source);
        if (source->data_source)
            dsc_bind_property(source->data_source, binding, TRUE);
        MfcDataBoundPropertyNotify(binding);
        return;
    }
    if (dispid == DISPID_UNKNOWN && !source)
        return;
    for (MfcDataBoundProperty **link = &site->bindings; *link; link = &(*link)->next) {
        MfcDataBoundProperty *binding = *link;
        if (dispid == DISPID_UNKNOWN ? binding->dsc_site != source
                                     : binding->dispid != dispid || (source && binding->dsc_site != source))
            continue;
        *link = binding->next;
        MfcOleControlSite *previous = binding->dsc_site;
        if (previous && previous->data_source)
            dsc_bind_property(previous->data_source, binding, FALSE);
        if (binding->client_site && binding->client_site->object) {
            binding->dsc_site = NULL;
            MfcDataBoundPropertyNotify(binding);
        }
        free(binding);
        return;
    }
}

// COleControlSite::GetCursor：依 DISPID 找游標繫結屬性並交出新參照。
HRESULT MFC_THISCALL MfcOleControlSiteGetCursor(MfcOleControlSite *site, DISPID dispid, IUnknown **cursor,
                                                void **column_id) {
    if (column_id)
        *column_id = NULL;
    if (!cursor)
        return E_POINTER;
    *cursor = NULL;
    for (MfcDataBoundProperty *binding = site->bindings; binding; binding = binding->next) {
        if (binding->dispid != dispid)
            continue;
        BOOL owned;
        IUnknown *found = bound_property_cursor(binding, &owned);
        if (found && !owned)
            found->lpVtbl->AddRef(found);
        *cursor = found;
        return S_OK;
    }
    return S_OK;
}

// COccManager::BindControls：先連結游標繫結屬性與預設繫結的資料來源，再讓每個資料來源讀取目前列。
void MFC_THISCALL MfcOccManagerBindControls(MfcOccManager *occ, MfcWindow *window) {
    (void)occ;
    MfcControlContainer *container = window ? window->control_container : NULL;
    if (!container)
        return;
    MfcList *list = container_list(container);
    for (MfcListNode *node = list->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        MfcOleControlSite *site = entry ? entry->site : NULL;
        if (!site)
            continue;
        for (MfcDataBoundProperty *binding = site->bindings; binding; binding = binding->next) {
            binding->client_site = site;
            if (binding->control_id)
                MfcDataBoundPropertySetDSCSite(
                    binding, container_methods(container)->find_item(container, binding->control_id));
        }
        if (!site->row_source_id || site_bound_dsc(site))
            continue;
        MfcOleControlSite *source = container_methods(container)->find_item(container, site->row_source_id);
        site->dsc_site = NULL;
        if (!source)
            continue;
        site_methods(source)->enable_dsc(source);
        site->dsc_site = source;
        if (source->data_source)
            dsc_bind_site(source->data_source, site, TRUE);
    }
    for (MfcListNode *node = list->head; node; node = node->next) {
        MfcControlSiteOrWnd *entry = node->data;
        if (entry && entry->site && entry->site->data_source)
            dsc_bind_columns(entry->site->data_source);
    }
}

// ---- 站台的資料通知介面：XBoundObjectSite、XNotifyDBEvents、XRowsetNotify ----

static HRESULT WINAPI site_bound_query(void *part, REFIID iid, void **out) {
    return occ_sink_query(part, iid, &occ_iid_bound_object_site, NULL, out);
}

HRESULT WINAPI MfcOleControlSiteXBoundObjectSiteGetCursor(void *part, DISPID dispid, IUnknown **cursor,
                                                          void **column_id) {
    OCC_SITE_ENTER(bound_site_part);
    const HRESULT result = MfcOleControlSiteGetCursor(site, dispid, cursor, column_id);
    OCC_SITE_LEAVE();
    return result;
}

static const void *const site_bound_part_vtable[4] = {site_bound_query, MfcDefault_one_4, MfcDefault_zero_4,
                                                      MfcOleControlSiteXBoundObjectSiteGetCursor};

static HRESULT site_fire_dsc_event(MfcOleControlSite *site, int state, int reason) {
    MfcEvent event = {.kind = event_kind_dsc, .dispid = DISPID_UNKNOWN, .result = S_OK, .dsc_state = state,
                      .dsc_reason = reason};
    return site_fire_event(site, &event);
}

// 目前列或其資料改變的通知才轉成 DSC 事件；以第一個可對應的原因回報。
HRESULT MFC_THISCALL MfcOleControlSiteXNotifyDBEventsFireEvent(void *part, DWORD what, ULONG count,
                                                               OccDbNotifyReason *reasons, int state) {
    MfcOleControlSite *site = OLE_OWNER(MfcOleControlSite, part, db_events_part);
    if (!(what & (occ_dbevent_current_row | occ_dbevent_current_data)) || !reasons)
        return S_OK;
    for (ULONG index = 0; index < count; ++index) {
        const DWORD reason = reasons[index].reason;
        const int mapped = reason >= 1 && reason <= 31 ? occ_dbreason_to_dsc[reason - 1] : 0;
        if (mapped)
            return site_fire_dsc_event(site, state, mapped);
    }
    return S_OK;
}

static DWORD occ_first_reason(ULONG count, const OccDbNotifyReason *reasons) {
    return count && reasons ? reasons[0].reason : 0;
}

static void site_refresh_bound_row(MfcDataSourceControl *dsc) {
    const BOOL nested = dsc->updating;
    dsc->updating = TRUE;
    dsc_read_row(dsc, DB_NULL_HROW);
    dsc->updating = nested;
    dsc_update_controls(dsc);
}

static HRESULT WINAPI site_db_events_query(void *part, REFIID iid, void **out) {
    return occ_sink_query(part, iid, &occ_iid_notify_db_events, NULL, out);
}

// 允許動作前先問事件處理者（S_FALSE 表示拒絕並回報給游標）；目前列將改變時先寫回控制項的修改。
HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsOKToDo(void *part, DWORD what, ULONG count,
                                                      OccDbNotifyReason *reasons) {
    OCC_SITE_ENTER(db_events_part);
    HRESULT result = MfcOleControlSiteXNotifyDBEventsFireEvent(part, what, count, reasons, occ_dsc_state_ok_to_do);
    const DWORD reason = occ_first_reason(count, reasons);
    if (result == S_OK && (what & occ_dbevent_current_row) && site->data_source && reason != occ_dbreason_inserted &&
        reason != occ_dbreason_modified && reason != occ_dbreason_set_column)
        result = dsc_update_cursor(site->data_source);
    OCC_SITE_LEAVE();
    return result;
}

static HRESULT site_db_event_simple(void *part, DWORD what, ULONG count, OccDbNotifyReason *reasons, int state) {
    OCC_SITE_ENTER(db_events_part);
    const HRESULT result = MfcOleControlSiteXNotifyDBEventsFireEvent(part, what, count, reasons, state);
    OCC_SITE_LEAVE();
    return FAILED(result) ? result : S_OK;
}

HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsCancelled(void *part, DWORD what, ULONG count,
                                                         OccDbNotifyReason *reasons) {
    return site_db_event_simple(part, what, count, reasons, occ_dsc_state_cancelled);
}

HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsAboutToDo(void *part, DWORD what, ULONG count,
                                                         OccDbNotifyReason *reasons) {
    return site_db_event_simple(part, what, count, reasons, occ_dsc_state_about_to_do);
}

HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsFailedToDo(void *part, DWORD what, ULONG count,
                                                          OccDbNotifyReason *reasons) {
    return site_db_event_simple(part, what, count, reasons, occ_dsc_state_failed_to_do);
}

// 新增或修改列之前把控制項的值寫入游標。
HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsSyncBefore(void *part, DWORD what, ULONG count,
                                                          OccDbNotifyReason *reasons) {
    OCC_SITE_ENTER(db_events_part);
    const HRESULT result =
        MfcOleControlSiteXNotifyDBEventsFireEvent(part, what, count, reasons, occ_dsc_state_sync_before);
    const DWORD reason = occ_first_reason(count, reasons);
    if (SUCCEEDED(result) && site->data_source && (what & occ_dbevent_bound_data) &&
        (reason == occ_dbreason_inserted || reason == occ_dbreason_modified || reason == occ_dbreason_add_new))
        dsc_update_cursor(site->data_source);
    OCC_SITE_LEAVE();
    return FAILED(result) ? result : S_OK;
}

// 目前列改變完成後重讀繫結列（編輯、設定欄位、新增與修改本身不重讀，避免覆蓋使用者正在輸入的值）。
HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsSyncAfter(void *part, DWORD what, ULONG count,
                                                         OccDbNotifyReason *reasons) {
    OCC_SITE_ENTER(db_events_part);
    const HRESULT result =
        MfcOleControlSiteXNotifyDBEventsFireEvent(part, what, count, reasons, occ_dsc_state_sync_after);
    const DWORD reason = occ_first_reason(count, reasons);
    MfcDataSourceControl *dsc = site->data_source;
    if (SUCCEEDED(result) && dsc && !dsc->updating && (what & (occ_dbevent_current_row | occ_dbevent_current_data)) &&
        reason != occ_dbreason_edit && reason != occ_dbreason_set_column && reason != occ_dbreason_inserted &&
        reason != occ_dbreason_modified)
        site_refresh_bound_row(dsc);
    OCC_SITE_LEAVE();
    return FAILED(result) ? result : S_OK;
}

HRESULT WINAPI MfcOleControlSiteXNotifyDBEventsDidEvent(void *part, DWORD what, ULONG count,
                                                        OccDbNotifyReason *reasons) {
    OCC_SITE_ENTER(db_events_part);
    const HRESULT result =
        MfcOleControlSiteXNotifyDBEventsFireEvent(part, what, count, reasons, occ_dsc_state_did_event);
    if (SUCCEEDED(result) && site->data_source && (what & occ_dbevent_bound_data))
        site_refresh_bound_row(site->data_source);
    OCC_SITE_LEAVE();
    return FAILED(result) ? result : S_OK;
}

static const void *const site_db_events_part_vtable[10] = {
    site_db_events_query, MfcDefault_one_4, MfcDefault_zero_4, MfcOleControlSiteXNotifyDBEventsOKToDo,
    MfcOleControlSiteXNotifyDBEventsCancelled, MfcOleControlSiteXNotifyDBEventsSyncBefore,
    MfcOleControlSiteXNotifyDBEventsAboutToDo, MfcOleControlSiteXNotifyDBEventsFailedToDo,
    MfcOleControlSiteXNotifyDBEventsSyncAfter, MfcOleControlSiteXNotifyDBEventsDidEvent};

static int occ_phase_state(DBEVENTPHASE phase) {
    switch (phase) {
    case DBEVENTPHASE_OKTODO: return occ_dsc_state_ok_to_do;
    case DBEVENTPHASE_ABOUTTODO: return occ_dsc_state_about_to_do;
    case DBEVENTPHASE_SYNCHAFTER: return occ_dsc_state_sync_after;
    case DBEVENTPHASE_FAILEDTODO: return occ_dsc_state_failed_to_do;
    case DBEVENTPHASE_DIDEVENT: return occ_dsc_state_did_event;
    default: return 0;
    }
}

static HRESULT WINAPI site_rowset_query(void *part, REFIID iid, void **out) {
    return occ_sink_query(part, iid, &IID_IRowsetNotify, NULL, out);
}

// 欄位值改變完成後重讀目前列（資料來源自己寫回時略過），並以「修改」回報 DSC 事件。
HRESULT WINAPI MfcOleControlSiteXRowsetNotifyOnFieldChange(void *part, IRowset *rowset, HROW row, DBORDINAL count,
                                                           DBORDINAL *columns, DBREASON reason, DBEVENTPHASE phase,
                                                           BOOL cant_deny) {
    (void)rowset, (void)row, (void)count, (void)columns, (void)reason, (void)cant_deny;
    OCC_SITE_ENTER(rowset_part);
    MfcDataSourceControl *dsc = site->data_source;
    if (phase == DBEVENTPHASE_DIDEVENT && dsc && !dsc->updating)
        site_refresh_bound_row(dsc);
    const HRESULT result = site_fire_dsc_event(site, occ_phase_state(phase), occ_dsc_reason_modify);
    OCC_SITE_LEAVE();
    return result;
}

// 列啟用（單列）或新增完成時：先把修改寫回原目前列，再改以通知的列為目前列並更新控制項；列更新前先寫回。
HRESULT WINAPI MfcOleControlSiteXRowsetNotifyOnRowChange(void *part, IRowset *rowset, DBCOUNTITEM count,
                                                         const HROW *rows, DBREASON reason, DBEVENTPHASE phase,
                                                         BOOL cant_deny) {
    (void)rowset;
    OCC_SITE_ENTER(rowset_part);
    const int state = occ_phase_state(phase);
    int mapped = 0;
    switch (reason) {
    case DBREASON_ROW_ACTIVATE: mapped = occ_dsc_reason_move; break;
    case DBREASON_ROW_DELETE: mapped = occ_dsc_reason_delete; break;
    case DBREASON_ROW_INSERT: mapped = occ_dsc_reason_insert; break;
    case DBREASON_ROW_UPDATE: mapped = occ_dsc_reason_commit; break;
    default: break;
    }
    MfcDataSourceControl *dsc = site->data_source;
    if (dsc) {
        if (mapped == occ_dsc_reason_commit && state == occ_dsc_state_about_to_do)
            dsc_update_cursor(dsc);
        else if (rows && count >= 1 &&
                 ((mapped == occ_dsc_reason_move && count == 1) ||
                  (mapped == occ_dsc_reason_insert && state == occ_dsc_state_sync_after))) {
            dsc_update_cursor(dsc);
            const BOOL nested = dsc->updating;
            dsc->updating = TRUE;
            dsc_read_row(dsc, rows[0]);
            dsc->updating = nested;
            if (!nested)
                dsc_update_controls(dsc);
        }
    }
    HRESULT result = S_OK;
    if (mapped) {
        // 只有可拒絕的「允許動作」階段才把事件處理者的拒絕（S_FALSE）回報給資料列集。
        result = site_fire_dsc_event(site, state, mapped);
        if (result > 0 && (state != occ_dsc_state_ok_to_do || cant_deny))
            result = S_OK;
    }
    OCC_SITE_LEAVE();
    return result;
}

// 資料列集整體改變：重建欄位表（站台依欄名重新繫結）並重讀目前列。
HRESULT WINAPI MfcOleControlSiteXRowsetNotifyOnRowsetChange(void *part, IRowset *rowset, DBREASON reason,
                                                            DBEVENTPHASE phase, BOOL cant_deny) {
    (void)rowset, (void)phase, (void)cant_deny;
    OCC_SITE_ENTER(rowset_part);
    MfcDataSourceControl *dsc = site->data_source;
    if (reason == DBREASON_ROWSET_CHANGED && dsc && dsc->rowset) {
        dsc_release_row(dsc);
        dsc_load_rowset_columns(dsc);
        dsc_bind_columns(dsc);
    }
    OCC_SITE_LEAVE();
    return S_OK;
}

static const void *const site_rowset_part_vtable[6] = {
    site_rowset_query, MfcDefault_one_4, MfcDefault_zero_4, MfcOleControlSiteXRowsetNotifyOnFieldChange,
    MfcOleControlSiteXRowsetNotifyOnRowChange, MfcOleControlSiteXRowsetNotifyOnRowsetChange};

// ---- COleControlSite 虛擬表 ----

static const MfcOleControlSiteVtable site_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(site_delete, site_interface_map)},
    .create_control_point = MfcOleControlSiteCreateControlPoint,
    .create_control_rect = MfcOleControlSiteCreateControlRect,
    .destroy_control = MfcOleControlSiteDestroyControl,
    .do_verb = MfcOleControlSiteDoVerb,
    .invoke_helper_v = MfcOleControlSiteInvokeHelperV,
    .set_property_v = MfcOleControlSiteSetPropertyV,
    .invoke_helper = MfcOleControlSiteInvokeHelper,
    .get_property = MfcOleControlSiteGetProperty,
    .set_property = MfcOleControlSiteSetProperty,
    .safe_set_property = MfcOleControlSiteSafeSetProperty,
    .get_style = MfcOleControlSiteGetStyle,
    .get_ex_style = MfcOleControlSiteGetExStyle,
    .modify_style = MfcOleControlSiteModifyStyle,
    .modify_ex_style = MfcOleControlSiteModifyStyleEx,
    .set_window_text = MfcOleControlSiteSetWindowText,
    .get_window_text = MfcOleControlSiteGetWindowText,
    .get_id = MfcOleControlSiteGetDlgCtrlID,
    .set_id = MfcOleControlSiteSetDlgCtrlID,
    .move = MfcOleControlSiteMoveWindow,
    .set_position = MfcOleControlSiteSetWindowPos,
    .show = MfcOleControlSiteShowWindow,
    .is_enabled = MfcOleControlSiteIsWindowEnabled,
    .enable = MfcOleControlSiteEnableWindow,
    .set_focus_message = MfcOleControlSiteSetFocusMessage,
    .set_focus = MfcOleControlSiteSetFocus,
    .enable_dsc = MfcOleControlSiteEnableDSC,
    .bind_default_property = MfcOleControlSiteBindDefaultProperty,
    .bind_property = MfcOleControlSiteBindProperty,
    .quick_activate = MfcOleControlSiteQuickActivate,
    .create_control_common = MfcOleControlSiteCreateControlCommon,
    .create_or_load = MfcOleControlSiteCreateOrLoad,
    .create_or_load_info = MfcOleControlSiteCreateOrLoadInfo,
};
