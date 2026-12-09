#include <corecrt_startup.h>

enum {
    mfc_shell_new = 0,
    mfc_shell_open = 1,
    mfc_shell_print = 2,
    mfc_shell_print_to = 3,
    mfc_shell_dde = 4,
    mfc_shell_dde_no_show = 5,
    mfc_shell_restart = 8,
    mfc_direct_print_id = 0xe108,
};

static const MfcCommandLineVtable command_line_vtable;

MfcCommandLineInfo *__attribute__((thiscall)) MfcCommandLineInit(MfcCommandLineInfo *info) {
    *info = (MfcCommandLineInfo){.vtable = &command_line_vtable, .show_splash = TRUE};
    MfcStringInit(&info->file_name);
    MfcStringInit(&info->printer_name);
    MfcStringInit(&info->driver_name);
    MfcStringInit(&info->port_name);
    MfcStringInit(&info->restart_identifier);
    return info;
}

void __attribute__((thiscall)) MfcCommandLineDestroy(MfcCommandLineInfo *info) {
    MfcStringDestroy(&info->restart_identifier);
    MfcStringDestroy(&info->port_name);
    MfcStringDestroy(&info->driver_name);
    MfcStringDestroy(&info->printer_name);
    MfcStringDestroy(&info->file_name);
}

static MfcCommandLineInfo *__attribute__((thiscall)) delete_command_line(MfcCommandLineInfo *info, UINT flags) {
    MfcCommandLineDestroy(info);
    if (flags & 1)
        free(info);
    return info;
}

static const MfcRuntimeClass *__attribute__((thiscall)) command_line_runtime_class(const MfcCommandLineInfo *info) {
    (void)info;
    return object_base_class();
}

static void __attribute__((thiscall)) command_line_archive(MfcCommandLineInfo *info, void *archive) {
    (void)info;
    (void)archive;
}

static void __attribute__((thiscall)) command_line_assert_valid(const MfcCommandLineInfo *info) { (void)info; }

static void __attribute__((thiscall)) command_line_dump(const MfcCommandLineInfo *info, void *context) {
    (void)info;
    (void)context;
}

void __attribute__((thiscall)) MfcCommandLineParseLast(MfcCommandLineInfo *info, BOOL last) {
    if (last) {
        if (info->command == mfc_shell_new && string_data(&info->file_name)->length)
            info->command = mfc_shell_open;
        info->show_splash = !info->run_embedded && !info->run_automated;
    }
}

static MfcString *command_line_destination(MfcCommandLineInfo *info) {
    if (!string_data(&info->file_name)->length)
        return &info->file_name;
    if (info->command != mfc_shell_print_to)
        return NULL;
    if (!string_data(&info->printer_name)->length)
        return &info->printer_name;
    if (!string_data(&info->driver_name)->length)
        return &info->driver_name;
    return string_data(&info->port_name)->length ? NULL : &info->port_name;
}

static void assign_ansi_as_wide(MfcString *string, LPCSTR text) {
    const int length = text ? MultiByteToWideChar(CP_THREAD_ACP, 0, text, -1, NULL, 0) : 0;
    if (length <= 1) {
        string_empty(string, string_wide);
        return;
    }
    WCHAR *buffer = string_prepare(string, length - 1, string_wide);
    const int written = MultiByteToWideChar(CP_THREAD_ACP, 0, text, -1, buffer, length);
    string_set_length(string, written ? written - 1 : 0, string_wide);
}

void __attribute__((thiscall)) MfcCommandLineParseValueW(MfcCommandLineInfo *info, LPCWSTR text) {
    MfcString *destination = command_line_destination(info);
    if (destination)
        string_set(destination, text, string_length(text, string_wide), string_wide);
}

void __attribute__((thiscall)) MfcCommandLineParseValueA(MfcCommandLineInfo *info, LPCSTR text) {
    MfcString *destination = command_line_destination(info);
    if (destination)
        assign_ansi_as_wide(destination, text);
}

void __attribute__((thiscall)) MfcCommandLineParseFlag(MfcCommandLineInfo *info, LPCSTR text) {
    static const struct { LPCSTR name; int command; BOOL per_user; } registration[] = {
        {"Register", mfc_shell_register, FALSE}, {"Regserver", mfc_shell_register, FALSE},
        {"RegisterPerUser", mfc_shell_register, TRUE}, {"RegserverPerUser", mfc_shell_register, TRUE},
        {"Unregister", mfc_shell_unregister, FALSE}, {"Unregserver", mfc_shell_unregister, FALSE},
        {"UnregisterPerUser", mfc_shell_unregister, TRUE}, {"UnregserverPerUser", mfc_shell_unregister, TRUE},
    };
    const char restart_prefix[] = "RestartByRestartManager";
    if (!text)
        return;
    for (unsigned i = 0; i < ARRAYSIZE(registration); ++i) {
        if (CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text, -1, registration[i].name, -1) == CSTR_EQUAL) {
            info->command = registration[i].command;
            if (registration[i].per_user)
                info->register_per_user = TRUE;
            return;
        }
    }
    if (!lstrcmpA(text, "p")) {
        info->command = mfc_shell_print;
    } else if (!lstrcmpA(text, "pt")) {
        info->command = mfc_shell_print_to;
    } else if (!lstrcmpA(text, "dde") || !lstrcmpA(text, "ddenoshow")) {
        AfxGetModuleState()->user_control = FALSE;
        info->command = text[3] ? mfc_shell_dde_no_show : mfc_shell_dde;
    } else if (CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text, -1, "Embedding", -1) == CSTR_EQUAL) {
        AfxGetModuleState()->user_control = FALSE;
        info->run_embedded = TRUE;
        info->show_splash = FALSE;
    } else if (CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text, -1, "Automation", -1) == CSTR_EQUAL) {
        AfxGetModuleState()->user_control = FALSE;
        info->run_automated = TRUE;
        info->show_splash = FALSE;
    } else if (string_length(text, string_ansi) == 60 &&
               CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text, sizeof(restart_prefix) - 1,
                              restart_prefix, sizeof(restart_prefix) - 1) == CSTR_EQUAL) {
        info->command = mfc_shell_restart;
        assign_ansi_as_wide(&info->restart_identifier, text + 24);
    }
}

void __attribute__((thiscall)) MfcCommandLineParseA(MfcCommandLineInfo *info, LPCSTR text, BOOL flag, BOOL last) {
    if (flag)
        MfcCommandLineParseFlag(info, text);
    else
        MfcCommandLineParseValueA(info, text);
    MfcCommandLineParseLast(info, last);
}

void __attribute__((thiscall)) MfcCommandLineParseW(MfcCommandLineInfo *info, LPCWSTR text, BOOL flag, BOOL last) {
    if (flag && text) {
        const int length = WideCharToMultiByte(CP_THREAD_ACP, 0, text, -1, NULL, 0, NULL, NULL);
        MfcString ansi;
        MfcStringInit(&ansi);
        if (length > 1) {
            char *buffer = string_prepare(&ansi, length - 1, string_ansi);
            if (WideCharToMultiByte(CP_THREAD_ACP, 0, text, -1, buffer, length, NULL, NULL))
                MfcCommandLineParseFlag(info, buffer);
        }
        MfcStringDestroy(&ansi);
    } else if (!flag) {
        MfcCommandLineParseValueW(info, text);
    }
    MfcCommandLineParseLast(info, last);
}

static const MfcCommandLineVtable command_line_vtable = {
    .runtime_class = command_line_runtime_class, .destroy = delete_command_line,
    .serialize = command_line_archive, .assert_valid = command_line_assert_valid, .dump = command_line_dump,
    .parse_ansi = MfcCommandLineParseA, .parse_wide = MfcCommandLineParseW,
};

void __attribute__((thiscall)) MfcAppParseCommandLine(MfcWinApp *app, MfcCommandLineInfo *info) {
    (void)app;
    WCHAR **arguments = *__p___wargv();
    if (!arguments && _configure_wide_argv(_crt_argv_unexpanded_arguments) == 0)
        arguments = *__p___wargv();
    const int count = *__p___argc();
    if (arguments) {
        for (int index = 1; index < count; ++index) {
            const WCHAR *argument = arguments[index];
            const BOOL flag = *argument == L'-' || *argument == L'/';
            info->vtable->parse_wide(info, argument + flag, flag, index == count - 1);
        }
    }
}

void *__attribute__((thiscall)) MfcDocManagerFirstTemplate(const MfcDocManager *manager) {
    return manager->first_template;
}

void *__attribute__((thiscall)) MfcObjectListNextValue(const void *list, void **position) {
    (void)list;
    if (!position || !*position)
        AfxThrowInvalidArgException();
    const MfcObjectListNode *node = *position;
    *position = node->next;
    return node->value;
}

static int count_manager_documents(MfcDocManager *manager, BOOL only_open) {
    int count = 0;
    for (MfcObjectListNode *node = manager->first_template; node; node = node->next) {
        MfcDocTemplate *item = node->value;
        for (void *position = item->vtable->first_document(item); position;) {
            MfcDocument *document = item->vtable->next_document(item, &position);
            if (document || !only_open)
                ++count;
        }
    }
    return count;
}

int __attribute__((thiscall)) MfcDocManagerDocumentCount(MfcDocManager *manager) {
    return count_manager_documents(manager, FALSE);
}

int __attribute__((thiscall)) MfcDocManagerOpenDocumentCount(MfcDocManager *manager) {
    return count_manager_documents(manager, TRUE);
}

typedef struct MfcDdeArgument {
    LPCWSTR text;
    int length;
} MfcDdeArgument;

static BOOL dde_consume_prefix(LPCWSTR *text, LPCWSTR prefix) {
    LPCWSTR at = *text;
    while (*prefix && *prefix == *at) {
        ++prefix;
        ++at;
    }
    if (*prefix)
        return FALSE;
    *text = at;
    return TRUE;
}

static BOOL dde_read_argument(LPCWSTR *text, MfcDdeArgument *argument) {
    argument->text = *text;
    while (**text && **text != L'"')
        ++*text;
    if (!**text)
        return FALSE;
    argument->length = (int)(*text - argument->text);
    return TRUE;
}

static int dde_parse(LPCWSTR text, MfcDdeArgument arguments[4]) {
    int command = mfc_shell_dde;
    if (dde_consume_prefix(&text, L"[open(\""))
        command = mfc_shell_new;
    else if (dde_consume_prefix(&text, L"[print(\""))
        command = mfc_shell_print;
    else if (dde_consume_prefix(&text, L"[printto(\""))
        command = mfc_shell_print_to;
    if (command == mfc_shell_dde || !dde_read_argument(&text, &arguments[0]))
        return mfc_shell_dde;
    if (command == mfc_shell_print_to) {
        for (unsigned i = 1; i < 4; ++i) {
            if (!dde_consume_prefix(&text, L"\",\"") || !dde_read_argument(&text, &arguments[i]))
                return mfc_shell_dde;
        }
    }
    return command;
}

static BOOL is_dde_show_command(const MfcCommandLineInfo *info) {
    const intptr_t value = (intptr_t)info;
    return value >= -1 && value <= SW_FORCEMINIMIZE;
}

static BOOL dispatch_shell_print(MfcWinApp *app, MfcCommandLineInfo *info) {
    MfcWindow *frame = app->thread.main_window;
    if (!frame || !frame->handle)
        return FALSE;
    MfcCommandLineInfo *saved = app->command_info;
    app->command_info = info;
    SendMessageW(frame->handle, WM_COMMAND, mfc_direct_print_id, 0);
    app->command_info = saved;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDocManagerOnDdeCommand(MfcDocManager *manager, LPWSTR input) {
    MfcWinApp *app = current_app();
    if (!app || !input)
        return FALSE;
    MfcDdeArgument arguments[4];
    const int command = dde_parse(input, arguments);
    if (command == mfc_shell_dde)
        return FALSE;

    MfcCommandLineInfo info;
    MfcCommandLineInit(&info);
    info.command = command;
    MfcString *fields[] = {&info.file_name, &info.printer_name, &info.driver_name, &info.port_name};
    const unsigned field_count = command == mfc_shell_print_to ? ARRAYSIZE(fields) : 1;
    for (unsigned i = 0; i < field_count; ++i)
        string_set(fields[i], arguments[i].text, arguments[i].length, string_wide);

    BOOL accepted = TRUE;
    MfcCommandLineInfo *saved = app->command_info;
    if (saved && is_dde_show_command(saved)) {
        app->show_command = (int)(intptr_t)saved;
        app->command_info = &info;
        saved = NULL;
    }
    if (command == mfc_shell_new) {
        MfcWindow *frame = app->thread.main_window;
        if (frame && frame->handle) {
            int show = app->show_command;
            if (show == -1 || show == SW_SHOWNORMAL)
                show = IsIconic(frame->handle) ? SW_RESTORE : SW_SHOW;
            MfcWindowShow(frame, show);
            if (show != SW_MINIMIZE)
                SetForegroundWindow(frame->handle);
        }
        mfc_app_open_document_wide(app, info.file_name.characters);
        app->show_command = -1;
    } else {
        const int previous_count = MfcDocManagerDocumentCount(manager);
        MfcDocument *document = mfc_app_open_document_with_mru_wide(app, info.file_name.characters, FALSE);
        accepted = dispatch_shell_print(app, &info);
        if (document && MfcDocManagerDocumentCount(manager) > previous_count)
            document->vtable->close(document);
        MfcWindow *frame = app->thread.main_window;
        if (!AfxGetModuleState()->user_control && frame && frame->handle)
            PostMessageW(frame->handle, WM_CLOSE, 0, 0);
    }
    app->command_info = saved;
    MfcCommandLineDestroy(&info);
    return accepted;
}

BOOL __attribute__((thiscall)) MfcAppOnDdeCommand(MfcWinApp *app, MfcAppChar *command) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        return FALSE;
#ifdef MFC_ANSI_APP
    if (manager->vtable->on_dde != MfcDocManagerOnDdeCommand) {
        typedef BOOL (__attribute__((thiscall)) *OnDde)(MfcDocManager *, LPSTR);
        return ((OnDde)(void *)manager->vtable->on_dde)(manager, command);
    }
#endif
    MfcString converted = {0};
    const BOOL handled = manager->vtable->on_dde(manager, (LPWSTR)mfc_app_text_to_wide(&converted, command));
    mfc_app_text_release(&converted);
    return handled;
}

void __attribute__((thiscall)) MfcAppEnableShellOpen(MfcWinApp *app) {
    if (app->app_atom || app->system_topic_atom)
        return;
    WCHAR *path = app_module_path(AfxGetModuleState()->instance, 0);
    if (path) {
        app_remove_extension(path);
        app->app_atom = GlobalAddAtomW(app_base_name(path));
        free(path);
    }
    app->system_topic_atom = GlobalAddAtomW(L"system");
}
