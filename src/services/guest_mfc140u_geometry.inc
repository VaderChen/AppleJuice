DWORD __attribute__((thiscall)) MfcWindowGetStyle(const MfcWindow *window) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->get_style(site) : (DWORD)GetWindowLongW(window->handle, GWL_STYLE);
}

void __attribute__((thiscall)) MfcWindowCalcWindowRect(MfcWindow *window, RECT *rect, UINT mode) {
    DWORD extended = MfcWindowGetExStyle(window);
    if (!mode)
        extended &= ~WS_EX_CLIENTEDGE;
    AdjustWindowRectEx(rect, MfcWindowGetStyle(window), FALSE, extended);
}

void __attribute__((thiscall)) MfcWindowClientToScreenRect(const MfcWindow *window, RECT *rect) {
    mfc_map_client_rect(window, rect, ClientToScreen);
}

static BOOL modify_window_style(HWND window, int index, DWORD remove, DWORD add, UINT flags) {
    const DWORD current = (DWORD)GetWindowLongW(window, index);
    const DWORD updated = (current & ~remove) | add;
    if (updated == current)
        return FALSE;
    SetWindowLongW(window, index, (LONG)updated);
    if (flags)
        SetWindowPos(window, NULL, 0, 0, 0, 0, flags | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return TRUE;
}

BOOL WINAPI MfcWindowModifyStyleHandle(HWND window, DWORD remove, DWORD add, UINT flags) {
    return modify_window_style(window, GWL_STYLE, remove, add, flags);
}

BOOL WINAPI MfcWindowModifyExStyleHandle(HWND window, DWORD remove, DWORD add, UINT flags) {
    return modify_window_style(window, GWL_EXSTYLE, remove, add, flags);
}

BOOL __attribute__((thiscall)) MfcWindowModifyStyle(MfcWindow *window, DWORD remove, DWORD add, UINT flags) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->modify_style(site, remove, add, flags)
                : MfcWindowModifyStyleHandle(window->handle, remove, add, flags);
}

BOOL __attribute__((thiscall)) MfcWindowModifyExStyle(MfcWindow *window, DWORD remove, DWORD add, UINT flags) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->modify_ex_style(site, remove, add, flags)
                : MfcWindowModifyExStyleHandle(window->handle, remove, add, flags);
}

void __attribute__((thiscall)) MfcWindowMove(MfcWindow *window, int x, int y, int width, int height, BOOL repaint) {
    MfcControlSite *site = window->control_site;
    if (site)
        site->vtable->move(site, x, y, width, height);
    else
        MoveWindow(window->handle, x, y, width, height, repaint);
}

BOOL __attribute__((thiscall)) MfcWindowShow(MfcWindow *window, int command) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->show(site, command) : ShowWindow(window->handle, command);
}

_Static_assert(sizeof(WINDOWPLACEMENT) == 44, "x86 WINDOWPLACEMENT");

BOOL __attribute__((thiscall)) MfcWindowGetPlacement(const MfcWindow *window, WINDOWPLACEMENT *placement) {
    placement->length = sizeof(*placement);
    return GetWindowPlacement(window->handle, placement);
}

BOOL __attribute__((thiscall)) MfcWindowSetPlacement(MfcWindow *window, WINDOWPLACEMENT *placement) {
    placement->length = sizeof(*placement);
    return SetWindowPlacement(window->handle, placement);
}

int __attribute__((thiscall)) MfcWindowGetDialogId(const MfcWindow *window) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->get_id(site) : GetDlgCtrlID(window->handle);
}

int __attribute__((thiscall)) MfcWindowSetDialogId(MfcWindow *window, int id) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->set_id(site, id) : SetWindowLongW(window->handle, GWL_ID, id);
}

MfcWindow *__attribute__((thiscall)) MfcWindowGetDialogItem(const MfcWindow *window, int id) {
    MfcControlContainer *container = window->control_container;
    return container ? container->vtable->get_dialog_item(container, id)
                     : MfcWindowFromHandle(GetDlgItem(window->handle, id));
}

void __attribute__((thiscall)) MfcWindowGetDialogItemHandle(const MfcWindow *window, int id, HWND *result) {
    MfcControlContainer *container = window->control_container;
    if (container)
        container->vtable->get_dialog_item_handle(container, id, result);
    else
        *result = GetDlgItem(window->handle, id);
}

MfcWindow *WINAPI MfcWindowGetDescendant(HWND parent, int id, BOOL permanent_only) {
    const HWND direct = GetDlgItem(parent, id);
    if (direct) {
        if (GetTopWindow(direct)) {
            MfcWindow *nested = MfcWindowGetDescendant(direct, id, permanent_only);
            if (nested)
                return nested;
        }
        MfcWindow *window = permanent_only ? MfcWindowFromHandlePermanent(direct) : MfcWindowFromHandle(direct);
        if (window)
            return window;
    }
    for (HWND child = GetTopWindow(parent); child; child = GetWindow(child, GW_HWNDNEXT)) {
        MfcWindow *window = MfcWindowGetDescendant(child, id, permanent_only);
        if (window)
            return window;
    }
    return NULL;
}

MfcWindow *__attribute__((thiscall)) MfcWindowGetParentOwner(const MfcWindow *window) {
    HWND handle = window ? window->handle : NULL;
    while (handle && (GetWindowLongW(handle, GWL_STYLE) & WS_CHILD)) {
        const HWND parent = GetParent(handle);
        if (!parent)
            break;
        handle = parent;
    }
    return MfcWindowFromHandle(handle);
}

MfcWindow *__attribute__((thiscall)) MfcWindowGetTopLevelOwner(const MfcWindow *window) {
    HWND handle = window ? window->handle : NULL;
    for (HWND owner; handle && (owner = GetWindow(handle, GW_OWNER));)
        handle = owner;
    return MfcWindowFromHandle(handle);
}

HWND WINAPI MfcGetParentOwner(HWND handle) {
    MfcWindow *window = MfcWindowFromHandlePermanent(handle);
    if (window)
        return window->owner ? window->owner : GetParent(handle);
    return GetWindowLongW(handle, GWL_STYLE) & WS_CHILD ? GetParent(handle) : GetWindow(handle, GW_OWNER);
}

MfcWindow *__attribute__((thiscall)) MfcWindowGetTopLevelParent(const MfcWindow *window) {
    HWND handle = window ? window->handle : NULL;
    for (HWND parent; handle && (parent = MfcGetParentOwner(handle)) && parent != handle;)
        handle = parent;
    return MfcWindowFromHandle(handle);
}

BOOL __attribute__((thiscall)) MfcWindowIsEnabled(const MfcWindow *window) {
    MfcControlSite *site = window->control_site;
    return site ? site->vtable->is_enabled(site) : IsWindowEnabled(window->handle);
}

BOOL __attribute__((thiscall)) MfcWindowIsFrame(const MfcWindow *window) {
    // 只有 CFrameWnd 階層覆寫這個類別判別方法。
    (void)window;
    return FALSE;
}

BOOL __attribute__((thiscall)) MfcFrameIsFrame(const MfcWindow *window) {
    (void)window;
    return TRUE;
}

static BOOL is_frame_window(const MfcWindow *window) {
    return window->vtable && window->vtable->is_frame && window->vtable->is_frame(window);
}

MfcFrameWindow *__attribute__((thiscall)) MfcWindowGetParentFrame(const MfcWindow *window) {
    for (HWND handle = window ? window->handle : NULL; handle && (handle = GetParent(handle));) {
        const MfcWindow *parent = MfcWindowFromHandle(handle);
        if (is_frame_window(parent))
            return (MfcFrameWindow *)parent;
    }
    return NULL;
}

MfcFrameWindow *__attribute__((thiscall)) MfcWindowGetTopLevelFrame(const MfcWindow *window) {
    if (!window || !window->handle)
        return NULL;
    MfcFrameWindow *frame = is_frame_window(window) ? (MfcFrameWindow *)window : MfcWindowGetParentFrame(window);
    if (frame) {
        for (MfcFrameWindow *parent; (parent = MfcWindowGetParentFrame(&frame->window));)
            frame = parent;
    }
    return frame;
}

static UINT frame_tracking_id(MfcFrameWindow *frame) {
    const MfcFrameWindowVtable *table = (const MfcFrameWindowVtable *)frame->window.vtable;
    return table && table->get_tracking_id ? table->get_tracking_id(frame) : frame->tracking_id;
}

BOOL __attribute__((thiscall)) MfcFrameIsTracking(MfcFrameWindow *frame) {
    enum { idle_message = 0xe001, help_mode_message = 0xe002 };
    const UINT tracking = frame_tracking_id(frame);
    return tracking && tracking != idle_message && tracking != help_mode_message;
}

UINT __attribute__((thiscall)) MfcMdiChildGetTrackingId(MfcFrameWindow *frame) {
    MfcFrameWindow *parent = MfcWindowGetParentFrame(&frame->window);
    return parent && MfcFrameIsTracking(parent) ? frame_tracking_id(parent) : frame->tracking_id;
}

static int center_position(int low, int high, int first, int last, int size) {
    int64_t position = ((int64_t)first + last) / 2 - size / 2;
    if (position + size > high)
        position = (int64_t)high - size;
    return position < low ? low : (int)position;
}

void __attribute__((thiscall)) MfcWindowCenter(MfcWindow *window, const MfcWindow *relative) {
    const HWND handle = window->handle;
    const BOOL child = (MfcWindowGetStyle(window) & WS_CHILD) != 0;
    HWND center = relative ? relative->handle : child ? GetParent(handle) : GetWindow(handle, GW_OWNER);
    if (!relative && center) {
        const HWND requested = (HWND)SendMessageW(center, 0x036b, 0, 0); // WM_QUERYCENTERWND
        if (requested)
            center = requested;
    }
    RECT outer = {0}, bounds = {0}, target = {0};
    GetWindowRect(handle, &outer);
    if (child) {
        const HWND parent = GetParent(handle);
        GetClientRect(parent, &bounds);
        GetClientRect(center, &target);
        MapWindowPoints(center, parent, (POINT *)&target, 2);
    } else {
        MONITORINFO monitor = {.cbSize = sizeof(monitor)};
        const DWORD style = center ? (DWORD)GetWindowLongW(center, GWL_STYLE) : 0;
        if ((style & (WS_VISIBLE | WS_MINIMIZE)) == WS_VISIBLE) {
            GetWindowRect(center, &target);
            GetMonitorInfoW(MonitorFromWindow(center, MONITOR_DEFAULTTONEAREST), &monitor);
        } else {
            if (!center) {
                MfcWinThread *thread = AfxGetThread();
                MfcWindow *main_window = thread && thread->vtable && thread->vtable->get_main_window
                    ? thread->vtable->get_main_window(thread) : thread ? thread->main_window : NULL;
                center = main_window ? main_window->handle : NULL;
            }
            GetMonitorInfoW(MonitorFromWindow(center, MONITOR_DEFAULTTOPRIMARY), &monitor);
            target = monitor.rcWork;
        }
        bounds = monitor.rcWork;
    }
    const int x = center_position(bounds.left, bounds.right, target.left, target.right, outer.right - outer.left);
    const int y = center_position(bounds.top, bounds.bottom, target.top, target.bottom, outer.bottom - outer.top);
    MfcWindowSetPosition(window, NULL, x, y, -1, -1, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

typedef struct MfcSizeParent {
    HDWP positions;
    RECT remaining;
    SIZE total;
    BOOL stretch;
} MfcSizeParent;

_Static_assert(sizeof(MfcSizeParent) == 32 && offsetof(MfcSizeParent, total) == 20, "x86 AFX_SIZEPARENTPARAMS");

void WINAPI MfcRepositionWindow(MfcSizeParent *layout, HWND window, const RECT *rect) {
    if (layout && !layout->positions)
        return;
    const HWND parent = GetParent(window);
    RECT existing = {0};
    GetWindowRect(window, &existing);
    POINT first = {existing.left, existing.top}, last = {existing.right, existing.bottom};
    ScreenToClient(parent, &first);
    ScreenToClient(parent, &last);
    if (first.x == rect->left && first.y == rect->top && last.x == rect->right && last.y == rect->bottom)
        return;
    const int width = rect->right - rect->left, height = rect->bottom - rect->top;
    const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (layout)
        layout->positions = DeferWindowPos(layout->positions, window, NULL, rect->left, rect->top, width, height, flags);
    else
        SetWindowPos(window, NULL, rect->left, rect->top, width, height, flags);
}

void __attribute__((thiscall)) MfcWindowRepositionBars(MfcWindow *window, UINT first, UINT last, UINT leftover_id,
                                                      UINT flags, RECT *parameter, const RECT *client, BOOL stretch) {
    enum { repos_query = 1, repos_extra = 2, skip_leftover = 0x8000, wm_size_parent = 0x0361 };
    const UINT mode = flags & ~skip_leftover;
    MfcSizeParent layout = {.stretch = stretch};
    if (client)
        layout.remaining = *client;
    else
        GetClientRect(window->handle, &layout.remaining);
    if (mode != repos_query)
        layout.positions = BeginDeferWindowPos(8);

    HWND leftover = NULL;
    for (HWND child = GetTopWindow(window->handle); child; child = GetWindow(child, GW_HWNDNEXT)) {
        const UINT id = (UINT)GetDlgCtrlID(child);
        if (id == leftover_id)
            leftover = child;
        else if (id >= first && id <= last && MfcWindowFromHandlePermanent(child))
            SendMessageW(child, wm_size_parent, 0, (LPARAM)&layout);
    }
    if (mode == repos_query) {
        *parameter = stretch ? layout.remaining : (RECT){0, 0, layout.total.cx, layout.total.cy};
        return;
    }
    if (leftover_id && leftover) {
        MfcWindow *child = MfcWindowFromHandle(leftover);
        if (mode == repos_extra) {
            layout.remaining.left += parameter->left;
            layout.remaining.top += parameter->top;
            layout.remaining.right -= parameter->right;
            layout.remaining.bottom -= parameter->bottom;
        }
        if (!(flags & skip_leftover)) {
            if (child->vtable && child->vtable->calc_window_rect)
                child->vtable->calc_window_rect(child, &layout.remaining, 0);
            else
                MfcWindowCalcWindowRect(child, &layout.remaining, 0);
            MfcRepositionWindow(&layout, leftover, &layout.remaining);
        }
    }
    if (layout.positions)
        EndDeferWindowPos(layout.positions);
}

static HWND mfc_tool_child(HWND parent, POINT point) {
    HWND hit = RealChildWindowFromPoint(parent, point);
    if (hit)
        return hit == parent ? NULL : hit;

    ClientToScreen(parent, &point);
    for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (GetDlgCtrlID(child) == 65535 || !(GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE))
            continue;
        RECT bounds;
        if (GetWindowRect(child, &bounds) && PtInRect(&bounds, point))
            hit = child;
    }
    return hit;
}

_Static_assert(offsetof(TOOLINFOW, lParam) + sizeof(LPARAM) == 44, "x86 TOOLINFO V2");

int __attribute__((thiscall)) MfcWindowOnToolHitTest(const MfcWindow *window, POINT point, TOOLINFOW *info) {
    const HWND hit = mfc_tool_child(window->handle, point);
    if (!hit)
        return -1;

    const int id = GetDlgCtrlID(hit);
    if (info && info->cbSize >= offsetof(TOOLINFOW, lParam) + sizeof(LPARAM)) {
        info->uFlags |= TTF_IDISHWND;
        info->hwnd = window->handle;
        info->uId = (UINT_PTR)hit;
        info->lpszText = LPSTR_TEXTCALLBACKW;
        if (!(SendMessageW(hit, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON))
            info->uFlags |= TTF_CENTERTIP | 0x80000000U;
    }
    return id;
}
