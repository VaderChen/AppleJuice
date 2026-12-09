// CDialog、CDialogTemplate、CWnd 的對話方塊建立與資料初始化、MFC 視窗類別登錄與說明啟用判定。

enum {
    mfc_rt_dialog = 5, mfc_rt_dlginit = 240,
    mfc_wm_initialupdate = 0x0364, mfc_wm_commandhelp = 0x0365, mfc_wm_helphittest = 0x0366,
    mfc_wm_initctrl = 0x037c, mfc_dlginit_listbox = 0x0401, mfc_dlginit_combobox = 0x0403,
    mfc_hid_base_resource = 0x20000,
    mfc_lock_register_class_list = 1,
};

// _snwprintf_s：count 為 _TRUNCATE 以外的最大字元數，結果一律以 NUL 結尾。
static int format_wide(WCHAR *buffer, size_t size, size_t count, const WCHAR *format, ...) {
    va_list args;
    va_start(args, format);
    const int length = __stdio_common_vsnwprintf_s(printf_legacy_wide, buffer, size, count, format, NULL, args);
    va_end(args);
    return length;
}

// ---- 視窗類別登錄 ----

enum {
    mfc_reg_wnd = 0x00001, mfc_reg_controlbar = 0x00002, mfc_reg_mdiframe = 0x00004,
    mfc_reg_frameorview = 0x00008, mfc_reg_commctls = 0x00010, mfc_reg_olecontrol = 0x00020,
    mfc_reg_commctls_all = 0x03fc0, mfc_reg_bar = 0x01000, mfc_reg_cool = 0x08000,
    mfc_idr_mdiframe_icon = 0x7a01, mfc_idr_frame_icon = 0x7a02,
};

static const WCHAR mfc_class_wnd[] = L"AfxWnd140u";
static const WCHAR mfc_class_ole_control[] = L"AfxOleControl140u";
static const WCHAR mfc_class_control_bar[] = L"AfxControlBar140u";
static const WCHAR mfc_class_mdi_frame[] = L"AfxMDIFrame140u";
static const WCHAR mfc_class_frame_or_view[] = L"AfxFrameOrView140u";

static LONG *registered_classes(MfcModuleState *state) { return (LONG *)(void *)state->registration; }

typedef BOOL (WINAPI *MfcInitCommonControlsExProc)(const INITCOMMONCONTROLSEX *);
typedef BOOL (WINAPI *MfcInitNetworkAddressControlProc)(void);

// comctl32 在首次需要時載入（MFC 以隔離感知的動態載入呼叫 InitCommonControlsEx）。
static BOOL init_common_controls(DWORD classes) {
    static MfcInitCommonControlsExProc procedure;
    static LONG resolved;
    if (!__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        const HMODULE module = LoadLibraryW(L"comctl32.dll");
        const MfcInitCommonControlsExProc found =
            module ? (MfcInitCommonControlsExProc)(void *)GetProcAddress(module, "InitCommonControlsEx") : NULL;
        __atomic_store_n(&procedure, found, __ATOMIC_RELAXED);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const MfcInitCommonControlsExProc init = __atomic_load_n(&procedure, __ATOMIC_RELAXED);
    INITCOMMONCONTROLSEX controls = {sizeof(controls), classes};
    return init && init(&controls);
}

typedef struct MfcRegisteredName { MfcString *list; LPCWSTR name; } MfcRegisteredName;
static void append_registered_name(void *context) {
    const MfcRegisteredName *entry = context;
    if (!entry->list->characters)
        MfcStringInit(entry->list);
    MfcStringAppendCountW(entry->list, entry->name, (int)wcslen(entry->name));
    MfcStringAppendCharW(entry->list, L'\n');
}

BOOL WINAPI AfxRegisterClass(WNDCLASSW *cls) {
    WNDCLASSW existing;
    if (GetClassInfoW(cls->hInstance, cls->lpszClassName, &existing))
        return TRUE;
    if (!RegisterClassW(cls))
        return FALSE;
    MfcModuleState *state = AfxGetModuleState();
    // DLL 的模組狀態記下登錄過的類別，卸載時依此清單取消登錄。
    if (state->dll && !IS_INTRESOURCE(cls->lpszClassName)) {
        MfcRegisteredName entry = {(MfcString *)(void *)&state->unregister_classes, cls->lpszClassName};
        AfxLockGlobals(mfc_lock_register_class_list);
        const void *info = NULL;
        MfcException *exception = mfc_call_guarded(append_registered_name, &entry, &info);
        AfxUnlockGlobals(mfc_lock_register_class_list);
        if (exception)
            mfc_rethrow(exception, info);
    }
    return TRUE;
}

LPCWSTR WINAPI AfxRegisterWndClass(UINT style, HCURSOR cursor, HBRUSH background, HICON icon) {
    WCHAR *name = AfxGetThreadState()->temp_class_name;
    const HINSTANCE instance = AfxGetModuleState()->instance;
    if (!cursor && !background && !icon)
        format_wide(name, 96, 95, L"Afx:%p:%x", instance, style);
    else
        format_wide(name, 96, 95, L"Afx:%p:%x:%p:%p:%p", instance, style, cursor, background, icon);
    WNDCLASSW cls;
    if (GetClassInfoW(instance, name, &cls))
        return name;
    cls = (WNDCLASSW){
        .style = style, .lpfnWndProc = DefWindowProcW, .hInstance = instance, .hIcon = icon,
        .hCursor = cursor, .hbrBackground = background, .lpszClassName = name,
    };
    if (!AfxRegisterClass(&cls))
        AfxThrowResourceException();
    return name;
}

static BOOL register_class_with_icon(WNDCLASSW *cls, LPCWSTR name, UINT icon_id) {
    const LPCWSTR resource = MAKEINTRESOURCEW(icon_id);
    cls->lpszClassName = name;
    cls->hIcon = LoadIconW(AfxFindResourceHandle(resource, (LPCWSTR)RT_GROUP_ICON), resource);
    if (!cls->hIcon)
        cls->hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    return AfxRegisterClass(cls);
}

// AFX_WNDCOMMCTL_*_REG 位元與 InitCommonControlsEx 類別旗標的對應。
static const struct { LONG bit; DWORD classes; } deferred_common_controls[] = {
    {0x00040, ICC_UPDOWN_CLASS}, {0x00080, ICC_TREEVIEW_CLASSES}, {0x00100, ICC_TAB_CLASSES},
    {0x00200, ICC_PROGRESS_CLASS}, {0x00400, ICC_LISTVIEW_CLASSES}, {0x00800, ICC_HOTKEY_CLASS},
    {0x01000, ICC_BAR_CLASSES}, {0x02000, ICC_ANIMATE_CLASS}, {0x04000, ICC_INTERNET_CLASSES},
    {0x08000, ICC_COOL_CLASSES}, {0x10000, ICC_USEREX_CLASSES}, {0x20000, ICC_DATE_CLASSES},
    {0x40000, ICC_LINK_CLASS}, {0x80000, ICC_PAGESCROLLER_CLASS},
};

BOOL WINAPI AfxEndDeferRegisterClass(LONG classes) {
    MfcModuleState *state = AfxGetModuleState();
    LONG *registered = registered_classes(state);
    LONG wanted = classes & ~*registered;
    if (!wanted)
        return TRUE;
    LONG done = 0;
    WNDCLASSW cls = {.lpfnWndProc = DefWindowProcW, .hInstance = state->instance, .hCursor = MfcAfxData.arrow_cursor};
    if (wanted & mfc_reg_wnd) {
        cls.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        cls.lpszClassName = mfc_class_wnd;
        if (AfxRegisterClass(&cls))
            done |= mfc_reg_wnd;
    }
    if (wanted & mfc_reg_olecontrol) {
        cls.style |= CS_PARENTDC | CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        cls.lpszClassName = mfc_class_ole_control;
        if (AfxRegisterClass(&cls))
            done |= mfc_reg_olecontrol;
    }
    if (wanted & mfc_reg_controlbar) {
        cls.style = 0;
        cls.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        cls.lpszClassName = mfc_class_control_bar;
        if (AfxRegisterClass(&cls))
            done |= mfc_reg_controlbar;
    }
    if (wanted & mfc_reg_mdiframe) {
        cls.style = CS_DBLCLKS;
        cls.hbrBackground = NULL;
        if (register_class_with_icon(&cls, mfc_class_mdi_frame, mfc_idr_mdiframe_icon))
            done |= mfc_reg_mdiframe;
    }
    if (wanted & mfc_reg_frameorview) {
        cls.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        cls.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        if (register_class_with_icon(&cls, mfc_class_frame_or_view, mfc_idr_frame_icon))
            done |= mfc_reg_frameorview;
    }
    if (wanted & mfc_reg_commctls) {
        if (init_common_controls(0xff))
            done |= mfc_reg_commctls_all;
        wanted &= ~mfc_reg_commctls_all;
    }
    for (size_t i = 0; i < ARRAYSIZE(deferred_common_controls); ++i)
        if (wanted & deferred_common_controls[i].bit && init_common_controls(deferred_common_controls[i].classes))
            done |= deferred_common_controls[i].bit;
    *registered |= done;
    if ((*registered & mfc_reg_commctls_all) == mfc_reg_commctls_all) {
        *registered |= mfc_reg_commctls;
        done |= mfc_reg_commctls;
    }
    return (wanted & done) == wanted;
}

static BOOL init_network_address_control(void) {
    static MfcInitNetworkAddressControlProc procedure;
    static LONG resolved;
    if (!__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        const HMODULE module = LoadLibraryW(L"shell32.dll");
        if (!module)
            return FALSE;
        const MfcInitNetworkAddressControlProc found =
            (MfcInitNetworkAddressControlProc)(void *)GetProcAddress(module, "InitNetworkAddressControl");
        __atomic_store_n(&procedure, found, __ATOMIC_RELAXED);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const MfcInitNetworkAddressControlProc init = __atomic_load_n(&procedure, __ATOMIC_RELAXED);
    return init && init();
}

BOOL WINAPI AfxInitNetworkAddressControl(void) {
    MfcModuleState *state = AfxGetModuleState();
    if (!state)
        AfxThrowInvalidArgException();
    if (!state->network_address_init_called) {
        state->network_address_init = init_network_address_control();
        state->network_address_init_called = TRUE;
    }
    return state->network_address_init;
}

// 以系統控制項的視窗程序登錄 MFC 功能套件控制項類別（對話方塊範本以這些名稱宣告控制項）。
static void register_mfc_control_class(LPCWSTR name, LPCWSTR base) {
    const HINSTANCE instance = AfxGetModuleState()->instance;
    WNDCLASSW cls = {0};
    if (!GetClassInfoW(instance, base, &cls)) {
        cls.style = CS_DBLCLKS;
        cls.lpfnWndProc = DefWindowProcW;
        cls.hInstance = instance;
    }
    cls.lpszClassName = name;
    AfxRegisterClass(&cls);
}

void __cdecl AfxRegisterMFCCtrlClasses(void) {
    register_mfc_control_class(L"MFCButton", L"Button");
    register_mfc_control_class(L"MFCColorButton", L"Button");
    register_mfc_control_class(L"MFCEditBrowse", L"Edit");
    register_mfc_control_class(L"MFCFontComboBox", L"ComboBox");
    register_mfc_control_class(L"MFCLink", L"Button");
    register_mfc_control_class(L"MFCMaskedEdit", L"Edit");
    register_mfc_control_class(L"MFCMenuButton", L"Button");
    register_mfc_control_class(L"MFCPropertyGrid", L"Static");
    register_mfc_control_class(L"MFCShellList", WC_LISTVIEWW);
    register_mfc_control_class(L"MFCShellTree", WC_TREEVIEWW);
    register_mfc_control_class(L"MFCVSListBox", L"Static");
}

// ---- 說明啟用判定 ----

BOOL WINAPI AfxHelpEnabled(void) {
    if (!AfxGetModuleState()->application)
        return FALSE;
    MfcCommandHandlerInfo info;
    MfcWindow *main = main_window();
    if (main && route_command(main, mfc_id_help, 0, NULL, &info))
        return TRUE;
    return route_command(AfxGetModuleState()->application, mfc_id_help, 0, NULL, &info);
}

// ---- CDialogTemplate ----

static BOOL dialog_template_extended(const DLGTEMPLATE *data) { return ((const WORD *)data)[1] == 0xffff; }

static DWORD dialog_template_style(const DLGTEMPLATE *data) {
    return *(const DWORD *)((const BYTE *)data + (dialog_template_extended(data) ? 12 : 0));
}

static WORD dialog_template_items(const DLGTEMPLATE *data) {
    return *(const WORD *)((const BYTE *)data + (dialog_template_extended(data) ? 16 : 8));
}

// 依序略過 sz_Or_Ord：0xffff 開頭是 2 個 WORD 的序號，否則是以 NUL 結尾的字串。
static const WORD *skip_name_or_ordinal(const WORD *cursor) {
    if (*cursor == 0xffff)
        return cursor + 2;
    while (*cursor++)
        ;
    return cursor;
}

BYTE *__cdecl MfcDialogTemplateGetFontSizeField(const DLGTEMPLATE *data) {
    const WORD *cursor = (const WORD *)((const BYTE *)data + (dialog_template_extended(data) ? 26 : 18));
    cursor = skip_name_or_ordinal(cursor);
    cursor = skip_name_or_ordinal(cursor);
    while (*cursor++)
        ;
    return (BYTE *)cursor;
}

static size_t dialog_template_font_header(const DLGTEMPLATE *data) { return dialog_template_extended(data) ? 6 : 2; }

UINT __cdecl MfcDialogTemplateGetTemplateSize(const DLGTEMPLATE *data) {
    const BOOL extended = dialog_template_extended(data);
    const BYTE *cursor = MfcDialogTemplateGetFontSizeField(data);
    if (dialog_template_style(data) & DS_SETFONT) {
        cursor += dialog_template_font_header(data);
        cursor += (wcslen((const WCHAR *)cursor) + 1) * sizeof(WCHAR);
    }
    for (WORD items = dialog_template_items(data); items; --items) {
        cursor = (const BYTE *)(((uintptr_t)cursor + 3) & ~(uintptr_t)3) + (extended ? 24 : 18);
        const WORD *text = skip_name_or_ordinal(skip_name_or_ordinal((const WORD *)cursor));
        WORD extra = *text;
        // DLGITEMTEMPLATE 的建立資料長度含自身 WORD；EX 版不含。
        if (extra && !extended)
            extra = (WORD)(extra - 2);
        cursor = (const BYTE *)text + sizeof(WORD) + extra;
    }
    return (UINT)(cursor - (const BYTE *)data);
}

BOOL __cdecl MfcDialogTemplateGetFontStatic(const DLGTEMPLATE *data, MfcString *face, WORD *size) {
    if (!(dialog_template_style(data) & DS_SETFONT))
        return FALSE;
    const BYTE *field = MfcDialogTemplateGetFontSizeField(data);
    *size = *(const WORD *)field;
    const WCHAR *name = (const WCHAR *)(field + dialog_template_font_header(data));
    string_set(face, name, (int)wcslen(name), string_wide);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDialogTemplateSetTemplate(MfcDialogTemplate *self, const DLGTEMPLATE *data, UINT size) {
    self->size = size;
    if (size + 64 < size)
        return FALSE;
    self->handle = GlobalAlloc(GPTR, size + 64);
    if (!self->handle)
        return FALSE;
    DLGTEMPLATE *copy = GlobalLock(self->handle);
    memcpy(copy, data, size);
    self->system_font = !(dialog_template_style(copy) & DS_SETFONT);
    GlobalUnlock(self->handle);
    return TRUE;
}

MfcDialogTemplate *__attribute__((thiscall)) MfcDialogTemplateConstruct(MfcDialogTemplate *self, const DLGTEMPLATE *data) {
    if (!data) {
        *self = (MfcDialogTemplate){0};
        return self;
    }
    if (!MfcDialogTemplateSetTemplate(self, data, MfcDialogTemplateGetTemplateSize(data)))
        AfxThrowMemoryException();
    return self;
}

MfcDialogTemplate *__attribute__((thiscall)) MfcDialogTemplateConstructHandle(MfcDialogTemplate *self, HGLOBAL source) {
    if (!source) {
        *self = (MfcDialogTemplate){0};
        return self;
    }
    const DLGTEMPLATE *data = GlobalLock(source);
    const BOOL copied = MfcDialogTemplateSetTemplate(self, data, MfcDialogTemplateGetTemplateSize(data));
    GlobalUnlock(source);
    if (!copied)
        AfxThrowMemoryException();
    return self;
}

void __attribute__((thiscall)) MfcDialogTemplateDestroy(MfcDialogTemplate *self) {
    if (self->handle)
        GlobalFree(self->handle);
}

HGLOBAL __attribute__((thiscall)) MfcDialogTemplateDetach(MfcDialogTemplate *self) {
    const HGLOBAL handle = self->handle;
    self->handle = NULL;
    return handle;
}

BOOL __attribute__((thiscall)) MfcDialogTemplateLoad(MfcDialogTemplate *self, LPCWSTR name) {
    const HINSTANCE module = AfxFindResourceHandle(name, (LPCWSTR)RT_DIALOG);
    if (!module)
        return FALSE;
    const HRSRC resource = FindResourceW(module, name, (LPCWSTR)RT_DIALOG);
    if (!resource)
        return FALSE;
    const DLGTEMPLATE *data = LockResource(LoadResource(module, resource));
    return MfcDialogTemplateSetTemplate(self, data, SizeofResource(module, resource));
}

BOOL __attribute__((thiscall)) MfcDialogTemplateHasFont(const MfcDialogTemplate *self) {
    const DLGTEMPLATE *data = GlobalLock(self->handle);
    const DWORD style = dialog_template_style(data);
    GlobalUnlock(self->handle);
    return style & DS_SETFONT;
}

BOOL __attribute__((thiscall)) MfcDialogTemplateGetFont(const MfcDialogTemplate *self, MfcString *face, WORD *size) {
    const DLGTEMPLATE *data = GlobalLock(self->handle);
    const BOOL found = MfcDialogTemplateGetFontStatic(data, face, size);
    GlobalUnlock(self->handle);
    return found;
}

void __attribute__((thiscall)) MfcDialogTemplateGetSizeInDialogUnits(const MfcDialogTemplate *self, SIZE *size) {
    const BYTE *data = GlobalLock(self->handle);
    const size_t offset = dialog_template_extended((const DLGTEMPLATE *)data) ? 22 : 14;
    size->cx = *(const short *)(data + offset);
    size->cy = *(const short *)(data + offset + 2);
    GlobalUnlock(self->handle);
}

// 依字型的平均字元寬（52 個英文字母）與字高把對話單位換算成像素；字型建立失敗時用系統對話單位。
static void convert_dialog_units(const WCHAR *face, WORD point_size, int cx, int cy, SIZE *size) {
    const HDC dc = GetDC(NULL);
    LOGFONTW logical = {0};
    logical.lfHeight = -MulDiv(point_size, GetDeviceCaps(dc, LOGPIXELSY), 72);
    logical.lfWeight = FW_NORMAL;
    logical.lfCharSet = DEFAULT_CHARSET;
    string_crt_check(wcsncpy_s(logical.lfFaceName, ARRAYSIZE(logical.lfFaceName), face, _TRUNCATE));
    int char_width, char_height;
    const HFONT font = CreateFontIndirectW(&logical);
    if (font) {
        const HGDIOBJ previous = SelectObject(dc, font);
        TEXTMETRICW metrics;
        GetTextMetricsW(dc, &metrics);
        char_height = metrics.tmHeight + metrics.tmExternalLeading;
        SIZE extent;
        static const WCHAR letters[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
        GetTextExtentPoint32W(dc, letters, 52, &extent);
        char_width = (extent.cx + 26) / 52;
        SelectObject(dc, previous);
        DeleteObject(font);
    } else {
        char_width = LOWORD(GetDialogBaseUnits());
        char_height = HIWORD(GetDialogBaseUnits());
    }
    ReleaseDC(NULL, dc);
    size->cx = MulDiv(cx, char_width, 4);
    size->cy = MulDiv(cy, char_height, 8);
}

typedef struct MfcTemplatePixels { const MfcDialogTemplate *self; SIZE *size; MfcString face; } MfcTemplatePixels;
static void template_pixels_from_font(void *context) {
    MfcTemplatePixels *call = context;
    WORD point_size = 10;
    MfcDialogTemplateGetFont(call->self, &call->face, &point_size);
    SIZE units;
    MfcDialogTemplateGetSizeInDialogUnits(call->self, &units);
    convert_dialog_units(call->face.characters, point_size, units.cx, units.cy, call->size);
}

void __attribute__((thiscall)) MfcDialogTemplateGetSizeInPixels(const MfcDialogTemplate *self, SIZE *size) {
    if (self->system_font) {
        MfcDialogTemplateGetSizeInDialogUnits(self, size);
        const DWORD base = GetDialogBaseUnits();
        size->cx = size->cx * (int)LOWORD(base) / 4;
        size->cy = size->cy * (int)HIWORD(base) / 8;
        return;
    }
    MfcTemplatePixels call = {self, size, {NULL}};
    MfcStringInit(&call.face);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(template_pixels_from_font, &call, &info);
    MfcStringDestroy(&call.face);
    if (exception)
        mfc_rethrow(exception, info);
}

BOOL __attribute__((thiscall)) MfcDialogTemplateSetFont(MfcDialogTemplate *self, LPCWSTR face, WORD point_size) {
    if (!self->size)
        return FALSE;
    BYTE *data = GlobalLock(self->handle);
    DLGTEMPLATE *header = (DLGTEMPLATE *)data;
    const BOOL extended = dialog_template_extended(header);
    DWORD *style = (DWORD *)(data + (extended ? 12 : 0));
    const BOOL had_font = (*style & DS_SETFONT) != 0;
    *style |= DS_SETFONT;
    const size_t font_header = extended ? 6 : 2;
    const size_t face_length = face ? wcslen(face) : 0;
    if (face_length >= LF_FACESIZE) {
        GlobalUnlock(self->handle);
        return FALSE;
    }
    const size_t new_font = font_header + (face_length + 1) * sizeof(WCHAR);
    BYTE *field = MfcDialogTemplateGetFontSizeField(header);
    const size_t old_font = had_font ? font_header + (wcslen((const WCHAR *)(field + font_header)) + 1) * sizeof(WCHAR) : 0;
    BYTE *old_controls = (BYTE *)(((uintptr_t)field + old_font + 3) & ~(uintptr_t)3);
    BYTE *new_controls = (BYTE *)(((uintptr_t)field + new_font + 3) & ~(uintptr_t)3);
    if (new_font != old_font && dialog_template_items(header)) {
        const size_t remaining = self->size - (size_t)(old_controls - data);
        if (remaining > self->size) {
            GlobalUnlock(self->handle);
            return FALSE;
        }
        memmove(new_controls, old_controls, remaining);
    }
    *(WORD *)field = point_size;
    memmove(field + font_header, face ? face : L"", new_font - font_header);
    self->size += (DWORD)(new_controls - old_controls);
    GlobalUnlock(self->handle);
    self->system_font = FALSE;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDialogTemplateSetSystemFont(MfcDialogTemplate *self, WORD point_size) {
    const WCHAR *face = L"System";
    WORD default_size = 10;
    LOGFONTW logical;
    HGDIOBJ font = GetStockObject(DEFAULT_GUI_FONT);
    if (!font)
        font = GetStockObject(SYSTEM_FONT);
    if (font && GetObjectW(font, sizeof(logical), &logical)) {
        const HDC dc = GetDC(NULL);
        if (logical.lfHeight < 0)
            logical.lfHeight = -logical.lfHeight;
        default_size = (WORD)MulDiv(logical.lfHeight, 72, GetDeviceCaps(dc, LOGPIXELSY));
        ReleaseDC(NULL, dc);
        face = logical.lfFaceName;
    }
    return MfcDialogTemplateSetFont(self, face, point_size ? point_size : default_size);
}

// ---- CWnd 的對話方塊建立與 DLGINIT ----

static LRESULT invoke_default(MfcWindow *window) { return MfcWindowDefault(window); }

static BOOL set_occ_dialog_info(MfcWindow *window, MfcOccDialogInfo *info) {
    const MfcWindowVtable *table = window->vtable;
    return table && table->set_occ_dialog_info ? table->set_occ_dialog_info(window, info) : FALSE;
}

static void post_nc_destroy_virtual(MfcWindow *window) {
    const MfcWindowVtable *table = window->vtable;
    if (table && table->post_nc_destroy)
        table->post_nc_destroy(window);
}

BOOL __attribute__((thiscall)) MfcWindowSetOccDialogInfo(MfcWindow *window, MfcOccDialogInfo *info) {
    (void)window;
    (void)info;
    return FALSE;
}

MfcOccDialogInfo *__attribute__((thiscall)) MfcWindowGetOccDialogInfo(MfcWindow *window) {
    (void)window;
    return NULL;
}

INT_PTR CALLBACK MfcAfxDlgProc(HWND handle, UINT message, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    if (message != WM_INITDIALOG)
        return FALSE;
    MfcDialog *dialog = AfxDynamicDownCast(&mfc_class_CDialog, MfcWindowFromHandlePermanent(handle));
    if (!dialog)
        return TRUE;
    const MfcDialogVtable *table = (const MfcDialogVtable *)dialog->window.vtable;
    return table->on_init_dialog(dialog);
}

typedef struct MfcDialogCreation {
    MfcWindow *window;
    const DLGTEMPLATE *data;
    MfcWindow *parent;
    HINSTANCE instance;
    MfcOccManager *occ;
    MfcOccDialogInfo info;
    HGLOBAL copy;
    HWND handle;
    BOOL aborted;
    MfcString face;
} MfcDialogCreation;

static void create_dialog_body(void *context) {
    MfcDialogCreation *call = context;
    MfcWindow *window = call->window;
    AfxEndDeferRegisterClass(mfc_reg_commctls);
    AfxEndDeferRegisterClass(0xfc000);
    AfxInitNetworkAddressControl();
    AfxRegisterMFCCtrlClasses();
    if (call->occ) {
        if (!set_occ_dialog_info(window, &call->info)) {
            call->aborted = TRUE;
            return;
        }
        call->data = call->occ->vtable->pre_create_dialog(call->occ, &call->info, call->data);
    }
    if (!call->data) {
        call->aborted = TRUE;
        return;
    }
    // 範本沒有指定字型時，以系統對話方塊字型改寫一份副本再建立。
    WORD point_size = 0;
    if (!MfcDialogTemplateGetFontStatic(call->data, &call->face, &point_size)) {
        MfcDialogTemplate replacement;
        MfcDialogTemplateConstruct(&replacement, call->data);
        MfcDialogTemplateSetSystemFont(&replacement, point_size);
        call->copy = MfcDialogTemplateDetach(&replacement);
        MfcDialogTemplateDestroy(&replacement);
        if (call->copy)
            call->data = GlobalLock(call->copy);
    }
    window->modal_result = -1;
    __atomic_fetch_or(&window->flags, MFC_WF_CONTINUEMODAL, __ATOMIC_RELEASE);
    MfcAfxHookWindowCreate(window);
    call->handle = CreateDialogIndirectParamW(call->instance, call->data, call->parent ? call->parent->handle : NULL,
                                              MfcAfxDlgProc, 0);
}

BOOL __attribute__((thiscall)) MfcWindowCreateDlgIndirect(MfcWindow *window, const DLGTEMPLATE *data,
                                                          MfcWindow *parent, HINSTANCE instance) {
    MfcDialogCreation call = {
        .window = window, .data = data, .parent = parent,
        .instance = instance ? instance : AfxGetModuleState()->resource, .occ = AfxGetModuleState()->occ_manager,
    };
    MfcStringInit(&call.face);
    MfcException *exception = mfc_call_guarded(create_dialog_body, &call, NULL);
    MfcStringDestroy(&call.face);
    if (exception) {
        MfcExceptionDelete(exception);
        window->modal_result = -1;
    } else if (call.aborted) {
        return FALSE;
    }
    if (call.occ) {
        call.occ->vtable->post_create_dialog(call.occ, &call.info);
        if (call.handle)
            set_occ_dialog_info(window, NULL);
    }
    if (!MfcAfxUnhookWindowCreate())
        post_nc_destroy_virtual(window);
    // OnInitDialog 期間呼叫 EndDialog 時，建立後立即銷毀。
    if (call.handle && !(__atomic_load_n(&window->flags, __ATOMIC_ACQUIRE) & MFC_WF_CONTINUEMODAL)) {
        DestroyWindow(call.handle);
        call.handle = NULL;
    }
    if (call.copy) {
        GlobalUnlock(call.copy);
        GlobalFree(call.copy);
    }
    return call.handle != NULL;
}

static const DLGTEMPLATE *lock_dialog_resource(LPCWSTR name, HINSTANCE *module) {
    *module = AfxFindResourceHandle(name, (LPCWSTR)RT_DIALOG);
    const HGLOBAL loaded = LoadResource(*module, FindResourceW(*module, name, (LPCWSTR)RT_DIALOG));
    return loaded ? LockResource(loaded) : NULL;
}

BOOL __attribute__((thiscall)) MfcWindowCreateDlg(MfcWindow *window, LPCWSTR name, MfcWindow *parent) {
    HINSTANCE module;
    const DLGTEMPLATE *data = lock_dialog_resource(name, &module);
    return MfcWindowCreateDlgIndirect(window, data, parent, module);
}

BOOL __attribute__((thiscall)) MfcWindowCreateRunDlgIndirect(MfcWindow *window, const DLGTEMPLATE *data,
                                                             MfcWindow *parent, HINSTANCE instance) {
    const BOOL created = MfcWindowCreateDlgIndirect(window, data, parent, instance);
    if (!created)
        return FALSE;
    if (__atomic_load_n(&window->flags, __ATOMIC_ACQUIRE) & MFC_WF_CONTINUEMODAL) {
        const DWORD options = MFC_MLF_SHOWONIDLE | ((MfcWindowGetStyle(window) & DS_NOIDLEMSG) ? MFC_MLF_NOIDLEMSG : 0);
        MfcWindowRunModalLoop(window, options);
    }
    if (window->handle)
        MfcWindowSetPosition(window, NULL, 0, 0, 0, 0,
                             SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE);
    return created;
}

// DLGINIT 資源：{WORD 控制項 ID, WORD 訊息, DWORD 長度, 資料}，以 ID 0 結尾。
BOOL __attribute__((thiscall)) MfcWindowExecuteDlgInitData(MfcWindow *window, void *resource) {
    BOOL ok = TRUE;
    if (resource) {
        const BYTE *cursor = resource;
        for (WORD id; ok && (id = *(const WORD *)cursor) != 0;) {
            WORD message = *(const WORD *)(cursor + 2);
            const DWORD length = *(const DWORD *)(cursor + 4);
            cursor += 8;
            if (message == mfc_dlginit_listbox)
                message = LB_ADDSTRING;
            else if (message == mfc_dlginit_combobox)
                message = CB_ADDSTRING;
            if (message == LB_ADDSTRING || message == CB_ADDSTRING) {
                // 資料是 ANSI 字串，以 A 版訊息送給控制項。
                if (SendDlgItemMessageA(window->handle, id, message, 0, (LPARAM)cursor) == -1)
                    return FALSE;
            } else if (message == mfc_wm_initctrl) {
                // 功能套件控制項的初始化資料：長度與資料直接交給控制項。
                ok = SendDlgItemMessageA(window->handle, id, message, length, (LPARAM)cursor) != -1;
            }
            cursor += length;
        }
        if (!ok)
            return FALSE;
    }
    MfcWindowSendMessageToDescendants(window->handle, mfc_wm_initialupdate, 0, 0, FALSE, FALSE);
    return ok;
}

BOOL __attribute__((thiscall)) MfcWindowExecuteDlgInit(MfcWindow *window, LPCWSTR name) {
    void *data = NULL;
    if (name) {
        const HINSTANCE module = AfxFindResourceHandle(name, MAKEINTRESOURCEW(mfc_rt_dlginit));
        const HRSRC resource = FindResourceW(module, name, MAKEINTRESOURCEW(mfc_rt_dlginit));
        if (resource) {
            const HGLOBAL loaded = LoadResource(module, resource);
            if (!loaded)
                return FALSE;
            data = LockResource(loaded);
        }
    }
    return MfcWindowExecuteDlgInitData(window, data);
}

// ---- CWnd 的 OLE 控制項站台與對話方塊項目 ----

MfcControlSite *__attribute__((thiscall)) MfcWindowGetOleControlSite(const MfcWindow *window, UINT id) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->find_item(container, id) : NULL;
}

// COleControlContainer::AttachControlSite：ID 0 依控制代碼查站台，否則依控制項 ID。
static void container_attach_site(MfcControlContainer *container, MfcWindow *window, UINT id) {
    MfcControlSiteLinks *site = id == 0
        ? MfcPointerMapGetValueAt((const MfcMap *)(const void *)container->site_map, window->handle)
        : (MfcControlSiteLinks *)container->vtable->find_item(container, id);
    if (!site)
        return;
    MfcWindow *previous = site->window;
    if (previous && previous->control_site == (MfcControlSite *)site)
        previous->control_site = NULL;
    window->control_site = (MfcControlSite *)site;
    site->window = window;
}

void __attribute__((thiscall)) MfcWindowAttachControlSite(MfcWindow *window, MfcWindow *parent, UINT id) {
    if (!window->control_site && parent->control_container)
        container_attach_site(parent->control_container, window, id);
}

void __attribute__((thiscall)) MfcWindowAttachControlSiteMap(MfcWindow *window, void *handle_map) {
    (void)handle_map;
    if (!window || window->control_site)
        return;
    MfcWindow *parent = MfcWindowFromHandlePermanent(GetParent(window->handle));
    if (parent && parent->control_container)
        container_attach_site(parent->control_container, window, 0);
}

UINT __attribute__((thiscall)) MfcWindowGetDialogItemInt(const MfcWindow *window, int id, BOOL *translated, BOOL is_signed) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->get_dialog_item_int(container, id, translated, is_signed)
                     : GetDlgItemInt(window->handle, id, translated, is_signed);
}

int __attribute__((thiscall)) MfcWindowGetDialogItemText(const MfcWindow *window, int id, LPWSTR text, int count) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->get_dialog_item_text(container, id, text, count)
                     : (int)GetDlgItemTextW(window->handle, id, text, count);
}

UINT __attribute__((thiscall)) MfcWindowIsDialogButtonChecked(const MfcWindow *window, int id) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->is_dialog_button_checked(container, id) : IsDlgButtonChecked(window->handle, id);
}

void __attribute__((thiscall)) MfcWindowSetDialogItemInt(MfcWindow *window, int id, UINT value, BOOL is_signed) {
    MfcControlContainer *container = window->control_container;
    if (container)
        container->vtable->set_dialog_item_int(container, id, value, is_signed);
    else
        SetDlgItemInt(window->handle, id, value, is_signed);
}

typedef struct MfcWindowlessPaint { MfcControlContainer *container; void *dc; BOOL painted; } MfcWindowlessPaint;

BOOL __attribute__((thiscall)) MfcWindowPaintWindowlessControls(MfcWindow *window, void *dc) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->on_paint(container, dc) : FALSE;
}

// ---- CDialog ----

static const MfcDialogVtable dialog_vtable;

static const MfcDialogVtable *dialog_table(const MfcDialog *dialog) {
    return (const MfcDialogVtable *)dialog->window.vtable;
}

void __attribute__((thiscall)) MfcDialogInitialize(MfcDialog *dialog) {
    dialog->help_id = 0;
    dialog->template_name = NULL;
    dialog->template_handle = NULL;
    dialog->template_data = NULL;
    dialog->dialog_init = NULL;
    dialog->parent = NULL;
    dialog->top_window = NULL;
    dialog->occ_info = NULL;
    dialog->closed_by_end_dialog = FALSE;
}

MfcDialog *__attribute__((thiscall)) MfcDialogConstruct(MfcDialog *dialog) {
    MfcWindowInit(&dialog->window);
    dialog->window.vtable = &dialog_vtable.window;
    MfcDialogInitialize(dialog);
    return dialog;
}

MfcDialog *__attribute__((thiscall)) MfcDialogConstructId(MfcDialog *dialog, UINT id, MfcWindow *parent) {
    MfcDialogConstruct(dialog);
    dialog->parent = parent;
    dialog->template_name = MAKEINTRESOURCEW(LOWORD(id));
    dialog->help_id = id;
    return dialog;
}

MfcDialog *__attribute__((thiscall)) MfcDialogConstructName(MfcDialog *dialog, LPCWSTR name, MfcWindow *parent) {
    MfcDialogConstruct(dialog);
    dialog->parent = parent;
    dialog->template_name = name;
    if (IS_INTRESOURCE(name))
        dialog->help_id = LOWORD((UINT_PTR)name);
    return dialog;
}

void __attribute__((thiscall)) MfcDialogDestroy(MfcDialog *dialog) {
    dialog->window.vtable = &dialog_vtable.window;
    if (dialog->window.handle)
        MfcWindowDestroyWindow(&dialog->window);
    MfcWindowDestroy(&dialog->window);
}

static MfcWindow *__attribute__((thiscall)) delete_dialog(MfcWindow *window, UINT flags) {
    MfcDialogDestroy((MfcDialog *)window);
    if (flags & 1)
        free(window);
    return window;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcDialogGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CDialog;
}

BOOL __attribute__((thiscall)) MfcDialogSetOccDialogInfo(MfcWindow *window, MfcOccDialogInfo *info) {
    ((MfcDialog *)window)->occ_info = info;
    return TRUE;
}

MfcOccDialogInfo *__attribute__((thiscall)) MfcDialogGetOccDialogInfo(MfcWindow *window) {
    return ((MfcDialog *)window)->occ_info;
}

void __attribute__((thiscall)) MfcDialogEndDialog(MfcDialog *dialog, int result) {
    MfcWindow *window = &dialog->window;
    dialog->closed_by_end_dialog = TRUE;
    if (__atomic_load_n(&window->flags, __ATOMIC_ACQUIRE) & (MFC_WF_MODALLOOP | MFC_WF_CONTINUEMODAL)) {
        const MfcWindowVtable *table = window->vtable;
        (table && table->end_modal_loop ? table->end_modal_loop : MfcWindowEndModalLoop)(window, result);
    }
    EndDialog(window->handle, result);
}

BOOL __attribute__((thiscall)) MfcDialogInitModalIndirectHandle(MfcDialog *dialog, HGLOBAL handle, MfcWindow *parent) {
    if (!dialog->parent)
        dialog->parent = parent;
    dialog->template_handle = handle;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDialogInitModalIndirect(MfcDialog *dialog, const DLGTEMPLATE *data,
                                                          MfcWindow *parent, void *dialog_init) {
    if (!dialog->parent)
        dialog->parent = parent;
    dialog->template_data = data;
    dialog->dialog_init = dialog_init;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDialogCreateIndirectInstance(MfcDialog *dialog, HGLOBAL handle, MfcWindow *parent,
                                                               HINSTANCE instance) {
    const DLGTEMPLATE *data = LockResource(handle);
    dialog->dialog_init = NULL;
    return MfcWindowCreateDlgIndirect(&dialog->window, data, parent ? parent : main_window(), instance);
}

BOOL __attribute__((thiscall)) MfcDialogCreateIndirectTemplateInstance(MfcDialog *dialog, const DLGTEMPLATE *data,
                                                                       MfcWindow *parent, void *dialog_init,
                                                                       HINSTANCE instance) {
    MfcWindow *owner = parent ? parent : main_window();
    dialog->dialog_init = dialog_init;
    return MfcWindowCreateDlgIndirect(&dialog->window, data, owner, instance);
}

BOOL __attribute__((thiscall)) MfcDialogCreateIndirectHandle(MfcDialog *dialog, HGLOBAL handle, MfcWindow *parent) {
    return MfcDialogCreateIndirectInstance(dialog, handle, parent, NULL);
}

BOOL __attribute__((thiscall)) MfcDialogCreateIndirect(MfcDialog *dialog, const DLGTEMPLATE *data, MfcWindow *parent,
                                                       void *dialog_init) {
    return MfcDialogCreateIndirectTemplateInstance(dialog, data, parent, dialog_init, NULL);
}

BOOL __attribute__((thiscall)) MfcDialogCreate(MfcDialog *dialog, LPCWSTR name, MfcWindow *parent) {
    dialog->template_name = name;
    if (IS_INTRESOURCE(name) && !dialog->help_id)
        dialog->help_id = LOWORD((UINT_PTR)name);
    const HINSTANCE module = AfxFindResourceHandle(name, (LPCWSTR)RT_DIALOG);
    const HGLOBAL loaded = LoadResource(module, FindResourceW(module, name, (LPCWSTR)RT_DIALOG));
    return MfcDialogCreateIndirectInstance(dialog, loaded, parent, module);
}

BOOL __attribute__((thiscall)) MfcDialogCreateId(MfcDialog *dialog, UINT id, MfcWindow *parent) {
    return dialog_table(dialog)->create(dialog, MAKEINTRESOURCEW(LOWORD(id)), parent);
}

HWND __attribute__((thiscall)) MfcDialogPreModal(MfcDialog *dialog) {
    if (AfxGetModuleState()->application)
        MfcAppDoEnableModeless(FALSE);
    const HWND owner = MfcWindowGetSafeOwnerHandle(dialog->parent ? dialog->parent->handle : NULL, &dialog->top_window);
    MfcAfxHookWindowCreate(&dialog->window);
    return owner;
}

void __attribute__((thiscall)) MfcDialogPostModal(MfcDialog *dialog) {
    MfcAfxUnhookWindowCreate();
    MfcWindowDetach(&dialog->window);
    if (IsWindow(dialog->top_window))
        EnableWindow(dialog->top_window, TRUE);
    dialog->top_window = NULL;
    if (AfxGetModuleState()->application)
        MfcAppDoEnableModeless(TRUE);
}

typedef struct MfcModalRun {
    MfcDialog *dialog;
    const DLGTEMPLATE *data;
    HWND owner;
    HINSTANCE instance;
} MfcModalRun;

static void run_modal_dialog(void *context) {
    MfcModalRun *run = context;
    MfcDialog *dialog = run->dialog;
    MfcAfxHookWindowCreate(&dialog->window);
    if (!MfcWindowCreateRunDlgIndirect(&dialog->window, run->data, MfcWindowFromHandle(run->owner), run->instance) &&
        !dialog->closed_by_end_dialog) {
        // 資源模組找不到範本引用的類別或圖示時，改以應用程式模組再試一次。
        MfcWindowCreateRunDlgIndirect(&dialog->window, run->data, MfcWindowFromHandle(run->owner),
                                      AfxGetModuleState()->instance);
    }
    dialog->closed_by_end_dialog = FALSE;
}

INT_PTR __attribute__((thiscall)) MfcDialogDoModal(MfcDialog *dialog) {
    MfcWindow *window = &dialog->window;
    const DLGTEMPLATE *data = dialog->template_data;
    HGLOBAL resource = dialog->template_handle;
    HINSTANCE instance = AfxGetModuleState()->resource;
    if (dialog->template_name) {
        instance = AfxFindResourceHandle(dialog->template_name, (LPCWSTR)RT_DIALOG);
        resource = LoadResource(instance, FindResourceW(instance, dialog->template_name, (LPCWSTR)RT_DIALOG));
    }
    if (resource)
        data = LockResource(resource);
    if (!data)
        return -1;
    const HWND owner = MfcDialogPreModal(dialog);
    MfcAfxUnhookWindowCreate();
    BOOL enable_owner = FALSE, enable_main = FALSE;
    MfcWindow *main = NULL;
    if (owner && owner != GetDesktopWindow() && IsWindowEnabled(owner)) {
        EnableWindow(owner, FALSE);
        enable_owner = TRUE;
        main = main_window();
        if (main && is_frame_window(main) && MfcWindowIsEnabled(main)) {
            MfcWindowEnable(main, FALSE);
            enable_main = TRUE;
        }
    }
    MfcModalRun run = {dialog, data, owner, instance};
    MfcException *exception = mfc_call_guarded(run_modal_dialog, &run, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        window->modal_result = -1;
    }
    if (enable_main)
        MfcWindowEnable(main, TRUE);
    if (enable_owner)
        EnableWindow(owner, TRUE);
    if (owner && GetActiveWindow() == window->handle)
        SetActiveWindow(owner);
    const MfcWindowVtable *table = window->vtable;
    (table && table->destroy_window ? table->destroy_window : MfcWindowDestroyWindow)(window);
    MfcDialogPostModal(dialog);
    return window->modal_result;
}

BOOL __attribute__((thiscall)) MfcDialogOnInitDialog(MfcDialog *dialog) {
    MfcWindow *window = &dialog->window;
    const BOOL initialized = dialog->dialog_init ? MfcWindowExecuteDlgInitData(window, dialog->dialog_init)
                                                 : MfcWindowExecuteDlgInit(window, dialog->template_name);
    if (!initialized || (MfcWindowLoadDynamicLayoutResource(window, dialog->template_name),
                         !MfcWindowUpdateData(window, FALSE))) {
        MfcDialogEndDialog(dialog, -1);
        return FALSE;
    }
    MfcWindow *help = MfcWindowGetDialogItem(window, mfc_id_help);
    if (help)
        MfcWindowShow(help, AfxHelpEnabled() ? SW_SHOW : SW_HIDE);
    return TRUE;
}

void __attribute__((thiscall)) MfcDialogOnOK(MfcDialog *dialog) {
    if (MfcWindowUpdateData(&dialog->window, TRUE))
        MfcDialogEndDialog(dialog, IDOK);
}

void __attribute__((thiscall)) MfcDialogOnCancel(MfcDialog *dialog) { MfcDialogEndDialog(dialog, IDCANCEL); }

void __attribute__((thiscall)) MfcDialogPreInitDialog(MfcDialog *dialog) { (void)dialog; }

void __attribute__((thiscall)) MfcDialogOnSetFontVirtual(MfcDialog *dialog, void *font) {
    (void)dialog;
    (void)font;
}

BOOL __attribute__((thiscall)) MfcDialogCheckAutoCenter(MfcWindow *window) {
    MfcDialog *dialog = (MfcDialog *)window;
    const DLGTEMPLATE *data = dialog->template_data;
    HGLOBAL resource = dialog->template_handle;
    if (dialog->template_name) {
        const HINSTANCE module = AfxFindResourceHandle(dialog->template_name, (LPCWSTR)RT_DIALOG);
        resource = LoadResource(module, FindResourceW(module, dialog->template_name, (LPCWSTR)RT_DIALOG));
    }
    if (resource)
        data = LockResource(resource);
    if (!data)
        return TRUE;
    const BYTE *bytes = (const BYTE *)data;
    const BOOL extended = dialog_template_extended(data);
    const DWORD style = dialog_template_style(data);
    const WORD x = *(const WORD *)(bytes + (extended ? 0x12 : 0x0a));
    const WORD y = *(const WORD *)(bytes + (extended ? 0x14 : 0x0c));
    // 範本指定位置、DS_ABSALIGN、DS_CENTERMOUSE 或 DS_CENTER 時不另外置中。
    return !(style & (DS_ABSALIGN | DS_CENTER | DS_CENTERMOUSE)) && x == 0 && y == 0;
}

BOOL __attribute__((thiscall)) MfcDialogPreTranslateMessage(MfcWindow *window, MSG *message) {
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    MfcFrameWindow *frame = MfcWindowGetTopLevelFrame(window);
    if (frame && frame->help_mode)
        return FALSE;
    if (message->message == WM_KEYDOWN && (message->wParam == VK_ESCAPE || message->wParam == VK_CANCEL) &&
        (GetWindowLongW(message->hwnd, GWL_STYLE) & ES_MULTILINE)) {
        WCHAR name[32];
        GetClassNameW(message->hwnd, name, ARRAYSIZE(name));
        if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, name, -1, L"Edit", -1) == CSTR_EQUAL) {
            const HWND cancel = GetDlgItem(window->handle, IDCANCEL);
            if (!cancel || IsWindowEnabled(cancel)) {
                SendMessageW(window->handle, WM_COMMAND, IDCANCEL, 0);
                return TRUE;
            }
        }
    }
    return MfcWindowPreTranslateInput(window, message);
}

BOOL __attribute__((thiscall)) MfcDialogOnCmdMsg(void *object, UINT id, int code, void *extra, MfcCommandHandlerInfo *info) {
    MfcWindow *window = object;
    if (MfcCommandTargetOnCmdMsg(object, id, code, extra, info))
        return TRUE;
    // 對話方塊未處理的命令（非系統命令）再交給擁有者與目前執行緒。
    if ((code != 0 && code != -1) || !(id & 0x8000) || id >= 0xf000)
        return FALSE;
    MfcWindow *parent = MfcWindowFromHandle(GetParent(window->handle));
    if (parent && route_command(parent, id, code, extra, info))
        return TRUE;
    MfcWinThread *thread = AfxGetModuleThreadState()->current_thread;
    return thread && route_command(thread, id, code, extra, info);
}

LRESULT __attribute__((thiscall)) MfcDialogHandleInitDialog(MfcDialog *dialog, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    MfcWindow *window = &dialog->window;
    dialog_table(dialog)->pre_init_dialog(dialog);
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    if (occ && dialog->occ_info) {
        const BOOL created = dialog->dialog_init
            ? occ->vtable->create_dialog_controls_data(occ, window, dialog->dialog_init, dialog->occ_info)
            : occ->vtable->create_dialog_controls(occ, window, dialog->template_name, dialog->occ_info);
        if (!created) {
            MfcDialogEndDialog(dialog, -1);
            return FALSE;
        }
    }
    LRESULT result = invoke_default(window);
    // OLE 控制項容器的對話方塊：焦點交給第一個定位停駐點控制項，回傳 FALSE 表示已自行設定焦點。
    if (result && (window->flags & MFC_WF_OLECTLCONTAINER)) {
        if (window->control_container)
            window->control_container->focus_site = NULL;
        MfcWindow *first = MfcWindowFromHandle(GetNextDlgTabItem(window->handle, NULL, FALSE));
        if (first) {
            MfcWindowSetFocus(first);
            result = FALSE;
        }
    }
    return result;
}

void __attribute__((thiscall)) MfcDialogOnSetFont(MfcDialog *dialog, void *font, BOOL redraw) {
    (void)redraw;
    dialog_table(dialog)->on_set_font(dialog, font);
    invoke_default(&dialog->window);
}

static void paint_dialog(void *context) {
    MfcWindowlessPaint *call = context;
    call->painted = call->container ? call->container->vtable->on_paint(call->container, call->dc) : FALSE;
}

void __attribute__((thiscall)) MfcDialogOnPaint(MfcDialog *dialog) {
    MfcWindow *window = &dialog->window;
    MfcPaintDC dc;
    MfcPaintDCConstruct(&dc, window);
    MfcWindowlessPaint call = {window->control_container, &dc, FALSE};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(paint_dialog, &call, &info);
    if (!exception && !call.painted) {
        MfcPaintDCDestruct(&dc);
        invoke_default(window);
        return;
    }
    MfcPaintDCDestruct(&dc);
    if (exception)
        mfc_rethrow(exception, info);
}

// 重新啟動管理員以 ENDSESSION_CLOSEAPP 關閉主視窗時，詢問應用程式是否支援重新啟動。
static MfcWinApp *closing_application(const MfcDialog *dialog) {
    MfcWinApp *app = (MfcWinApp *)AfxGetModuleState()->application;
    if (!app || app->thread.main_window != &dialog->window)
        return NULL;
    return (AfxGetThreadState()->last_sent_message.lParam & ENDSESSION_CLOSEAPP) ? app : NULL;
}

BOOL __attribute__((thiscall)) MfcDialogOnQueryEndSession(MfcDialog *dialog) {
    MfcWinApp *app = closing_application(dialog);
    return app ? ((const MfcWinAppVtable *)app->thread.vtable)->supports_restart(app) : TRUE;
}

void __attribute__((thiscall)) MfcDialogOnEndSession(MfcDialog *dialog, BOOL ending) {
    if (!ending)
        return;
    MfcWinApp *app = closing_application(dialog);
    if (!app)
        return;
    void *handler = ((const MfcWinAppVtable *)app->thread.vtable)->get_data_recovery_handler(app);
    if (handler)
        ((void (__attribute__((thiscall)) *)(void *, BOOL))virtual_slot(handler, 15))(handler, TRUE);
}

LRESULT __attribute__((thiscall)) MfcDialogOnCommandHelp(MfcDialog *dialog, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    if (!lparam && dialog->help_id)
        lparam = mfc_hid_base_resource + dialog->help_id;
    if (!lparam)
        return FALSE;
    MfcWinApp *app = (MfcWinApp *)AfxGetModuleState()->application;
    if (app)
        ((const MfcWinAppVtable *)app->thread.vtable)->win_help_internal(app, (DWORD_PTR)lparam, HELP_CONTEXT);
    return TRUE;
}

LRESULT __attribute__((thiscall)) MfcDialogOnHelpHitTest(MfcDialog *dialog, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    return dialog->help_id ? mfc_hid_base_resource + dialog->help_id : 0;
}

static void __attribute__((thiscall)) dialog_command_ok(MfcDialog *dialog) { dialog_table(dialog)->on_ok(dialog); }
static void __attribute__((thiscall)) dialog_command_cancel(MfcDialog *dialog) { dialog_table(dialog)->on_cancel(dialog); }

const MfcMessageMap *WINAPI MfcDialogThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_COMMAND, 0, IDOK, IDOK, 58, dialog_command_ok},
        {WM_COMMAND, 0, IDCANCEL, IDCANCEL, 58, dialog_command_cancel},
        {mfc_wm_commandhelp, 0, 0, 0, 14, MfcDialogOnCommandHelp},
        {mfc_wm_helphittest, 0, 0, 0, 14, MfcDialogOnHelpHitTest},
        {WM_INITDIALOG, 0, 0, 0, 14, MfcDialogHandleInitDialog},
        {WM_SETFONT, 0, 0, 0, 88, MfcDialogOnSetFont},
        {WM_PAINT, 0, 0, 0, 19, MfcDialogOnPaint},
        {WM_QUERYENDSESSION, 0, 0, 0, 30, MfcDialogOnQueryEndSession},
        {WM_ENDSESSION, 0, 0, 0, 20, MfcDialogOnEndSession},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcDialogMessageMap(const void *object) {
    (void)object;
    return MfcDialogThisMessageMap();
}

static const MfcDialogVtable dialog_vtable = {
    .window = {
        .runtime_class = MfcDialogGetRuntimeClass, .destroy = delete_dialog,
        .on_command_message = MfcDialogOnCmdMsg, .message_map = MfcDialogMessageMap,
        .pre_translate = MfcDialogPreTranslateMessage, .check_auto_center = MfcDialogCheckAutoCenter,
        .set_occ_dialog_info = MfcDialogSetOccDialogInfo, .get_occ_dialog_info = MfcDialogGetOccDialogInfo,
        MFC_WINDOW_COMMON_METHODS,
    },
    .create_id = MfcDialogCreateId, .create = MfcDialogCreate,
    .create_indirect_handle = MfcDialogCreateIndirectHandle, .create_indirect = MfcDialogCreateIndirect,
    .do_modal = MfcDialogDoModal, .on_init_dialog = MfcDialogOnInitDialog, .on_set_font = MfcDialogOnSetFontVirtual,
    .on_ok = MfcDialogOnOK, .on_cancel = MfcDialogOnCancel, .pre_init_dialog = MfcDialogPreInitDialog,
};
