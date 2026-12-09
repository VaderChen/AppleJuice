#pragma once
#include "mfc140u_window_abi.h"
#include "mfc140u_string_abi.h"
#include "mfc140u_collections_abi.h"
#include <commctrl.h>

// CPropertyPage／CPropertySheet 的 Microsoft x86 配置。客體實作與 fixture 共用。
typedef struct MfcPropertySheet MfcPropertySheet;

typedef struct MfcPropertyPage {
    MfcDialog dialog;
    PROPSHEETPAGEW *psp;
    MfcString caption;
    BOOL first_set_active;
    MfcString header_title, header_subtitle;
} MfcPropertyPage;

_Static_assert(offsetof(MfcPropertyPage, psp) == 0xa8 && offsetof(MfcPropertyPage, caption) == 0xac &&
               offsetof(MfcPropertyPage, first_set_active) == 0xb0 && offsetof(MfcPropertyPage, header_title) == 0xb4 &&
               offsetof(MfcPropertyPage, header_subtitle) == 0xb8 && sizeof(MfcPropertyPage) == 0xc0,
               "x86 CPropertyPage");
// 工具鏈標頭只到 PROPSHEETPAGEW_V3（0x34）；V4 在尾端多一個 hbmHeader／pszbmHeader，MFC 以 V4 大小配置與預設 dwSize。
_Static_assert(offsetof(PROPSHEETPAGEW, pfnCallback) == 0x20 && offsetof(PROPSHEETPAGEW, pszHeaderTitle) == 0x28 &&
               offsetof(PROPSHEETPAGEW, pszHeaderSubTitle) == 0x2c && sizeof(PROPSHEETPAGEW) == 0x34,
               "x86 PROPSHEETPAGEW_V3");

typedef struct MfcPropertyPageVtable {
    MfcDialogVtable dialog;
    BOOL (__attribute__((thiscall)) *on_apply)(MfcPropertyPage *);
    void (__attribute__((thiscall)) *on_reset)(MfcPropertyPage *);
    BOOL (__attribute__((thiscall)) *on_set_active)(MfcPropertyPage *);
    BOOL (__attribute__((thiscall)) *on_kill_active)(MfcPropertyPage *);
    BOOL (__attribute__((thiscall)) *on_query_cancel)(MfcPropertyPage *);
    LRESULT (__attribute__((thiscall)) *on_wizard_back)(MfcPropertyPage *);
    LRESULT (__attribute__((thiscall)) *on_wizard_next)(MfcPropertyPage *);
    BOOL (__attribute__((thiscall)) *on_wizard_finish)(MfcPropertyPage *);
    HWND (__attribute__((thiscall)) *on_wizard_finish_ex)(MfcPropertyPage *);
    MfcPropertySheet *(__attribute__((thiscall)) *get_parent_sheet)(MfcPropertyPage *);
} MfcPropertyPageVtable;

_Static_assert(offsetof(MfcDialogVtable, create_id) == 91 * 4 && offsetof(MfcPropertyPageVtable, on_apply) == 101 * 4 &&
               offsetof(MfcPropertyPageVtable, get_parent_sheet) == 110 * 4,
               "x86 CPropertyPage vtable");

struct MfcPropertySheet {
    MfcWindow window;
    PROPSHEETHEADERW header;
    MfcArray pages; // CPtrArray<CPropertyPage*>
    MfcString caption;
    MfcWindow *parent;
    BOOL stacked, modeless;
    SIZE min_size;
};

_Static_assert(offsetof(MfcPropertySheet, header) == 0x80 && sizeof(PROPSHEETHEADERW) == 0x34 &&
               offsetof(MfcPropertySheet, pages) == 0xb4 && offsetof(MfcPropertySheet, caption) == 0xc8 &&
               offsetof(MfcPropertySheet, parent) == 0xcc && offsetof(MfcPropertySheet, modeless) == 0xd4 &&
               offsetof(MfcPropertySheet, min_size) == 0xd8 && sizeof(MfcPropertySheet) == 0xe0,
               "x86 CPropertySheet");

typedef struct MfcPropertySheetVtable {
    MfcWindowVtable window;
    BOOL (__attribute__((thiscall)) *create)(MfcPropertySheet *, MfcWindow *, DWORD, DWORD);
    int (__attribute__((thiscall)) *do_modal)(MfcPropertySheet *);
    BOOL (__attribute__((thiscall)) *on_init_dialog)(MfcPropertySheet *);
    void (__attribute__((thiscall)) *build_prop_page_array)(MfcPropertySheet *);
    BOOL (__attribute__((thiscall)) *is_left_navigation_pane)(const MfcPropertySheet *, HWND);
    BOOL (__attribute__((thiscall)) *can_add_page_to_dynamic_layout)(const MfcPropertySheet *);
} MfcPropertySheetVtable;

_Static_assert(offsetof(MfcPropertySheetVtable, create) == 91 * 4 &&
               offsetof(MfcPropertySheetVtable, can_add_page_to_dynamic_layout) == 96 * 4,
               "x86 CPropertySheet vtable");

enum {
    MFC_PROPSHEETPAGE_V4_SIZE = 0x38,
    MFC_PSH_AEROWIZARD = 0x4000,
};
