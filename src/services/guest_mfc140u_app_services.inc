// CRecentFileList、CWinApp 的印表機選取／殼層命令／說明／工作列／AppID，以及 _AFX_D2D_STATE。
// 依 x86 MFC 14 的 ABI 實作；殼層、D2D 與 DirectWrite 入口在首次需要時才動態載入。

enum {
    recent_entry_extra = 10,
    recent_display_default = 30,
    recent_mnemonic_cycle = 16,
    recent_shard_pidl = 1,
    recent_shard_path = 3,
    recent_shard_app_id_item = 4,
    recent_shard_app_id_pidl = 5,
    recent_shard_link = 6,
    recent_shard_app_id_link = 7,
    app_policy_no_recent_docs = 0x20,
    app_print_setup_flags = PD_ALLPAGES | PD_USEDEVMODECOPIES | PD_NOPAGENUMS | PD_HIDEPRINTTOFILE | PD_NOSELECTION,
    app_id_file_new = 0xe100,
    app_idp_unregister_done = 0xf10b,
    app_idp_unregister_failed = 0xf10c,
    app_hid_failed_to_launch_help = 0x3f107,
    app_wm_kick_idle = 0x36a,
};

// SHARDAPPIDINFO、SHARDAPPIDINFOIDLIST 與 SHARDAPPIDINFOLINK 的配置相同：物件指標後接 AppID。
typedef struct MfcRecentAppIdInfo {
    void *object;
    LPCWSTR app_id;
} MfcRecentAppIdInfo;

typedef void (WINAPI *MfcAddRecentDocumentProc)(UINT, LPCVOID);
typedef HRESULT (WINAPI *MfcSetAppUserModelIdProc)(PCWSTR);

static const MfcRecentFilesVtable recent_files_vtable;

// operator new 在新處理常式放棄時回傳 NULL；這裡的配置失敗一律擲出記憶體例外。
static void *app_services_allocate(size_t size) {
    void *block = MfcOperatorNew(size);
    if (!block)
        AfxThrowMemoryException();
    return block;
}

static BOOL recent_empty(const MfcString *string) { return string_data(string)->length == 0; }

static BOOL recent_windows7(void) {
    const MfcWinApp *app = current_app();
    return app && app->windows7;
}

static void recent_shell_add(UINT flags, const void *data) {
    static FARPROC procedure;
    static LONG resolved;
    const MfcAddRecentDocumentProc add = (MfcAddRecentDocumentProc)(void *)common_resolve(
        &procedure, &resolved, L"shell32.dll", "SHAddToRecentDocs");
    if (add)
        add(flags, data);
}

static void recent_shell_add_app_id(UINT flags, void *object, LPCWSTR app_id) {
    if (!recent_windows7())
        return;
    MfcRecentAppIdInfo info = {object, app_id ? app_id : L""};
    recent_shell_add(flags, &info);
}

// ---- CRecentFileList ----

MfcRecentFiles *MFC_THISCALL MfcRecentFilesConstruct(MfcRecentFiles *list, UINT start, LPCWSTR section,
                                                     LPCWSTR entry_format, int size, int max_display_length) {
    list->vtable = &recent_files_vtable;
    string_init_text(&list->section, NULL);
    string_init_text(&list->entry_format, NULL);
    string_init_text(&list->original_text, NULL);
    list->paths = NULL;
    list->count = 0;
    if (size < 0 || (size_t)size > (SIZE_MAX - sizeof(INT_PTR)) / sizeof(MfcString))
        AfxThrowInvalidArgException();
    INT_PTR *block = app_services_allocate(sizeof(INT_PTR) + (size_t)size * sizeof(MfcString));
    *block = size;
    list->paths = (MfcString *)(block + 1);
    for (int index = 0; index < size; ++index)
        string_init_text(&list->paths[index], NULL);
    list->count = size;
    list->start = start;
    string_assign_pointer(&list->section, section);
    string_assign_pointer(&list->entry_format, entry_format);
    list->max_display_length = max_display_length;
    return list;
}

void MFC_THISCALL MfcRecentFilesDestruct(MfcRecentFiles *list) {
    list->vtable = &recent_files_vtable;
    if (list->paths) {
        INT_PTR *block = (INT_PTR *)list->paths - 1;
        for (INT_PTR index = *block; index-- > 0;)
            MfcStringDestroy(&list->paths[index]);
        MfcOperatorDelete(block);
        list->paths = NULL;
    }
    MfcStringDestroy(&list->original_text);
    MfcStringDestroy(&list->entry_format);
    MfcStringDestroy(&list->section);
}

static MfcRecentFiles *MFC_THISCALL recent_files_delete(MfcRecentFiles *list, UINT flags) {
    return object_delete(list, flags, (MfcObjectDestructor)MfcRecentFilesDestruct, sizeof(*list));
}

// Add(LPCTSTR)：存完整路徑；已在清單中的項目移到最前面，否則擠掉最後一項。
void MFC_THISCALL MfcRecentFilesAdd(MfcRecentFiles *list, LPCWSTR path) {
    if (!path || string_length(path, string_wide) >= MAX_PATH)
        AfxThrowFileException(file_bad_path, -1, NULL);
    WCHAR full[MAX_PATH];
    if (!file_full_path(full, path, NULL))
        copy_truncated(full, MAX_PATH, path);
    int index = 0;
    while (index < list->count - 1 && !AfxComparePath(list->paths[index].characters, full))
        ++index;
    for (; index > 0; --index)
        string_assign(&list->paths[index], &list->paths[index - 1], string_wide);
    if (list->count > 0)
        string_assign_pointer(&list->paths[0], full);
    recent_shell_add(recent_shard_path, path);
}

void MFC_THISCALL MfcRecentFilesAddItem(MfcRecentFiles *list, IShellItem *item, LPCWSTR app_id) {
    (void)list;
    if (item)
        recent_shell_add_app_id(recent_shard_app_id_item, item, app_id);
}

void MFC_THISCALL MfcRecentFilesAddIdList(MfcRecentFiles *list, LPITEMIDLIST id_list, LPCWSTR app_id) {
    (void)list;
    recent_shell_add_app_id(recent_shard_app_id_pidl, id_list, app_id);
}

// 沒有 AppID 時依 SHAddToRecentDocs 的契約以 SHARD_LINK 直接傳 IShellLink。
void MFC_THISCALL MfcRecentFilesAddLink(MfcRecentFiles *list, IShellLinkW *link, LPCWSTR app_id) {
    (void)list;
    if (!link || !recent_windows7())
        return;
    if (app_id && *app_id)
        recent_shell_add_app_id(recent_shard_app_id_link, link, app_id);
    else
        recent_shell_add(recent_shard_link, link);
}

// Add(LPCTSTR, LPCTSTR)：Windows 7 以上另以殼層項目登錄到指定 AppID 的跳躍清單。
void MFC_THISCALL MfcRecentFilesAddWithAppId(MfcRecentFiles *list, LPCWSTR path, LPCWSTR app_id) {
    list->vtable->add(list, path);
    if (!recent_windows7())
        return;
    IShellItem *item = NULL;
    if (FAILED(common_create_shell_item(path, &common_iid_shell_item, (void **)&item)) || !item)
        AfxThrowInvalidArgException();
    MfcRecentFilesAddItem(list, item, app_id);
    item->lpVtbl->Release(item);
}

void MFC_THISCALL MfcRecentFilesRemove(MfcRecentFiles *list, int index) {
    if (index < 0 || index >= list->count)
        AfxThrowInvalidArgException();
    string_empty(&list->paths[index], string_wide);
    for (; index < list->count - 1; ++index)
        string_assign(&list->paths[index], &list->paths[index + 1], string_wide);
    string_empty(&list->paths[index], string_wide);
}

// 縮短顯示路徑：保留磁碟（含第一層目錄）或 UNC 共用名稱，中間以 \... 取代，盡量保留靠近檔名的目錄。
static void recent_abbreviate(WCHAR *path, int limit, BOOL at_least_name) {
    const int full = string_length(path, string_wide);
    const int name_length = (int)AfxGetFileName(path, NULL, 0) - 1;
    const WCHAR *name = path + (full - name_length);
    if (limit >= full)
        return;
    if (limit < name_length) {
        if (at_least_name)
            string_move(path, name, ((size_t)name_length + 1) * sizeof(WCHAR));
        else
            path[0] = 0;
        return;
    }
    const WCHAR *cursor = path + (full < 2 ? full : 2);
    if (path[0] == '\\' && path[1] == '\\')
        while (*cursor && *cursor != '\\')
            ++cursor;
    if (full - name_length > 3 && *cursor) {
        ++cursor;
        while (*cursor && *cursor != '\\')
            ++cursor;
    }
    const int volume = (int)(cursor - path);
    if (!*cursor || limit < volume + 5 + name_length) {
        string_move(path, name, ((size_t)name_length + 1) * sizeof(WCHAR));
        return;
    }
    while (volume + 4 + string_length(cursor, string_wide) > limit) {
        do
            ++cursor;
        while (*cursor && *cursor != '\\');
        if (!*cursor) {
            string_move(path, name, ((size_t)name_length + 1) * sizeof(WCHAR));
            return;
        }
    }
    const int tail = string_length(cursor, string_wide);
    static const WCHAR ellipsis[] = L"\\...";
    // cursor 一定位於 path + volume + 4 之後，先搬尾段再寫入省略號不會互相覆蓋。
    string_move(path + volume + 4, cursor, ((size_t)tail + 1) * sizeof(WCHAR));
    string_move(path + volume, ellipsis, 4 * sizeof(WCHAR));
}

BOOL MFC_THISCALL MfcRecentFilesGetDisplayName(const MfcRecentFiles *list, MfcString *out, int index,
                                               LPCWSTR current_directory, int current_length, BOOL at_least_name) {
    if (index < 0 || index >= list->count)
        AfxThrowInvalidArgException();
    const MfcString *entry = &list->paths[index];
    const int length = string_data(entry)->length;
    if (!current_directory || !length)
        return FALSE;
    WCHAR *buffer = string_prepare(out, length + 1, string_wide);
    if (!buffer)
        AfxThrowMemoryException();
    copy_truncated(buffer, (UINT)length + 1, entry->characters);
    const int directory_length = length - ((int)AfxGetFileName(buffer, NULL, 0) - 1);
    WCHAR title[MAX_PATH];
    if (directory_length == current_length) {
        const WCHAR saved = buffer[current_length];
        buffer[current_length] = 0;
        const BOOL same_directory = AfxComparePath(current_directory, buffer);
        buffer[current_length] = saved;
        if (same_directory) {
            // 目前目錄下的檔案只顯示標題。
            AfxGetFileTitle(buffer + current_length, title, MAX_PATH);
            copy_truncated(buffer, (UINT)length + 1, title);
            string_release_buffer(out, -1, string_wide);
            return TRUE;
        }
    }
    if (list->max_display_length != -1) {
        AfxGetFileTitle(buffer + directory_length, title, MAX_PATH);
        copy_truncated(buffer + directory_length, (UINT)(length - directory_length) + 1, title);
        recent_abbreviate(buffer, list->max_display_length, at_least_name);
    }
    string_release_buffer(out, -1, string_wide);
    return TRUE;
}

static WCHAR *recent_entry_buffer(const MfcRecentFiles *list, int *capacity) {
    *capacity = string_data(&list->entry_format)->length + recent_entry_extra;
    return app_services_allocate((size_t)*capacity * sizeof(WCHAR));
}

void MFC_THISCALL MfcRecentFilesReadList(MfcRecentFiles *list) {
    int capacity;
    WCHAR *entry = recent_entry_buffer(list, &capacity);
    MfcWinApp *app = current_app();
    for (int index = 0; index < list->count; ++index) {
        swprintf_s(entry, (size_t)capacity, list->entry_format.characters, index + 1);
        MfcString value;
        mfc_app_get_profile_string_wide(app, &value, list->section.characters, entry, L"");
        string_assign(&list->paths[index], &value, string_wide);
        MfcStringDestroy(&value);
    }
    MfcOperatorDelete(entry);
}

// 先刪除整個區段，再依序寫回非空項目。
void MFC_THISCALL MfcRecentFilesWriteList(MfcRecentFiles *list) {
    int capacity;
    WCHAR *entry = recent_entry_buffer(list, &capacity);
    MfcWinApp *app = current_app();
    mfc_app_write_profile_string_wide(app, list->section.characters, NULL, NULL);
    for (int index = 0; index < list->count; ++index) {
        swprintf_s(entry, (size_t)capacity, list->entry_format.characters, index + 1);
        if (!recent_empty(&list->paths[index]))
            mfc_app_write_profile_string_wide(app, list->section.characters, entry, list->paths[index].characters);
    }
    MfcOperatorDelete(entry);
}

// 選單項目：&1～&9、1&0，之後只顯示數字；檔名中的 & 重複一次避免變成助憶鍵。
static void recent_insert_menu_item(const MfcRecentFiles *list, MfcCommandUi *ui, int position, const MfcString *name) {
    const UINT number = ((list->start + (UINT)position) % recent_mnemonic_cycle) + 1;
    WCHAR prefix[10];
    if (number > 10)
        swprintf_s(prefix, ARRAYSIZE(prefix), L"%u ", number);
    else if (number == 10)
        copy_truncated(prefix, ARRAYSIZE(prefix), L"1&0 ");
    else
        swprintf_s(prefix, ARRAYSIZE(prefix), L"&%u ", number);
    const int prefix_length = string_length(prefix, string_wide), length = string_data(name)->length;
    WCHAR *text = app_services_allocate(((size_t)prefix_length + 2 * (size_t)length + 1) * sizeof(WCHAR));
    string_move(text, prefix, (size_t)prefix_length * sizeof(WCHAR));
    WCHAR *at = text + prefix_length;
    for (const WCHAR *source = name->characters; *source; ++source) {
        if (*source == '&')
            *at++ = '&';
        *at++ = *source;
    }
    *at = 0;
    InsertMenuW(ui->menu->handle, ui->index++, MF_STRING | MF_BYPOSITION, ui->id++, text);
    MfcOperatorDelete(text);
}

void MFC_THISCALL MfcRecentFilesUpdateMenu(MfcRecentFiles *list, MfcCommandUi *ui) {
    if (!ui)
        AfxThrowInvalidArgException();
    if (recent_empty(&list->original_text) && ui->menu)
        MfcMenuGetMenuString(ui->menu, ui->id, &list->original_text, MF_BYCOMMAND);
    if (list->count <= 0 || recent_empty(&list->paths[0])) {
        // 清單為空：還原原本的選單文字並停用。
        if (!recent_empty(&list->original_text))
            ui->vtable->set_text(ui, list->original_text.characters);
        ui->vtable->enable(ui, FALSE);
        return;
    }
    if (!ui->menu)
        return;
    const HMENU menu = ui->menu->handle;
    for (int index = 0; index < list->count; ++index)
        DeleteMenu(menu, ui->id + (UINT)index, MF_BYCOMMAND);
    WCHAR directory[MAX_PATH + 1];
    const DWORD got = GetCurrentDirectoryW(MAX_PATH, directory);
    if (!got || got >= MAX_PATH)
        return;
    directory[got] = '\\';
    directory[got + 1] = 0;
    MfcString name;
    string_init_text(&name, NULL);
    for (int index = 0; index < list->count; ++index) {
        if (!list->vtable->get_display_name(list, &name, index, directory, (int)got + 1, TRUE))
            break;
        recent_insert_menu_item(list, ui, index, &name);
    }
    MfcStringDestroy(&name);
    --ui->index;
    ui->index_max = (UINT)GetMenuItemCount(menu);
    ui->enable_changed = TRUE;
}

static const MfcRecentFilesVtable recent_files_vtable = {
    .remove = MfcRecentFilesRemove, .add_app = MfcRecentFilesAddWithAppId, .add = MfcRecentFilesAdd,
    .get_display_name = MfcRecentFilesGetDisplayName, .update_menu = MfcRecentFilesUpdateMenu,
    .read_list = MfcRecentFilesReadList, .write_list = MfcRecentFilesWriteList, .destroy = recent_files_delete,
};

// ---- CWinApp：最近檔案清單與預覽頁數 ----

void MFC_THISCALL MfcAppLoadStdProfileSettings(MfcWinApp *app, UINT max_recent) {
    if (max_recent && !(app->policies & app_policy_no_recent_docs)) {
        if (max_recent > INT_MAX)
            AfxThrowInvalidArgException();
        MfcRecentFiles *list = app_services_allocate(sizeof(*list));
        MfcRecentFilesConstruct(list, 0, L"Recent File List", L"File%d", (int)max_recent, recent_display_default);
        delete_owned_object(&app->recent_files, 7);
        app->recent_files = list;
        list->vtable->read_list(list);
    }
    app->preview_pages = mfc_app_vtable(app)->get_profile_int(app, MFC_APP_TEXT("Settings"), MFC_APP_TEXT("PreviewPages"), 0);
}

void MFC_THISCALL MfcAppSaveStdProfileSettings(MfcWinApp *app) {
    MfcRecentFiles *list = app->recent_files;
    if (list)
        list->vtable->write_list(list);
    if (app->preview_pages)
        mfc_app_vtable(app)->write_profile_int(app, MFC_APP_TEXT("Settings"), MFC_APP_TEXT("PreviewPages"), (int)app->preview_pages);
}

// ---- CWinApp：印表機選取 ----

static void app_free_global(HGLOBAL *slot) {
    if (*slot) {
        AfxGlobalFree(*slot);
        *slot = NULL;
    }
}

static BOOL app_same_device(const DEVNAMES *current, HGLOBAL other) {
    const DEVNAMES *names = other ? GlobalLock(other) : NULL;
    if (!names)
        return FALSE;
    const WCHAR *left = (const WCHAR *)current, *right = (const WCHAR *)names;
    const BOOL same = lstrcmpW(left + current->wDriverOffset, right + names->wDriverOffset) == 0 &&
                      lstrcmpW(left + current->wDeviceOffset, right + names->wDeviceOffset) == 0 &&
                      lstrcmpW(left + current->wOutputOffset, right + names->wOutputOffset) == 0;
    GlobalUnlock(other);
    return same;
}

// UpdatePrinterSelection：設定跟隨系統預設印表機時，預設印表機變更就改用新的設定。
void MFC_THISCALL MfcAppUpdatePrinterSelection(MfcWinApp *app, BOOL force_defaults) {
    MfcPrintDialog dialog;
    if (!force_defaults && app->device_names) {
        const DEVNAMES *names = GlobalLock(app->device_names);
        if (!names)
            AfxThrowInvalidArgException();
        if (!(names->wDefault & DN_DEFAULTPRN)) {
            GlobalUnlock(app->device_names);
            return;
        }
        MfcPrintDialogConstruct(&dialog, TRUE, app_print_setup_flags, NULL);
        if (MfcPrintDialogGetDefaults(&dialog)) {
            PRINTDLGW *pd = dialog.pd;
            const BOOL same = pd->hDevNames && app_same_device(names, pd->hDevNames);
            GlobalUnlock(app->device_names);
            if (same) {
                AfxGlobalFree(pd->hDevMode);
                AfxGlobalFree(pd->hDevNames);
            } else {
                // 沒有印表機或預設印表機已變更：改用新的預設值（可能為 NULL）。
                app_free_global(&app->device_mode);
                app_free_global(&app->device_names);
                app->device_mode = pd->hDevMode;
                app->device_names = pd->hDevNames;
            }
        } else {
            GlobalUnlock(app->device_names);
        }
        MfcCommonDialogDestruct(&dialog.dialog);
        return;
    }
    MfcPrintDialogConstruct(&dialog, TRUE, app_print_setup_flags, NULL);
    MfcPrintDialogGetDefaults(&dialog);
    app_free_global(&app->device_mode);
    app_free_global(&app->device_names);
    app->device_mode = dialog.pd->hDevMode;
    app->device_names = dialog.pd->hDevNames;
    MfcCommonDialogDestruct(&dialog.dialog);
}

BOOL MFC_THISCALL MfcAppGetPrinterDeviceDefaults(MfcWinApp *app, PRINTDLGW *pd) {
    MfcAppUpdatePrinterSelection(app, app->device_names == NULL);
    if (!app->device_names)
        return FALSE;
    if (!pd)
        AfxThrowInvalidArgException();
    pd->hDevNames = app->device_names;
    pd->hDevMode = app->device_mode;
    return TRUE;
}

int MFC_THISCALL MfcAppDoPrintDialog(MfcWinApp *app, MfcPrintDialog *dialog) {
    if (!dialog)
        AfxThrowInvalidArgException();
    MfcAppUpdatePrinterSelection(app, FALSE);
    PRINTDLGW *pd = dialog->pd;
    pd->hDevMode = app->device_mode;
    pd->hDevNames = app->device_names;
    const MfcDialogVtable *table = (const MfcDialogVtable *)dialog->dialog.window.vtable;
    int result;
    while ((result = (int)table->do_modal(&dialog->dialog)) != IDOK) {
        if (result == IDCANCEL)
            break;
        const DWORD error = CommDlgExtendedError();
        if (error != PDERR_DNDMMISMATCH && error != PDERR_PRINTERNOTFOUND && error != PDERR_DEFAULTDIFFERENT)
            return result;
        // 選取的印表機已失效：清除後改用預設印表機重試；已經沒有可清除的設定就不再重試。
        if (!pd->hDevNames && !pd->hDevMode)
            return result;
        app_free_global(&pd->hDevNames);
        app->device_names = NULL;
        app_free_global(&pd->hDevMode);
        app->device_mode = NULL;
    }
    app->device_mode = pd->hDevMode;
    app->device_names = pd->hDevNames;
    return result;
}

void MFC_THISCALL MfcAppOnFilePrintSetup(MfcWinApp *app) {
    MfcPrintDialog dialog;
    MfcPrintDialogConstruct(&dialog, TRUE, app_print_setup_flags, NULL);
    MfcAppDoPrintDialog(app, &dialog);
    MfcCommonDialogDestruct(&dialog.dialog);
}

void MFC_THISCALL MfcAppSelectPrinter(MfcWinApp *app, HANDLE names, HANDLE mode, BOOL free_old) {
    if (app->device_names != names) {
        if (app->device_names && free_old)
            AfxGlobalFree(app->device_names);
        app->device_names = names;
    }
    if (app->device_mode != mode) {
        if (app->device_mode && free_old)
            AfxGlobalFree(app->device_mode);
        app->device_mode = mode;
    }
}

BOOL MFC_THISCALL MfcAppCreatePrinterDC(MfcWinApp *app, MfcDC *dc) {
    const HDC handle = AfxCreateDC(app->device_names, app->device_mode);
    if (!handle)
        return FALSE;
    MfcDCDeleteDC(dc);
    return MfcDCAttach(dc, handle);
}

// ---- CWinApp：殼層命令 ----

BOOL MFC_THISCALL MfcAppProcessShellCommand(MfcWinApp *app, MfcCommandLineInfo *info) {
    const MfcWinAppVtable *table = mfc_app_vtable(app);
    switch (info->command) {
    case mfc_shell_restart: {
        // 以命令列的識別碼重新登錄重新啟動管理員；RestartInstance 失敗時改走新增文件。
#ifdef MFC_ANSI_APP
        MfcString identifier;
        MfcStringInitOtherCountA(&identifier, info->restart_identifier.characters, string_data(&info->restart_identifier)->length);
        table->register_default_restart(app, table->supports_recovery(app), &identifier);
        MfcStringDestroy(&identifier);
#else
        table->register_default_restart(app, table->supports_recovery(app), &info->restart_identifier);
#endif
        if (table->restart_instance(app))
            return TRUE;
    }
        // fallthrough
    case mfc_shell_new: {
        MfcWinThread *module_app = AfxGetModuleState()->application;
        if (!module_app || !module_app->vtable->on_command_message(module_app, app_id_file_new, 0, NULL, NULL))
            MfcAppOnFileNew(app);
        return app->thread.main_window != NULL;
    }
    case mfc_shell_open:
        return mfc_app_open_document_wide(app, info->file_name.characters) != NULL;
    case mfc_shell_print:
    case mfc_shell_print_to:
        app->show_command = SW_HIDE;
        if (mfc_app_open_document_wide(app, info->file_name.characters)) {
            app->command_info = info;
            if (!app->thread.main_window)
                AfxThrowInvalidArgException();
            SendMessageW(app->thread.main_window->handle, WM_COMMAND, mfc_direct_print_id, 0);
            app->command_info = NULL;
        }
        return FALSE;
    case mfc_shell_dde:
        return TRUE;
    case mfc_shell_dde_no_show:
        // DDE 命令稍後才送達：暫存原本的顯示方式，視窗先隱藏。
        app->command_info = (MfcCommandLineInfo *)(INT_PTR)app->show_command;
        app->show_command = SW_HIDE;
        return TRUE;
    case mfc_shell_register:
    case mfc_shell_unregister:
        if (info->command == mfc_shell_register) {
            table->register_app(app);
        } else {
            const BOOL done = table->unregister_app(app);
            if (!info->run_embedded)
                MfcAfxMessageBoxResource(done ? app_idp_unregister_done : app_idp_unregister_failed, MB_OK, (UINT)-1);
        }
        // 只做登錄就結束；標成取消登錄，讓 ExitInstance 不寫回設定。
        if (!app->command_info) {
            MfcCommandLineInfo *marker = app_services_allocate(sizeof(*marker));
            MfcCommandLineInit(marker);
            marker->command = mfc_shell_unregister;
            app->command_info = marker;
        }
        return FALSE;
    default:
        return TRUE;
    }
}

// ---- CWinApp：說明命令 ----

void MFC_THISCALL MfcAppOnHelp(MfcWinApp *app) {
    if (app->prompt_context) {
        if (app->prompt_context != app_hid_failed_to_launch_help)
            mfc_app_vtable(app)->win_help_internal(app, app->prompt_context, HELP_CONTEXT);
        return;
    }
    MfcWindow *main = view_main_window();
    if (!main)
        AfxThrowInvalidArgException();
    if (is_frame_window(main))
        MfcFrameWindowOnHelp((MfcFrameWindow *)main);
    else
        MfcWindowOnHelp(main);
}

void MFC_THISCALL MfcAppOnHelpIndex(MfcWinApp *app) { mfc_app_vtable(app)->win_help_internal(app, 0, HELP_INDEX); }

void MFC_THISCALL MfcAppOnHelpFinder(MfcWinApp *app) { mfc_app_vtable(app)->win_help_internal(app, 0, HELP_FINDER); }

void MFC_THISCALL MfcAppOnHelpUsing(MfcWinApp *app) {
    mfc_app_vtable(app)->win_help_internal(app, 0, HELP_HELPONHELP);
}

void MFC_THISCALL MfcAppOnContextHelp(MfcWinApp *app) {
    app->help_mode = TRUE;
    MfcWindow *main = view_main_window();
    if (!main || !is_frame_window(main))
        AfxThrowInvalidArgException();
    MfcFrameWindow *frame = (MfcFrameWindow *)main;
    MfcFrameWindowOnContextHelp(frame);
    app->help_mode = frame->help_mode;
    PostMessageW(main->handle, app_wm_kick_idle, 0, 0);
}

// ---- CWinApp：工作列、內嵌啟動與 AppID ----

BOOL MFC_THISCALL MfcAppEnableTaskbarInteraction(MfcWinApp *app, BOOL enable) {
    if (view_main_window())
        return FALSE;
    app->taskbar_enabled = enable;
    return TRUE;
}

void MFC_THISCALL MfcAppReleaseTaskBarRefs(MfcWinApp *app) {
    app->taskbar_enabled = FALSE;
    if (app->taskbar) {
        app->taskbar->lpVtbl->Release(app->taskbar);
        app->taskbar = NULL;
    }
    if (app->taskbar3) {
        app->taskbar3->lpVtbl->Release(app->taskbar3);
        app->taskbar3 = NULL;
    }
}

// 找到 -option 或 /option（區分大小寫）就從命令列移除，與 OLE 伺服器的 /Embedding、/Automation 處理相同。
static BOOL app_take_option(MfcAppChar *command_line, const MfcAppChar *option) {
    if (!command_line)
        return FALSE;
    const int option_length = string_length(option, sizeof(*option));
    for (MfcAppChar *at = command_line; *at; at = MFC_APP_VARIANT(CharNext)(at)) {
        if (*at != '-' && *at != '/')
            continue;
        int matched = 0;
        while (matched < option_length && at[1 + matched] == option[matched])
            ++matched;
        if (matched == option_length) {
            const int rest = string_length(at, sizeof(*at)) - 1 - option_length;
            string_move(at, at + 1 + option_length, ((size_t)rest + 1) * sizeof(*at));
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL app_run_with_option(MfcWinApp *app, const MfcAppChar *option) {
    if (!app_take_option(app->command_line, option))
        return FALSE;
    AfxGetModuleState()->user_control = FALSE;
    return TRUE;
}

BOOL MFC_THISCALL MfcAppRunEmbedded(MfcWinApp *app) { return app_run_with_option(app, MFC_APP_TEXT("Embedding")); }

BOOL MFC_THISCALL MfcAppRunAutomated(MfcWinApp *app) { return app_run_with_option(app, MFC_APP_TEXT("Automation")); }

// SetAppID：系統支援明確 AppUserModelID 時才記下並套用到目前程序；字串由呼叫端持有。
void MFC_THISCALL MfcAppSetAppID(MfcWinApp *app, const MfcAppChar *id) {
    static FARPROC procedure;
    static LONG resolved;
    const MfcSetAppUserModelIdProc set = (MfcSetAppUserModelIdProc)(void *)common_resolve(
        &procedure, &resolved, L"shell32.dll", "SetCurrentProcessExplicitAppUserModelID");
    if (!set)
        return;
    app->app_id = id;
    MfcString converted = {0};
    set(mfc_app_text_to_wide(&converted, id));
    mfc_app_text_release(&converted);
}

// ---- _AFX_D2D_STATE：D2D、DirectWrite 與 WIC 工廠（硬體加速繪製） ----

typedef struct MfcD2DState MfcD2DState;
typedef struct MfcD2DStateVtable {
    MfcD2DState *(MFC_THISCALL *destroy)(MfcD2DState *, UINT);
} MfcD2DStateVtable;

struct MfcD2DState {
    const MfcD2DStateVtable *vtable;
    HMODULE d2d1, dwrite;
    IUnknown *d2d_factory, *write_factory, *wic_factory;
    FARPROC make_rotate_matrix;
    BOOL initialized, com_initialized;
};
_Static_assert(sizeof(MfcD2DState) == 0x24 && offsetof(MfcD2DState, d2d_factory) == 0x0c &&
               offsetof(MfcD2DState, initialized) == 0x1c && offsetof(MfcD2DState, com_initialized) == 0x20,
               "x86 _AFX_D2D_STATE");

typedef HRESULT (WINAPI *MfcD2DCreateFactoryProc)(int, const GUID *, const void *, void **);
typedef HRESULT (WINAPI *MfcDWriteCreateFactoryProc)(int, const GUID *, IUnknown **);

static const GUID d2d_iid_factory = {0x06152247, 0x6f50, 0x465a, {0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07}};
static const GUID d2d_iid_write_factory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};
static const GUID d2d_clsid_wic_factory1 = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const GUID d2d_iid_wic_factory = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};

// CNoTrackObject：以 LocalAlloc 配置並清為零，不經 MFC 的除錯配置追蹤。
void *WINAPI MfcNoTrackObjectNew(size_t size) {
    void *block = LocalAlloc(LPTR, size);
    if (!block)
        AfxThrowMemoryException();
    return block;
}

void WINAPI MfcNoTrackObjectDelete(void *block) {
    if (block)
        LocalFree(block);
}

static const MfcD2DStateVtable d2d_state_vtable;

MfcD2DState *MFC_THISCALL MfcD2DStateConstruct(MfcD2DState *state) {
    *state = (MfcD2DState){.vtable = &d2d_state_vtable};
    return state;
}

static void d2d_release(IUnknown **slot) {
    if (*slot) {
        (*slot)->lpVtbl->Release(*slot);
        *slot = NULL;
    }
}

void MFC_THISCALL MfcD2DStateReleaseRefs(MfcD2DState *state) {
    if (state->initialized) {
        d2d_release(&state->d2d_factory);
        d2d_release(&state->write_factory);
        d2d_release(&state->wic_factory);
        if (state->d2d1) {
            FreeLibrary(state->d2d1);
            state->d2d1 = NULL;
        }
        if (state->dwrite) {
            FreeLibrary(state->dwrite);
            state->dwrite = NULL;
        }
        state->initialized = FALSE;
    }
    if (state->com_initialized) {
        CoUninitialize();
        state->com_initialized = FALSE;
    }
}

void MFC_THISCALL MfcD2DStateDestruct(MfcD2DState *state) {
    state->vtable = &d2d_state_vtable;
    MfcD2DStateReleaseRefs(state);
}

static MfcD2DState *MFC_THISCALL d2d_state_delete(MfcD2DState *state, UINT flags) {
    MfcD2DStateDestruct(state);
    if (flags & 1)
        MfcNoTrackObjectDelete(state);
    return state;
}

static const MfcD2DStateVtable d2d_state_vtable = {d2d_state_delete};

// InitD2D：建立 D2D 與 DirectWrite 工廠（DirectWrite 或 WIC 不可用時仍可只用 D2D）。
BOOL MFC_THISCALL MfcD2DStateInit(MfcD2DState *state, int factory_type, int write_factory_type) {
    if (state->initialized)
        return TRUE;
    if (!state->com_initialized) {
        if (FAILED(CoInitialize(NULL)))
            return FALSE;
        state->com_initialized = TRUE;
    }
    state->d2d1 = LoadLibraryW(L"D2D1.dll");
    if (!state->d2d1)
        return FALSE;
    const MfcD2DCreateFactoryProc create = (MfcD2DCreateFactoryProc)(void *)GetProcAddress(state->d2d1, "D2D1CreateFactory");
    if (create && FAILED(create(factory_type, &d2d_iid_factory, NULL, (void **)&state->d2d_factory))) {
        state->d2d_factory = NULL;
        return FALSE;
    }
    state->make_rotate_matrix = GetProcAddress(state->d2d1, "D2D1MakeRotateMatrix");
    state->dwrite = LoadLibraryW(L"DWrite.dll");
    if (state->dwrite) {
        const MfcDWriteCreateFactoryProc write = (MfcDWriteCreateFactoryProc)(void *)GetProcAddress(
            state->dwrite, "DWriteCreateFactory");
        if (write && FAILED(write(write_factory_type, &d2d_iid_write_factory, &state->write_factory)))
            state->write_factory = NULL;
    }
    if (FAILED(CoCreateInstance(&d2d_clsid_wic_factory1, NULL, CLSCTX_INPROC_SERVER, &d2d_iid_wic_factory,
                                (void **)&state->wic_factory)))
        state->wic_factory = NULL;
    state->initialized = TRUE;
    return TRUE;
}

static MfcD2DState *d2d_process_state;

// AfxGetD2DState 與 CProcessLocal<_AFX_D2D_STATE>::operator->：整個程序共用一份，首次使用時建立。
MfcD2DState *WINAPI MfcAfxGetD2DState(void) {
    MfcD2DState *state = __atomic_load_n(&d2d_process_state, __ATOMIC_ACQUIRE);
    if (state)
        return state;
    MfcD2DState *created = MfcD2DStateConstruct(MfcNoTrackObjectNew(sizeof(*created)));
    MfcD2DState *expected = NULL;
    if (__atomic_compare_exchange_n(&d2d_process_state, &expected, created, FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        return created;
    d2d_state_delete(created, 1);
    return expected;
}

BOOL MFC_THISCALL MfcAppEnableD2DSupport(MfcWinApp *app, int factory_type, int write_factory_type) {
    (void)app;
    MfcD2DState *state = MfcAfxGetD2DState();
    if (!state || state->initialized)
        return FALSE;
    return MfcD2DStateInit(state, factory_type, write_factory_type);
}
