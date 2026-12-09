static MfcWindow *mfc_application_main_window(void) {
    MfcWinThread *thread = AfxGetModuleState()->application;
    return thread && thread->vtable && thread->vtable->get_main_window
        ? thread->vtable->get_main_window(thread) : thread ? thread->main_window : NULL;
}

void __cdecl MfcAppDoEnableModeless(BOOL enabled) {
    MfcWindow *main = mfc_application_main_window();
    if (!main || !is_frame_window(main))
        return;
    MfcOleFrameHook *hook = ((MfcFrameWindow *)main)->notify_hook;
    if (hook)
        hook->vtable->enable_modeless(hook, enabled);
}

void __attribute__((thiscall)) MfcAppEnableModeless(MfcWinApp *app, BOOL enabled) {
    (void)app;
    MfcAppDoEnableModeless(enabled);
}

HWND WINAPI MfcWindowGetSafeOwnerHandle(HWND parent, HWND *disabled_parent) {
    HWND owner = parent;
    if (!owner) {
        MfcWindow *frame = AfxGetThreadState()->routing_frame;
        if (!frame)
            frame = mfc_application_main_window();
        owner = frame ? frame->handle : NULL;
    }
    while (owner && (GetWindowLongW(owner, GWL_STYLE) & WS_CHILD))
        owner = GetParent(owner);
    HWND top = owner;
    for (HWND cursor = top; cursor; cursor = GetParent(cursor))
        top = cursor;
    if (!parent && owner)
        owner = GetLastActivePopup(owner);
    if (disabled_parent) {
        *disabled_parent = NULL;
        if (top && top != owner && IsWindowEnabled(top)) {
            *disabled_parent = top;
            EnableWindow(top, FALSE);
        }
    }
    return owner;
}

MfcWindow *WINAPI MfcWindowGetSafeOwner(MfcWindow *parent, HWND *disabled_parent) {
    return MfcWindowFromHandle(MfcWindowGetSafeOwnerHandle(parent ? parent->handle : NULL, disabled_parent));
}

int __attribute__((thiscall)) MfcWindowMessageBox(const MfcWindow *window, LPCWSTR text, LPCWSTR caption, UINT flags) {
    MfcString converted = {0};
    const WCHAR *title = caption ? caption : mfc_app_text_to_wide(&converted, AfxGetModuleState()->application_name);
    const int result = MessageBoxW(window ? window->handle : NULL, text, title, flags);
    mfc_app_text_release(&converted);
    return result;
}

int __cdecl MfcAppShowMessageBox(MfcWinApp *app, const MfcAppChar *text, UINT flags, UINT id_prompt) {
    enum { wm_help_prompt_address = 0x0376, hid_base_prompt = 0x30000 };
    MfcAppDoEnableModeless(FALSE);
    HWND disabled = NULL;
    const HWND owner = MfcWindowGetSafeOwnerHandle(NULL, &disabled);
    if (owner && owner != disabled)
        EnableWindow(owner, TRUE);
    DWORD process = 0;
    DWORD *prompt = NULL;
    if (owner && GetWindowThreadProcessId(owner, &process) && process == GetCurrentProcessId())
        prompt = (DWORD *)SendMessageW(owner, wm_help_prompt_address, 0, 0);
    if (!prompt && app)
        prompt = &app->prompt_context;
    const DWORD old_prompt = prompt ? *prompt : 0;
    if (prompt && id_prompt)
        *prompt = hid_base_prompt + id_prompt;

    if (!(flags & MB_ICONMASK)) {
        const UINT buttons = flags & MB_TYPEMASK;
        if (buttons == MB_OK || buttons == MB_OKCANCEL)
            flags |= MB_ICONEXCLAMATION;
        else if (buttons == MB_YESNOCANCEL || buttons == MB_YESNO)
            flags |= MB_ICONQUESTION;
    }
    MfcAppChar executable[MAX_PATH] = {0};
    if (!app) {
        MFC_APP_VARIANT(GetModuleFileName)(NULL, executable, ARRAYSIZE(executable));
        executable[ARRAYSIZE(executable)-1] = 0;
    }
    const int result = MFC_APP_VARIANT(MessageBox)(owner, text, app ? app->name : executable, flags);
    if (prompt)
        *prompt = old_prompt;
    if (disabled)
        EnableWindow(disabled, TRUE);
    MfcAppDoEnableModeless(TRUE);
    return result;
}

int __attribute__((thiscall)) MfcAppDoMessageBox(MfcWinApp *app, const MfcAppChar *text, UINT flags, UINT id_prompt) {
    return MfcAppShowMessageBox(app, text, flags, id_prompt);
}

int WINAPI MfcAfxMessageBoxText(LPCWSTR text, UINT flags, UINT id_prompt) {
    MfcWinApp *app = current_app();
    const MfcWinAppVtable *table = app ? mfc_app_vtable(app) : NULL;
    MfcString converted = {0};
    const MfcAppChar *native = mfc_app_text_from_wide(&converted, text);
    const int result = table && table->message_box ? table->message_box(app, native, flags, id_prompt)
                                                   : MfcAppShowMessageBox(app, native, flags, id_prompt);
    mfc_app_text_release(&converted);
    return result;
}

int WINAPI MfcAfxMessageBoxResource(UINT id, UINT flags, UINT id_prompt) {
    MfcString text;
    const HINSTANCE module = AfxFindStringResourceHandle(id);
    const WCHAR *data = NULL;
    const int length = module ? LoadStringW(module, id, (WCHAR *)&data, 0) : 0;
    if (length > 0)
        MfcStringInitCountW(&text, data, length);
    else
        MfcStringInit(&text);
    const int result = MfcAfxMessageBoxText(text.characters, flags, id_prompt == UINT_MAX ? id : id_prompt);
    MfcStringDestroy(&text);
    return result;
}
