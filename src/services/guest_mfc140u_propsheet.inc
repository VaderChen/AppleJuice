// ---- CPropertyPage／CPropertySheet ----
// 屬性表的視窗、分頁控制項與按鈕由 comctl32 的 PropertySheetW 建立；MFC 只提供頁面描述與通知轉送。
// DoModal 也以 PSH_MODELESS 建立，再由 RunModalLoop 等到 PSM_GETCURRENTPAGEHWND 傳回 NULL（按下確定、取消或完成）。
// 頁面的 PROPSHEETPAGEW 每次建立屬性表時複製一份，範本預先載入並改用屬性表字型，再以 PSP_DLGINDIRECT 交出。

void MfcDefault_ret_0(void);
void MfcDefault_zero_0(void);
void MfcDefault_one_0(void);
void MfcDefault_zero_4(void);

#include "mfc140u_propsheet_abi.h"

enum {
    mfc_wizard_flags = PSH_WIZARD | PSH_WIZARD97,
    mfc_id_apply_now = 0x3021, mfc_id_wizback = 0x3023, mfc_id_wiznext = 0x3024, mfc_id_wizfinish = 0x3025,
    mfc_id_tab = 0x3020, mfc_id_help_command = 0xe146,
};

static const WCHAR mfc_close_pending_property[] = L"AfxClosePending";

static const MfcPropertyPageVtable property_page_vtable;
static const MfcPropertySheetVtable property_sheet_vtable;

static const MfcPropertyPageVtable *property_page_table(const MfcPropertyPage *page) {
    return (const MfcPropertyPageVtable *)page->dialog.window.vtable;
}

static const MfcPropertySheetVtable *property_sheet_table(const MfcPropertySheet *sheet) {
    return (const MfcPropertySheetVtable *)sheet->window.vtable;
}

static void property_destroy_window(MfcWindow *window) {
    const MfcWindowVtable *table = window->vtable;
    (table && table->destroy_window ? table->destroy_window : MfcWindowDestroyWindow)(window);
}

// GetPage：頁面清單的索引超出範圍時擲出無效引數例外。
static MfcPropertyPage *property_sheet_page(const MfcPropertySheet *sheet, INT_PTR index) {
    if (index < 0 || index >= sheet->pages.size)
        AfxThrowInvalidArgException();
    return ((MfcPropertyPage **)sheet->pages.data)[index];
}

static HWND property_sheet_tab(const MfcPropertySheet *sheet) {
    MfcWindow *tab = MfcWindowFromHandle((HWND)SendMessageW(sheet->window.handle, PSM_GETTABCONTROL, 0, 0));
    if (!tab)
        AfxThrowInvalidArgException();
    return tab->handle;
}

// ---- 屬性表字型 ----

typedef struct MfcPropertySheetFont {
    WCHAR *face;
    WORD size;
} MfcPropertySheetFont;

static MfcPropertySheetFont property_sheet_fonts[2];

// AfxGetPropSheetFont：comctl32 屬性表（1006）或精靈（1020）範本的字型，依種類各快取一次。
// comctl32 沒有範本資源時，使用它實際建立屬性表所用的 MS Shell Dlg 8 點；大小 0xFFFF 表示沒有字型。
BOOL WINAPI AfxGetPropSheetFont(MfcString *face, WORD *size, BOOL wizard) {
    MfcPropertySheetFont *font = &property_sheet_fonts[wizard ? 1 : 0];
    WCHAR *cached = __atomic_load_n(&font->face, __ATOMIC_ACQUIRE);
    if (!cached) {
        MfcString found;
        MfcStringInit(&found);
        WORD found_size = 0;
        const HMODULE comctl = GetModuleHandleW(L"comctl32.dll");
        const HRSRC resource =
            comctl ? FindResourceW(comctl, MAKEINTRESOURCEW(wizard ? 1020 : 1006), (LPCWSTR)RT_DIALOG) : NULL;
        const HGLOBAL loaded = resource ? LoadResource(comctl, resource) : NULL;
        const DLGTEMPLATE *data = loaded ? LockResource(loaded) : NULL;
        if (!data || !MfcDialogTemplateGetFontStatic(data, &found, &found_size)) {
            MfcStringSetStringW(&found, L"MS Shell Dlg");
            found_size = 8;
        }
        const size_t length = wcslen(found.characters);
        WCHAR *copy = malloc((length + 1) * sizeof(WCHAR));
        if (!copy) {
            MfcStringDestroy(&found);
            AfxThrowMemoryException();
        }
        memcpy(copy, found.characters, (length + 1) * sizeof(WCHAR));
        MfcStringDestroy(&found);
        __atomic_store_n(&font->size, found_size, __ATOMIC_RELAXED);
        WCHAR *expected = NULL;
        if (__atomic_compare_exchange_n(&font->face, &expected, copy, FALSE, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
            cached = copy;
        } else {
            free(copy);
            cached = expected;
        }
    }
    MfcStringSetStringW(face, cached);
    *size = __atomic_load_n(&font->size, __ATOMIC_RELAXED);
    return *size != 0xffff;
}

// 頁面範本字型與屬性表字型不同（或沒有字型）時，複製一份改用屬性表字型的範本；相同則傳回 NULL。
static HGLOBAL property_page_change_font(const DLGTEMPLATE *data, BOOL wizard) {
    MfcString sheet_face;
    MfcStringInit(&sheet_face);
    WORD sheet_size = 0;
    HGLOBAL changed = NULL;
    if (AfxGetPropSheetFont(&sheet_face, &sheet_size, wizard)) {
        MfcString page_face;
        MfcStringInit(&page_face);
        WORD page_size = 0;
        const BOOL has_font = MfcDialogTemplateGetFontStatic(data, &page_face, &page_size);
        if (!has_font || wcscmp(page_face.characters, sheet_face.characters) != 0 || page_size != sheet_size) {
            MfcDialogTemplate copy;
            MfcDialogTemplateConstruct(&copy, data);
            MfcDialogTemplateSetFont(&copy, sheet_face.characters, sheet_size);
            changed = MfcDialogTemplateDetach(&copy);
        }
        MfcStringDestroy(&page_face);
    }
    MfcStringDestroy(&sheet_face);
    return changed;
}

// ---- 回呼 ----

static void property_hook_page(void *page) { MfcAfxHookWindowCreate(page); }

// PSPCB_CREATE：頁面對話方塊建立前接上 CPropertyPage（lParam）；PSPCB_RELEASE：取消尚未接上的掛勾。
UINT CALLBACK AfxPropPageCallback(HWND window, UINT message, PROPSHEETPAGEW *psp) {
    (void)window;
    if (message == PSPCB_CREATE) {
        const void *info = NULL;
        MfcException *exception = mfc_call_guarded(property_hook_page, (void *)psp->lParam, &info);
        if (exception) {
            MfcExceptionDelete(exception);
            return 0;
        }
        return 1;
    }
    if (message == PSPCB_RELEASE)
        MfcAfxUnhookWindowCreate();
    return 0;
}

// PSCB_PRECREATE：把 Create 指定的樣式寫入屬性表範本，保留範本原本的 DS_SETFONT；有修改才傳回 TRUE。
// 一般 DLGTEMPLATE 先放 style 再放 exStyle；DLGTEMPLATEEX（dlgVer 1、signature 0xFFFF）在 +8 放 exStyle、+12 放 style。
int CALLBACK AfxPropSheetCallback(HWND window, UINT message, LPARAM lparam) {
    (void)window;
    if (message != PSCB_PRECREATE || !lparam)
        return 0;
    const MfcThreadState *state = AfxGetThreadState();
    DWORD *fields = (DWORD *)lparam;
    const WORD *words = (const WORD *)lparam;
    const BOOL extended = words[0] == 1 && words[1] == 0xffff;
    DWORD *style = extended ? fields + 3 : fields;
    DWORD *ex_style = extended ? fields + 2 : fields + 1;
    if (*style == state->property_style && *ex_style == state->property_ex_style)
        return 0;
    DWORD previous = 0;
    VirtualProtect(fields, extended ? 16 : sizeof(DLGTEMPLATE), PAGE_READWRITE, &previous);
    *style = (*style & DS_SETFONT) ? (state->property_style | DS_SETFONT) : (state->property_style & ~(DWORD)DS_SETFONT);
    *ex_style = state->property_ex_style;
    return 1;
}

// ---- CPropertyPage ----

void __attribute__((thiscall)) MfcPropertyPageAllocPSP(MfcPropertyPage *page, DWORD size) {
    if (!size)
        size = MFC_PROPSHEETPAGE_V4_SIZE;
    // 呼叫端指定較舊版本的 dwSize 時仍配置完整結構，避免後續設定欄位寫出界；dwSize 保留呼叫端的值。
    const size_t allocated = size < MFC_PROPSHEETPAGE_V4_SIZE ? MFC_PROPSHEETPAGE_V4_SIZE : size;
    PROPSHEETPAGEW *psp = malloc(allocated);
    page->psp = psp;
    if (!psp)
        AfxThrowMemoryException();
    memset(psp, 0, allocated);
    psp->dwSize = size;
}

void __attribute__((thiscall)) MfcPropertyPageCommonConstruct(MfcPropertyPage *page, LPCWSTR name, UINT caption) {
    PROPSHEETPAGEW *psp = page->psp;
    psp->dwFlags = PSP_USECALLBACK;
    if (name)
        psp->hInstance = AfxFindResourceHandle(name, (LPCWSTR)RT_DIALOG);
    psp->pszTemplate = name;
    psp->pfnDlgProc = (DLGPROC)MfcAfxDlgProc;
    psp->lParam = (LPARAM)page;
    psp->pfnCallback = AfxPropPageCallback;
    if (caption) {
        if (!MfcStringLoadStringW(&page->caption, caption))
            AfxThrowInvalidArgException();
        psp->pszTitle = page->caption.characters;
        psp->dwFlags |= PSP_USETITLE;
    }
    if (AfxHelpEnabled())
        psp->dwFlags |= PSP_HASHELP;
    if (IS_INTRESOURCE(name))
        page->dialog.help_id = LOWORD((UINT_PTR)name);
    page->dialog.template_name = psp->pszTemplate;
    page->first_set_active = TRUE;
    AfxRegisterMFCCtrlClasses();
}

void __attribute__((thiscall)) MfcPropertyPageCommonConstructHeaders(MfcPropertyPage *page, LPCWSTR name, UINT caption,
                                                                    UINT header_title, UINT header_subtitle) {
    MfcPropertyPageCommonConstruct(page, name, caption);
    if (header_title && !MfcStringLoadStringW(&page->header_title, header_title))
        AfxThrowInvalidArgException();
    if (header_subtitle && !MfcStringLoadStringW(&page->header_subtitle, header_subtitle))
        AfxThrowInvalidArgException();
}

static void property_page_members(MfcPropertyPage *page) {
    MfcDialogConstruct(&page->dialog);
    page->dialog.window.vtable = &property_page_vtable.dialog.window;
    page->psp = NULL;
    MfcStringInit(&page->caption);
    page->first_set_active = FALSE;
    MfcStringInit(&page->header_title);
    MfcStringInit(&page->header_subtitle);
}

void __attribute__((thiscall)) MfcPropertyPageDestruct(MfcPropertyPage *page);

typedef struct MfcPropertyPageBuild {
    MfcPropertyPage *page;
    LPCWSTR name;
    UINT caption, header_title, header_subtitle;
    DWORD size;
    BOOL headers;
} MfcPropertyPageBuild;

static void property_page_build(void *context) {
    MfcPropertyPageBuild *build = context;
    MfcPropertyPageAllocPSP(build->page, build->size);
    if (build->headers)
        MfcPropertyPageCommonConstructHeaders(build->page, build->name, build->caption, build->header_title,
                                              build->header_subtitle);
    else
        MfcPropertyPageCommonConstruct(build->page, build->name, build->caption);
}

// 建構途中擲出例外時，比照 C++ 建構子展開已建立的成員與 CDialog 基底後再擲回。
static MfcPropertyPage *property_page_construct(MfcPropertyPageBuild *build, BOOL require_name) {
    property_page_members(build->page);
    if (require_name && !build->name) {
        MfcPropertyPageDestruct(build->page);
        AfxThrowInvalidArgException();
    }
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(property_page_build, build, &info);
    if (exception) {
        MfcPropertyPageDestruct(build->page);
        mfc_rethrow(exception, info);
    }
    return build->page;
}

MfcPropertyPage *__attribute__((thiscall)) MfcPropertyPageConstruct(MfcPropertyPage *page) {
    MfcPropertyPageBuild build = {.page = page};
    return property_page_construct(&build, FALSE);
}

MfcPropertyPage *__attribute__((thiscall)) MfcPropertyPageConstructId(MfcPropertyPage *page, UINT id, UINT caption,
                                                                     DWORD size) {
    MfcPropertyPageBuild build = {.page = page, .name = MAKEINTRESOURCEW(LOWORD(id)), .caption = caption, .size = size};
    return property_page_construct(&build, FALSE);
}

MfcPropertyPage *__attribute__((thiscall)) MfcPropertyPageConstructIdHeaders(MfcPropertyPage *page, UINT id,
                                                                            UINT caption, UINT header_title,
                                                                            UINT header_subtitle, DWORD size) {
    MfcPropertyPageBuild build = {.page = page, .name = MAKEINTRESOURCEW(LOWORD(id)), .caption = caption,
                                  .header_title = header_title, .header_subtitle = header_subtitle,
                                  .size = size, .headers = TRUE};
    return property_page_construct(&build, FALSE);
}

MfcPropertyPage *__attribute__((thiscall)) MfcPropertyPageConstructName(MfcPropertyPage *page, LPCWSTR name,
                                                                       UINT caption, DWORD size) {
    MfcPropertyPageBuild build = {.page = page, .name = name, .caption = caption, .size = size};
    return property_page_construct(&build, TRUE);
}

MfcPropertyPage *__attribute__((thiscall)) MfcPropertyPageConstructNameHeaders(MfcPropertyPage *page, LPCWSTR name,
                                                                              UINT caption, UINT header_title,
                                                                              UINT header_subtitle, DWORD size) {
    MfcPropertyPageBuild build = {.page = page, .name = name, .caption = caption, .header_title = header_title,
                                  .header_subtitle = header_subtitle, .size = size, .headers = TRUE};
    return property_page_construct(&build, FALSE);
}

// Construct：以預設建構子建立後再指定範本與標題；字串形式的範本名稱不可為 NULL。
void __attribute__((thiscall)) MfcPropertyPageSetupId(MfcPropertyPage *page, UINT id, UINT caption) {
    MfcPropertyPageCommonConstruct(page, MAKEINTRESOURCEW(LOWORD(id)), caption);
}

void __attribute__((thiscall)) MfcPropertyPageSetupIdHeaders(MfcPropertyPage *page, UINT id, UINT caption,
                                                            UINT header_title, UINT header_subtitle) {
    MfcPropertyPageCommonConstructHeaders(page, MAKEINTRESOURCEW(LOWORD(id)), caption, header_title, header_subtitle);
}

void __attribute__((thiscall)) MfcPropertyPageSetupName(MfcPropertyPage *page, LPCWSTR name, UINT caption) {
    if (!IS_INTRESOURCE(name) && !name)
        AfxThrowInvalidArgException();
    MfcPropertyPageCommonConstruct(page, name, caption);
}

void __attribute__((thiscall)) MfcPropertyPageSetupNameHeaders(MfcPropertyPage *page, LPCWSTR name, UINT caption,
                                                              UINT header_title, UINT header_subtitle) {
    if (!IS_INTRESOURCE(name) && !name)
        AfxThrowInvalidArgException();
    MfcPropertyPageCommonConstructHeaders(page, name, caption, header_title, header_subtitle);
}

// Cleanup：交還 OLE 控制項管理員為頁面範本拆出的控制項資訊。
void __attribute__((thiscall)) MfcPropertyPageCleanup(MfcPropertyPage *page) {
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    if (!occ || !page->dialog.occ_info)
        return;
    occ->vtable->post_create_dialog(occ, page->dialog.occ_info);
    free(page->dialog.occ_info);
    page->dialog.occ_info = NULL;
}

void __attribute__((thiscall)) MfcPropertyPageDestruct(MfcPropertyPage *page) {
    page->dialog.window.vtable = &property_page_vtable.dialog.window;
    free(page->psp);
    page->psp = NULL;
    MfcPropertyPageCleanup(page);
    if (page->dialog.template_handle) {
        GlobalFree(page->dialog.template_handle);
        page->dialog.template_handle = NULL;
    }
    MfcStringDestroy(&page->header_subtitle);
    MfcStringDestroy(&page->header_title);
    MfcStringDestroy(&page->caption);
    MfcDialogDestroy(&page->dialog);
}

static MfcWindow *__attribute__((thiscall)) delete_property_page(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcPropertyPageDestruct, sizeof(MfcPropertyPage));
}

static const MfcRuntimeClass *__attribute__((thiscall)) property_page_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CPropertyPage;
}

// InitDialogInfo：讓 OLE 控制項管理員拆出範本中的 OLE 控制項，傳回只含一般控制項的範本。
const DLGTEMPLATE *__attribute__((thiscall)) MfcPropertyPageInitDialogInfo(MfcPropertyPage *page,
                                                                          const DLGTEMPLATE *data) {
    MfcPropertyPageCleanup(page);
    page->dialog.occ_info = malloc(sizeof(MfcOccDialogInfo));
    if (!page->dialog.occ_info)
        AfxThrowMemoryException();
    memset(page->dialog.occ_info, 0, sizeof(MfcOccDialogInfo));
    MfcOccManager *occ = AfxGetModuleState()->occ_manager;
    return occ->vtable->pre_create_dialog(occ, page->dialog.occ_info, data);
}

// PreProcessPageTemplate：載入範本、拆出 OLE 控制項並統一字型，改以 PSP_DLGINDIRECT 交給 comctl32。
// 改過字型的範本由頁面擁有（m_hDialogTemplate），下次處理或解構時釋放。
void __attribute__((thiscall)) MfcPropertyPagePreProcessPageTemplate(MfcPropertyPage *page, PROPSHEETPAGEW *psp,
                                                                    BOOL wizard) {
    const DLGTEMPLATE *data = psp->pResource;
    if (!(psp->dwFlags & PSP_DLGINDIRECT)) {
        const HRSRC resource = FindResourceW(psp->hInstance, psp->pszTemplate, (LPCWSTR)RT_DIALOG);
        const HGLOBAL loaded = resource ? LoadResource(psp->hInstance, resource) : NULL;
        data = loaded ? LockResource(loaded) : NULL;
        if (!data)
            AfxThrowResourceException();
    }
    if (AfxGetModuleState()->occ_manager)
        data = MfcPropertyPageInitDialogInfo(page, data);
    const HGLOBAL changed = property_page_change_font(data, wizard);
    if (page->dialog.template_handle) {
        GlobalFree(page->dialog.template_handle);
        page->dialog.template_handle = NULL;
    }
    if (changed) {
        data = (const DLGTEMPLATE *)changed;
        page->dialog.template_handle = changed;
    }
    psp->dwFlags |= PSP_DLGINDIRECT;
    psp->pResource = data;
}

MfcPropertySheet *__attribute__((thiscall)) MfcPropertyPageGetParentSheet(MfcPropertyPage *page) {
    for (MfcWindow *window = MfcWindowFromHandle(GetParent(page->dialog.window.handle)); window;
         window = MfcWindowFromHandle(GetParent(window->handle))) {
        MfcPropertySheet *sheet = AfxDynamicDownCast(&mfc_class_CPropertySheet, window);
        if (sheet)
            return sheet;
    }
    return NULL;
}

// 精靈頁回傳的範本資源編號換成屬性表中對應頁面已處理範本的位址，comctl32 才能找到要切換的頁面。
LRESULT __attribute__((thiscall)) MfcPropertyPageMapWizardResult(MfcPropertyPage *page, LRESULT result) {
    if (result == 0 || result == -1)
        return result;
    MfcPropertySheet *sheet = property_page_table(page)->get_parent_sheet(page);
    if (!sheet || !sheet->header.ppsp)
        return result;
    const BYTE *entry = (const BYTE *)sheet->header.ppsp;
    for (INT_PTR index = 0; index < sheet->pages.size && (UINT)index < sheet->header.nPages; ++index) {
        const PROPSHEETPAGEW *copy = (const PROPSHEETPAGEW *)entry;
        if ((LRESULT)property_sheet_page(sheet, index)->psp->pszTemplate == result)
            return (LRESULT)copy->pResource;
        if (!copy->dwSize)
            break;
        entry += copy->dwSize;
    }
    return result;
}

BOOL __attribute__((thiscall)) MfcPropertyPageIsButtonEnabled(MfcPropertyPage *page, int id) {
    const HWND button = GetDlgItem(GetParent(page->dialog.window.handle), id);
    return button && IsWindowEnabled(button);
}

BOOL __attribute__((thiscall)) MfcPropertyPageOnApply(MfcPropertyPage *page) {
    property_page_table(page)->dialog.on_ok(&page->dialog);
    return TRUE;
}

void __attribute__((thiscall)) MfcPropertyPageOnReset(MfcPropertyPage *page) {
    property_page_table(page)->dialog.on_cancel(&page->dialog);
}

// 第一次啟用時把頁面加入屬性表的動態版面配置；之後每次啟用都把成員資料送回控制項。
BOOL __attribute__((thiscall)) MfcPropertyPageOnSetActive(MfcPropertyPage *page) {
    MfcWindow *window = &page->dialog.window;
    if (page->first_set_active) {
        MfcPropertySheet *sheet =
            AfxDynamicDownCast(&mfc_class_CPropertySheet, MfcWindowFromHandle(GetParent(window->handle)));
        MfcDynamicLayout *layout = sheet ? sheet->window.dynamic_layout : NULL;
        if (layout && !MfcDynamicLayoutFindItem(layout, window->handle) && layout->items.count &&
            property_sheet_table(sheet)->can_add_page_to_dynamic_layout(sheet))
            MfcDynamicLayoutAddItemHandle(layout, window->handle, 0, 0, 100, 100);
    }
    const MfcWindowVtable *table = window->vtable;
    (table->resize_dynamic_layout ? table->resize_dynamic_layout : MfcWindowResizeDynamicLayout)(window);
    if (page->first_set_active)
        page->first_set_active = FALSE;
    else
        MfcWindowUpdateData(window, FALSE);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcPropertyPageOnKillActive(MfcPropertyPage *page) {
    return MfcWindowUpdateData(&page->dialog.window, TRUE) != 0;
}

// 由 Create 建立的非強制回應精靈按下完成後，送 WM_NULL 讓訊息迴圈重新檢查屬性表是否已關閉。
BOOL __attribute__((thiscall)) MfcPropertyPageOnWizardFinish(MfcPropertyPage *page) {
    if (!MfcWindowUpdateData(&page->dialog.window, TRUE))
        return FALSE;
    MfcPropertySheet *sheet = property_page_table(page)->get_parent_sheet(page);
    if (sheet && sheet->window.handle && sheet->modeless && (sheet->header.dwFlags & mfc_wizard_flags))
        PostMessageW(sheet->window.handle, WM_NULL, 0, 0);
    return TRUE;
}

HWND __attribute__((thiscall)) MfcPropertyPageOnWizardFinishEx(MfcPropertyPage *page) {
    return property_page_table(page)->on_wizard_finish(page) ? NULL : (HWND)1;
}

// 只處理屬性表或頁面本身送出的 PSN_* 通知；處理過的通知以 *result 回覆 comctl32。
BOOL __attribute__((thiscall)) MfcPropertyPageOnNotify(MfcWindow *window, WPARAM wparam, LPARAM lparam, LRESULT *result) {
    if (MfcWindowOnNotify(window, wparam, lparam, result))
        return TRUE;
    MfcPropertyPage *page = (MfcPropertyPage *)window;
    const NMHDR *header = (const NMHDR *)lparam;
    if (header->hwndFrom != window->handle && header->hwndFrom != GetParent(window->handle))
        return FALSE;
    const MfcPropertyPageVtable *table = property_page_table(page);
    switch ((int)header->code) {
    case PSN_SETACTIVE: {
        // DoModal 已結束（不在強制回應迴圈中）且不是 Create 建立的屬性表時，拒絕再啟用頁面。
        const MfcPropertySheet *sheet = table->get_parent_sheet(page);
        if (sheet && !(__atomic_load_n(&sheet->window.flags, __ATOMIC_ACQUIRE) & MFC_WF_CONTINUEMODAL) &&
            !sheet->modeless && !(sheet->header.dwFlags & MFC_PSH_AEROWIZARD))
            *result = -1;
        else
            *result = table->on_set_active(page) ? 0 : -1;
        return TRUE;
    }
    case PSN_KILLACTIVE:
        *result = !table->on_kill_active(page);
        return TRUE;
    case PSN_APPLY:
        *result = table->on_apply(page) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE;
        return TRUE;
    case PSN_RESET:
        table->on_reset(page);
        return TRUE;
    case PSN_QUERYCANCEL:
        *result = !table->on_query_cancel(page);
        return TRUE;
    case PSN_WIZBACK:
        *result = MfcPropertyPageMapWizardResult(page, table->on_wizard_back(page));
        return TRUE;
    case PSN_WIZNEXT:
        *result = MfcPropertyPageMapWizardResult(page, table->on_wizard_next(page));
        return TRUE;
    case PSN_WIZFINISH:
        *result = (LRESULT)table->on_wizard_finish_ex(page);
        return TRUE;
    case PSN_HELP:
        SendMessageW(window->handle, WM_COMMAND, mfc_id_help_command, 0);
        return TRUE;
    default:
        return FALSE;
    }
}

void __attribute__((thiscall)) MfcPropertyPageSetModified(MfcPropertyPage *page, BOOL changed) {
    if (!page->dialog.window.handle)
        return;
    MfcPropertySheet *sheet = property_page_table(page)->get_parent_sheet(page);
    if (sheet && sheet->window.handle)
        SendMessageW(sheet->window.handle, changed ? PSM_CHANGED : PSM_UNCHANGED, (WPARAM)page->dialog.window.handle,
                     0);
}

LRESULT __attribute__((thiscall)) MfcPropertyPageQuerySiblings(MfcPropertyPage *page, WPARAM wparam, LPARAM lparam) {
    MfcPropertySheet *sheet = property_page_table(page)->get_parent_sheet(page);
    return sheet && sheet->window.handle ? SendMessageW(sheet->window.handle, PSM_QUERYSIBLINGS, wparam, lparam) : 0;
}

void __attribute__((thiscall)) MfcPropertyPageCancelToClose(MfcPropertyPage *page) {
    MfcPropertySheet *sheet = property_page_table(page)->get_parent_sheet(page);
    if (sheet && sheet->window.handle)
        SendMessageW(sheet->window.handle, PSM_CANCELTOCLOSE, 0, 0);
}

void __attribute__((thiscall)) MfcPropertySheetEndDialog(MfcPropertySheet *sheet, int result);

void __attribute__((thiscall)) MfcPropertyPageEndDialog(MfcPropertyPage *page, int result) {
    MfcPropertySheet *sheet = property_page_table(page)->get_parent_sheet(page);
    if (sheet)
        MfcPropertySheetEndDialog(sheet, result);
}

// 先讓控制項自行反映 WM_CTLCOLOR*，否則交給 CWnd 的預設處理。
HBRUSH __attribute__((thiscall)) MfcPropertyPageOnCtlColor(MfcPropertyPage *page, MfcDC *dc, MfcWindow *control,
                                                          UINT type) {
    LRESULT result = 0;
    if (control && MfcWindowSendChildNotifyLastMsg(control, &result))
        return (HBRUSH)result;
    return MfcWindowOnCtlColor(&page->dialog.window, dc, control, type);
}

// 頁面不自行處理對話方塊按鍵；Tab 與加速鍵由上層屬性表的 PreTranslateMessage 處理。
BOOL __attribute__((thiscall)) MfcPropertyPagePreTranslateMessage(MfcWindow *window, MSG *message) {
    MfcWindowPreTranslateMessage(window, message);
    return FALSE;
}

const MfcMessageMap *WINAPI MfcPropertyPageThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {mfc_wm_ctlcolor, 0, 0, 0, 8, MfcPropertyPageOnCtlColor},
        {0},
    };
    static const MfcMessageMap map = {MfcDialogThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *__attribute__((thiscall)) property_page_message_map(const void *object) {
    (void)object;
    return MfcPropertyPageThisMessageMap();
}

// ---- CPropertySheet ----

void __attribute__((thiscall)) MfcPropertySheetCommonConstruct(MfcPropertySheet *sheet, MfcWindow *parent, UINT select) {
    memset(&sheet->header, 0, sizeof(sheet->header));
    sheet->header.dwSize = sizeof(PROPSHEETHEADERW);
    sheet->header.dwFlags = PSH_PROPSHEETPAGE;
    sheet->header.pszCaption = sheet->caption.characters;
    sheet->header.nStartPage = select;
    sheet->stacked = TRUE;
    sheet->modeless = FALSE;
    sheet->min_size = (SIZE){0, 0};
    if (AfxHelpEnabled())
        sheet->header.dwFlags |= PSH_HASHELP;
    sheet->parent = parent;
}

void __attribute__((thiscall)) MfcPropertySheetCommonConstructBitmaps(MfcPropertySheet *sheet, MfcWindow *parent,
                                                                     UINT select, HBITMAP watermark,
                                                                     HPALETTE palette, HBITMAP header) {
    MfcPropertySheetCommonConstruct(sheet, parent, select);
    if (watermark) {
        sheet->header.dwFlags |= PSH_WATERMARK | PSH_USEHBMWATERMARK;
        sheet->header.hbmWatermark = watermark;
    }
    if (palette) {
        sheet->header.dwFlags |= PSH_USEHPLWATERMARK;
        sheet->header.hplWatermark = palette;
    }
    if (header) {
        sheet->header.dwFlags |= PSH_HEADER | PSH_USEHBMHEADER;
        sheet->header.hbmHeader = header;
    }
}

static void property_sheet_members(MfcPropertySheet *sheet) {
    MfcWindowInit(&sheet->window);
    sheet->window.vtable = &property_sheet_vtable.window;
    memset(&sheet->header, 0, sizeof(sheet->header));
    MfcPtrArrayConstruct(&sheet->pages);
    MfcStringInit(&sheet->caption);
    sheet->parent = NULL;
    sheet->stacked = TRUE;
    sheet->modeless = FALSE;
    sheet->min_size = (SIZE){0, 0};
}

void __attribute__((thiscall)) MfcPropertySheetDestruct(MfcPropertySheet *sheet) {
    sheet->window.vtable = &property_sheet_vtable.window;
    free((void *)sheet->header.ppsp);
    sheet->header.ppsp = NULL;
    MfcStringDestroy(&sheet->caption);
    MfcPlainArrayDestruct(&sheet->pages);
    MfcWindowDestroy(&sheet->window);
}

static MfcWindow *__attribute__((thiscall)) delete_property_sheet(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcPropertySheetDestruct, sizeof(MfcPropertySheet));
}

static const MfcRuntimeClass *__attribute__((thiscall)) property_sheet_runtime_class(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CPropertySheet;
}

typedef struct MfcPropertySheetBuild {
    MfcPropertySheet *sheet;
    LPCWSTR text;
    UINT caption, select;
    MfcWindow *parent;
    HBITMAP watermark, header;
    HPALETTE palette;
    BOOL load_caption, bitmaps;
} MfcPropertySheetBuild;

static void property_sheet_build(void *context) {
    MfcPropertySheetBuild *build = context;
    MfcPropertySheet *sheet = build->sheet;
    if (build->text)
        MfcStringSetStringW(&sheet->caption, build->text);
    else if (build->load_caption && !MfcStringLoadStringW(&sheet->caption, build->caption))
        AfxThrowInvalidArgException();
    if (build->bitmaps)
        MfcPropertySheetCommonConstructBitmaps(sheet, build->parent, build->select, build->watermark, build->palette,
                                               build->header);
    else
        MfcPropertySheetCommonConstruct(sheet, build->parent, build->select);
}

// 建構途中擲出例外時展開頁面清單、標題字串與 CWnd 基底後再擲回。
static MfcPropertySheet *property_sheet_construct(MfcPropertySheetBuild *build, BOOL require_text) {
    property_sheet_members(build->sheet);
    if (require_text && !build->text) {
        MfcPropertySheetDestruct(build->sheet);
        AfxThrowInvalidArgException();
    }
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(property_sheet_build, build, &info);
    if (exception) {
        MfcPropertySheetDestruct(build->sheet);
        mfc_rethrow(exception, info);
    }
    return build->sheet;
}

MfcPropertySheet *__attribute__((thiscall)) MfcPropertySheetConstruct(MfcPropertySheet *sheet) {
    MfcPropertySheetBuild build = {.sheet = sheet};
    return property_sheet_construct(&build, FALSE);
}

MfcPropertySheet *__attribute__((thiscall)) MfcPropertySheetConstructId(MfcPropertySheet *sheet, UINT caption,
                                                                       MfcWindow *parent, UINT select) {
    // 標題字串編號必須能載入，否則擲出無效引數例外。
    MfcPropertySheetBuild build = {.sheet = sheet, .caption = caption, .parent = parent, .select = select,
                                   .load_caption = TRUE};
    return property_sheet_construct(&build, FALSE);
}

MfcPropertySheet *__attribute__((thiscall)) MfcPropertySheetConstructIdBitmaps(MfcPropertySheet *sheet, UINT caption,
                                                                              MfcWindow *parent, UINT select,
                                                                              HBITMAP watermark, HPALETTE palette,
                                                                              HBITMAP header) {
    MfcPropertySheetBuild build = {.sheet = sheet, .caption = caption, .parent = parent, .select = select,
                                   .watermark = watermark, .palette = palette, .header = header,
                                   .load_caption = TRUE, .bitmaps = TRUE};
    return property_sheet_construct(&build, FALSE);
}

MfcPropertySheet *__attribute__((thiscall)) MfcPropertySheetConstructName(MfcPropertySheet *sheet, LPCWSTR caption,
                                                                         MfcWindow *parent, UINT select) {
    MfcPropertySheetBuild build = {.sheet = sheet, .text = caption, .parent = parent, .select = select};
    return property_sheet_construct(&build, TRUE);
}

MfcPropertySheet *__attribute__((thiscall)) MfcPropertySheetConstructNameBitmaps(MfcPropertySheet *sheet,
                                                                                LPCWSTR caption, MfcWindow *parent,
                                                                                UINT select, HBITMAP watermark,
                                                                                HPALETTE palette, HBITMAP header) {
    MfcPropertySheetBuild build = {.sheet = sheet, .text = caption, .parent = parent, .select = select,
                                   .watermark = watermark, .palette = palette, .header = header, .bitmaps = TRUE};
    return property_sheet_construct(&build, TRUE);
}

// Construct：預設建構後再指定標題與起始頁；標題字串編號載入失敗或字串為 NULL 時擲出無效引數例外。
void __attribute__((thiscall)) MfcPropertySheetSetupId(MfcPropertySheet *sheet, UINT caption, MfcWindow *parent,
                                                      UINT select) {
    if (!MfcStringLoadStringW(&sheet->caption, caption))
        AfxThrowInvalidArgException();
    MfcPropertySheetCommonConstruct(sheet, parent, select);
}

void __attribute__((thiscall)) MfcPropertySheetSetupIdBitmaps(MfcPropertySheet *sheet, UINT caption, MfcWindow *parent,
                                                             UINT select, HBITMAP watermark, HPALETTE palette,
                                                             HBITMAP header) {
    if (!MfcStringLoadStringW(&sheet->caption, caption))
        AfxThrowInvalidArgException();
    MfcPropertySheetCommonConstructBitmaps(sheet, parent, select, watermark, palette, header);
}

void __attribute__((thiscall)) MfcPropertySheetSetupName(MfcPropertySheet *sheet, LPCWSTR caption, MfcWindow *parent,
                                                        UINT select) {
    if (!caption)
        AfxThrowInvalidArgException();
    MfcStringSetStringW(&sheet->caption, caption);
    MfcPropertySheetCommonConstruct(sheet, parent, select);
}

void __attribute__((thiscall)) MfcPropertySheetSetupNameBitmaps(MfcPropertySheet *sheet, LPCWSTR caption,
                                                               MfcWindow *parent, UINT select, HBITMAP watermark,
                                                               HPALETTE palette, HBITMAP header) {
    if (!caption)
        AfxThrowInvalidArgException();
    MfcStringSetStringW(&sheet->caption, caption);
    MfcPropertySheetCommonConstructBitmaps(sheet, parent, select, watermark, palette, header);
}

void __attribute__((thiscall)) MfcPropertySheetEnableStackedTabs(MfcPropertySheet *sheet, BOOL stacked) {
    sheet->stacked = stacked;
}

// 視窗尚未建立時只更新標題與 PSH_PROPTITLE；建立後交給 PSM_SETTITLE。
void __attribute__((thiscall)) MfcPropertySheetSetTitle(MfcPropertySheet *sheet, LPCWSTR text, UINT style) {
    if (sheet->window.handle) {
        SendMessageW(sheet->window.handle, PSM_SETTITLEW, style, (LPARAM)text);
        return;
    }
    MfcStringSetStringW(&sheet->caption, text ? text : L"");
    sheet->header.pszCaption = sheet->caption.characters;
    sheet->header.dwFlags = (sheet->header.dwFlags & ~(DWORD)PSH_PROPTITLE) | style;
}

int __attribute__((thiscall)) MfcPropertySheetGetPageCount(const MfcPropertySheet *sheet) {
    if (!sheet->window.handle)
        return (int)sheet->pages.size;
    return (int)SendMessageW(property_sheet_tab(sheet), TCM_GETITEMCOUNT, 0, 0);
}

int __attribute__((thiscall)) MfcPropertySheetGetActiveIndex(const MfcPropertySheet *sheet) {
    if (!sheet->window.handle)
        return (int)sheet->header.nStartPage;
    return (int)SendMessageW(property_sheet_tab(sheet), TCM_GETCURSEL, 0, 0);
}

MfcPropertyPage *__attribute__((thiscall)) MfcPropertySheetGetActivePage(const MfcPropertySheet *sheet) {
    if (sheet->window.handle)
        return (MfcPropertyPage *)MfcWindowFromHandle(
            (HWND)SendMessageW(sheet->window.handle, PSM_GETCURRENTPAGEHWND, 0, 0));
    return property_sheet_page(sheet, MfcPropertySheetGetActiveIndex(sheet));
}

int __attribute__((thiscall)) MfcPropertySheetGetPageIndex(MfcPropertySheet *sheet, MfcPropertyPage *page) {
    for (int index = 0; index < MfcPropertySheetGetPageCount(sheet); ++index)
        if (property_sheet_page(sheet, index) == page)
            return index;
    return -1;
}

BOOL __attribute__((thiscall)) MfcPropertySheetSetActivePage(MfcPropertySheet *sheet, int index) {
    if (!sheet->window.handle) {
        sheet->header.nStartPage = (UINT)index;
        return TRUE;
    }
    return (BOOL)SendMessageW(sheet->window.handle, PSM_SETCURSEL, (WPARAM)index, 0);
}

BOOL __attribute__((thiscall)) MfcPropertySheetSetActivePagePointer(MfcPropertySheet *sheet, MfcPropertyPage *page) {
    if (!page)
        AfxThrowInvalidArgException();
    return MfcPropertySheetSetActivePage(sheet, MfcPropertySheetGetPageIndex(sheet, page));
}

static void property_sheet_header_titles(PROPSHEETPAGEW *copy, const MfcPropertyPage *page) {
    if (!MfcStringIsEmpty(&page->header_title)) {
        copy->dwFlags |= PSP_USEHEADERTITLE;
        copy->pszHeaderTitle = page->header_title.characters;
    }
    if (!MfcStringIsEmpty(&page->header_subtitle)) {
        copy->dwFlags |= PSP_USEHEADERSUBTITLE;
        copy->pszHeaderSubTitle = page->header_subtitle.characters;
    }
}

// BuildPropPageArray：依頁面順序串接各頁 PROPSHEETPAGEW 的副本（各自依 dwSize 前進），並預先處理範本。
void __attribute__((thiscall)) MfcPropertySheetBuildPropPageArray(MfcPropertySheet *sheet) {
    free((void *)sheet->header.ppsp);
    sheet->header.ppsp = NULL;
    size_t total = 0;
    for (INT_PTR index = 0; index < sheet->pages.size; ++index)
        total += property_sheet_page(sheet, index)->psp->dwSize;
    BYTE *entries = malloc(total ? total : 1);
    if (!entries)
        AfxThrowMemoryException();
    sheet->header.ppsp = (LPCPROPSHEETPAGEW)entries;
    const BOOL wizard = (sheet->header.dwFlags & mfc_wizard_flags) != 0;
    BYTE *cursor = entries;
    for (INT_PTR index = 0; index < sheet->pages.size; ++index) {
        MfcPropertyPage *page = property_sheet_page(sheet, index);
        PROPSHEETPAGEW *copy = (PROPSHEETPAGEW *)cursor;
        memcpy(copy, page->psp, page->psp->dwSize);
        property_sheet_header_titles(copy, page);
        MfcPropertyPagePreProcessPageTemplate(page, copy, wizard);
        cursor += copy->dwSize;
    }
    sheet->header.nPages = (UINT)sheet->pages.size;
}

// AddPage：屬性表已建立時另外接在 PROPSHEETPAGEW 陣列尾端，建立 HPROPSHEETPAGE 後以 PSM_ADDPAGE 加入。
void __attribute__((thiscall)) MfcPropertySheetAddPage(MfcPropertySheet *sheet, MfcPropertyPage *page) {
    if (!page)
        AfxThrowInvalidArgException();
    MfcDWordArraySetAtGrow(&sheet->pages, sheet->pages.size, (DWORD)(UINT_PTR)page);
    if (!sheet->window.handle)
        return;
    size_t used = 0;
    const BYTE *existing = (const BYTE *)sheet->header.ppsp;
    for (UINT index = 0; index < sheet->header.nPages; ++index)
        used += ((const PROPSHEETPAGEW *)(existing + used))->dwSize;
    const size_t size = page->psp->dwSize;
    BYTE *entries = realloc((void *)sheet->header.ppsp, used + size);
    if (!entries)
        AfxThrowMemoryException();
    sheet->header.ppsp = (LPCPROPSHEETPAGEW)entries;
    PROPSHEETPAGEW *copy = (PROPSHEETPAGEW *)(entries + used);
    memcpy(copy, page->psp, size);
    MfcPropertyPagePreProcessPageTemplate(page, copy, (sheet->header.dwFlags & mfc_wizard_flags) != 0);
    property_sheet_header_titles(copy, page);
    const HPROPSHEETPAGE handle = CreatePropertySheetPageW(copy);
    if (!handle)
        AfxThrowMemoryException();
    if (!SendMessageW(sheet->window.handle, PSM_ADDPAGE, 0, (LPARAM)handle)) {
        DestroyPropertySheetPage(handle);
        AfxThrowMemoryException();
    }
    ++sheet->header.nPages;
}

// RemovePage 只從頁面清單移除；PROPSHEETPAGEW 陣列與 nPages 保持不變。
void __attribute__((thiscall)) MfcPropertySheetRemovePage(MfcPropertySheet *sheet, int index) {
    if (sheet->window.handle)
        SendMessageW(sheet->window.handle, PSM_REMOVEPAGE, (WPARAM)index, 0);
    MfcDWordArrayRemoveAt(&sheet->pages, index, 1);
}

void __attribute__((thiscall)) MfcPropertySheetRemovePagePointer(MfcPropertySheet *sheet, MfcPropertyPage *page) {
    if (!page)
        AfxThrowInvalidArgException();
    MfcPropertySheetRemovePage(sheet, MfcPropertySheetGetPageIndex(sheet, page));
}

BOOL __attribute__((thiscall)) MfcPropertySheetContinueModal(MfcWindow *window) {
    return (__atomic_load_n(&window->flags, __ATOMIC_ACQUIRE) & MFC_WF_CONTINUEMODAL) &&
           SendMessageW(window->handle, PSM_GETCURRENTPAGEHWND, 0, 0) != 0;
}

void __attribute__((thiscall)) MfcPropertySheetEndDialog(MfcPropertySheet *sheet, int result) {
    MfcWindowEndModalLoop(&sheet->window, result);
    PostMessageW(sheet->window.handle, PSM_PRESSBUTTON, PSBTN_CANCEL, 0);
}

static void property_sheet_register_classes(void) {
    AfxEndDeferRegisterClass(0x10);
    AfxEndDeferRegisterClass(0xfc000);
    AfxInitNetworkAddressControl();
}

// Create：建立非強制回應屬性表。樣式由 PSCB_PRECREATE 回呼套用（-1 表示依精靈與否選預設樣式），
// 並在視窗上留下 AfxClosePending 標記，讓 PreTranslateMessage 在使用者按下確定或取消後終結視窗。
BOOL __attribute__((thiscall)) MfcPropertySheetCreate(MfcPropertySheet *sheet, MfcWindow *parent, DWORD style,
                                                     DWORD ex_style) {
    if (sheet->header.dwFlags & MFC_PSH_AEROWIZARD)
        AfxThrowInvalidArgException();
    MfcThreadState *state = AfxGetThreadState();
    if (style == (DWORD)-1)
        style = (sheet->header.dwFlags & mfc_wizard_flags)
            ? (DS_3DLOOK | DS_SETFONT | DS_MODALFRAME | DS_CONTEXTHELP | WS_POPUP | WS_VISIBLE | WS_CAPTION)
            : (DS_3DLOOK | DS_SETFONT | DS_MODALFRAME | DS_CONTEXTHELP | WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU);
    state->property_style = style;
    state->property_ex_style = ex_style;
    property_sheet_register_classes();
    property_sheet_table(sheet)->build_prop_page_array(sheet);
    sheet->header.dwFlags |= PSH_MODELESS | PSH_USECALLBACK;
    sheet->modeless = TRUE;
    sheet->header.pfnCallback = AfxPropSheetCallback;
    sheet->header.hwndParent = parent ? parent->handle : NULL;
    MfcWindow *window = &sheet->window;
    MfcAfxHookWindowCreate(window);
    const INT_PTR created = PropertySheetW(&sheet->header);
    if (created == -1) {
        MfcAfxUnhookWindowCreate();
        return FALSE;
    }
    if (!MfcAfxUnhookWindowCreate())
        post_nc_destroy_virtual(window);
    const HGLOBAL pending = GlobalAlloc(GMEM_ZEROINIT, sizeof(DWORD));
    DWORD *flag = GlobalLock(pending);
    if (flag) {
        *flag = 1;
        GlobalUnlock(pending);
        if (SetPropW(window->handle, mfc_close_pending_property, pending))
            return created != 0;
    }
    if (pending)
        GlobalFree(pending);
    property_destroy_window(window);
    return FALSE;
}

// DoModal：停用擁有者後以非強制回應方式建立，再由 RunModalLoop 執行到屬性表關閉；Aero 精靈直接使用強制回應。
int __attribute__((thiscall)) MfcPropertySheetDoModal(MfcPropertySheet *sheet) {
    MfcWindow *window = &sheet->window;
    property_sheet_register_classes();
    property_sheet_table(sheet)->build_prop_page_array(sheet);
    const BOOL application = AfxGetModuleState()->application != NULL;
    if (application)
        MfcAppDoEnableModeless(FALSE);
    HWND top = NULL;
    const HWND owner = MfcWindowGetSafeOwnerHandle(sheet->parent ? sheet->parent->handle : NULL, &top);
    sheet->header.hwndParent = owner;
    BOOL disabled_owner = FALSE;
    if (owner && IsWindowEnabled(owner)) {
        EnableWindow(owner, FALSE);
        disabled_owner = TRUE;
    }
    const HWND capture = GetCapture();
    if (capture)
        SendMessageW(capture, WM_CANCELMODE, 0, 0);
    const BOOL aero = (sheet->header.dwFlags & MFC_PSH_AEROWIZARD) != 0;
    window->modal_result = 0;
    if (!aero)
        __atomic_fetch_or(&window->flags, MFC_WF_CONTINUEMODAL, __ATOMIC_RELEASE);
    MfcAfxHookWindowCreate(window);
    int result;
    if (aero) {
        result = (int)PropertySheetW(&sheet->header);
        MfcAfxUnhookWindowCreate();
        window->handle = NULL;
    } else {
        sheet->header.dwFlags |= PSH_MODELESS;
        const INT_PTR created = PropertySheetW(&sheet->header);
        sheet->header.dwFlags &= ~(DWORD)PSH_MODELESS;
        MfcAfxUnhookWindowCreate();
        if (!created || created == -1)
            __atomic_fetch_and(&window->flags, ~(UINT)MFC_WF_CONTINUEMODAL, __ATOMIC_RELEASE);
        result = window->modal_result;
        if (continue_modal(window)) {
            const DWORD options = ((MfcWindowGetStyle(window) & DS_NOIDLEMSG) ? MFC_MLF_NOIDLEMSG : 0) |
                                  MFC_MLF_SHOWONIDLE;
            result = MfcWindowRunModalLoop(window, options);
        }
        if (window->handle)
            MfcWindowSetPosition(window, NULL, 0, 0, 0, 0,
                                 SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }
    if (disabled_owner)
        EnableWindow(owner, TRUE);
    if (owner && GetActiveWindow() == window->handle)
        SetActiveWindow(owner);
    if (!aero)
        property_destroy_window(window);
    if (application)
        MfcAppDoEnableModeless(TRUE);
    if (top)
        EnableWindow(top, TRUE);
    return result;
}

static void property_screen_to_client(HWND window, RECT *rect) {
    ScreenToClient(window, (POINT *)&rect->left);
    ScreenToClient(window, (POINT *)&rect->right);
}

static const int property_sheet_buttons[] = {IDOK, IDCANCEL, mfc_id_apply_now, IDHELP};

// OnInitDialog：不堆疊分頁時拿掉 TCS_MULTILINE；非精靈時先把分頁控制項縮成標籤列高度（32 DLU），
// 按鈕與屬性表一起上移，再交由 comctl32 依頁面大小重新配置。Create 建立的非精靈屬性表另外隱藏底部按鈕。
BOOL __attribute__((thiscall)) MfcPropertySheetOnInitDialog(MfcPropertySheet *sheet) {
    MfcWindow *window = &sheet->window;
    const HWND handle = window->handle;
    if (!sheet->stacked) {
        const HWND tab = GetDlgItem(handle, mfc_id_tab);
        if (tab) {
            const LONG style = GetWindowLongW(tab, GWL_STYLE);
            if (style & TCS_MULTILINE)
                SetWindowLongW(tab, GWL_STYLE, style & ~TCS_MULTILINE);
        }
    }
    const BOOL wizard = (sheet->header.dwFlags & mfc_wizard_flags) != 0;
    if (!wizard) {
        const HWND tab = GetDlgItem(handle, mfc_id_tab);
        RECT tab_rect = {0};
        GetWindowRect(tab, &tab_rect);
        property_screen_to_client(handle, &tab_rect);
        RECT header = {0, 0, 0, 32};
        MapDialogRect(handle, &header);
        if (header.bottom < tab_rect.bottom) {
            const int shrink = tab_rect.bottom - tab_rect.top - header.bottom;
            SetWindowPos(tab, NULL, 0, 0, tab_rect.right - tab_rect.left, header.bottom,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            for (size_t index = 0; index < ARRAYSIZE(property_sheet_buttons); ++index) {
                const HWND button = GetDlgItem(handle, property_sheet_buttons[index]);
                if (!button)
                    continue;
                RECT rect = {0};
                GetWindowRect(button, &rect);
                property_screen_to_client(handle, &rect);
                SetWindowPos(button, NULL, rect.left, rect.top - shrink, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RECT outer = {0};
            GetWindowRect(handle, &outer);
            MfcWindowSetPosition(window, NULL, 0, 0, outer.right - outer.left, outer.bottom - outer.top - shrink,
                                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    const BOOL result = (BOOL)MfcWindowDefault(window);
    if (sheet->modeless && !wizard) {
        RECT outer = {0}, ok = {0};
        GetWindowRect(handle, &outer);
        const HWND ok_button = GetDlgItem(handle, IDOK);
        if (ok_button) {
            GetWindowRect(ok_button, &ok);
            MfcWindowSetPosition(window, NULL, 0, 0, outer.right - outer.left, ok.top - outer.top,
                                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        for (size_t index = 0; index < ARRAYSIZE(property_sheet_buttons); ++index) {
            const HWND button = GetDlgItem(handle, property_sheet_buttons[index]);
            if (button) {
                ShowWindow(button, SW_HIDE);
                EnableWindow(button, FALSE);
            }
        }
    }
    if (!(MfcWindowGetStyle(window) & WS_CHILD))
        MfcWindowCenter(window, NULL);
    return result;
}

// HandleInitDialog：OnInitDialog 之後，動態版面配置記下目前大小為最小追蹤大小，並加入尚未登錄的子視窗：
// 按鈕固定在右下、左側導覽窗格只延展高度、其他控制項與可加入版面的頁面延展寬高。
LRESULT __attribute__((thiscall)) MfcPropertySheetHandleInitDialog(MfcPropertySheet *sheet, WPARAM wparam,
                                                                  LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    const MfcPropertySheetVtable *table = property_sheet_table(sheet);
    const LRESULT result = table->on_init_dialog(sheet);
    MfcDynamicLayout *layout = sheet->window.dynamic_layout;
    if (!layout)
        return result;
    RECT outer = {0};
    GetWindowRect(sheet->window.handle, &outer);
    sheet->min_size = (SIZE){outer.right - outer.left, outer.bottom - outer.top};
    for (MfcWindow *child = MfcWindowFromHandle(GetWindow(sheet->window.handle, GW_CHILD)); child && child->handle;
         child = MfcWindowFromHandle(GetWindow(child->handle, GW_HWNDNEXT))) {
        const HWND handle = child->handle;
        if (MfcDynamicLayoutFindItem(layout, handle))
            continue;
        if (SendMessageW(handle, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON)
            MfcDynamicLayoutAddItemHandle(layout, handle, 100, 100, 0, 0);
        else if (table->is_left_navigation_pane(sheet, handle))
            MfcDynamicLayoutAddItemHandle(layout, handle, 0, 0, 0, 100);
        else if (!AfxDynamicDownCast(&mfc_class_CPropertyPage, child) || table->can_add_page_to_dynamic_layout(sheet))
            MfcDynamicLayoutAddItemHandle(layout, handle, 0, 0, 100, 100);
    }
    return result;
}

void __attribute__((thiscall)) MfcPropertySheetOnClose(MfcPropertySheet *sheet) {
    sheet->window.modal_result = IDCANCEL;
    if (sheet->modeless)
        PostMessageW(sheet->window.handle, PSM_PRESSBUTTON, PSBTN_CANCEL, 0);
    else
        MfcWindowDefault(&sheet->window);
}

void __attribute__((thiscall)) MfcPropertySheetOnSysCommand(MfcPropertySheet *sheet, UINT command, LPARAM lparam) {
    (void)lparam;
    sheet->window.modal_result = IDCANCEL;
    if ((command & 0xfff0) == SC_CLOSE && sheet->modeless)
        SendMessageW(sheet->window.handle, WM_CLOSE, 0, 0);
    else
        MfcWindowDefault(&sheet->window);
}

// 屬性表自己的按鈕（一般按鈕、預設按鈕、核取按鈕、自繪按鈕）被按下時，記下按鈕編號作為強制回應結果。
BOOL __attribute__((thiscall)) MfcPropertySheetOnCommand(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    if (MfcWindowOnCommand(window, wparam, lparam))
        return TRUE;
    const HWND control = (HWND)lparam;
    if (control && HIWORD(wparam) == BN_CLICKED &&
        (SendMessageW(control, WM_GETDLGCODE, 0, 0) & (DLGC_BUTTON | DLGC_DEFPUSHBUTTON))) {
        const LONG kind = GetWindowLongW(control, GWL_STYLE) & 0xf;
        if (kind == BS_PUSHBUTTON || kind == BS_DEFPUSHBUTTON || kind == BS_USERBUTTON || kind == BS_OWNERDRAW)
            window->modal_result = LOWORD(wparam);
    }
    return FALSE;
}

LRESULT __attribute__((thiscall)) MfcPropertySheetOnCommandHelp(MfcPropertySheet *sheet, WPARAM wparam, LPARAM lparam) {
    MfcPropertyPage *page = MfcPropertySheetGetActivePage(sheet);
    if (!page)
        return FALSE;
    return MfcAfxCallWindowProc(&page->dialog.window, page->dialog.window.handle, mfc_wm_commandhelp, wparam, lparam);
}

LRESULT __attribute__((thiscall)) MfcPropertySheetOnKickIdle(MfcPropertySheet *sheet, WPARAM wparam, LPARAM lparam) {
    MfcPropertyPage *page = MfcPropertySheetGetActivePage(sheet);
    return page ? SendMessageW(page->dialog.window.handle, MFC_WM_KICKIDLE, wparam, lparam) : 0;
}

HBRUSH __attribute__((thiscall)) MfcPropertySheetOnCtlColor(MfcPropertySheet *sheet, MfcDC *dc, MfcWindow *control,
                                                           UINT type) {
    if (!control)
        AfxThrowInvalidArgException();
    LRESULT result = 0;
    if (MfcWindowSendChildNotifyLastMsg(control, &result))
        return (HBRUSH)result;
    return MfcWindowOnCtlColor(&sheet->window, dc, control, type);
}

// 屬性表不提供內容說明按鈕；啟用動態版面配置的頂層屬性表改為可調整大小的框架。
BOOL __attribute__((thiscall)) MfcPropertySheetOnNcCreate(MfcPropertySheet *sheet, CREATESTRUCTW *create) {
    (void)create;
    MfcWindow *window = &sheet->window;
    MfcWindowModifyExStyle(window, WS_EX_CONTEXTHELP, 0, 0);
    if (window->dynamic_layout && !(MfcWindowGetStyle(window) & WS_CHILD))
        MfcWindowModifyStyle(window, DS_MODALFRAME, WS_THICKFRAME, 0);
    return (BOOL)MfcWindowDefault(window);
}

// 精靈的預設按鈕不可見或已停用時，改用第一個可見且啟用的下一步、完成、上一步或取消按鈕。
LRESULT __attribute__((thiscall)) MfcPropertySheetOnSetDefID(MfcPropertySheet *sheet, WPARAM wparam, LPARAM lparam) {
    MfcWindow *window = &sheet->window;
    if (sheet->header.dwFlags & mfc_wizard_flags) {
        const HWND requested = GetDlgItem(window->handle, (int)wparam);
        if (!requested || !(GetWindowLongW(requested, GWL_STYLE) & WS_VISIBLE) || !IsWindowEnabled(requested)) {
            static const int candidates[] = {mfc_id_wiznext, mfc_id_wizfinish, mfc_id_wizback, IDCANCEL};
            for (size_t index = 0; index < ARRAYSIZE(candidates); ++index) {
                const HWND button = GetDlgItem(window->handle, candidates[index]);
                if (!(GetWindowLongW(button, GWL_STYLE) & WS_VISIBLE) || !IsWindowEnabled(button))
                    continue;
                if (!IsWindowEnabled(GetFocus()))
                    SetFocus(button);
                const MfcWindowVtable *table = window->vtable;
                return (table->default_proc ? table->default_proc : MfcWindowDefWindowProc)(
                    window, DM_SETDEFID, (WPARAM)candidates[index], lparam);
            }
        }
    }
    return MfcWindowDefault(window);
}

void __attribute__((thiscall)) MfcPropertySheetOnGetMinMaxInfo(MfcPropertySheet *sheet, MINMAXINFO *info) {
    MfcWindowDefault(&sheet->window);
    if (sheet->window.dynamic_layout && (sheet->min_size.cx || sheet->min_size.cy)) {
        info->ptMinTrackSize.x = sheet->min_size.cx;
        info->ptMinTrackSize.y = sheet->min_size.cy;
    }
}

// Create 建立的屬性表關閉（PSM_GETCURRENTPAGEHWND 傳回 NULL）後終結視窗；Ctrl+Tab、Ctrl+PgUp／PgDn 交給 comctl32 切換分頁。
BOOL __attribute__((thiscall)) MfcPropertySheetPreTranslateMessage(MfcWindow *window, MSG *message) {
    if (MfcWindowPreTranslateMessage(window, message))
        return TRUE;
    HGLOBAL pending = GetPropW(window->handle, mfc_close_pending_property);
    const DWORD *flag = pending ? GlobalLock(pending) : NULL;
    if (flag) {
        const BOOL closed = *flag == 1 && !SendMessageW(window->handle, PSM_GETCURRENTPAGEHWND, 0, 0);
        GlobalUnlock(pending);
        if (closed) {
            pending = RemovePropW(window->handle, mfc_close_pending_property);
            if (pending)
                GlobalFree(pending);
            property_destroy_window(window);
            return TRUE;
        }
    }
    if (message->message == WM_KEYDOWN && GetAsyncKeyState(VK_CONTROL) < 0 &&
        (message->wParam == VK_TAB || message->wParam == VK_PRIOR || message->wParam == VK_NEXT) &&
        SendMessageW(window->handle, PSM_ISDIALOGMESSAGE, 0, (LPARAM)message))
        return TRUE;
    return MfcWindowPreTranslateInput(window, message);
}

const MfcMessageMap *WINAPI MfcPropertySheetThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {mfc_wm_ctlcolor, 0, 0, 0, 8, MfcPropertySheetOnCtlColor},
        {WM_NCCREATE, 0, 0, 0, 13, MfcPropertySheetOnNcCreate},
        {WM_INITDIALOG, 0, 0, 0, 14, MfcPropertySheetHandleInitDialog},
        {mfc_wm_commandhelp, 0, 0, 0, 14, MfcPropertySheetOnCommandHelp},
        {WM_CLOSE, 0, 0, 0, 19, MfcPropertySheetOnClose},
        {WM_SYSCOMMAND, 0, 0, 0, 31, MfcPropertySheetOnSysCommand},
        {DM_SETDEFID, 0, 0, 0, 14, MfcPropertySheetOnSetDefID},
        {MFC_WM_KICKIDLE, 0, 0, 0, 14, MfcPropertySheetOnKickIdle},
        {WM_GETMINMAXINFO, 0, 0, 0, 45, MfcPropertySheetOnGetMinMaxInfo},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *__attribute__((thiscall)) property_sheet_message_map(const void *object) {
    (void)object;
    return MfcPropertySheetThisMessageMap();
}

// ---- vtable ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

static const MfcPropertyPageVtable property_page_vtable = {
    .dialog = {
        .window = {
            .runtime_class = property_page_runtime_class, .destroy = delete_property_page,
            .on_command_message = MfcDialogOnCmdMsg, .message_map = property_page_message_map,
            .pre_translate = MfcPropertyPagePreTranslateMessage, .check_auto_center = MfcDialogCheckAutoCenter,
            .set_occ_dialog_info = MfcDialogSetOccDialogInfo, .get_occ_dialog_info = MfcDialogGetOccDialogInfo,
            MFC_WINDOW_COMMON_METHODS,
            .on_notify = MfcPropertyPageOnNotify,
        },
        .create_id = MfcDialogCreateId, .create = MfcDialogCreate,
        .create_indirect_handle = MfcDialogCreateIndirectHandle, .create_indirect = MfcDialogCreateIndirect,
        .do_modal = MfcDialogDoModal, .on_init_dialog = MfcDialogOnInitDialog, .on_set_font = MfcDialogOnSetFontVirtual,
        .on_ok = (void (__attribute__((thiscall)) *)(MfcDialog *))MfcDefault_ret_0,
        .on_cancel = (void (__attribute__((thiscall)) *)(MfcDialog *))MfcDefault_ret_0,
        .pre_init_dialog = MfcDialogPreInitDialog,
    },
    .on_apply = MfcPropertyPageOnApply, .on_reset = MfcPropertyPageOnReset,
    .on_set_active = MfcPropertyPageOnSetActive, .on_kill_active = MfcPropertyPageOnKillActive,
    .on_query_cancel = (BOOL (__attribute__((thiscall)) *)(MfcPropertyPage *))MfcDefault_one_0,
    .on_wizard_back = (LRESULT (__attribute__((thiscall)) *)(MfcPropertyPage *))MfcDefault_zero_0,
    .on_wizard_next = (LRESULT (__attribute__((thiscall)) *)(MfcPropertyPage *))MfcDefault_zero_0,
    .on_wizard_finish = MfcPropertyPageOnWizardFinish, .on_wizard_finish_ex = MfcPropertyPageOnWizardFinishEx,
    .get_parent_sheet = MfcPropertyPageGetParentSheet,
};

static const MfcPropertySheetVtable property_sheet_vtable = {
    .window = {
        .runtime_class = property_sheet_runtime_class, .destroy = delete_property_sheet,
        .on_command_message = MfcDialogOnCmdMsg, .message_map = property_sheet_message_map,
        .pre_translate = MfcPropertySheetPreTranslateMessage,
        .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0,
        .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo,
        MFC_WINDOW_COMMON_METHODS,
        .continue_modal = MfcPropertySheetContinueModal, .on_command = MfcPropertySheetOnCommand,
    },
    .create = MfcPropertySheetCreate, .do_modal = MfcPropertySheetDoModal,
    .on_init_dialog = MfcPropertySheetOnInitDialog, .build_prop_page_array = MfcPropertySheetBuildPropPageArray,
    .is_left_navigation_pane = (BOOL (__attribute__((thiscall)) *)(const MfcPropertySheet *, HWND))MfcDefault_zero_4,
    .can_add_page_to_dynamic_layout = (BOOL (__attribute__((thiscall)) *)(const MfcPropertySheet *))MfcDefault_one_0,
};

#pragma GCC diagnostic pop
