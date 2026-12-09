// ---- CToolBar、CToolBarCtrl、CReBar、CReBarCtrl 與 ReBar 頻帶溢出（chevron）選單 ----
// 按鈕與頻帶本身交給客體 comctl32 的 ToolbarWindow32／ReBarWindow32（引擎既有的通用控制項後端）；
// 這裡實作 MFC 的契約：TBBUTTON 的啟用旗標反轉、換行與停駐／浮動尺寸計算、命令 UI 更新、
// 按鈕文字對應表、工具列資源（RT_TOOLBAR）載入，以及 ReBar 頻帶溢出時的自繪彈出選單。

enum {
    bar_hide_in_place = 0x8, bar_lm_length_is_height = 0x20,
    toolbar_frame_id = 0xe800, rebar_frame_id = 0xe804, // AFX_IDW_TOOLBAR／AFX_IDW_REBAR
    toolbar_comctl_ie4 = 0x40047, toolbar_comctl_ie401 = 0x40048, toolbar_comctl_6 = 0x60000,
    toolbar_comctl_61 = 0x60001,
    // 工具列視窗必帶 CCS_NOMOVEY｜CCS_NORESIZE｜CCS_NOPARENTALIGN｜CCS_NODIVIDER，ReBar 另帶 RBS_VARHEIGHT。
    toolbar_ccs_styles = 0x4e, toolbar_keep_styles = (int)0xffbf004eu,
    rebar_ccs_styles = 0x24e, rebar_keep_styles = (int)0xffbf024eu,
    toolbar_rt_toolbar = 0xf1,
    toolbar_wm_set_message_string = 0x362, toolbar_wm_pop_message_string = 0x375, toolbar_wm_recalc_parent = 0x368,
    toolbar_string_offset = 1000000, // _SetButton 對 iString 的暫時偏移，代表需要調整文字列數
    toolbar_tbbs_checked = 0x10000, toolbar_tbbs_pressed = 0x20000, toolbar_tbbs_disabled = 0x40000,
    toolbar_tbbs_indeterminate = 0x100000,
    toolbar_reflect_command_ui = (int)0xbd11ffffu, // MAKELONG(CN_UPDATE_COMMAND_UI, WM_REFLECT_BASE + WM_COMMAND)
};

typedef struct MfcToolBar MfcToolBar;

// CToolBar（x86 MFC 14，sizeof 240）：點陣圖資源、目前的影像井、延遲版面旗標、影像與按鈕尺寸及按鈕文字對應表。
struct MfcToolBar {
    MfcControlBar bar;
    HRSRC resource;
    HINSTANCE instance;
    HBITMAP image_well;
    BOOL delayed_layout;
    SIZE image_size, button_size;
    MfcMap *strings;
    void *reserved;
};

typedef struct MfcToolBarVtable {
    MfcControlBarVtable bar;
    BOOL (__attribute__((thiscall)) *create)(MfcToolBar *, MfcWindow *, DWORD, UINT);
    BOOL (__attribute__((thiscall)) *create_ex)(MfcToolBar *, MfcWindow *, DWORD, DWORD, RECT, UINT);
    void (__attribute__((thiscall)) *get_item_rect)(const MfcToolBar *, int, RECT *);
} MfcToolBarVtable;

// CReBar（sizeof 208）：REBARBANDINFO 的結構大小依 comctl32 版本而定。
typedef struct MfcReBar {
    MfcControlBar bar;
    UINT band_info_size;
    void *reserved;
} MfcReBar;

typedef struct MfcReBarVtable {
    MfcControlBarVtable bar;
    BOOL (__attribute__((thiscall)) *create)(MfcReBar *, MfcWindow *, DWORD, DWORD, UINT);
} MfcReBarVtable;

// CToolBarCtrl／CReBarCtrl 只有 CWnd 的欄位；程式常以內嵌建構子產生自己的虛擬表，再呼叫這裡匯出的虛擬函式。
typedef struct MfcCommonControlVtable {
    MfcWindowVtable window;
    BOOL (__attribute__((thiscall)) *create)(MfcWindow *, DWORD, const RECT *, MfcWindow *, UINT);
    BOOL (__attribute__((thiscall)) *create_ex)(MfcWindow *, DWORD, DWORD, const RECT *, MfcWindow *, UINT);
} MfcCommonControlVtable;

// CChevronOwnerDrawMenu（sizeof 16）：CMenu 加上選單字型。
typedef struct MfcChevronMenu {
    MfcMenu menu;
    MfcGdiObject font;
} MfcChevronMenu;

// CControlBarInfo 之外的 24 位元組暫存：命令版面時移動放在分隔欄位上的子控制項。
typedef struct ToolBarControlSlot {
    int index;
    UINT id;
    RECT old_rect;
} ToolBarControlSlot;

_Static_assert(sizeof(MfcToolBar) == 240 && offsetof(MfcToolBar, resource) == 0xc8 &&
               offsetof(MfcToolBar, image_well) == 0xd0 && offsetof(MfcToolBar, delayed_layout) == 0xd4 &&
               offsetof(MfcToolBar, image_size) == 0xd8 && offsetof(MfcToolBar, button_size) == 0xe0 &&
               offsetof(MfcToolBar, strings) == 0xe8, "x86 CToolBar");
_Static_assert(sizeof(MfcReBar) == 208 && offsetof(MfcReBar, band_info_size) == 0xc8, "x86 CReBar");
_Static_assert(offsetof(MfcToolBarVtable, create) == 107 * 4 && offsetof(MfcToolBarVtable, get_item_rect) == 109 * 4 &&
               offsetof(MfcReBarVtable, create) == 107 * 4, "CToolBar／CReBar vtable");
_Static_assert(offsetof(MfcCommonControlVtable, create) == 91 * 4, "CToolBarCtrl／CReBarCtrl vtable");
_Static_assert(sizeof(MfcChevronMenu) == 16 && sizeof(ToolBarControlSlot) == 24, "x86 CChevronOwnerDrawMenu");
_Static_assert(sizeof(TBBUTTON) == 20 && offsetof(TBBUTTON, fsState) == 8 && offsetof(TBBUTTON, iString) == 16,
               "x86 TBBUTTON");
_Static_assert(sizeof(NMREBARCHEVRON) >= 0x28 && offsetof(NMREBARCHEVRON, uBand) == 0xc &&
               offsetof(NMREBARCHEVRON, rc) == 0x18, "x86 NMREBARCHEVRON");

static const MfcToolBarVtable toolbar_vtable;
static const MfcReBarVtable rebar_vtable;
static const MfcCommonControlVtable toolbar_ctrl_vtable;
static const MfcCommonControlVtable rebar_ctrl_vtable;

static const MfcToolBarVtable *toolbar_table(const MfcToolBar *toolbar) {
    return (const MfcToolBarVtable *)toolbar->bar.window.vtable;
}

static LRESULT toolbar_default(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam) {
    return window->vtable->default_proc(window, message, wparam, lparam);
}

static LRESULT toolbar_send(const MfcToolBar *toolbar, UINT message, WPARAM wparam, LPARAM lparam) {
    MfcWindow *window = (MfcWindow *)&toolbar->bar.window;
    return toolbar_default(window, message, wparam, lparam);
}

static BOOL toolbar_bytes_equal(const void *left, const void *right, size_t size) {
    const BYTE *a = left, *b = right;
    for (size_t index = 0; index < size; ++index)
        if (a[index] != b[index])
            return FALSE;
    return TRUE;
}

static int toolbar_comctl(void) { return (int)mfc_comctl_version(); }

// _AfxGetDropDownWidth：TBSTYLE_DROPDOWN 箭頭的寬度，以 Marlett 的「6」字元寬度計算並快取。
static int toolbar_drop_down_width(void) {
    static LONG cached = -1;
    LONG width = InterlockedCompareExchange(&cached, -1, -1);
    if (width != -1)
        return (int)width;
    const HDC dc = GetDC(NULL);
    const HFONT font = CreateFontW(GetSystemMetrics(SM_CYMENUCHECK), 0, 0, 0, FW_NORMAL, 0, 0, 0, SYMBOL_CHARSET,
                                   0, 0, 0, 0, L"Marlett");
    HGDIOBJ saved = NULL;
    if (font)
        saved = SelectObject(dc, font);
    INT found = -1;
    GetCharWidthW(dc, '6', '6', &found);
    if (font) {
        SelectObject(dc, saved);
        DeleteObject(font);
    }
    ReleaseDC(NULL, dc);
    InterlockedExchange(&cached, found);
    return found;
}

// ---- CToolBar：建構、建立與尺寸 ----

MfcToolBar *__attribute__((thiscall)) MfcToolBarConstruct(MfcToolBar *toolbar) {
    MfcControlBarConstruct(&toolbar->bar);
    toolbar->bar.window.vtable = &toolbar_vtable.bar.window;
    toolbar->strings = NULL;
    toolbar->resource = NULL;
    toolbar->instance = NULL;
    toolbar->image_well = NULL;
    toolbar->bar.top_border = toolbar->bar.bottom_border = 3;
    toolbar->delayed_layout = TRUE;
    toolbar->image_size = (SIZE){16, 15};
    toolbar->button_size = (SIZE){23, 22};
    toolbar->bar.window.accessibility_enabled = 1;
    return toolbar;
}

void __attribute__((thiscall)) MfcToolBarDestruct(MfcToolBar *toolbar) {
    toolbar->bar.window.vtable = &toolbar_vtable.bar.window;
    AfxDeleteObject((HGDIOBJ *)&toolbar->image_well);
    if (toolbar->strings) {
        typedef void *(__attribute__((thiscall)) *Destroy)(void *, UINT);
        ((Destroy)((void *const *)toolbar->strings->vtable)[1])(toolbar->strings, 1);
    }
    toolbar->bar.count = 0;
    MfcControlBarDestruct(&toolbar->bar);
}

static MfcWindow *__attribute__((thiscall)) delete_toolbar(MfcWindow *window, UINT flags) {
    MfcToolBarDestruct((MfcToolBar *)window);
    if (flags & 1)
        free(window);
    return window;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcToolBarGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CToolBar;
}

void __attribute__((thiscall)) MfcToolBarSetSizes(MfcToolBar *toolbar, SIZE button, SIZE image) {
    const HWND handle = toolbar->bar.window.handle;
    if (IsWindow(handle)) {
        SendMessageW(handle, TB_SETBITMAPSIZE, 0, MAKELONG(image.cx, image.cy));
        SendMessageW(handle, TB_SETBUTTONSIZE, 0, MAKELONG(button.cx, button.cy));
        if (toolbar_comctl() >= toolbar_comctl_6) {
            const DWORD size = (DWORD)SendMessageW(handle, TB_GETBUTTONSIZE, 0, 0);
            toolbar->button_size.cx = LOWORD(size);
            toolbar->button_size.cy = HIWORD(size);
        }
        InvalidateRect(handle, NULL, TRUE);
    } else {
        toolbar->button_size = button;
        toolbar->image_size = image;
    }
}

BOOL __attribute__((thiscall)) MfcToolBarCreateEx(MfcToolBar *toolbar, MfcWindow *parent, DWORD control_style,
                                                  DWORD style, RECT borders, UINT id) {
    MfcControlBarSetBorders(&toolbar->bar, borders.left, borders.top, borders.right, borders.bottom);
    toolbar->bar.bar_style = style & bar_all_styles;
    if (id == toolbar_frame_id)
        toolbar->bar.bar_style |= bar_hide_in_place;
    AfxEndDeferRegisterClass(mfc_reg_bar);
    mfc_comctl_version();
    toolbar_drop_down_width();
    RECT empty;
    SetRectEmpty(&empty);
    const DWORD window_style = (style & (DWORD)toolbar_keep_styles) | control_style | toolbar_ccs_styles;
    if (!MfcWindowCreate(&toolbar->bar.window, TOOLBARCLASSNAMEW, NULL, window_style, &empty, parent, id, NULL))
        return FALSE;
    MfcToolBarSetSizes(toolbar, toolbar->button_size, toolbar->image_size);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcToolBarCreate(MfcToolBar *toolbar, MfcWindow *parent, DWORD style, UINT id) {
    const RECT borders = {toolbar->bar.left_border, toolbar->bar.top_border, toolbar->bar.right_border,
                          toolbar->bar.bottom_border};
    return toolbar_table(toolbar)->create_ex(toolbar, parent, 0, style, borders, id);
}

BOOL __attribute__((thiscall)) MfcToolBarOnNcCreate(MfcToolBar *toolbar, CREATESTRUCTW *create) {
    (void)create;
    if (!MfcWindowDefault(&toolbar->bar.window))
        return FALSE;
    if (toolbar->bar.window.owner)
        toolbar_send(toolbar, TB_SETPARENT, (WPARAM)toolbar->bar.window.owner, 0);
    toolbar_send(toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    return TRUE;
}

void __attribute__((thiscall)) MfcToolBarSetOwner(MfcToolBar *toolbar, MfcWindow *owner) {
    const HWND handle = owner ? owner->handle : NULL;
    if (toolbar->bar.window.handle)
        toolbar_send(toolbar, TB_SETPARENT, (WPARAM)handle, 0);
    toolbar->bar.window.owner = handle;
}

// 高度扣掉上下框線與按鈕高度後平均分給上下邊界；多出的一像素給上邊界。
void __attribute__((thiscall)) MfcToolBarSetHeight(MfcToolBar *toolbar, int height) {
    MfcControlBar *bar = &toolbar->bar;
    if (bar->bar_style & bar_border_top)
        height -= MfcAfxData.border_height;
    if (bar->bar_style & bar_border_bottom)
        height -= MfcAfxData.border_height;
    const int extra = height - toolbar->button_size.cy;
    bar->bottom_border = extra / 2;
    bar->top_border = extra - extra / 2;
    if (bar->top_border < 0) {
        bar->bottom_border = extra;
        bar->top_border = 0;
    }
    MfcWindowSetPosition(&bar->window, NULL, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(bar->window.handle, NULL, TRUE);
}

// ---- 點陣圖 ----

BOOL __attribute__((thiscall)) MfcToolBarAddReplaceBitmap(MfcToolBar *toolbar, HBITMAP bitmap) {
    BITMAP info = {0};
    if (!GetObjectW(bitmap, sizeof(info), &info) || toolbar->image_size.cx <= 0)
        return FALSE;
    const int count = info.bmWidth / toolbar->image_size.cx;
    BOOL result;
    if (!toolbar->image_well) {
        TBADDBITMAP add = {NULL, (UINT_PTR)bitmap};
        result = toolbar_send(toolbar, TB_ADDBITMAP, (WPARAM)count, (LPARAM)&add) == 0;
    } else {
        TBREPLACEBITMAP replace = {NULL, (UINT_PTR)toolbar->image_well, NULL, (UINT_PTR)bitmap, count};
        result = toolbar_send(toolbar, TB_REPLACEBITMAP, 0, (LPARAM)&replace) != 0;
    }
    if (result) {
        AfxDeleteObject((HGDIOBJ *)&toolbar->image_well);
        toolbar->image_well = bitmap;
    }
    return result;
}

BOOL __attribute__((thiscall)) MfcToolBarSetBitmap(MfcToolBar *toolbar, HBITMAP bitmap) {
    toolbar->instance = NULL;
    toolbar->resource = NULL;
    return MfcToolBarAddReplaceBitmap(toolbar, bitmap);
}

// 依系統色重新著色後載入；系統色改變時以記住的資源重新載入。
BOOL __attribute__((thiscall)) MfcToolBarLoadBitmap(MfcToolBar *toolbar, LPCWSTR name) {
    const HINSTANCE instance = AfxFindResourceHandle(name, (LPCWSTR)RT_BITMAP);
    const HRSRC resource = FindResourceW(instance, name, (LPCWSTR)RT_BITMAP);
    if (!resource)
        return FALSE;
    const HBITMAP bitmap = AfxLoadSysColorBitmap(instance, resource, FALSE);
    if (!MfcToolBarAddReplaceBitmap(toolbar, bitmap))
        return FALSE;
    toolbar->instance = instance;
    toolbar->resource = resource;
    return TRUE;
}

// ---- 按鈕：MFC 的 TBBUTTON 以 TBSTATE_ENABLED 反轉後的「停用」位元表示 ----

static void toolbar_get_button(const MfcToolBar *toolbar, int index, TBBUTTON *button) {
    toolbar_send(toolbar, TB_GETBUTTON, (WPARAM)index, (LPARAM)button);
    button->fsState ^= TBSTATE_ENABLED;
}

static void toolbar_set_button(MfcToolBar *toolbar, int index, TBBUTTON *button) {
    TBBUTTON old;
    toolbar_send(toolbar, TB_GETBUTTON, (WPARAM)index, (LPARAM)&old);
    button->bReserved[0] = button->bReserved[1] = 0;
    old.bReserved[0] = old.bReserved[1] = 0;
    button->fsState ^= TBSTATE_ENABLED;
    if (toolbar_bytes_equal(button, &old, sizeof(old)))
        return;
    MfcWindow *window = &toolbar->bar.window;
    const HWND handle = window->handle;
    const DWORD style = MfcWindowGetStyle(window);
    MfcWindowModifyStyle(window, WS_VISIBLE, 0, 0);
    toolbar_default(window, TB_DELETEBUTTON, (WPARAM)index, 0);
    // 新文字索引帶偏移：先改變文字列數再改回，讓工具列重新計算按鈕高度。
    if (button->iString < -1) {
        const LRESULT rows = SendMessageW(handle, TB_GETTEXTROWS, 0, 0);
        SendMessageW(handle, WM_SETREDRAW, FALSE, 0);
        SendMessageW(handle, TB_SETMAXTEXTROWS, (WPARAM)(rows + 1), 0);
        SendMessageW(handle, TB_SETMAXTEXTROWS, (WPARAM)rows, 0);
        SendMessageW(handle, WM_SETREDRAW, TRUE, 0);
        button->iString += toolbar_string_offset;
    }
    toolbar_default(window, TB_INSERTBUTTONA, (WPARAM)index, (LPARAM)button);
    MfcWindowModifyStyle(window, 0, style & WS_VISIBLE, 0);
    if (((button->fsStyle ^ old.fsStyle) & TBSTYLE_SEP) ||
        ((button->fsStyle & TBSTYLE_SEP) && button->iBitmap != old.iBitmap)) {
        InvalidateRect(handle, NULL, TRUE);
    } else {
        RECT rect;
        if (toolbar_default(window, TB_GETITEMRECT, (WPARAM)index, (LPARAM)&rect))
            InvalidateRect(handle, &rect, TRUE);
    }
}

BOOL __attribute__((thiscall)) MfcToolBarSetButtons(MfcToolBar *toolbar, const UINT *ids, int count) {
    for (int existing = (int)toolbar_send(toolbar, TB_BUTTONCOUNT, 0, 0); existing-- > 0;)
        toolbar_send(toolbar, TB_DELETEBUTTON, 0, 0);
    TBBUTTON button;
    mfc_zero(&button, sizeof(button));
    button.iString = -1;
    if (ids) {
        button.fsState = TBSTATE_ENABLED;
        int image = 0;
        for (int index = 0; index < count; ++index) {
            button.idCommand = (int)ids[index];
            if (!button.idCommand) {
                button.fsStyle = TBSTYLE_SEP;
                const BOOL flat = (MfcWindowGetStyle(&toolbar->bar.window) & TBSTYLE_FLAT) ||
                                  toolbar_comctl() == toolbar_comctl_ie4;
                button.iBitmap = flat ? 6 : 8;
            } else {
                button.fsStyle = TBSTYLE_BUTTON;
                button.iBitmap = image++;
            }
            if (!toolbar_send(toolbar, TB_ADDBUTTONSA, 1, (LPARAM)&button))
                return FALSE;
        }
    } else {
        button.fsState = TBSTATE_ENABLED;
        for (int index = 0; index < count; ++index)
            if (!toolbar_send(toolbar, TB_ADDBUTTONSA, 1, (LPARAM)&button))
                return FALSE;
    }
    toolbar->bar.count = (int)toolbar_send(toolbar, TB_BUTTONCOUNT, 0, 0);
    toolbar->delayed_layout = TRUE;
    return TRUE;
}

// RT_TOOLBAR：版本、點陣圖寬高、按鈕數，接著是以 WORD 存放的命令識別碼（0 為分隔線）。
BOOL __attribute__((thiscall)) MfcToolBarLoadToolBar(MfcToolBar *toolbar, LPCWSTR name) {
    const HINSTANCE instance = AfxFindResourceHandle(name, MAKEINTRESOURCEW(toolbar_rt_toolbar));
    const HRSRC resource = FindResourceW(instance, name, MAKEINTRESOURCEW(toolbar_rt_toolbar));
    if (!resource)
        return FALSE;
    const HGLOBAL global = LoadResource(instance, resource);
    if (!global)
        return FALSE;
    const WORD *data = LockResource(global);
    if (!data)
        return FALSE;
    const int width = data[1], height = data[2], count = data[3];
    UINT *ids = MfcOperatorNew((size_t)count * sizeof(UINT) + sizeof(UINT));
    for (int index = 0; index < count; ++index)
        ids[index] = data[4 + index];
    BOOL result = MfcToolBarSetButtons(toolbar, ids, count);
    MfcOperatorDelete(ids);
    if (result) {
        MfcToolBarSetSizes(toolbar, (SIZE){width + 7, height + 7}, (SIZE){width, height});
        result = MfcToolBarLoadBitmap(toolbar, name);
    }
    return result;
}

int __attribute__((thiscall)) MfcToolBarCommandToIndex(const MfcToolBar *toolbar, UINT id) {
    return (int)toolbar_send(toolbar, TB_COMMANDTOINDEX, id, 0);
}

UINT __attribute__((thiscall)) MfcToolBarGetItemID(const MfcToolBar *toolbar, int index) {
    TBBUTTON button;
    toolbar_get_button(toolbar, index, &button);
    return (UINT)button.idCommand;
}

void __attribute__((thiscall)) MfcToolBarLayout(MfcToolBar *toolbar) {
    toolbar->delayed_layout = FALSE;
    const DWORD style = toolbar->bar.bar_style;
    DWORD mode;
    if ((style & (bar_floating | bar_size_dynamic)) == (bar_floating | bar_size_dynamic))
        mode = bar_lm_mru_width | bar_lm_horz | bar_lm_commit;
    else if (style & bar_orient_horz)
        mode = bar_lm_horz_dock | bar_lm_horz | bar_lm_commit;
    else
        mode = bar_lm_vert_dock | bar_lm_commit;
    SIZE size;
    bar_table(&toolbar->bar)->calc_dynamic_layout(&toolbar->bar, &size, 0, mode);
}

void __attribute__((thiscall)) MfcToolBarGetItemRect(const MfcToolBar *toolbar, int index, RECT *rect) {
    if (toolbar->delayed_layout)
        MfcToolBarLayout((MfcToolBar *)toolbar);
    if (!toolbar_send(toolbar, TB_GETITEMRECT, (WPARAM)index, (LPARAM)rect))
        SetRectEmpty(rect);
}

UINT __attribute__((thiscall)) MfcToolBarGetButtonStyle(const MfcToolBar *toolbar, int index) {
    TBBUTTON button;
    toolbar_get_button(toolbar, index, &button);
    return MAKELONG(button.fsStyle, button.fsState);
}

void __attribute__((thiscall)) MfcToolBarSetButtonStyle(MfcToolBar *toolbar, int index, UINT style) {
    TBBUTTON button;
    toolbar_get_button(toolbar, index, &button);
    if (button.fsStyle != (BYTE)LOWORD(style) || button.fsState != (BYTE)HIWORD(style)) {
        button.fsStyle = (BYTE)LOWORD(style);
        button.fsState = (BYTE)HIWORD(style);
        toolbar_set_button(toolbar, index, &button);
        toolbar->delayed_layout = TRUE;
    }
}

void __attribute__((thiscall)) MfcToolBarGetButtonInfo(const MfcToolBar *toolbar, int index, UINT *id, UINT *style,
                                                       int *image) {
    TBBUTTON button;
    toolbar_get_button(toolbar, index, &button);
    *id = (UINT)button.idCommand;
    *style = MAKELONG(button.fsStyle, button.fsState);
    *image = button.iBitmap;
}

void __attribute__((thiscall)) MfcToolBarSetButtonInfo(MfcToolBar *toolbar, int index, UINT id, UINT style, int image) {
    TBBUTTON button;
    toolbar_get_button(toolbar, index, &button);
    const TBBUTTON old = button;
    button.idCommand = (int)id;
    button.iBitmap = image;
    button.fsStyle = (BYTE)LOWORD(style);
    button.fsState = (BYTE)HIWORD(style);
    if (!toolbar_bytes_equal(&button, &old, sizeof(old))) {
        toolbar_set_button(toolbar, index, &button);
        toolbar->delayed_layout = TRUE;
    }
}

// ---- 換行與尺寸計算 ----

static int toolbar_separator_height(const MfcToolBar *toolbar, const TBBUTTON *button) {
    if ((MfcWindowGetStyle(&toolbar->bar.window) & TBSTYLE_FLAT) || toolbar_comctl() == toolbar_comctl_ie4)
        return button->iBitmap;
    return button->iBitmap * 2 / 3;
}

SIZE *__attribute__((thiscall)) MfcToolBarCalcSize(MfcToolBar *toolbar, SIZE *result, TBBUTTON *buttons, int count) {
    const DWORD extended = (DWORD)toolbar_send(toolbar, TB_GETEXTENDEDSTYLE, 0, 0);
    POINT current = {0, 0};
    SIZE size = {0, 0};
    for (int index = 0; index < count; ++index) {
        const TBBUTTON *button = &buttons[index];
        const int separator = toolbar_separator_height(toolbar, button);
        if (button->fsState & TBSTATE_HIDDEN)
            continue;
        int width;
        if (button->fsStyle & TBSTYLE_SEP) {
            if (button->fsState & TBSTATE_WRAP)
                size.cy = max(size.cy, current.y + toolbar->button_size.cy + separator);
            else
                size.cx = max(size.cx, current.x + button->iBitmap);
            width = button->iBitmap;
        } else {
            width = toolbar->button_size.cx;
            if ((button->fsStyle & TBSTYLE_DROPDOWN) && (extended & TBSTYLE_EX_DRAWDDARROWS))
                width += toolbar_drop_down_width();
            size.cx = max(size.cx, current.x + width);
            size.cy = max(size.cy, current.y + toolbar->button_size.cy);
        }
        current.x += width;
        if (button->fsState & TBSTATE_WRAP) {
            current.x = 0;
            current.y += toolbar->button_size.cy;
            if (button->fsStyle & TBSTYLE_SEP)
                current.y += separator;
        }
    }
    *result = size;
    return result;
}

// 超過寬度時優先在最近的分隔線換行，沒有分隔線就換在前一個可見按鈕之後；回傳列數。
int __attribute__((thiscall)) MfcToolBarWrapToolBar(MfcToolBar *toolbar, TBBUTTON *buttons, int count, int width) {
    int rows = 0, x = 0;
    for (int index = 0; index < count; ++index) {
        buttons[index].fsState &= ~TBSTATE_WRAP;
        if (buttons[index].fsState & TBSTATE_HIDDEN)
            continue;
        x += (buttons[index].fsStyle & TBSTYLE_SEP) ? buttons[index].iBitmap : toolbar->button_size.cx;
        if (x <= width)
            continue;
        BOOL found = FALSE;
        int at = index;
        for (; at >= 0 && !(buttons[at].fsState & TBSTATE_WRAP); --at) {
            if ((buttons[at].fsStyle & TBSTYLE_SEP) && !buttons[at].idCommand &&
                !(buttons[at].fsState & TBSTATE_HIDDEN)) {
                found = TRUE;
                break;
            }
        }
        if (!found) {
            for (at = index - 1; at >= 0 && !(buttons[at].fsState & TBSTATE_WRAP); --at) {
                if (buttons[at].fsState & TBSTATE_HIDDEN)
                    continue;
                if ((buttons[at].fsStyle & TBSTYLE_SEP) && buttons[at].idCommand)
                    continue;
                found = TRUE;
                break;
            }
        }
        if (found) {
            buttons[at].fsState |= TBSTATE_WRAP;
            index = at;
            x = 0;
            ++rows;
        }
    }
    return rows + 1;
}

// 水平：以二分搜尋找出列數與指定長度相同的最小寬度；垂直：找出高度最接近指定長度的換行寬度。
void __attribute__((thiscall)) MfcToolBarSizeToolBar(MfcToolBar *toolbar, TBBUTTON *buttons, int count, int length,
                                                     BOOL vertical) {
    SIZE size;
    if (!vertical) {
        int minimum = 0, maximum = length;
        const int target = MfcToolBarWrapToolBar(toolbar, buttons, count, maximum);
        if (MfcToolBarWrapToolBar(toolbar, buttons, count, minimum) != target) {
            while (minimum < maximum) {
                const int middle = (minimum + maximum) / 2;
                if (MfcToolBarWrapToolBar(toolbar, buttons, count, middle) == target) {
                    maximum = middle;
                } else if (minimum == middle) {
                    MfcToolBarWrapToolBar(toolbar, buttons, count, maximum);
                    break;
                } else {
                    minimum = middle;
                }
            }
        }
        MfcToolBarWrapToolBar(toolbar, buttons, count, MfcToolBarCalcSize(toolbar, &size, buttons, count)->cx);
        return;
    }
    SIZE minimum, maximum, middle;
    MfcToolBarWrapToolBar(toolbar, buttons, count, 0);
    MfcToolBarCalcSize(toolbar, &minimum, buttons, count);
    MfcToolBarWrapToolBar(toolbar, buttons, count, bar_default_extent);
    MfcToolBarCalcSize(toolbar, &maximum, buttons, count);
    while (minimum.cx < maximum.cx) {
        MfcToolBarWrapToolBar(toolbar, buttons, count, (minimum.cx + maximum.cx) / 2);
        MfcToolBarCalcSize(toolbar, &middle, buttons, count);
        if (length < middle.cy) {
            if (minimum.cx == middle.cx && minimum.cy == middle.cy) {
                MfcToolBarWrapToolBar(toolbar, buttons, count, maximum.cx);
                return;
            }
            minimum = middle;
        } else if (length > middle.cy) {
            if (maximum.cx == middle.cx && maximum.cy == middle.cy) {
                MfcToolBarWrapToolBar(toolbar, buttons, count, minimum.cx);
                return;
            }
            maximum = middle;
        } else {
            return;
        }
    }
}

SIZE *__attribute__((thiscall)) MfcToolBarCalcLayout(MfcToolBar *toolbar, SIZE *result, DWORD mode, int length) {
    MfcControlBar *bar = &toolbar->bar;
    result->cx = result->cy = 0;
    const int count = (int)toolbar_send(toolbar, TB_BUTTONCOUNT, 0, 0);
    if (count > 0) {
        TBBUTTON *buttons = MfcOperatorNew((size_t)count * sizeof(TBBUTTON));
        for (int index = 0; index < count; ++index)
            toolbar_get_button(toolbar, index, &buttons[index]);
        const DWORD style = bar->bar_style;
        if (!(style & bar_size_fixed)) {
            int wrap_length = 0;
            BOOL vertical = FALSE;
            if (!(style & bar_size_dynamic))
                wrap_length = (mode & bar_lm_horz) ? bar_default_extent : 0;
            else if (mode & bar_lm_mru_width)
                wrap_length = bar->mru_width;
            else if (mode & bar_lm_horz_dock)
                wrap_length = bar_default_extent;
            else if (mode & bar_lm_vert_dock)
                wrap_length = 0;
            else if (length != -1) {
                RECT inside;
                SetRectEmpty(&inside);
                bar_table(bar)->calc_inside_rect(bar, &inside, mode & bar_lm_horz);
                vertical = (mode & bar_lm_length_is_height) != 0;
                wrap_length = length + (vertical ? inside.bottom - inside.top : inside.right - inside.left);
            } else if (style & bar_floating)
                wrap_length = bar->mru_width;
            else
                wrap_length = (mode & bar_lm_horz) ? bar_default_extent : 0;
            MfcToolBarSizeToolBar(toolbar, buttons, count, wrap_length, vertical);
        }
        MfcToolBarCalcSize(toolbar, result, buttons, count);
        if (mode & bar_lm_commit) {
            const BOOL delayed = toolbar->delayed_layout;
            toolbar->delayed_layout = FALSE;
            int controls = 0;
            for (int index = 0; index < count; ++index)
                if ((buttons[index].fsStyle & TBSTYLE_SEP) && buttons[index].idCommand)
                    ++controls;
            ToolBarControlSlot *slots = NULL;
            if (controls > 0) {
                slots = MfcOperatorNew((size_t)controls * sizeof(*slots));
                mfc_zero(slots, (size_t)controls * sizeof(*slots));
                int slot = 0;
                for (int index = 0; index < count && slot < controls; ++index) {
                    if (!(buttons[index].fsStyle & TBSTYLE_SEP) || !buttons[index].idCommand)
                        continue;
                    slots[slot].index = index;
                    slots[slot].id = (UINT)buttons[index].idCommand;
                    RECT rect = {0, 0, 0, 0};
                    toolbar_table(toolbar)->get_item_rect(toolbar, index, &rect);
                    MfcWindowClientToScreenRect(&bar->window, &rect);
                    slots[slot++].old_rect = rect;
                }
            }
            if ((style & (bar_floating | bar_size_dynamic)) == (bar_floating | bar_size_dynamic))
                bar->mru_width = result->cx;
            for (int index = 0; index < count; ++index)
                toolbar_set_button(toolbar, index, &buttons[index]);
            // 子控制項維持在欄位內的相對位置，跟著新的分隔欄位移動。
            for (int slot = 0; slot < controls; ++slot) {
                MfcWindow *control = MfcWindowGetDialogItem(&bar->window, (int)slots[slot].id);
                if (!control)
                    continue;
                RECT window_rect = {0, 0, 0, 0}, item = {0, 0, 0, 0};
                GetWindowRect(control->handle, &window_rect);
                const int dx = window_rect.left - slots[slot].old_rect.left;
                const int dy = window_rect.top - slots[slot].old_rect.top;
                toolbar_table(toolbar)->get_item_rect(toolbar, slots[slot].index, &item);
                MfcWindowSetPosition(control, NULL, item.left + dx, item.top + dy, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (slots)
                MfcOperatorDelete(slots);
            toolbar->delayed_layout = delayed;
        }
        MfcOperatorDelete(buttons);
    }
    RECT inside;
    SetRectEmpty(&inside);
    bar_table(bar)->calc_inside_rect(bar, &inside, mode & bar_lm_horz);
    const SIZE with_borders = {result->cx + inside.left - inside.right, result->cy + inside.top - inside.bottom};
    SIZE fixed;
    MfcControlBarCalcFixedLayout(bar, &fixed, mode & bar_lm_stretch, mode & bar_lm_horz);
    result->cx = max(with_borders.cx, fixed.cx);
    result->cy = max(with_borders.cy, fixed.cy);
    return result;
}

SIZE *__attribute__((thiscall)) MfcToolBarCalcFixedLayout(MfcControlBar *bar, SIZE *size, BOOL stretch, BOOL horz) {
    const DWORD mode = (stretch ? bar_lm_stretch : 0) | (horz ? bar_lm_horz : 0);
    return MfcToolBarCalcLayout((MfcToolBar *)bar, size, mode, -1);
}

SIZE *__attribute__((thiscall)) MfcToolBarCalcDynamicLayout(MfcControlBar *bar, SIZE *size, int length, DWORD mode) {
    if (length == -1 && !(mode & (bar_lm_mru_width | bar_lm_commit)) && (mode & (bar_lm_horz_dock | bar_lm_vert_dock)))
        return bar_table(bar)->calc_fixed_layout(bar, size, mode & bar_lm_stretch, mode & bar_lm_horz_dock);
    return MfcToolBarCalcLayout((MfcToolBar *)bar, size, mode, length);
}

// ---- 工具提示、按鈕文字與無障礙名稱 ----

int __attribute__((thiscall)) MfcToolBarOnToolHitTest(const MfcWindow *window, POINT point, TOOLINFOW *info) {
    const int hit = MfcWindowOnToolHitTest(window, point, info);
    if (hit != -1)
        return hit;
    const MfcToolBar *toolbar = (const MfcToolBar *)window;
    const int count = (int)toolbar_send(toolbar, TB_BUTTONCOUNT, 0, 0);
    for (int index = 0; index < count; ++index) {
        RECT rect;
        TBBUTTON button;
        if (!toolbar_send(toolbar, TB_GETITEMRECT, (WPARAM)index, (LPARAM)&rect))
            continue;
        ++rect.right;
        ++rect.bottom;
        if (!PtInRect(&rect, point) || !toolbar_send(toolbar, TB_GETBUTTON, (WPARAM)index, (LPARAM)&button) ||
            (button.fsStyle & TBSTYLE_SEP))
            continue;
        const UINT id = MfcToolBarGetItemID(toolbar, index);
        if (info && info->cbSize >= TTTOOLINFOW_V2_SIZE) {
            info->hwnd = window->handle;
            info->rect = rect;
            info->uId = id;
            info->lpszText = LPSTR_TEXTCALLBACKW;
        }
        return id ? (int)id : -1;
    }
    return -1;
}

BOOL __attribute__((thiscall)) MfcToolBarSetButtonText(MfcToolBar *toolbar, int index, LPCWSTR text) {
    void *found = NULL;
    INT_PTR string_index;
    if (toolbar->strings && MfcStringMapLookup(toolbar->strings, text, &found)) {
        string_index = (INT_PTR)found;
    } else {
        if (!toolbar->strings) {
            toolbar->strings = MfcOperatorNew(sizeof(MfcMap));
            MfcMapStringToPtrConstruct(toolbar->strings, 10);
        }
        // TB_ADDSTRING 的字串清單以兩個 NUL 結尾。
        const int length = lstrlenW(text);
        WCHAR *copy = MfcOperatorNew((size_t)(length + 2) * sizeof(WCHAR));
        for (int at = 0; at < length; ++at)
            copy[at] = text[at];
        copy[length] = copy[length + 1] = 0;
        string_index = (INT_PTR)toolbar_send(toolbar, TB_ADDSTRINGW, 0, (LPARAM)copy);
        MfcOperatorDelete(copy);
        if (string_index == -1)
            return FALSE;
        MfcStringMapSetAt(toolbar->strings, text, (void *)string_index);
    }
    TBBUTTON button;
    toolbar_get_button(toolbar, index, &button);
    button.iString = string_index - toolbar_string_offset;
    toolbar_set_button(toolbar, index, &button);
    return TRUE;
}

void __attribute__((thiscall)) MfcToolBarGetButtonTextString(const MfcToolBar *toolbar, int index, MfcString *text) {
    if (toolbar->strings) {
        TBBUTTON button;
        toolbar_get_button(toolbar, index, &button);
        for (POSITION position = toolbar->strings->count ? MFC_BEFORE_START : NULL; position;) {
            void *value = NULL;
            MfcStringMapGetNextAssoc(toolbar->strings, &position, text, &value);
            if ((INT_PTR)value == button.iString)
                return;
        }
    }
    string_empty(text, string_wide);
}

MfcString *__attribute__((thiscall)) MfcToolBarGetButtonText(const MfcToolBar *toolbar, MfcString *result, int index) {
    MfcStringInit(result);
    MfcToolBarGetButtonTextString(toolbar, index, result);
    return result;
}

// 子項目 0 是工具列本身（視窗文字）；其餘依按鈕命令的字串資源取第二段（工具提示）。
HRESULT __attribute__((thiscall)) MfcToolBar_get_accName(MfcWindow *window, VARIANT child, BSTR *name) {
    if (!child.lVal) {
        MfcString text;
        MfcStringInit(&text);
        MfcWindowGetWindowTextString(window, &text);
        *name = string_alloc_bstr(&text, string_wide);
        MfcStringDestroy(&text);
        return S_OK;
    }
    UINT id, style;
    int image;
    MfcToolBarGetButtonInfo((const MfcToolBar *)window, child.lVal - 1, &id, &style, &image);
    MfcString resource, tip;
    MfcStringInit(&resource);
    MfcStringInit(&tip);
    const HINSTANCE instance = AfxFindStringResourceHandle(id);
    HRESULT result = S_FALSE;
    if (instance && MfcStringLoadStringInstanceW(&resource, instance, id)) {
        AfxExtractSubString(&tip, resource.characters, 1, '\n');
        *name = string_alloc_bstr(&tip, string_wide);
        result = S_OK;
    }
    MfcStringDestroy(&tip);
    MfcStringDestroy(&resource);
    return result == S_OK ? S_OK : MfcWindow_get_accName(window, child, name);
}

// ---- 非工作區、樣式與尺寸訊息 ----

void __attribute__((thiscall)) MfcToolBarOnNcCalcSize(MfcToolBar *toolbar, BOOL calc, NCCALCSIZE_PARAMS *params) {
    (void)calc;
    RECT inside;
    SetRectEmpty(&inside);
    MfcControlBarCalcInsideRect(&toolbar->bar, &inside, (toolbar->bar.bar_style & bar_orient_horz) != 0);
    params->rgrc[0].left += inside.left;
    params->rgrc[0].top += inside.top;
    // IE4 之前的 comctl32 自帶 2 像素上框線。
    if (toolbar_comctl() < toolbar_comctl_ie4)
        params->rgrc[0].top -= 2;
    params->rgrc[0].right += inside.right;
    params->rgrc[0].bottom += inside.bottom;
}

void __attribute__((thiscall)) MfcToolBarOnBarStyleChange(MfcControlBar *bar, DWORD old_style, DWORD new_style) {
    if (bar->window.handle && ((old_style ^ new_style) & bar_border_any))
        MfcWindowSetPosition(&bar->window, NULL, 0, 0, 0, 0,
                             SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_DRAWFRAME);
    ((MfcToolBar *)bar)->delayed_layout = TRUE;
}

void __attribute__((thiscall)) MfcToolBarOnWindowPosChanging(MfcToolBar *toolbar, WINDOWPOS *position) {
    const DWORD style = toolbar->bar.bar_style;
    toolbar->bar.bar_style = style & ~(DWORD)bar_border_any;
    MfcControlBarOnWindowPosChanging(&toolbar->bar, position);
    toolbar->bar.bar_style = style;
    if ((style & bar_size_dynamic) && !(position->flags & SWP_NOSIZE))
        InvalidateRect(toolbar->bar.window.handle, NULL, TRUE);
}

void __attribute__((thiscall)) MfcToolBarOnPaint(MfcToolBar *toolbar) {
    if (toolbar->delayed_layout)
        MfcToolBarLayout(toolbar);
    MfcWindowDefault(&toolbar->bar.window);
}

void __attribute__((thiscall)) MfcToolBarOnNcPaint(MfcToolBar *toolbar) { MfcControlBarEraseNonClient(&toolbar->bar); }

// comctl32 只在 TBSTYLE_TRANSPARENT 時接受零框線；設定尺寸期間暫時打開，並暫時去掉下拉箭頭的最小尺寸限制。
static LRESULT toolbar_zero_border_call(MfcToolBar *toolbar, SIZE *size, LPARAM lparam, BOOL restore_any_extended) {
    MfcWindow *window = &toolbar->bar.window;
    BOOL modified = FALSE;
    DWORD style = 0, extended = 0;
    if (toolbar_comctl() >= toolbar_comctl_ie4) {
        style = MfcWindowGetStyle(window);
        modified = MfcWindowModifyStyle(window, 0, TBSTYLE_TRANSPARENT | TBSTYLE_FLAT, 0);
        if (toolbar_comctl() >= toolbar_comctl_6 && IsWindow(window->handle)) {
            const DWORD current = (DWORD)SendMessageW(window->handle, TB_GETEXTENDEDSTYLE, 0, 0);
            extended = (DWORD)SendMessageW(window->handle, TB_SETEXTENDEDSTYLE, 0,
                                           (LPARAM)(current & ~(DWORD)TBSTYLE_EX_DRAWDDARROWS));
        }
    }
    const LRESULT result = MfcWindowDefault(window);
    if (size && result) {
        size->cx = (short)LOWORD(lparam);
        size->cy = (short)HIWORD(lparam);
    }
    if (modified)
        SetWindowLongW(window->handle, GWL_STYLE, (LONG)style);
    if (restore_any_extended ? extended != 0 : (extended & TBSTYLE_EX_DRAWDDARROWS) != 0)
        SendMessageW(window->handle, TB_SETEXTENDEDSTYLE, 0, (LPARAM)extended);
    return result;
}

LRESULT __attribute__((thiscall)) MfcToolBarOnSetSizeHelper(MfcToolBar *toolbar, SIZE *size, LPARAM lparam) {
    return toolbar_zero_border_call(toolbar, size, lparam, TRUE);
}

LRESULT __attribute__((thiscall)) MfcToolBarOnSetButtonSize(MfcToolBar *toolbar, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    return MfcToolBarOnSetSizeHelper(toolbar, &toolbar->button_size, lparam);
}

LRESULT __attribute__((thiscall)) MfcToolBarOnSetBitmapSize(MfcToolBar *toolbar, WPARAM wparam, LPARAM lparam) {
    (void)wparam;
    return MfcToolBarOnSetSizeHelper(toolbar, &toolbar->image_size, lparam);
}

LRESULT __attribute__((thiscall)) MfcToolBarOnPreserveZeroBorderHelper(MfcToolBar *toolbar, WPARAM wparam,
                                                                     LPARAM lparam) {
    (void)wparam;
    return toolbar_zero_border_call(toolbar, NULL, lparam, FALSE);
}

// comctl32 6 在設定影像清單時會依 TBSTYLE_DROPDOWN 強制最小按鈕尺寸；期間暫時移除該樣式。
LRESULT __attribute__((thiscall)) MfcToolBarOnPreserveSizingPolicyHelper(MfcToolBar *toolbar, WPARAM wparam,
                                                                       LPARAM lparam) {
    (void)wparam;
    (void)lparam;
    UINT count = 0;
    UINT *styles = NULL;
    const BOOL preserve = toolbar_comctl() >= toolbar_comctl_6;
    if (preserve) {
        count = (UINT)SendMessageW(toolbar->bar.window.handle, TB_BUTTONCOUNT, 0, 0);
        styles = MfcOperatorNew((size_t)count * sizeof(UINT) + sizeof(UINT));
        for (UINT index = 0; index < count; ++index) {
            styles[index] = MfcToolBarGetButtonStyle(toolbar, (int)index);
            MfcToolBarSetButtonStyle(toolbar, (int)index, styles[index] & ~(UINT)TBSTYLE_DROPDOWN);
        }
    }
    const LRESULT result = MfcWindowDefault(&toolbar->bar.window);
    if (preserve) {
        for (UINT index = 0; index < count; ++index)
            MfcToolBarSetButtonStyle(toolbar, (int)index, styles[index]);
        MfcOperatorDelete(styles);
    }
    return result;
}

void __attribute__((thiscall)) MfcToolBarOnSysColorChange(MfcToolBar *toolbar) {
    if (!toolbar->instance || !toolbar->image_well)
        return;
    const HBITMAP bitmap = AfxLoadSysColorBitmap(toolbar->instance, toolbar->resource, FALSE);
    if (bitmap)
        MfcToolBarAddReplaceBitmap(toolbar, bitmap);
}

// ---- 命令 UI：CToolCmdUI 把啟用／核取狀態寫回按鈕樣式 ----

static void __attribute__((thiscall)) toolbar_command_ui_enable(MfcCommandUi *ui, BOOL on) {
    ui->enable_changed = TRUE;
    MfcToolBar *toolbar = (MfcToolBar *)ui->other;
    UINT style = MfcToolBarGetButtonStyle(toolbar, (int)ui->index) & ~(UINT)toolbar_tbbs_disabled;
    if (!on)
        style = (style & ~(UINT)toolbar_tbbs_pressed) | toolbar_tbbs_disabled;
    MfcToolBarSetButtonStyle(toolbar, (int)ui->index, style);
}

static void __attribute__((thiscall)) toolbar_command_ui_set_check(MfcCommandUi *ui, int check) {
    MfcToolBar *toolbar = (MfcToolBar *)ui->other;
    UINT style = MfcToolBarGetButtonStyle(toolbar, (int)ui->index) &
                 ~(UINT)(toolbar_tbbs_checked | toolbar_tbbs_indeterminate);
    if (check == 1)
        style |= toolbar_tbbs_checked;
    else if (check == 2)
        style |= toolbar_tbbs_indeterminate;
    MfcToolBarSetButtonStyle(toolbar, (int)ui->index, style | TBSTYLE_CHECK);
}

static const MfcCommandUiVtable toolbar_command_ui_vtable = {
    toolbar_command_ui_enable, toolbar_command_ui_set_check, MfcCommandUiSetRadio,
    (void (__attribute__((thiscall)) *)(MfcCommandUi *, LPCWSTR))MfcDefault_ret_4,
};

void __attribute__((thiscall)) MfcToolBarOnUpdateCmdUI(MfcControlBar *bar, MfcFrameWindow *target, BOOL disable) {
    MfcToolBar *toolbar = (MfcToolBar *)bar;
    MfcCommandUi state;
    MfcCommandUiConstruct(&state);
    state.vtable = &toolbar_command_ui_vtable;
    state.other = &bar->window;
    state.index_max = (UINT)toolbar_send(toolbar, TB_BUTTONCOUNT, 0, 0);
    for (state.index = 0; state.index < state.index_max; ++state.index) {
        TBBUTTON button;
        toolbar_get_button(toolbar, (int)state.index, &button);
        state.id = (UINT)button.idCommand;
        if (button.fsStyle & TBSTYLE_SEP)
            continue;
        // 先讓工具列自己（反射的命令更新與自身的處理常式）處理，再交給框架。
        if (MfcCommandTargetOnCmdMsg(bar, 0, toolbar_reflect_command_ui, &state, NULL) ||
            MfcCommandTargetOnCmdMsg(bar, state.id, mfc_cn_update_command_ui, &state, NULL))
            continue;
        MfcCommandUiDoUpdate(&state, target, disable);
    }
    MfcWindowUpdateDialogControls(&bar->window, target, disable);
}

// ---- CToolBar 訊息對應與虛擬表 ----

const MfcMessageMap *WINAPI MfcToolBarThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_NCHITTEST, 0, 0, 0, 71, MfcDefault_one_8},
        {WM_NCPAINT, 0, 0, 0, 19, MfcToolBarOnNcPaint},
        {WM_PAINT, 0, 0, 0, 19, MfcToolBarOnPaint},
        {WM_ERASEBKGND, 0, 0, 0, 1, bar_default_erase_background},
        {WM_NCCALCSIZE, 0, 0, 0, 51, MfcToolBarOnNcCalcSize},
        {WM_WINDOWPOSCHANGING, 0, 0, 0, 52, MfcToolBarOnWindowPosChanging},
        {WM_NCCREATE, 0, 0, 0, 13, MfcToolBarOnNcCreate},
        {TB_SETBITMAPSIZE, 0, 0, 0, 14, MfcToolBarOnSetBitmapSize},
        {TB_SETBUTTONSIZE, 0, 0, 0, 14, MfcToolBarOnSetButtonSize},
        {WM_SETTINGCHANGE, 0, 0, 0, 14, MfcToolBarOnPreserveZeroBorderHelper},
        {WM_SETFONT, 0, 0, 0, 14, MfcToolBarOnPreserveZeroBorderHelper},
        {TB_SETDISABLEDIMAGELIST, 0, 0, 0, 14, MfcToolBarOnPreserveSizingPolicyHelper},
        {TB_SETHOTIMAGELIST, 0, 0, 0, 14, MfcToolBarOnPreserveSizingPolicyHelper},
        {TB_SETIMAGELIST, 0, 0, 0, 14, MfcToolBarOnPreserveSizingPolicyHelper},
        {WM_SYSCOLORCHANGE, 0, 0, 0, 19, MfcToolBarOnSysColorChange},
        {0},
    };
    static const MfcMessageMap map = {MfcControlBarThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcToolBarMessageMap(const void *object) {
    (void)object;
    return MfcToolBarThisMessageMap();
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcToolBarVtable toolbar_vtable = {
    .bar = {
        .window = {
            .runtime_class = MfcToolBarGetRuntimeClass, .destroy = delete_toolbar,
            .message_map = MfcToolBarMessageMap,
            MFC_CONTROL_BAR_WINDOW_METHODS,
            .tool_hit_test = MfcToolBarOnToolHitTest, .get_acc_name = MfcToolBar_get_accName,
        },
        MFC_CONTROL_BAR_COMMON_SLOTS,
        .calc_fixed_layout = MfcToolBarCalcFixedLayout, .calc_dynamic_layout = MfcToolBarCalcDynamicLayout,
        .on_update_cmd_ui = MfcToolBarOnUpdateCmdUI,
        .do_paint = MfcControlBarDoPaint, .draw_borders = MfcControlBarDrawBorders,
        .is_dock_bar = (BOOL (__attribute__((thiscall)) *)(const MfcControlBar *))MfcDefault_zero_0,
        .on_bar_style_change = MfcToolBarOnBarStyleChange,
    },
    .create = MfcToolBarCreate, .create_ex = MfcToolBarCreateEx, .get_item_rect = MfcToolBarGetItemRect,
};
#pragma GCC diagnostic pop

// ---- CToolBarCtrl 與 CReBarCtrl ----

static void common_control_destruct(MfcWindow *window, const MfcCommonControlVtable *vtable) {
    window->vtable = &vtable->window;
    MfcWindowDestroyWindow(window);
    MfcWindowDestroy(window);
}

void __attribute__((thiscall)) MfcToolBarCtrlDestruct(MfcWindow *window) {
    common_control_destruct(window, &toolbar_ctrl_vtable);
}

void __attribute__((thiscall)) MfcReBarCtrlDestruct(MfcWindow *window) { common_control_destruct(window, &rebar_ctrl_vtable); }

static MfcWindow *__attribute__((thiscall)) delete_toolbar_ctrl(MfcWindow *window, UINT flags) {
    MfcToolBarCtrlDestruct(window);
    if (flags & 1)
        free(window);
    return window;
}

static MfcWindow *__attribute__((thiscall)) delete_rebar_ctrl(MfcWindow *window, UINT flags) {
    MfcReBarCtrlDestruct(window);
    if (flags & 1)
        free(window);
    return window;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcToolBarCtrlGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CToolBarCtrl;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcReBarCtrlGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CReBarCtrl;
}

BOOL __attribute__((thiscall)) MfcToolBarCtrlCreate(MfcWindow *window, DWORD style, const RECT *rect, MfcWindow *parent,
                                                    UINT id) {
    AfxEndDeferRegisterClass(mfc_reg_bar);
    return window->vtable->create(window, TOOLBARCLASSNAMEW, NULL, style, rect, parent, id, NULL);
}

BOOL __attribute__((thiscall)) MfcToolBarCtrlCreateEx(MfcWindow *window, DWORD extended, DWORD style, const RECT *rect,
                                                      MfcWindow *parent, UINT id) {
    const BOOL result = MfcToolBarCtrlCreate(window, style, rect, parent, id);
    if (result && extended)
        MfcWindowModifyExStyle(window, 0, extended, 0);
    return result;
}

BOOL __attribute__((thiscall)) MfcReBarCtrlCreate(MfcWindow *window, DWORD style, const RECT *rect, MfcWindow *parent,
                                                  UINT id) {
    AfxEndDeferRegisterClass(mfc_reg_cool);
    return window->vtable->create(window, REBARCLASSNAMEW, NULL, style, rect, parent, id, NULL);
}

BOOL __attribute__((thiscall)) MfcReBarCtrlCreateEx(MfcWindow *window, DWORD extended, DWORD style, const RECT *rect,
                                                    MfcWindow *parent, UINT id) {
    const BOOL result = MfcReBarCtrlCreate(window, style, rect, parent, id);
    if (result && extended)
        MfcWindowModifyExStyle(window, 0, extended, 0);
    return result;
}

int __attribute__((thiscall)) MfcToolBarCtrlAddBitmap(MfcWindow *window, int count, MfcGdiObject *bitmap) {
    TBADDBITMAP add = {NULL, (UINT_PTR)(bitmap ? bitmap->handle : NULL)};
    return (int)SendMessageW(window->handle, TB_ADDBITMAP, (WPARAM)count, (LPARAM)&add);
}

int __attribute__((thiscall)) MfcToolBarCtrlAddBitmapResource(MfcWindow *window, int count, UINT id) {
    TBADDBITMAP add = {AfxFindResourceHandle(MAKEINTRESOURCEW(id), (LPCWSTR)RT_BITMAP), id};
    return (int)SendMessageW(window->handle, TB_ADDBITMAP, (WPARAM)count, (LPARAM)&add);
}

static void toolbar_ctrl_save_restore(MfcWindow *window, HKEY root, LPCWSTR subkey, LPCWSTR value, BOOL save) {
    TBSAVEPARAMSW parameters = {root, subkey, value};
    SendMessageW(window->handle, TB_SAVERESTOREW, (WPARAM)save, (LPARAM)&parameters);
}

void __attribute__((thiscall)) MfcToolBarCtrlSaveState(MfcWindow *window, HKEY root, LPCWSTR subkey, LPCWSTR value) {
    toolbar_ctrl_save_restore(window, root, subkey, value, TRUE);
}

void __attribute__((thiscall)) MfcToolBarCtrlRestoreState(MfcWindow *window, HKEY root, LPCWSTR subkey, LPCWSTR value) {
    toolbar_ctrl_save_restore(window, root, subkey, value, FALSE);
}

// 從字串資源加入按鈕文字；TB_ADDSTRING 需要兩個 NUL 結尾的清單。
int __attribute__((thiscall)) MfcToolBarCtrlAddString(MfcWindow *window, UINT id) {
    const HINSTANCE instance = AfxFindResourceHandle(MAKEINTRESOURCEW(LOWORD((id >> 4) + 1)), (LPCWSTR)RT_STRING);
    MfcString text;
    MfcStringInit(&text);
    int result = -1;
    if (MfcStringLoadStringInstanceW(&text, instance, id)) {
        const int length = MfcStringGetLength(&text);
        WCHAR *copy = MfcOperatorNew((size_t)(length + 2) * sizeof(WCHAR));
        const WCHAR *source = text.characters;
        for (int at = 0; at < length; ++at)
            copy[at] = source[at];
        copy[length] = copy[length + 1] = 0;
        result = (int)SendMessageW(window->handle, TB_ADDSTRINGW, 0, (LPARAM)copy);
        MfcOperatorDelete(copy);
    }
    MfcStringDestroy(&text);
    return result;
}

HRESULT __attribute__((thiscall)) MfcToolBarCtrlGetDropTarget(const MfcWindow *window, IDropTarget **target) {
    return (HRESULT)SendMessageW(window->handle, TB_GETOBJECT, (WPARAM)&IID_IDropTarget, (LPARAM)target);
}

// 先取長度再配置緩衝區讀出；長度在 LOWORD，索引放在 wParam 的 HIWORD。
int __attribute__((thiscall)) MfcToolBarCtrlGetString(const MfcWindow *window, int index, MfcString *text) {
    const LRESULT probe = SendMessageW(window->handle, TB_GETSTRINGW, (WPARAM)index << 16, 0);
    const int length = (short)LOWORD(probe);
    if (length == -1)
        return -1;
    WCHAR *buffer = string_prepare(text, length + 1, string_wide);
    const LRESULT result = SendMessageW(window->handle, TB_GETSTRINGW,
                                        ((WPARAM)index << 16) | (WORD)(LOWORD(probe) + 1), (LPARAM)buffer);
    string_release_buffer(text, -1, string_wide);
    return (int)result;
}

int __attribute__((thiscall)) MfcToolBarCtrlOnCreate(MfcWindow *window, CREATESTRUCTW *create) {
    (void)create;
    if (MfcWindowDefault(window) == -1)
        return -1;
    SendMessageW(window->handle, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    return 0;
}

const MfcMessageMap *WINAPI MfcToolBarCtrlThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_CREATE, 0, 0, 0, 13, MfcToolBarCtrlOnCreate},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcToolBarCtrlMessageMap(const void *object) {
    (void)object;
    return MfcToolBarCtrlThisMessageMap();
}

const MfcMessageMap *__attribute__((thiscall)) MfcReBarCtrlMessageMap(const void *object) {
    (void)object;
    return MfcWindowThisMessageMap();
}

MfcImageList *__attribute__((thiscall)) MfcReBarCtrlGetImageList(const MfcWindow *window) {
    REBARINFO info = {sizeof(info), RBIM_IMAGELIST, NULL};
    if (!SendMessageW(window->handle, RB_GETBARINFO, 0, (LPARAM)&info))
        return NULL;
    return MfcImageListFromHandle(info.himl);
}

BOOL __attribute__((thiscall)) MfcReBarCtrlSetImageList(MfcWindow *window, MfcImageList *list) {
    REBARINFO info = {sizeof(info), RBIM_IMAGELIST, list ? list->handle : NULL};
    return (BOOL)SendMessageW(window->handle, RB_SETBARINFO, 0, (LPARAM)&info);
}

BOOL __attribute__((thiscall)) MfcReBarCtrlGetColorScheme(const MfcWindow *window, COLORSCHEME *scheme) {
    scheme->dwSize = sizeof(*scheme);
    return SendMessageW(window->handle, RB_GETCOLORSCHEME, 0, (LPARAM)scheme) != 0;
}

void __attribute__((thiscall)) MfcReBarCtrlSetColorScheme(MfcWindow *window, COLORSCHEME *scheme) {
    scheme->dwSize = sizeof(*scheme);
    SendMessageW(window->handle, RB_SETCOLORSCHEME, 0, (LPARAM)scheme);
}

#define MFC_COMMON_CONTROL_SLOTS \
    .on_command_message = MfcCommandTargetOnCmdMsg, .pre_translate = MfcWindowPreTranslateMessage, \
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0, \
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo, \
    MFC_WINDOW_COMMON_METHODS

static const MfcCommonControlVtable toolbar_ctrl_vtable = {
    .window = {
        .runtime_class = MfcToolBarCtrlGetRuntimeClass, .destroy = delete_toolbar_ctrl,
        .message_map = MfcToolBarCtrlMessageMap,
        MFC_COMMON_CONTROL_SLOTS,
    },
    .create = MfcToolBarCtrlCreate, .create_ex = MfcToolBarCtrlCreateEx,
};

static const MfcCommonControlVtable rebar_ctrl_vtable = {
    .window = {
        .runtime_class = MfcReBarCtrlGetRuntimeClass, .destroy = delete_rebar_ctrl,
        .message_map = MfcReBarCtrlMessageMap,
        MFC_COMMON_CONTROL_SLOTS,
    },
    .create = MfcReBarCtrlCreate, .create_ex = MfcReBarCtrlCreateEx,
};

#undef MFC_COMMON_CONTROL_SLOTS

// ---- CReBar ----

MfcReBar *__attribute__((thiscall)) MfcReBarConstruct(MfcReBar *rebar) {
    MfcControlBarConstruct(&rebar->bar);
    rebar->bar.window.vtable = &rebar_vtable.bar.window;
    rebar->band_info_size = toolbar_comctl() >= toolbar_comctl_61 ? 0x64 : 0x50;
    rebar->reserved = NULL;
    MfcControlBarSetBorders(&rebar->bar, 0, 0, 0, 0);
    return rebar;
}

static MfcWindow *__attribute__((thiscall)) delete_rebar(MfcWindow *window, UINT flags) {
    window->vtable = &rebar_vtable.bar.window;
    MfcControlBarDestruct((MfcControlBar *)window);
    if (flags & 1)
        free(window);
    return window;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcReBarGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CReBar;
}

BOOL __attribute__((thiscall)) MfcReBarCreate(MfcReBar *rebar, MfcWindow *parent, DWORD control_style, DWORD style,
                                              UINT id) {
    rebar->bar.bar_style = style & bar_all_styles;
    if (id == rebar_frame_id)
        rebar->bar.bar_style |= bar_hide_in_place;
    AfxEndDeferRegisterClass(mfc_reg_cool);
    mfc_comctl_version();
    RECT empty;
    SetRectEmpty(&empty);
    const DWORD window_style = (style & (DWORD)rebar_keep_styles) | control_style | rebar_ccs_styles;
    return MfcWindowCreate(&rebar->bar.window, REBARCLASSNAMEW, NULL, window_style, &empty, parent, id, NULL) != 0;
}

BOOL __attribute__((thiscall)) MfcReBarOnNcCreate(MfcReBar *rebar, CREATESTRUCTW *create) {
    (void)create;
    if (!MfcWindowDefault(&rebar->bar.window))
        return FALSE;
    if (rebar->bar.window.owner)
        toolbar_default(&rebar->bar.window, RB_SETPARENT, (WPARAM)rebar->bar.window.owner, 0);
    return TRUE;
}

void __attribute__((thiscall)) MfcReBarOnNcCalcSize(MfcReBar *rebar, BOOL calc, NCCALCSIZE_PARAMS *params) {
    (void)calc;
    RECT inside;
    SetRectEmpty(&inside);
    MfcControlBarCalcInsideRect(&rebar->bar, &inside, (rebar->bar.bar_style & bar_orient_horz) != 0);
    params->rgrc[0].left += inside.left;
    params->rgrc[0].top += inside.top;
    params->rgrc[0].right += inside.right;
    params->rgrc[0].bottom += inside.bottom;
}

void __attribute__((thiscall)) MfcReBarOnNcPaint(MfcReBar *rebar) { MfcControlBarEraseNonClient(&rebar->bar); }

LRESULT __attribute__((thiscall)) MfcReBarOnDefaultMessage(MfcReBar *rebar) { return MfcWindowDefault(&rebar->bar.window); }

BOOL __attribute__((thiscall)) MfcReBarOnEraseBkgnd(MfcReBar *rebar, MfcDC *dc) {
    (void)dc;
    return (BOOL)MfcWindowDefault(&rebar->bar.window);
}

// 頻帶高度改變：框架正在重算版面時延到下一次訊息，否則立刻重算。
void __attribute__((thiscall)) MfcReBarOnHeightChange(MfcReBar *rebar, NMHDR *header, LRESULT *result) {
    (void)header;
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&rebar->bar.window);
    if (frame) {
        if (!frame->in_recalc_layout)
            frame_table(frame)->recalc_layout(frame, TRUE);
        else
            PostMessageW(rebar->bar.window.handle, toolbar_wm_recalc_parent, 0, 0);
    }
    *result = 0;
}

void __attribute__((thiscall)) MfcReBarOnRecalcParent(MfcReBar *rebar) {
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&rebar->bar.window);
    if (!frame)
        AfxThrowInvalidArgException();
    frame_table(frame)->recalc_layout(frame, TRUE);
}

// RB_SHOWBAND 之後讓子視窗的可見狀態跟頻帶一致；子視窗是控制列時以它的 IsVisible 判斷。
LRESULT __attribute__((thiscall)) MfcReBarOnShowBand(MfcReBar *rebar, WPARAM wparam, LPARAM lparam) {
    (void)lparam;
    const LRESULT result = MfcWindowDefault(&rebar->bar.window);
    if (result) {
        REBARBANDINFOW info;
        mfc_zero(&info, sizeof(info));
        info.cbSize = rebar->band_info_size;
        info.fMask = RBBIM_STYLE | RBBIM_CHILD;
        toolbar_default(&rebar->bar.window, RB_GETBANDINFOW, wparam, (LPARAM)&info);
        MfcControlBar *bar = AfxDynamicDownCast(&mfc_class_CControlBar, MfcWindowFromHandlePermanent(info.hwndChild));
        const BOOL visible = bar ? bar_table(bar)->is_visible(bar)
                                 : (GetWindowLongW(info.hwndChild, GWL_STYLE) & WS_VISIBLE) != 0;
        const BOOL shown = !(info.fStyle & RBBS_HIDDEN);
        if (visible != shown)
            ShowWindow(info.hwndChild, shown ? SW_SHOW : SW_HIDE);
    }
    return result;
}

BOOL __attribute__((thiscall)) MfcReBar_AddBar(MfcReBar *rebar, MfcWindow *bar, REBARBANDINFOW *info) {
    if (!bar)
        AfxThrowInvalidArgException();
    info->cbSize = rebar->band_info_size;
    info->fMask |= RBBIM_CHILD | RBBIM_CHILDSIZE | RBBIM_SIZE;
    info->hwndChild = bar->handle;
    SIZE size;
    MfcControlBar *control = AfxDynamicDownCast(&mfc_class_CControlBar, bar);
    if (control) {
        bar_table(control)->calc_fixed_layout(control, &size, FALSE, (rebar->bar.bar_style & bar_orient_horz) != 0);
    } else {
        RECT rect = {0, 0, 0, 0};
        GetWindowRect(bar->handle, &rect);
        size.cx = rect.right - rect.left;
        size.cy = rect.bottom - rect.top;
    }
    info->cyMinChild = (UINT)size.cy;
    // IE 4.01 之前的 ReBar 頻帶寬度不含 4 像素的把手間距。
    const UINT width = (UINT)size.cx + (toolbar_comctl() < toolbar_comctl_ie401 ? 4u : 0u);
    info->cxIdeal = width;
    if (info->fStyle & RBBS_USECHEVRON) {
        info->fMask |= RBBIM_IDEALSIZE;
        info->cxMinChild = (UINT)size.cy;
    } else {
        info->cxMinChild = width;
    }
    info->cx = width;
    if (!toolbar_default(&rebar->bar.window, RB_INSERTBANDW, (WPARAM)-1, (LPARAM)info))
        return FALSE;
    MfcFrameWindow *frame = MfcWindowGetParentFrame(&rebar->bar.window);
    if (frame)
        frame_table(frame)->recalc_layout(frame, TRUE);
    REBARBANDINFOW first;
    mfc_zero(&first, sizeof(first));
    first.cbSize = rebar->band_info_size;
    first.fMask = RBBIM_STYLE;
    toolbar_default(&rebar->bar.window, RB_GETBANDINFOW, 0, (LPARAM)&first);
    if (!(first.fStyle & RBBS_HIDDEN))
        SendMessageW(rebar->bar.window.handle, WM_SIZE, 0, 0);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcReBarAddBar(MfcReBar *rebar, MfcWindow *bar, LPCWSTR text, MfcGdiObject *background,
                                              DWORD style) {
    if (!bar)
        AfxThrowInvalidArgException();
    REBARBANDINFOW info;
    mfc_zero(&info, sizeof(info));
    info.fMask = RBBIM_STYLE;
    info.fStyle = style;
    if (text) {
        info.fMask |= RBBIM_TEXT;
        info.lpText = (LPWSTR)text;
    }
    if (background) {
        info.fMask |= RBBIM_BACKGROUND;
        info.hbmBack = (HBITMAP)background->handle;
    }
    return MfcReBar_AddBar(rebar, bar, &info);
}

BOOL __attribute__((thiscall)) MfcReBarAddBarColors(MfcReBar *rebar, MfcWindow *bar, COLORREF foreground,
                                                    COLORREF background, LPCWSTR text, DWORD style) {
    if (!bar)
        AfxThrowInvalidArgException();
    REBARBANDINFOW info;
    mfc_zero(&info, sizeof(info));
    info.fMask = RBBIM_STYLE | RBBIM_COLORS;
    info.fStyle = style;
    info.clrFore = foreground;
    info.clrBack = background;
    if (text) {
        info.fMask |= RBBIM_TEXT;
        info.lpText = (LPWSTR)text;
    }
    return MfcReBar_AddBar(rebar, bar, &info);
}

// 先讓每個頻帶的顯示狀態跟子控制列一致，再以可見頻帶的聯集加上框線當成尺寸。
SIZE *__attribute__((thiscall)) MfcReBarCalcFixedLayout(MfcControlBar *bar, SIZE *size, BOOL stretch, BOOL horz) {
    MfcReBar *rebar = (MfcReBar *)bar;
    MfcWindow *window = &bar->window;
    const int count = (int)toolbar_default(window, RB_GETBANDCOUNT, 0, 0);
    for (int index = count; index-- > 0;) {
        REBARBANDINFOW info;
        mfc_zero(&info, sizeof(info));
        info.cbSize = rebar->band_info_size;
        info.fMask = RBBIM_STYLE | RBBIM_CHILD;
        toolbar_default(window, RB_GETBANDINFOW, (WPARAM)index, (LPARAM)&info);
        MfcControlBar *child = AfxDynamicDownCast(&mfc_class_CControlBar, MfcWindowFromHandlePermanent(info.hwndChild));
        const BOOL visible = child ? bar_table(child)->is_visible(child)
                                   : (GetWindowLongW(info.hwndChild, GWL_STYLE) & WS_VISIBLE) != 0;
        const BOOL shown = !(info.fStyle & RBBS_HIDDEN);
        if (visible != shown)
            toolbar_default(window, RB_SHOWBAND, (WPARAM)index, visible);
    }
    RECT bounds;
    SetRectEmpty(&bounds);
    for (int index = 0; index < count; ++index) {
        REBARBANDINFOW info;
        mfc_zero(&info, sizeof(info));
        info.cbSize = rebar->band_info_size;
        info.fMask = RBBIM_STYLE;
        toolbar_default(window, RB_GETBANDINFOW, (WPARAM)index, (LPARAM)&info);
        if (info.fStyle & RBBS_HIDDEN)
            continue;
        RECT rect;
        toolbar_default(window, RB_GETRECT, (WPARAM)index, (LPARAM)&rect);
        UnionRect(&bounds, &bounds, &rect);
    }
    RECT inside;
    SetRectEmpty(&inside);
    if (!IsRectEmpty(&bounds))
        bar_table(bar)->calc_inside_rect(bar, &inside, horz);
    size->cx = (horz && stretch) ? bar_default_extent : bounds.right + inside.right - inside.left - bounds.left;
    size->cy = (!horz && stretch) ? bar_default_extent : bounds.bottom + inside.bottom - inside.top - bounds.top;
    return size;
}

int __attribute__((thiscall)) MfcReBarOnToolHitTest(const MfcWindow *window, POINT point, TOOLINFOW *info) {
    MfcWindow *child = MfcWindowFromHandlePermanent(tooltip_child_from_point(window->handle, point));
    if (!child)
        return MfcWindowOnToolHitTest(window, point, info);
    return child->vtable->tool_hit_test(child, point, info);
}

// 狀態列提示訊息轉給擁有者（通常是框架）。
LRESULT __attribute__((thiscall)) MfcReBarWindowProc(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message != toolbar_wm_set_message_string && message != toolbar_wm_pop_message_string)
        return MfcControlBarWindowProc(window, message, wparam, lparam);
    MfcWindow *owner = bar_owner(window);
    if (!owner)
        AfxThrowInvalidArgException();
    return SendMessageW(owner->handle, message, wparam, lparam);
}

const MfcMessageMap *WINAPI MfcReBarThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_NCCREATE, 0, 0, 0, 13, MfcReBarOnNcCreate},
        {WM_PAINT, 0, 0, 0, 19, MfcReBarOnDefaultMessage},
        {WM_NCCALCSIZE, 0, 0, 0, 51, MfcReBarOnNcCalcSize},
        {WM_ERASEBKGND, 0, 0, 0, 1, MfcReBarOnEraseBkgnd},
        {WM_NCPAINT, 0, 0, 0, 19, MfcReBarOnNcPaint},
        {mfc_reflect_base + WM_NOTIFY, (WORD)RBN_HEIGHTCHANGE, 0, 0, 62, MfcReBarOnHeightChange},
        {mfc_reflect_base + WM_NOTIFY, (WORD)RBN_ENDDRAG, 0, 0, 62, MfcReBarOnHeightChange},
        {RB_SHOWBAND, 0, 0, 0, 14, MfcReBarOnShowBand},
        {toolbar_wm_recalc_parent, 0, 0, 0, 19, MfcReBarOnRecalcParent},
        {0},
    };
    static const MfcMessageMap map = {MfcControlBarThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcReBarMessageMap(const void *object) {
    (void)object;
    return MfcReBarThisMessageMap();
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcReBarVtable rebar_vtable = {
    .bar = {
        .window = {
            .runtime_class = MfcReBarGetRuntimeClass, .destroy = delete_rebar,
            .message_map = MfcReBarMessageMap,
            MFC_CONTROL_BAR_WINDOW_METHODS,
            .tool_hit_test = MfcReBarOnToolHitTest, .window_proc = MfcReBarWindowProc,
        },
        MFC_CONTROL_BAR_COMMON_SLOTS,
        .calc_fixed_layout = MfcReBarCalcFixedLayout, .calc_dynamic_layout = MfcControlBarCalcDynamicLayout,
        .on_update_cmd_ui = (void (__attribute__((thiscall)) *)(MfcControlBar *, MfcFrameWindow *, BOOL))
            MfcWindowUpdateDialogControls,
        .do_paint = MfcControlBarDoPaint, .draw_borders = MfcControlBarDrawBorders,
        .is_dock_bar = (BOOL (__attribute__((thiscall)) *)(const MfcControlBar *))MfcDefault_zero_0,
        .on_bar_style_change = (void (__attribute__((thiscall)) *)(MfcControlBar *, DWORD, DWORD))MfcDefault_ret_8,
    },
    .create = MfcReBarCreate,
};
#pragma GCC diagnostic pop

// ---- CChevronOwnerDrawMenu：溢出按鈕的自繪彈出選單（圖示＋工具提示文字） ----

static MfcMenu *__attribute__((thiscall)) chevron_menu_destroy(MfcMenu *menu, UINT flags);
static void __attribute__((thiscall)) chevron_menu_draw_item(MfcMenu *menu, DRAWITEMSTRUCT *draw);
static void __attribute__((thiscall)) chevron_menu_measure_item(MfcMenu *menu, MEASUREITEMSTRUCT *measure);

static const MfcMenuVtable chevron_menu_vtable = {
    .runtime_class = MfcMenuGetRuntimeClass, .destroy = chevron_menu_destroy,
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},
    .draw_item = chevron_menu_draw_item, .measure_item = chevron_menu_measure_item,
};

_Static_assert(sizeof(NONCLIENTMETRICSW) == 504, "x86 NONCLIENTMETRICSW");

MfcChevronMenu *__attribute__((thiscall)) MfcChevronMenuConstruct(MfcChevronMenu *menu) {
    menu->menu.vtable = &chevron_menu_vtable;
    menu->menu.handle = NULL;
    font_construct(&menu->font);
    // 結構大小採不含 iPaddedBorderWidth 的舊版，讓所有 Windows 版本都接受。
    NONCLIENTMETRICSW metrics;
    mfc_zero(&metrics, sizeof(metrics));
    metrics.cbSize = (UINT)offsetof(NONCLIENTMETRICSW, iPaddedBorderWidth);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    MfcGdiObjectAttach(&menu->font, CreateFontIndirectW(&metrics.lfMenuFont));
    return menu;
}

void __attribute__((thiscall)) MfcChevronMenuDestruct(MfcChevronMenu *menu) {
    MfcGdiObjectDestruct(&menu->font);
    MfcMenuDestroyMenu(&menu->menu);
}

static MfcMenu *__attribute__((thiscall)) chevron_menu_destroy(MfcMenu *menu, UINT flags) {
    MfcChevronMenuDestruct((MfcChevronMenu *)menu);
    if (flags & 1)
        free(menu);
    return menu;
}

// 讀出選單項目文字（MIIM_STRING）；回傳第二次 GetMenuItemInfo 是否成功。
static BOOL chevron_menu_item_text(const MfcMenu *menu, UINT item, MfcString *text) {
    MENUITEMINFOW info;
    mfc_zero(&info, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = MIIM_STRING;
    if (!GetMenuItemInfoW(menu->handle, item, FALSE, &info))
        return FALSE;
    info.dwTypeData = string_prepare(text, (int)info.cch, string_wide);
    ++info.cch;
    const BOOL result = GetMenuItemInfoW(menu->handle, item, FALSE, &info);
    string_release_buffer(text, -1, string_wide);
    return result;
}

static void __attribute__((thiscall)) chevron_menu_measure_item(MfcMenu *menu, MEASUREITEMSTRUCT *measure) {
    const MfcGdiObject *bitmap = (const MfcGdiObject *)measure->itemData;
    int height, width;
    if (bitmap) {
        BITMAP info = {0};
        GetObjectW(bitmap->handle, sizeof(info), &info);
        height = info.bmHeight + 2;
        width = info.bmWidth + 2;
    } else {
        height = GetSystemMetrics(SM_CYMENUCHECK) + 2;
        width = GetSystemMetrics(SM_CXMENUCHECK) + 2;
    }
    MfcString text;
    MfcStringInit(&text);
    if (chevron_menu_item_text(menu, measure->itemID, &text)) {
        const HDC dc = GetWindowDC(NULL);
        const HGDIOBJ saved = SelectObject(dc, ((MfcChevronMenu *)menu)->font.handle);
        SIZE extent = {0, 0};
        GetTextExtentPoint32W(dc, text.characters, MfcStringGetLength(&text), &extent);
        SelectObject(dc, saved);
        ReleaseDC(NULL, dc);
        width += extent.cx + 3;
    }
    if (GetSystemMetrics(SM_CYMENU) > height)
        height = GetSystemMetrics(SM_CYMENU);
    measure->itemHeight = (UINT)height;
    measure->itemWidth = (UINT)width;
    MfcStringDestroy(&text);
}

static void chevron_menu_text_out(MfcDC *dc, int x, int y, UINT options, const MfcString *text) {
    ExtTextOutW(dc->handle, x, y, options, NULL, text->characters, (UINT)MfcStringGetLength(text), NULL);
}

static void __attribute__((thiscall)) chevron_menu_draw_item(MfcMenu *menu, DRAWITEMSTRUCT *draw) {
    MfcString text;
    MfcStringInit(&text);
    MfcDC *dc = MfcDCFromHandle(draw->hDC);
    const int saved = dc->vtable->save_dc(dc);
    const BOOL has_text = chevron_menu_item_text(menu, draw->itemID, &text);
    const MfcGdiObject *bitmap = (const MfcGdiObject *)draw->itemData;
    const RECT item = draw->rcItem;
    const BOOL has_bitmap = bitmap && MfcObjectIsKindOf(bitmap, &mfc_class_CBitmap);
    int image_height, image_width;
    if (has_bitmap) {
        BITMAP info = {0};
        GetObjectW(bitmap->handle, sizeof(info), &info);
        image_height = info.bmHeight;
        image_width = info.bmWidth;
    } else {
        image_height = GetSystemMetrics(SM_CYMENUCHECK);
        image_width = GetSystemMetrics(SM_CXMENUCHECK);
    }
    // 影像區在項目左側、垂直置中；文字從影像區右側 3 像素開始。
    const int center = (item.bottom - item.top) / 2 - image_height / 2 + item.top;
    RECT image = {0, center - 1, image_width + 1, center + image_height};
    const COLORREF menu_color = GetSysColor(COLOR_MENU);
    dc->vtable->select_font(dc, &((MfcChevronMenu *)menu)->font);
    SIZE extent = {0, 0};
    GetTextExtentPoint32W(dc->attribute, text.characters, MfcStringGetLength(&text), &extent);
    const int text_y = (image.bottom - image.top) / 2 - extent.cy / 2 + image.top;
    const int box_width = image.right - image.left + 1, box_height = image.bottom - image.top + 1;
    if (draw->itemState & ODS_SELECTED) {
        RECT highlight = item;
        highlight.left = image.right + 2;
        MfcDCFillSolidRect(dc, &highlight, GetSysColor(COLOR_HIGHLIGHT));
        if (has_bitmap && !(draw->itemState & (ODS_GRAYED | ODS_CHECKED)))
            MfcDCDraw3dRectXY(dc, image.left, image.top, box_width, box_height, GetSysColor(COLOR_3DHILIGHT),
                              GetSysColor(COLOR_3DSHADOW));
        if (has_text) {
            dc->vtable->set_bk_color(dc, GetSysColor(COLOR_HIGHLIGHT));
            dc->vtable->set_text_color(dc, (draw->itemState & ODS_GRAYED) ? menu_color : GetSysColor(COLOR_HIGHLIGHTTEXT));
            chevron_menu_text_out(dc, image.right + 3, text_y, ETO_OPAQUE, &text);
        }
    } else {
        MfcDCFillSolidRect(dc, &item, menu_color);
        dc->vtable->set_bk_color(dc, menu_color);
        if (draw->itemState & ODS_GRAYED) {
            // 浮雕文字：先畫亮色陰影，再以灰色文字疊在左上一像素。
            dc->vtable->set_text_color(dc, GetSysColor(COLOR_3DHILIGHT));
            SetBkMode(dc->handle, TRANSPARENT);
            if (dc->attribute != dc->handle && dc->attribute)
                SetBkMode(dc->attribute, TRANSPARENT);
            if (has_text) {
                chevron_menu_text_out(dc, image.right + 4, text_y + 1, ETO_OPAQUE, &text);
                dc->vtable->set_text_color(dc, GetSysColor(COLOR_GRAYTEXT));
                chevron_menu_text_out(dc, image.right + 3, text_y, 0, &text);
            }
        } else {
            if (has_bitmap && (draw->itemState & ODS_CHECKED))
                MfcDCDraw3dRectXY(dc, image.left, image.top, box_width, box_height, GetSysColor(COLOR_3DSHADOW),
                                  GetSysColor(COLOR_3DHILIGHT));
            if (has_text) {
                dc->vtable->set_bk_color(dc, menu_color);
                dc->vtable->set_text_color(dc, GetSysColor(COLOR_MENUTEXT));
                chevron_menu_text_out(dc, image.right + 3, text_y, ETO_OPAQUE, &text);
            }
        }
    }
    if (has_bitmap) {
        // 停用項目畫灰階浮雕，核取項目畫抖色底；寬高沿用影像區右下座標。
        MfcGdiObject variant = {bitmap_vtable, NULL};
        const MfcGdiObject *source = bitmap;
        if (draw->itemState & ODS_GRAYED) {
            AfxGetGrayBitmap(bitmap, &variant, menu_color);
            source = &variant;
        } else if (draw->itemState & ODS_CHECKED) {
            AfxGetDitheredBitmap(bitmap, &variant, menu_color, RGB(255, 255, 255));
            source = &variant;
        }
        const HDC memory = CreateCompatibleDC(NULL);
        if (memory) {
            const HGDIOBJ previous = SelectObject(memory, source->handle);
            InflateRect(&image, -1, -1);
            BitBlt(dc->handle, image.left, image.top, image.right, image.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, previous);
            DeleteDC(memory);
        }
        MfcBitmapDestruct(&variant);
    }
    dc->vtable->restore_dc(dc, saved);
    MfcStringDestroy(&text);
}

// ---- CFrameWnd::OnChevronPushed：把 ReBar 頻帶中被截掉的工具列按鈕列成彈出選單 ----

static BOOL chevron_class_is(HWND window, const WCHAR *expected) {
    WCHAR name[32];
    const int capacity = lstrlenW(expected) + 1;
    if (capacity > (int)(sizeof(name) / sizeof(name[0])))
        return FALSE;
    name[0] = 0;
    GetClassNameW(window, name, capacity);
    return lstrcmpW(name, expected) == 0;
}

BOOL __attribute__((thiscall)) MfcFrameWindowOnChevronPushed(MfcFrameWindow *frame, UINT id, NMHDR *header,
                                                            LRESULT *result) {
    (void)id;
    const NMREBARCHEVRON *chevron = (const NMREBARCHEVRON *)header;
    MfcWindow *rebar_window = MfcWindowFromHandlePermanent(header->hwndFrom);
    if (!chevron_class_is(header->hwndFrom, REBARCLASSNAMEW) || !rebar_window ||
        !MfcObjectIsKindOf(rebar_window, &mfc_class_CReBar))
        return FALSE;
    MfcFrameWindow *rebar_frame = MfcWindowGetParentFrame(rebar_window);
    if (rebar_frame && rebar_frame != frame)
        return FALSE;
    MfcReBar *rebar = (MfcReBar *)rebar_window;

    MfcChevronMenu menu;
    MfcChevronMenuConstruct(&menu);
    MfcWindowedDC client;
    MfcClientDCConstruct(&client, &frame->window);
    REBARBANDINFOW band_info;
    mfc_zero(&band_info, sizeof(band_info));
    band_info.cbSize = rebar->band_info_size;
    band_info.fMask = RBBIM_CHILD;
    SendMessageW(rebar_window->handle, RB_GETBANDINFOW, chevron->uBand, (LPARAM)&band_info);
    RECT band = {0, 0, 0, 0};
    SendMessageW(rebar_window->handle, RB_GETRECT, chevron->uBand, (LPARAM)&band);
    MfcWindow *toolbar_window = MfcWindowFromHandlePermanent(band_info.hwndChild);
    BOOL handled = FALSE;
    if (chevron_class_is(band_info.hwndChild, TOOLBARCLASSNAMEW) && toolbar_window &&
        MfcObjectIsKindOf(toolbar_window, &mfc_class_CToolBar)) {
        MfcToolBar *toolbar = (MfcToolBar *)toolbar_window;
        // 頻帶的可見部分止於 chevron 按鈕左緣；找出第一個不再與可見部分相交的按鈕。
        band.right = chevron->rc.left;
        MfcWindowClientToScreenRect(rebar_window, &band);
        MfcWindowScreenToClientRect(toolbar_window, &band);
        const UINT count = (UINT)SendMessageW(toolbar_window->handle, TB_BUTTONCOUNT, 0, 0);
        UINT start = count;
        do {
            RECT item = {0, 0, 0, 0}, overlap;
            --start;
            SendMessageW(toolbar_window->handle, TB_GETITEMRECT, start, (LPARAM)&item);
            if (IntersectRect(&overlap, &band, &item))
                break;
        } while ((int)start > 0);

        MENUITEMINFOW entry;
        mfc_zero(&entry, sizeof(entry));
        entry.cbSize = sizeof(entry);
        MfcImageList *images = MfcImageListFromHandle(
            (HIMAGELIST)SendMessageW(toolbar_window->handle, TB_GETIMAGELIST, 0, 0));
        const UINT capacity = count - start;
        MfcGdiObject **bitmaps = MfcOperatorNew((size_t)capacity * sizeof(*bitmaps) + sizeof(*bitmaps));
        mfc_zero(bitmaps, (size_t)capacity * sizeof(*bitmaps));
        MfcMenuAttach(&menu.menu, CreatePopupMenu());
        const HDC memory = CreateCompatibleDC(client.dc.handle);
        MfcString resource, tip;
        MfcStringInit(&resource);
        MfcStringInit(&tip);
        UINT items = 0;
        for (UINT index = start; index < count; ++index) {
            UINT command, style;
            int image;
            MfcToolBarGetButtonInfo(toolbar, (int)index, &command, &style, &image);
            if (style & TBSTYLE_SEP) {
                if (!items)
                    continue;
                entry.fMask = MIIM_FTYPE;
                entry.fType = MFT_SEPARATOR;
            } else {
                entry.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_DATA | MIIM_ID;
                const HINSTANCE instance = AfxFindStringResourceHandle(command);
                if (instance && MfcStringLoadStringInstanceW(&resource, instance, command))
                    AfxExtractSubString(&tip, resource.characters, 1, '\n');
                else
                    string_empty(&tip, string_wide);
                MfcGdiObject *bitmap = MfcOperatorNew(sizeof(*bitmap));
                if (bitmap) {
                    bitmap->vtable = bitmap_vtable;
                    bitmap->handle = NULL;
                }
                if (items < capacity)
                    bitmaps[items] = bitmap;
                IMAGEINFO info;
                if (images && ImageList_GetImageInfo(images->handle, image, &info)) {
                    RECT bounds = info.rcImage;
                    OffsetRect(&bounds, -bounds.left, -bounds.top);
                    MfcGdiObjectAttach(bitmap, CreateCompatibleBitmap(client.dc.handle, bounds.right, bounds.bottom));
                    const HGDIOBJ previous = SelectObject(memory, bitmap ? bitmap->handle : NULL);
                    if (!memory)
                        AfxThrowInvalidArgException();
                    SetBkColor(memory, GetSysColor(COLOR_MENU));
                    ExtTextOutW(memory, 0, 0, ETO_OPAQUE, &bounds, NULL, 0, NULL);
                    ImageList_Draw(images->handle, image, memory, 0, 0, ILD_TRANSPARENT);
                    SelectObject(memory, previous);
                    entry.dwItemData = (ULONG_PTR)bitmap;
                } else {
                    entry.dwItemData = 0;
                }
                ++items;
                entry.dwTypeData = tip.characters;
                entry.wID = command;
                entry.fType = MFT_OWNERDRAW;
            }
            InsertMenuItemW(menu.menu.handle, index, TRUE, &entry);
        }
        RECT anchor = chevron->rc;
        MfcWindowClientToScreenRect(rebar_window, &anchor);
        MfcMenuTrackPopupMenu(&menu.menu, 0, anchor.left, anchor.bottom, &frame->window, NULL);
        *result = 0;
        for (UINT index = 0; index < items && index < capacity; ++index) {
            MfcGdiObject *bitmap = bitmaps[index];
            if (bitmap)
                bitmap_destroy(bitmap, 1);
        }
        MfcOperatorDelete(bitmaps);
        if (memory)
            DeleteDC(memory);
        MfcStringDestroy(&tip);
        MfcStringDestroy(&resource);
        handled = TRUE;
    }
    MfcWindowedDCDestruct(&client);
    MfcChevronMenuDestruct(&menu);
    return handled;
}
