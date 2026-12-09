#include "mfc140u_window_abi.h"

static MfcWinThread *active_message_thread(void) {
    return AfxGetThread();
}

MSG *WINAPI AfxGetCurrentMessage(void) {
    return &AfxGetThreadState()->pump_message;
}

BOOL __cdecl AfxInternalIsIdleMessage(MSG *message) {
    if (message->message == WM_MOUSEMOVE || message->message == WM_NCMOUSEMOVE) {
        MfcThreadState *state = AfxGetThreadState();
        if (message->message == state->last_motion_message &&
            message->pt.x == state->last_motion.x && message->pt.y == state->last_motion.y)
            return FALSE;
        state->last_motion_message = message->message;
        state->last_motion = message->pt;
    }
    return message->message != WM_PAINT && message->message != MFC_WM_SYSTIMER;
}

BOOL __attribute__((thiscall)) MfcThreadIsIdleMessage(MfcWinThread *thread, MSG *message) {
    (void)thread;
    return AfxInternalIsIdleMessage(message);
}

BOOL __cdecl AfxIsIdleMessage(MSG *message) {
    MfcWinThread *thread = active_message_thread();
    if (thread && thread->vtable && thread->vtable->is_idle)
        return thread->vtable->is_idle(thread, message);
    return AfxInternalIsIdleMessage(message);
}

static BOOL pre_translate(MfcWinThread *thread, MfcWindow *modal, MSG *message) {
    if (thread && thread->vtable && thread->vtable->pre_translate)
        return thread->vtable->pre_translate(thread, message);
    if (modal && modal->vtable && modal->vtable->pre_translate && message->hwnd &&
        (message->hwnd == modal->handle || IsChild(modal->handle, message->hwnd)))
        return modal->vtable->pre_translate(modal, message);
    return FALSE;
}

static BOOL pump_message(MfcWinThread *thread) {
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MSG *message = &storage->state.pump_message;
    message->message = WM_NULL;
    if (MFC_APP_VARIANT(GetMessage)(message, NULL, 0, 0) <= 0)
        return FALSE;
    if (message->message != MFC_WM_KICKIDLE &&
        !pre_translate(thread, storage->modal_window, message)) {
        TranslateMessage(message);
        MFC_APP_VARIANT(DispatchMessage)(message);
    }
    return TRUE;
}

BOOL WINAPI AfxInternalPumpMessage(void) {
    return pump_message(active_message_thread());
}

BOOL __attribute__((thiscall)) MfcThreadPumpMessage(MfcWinThread *thread) {
    return pump_message(thread);
}

BOOL WINAPI AfxPumpMessage(void) {
    MfcWinThread *thread = active_message_thread();
    if (thread && thread->vtable && thread->vtable->pump)
        return thread->vtable->pump(thread);
    return pump_message(thread);
}

void WINAPI AfxPostQuitMessage(int result) {
    MfcWinThread *thread = active_message_thread();
    if (thread && thread->ole_cleanup)
        thread->ole_cleanup(TRUE, TRUE);
    PostQuitMessage(result);
}

BOOL __attribute__((thiscall)) MfcWindowContinueModal(MfcWindow *window) {
    return __atomic_load_n(&window->flags, __ATOMIC_ACQUIRE) & MFC_WF_CONTINUEMODAL;
}

void __attribute__((thiscall)) MfcWindowEndModalLoop(MfcWindow *window, int result) {
    __atomic_store_n(&window->modal_result, result, __ATOMIC_RELAXED);
    if (__atomic_fetch_and(&window->flags, ~MFC_WF_CONTINUEMODAL, __ATOMIC_RELEASE) & MFC_WF_CONTINUEMODAL)
        PostMessageW(window->handle, WM_NULL, 0, 0);
}

static BOOL continue_modal(MfcWindow *window) {
    return window->vtable && window->vtable->continue_modal
        ? window->vtable->continue_modal(window) : MfcWindowContinueModal(window);
}

static void show_modal_window(HWND window) {
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
}

int __attribute__((thiscall)) MfcWindowRunModalLoop(MfcWindow *window, DWORD options) {
    HWND handle = window->handle;
    if (!IsWindow(handle)) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return -1;
    }
    if (__atomic_load_n(&window->flags, __ATOMIC_ACQUIRE) & MFC_WF_MODALLOOP) {
        SetLastError(ERROR_BUSY);
        return -1;
    }
    const UINT modal_flags = MFC_WF_MODALLOOP | MFC_WF_CONTINUEMODAL;
    __atomic_fetch_or(&window->flags, modal_flags, __ATOMIC_RELEASE);
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MfcWindow *outer = storage->modal_window;
    storage->modal_window = window;
    const HWND owner = GetParent(handle);
    BOOL show_on_idle = (options & MFC_MLF_SHOWONIDLE) && !(GetWindowLongW(handle, GWL_STYLE) & WS_VISIBLE);
    BOOL idle = TRUE;
    LONG idle_count = 0;
    BOOL failed = FALSE;
    while (continue_modal(window)) {
        MSG pending;
        if (idle && !PeekMessageW(&pending, NULL, 0, 0, PM_NOREMOVE)) {
            if (show_on_idle) {
                show_modal_window(handle);
                show_on_idle = FALSE;
            }
            if (!idle_count && owner && !(options & MFC_MLF_NOIDLEMSG))
                SendMessageW(owner, WM_ENTERIDLE, MSGF_DIALOGBOX, (LPARAM)handle);
            idle = !(options & MFC_MLF_NOKICKIDLE) && continue_modal(window) &&
                SendMessageW(handle, MFC_WM_KICKIDLE, MSGF_DIALOGBOX, idle_count);
            if (idle) {
                ++idle_count;
                continue;
            }
        }
        if (!continue_modal(window))
            break;
        if (!AfxPumpMessage()) {
            if (storage->state.pump_message.message == WM_QUIT)
                AfxPostQuitMessage(0);
            failed = TRUE;
            break;
        }
        if (!continue_modal(window))
            break;
        const UINT message = storage->state.pump_message.message;
        if (show_on_idle && (message == MFC_WM_SYSTIMER || message == WM_SYSKEYDOWN)) {
            show_modal_window(handle);
            show_on_idle = FALSE;
        }
        if (AfxIsIdleMessage(&storage->state.pump_message)) {
            idle = TRUE;
            idle_count = 0;
        }
    }
    storage->modal_window = outer;
    __atomic_fetch_and(&window->flags, ~modal_flags, __ATOMIC_RELEASE);
    return failed ? -1 : __atomic_load_n(&window->modal_result, __ATOMIC_ACQUIRE);
}
