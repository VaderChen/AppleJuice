// CDataRecoveryHandler：重新啟動管理員的自動儲存、開啟文件清單與自動儲存文件還原。
// 開啟中的文件清單寫在應用程式登錄機碼下、以重新啟動識別碼命名的子機碼；自動儲存檔放在
// 使用者的本機應用程式資料夾，檔名為「GUID.原檔名」。重新啟動後依清單重開文件，並詢問是否還原。

enum {
    recovery_autosave_any = mfc_restart_autosave_at_restart | mfc_restart_autosave_at_interval,
    recovery_reopen_and_restore = mfc_restart_reopen_previous_files | mfc_restart_restore_autosaved_files,
    recovery_filter_extension = 4,  // CDocTemplate::filterExt
    mfc_ids_recovery_question = 0xf2e4,
    mfc_ids_recovery_question_detail = 0xf2e5,
    mfc_ids_recovery_content = 0xf2e6,
    mfc_ids_recovery_footer = 0xf2e7,
    mfc_ids_recovery_restore = 0xf2e8,
    mfc_ids_recovery_original = 0xf2e9,
    mfc_ids_recovered_title = 0xf2ea,
};

static const MfcDataRecoveryHandlerVtable data_recovery_handler_vtable;

static BOOL recovery_string_empty(const MfcString *string) { return string_data(string)->length == 0; }

static void recovery_append(MfcString *string, const WCHAR *text) {
    string_append_text(string, text, (int)wcslen(text), string_wide);
}

// name_by_document／title_by_document 以 CMapPtrToPtr 承接，值為配置的 CString。
static MfcString *recovery_document_value(const MfcMap *map, MfcDocument *document) {
    void *value = NULL;
    return MfcPointerMapLookup(map, document, &value) ? value : NULL;
}

static BOOL recovery_document_lookup(const MfcMap *map, MfcDocument *document, MfcString *out) {
    const MfcString *value = recovery_document_value(map, document);
    if (!value)
        return FALSE;
    string_assign(out, value, string_wide);
    return TRUE;
}

static void recovery_document_set(MfcMap *map, MfcDocument *document, const MfcString *value) {
    MfcString *stored = recovery_document_value(map, document);
    if (!stored) {
        stored = mfc_allocate(sizeof(*stored));
        MfcStringInit(stored);
        *MfcPointerMapAt(map, document) = stored;
    }
    string_assign(stored, value, string_wide);
}

static void recovery_document_remove(MfcMap *map, MfcDocument *document) {
    MfcString *stored = recovery_document_value(map, document);
    if (!stored)
        return;
    MfcPointerMapRemoveKey(map, document);
    MfcStringDestroy(stored);
    mfc_release(stored);
}

static void recovery_document_clear(MfcMap *map) {
    for (POSITION position = map->count ? MFC_BEFORE_START : NULL; position;) {
        void *key = NULL, *value = NULL;
        MfcPointerMapGetNextAssoc(map, &position, &key, &value);
        MfcStringDestroy(value);
        mfc_release(value);
    }
    MfcScalarMapRemoveAll(map);
}

// 文件名稱去掉最後一個副檔名作為標題（名稱以「.」開頭時保留原樣）。
static void recovery_title_from_name(MfcString *title, const MfcString *name) {
    string_assign(title, name, string_wide);
    const WCHAR *text = name->characters;
    const WCHAR *dot = wcsrchr(text, L'.');
    if (dot && dot > text)
        string_set(title, text, (int)(dot - text), string_wide);
}

static BOOL recovery_has_path(const MfcString *name) { return wcspbrk(name->characters, L":/\\") != NULL; }

static MfcWindow *recovery_main_window(MfcWinApp *app) {
    return app ? mfc_app_vtable(app)->thread.get_main_window(&app->thread) : NULL;
}

static void recovery_redraw(MfcWinApp *app, BOOL enable) {
    MfcWindow *main = recovery_main_window(app);
    if (!main)
        return;
    SendMessageW(main->handle, WM_SETREDRAW, enable, 0);
    if (enable) {
        main = recovery_main_window(app);
        InvalidateRect(main ? main->handle : NULL, NULL, TRUE);
        main = recovery_main_window(app);
        UpdateWindow(main ? main->handle : NULL);
    }
}

// ---- 建構、解構與設定 ----

MfcDataRecoveryHandler *__attribute__((thiscall)) MfcDataRecoveryHandlerConstruct(MfcDataRecoveryHandler *handler,
                                                                                   DWORD flags, int interval) {
    handler->vtable = &data_recovery_handler_vtable;
    MfcMapStringToStringConstruct(&handler->autosave_by_name, 10);
    MfcMapStringToPtrConstruct(&handler->document_by_name, 10);
    MfcMapStringToPtrConstruct(&handler->restore_by_name, 10);
    MfcMapPtrToPtrConstruct(&handler->name_by_document, 10);
    MfcMapPtrToPtrConstruct(&handler->title_by_document, 10);
    MfcStringListConstruct(&handler->autosaves_to_delete, 10);
    MfcStringInit(&handler->autosave_path);
    MfcStringInit(&handler->restart_identifier);
    handler->flags = flags;
    handler->autosave_interval = interval;
    handler->save_on_idle = FALSE;
    handler->shutdown_by_restart_manager = FALSE;
    handler->restoring = FALSE;
    handler->timer = 0;
    return handler;
}

// 解構時再試一次刪除先前刪不掉的自動儲存檔，並停止自動儲存計時器。
void __attribute__((thiscall)) MfcDataRecoveryHandlerDestruct(MfcDataRecoveryHandler *handler) {
    handler->vtable = &data_recovery_handler_vtable;
    while (handler->autosaves_to_delete.count) {
        MfcString file;
        MfcStringListRemoveHead(&handler->autosaves_to_delete, &file);
        DeleteFileW(file.characters);
        MfcStringDestroy(&file);
    }
    KillTimer(NULL, handler->timer);
    MfcStringDestroy(&handler->restart_identifier);
    MfcStringDestroy(&handler->autosave_path);
    MfcStringListDestruct(&handler->autosaves_to_delete);
    recovery_document_clear(&handler->title_by_document);
    recovery_document_clear(&handler->name_by_document);
    MfcStringMapRemoveAll(&handler->restore_by_name);
    MfcStringMapRemoveAll(&handler->document_by_name);
    MfcStringStringMapRemoveAll(&handler->autosave_by_name);
}

static void *__attribute__((thiscall)) data_recovery_handler_destroy(MfcDataRecoveryHandler *handler, UINT flags) {
    return object_delete(handler, flags, (MfcObjectDestructor)MfcDataRecoveryHandlerDestruct, sizeof(*handler));
}

// 計時器到期只設定閒置旗標，實際存檔由 CDocument::OnIdle 在訊息迴圈閒置時進行。
static void CALLBACK recovery_autosave_timer(HWND window, UINT message, UINT_PTR id, DWORD time) {
    (void)window;
    (void)message;
    (void)id;
    (void)time;
    MfcWinApp *app = current_app();
    MfcDataRecoveryHandler *handler = app ? mfc_app_vtable(app)->get_data_recovery_handler(app) : NULL;
    if (handler)
        handler->vtable->set_save_document_info_on_idle(handler, TRUE);
}

static const GUID recovery_folder_local_app_data = {0xf1b32785, 0x6fba, 0x4fcf, {0x9d, 0x55, 0x7b, 0x8e, 0x7f, 0x15, 0x70, 0x91}};

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerInitialize(MfcDataRecoveryHandler *handler) {
    if (handler->flags & recovery_autosave_any) {
        typedef HRESULT (WINAPI *KnownFolderPath)(const GUID *, DWORD, HANDLE, WCHAR **);
        const KnownFolderPath known_folder = (KnownFolderPath)(void *)registry_shell_proc("SHGetKnownFolderPath");
        WCHAR *folder = NULL;
        if (!known_folder || FAILED(known_folder(&recovery_folder_local_app_data, 0, NULL, &folder)) || !folder)
            return FALSE;
        MfcString path;
        MfcStringInitPointerW(&path, folder);
        handler->vtable->set_autosave_path(handler, &path);
        MfcStringDestroy(&path);
        CoTaskMemFree(folder);
    }
    if (handler->flags & mfc_restart_autosave_at_interval)
        handler->timer = SetTimer(NULL, handler->timer, (UINT)handler->vtable->get_autosave_interval(handler),
                                  recovery_autosave_timer);
    return TRUE;
}

int __attribute__((thiscall)) MfcDataRecoveryHandlerGetAutosaveInterval(const MfcDataRecoveryHandler *handler) {
    return handler->autosave_interval;
}

void __attribute__((thiscall)) MfcDataRecoveryHandlerSetAutosaveInterval(MfcDataRecoveryHandler *handler, int interval) {
    handler->autosave_interval = interval;
    handler->timer = SetTimer(NULL, handler->timer, (UINT)handler->vtable->get_autosave_interval(handler),
                              recovery_autosave_timer);
}

MfcString *__attribute__((thiscall)) MfcDataRecoveryHandlerGetAutosavePath(const MfcDataRecoveryHandler *handler,
                                                                           MfcString *out) {
    MfcStringInit(out);
    string_assign(out, &handler->autosave_path, string_wide);
    return out;
}

void __attribute__((thiscall)) MfcDataRecoveryHandlerSetAutosavePath(MfcDataRecoveryHandler *handler, const MfcString *path) {
    string_assign(&handler->autosave_path, path, string_wide);
}

MfcString *__attribute__((thiscall)) MfcDataRecoveryHandlerGetRestartIdentifier(const MfcDataRecoveryHandler *handler,
                                                                                MfcString *out) {
    MfcStringInit(out);
    string_assign(out, &handler->restart_identifier, string_wide);
    return out;
}

void __attribute__((thiscall)) MfcDataRecoveryHandlerSetRestartIdentifier(MfcDataRecoveryHandler *handler,
                                                                          const MfcString *identifier) {
    string_assign(&handler->restart_identifier, identifier, string_wide);
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerGetSaveDocumentInfoOnIdle(const MfcDataRecoveryHandler *handler) {
    return handler->save_on_idle;
}

void __attribute__((thiscall)) MfcDataRecoveryHandlerSetSaveDocumentInfoOnIdle(MfcDataRecoveryHandler *handler, BOOL save) {
    handler->save_on_idle = save;
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerGetShutdownByRestartManager(const MfcDataRecoveryHandler *handler) {
    return handler->shutdown_by_restart_manager;
}

void __attribute__((thiscall)) MfcDataRecoveryHandlerSetShutdownByRestartManager(MfcDataRecoveryHandler *handler,
                                                                                 BOOL shutdown) {
    handler->shutdown_by_restart_manager = shutdown;
}

// ---- 開啟文件清單 ----

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerSaveOpenDocumentList(MfcDataRecoveryHandler *handler) {
    if (!handler->autosave_by_name.count)
        return TRUE;
    MfcWinApp *app = current_app();
    MfcString identifier;
    handler->vtable->get_restart_identifier(handler, &identifier);
    const HKEY parent = app ? MfcAppGetAppRegistryKey(app, NULL) : NULL;
    HKEY key = NULL;
    const LONG status = RegCreateKeyExW(parent, identifier.characters, 0, NULL, REG_OPTION_NON_VOLATILE,
                                        KEY_READ | KEY_WRITE, NULL, &key, NULL);
    MfcStringDestroy(&identifier);
    if (parent)
        RegCloseKey(parent);
    if (status != ERROR_SUCCESS)
        return FALSE;
    for (POSITION position = MFC_BEFORE_START; position;) {
        MfcString name, autosave;
        MfcStringInit(&name);
        MfcStringInit(&autosave);
        MfcStringStringMapGetNextAssoc(&handler->autosave_by_name, &position, &name, &autosave);
        RegSetValueExW(key, name.characters, 0, REG_SZ, (const BYTE *)autosave.characters,
                       (DWORD)(string_data(&autosave)->length + 1) * sizeof(WCHAR));
        MfcStringDestroy(&autosave);
        MfcStringDestroy(&name);
    }
    RegCloseKey(key);
    return TRUE;
}

// CRegKey::QueryStringValue：只接受結尾為 NUL 的 REG_SZ／REG_EXPAND_SZ。
static LONG recovery_query_string(HKEY key, LPCWSTR name, WCHAR *value, ULONG *characters) {
    DWORD type = 0, bytes = *characters * sizeof(WCHAR);
    const LONG status = RegQueryValueExW(key, name, NULL, &type, (BYTE *)value, &bytes);
    if (status != ERROR_SUCCESS)
        return status;
    if (type != REG_SZ && type != REG_EXPAND_SZ)
        return ERROR_INVALID_DATA;
    if (bytes && ((bytes % sizeof(WCHAR)) || value[bytes / sizeof(WCHAR) - 1]))
        return ERROR_INVALID_DATA;
    if (!bytes)
        value[0] = 0;
    *characters = bytes / sizeof(WCHAR);
    return ERROR_SUCCESS;
}

// 讀回清單後刪除該子機碼；清單只供下一次啟動使用一次。
BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerReadOpenDocumentList(MfcDataRecoveryHandler *handler) {
    BOOL result = FALSE;
    MfcWinApp *app = current_app();
    const HKEY parent = app ? MfcAppGetAppRegistryKey(app, NULL) : NULL;
    MfcString identifier;
    handler->vtable->get_restart_identifier(handler, &identifier);
    HKEY key = NULL;
    if (RegOpenKeyExW(parent, identifier.characters, 0, KEY_READ | KEY_WRITE, &key) == ERROR_SUCCESS) {
        WCHAR name[MAX_PATH];
        mfc_zero(name, sizeof(name));
        for (DWORD index = 0;; ++index) {
            DWORD name_length = MAX_PATH;
            if (RegEnumValueW(key, index, name, &name_length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            WCHAR value[MAX_PATH];
            mfc_zero(value, sizeof(value));
            ULONG characters = MAX_PATH;
            if (recovery_query_string(key, name, value, &characters) == ERROR_SUCCESS) {
                MfcStringStringMapSetAt(&handler->autosave_by_name, name, value);
                result = TRUE;
            }
        }
        RegCloseKey(key);
        MfcString subkey;
        handler->vtable->get_restart_identifier(handler, &subkey);
        RegDeleteKeyW(parent, subkey.characters);
        MfcStringDestroy(&subkey);
    }
    MfcStringDestroy(&identifier);
    if (parent)
        RegCloseKey(parent);
    return result;
}

// ---- 自動儲存 ----

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerAutosaveDocumentInfo(MfcDataRecoveryHandler *handler,
                                                                          MfcDocument *document, BOOL reset_modified) {
    if (!(handler->flags & recovery_autosave_any) || !document)
        return FALSE;
    MfcString name;
    MfcStringInit(&name);
    recovery_document_lookup(&handler->name_by_document, document, &name);
    if (recovery_string_empty(&name)) {
        MfcString list_name;
        handler->vtable->get_document_list_name(handler, &list_name, document);
        string_assign(&name, &list_name, string_wide);
        MfcStringDestroy(&list_name);
        recovery_document_set(&handler->name_by_document, document, &name);
        if (recovery_string_empty(&name)) {
            MfcStringDestroy(&name);
            return TRUE;
        }
    }
    MfcString previous;
    MfcStringInit(&previous);
    if (document->vtable->is_modified(document)) {
        if (!MfcStringStringMapLookup(&handler->autosave_by_name, name.characters, &previous))
            MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, L"");
        if (handler->flags & recovery_autosave_any) {
            MfcString path;
            handler->vtable->generate_autosave_file_name(handler, &path, &name);
            // 另存複本（不取代文件路徑）；存檔會清除修改旗標，再依參數決定是否保留為已修改。
            if (document->vtable->do_save(document, path.characters, FALSE)) {
                MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, path.characters);
                if (_wcsicmp(previous.characters, path.characters))
                    handler->vtable->delete_autosaved_file(handler, &previous);
                document->vtable->set_modified_flag(document, reset_modified ? TRUE : FALSE);
            }
            MfcStringDestroy(&path);
        }
    } else {
        const BOOL found = MfcStringStringMapLookup(&handler->autosave_by_name, name.characters, &previous);
        MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, L"");
        if (found)
            handler->vtable->delete_autosaved_file(handler, &previous);
    }
    MfcStringDestroy(&previous);
    MfcStringDestroy(&name);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerAutosaveAllDocumentInfo(MfcDataRecoveryHandler *handler) {
    BOOL result = TRUE;
    if (!(handler->flags & recovery_autosave_any))
        return result;
    MfcWinApp *app = current_app();
    MfcDocManager *manager = app ? app->document_manager : NULL;
    if (!manager)
        return result;
    for (void *position = manager->vtable->first_template(manager); position;) {
        MfcDocTemplate *item = manager->vtable->next_template(manager, &position);
        for (void *document_position = item->vtable->first_document(item); document_position;) {
            MfcDocument *document = item->vtable->next_document(item, &document_position);
            result &= handler->vtable->autosave_document_info(handler, document, FALSE);
        }
    }
    return result;
}

// ---- 文件資訊 ----

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerCreateDocumentInfo(MfcDataRecoveryHandler *handler,
                                                                        MfcDocument *document) {
    if (!(handler->flags & mfc_restart_reopen_previous_files) || handler->restoring)
        return TRUE;
    MfcString previous;
    MfcStringInit(&previous);
    if (recovery_document_lookup(&handler->name_by_document, document, &previous)) {
        recovery_document_remove(&handler->name_by_document, document);
        recovery_document_remove(&handler->title_by_document, document);
        MfcStringMapRemoveKey(&handler->document_by_name, previous.characters);
        MfcString autosave;
        MfcStringInit(&autosave);
        MfcStringStringMapLookup(&handler->autosave_by_name, previous.characters, &autosave);
        handler->vtable->delete_autosaved_file(handler, &autosave);
        MfcStringStringMapRemoveKey(&handler->autosave_by_name, previous.characters);
        MfcStringDestroy(&autosave);
    }
    MfcString name;
    handler->vtable->get_document_list_name(handler, &name, document);
    recovery_document_set(&handler->name_by_document, document, &name);
    MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, L"");
    MfcStringDestroy(&name);
    MfcStringDestroy(&previous);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerUpdateDocumentInfo(MfcDataRecoveryHandler *handler,
                                                                        MfcDocument *document) {
    if (!(handler->flags & mfc_restart_reopen_previous_files))
        return TRUE;
    handler->vtable->remove_document_info(handler, document);
    MfcString name;
    handler->vtable->get_document_list_name(handler, &name, document);
    recovery_document_set(&handler->name_by_document, document, &name);
    MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, L"");
    MfcStringDestroy(&name);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerRemoveDocumentInfo(MfcDataRecoveryHandler *handler,
                                                                        MfcDocument *document) {
    if (!(handler->flags & mfc_restart_reopen_previous_files))
        return TRUE;
    MfcString name;
    MfcStringInit(&name);
    if (recovery_document_lookup(&handler->name_by_document, document, &name)) {
        MfcString autosave;
        MfcStringInit(&autosave);
        MfcStringStringMapLookup(&handler->autosave_by_name, name.characters, &autosave);
        handler->vtable->delete_autosaved_file(handler, &autosave);
        MfcStringStringMapRemoveKey(&handler->autosave_by_name, name.characters);
        MfcStringMapRemoveKey(&handler->document_by_name, name.characters);
        MfcStringDestroy(&autosave);
    }
    recovery_document_remove(&handler->name_by_document, document);
    recovery_document_remove(&handler->title_by_document, document);
    MfcStringDestroy(&name);
    return TRUE;
}

// 刪除失敗（檔案仍被占用）時留待解構再刪。
BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerDeleteAutosavedFile(MfcDataRecoveryHandler *handler,
                                                                         const MfcString *file) {
    if (!recovery_string_empty(file) && !DeleteFileW(file->characters))
        MfcStringListAddTail(&handler->autosaves_to_delete, file);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerDeleteAllAutosavedFiles(MfcDataRecoveryHandler *handler) {
    for (POSITION position = handler->autosave_by_name.count ? MFC_BEFORE_START : NULL; position;) {
        MfcString name, autosave;
        MfcStringInit(&name);
        MfcStringInit(&autosave);
        MfcStringStringMapGetNextAssoc(&handler->autosave_by_name, &position, &name, &autosave);
        if (!recovery_string_empty(&autosave)) {
            MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, L"");
            handler->vtable->delete_autosaved_file(handler, &autosave);
        }
        MfcStringDestroy(&autosave);
        MfcStringDestroy(&name);
    }
    return TRUE;
}

// ---- 重新開啟與還原 ----

// 有路徑的名稱直接開啟檔案；未儲存過的文件以最合適的範本建立新文件並沿用原標題。
BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerReopenPreviousDocuments(MfcDataRecoveryHandler *handler) {
    BOOL result = FALSE;
    MfcStringMapRemoveAll(&handler->document_by_name);
    handler->restoring = TRUE;
    if ((handler->flags & mfc_restart_reopen_previous_files) && handler->autosave_by_name.count) {
        for (POSITION position = MFC_BEFORE_START; position;) {
            MfcString name, autosave;
            MfcStringInit(&name);
            MfcStringInit(&autosave);
            MfcStringStringMapGetNextAssoc(&handler->autosave_by_name, &position, &name, &autosave);
            MfcDocument *document = NULL;
            MfcWinApp *app = current_app();
            if (recovery_has_path(&name)) {
                if (app)
                    document = mfc_app_open_document_with_mru_wide(app, name.characters, TRUE);
            } else if (app && app->document_manager) {
                MfcDocManager *manager = app->document_manager;
                MfcDocTemplate *item = manager->vtable->best_template(manager, name.characters);
                if (item) {
                    document = item->vtable->open_document_file_mru(item, NULL, FALSE, TRUE);
                    if (document) {
                        MfcString title;
                        MfcStringInit(&title);
                        recovery_title_from_name(&title, &name);
                        document->vtable->set_title(document, title.characters);
                        MfcStringDestroy(&title);
                    }
                }
            }
            MfcStringMapSetAt(&handler->document_by_name, name.characters, document);
            result |= document != NULL;
            MfcStringDestroy(&autosave);
            MfcStringDestroy(&name);
        }
    }
    handler->restoring = FALSE;
    return result;
}

typedef HRESULT (WINAPI *RecoveryTaskDialogIndirect)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);

// CTaskDialog::IsSupported：共用控制項 6 版才有工作對話方塊。
static RecoveryTaskDialogIndirect recovery_task_dialog(void) {
    HMODULE module = GetModuleHandleW(L"comctl32.dll");
    if (!module)
        module = LoadLibraryW(L"comctl32.dll");
    return module ? (RecoveryTaskDialogIndirect)(void *)GetProcAddress(module, "TaskDialogIndirect") : NULL;
}

static void recovery_load(MfcString *string, UINT id) {
    MfcStringInit(string);
    string_load_resource(string, id);
}

void __attribute__((thiscall)) MfcDataRecoveryHandlerQueryRestoreAutosavedDocuments(MfcDataRecoveryHandler *handler) {
    MfcString question, detail, content, footer;
    recovery_load(&question, mfc_ids_recovery_question);
    recovery_load(&detail, mfc_ids_recovery_question_detail);
    recovery_load(&content, mfc_ids_recovery_content);
    recovery_load(&footer, mfc_ids_recovery_footer);
    recovery_append(&question, L"\r\n");
    string_append_text(&question, detail.characters, string_data(&detail)->length, string_wide);
    int response;
    const RecoveryTaskDialogIndirect task_dialog = recovery_task_dialog();
    if (task_dialog) {
        // 兩個命令連結：還原自動儲存版本或開啟原始檔；文字取自同編號的字串資源。
        MfcString restore, original;
        recovery_load(&restore, mfc_ids_recovery_restore);
        recovery_load(&original, mfc_ids_recovery_original);
        TASKDIALOG_BUTTON buttons[2];
        UINT count = 0;
        if (!recovery_string_empty(&restore))
            buttons[count++] = (TASKDIALOG_BUTTON){mfc_ids_recovery_restore, restore.characters};
        if (!recovery_string_empty(&original))
            buttons[count++] = (TASKDIALOG_BUTTON){mfc_ids_recovery_original, original.characters};
        MfcWinApp *app = current_app();
        TASKDIALOGCONFIG config;
        mfc_zero(&config, sizeof(config));
        config.cbSize = sizeof(config);
        config.hwndParent = GetActiveWindow();
        config.dwFlags = TDF_USE_COMMAND_LINKS;
        MfcString title = {0};
        config.pszWindowTitle = mfc_app_text_to_wide(&title, app && app->name ? app->name : MFC_APP_TEXT(""));
        config.pszMainInstruction = question.characters;
        config.pszContent = content.characters;
        config.cButtons = count;
        config.pButtons = count ? buttons : NULL;
        config.pszFooter = recovery_string_empty(&footer) ? NULL : footer.characters;
        int pressed = 0;
        if (FAILED(task_dialog(&config, &pressed, NULL, NULL)))
            pressed = 0;
        mfc_app_text_release(&title);
        response = pressed == mfc_ids_recovery_restore ? IDYES : IDNO;
        MfcStringDestroy(&original);
        MfcStringDestroy(&restore);
    } else {
        MfcString text;
        MfcStringInit(&text);
        string_assign(&text, &question, string_wide);
        recovery_append(&text, L"\r\n\r\n");
        string_append_text(&text, content.characters, string_data(&content)->length, string_wide);
        recovery_append(&text, L"\r\n\r\n");
        string_append_text(&text, footer.characters, string_data(&footer)->length, string_wide);
        response = MfcAfxMessageBoxText(text.characters, MB_YESNO, 0);
        MfcStringDestroy(&text);
    }
    MfcStringDestroy(&footer);
    MfcStringDestroy(&content);
    MfcStringDestroy(&detail);
    MfcStringDestroy(&question);
    for (POSITION position = handler->autosave_by_name.count ? MFC_BEFORE_START : NULL; position;) {
        MfcString name, autosave;
        MfcStringInit(&name);
        MfcStringInit(&autosave);
        MfcStringStringMapGetNextAssoc(&handler->autosave_by_name, &position, &name, &autosave);
        if (!recovery_string_empty(&autosave))
            MfcStringMapSetAt(&handler->restore_by_name, name.characters, (void *)(INT_PTR)(response == IDYES));
        MfcStringDestroy(&autosave);
        MfcStringDestroy(&name);
    }
}

static BOOL recovery_autosave_exists(const MfcString *autosave) {
    MfcFileStatus status;
    return !recovery_string_empty(autosave) && MfcFileGetStatus(autosave->characters, &status, NULL);
}

// 開啟自動儲存檔取代原文件：恢復原路徑或原標題，標成已修改，標題加上「已復原」字樣。
static void recovery_restore_document(MfcDataRecoveryHandler *handler, const MfcString *name, const MfcString *autosave) {
    MfcWinApp *app = current_app();
    if (!app)
        return;
    recovery_redraw(app, FALSE);
    MfcDocument *document = mfc_app_open_document_with_mru_wide(app, autosave->characters, FALSE);
    if (!document) {
        recovery_redraw(app, TRUE);
        return;
    }
    MfcString title;
    MfcStringInit(&title);
    if (recovery_has_path(name)) {
        document->vtable->set_path_name(document, name->characters, FALSE);
        string_assign(&title, &document->title, string_wide);
    } else {
        document->vtable->clear_path_name(document);
        recovery_title_from_name(&title, name);
        document->vtable->set_title(document, title.characters);
    }
    MfcString list_name;
    handler->vtable->get_document_list_name(handler, &list_name, document);
    recovery_document_set(&handler->name_by_document, document, &list_name);
    MfcStringDestroy(&list_name);
    void *previous = NULL;
    if (MfcStringMapLookup(&handler->document_by_name, name->characters, &previous) && previous && previous != document)
        ((MfcDocument *)previous)->vtable->close(previous);
    document->vtable->set_modified_flag(document, TRUE);
    recovery_redraw(app, TRUE);
    recovery_document_set(&handler->title_by_document, document, &title);
    MfcString recovered;
    handler->vtable->get_recovered_document_title(handler, &recovered, &title);
    document->vtable->set_title(document, recovered.characters);
    MfcStringDestroy(&recovered);
    MfcStringDestroy(&title);
}

BOOL __attribute__((thiscall)) MfcDataRecoveryHandlerRestoreAutosavedDocuments(MfcDataRecoveryHandler *handler) {
    MfcStringMapRemoveAll(&handler->restore_by_name);
    handler->restoring = TRUE;
    BOOL any = FALSE;
    if ((handler->flags & recovery_reopen_and_restore) == recovery_reopen_and_restore)
        for (POSITION position = handler->autosave_by_name.count ? MFC_BEFORE_START : NULL; position && !any;) {
            MfcString name, autosave;
            MfcStringInit(&name);
            MfcStringInit(&autosave);
            MfcStringStringMapGetNextAssoc(&handler->autosave_by_name, &position, &name, &autosave);
            any = recovery_autosave_exists(&autosave);
            MfcStringDestroy(&autosave);
            MfcStringDestroy(&name);
        }
    if (any) {
        handler->vtable->query_restore_autosaved_documents(handler);
        for (POSITION position = handler->autosave_by_name.count ? MFC_BEFORE_START : NULL; position;) {
            MfcString name, autosave;
            MfcStringInit(&name);
            MfcStringInit(&autosave);
            MfcStringStringMapGetNextAssoc(&handler->autosave_by_name, &position, &name, &autosave);
            if (recovery_autosave_exists(&autosave)) {
                void *restore = NULL;
                MfcStringMapLookup(&handler->restore_by_name, name.characters, &restore);
                if (restore) {
                    recovery_restore_document(handler, &name, &autosave);
                } else {
                    MfcStringStringMapSetAt(&handler->autosave_by_name, name.characters, L"");
                    handler->vtable->delete_autosaved_file(handler, &autosave);
                }
            }
            MfcStringDestroy(&autosave);
            MfcStringDestroy(&name);
        }
    }
    MfcStringMapRemoveAll(&handler->restore_by_name);
    MfcStringMapRemoveAll(&handler->document_by_name);
    handler->restoring = FALSE;
    return TRUE;
}

// ---- 名稱與標題 ----

// 已存檔的文件以完整路徑識別；未存檔者以「標題＋範本的第一個副檔名」識別。
MfcString *__attribute__((thiscall)) MfcDataRecoveryHandlerGetDocumentListName(const MfcDataRecoveryHandler *handler,
                                                                               MfcString *out, MfcDocument *document) {
    (void)handler;
    MfcStringInit(out);
    string_assign(out, &document->path_name, string_wide);
    if (!recovery_string_empty(out))
        return out;
    string_assign(out, &document->title, string_wide);
    MfcDocTemplate *item = document->doc_template;
    if (!item)
        return out;
    MfcString extensions;
    MfcStringInit(&extensions);
    if (item->vtable->get_doc_string(item, &extensions, recovery_filter_extension) && !recovery_string_empty(&extensions)) {
        const WCHAR *first = extensions.characters + wcsspn(extensions.characters, L";");
        string_append_text(out, first, (int)wcscspn(first, L";"), string_wide);
    }
    MfcStringDestroy(&extensions);
    return out;
}

MfcString *__attribute__((thiscall)) MfcDataRecoveryHandlerGenerateAutosaveFileName(const MfcDataRecoveryHandler *handler,
                                                                                    MfcString *out,
                                                                                    const MfcString *document_name) {
    const WCHAR *text = document_name->characters;
    const WCHAR *slash = wcsrchr(text, L'\\');
    const WCHAR *file = slash ? slash + 1 : text;
    GUID guid = GUID_NULL;
    CoCreateGuid(&guid);
    MfcString unique;
    MfcStringInit(&unique);
    MfcStringFormatW(&unique, L"%08lX%04X%04x%02X%02X%02X%02X%02X%02X%02X%02X", guid.Data1, guid.Data2, guid.Data3,
                     guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
                     guid.Data4[6], guid.Data4[7]);
    handler->vtable->get_autosave_path(handler, out);
    recovery_append(out, L"\\");
    string_append_text(out, unique.characters, string_data(&unique)->length, string_wide);
    recovery_append(out, L".");
    recovery_append(out, file);
    MfcStringDestroy(&unique);
    return out;
}

MfcString *__attribute__((thiscall)) MfcDataRecoveryHandlerGetRecoveredDocumentTitle(const MfcDataRecoveryHandler *handler,
                                                                                     MfcString *out, const MfcString *title) {
    (void)handler;
    MfcString format;
    recovery_load(&format, mfc_ids_recovered_title);
    MfcStringInit(out);
    MfcStringFormatW(out, format.characters, title->characters);
    MfcStringDestroy(&format);
    return out;
}

MfcString *__attribute__((thiscall)) MfcDataRecoveryHandlerGetNormalDocumentTitle(const MfcDataRecoveryHandler *handler,
                                                                                  MfcString *out, MfcDocument *document) {
    MfcStringInit(out);
    recovery_document_lookup(&handler->title_by_document, document, out);
    return out;
}

void MfcDefault_ret_0(void);

static const MfcDataRecoveryHandlerVtable data_recovery_handler_vtable = {
    .runtime_class = (void *)MfcClassCObject,
    .destroy = (void *)data_recovery_handler_destroy,
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},
    .initialize = MfcDataRecoveryHandlerInitialize,
    .get_autosave_interval = MfcDataRecoveryHandlerGetAutosaveInterval,
    .set_autosave_interval = MfcDataRecoveryHandlerSetAutosaveInterval,
    .get_autosave_path = MfcDataRecoveryHandlerGetAutosavePath,
    .set_autosave_path = MfcDataRecoveryHandlerSetAutosavePath,
    .get_restart_identifier = MfcDataRecoveryHandlerGetRestartIdentifier,
    .set_restart_identifier = MfcDataRecoveryHandlerSetRestartIdentifier,
    .get_save_document_info_on_idle = MfcDataRecoveryHandlerGetSaveDocumentInfoOnIdle,
    .set_save_document_info_on_idle = MfcDataRecoveryHandlerSetSaveDocumentInfoOnIdle,
    .get_shutdown_by_restart_manager = MfcDataRecoveryHandlerGetShutdownByRestartManager,
    .set_shutdown_by_restart_manager = MfcDataRecoveryHandlerSetShutdownByRestartManager,
    .save_open_document_list = MfcDataRecoveryHandlerSaveOpenDocumentList,
    .read_open_document_list = MfcDataRecoveryHandlerReadOpenDocumentList,
    .autosave_document_info = MfcDataRecoveryHandlerAutosaveDocumentInfo,
    .autosave_all_document_info = MfcDataRecoveryHandlerAutosaveAllDocumentInfo,
    .create_document_info = MfcDataRecoveryHandlerCreateDocumentInfo,
    .update_document_info = MfcDataRecoveryHandlerUpdateDocumentInfo,
    .remove_document_info = MfcDataRecoveryHandlerRemoveDocumentInfo,
    .delete_autosaved_file = MfcDataRecoveryHandlerDeleteAutosavedFile,
    .delete_all_autosaved_files = MfcDataRecoveryHandlerDeleteAllAutosavedFiles,
    .reopen_previous_documents = MfcDataRecoveryHandlerReopenPreviousDocuments,
    .query_restore_autosaved_documents = MfcDataRecoveryHandlerQueryRestoreAutosavedDocuments,
    .restore_autosaved_documents = MfcDataRecoveryHandlerRestoreAutosavedDocuments,
    .get_document_list_name = MfcDataRecoveryHandlerGetDocumentListName,
    .generate_autosave_file_name = MfcDataRecoveryHandlerGenerateAutosaveFileName,
    .get_recovered_document_title = MfcDataRecoveryHandlerGetRecoveredDocumentTitle,
    .get_normal_document_title = MfcDataRecoveryHandlerGetNormalDocumentTitle,
};

// ---- CWinApp 的重新啟動與復原 ----

// 只在支援重新啟動或復原時建立一次；初始化失敗即刪除，之後不再嘗試。
MfcDataRecoveryHandler *__attribute__((thiscall)) MfcAppGetDataRecoveryHandler(MfcWinApp *app) {
    static BOOL attempted;
    const MfcWinAppVtable *table = mfc_app_vtable(app);
    const BOOL wanted = (table->supports_restart ? table->supports_restart : app_supports_restart)(app) ||
                        (table->supports_recovery ? table->supports_recovery : app_supports_recovery)(app);
    if (wanted && !attempted && !app->data_recovery_handler) {
        MfcDataRecoveryHandler *handler = MfcDataRecoveryHandlerConstruct(mfc_allocate(sizeof(MfcDataRecoveryHandler)),
                                                                          app->restart_support, app->autosave_interval);
        app->data_recovery_handler = handler;
        if (!handler->vtable->initialize(handler)) {
            handler->vtable->destroy(handler, 1);
            app->data_recovery_handler = NULL;
        }
    }
    attempted = TRUE;
    return app->data_recovery_handler;
}

BOOL __attribute__((thiscall)) MfcAppRestartInstance(MfcWinApp *app) {
    MfcDataRecoveryHandler *handler = mfc_app_vtable(app)->get_data_recovery_handler(app);
    if (!handler || !handler->vtable->read_open_document_list(handler))
        return FALSE;
    const BOOL reopened = handler->vtable->reopen_previous_documents(handler);
    handler->vtable->restore_autosaved_documents(handler);
    return reopened;
}

static FARPROC recovery_kernel_proc(const char *name) {
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    return kernel ? GetProcAddress(kernel, name) : NULL;
}

// 重新啟動管理員要求復原時保存開啟中的文件清單，並回報復原完成與否。
DWORD __attribute__((thiscall)) MfcAppApplicationRecoveryCallback(MfcWinApp *app, void *context) {
    (void)context;
    typedef HRESULT (WINAPI *RecoveryInProgress)(BOOL *);
    typedef void (WINAPI *RecoveryFinished)(BOOL);
    const RecoveryInProgress in_progress = (RecoveryInProgress)(void *)recovery_kernel_proc("ApplicationRecoveryInProgress");
    BOOL cancelled = FALSE;
    if (!in_progress || FAILED(in_progress(&cancelled)) || cancelled)
        return 0;
    BOOL completed = TRUE;
    MfcDataRecoveryHandler *handler = mfc_app_vtable(app)->get_data_recovery_handler(app);
    if (handler)
        completed = handler->vtable->save_open_document_list(handler);
    const RecoveryFinished finished = (RecoveryFinished)(void *)recovery_kernel_proc("ApplicationRecoveryFinished");
    if (finished)
        finished(completed);
    return 0;
}
