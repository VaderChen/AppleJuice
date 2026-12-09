
struct MfcWindowCreation {
    MfcWindowCreation *previous;
    MfcWindow *window;
    HWND attached;
    BOOL released;
};

static WNDPROC *window_super_slot(MfcWindow *window) {
    return window->vtable && window->vtable->super_proc_slot
        ? window->vtable->super_proc_slot(window) : &window->super;
}

WNDPROC WINAPI MfcAfxGetWindowProc(void) {
    const WNDPROC proc = AfxGetModuleState()->window_procedure;
    return proc ? proc : MfcAfxWindowProc;
}

void __attribute__((thiscall)) MfcWindowDefaultLifecycle(MfcWindow *window) { (void)window; }

static void post_nc_destroy(MfcWindow *window) {
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    for (MfcWindowCreation *creation = storage->creating; creation; creation = creation->previous) {
        if (creation->window == window) {
            creation->released = TRUE;
            break;
        }
    }
    if (window->vtable && window->vtable->post_nc_destroy)
        window->vtable->post_nc_destroy(window);
}

static void finish_window_destruction(MfcWindow *window) {
    const HWND handle = window->handle;
    MfcWinThread *thread = AfxGetThread();
    if (thread) {
        if (thread->main_window == window)
            thread->main_window = NULL;
        if (thread->active_window == window)
            thread->active_window = NULL;
    }
    MfcWindowBinding *binding = window_binding(handle, TRUE);
    WNDPROC *slot = window_super_slot(window);
    if (binding && binding->window == window && binding->procedure && slot && *slot &&
        (WNDPROC)GetWindowLongPtrW(handle, GWLP_WNDPROC) == binding->procedure)
        SetWindowLongPtrW(handle, GWLP_WNDPROC, (LONG_PTR)*slot);
    MfcWindowDetach(window);
    if (slot)
        *slot = NULL;
    window->super = NULL;
    window_disconnect_accessible_proxy(window);
    if (window->standard_accessible) {
        IAccessible *accessible = window->standard_accessible;
        window->standard_accessible = NULL;
        accessible->lpVtbl->Release(accessible);
    }
    post_nc_destroy(window);
}

LRESULT __attribute__((thiscall)) MfcWindowWindowProc(MfcWindow *, UINT, WPARAM, LPARAM);
BOOL WINAPI AfxOleCanExitApp(void);

// CWnd::OnNcDestroy：清除主視窗／作用視窗、拖放目標、控制項容器與工具提示，
// 呼叫預設程序後還原超類別程序、解除對應並呼叫 PostNcDestroy。
void __attribute__((thiscall)) MfcWindowOnNcDestroy(MfcWindow *window) {
    MfcWinThread *thread = AfxGetThread();
    if (thread) {
        if (thread->main_window == window) {
            if (!AfxGetModuleState()->dll && (thread != (MfcWinThread *)AfxGetModuleState()->application || AfxOleCanExitApp()))
                AfxPostQuitMessage(0);
            thread->main_window = NULL;
        }
        if (thread->active_window == window)
            thread->active_window = NULL;
    }
    if (window->drop_target) {
        void *target = window->drop_target;
        ((void (__attribute__((thiscall)) *)(void *))(*(void *const *const *)target)[22])(target);
        window->drop_target = NULL;
    }
    if (window->control_container) {
        void *container = window->control_container;
        ((void *(__attribute__((thiscall)) *)(void *, UINT))(*(void *const *const *)container)[1])(container, 1);
        window->control_container = NULL;
    }
    if (window->flags & MFC_WF_TOOLTIPS) {
        MfcWindow *tip = AfxGetModuleThreadState()->tool_tip;
        if (tip && tip->handle) {
            TOOLINFOW info = {.cbSize = TTTOOLINFOW_V2_SIZE, .uFlags = TTF_IDISHWND, .hwnd = window->handle,
                              .uId = (UINT_PTR)window->handle};
            SendMessageW(tip->handle, TTM_DELTOOLW, 0, (LPARAM)&info);
        }
    }
    const HWND handle = window->handle;
    const LONG_PTR procedure = GetWindowLongPtrW(handle, GWLP_WNDPROC);
    MfcWindowDefault(window);
    if (GetWindowLongPtrW(handle, GWLP_WNDPROC) == procedure) {
        WNDPROC *slot = window_super_slot(window);
        if (slot && *slot)
            SetWindowLongPtrW(handle, GWLP_WNDPROC, (LONG_PTR)*slot);
    }
    MfcWindowDetach(window);
    post_nc_destroy(window);
}

typedef struct MfcWindowCall {
    MfcWindow *window;
    UINT message;
    WPARAM wparam;
    LPARAM lparam;
    LRESULT result;
} MfcWindowCall;

// _AfxPostInitDialog：原本隱藏、未移動且沒有啟用中擁有者的對話方塊自動置中。
static void post_init_dialog(MfcWindow *window, const RECT *old, DWORD old_style) {
    if (old_style & WS_VISIBLE || MfcWindowGetStyle(window) & (WS_VISIBLE | WS_CHILD))
        return;
    RECT now;
    GetWindowRect(window->handle, &now);
    if (old->left != now.left || old->top != now.top)
        return;
    MfcWindow *owner = MfcWindowFromHandle(GetWindow(window->handle, GW_OWNER));
    if (owner && MfcWindowIsEnabled(owner))
        return;
    const MfcWindowVtable *table = window->vtable;
    if (table && table->check_auto_center && !table->check_auto_center(window))
        return;
    MfcWindowCenter(window, NULL);
}

static void call_window_procedure(void *context) {
    MfcWindowCall *call = context;
    MfcWindow *window = call->window;
    MfcControlContainer *container = window->control_container;
    if (call->message == WM_DESTROY && container)
        container->vtable->on_ui_activate(container, NULL);
    RECT old = {0};
    DWORD style = 0;
    if (call->message == WM_INITDIALOG) {
        GetWindowRect(window->handle, &old);
        style = MfcWindowGetStyle(window);
    }
    const MfcDefaultWindowProc proc = window->vtable && window->vtable->window_proc
        ? window->vtable->window_proc : MfcWindowWindowProc;
    call->result = proc(window, call->message, call->wparam, call->lparam);
    if (call->message == WM_INITDIALOG)
        post_init_dialog(window, &old, style);
}

// AfxCallWndProc：保存巢狀的 m_lastSentMsg，攔截視窗程序擲出的 CException 交給 ProcessWndProcException。
LRESULT WINAPI MfcAfxCallWindowProc(MfcWindow *window, HWND handle, UINT message, WPARAM wparam, LPARAM lparam) {
    MfcThreadState *state = AfxGetThreadState();
    const MSG saved = state->last_sent_message;
    state->last_sent_message.hwnd = handle;
    state->last_sent_message.message = message;
    state->last_sent_message.wParam = wparam;
    state->last_sent_message.lParam = lparam;
    MfcWindowCall call = {window, message, wparam, lparam, 0};
    MfcException *exception = mfc_call_guarded(call_window_procedure, &call, NULL);
    if (exception) {
        call.result = AfxProcessWndProcException(exception, &state->last_sent_message);
        MfcExceptionDelete(exception);
    }
    // 衍生類別略過基底 WM_NCDESTROY 處理時，仍解除對應避免殘留已銷毀的控制代碼。
    if (message == WM_NCDESTROY && MfcWindowFromHandlePermanent(handle) == window)
        finish_window_destruction(window);
    state->last_sent_message = saved;
    return call.result;
}

LRESULT WINAPI MfcAfxWindowProc(HWND handle, UINT message, WPARAM wparam, LPARAM lparam) {
    MfcThreadStorage *storage = (MfcThreadStorage *)current_thread_state();
    for (MfcWindowBinding *binding = storage ? storage->windows : NULL; binding; binding = binding->next) {
        if (binding->handle == handle && binding->procedure) {
            MfcStateScope scope;
            MfcMaintainState(&scope, binding->module);
            const LRESULT result = MfcAfxCallWindowProc(binding->window, handle, message, wparam, lparam);
            MfcRestoreState(&scope);
            return result;
        }
    }
    MfcWindow *window = MfcWindowFromHandlePermanent(handle);
    return window ? MfcAfxCallWindowProc(window, handle, message, wparam, lparam)
                  : DefWindowProcW(handle, message, wparam, lparam);
}

BOOL __attribute__((thiscall)) MfcWindowSubclass(MfcWindow *window, HWND handle) {
    if (!MfcWindowAttach(window, handle))
        return FALSE;
    if (window->vtable && window->vtable->pre_subclass)
        window->vtable->pre_subclass(window);
    MfcWindowBinding *binding = window_binding(handle, TRUE);
    if (!binding || binding->window != window)
        return FALSE;
    WNDPROC *slot = window_super_slot(window);
    if (!slot) {
        MfcWindowDetach(window);
        return FALSE;
    }

    const WNDPROC proc = MfcAfxGetWindowProc();
    SetLastError(ERROR_SUCCESS);
    const WNDPROC before = (WNDPROC)SetWindowLongPtrW(handle, GWLP_WNDPROC, (LONG_PTR)proc);
    if (!before && GetLastError() != ERROR_SUCCESS) {
        MfcWindowDetach(window);
        return FALSE;
    }
    binding->procedure = proc;
    *slot = before == proc ? NULL : before;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcWindowSubclassItem(MfcWindow *window, UINT id, MfcWindow *parent) {
    return parent ? MfcWindowSubclass(window, GetDlgItem(parent->handle, id)) : FALSE;
}

HWND __attribute__((thiscall)) MfcWindowUnsubclass(MfcWindow *window) {
    const HWND handle = window->handle;
    MfcWindowBinding *binding = window_binding(handle, TRUE);
    WNDPROC *slot = window_super_slot(window);
    if (!binding || binding->window != window || !binding->procedure || !slot)
        return NULL;
    SetLastError(ERROR_SUCCESS);
    const WNDPROC before = (WNDPROC)SetWindowLongPtrW(handle, GWLP_WNDPROC, (LONG_PTR)(*slot ? *slot : DefWindowProcW));
    if (!before && GetLastError() != ERROR_SUCCESS)
        return NULL;
    *slot = NULL;
    window->super = NULL;
    return MfcWindowDetach(window);
}

static LRESULT CALLBACK window_creation_hook(int code, WPARAM wparam, LPARAM lparam) {
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MfcWindow *window = storage->state.creating_window;
    if (code == HCBT_CREATEWND && window) {
        storage->state.creating_window = NULL;
        if (!MfcWindowSubclass(window, (HWND)wparam))
            return 1;
        if (storage->creating && storage->creating->window == window)
            storage->creating->attached = (HWND)wparam;
    }
    return CallNextHookEx(storage->state.creation_hook, code, wparam, lparam);
}

void WINAPI MfcAfxHookWindowCreate(MfcWindow *window) {
    MfcThreadState *state = AfxGetThreadState();
    if (!state->creation_hook) {
        state->creation_hook = SetWindowsHookExW(WH_CBT, window_creation_hook, NULL, GetCurrentThreadId());
        if (!state->creation_hook)
            AfxThrowMemoryException();
    }
    state->creating_window = window;
}

BOOL WINAPI MfcAfxUnhookWindowCreate(void) {
    MfcThreadState *state = AfxGetThreadState();
    const BOOL matched = !state->creating_window;
    state->creating_window = NULL;
    return matched;
}

BOOL WINAPI AfxEndDeferRegisterClass(LONG classes);

BOOL __attribute__((thiscall)) MfcWindowPreCreate(MfcWindow *window, CREATESTRUCTW *create) {
    if (!create)
        AfxThrowInvalidArgException();
    if (!create->lpszClass) {
        // 預設子視窗類別 AfxWnd140u 由模組狀態延遲登錄（AFX_WND_REG）。
        AfxEndDeferRegisterClass(1);
        create->lpszClass = L"AfxWnd140u";
    }
    if (create->style & WS_CHILD && !create->hMenu)
        create->hMenu = (HMENU)window;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcWindowCreateEx(MfcWindow *window, DWORD ex_style, LPCWSTR cls, LPCWSTR name, DWORD style,
                                                 int x, int y, int width, int height, HWND parent, HMENU menu, void *param) {
    if (window->handle)
        return FALSE;
    CREATESTRUCTW create = {
        .lpCreateParams = param, .hInstance = AfxGetModuleState()->instance, .hMenu = menu, .hwndParent = parent,
        .cy = height, .cx = width, .y = y, .x = x, .style = (LONG)style, .lpszName = name, .lpszClass = cls,
        .dwExStyle = ex_style,
    };
    const MfcWindowVtable *table = window->vtable;
    if (!(table && table->pre_create ? table->pre_create : MfcWindowPreCreate)(window, &create)) {
        post_nc_destroy(window);
        return FALSE;
    }

    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MfcWindowCreation creation = {.previous = storage->creating, .window = window};
    MfcWindow *saved_window = storage->state.creating_window;
    MfcAfxHookWindowCreate(window);
    storage->creating = &creation;
    HWND handle = CreateWindowExW(create.dwExStyle, create.lpszClass, create.lpszName, (DWORD)create.style,
                                   create.x, create.y, create.cx, create.cy, create.hwndParent, create.hMenu,
                                   create.hInstance, create.lpCreateParams);
    const DWORD error = GetLastError();
    const BOOL matched = MfcAfxUnhookWindowCreate();
    storage->state.creating_window = saved_window;
    if (!handle && !creation.released) {
        if (creation.attached)
            finish_window_destruction(window);
        else
            post_nc_destroy(window);
    }
    storage->creating = creation.previous;
    SetLastError(error);
    return handle && matched;
}

// 矩形的寬或高；以無號相減保留環繞結果，使 CW_USEDEFAULT 預設矩形（0 − CW_USEDEFAULT）照樣得到 CW_USEDEFAULT。
static int rect_extent(LONG low, LONG high) { return (int)((UINT)high - (UINT)low); }

static BOOL create_window_rect(MfcWindow *window, DWORD ex_style, LPCWSTR cls, LPCWSTR name, DWORD style,
                               const RECT *rect, MfcWindow *parent, UINT id, void *param) {
    if (!rect)
        AfxThrowInvalidArgException();
    const MfcWindowVtable *table = window->vtable;
    const MfcWindowCreateExMethod create = table && table->create_ex ? table->create_ex : MfcWindowCreateEx;
    return create(window, ex_style, cls, name, style, rect->left, rect->top, rect_extent(rect->left, rect->right),
                  rect_extent(rect->top, rect->bottom), parent ? parent->handle : NULL, (HMENU)(UINT_PTR)id, param);
}

BOOL __attribute__((thiscall)) MfcWindowCreateRect(MfcWindow *window, DWORD ex_style, LPCWSTR cls, LPCWSTR name, DWORD style,
                                                   const RECT *rect, MfcWindow *parent, UINT id, void *param) {
    return create_window_rect(window, ex_style, cls, name, style, rect, parent, id, param);
}

BOOL __attribute__((thiscall)) MfcWindowCreate(MfcWindow *window, LPCWSTR cls, LPCWSTR name, DWORD style,
                                               const RECT *rect, MfcWindow *parent, UINT id, void *param) {
    return create_window_rect(window, 0, cls, name, style | WS_CHILD, rect, parent, id, param);
}

BOOL __attribute__((thiscall)) MfcWindowSetMenu(MfcWindow *window, const MfcMenu *menu) {
    return SetMenu(window->handle, menu ? menu->handle : NULL);
}

void __attribute__((thiscall)) MfcObjectDestroy(void *object) { (void)object; }

const MfcRuntimeClass *__attribute__((thiscall)) MfcWindowGetRuntimeClass(const MfcWindow *window) {
    (void)window;
    return &mfc_class_CWnd;
}

MfcWindow *__attribute__((thiscall)) MfcWindowInit(MfcWindow *window) {
    *window = (MfcWindow){.vtable = &default_window_vtable, .refs = 1, .module = AfxGetModuleState()};
    window_init_accessible_parts(window);
    return window;
}

void __attribute__((thiscall)) MfcWindowDestroy(MfcWindow *window) {
    // 基底解構期間只呼叫 CWnd 的視窗銷毀流程。
    window->vtable = &default_window_vtable;
    if (window->handle && MfcWindowFromHandlePermanent(window->handle) == window)
        MfcWindowDestroyWindow(window);
    window_disconnect_accessible_proxy(window);
    if (window->standard_accessible) {
        IAccessible *accessible = window->standard_accessible;
        window->standard_accessible = NULL;
        accessible->lpVtbl->Release(accessible);
    }
    // ~CWnd：釋放 OLE 控制項容器、解除站台連結，並刪除手勢資訊與動態版面配置。
    if (window->control_container) {
        void *container = window->control_container;
        window->control_container = NULL;
        ((void *(__attribute__((thiscall)) *)(void *, UINT))(*(void *const *const *)container)[1])(container, 1);
    }
    if (window->control_site && ((MfcControlSiteLinks *)window->control_site)->window == window)
        ((MfcControlSiteLinks *)window->control_site)->window = NULL;
    if (window->mfc_control_container) {
        void *container = window->mfc_control_container;
        window->mfc_control_container = NULL;
        ((void *(__attribute__((thiscall)) *)(void *, UINT))(*(void *const *const *)container)[1])(container, 1);
    }
    free(window->gesture_info);
    window->gesture_info = NULL;
    if (window->dynamic_layout) {
        void *layout = window->dynamic_layout;
        window->dynamic_layout = NULL;
        ((void *(__attribute__((thiscall)) *)(void *, UINT))(*(void *const *const *)layout)[1])(layout, 1);
    }
}

static MfcWindow *__attribute__((thiscall)) delete_window(MfcWindow *window, UINT flags) {
    MfcWindowDestroy(window);
    if (flags & 1)
        free(window);
    return window;
}

// default_window_vtable 定義於 guest_mfc140u_message_map.inc（需要訊息路由的全部成員）。
