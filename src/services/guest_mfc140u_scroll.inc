typedef struct MfcRegion {
    const void *vtable;
    HRGN handle;
} MfcRegion;

_Static_assert(sizeof(MfcRegion) == 8 && offsetof(MfcRegion, handle) == 4, "x86 CRgn");

MfcWindow *__attribute__((thiscall)) MfcWindowGetScrollBarControl(const MfcWindow *window, int bar) {
    // CWnd 基底沒有獨立的捲軸。衍生類別可在同一個虛擬欄位提供控制項。
    (void)window;
    (void)bar;
    return NULL;
}

static MfcWindow *scrollbar_control(const MfcWindow *window, int bar) {
    return window->vtable && window->vtable->get_scrollbar_control
        ? window->vtable->get_scrollbar_control(window, bar) : NULL;
}

static HWND scrollbar_handle(const MfcWindow *window, int *bar) {
    MfcWindow *control = scrollbar_control(window, *bar);
    if (!control)
        return window->handle;
    *bar = SB_CTL;
    return control->handle;
}

BOOL __attribute__((thiscall)) MfcWindowEnable(MfcWindow *window, BOOL enable) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->enable(site, enable) : EnableWindow(window->handle, enable);
}

static void enable_scrollbar(MfcWindow *window, int bar, BOOL enable) {
    MfcWindow *control = scrollbar_control(window, bar);
    if (control)
        MfcWindowEnable(control, enable);
    else
        ShowScrollBar(window->handle, bar, enable);
}

void __attribute__((thiscall)) MfcWindowEnableScrollBarControl(MfcWindow *window, int bar, BOOL enable) {
    if (bar == SB_BOTH) {
        enable_scrollbar(window, SB_HORZ, enable);
        bar = SB_VERT;
    }
    enable_scrollbar(window, bar, enable);
}

BOOL __attribute__((thiscall)) MfcWindowGetScrollInfo(MfcWindow *window, int bar, SCROLLINFO *info, UINT mask) {
    const HWND handle = bar == SB_CTL ? window->handle : scrollbar_handle(window, &bar);
    info->cbSize = sizeof(*info);
    info->fMask = mask;
    return GetScrollInfo(handle, bar, info);
}

BOOL __attribute__((thiscall)) MfcWindowSetScrollInfo(MfcWindow *window, int bar, SCROLLINFO *info, BOOL redraw) {
    const HWND handle = bar == SB_CTL ? window->handle : scrollbar_handle(window, &bar);
    info->cbSize = sizeof(*info);
    // 這個 MFC 成員回報呼叫已送出，位置另由 GetScrollPos 查詢。
    SetScrollInfo(handle, bar, info, redraw);
    return TRUE;
}

int __attribute__((thiscall)) MfcWindowGetScrollPos(const MfcWindow *window, int bar) {
    const HWND handle = scrollbar_handle(window, &bar);
    return GetScrollPos(handle, bar);
}

int __attribute__((thiscall)) MfcWindowSetScrollPos(MfcWindow *window, int bar, int position, BOOL redraw) {
    const HWND handle = scrollbar_handle(window, &bar);
    return SetScrollPos(handle, bar, position, redraw);
}

void __attribute__((thiscall)) MfcWindowGetScrollRange(const MfcWindow *window, int bar, int *low, int *high) {
    const HWND handle = scrollbar_handle(window, &bar);
    GetScrollRange(handle, bar, low, high);
}

void __attribute__((thiscall)) MfcWindowSetScrollRange(MfcWindow *window, int bar, int low, int high, BOOL redraw) {
    const HWND handle = scrollbar_handle(window, &bar);
    SetScrollRange(handle, bar, low, high, redraw);
}

int __attribute__((thiscall)) MfcWindowGetScrollLimit(MfcWindow *window, int bar) {
    int low = 0, high = 0;
    SCROLLINFO page = {0};
    MfcWindowGetScrollRange(window, bar, &low, &high);
    if (MfcWindowGetScrollInfo(window, bar, &page, SIF_PAGE) && page.nPage > 1)
        return (int)((UINT)high - (page.nPage - 1));
    return high;
}

DWORD __attribute__((thiscall)) MfcWindowGetExStyle(const MfcWindow *window) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->get_ex_style(site) : (DWORD)GetWindowLongW(window->handle, GWL_EXSTYLE);
}

static void mfc_map_client_rect(const MfcWindow *window, RECT *rect, BOOL (WINAPI *map)(HWND, LPPOINT)) {
    POINT first = {rect->left, rect->top}, last = {rect->right, rect->bottom};
    map(window->handle, &first);
    map(window->handle, &last);
    const BOOL mirrored = (MfcWindowGetExStyle(window) & WS_EX_LAYOUTRTL) != 0;
    *rect = (RECT){mirrored ? last.x : first.x, first.y, mirrored ? first.x : last.x, last.y};
}

void __attribute__((thiscall)) MfcWindowScreenToClientRect(const MfcWindow *window, RECT *rect) {
    mfc_map_client_rect(window, rect, ScreenToClient);
}

static void scroll_contained_controls(MfcWindow *window, int dx, int dy) {
    MfcControlContainer *container = window->control_container;
    if (container)
        container->vtable->scroll_children(container, dx, dy);
}

void __attribute__((thiscall)) MfcWindowScroll(MfcWindow *window, int dx, int dy, const RECT *scroll, const RECT *clip) {
    const HWND handle = window->handle;
    if (scroll || clip || IsWindowVisible(handle)) {
        ScrollWindow(handle, dx, dy, scroll, clip);
    } else {
        // 隱藏視窗沒有可捲動的像素，仍須移動所有直接子視窗。
        for (HWND child = GetWindow(handle, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            RECT bounds;
            if (GetWindowRect(child, &bounds)) {
                MfcWindowScreenToClientRect(window, &bounds);
                SetWindowPos(child, NULL, (int)((UINT)bounds.left + dx), (int)((UINT)bounds.top + dy),
                             0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    if (!scroll)
        scroll_contained_controls(window, dx, dy);
}

int __attribute__((thiscall)) MfcWindowScrollEx(MfcWindow *window, int dx, int dy, const RECT *scroll,
                                               const RECT *clip, MfcRegion *region, RECT *update, UINT flags) {
    const int result = ScrollWindowEx(window->handle, dx, dy, scroll, clip,
                                      region ? region->handle : NULL, update, flags);
    if (flags & SW_SCROLLCHILDREN)
        scroll_contained_controls(window, dx, dy);
    return result;
}

BOOL __attribute__((thiscall)) MfcWindowSetPosition(MfcWindow *window, const MfcWindow *after,
                                                   int x, int y, int width, int height, UINT flags) {
    MfcControlSite *site = window->control_site;
    if (site)
        return site->vtable->set_position(site, after, x, y, width, height, flags);
    return SetWindowPos(window->handle, after ? after->handle : NULL, x, y, width, height, flags);
}

WNDPROC *__attribute__((thiscall)) MfcWindowGetSuperProcSlot(MfcWindow *window) {
    return &window->super;
}

LRESULT __attribute__((thiscall)) MfcWindowDefWindowProc(MfcWindow *window, UINT message, WPARAM wparam, LPARAM lparam) {
    WNDPROC proc = window->super;
    if (!proc) {
        WNDPROC *slot = window->vtable && window->vtable->super_proc_slot
            ? window->vtable->super_proc_slot(window) : MfcWindowGetSuperProcSlot(window);
        if (slot)
            proc = *slot;
    }
    return proc ? CallWindowProcW(proc, window->handle, message, wparam, lparam)
                : DefWindowProcW(window->handle, message, wparam, lparam);
}

LRESULT __attribute__((thiscall)) MfcWindowDefault(MfcWindow *window) {
    const MSG *last = &AfxGetThreadState()->last_sent_message;
    const MfcDefaultWindowProc proc = window->vtable && window->vtable->default_proc
        ? window->vtable->default_proc : MfcWindowDefWindowProc;
    return proc(window, last->message, last->wParam, last->lParam);
}

BOOL __attribute__((thiscall)) MfcWindowSendChildNotifyLastMsg(MfcWindow *window, LRESULT *result) {
    const MSG *last = &AfxGetThreadState()->last_sent_message;
    const MfcChildNotify notify = window->vtable ? window->vtable->child_notify : NULL;
    return notify ? notify(window, last->message, last->wParam, last->lParam, result) : FALSE;
}

void __attribute__((thiscall)) MfcWindowOnScroll(MfcWindow *window, UINT code, UINT position, MfcWindow *control) {
    (void)code;
    (void)position;
    if (!control || !MfcWindowSendChildNotifyLastMsg(control, NULL))
        MfcWindowDefault(window);
}
