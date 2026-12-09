// CDocument、CMirrorFile 與 AfxOleLockApp 家族（x86 MFC 14）。
// CDocument 尾端內嵌 IInitializeWithStream、IPreviewHandler、IPreviewHandlerVisuals、IObjectWithSite 與 IOleWindow
// 五個 COM 部件；殼層預覽／搜尋處理常式經 CCmdTarget 的介面對應表取得它們，部件方法都在文件所屬模組狀態下執行。

enum {
    mfc_ids_save_file = 0xf001, mfc_ids_untitled = 0xf003, mfc_ids_save_file_copy = 0xf004,
    mfc_idp_failed_to_open_doc = 0xf101, mfc_idp_failed_to_save_doc = 0xf102, mfc_idp_ask_to_save = 0xf103,
    mfc_idp_failed_invalid_format = 0xf120, mfc_idp_failed_invalid_path = 0xf121, mfc_idp_failed_disk_full = 0xf122,
    mfc_idp_failed_access_read = 0xf123,
    mfc_idp_failed_mapi_load = 0xf190, mfc_idp_invalid_mapi_dll = 0xf191, mfc_idp_failed_mapi_send = 0xf192,
    mfc_id_file_close = 0xe102, mfc_id_file_save = 0xe103, mfc_id_file_save_as = 0xe104,
    mfc_idw_pane_first = 0xe900,
};

// CDocument::DocumentEvent 與 CFile 開檔旗標。
enum { document_event_new, document_event_open, document_event_save, document_event_close };
// CFile 開檔旗標沿用 archive.inc 的 file_mode_*／file_share_*；這裡只補唯讀（0）的名稱。
enum { file_open_read = 0 };

static const WCHAR *document_text(const MfcString *string) { return (const WCHAR *)string->characters; }
static BOOL document_string_empty(const MfcString *string) { return string_data(string)->length == 0; }

// ---- AfxOleLockApp 家族：模組狀態的鎖定計數與「使用者掌控」旗標 ----

void WINAPI AfxOleSetUserCtrl(BOOL user_control) { AfxGetModuleState()->user_control = user_control; }
BOOL WINAPI AfxOleGetUserCtrl(void) { return AfxGetModuleState()->user_control; }
void WINAPI AfxOleLockApp(void) { InterlockedIncrement(&AfxGetModuleState()->object_count); }

// 最後一個 OLE 物件釋放：使用者未掌控時結束應用程式（關閉可用的主視窗，非 DLL 時送出 WM_QUIT）。
void WINAPI AfxOleOnReleaseAllObjects(void) {
    if (AfxGetModuleState()->user_control)
        return;
    AfxGetModuleState()->user_control = TRUE;
    MfcWinThread *thread = AfxGetModuleState()->application;
    MfcWindow *main = thread ? thread->main_window : NULL;
    if (main) {
        if (MfcWindowIsEnabled(main))
            main->vtable->destroy_window(main);
        return;
    }
    if (!AfxGetModuleState()->dll)
        AfxPostQuitMessage(0);
}

void WINAPI AfxOleUnlockApp(void) {
    if (InterlockedDecrement(&AfxGetModuleState()->object_count) == 0)
        AfxOleOnReleaseAllObjects();
}

// ---- 暫存檔名：<目錄><前綴><隨機十六進位>.tmp，直到名稱尚未存在 ----

static void temp_hex(WCHAR *out, DWORD value) {
    static const WCHAR digits[] = L"0123456789abcdef";
    int count = 0;
    WCHAR reverse[8];
    do {
        reverse[count++] = digits[value & 15];
        value >>= 4;
    } while (value);
    while (count)
        *out++ = reverse[--count];
    *out = 0;
}

static BOOL temp_compose(WCHAR *buffer, UINT size, const WCHAR *path, const WCHAR *prefix, DWORD value) {
    WCHAR hex[9];
    temp_hex(hex, value);
    const size_t path_length = wcslen(path), prefix_length = wcslen(prefix), hex_length = wcslen(hex);
    if (path_length + prefix_length + hex_length + 4 >= size)
        return FALSE;
    memcpy(buffer, path, path_length * sizeof(WCHAR));
    memcpy(buffer + path_length, prefix, prefix_length * sizeof(WCHAR));
    memcpy(buffer + path_length + prefix_length, hex, hex_length * sizeof(WCHAR));
    memcpy(buffer + path_length + prefix_length + hex_length, L".tmp", 5 * sizeof(WCHAR));
    return TRUE;
}

BOOL WINAPI AfxGetTempFileName(const WCHAR *path, const WCHAR *prefix, WCHAR *buffer, UINT size) {
    if (!path || !prefix || !buffer || !size)
        return FALSE;
    buffer[0] = 0;
    for (unsigned attempt = 0; attempt < 0x10000; ++attempt) {
        GUID random;
        if (FAILED(CoCreateGuid(&random)))
            return GetTempFileNameW(path, prefix, 0, buffer) != 0;
        if (!temp_compose(buffer, size, path, prefix, random.Data1 ^ ((DWORD)random.Data2 << 16 | random.Data3)))
            return FALSE;
        if (GetFileAttributesW(buffer) == INVALID_FILE_ATTRIBUTES)
            return TRUE;
    }
    buffer[0] = 0;
    return FALSE;
}

// ---- CMirrorFile：開啟寫入時先寫到同目錄的暫存鏡像，Close 時以 ReplaceFile 原子替換 ----

typedef struct MfcMirrorFile {
    MfcFile base;
    MfcString mirror_name;
} MfcMirrorFile;

_Static_assert(sizeof(MfcMirrorFile) == 24, "x86 CMirrorFile");

static const MfcFileVtable mirror_file_vtable;

static ULONGLONG mirror_free_space(const WCHAR *name) {
    MfcString root;
    MfcStringInit(&root);
    AfxGetRoot(name, &root);
    DWORD sectors = 0, bytes = 0, free_clusters = 0, total = 0;
    ULONGLONG free_space = 0;
    if (GetDiskFreeSpaceW(document_text(&root), &sectors, &bytes, &free_clusters, &total))
        free_space = (ULONGLONG)sectors * bytes * free_clusters;
    MfcStringDestroy(&root);
    return free_space;
}

BOOL __attribute__((thiscall)) MfcMirrorFileOpen(MfcMirrorFile *file, const WCHAR *name, UINT flags, MfcException *exception) {
    string_empty(&file->mirror_name, string_wide);
    MfcFileStatus status;
    memset(&status, 0, sizeof status);
    if ((flags & file_mode_create) && MfcFileGetStatus(name, &status, NULL) && mirror_free_space(name) > 2 * status.size) {
        WCHAR directory[MAX_PATH];
        WCHAR *part = NULL;
        const DWORD length = GetFullPathNameW(name, MAX_PATH, directory, &part);
        if (length && length < MAX_PATH && part) {
            *part = 0;
            WCHAR *mirror = string_prepare(&file->mirror_name, MAX_PATH + 1, string_wide);
            if (!AfxGetTempFileName(directory, L"MFC", mirror, MAX_PATH + 1))
                mirror[0] = 0;
            string_release_buffer(&file->mirror_name, -1, string_wide);
        }
    }
    if (!document_string_empty(&file->mirror_name) &&
        MfcFileOpen(&file->base, document_text(&file->mirror_name), flags, exception)) {
        string_assign_pointer(&file->base.name, name);
        FILETIME access, write;
        if (GetFileTime(file->base.handle, NULL, &access, &write)) {
            const FILETIME created = time_to_filetime(status.created);
            SetFileTime(file->base.handle, &created, NULL, NULL);
        }
        // 只有探詢長度的呼叫成功時才複製 DACL（與 MFC 相同，失敗時新檔沿用預設安全性）。
        DWORD needed = 0;
        if (GetFileSecurityW(name, DACL_SECURITY_INFORMATION, NULL, 0, &needed) && needed) {
            void *security = malloc(needed);
            if (security && GetFileSecurityW(name, DACL_SECURITY_INFORMATION, security, needed, &needed))
                SetFileSecurityW(document_text(&file->mirror_name), DACL_SECURITY_INFORMATION, security);
            free(security);
        }
        return TRUE;
    }
    string_empty(&file->mirror_name, string_wide);
    return MfcFileOpen(&file->base, name, flags, exception);
}

void __attribute__((thiscall)) MfcMirrorFileClose(MfcMirrorFile *file) {
    MfcString name;
    string_init_text(&name, document_text(&file->base.name));
    MfcFileClose(&file->base);
    if (!document_string_empty(&file->mirror_name) &&
        !ReplaceFileW(document_text(&name), document_text(&file->mirror_name), NULL, 0, NULL, NULL)) {
        MfcFileRemove(document_text(&name), NULL);
        MfcFileRename(document_text(&file->mirror_name), document_text(&name), NULL);
    }
    MfcStringDestroy(&name);
}

void __attribute__((thiscall)) MfcMirrorFileAbort(MfcMirrorFile *file) {
    MfcFileAbort(&file->base);
    if (!document_string_empty(&file->mirror_name))
        MfcFileRemove(document_text(&file->mirror_name), NULL);
}

static void __attribute__((thiscall)) mirror_file_destruct(MfcMirrorFile *file) {
    MfcStringDestroy(&file->mirror_name);
    MfcFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) mirror_file_destroy(MfcMirrorFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)mirror_file_destruct, sizeof(*file));
}

static MfcMirrorFile *mirror_file_construct(MfcMirrorFile *file) {
    MfcFileConstruct(&file->base);
    file->base.vtable = &mirror_file_vtable;
    MfcStringInit(&file->mirror_name);
    return file;
}

// ---- CDocument：檢視清單 ----

void __attribute__((thiscall)) MfcDocumentAddView(MfcDocument *document, MfcView *view) {
    MfcObListAddTail(&document->views, view);
    view->document = document;
    document->vtable->on_changed_view_list(document);
}

void __attribute__((thiscall)) MfcDocumentRemoveView(MfcDocument *document, MfcView *view) {
    MfcObListRemoveAt(&document->views, MfcObListFind(&document->views, view, NULL));
    view->document = NULL;
    document->vtable->on_changed_view_list(document);
}

void __attribute__((thiscall)) MfcDocumentDisconnectViews(MfcDocument *document) {
    while (document->views.count) {
        MfcView *view = MfcObListRemoveHead(&document->views);
        view->document = NULL;
    }
}

void *__attribute__((thiscall)) MfcDocumentGetFirstViewPosition(const MfcDocument *document) {
    return document->views.head;
}

MfcView *__attribute__((thiscall)) MfcDocumentGetNextView(const MfcDocument *document, void **position) {
    (void)document;
    MfcListNode *node = *position;
    if (!node)
        return NULL;
    *position = node->next;
    return node->data;
}

void __attribute__((thiscall)) MfcDocumentUpdateAllViews(MfcDocument *document, MfcView *sender, LPARAM hint, void *object) {
    for (MfcListNode *node = document->views.head; node;) {
        MfcView *view = node->data;
        node = node->next;
        if (view != sender)
            ((const MfcViewVtable *)view->window.vtable)->on_update(view, sender, hint, object);
    }
}

void __attribute__((thiscall)) MfcDocumentSendInitialUpdate(MfcDocument *document) {
    for (MfcListNode *node = document->views.head; node;) {
        MfcView *view = node->data;
        node = node->next;
        ((const MfcViewVtable *)view->window.vtable)->on_initial_update(view);
    }
}

void __attribute__((thiscall)) MfcDocumentOnChangedViewList(MfcDocument *document) {
    if (!document->views.count && document->auto_delete)
        document->vtable->close(document);
    else
        document->vtable->update_frame_counts(document);
}

// 依可見框架編號：單一框架不顯示「:n」，多個框架依出現順序編為 1..n，之後更新標題。
void __attribute__((thiscall)) MfcDocumentUpdateFrameCounts(MfcDocument *document) {
    for (int pass = 0, number = 0, next = 1; pass < 3; ++pass) {
        for (MfcListNode *node = document->views.head; node; node = node->next) {
            MfcView *view = node->data;
            if (!IsWindowVisible(view->window.handle))
                continue;
            MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
            if (!frame)
                continue;
            if (pass == 0) {
                frame->window_number = -1;
            } else if (pass == 1) {
                if (frame->window_number == -1)
                    frame->window_number = ++number;
            } else if (frame->window_number == next) {
                if (number == 1)
                    frame->window_number = 0;
                ((const MfcFrameWindowVtable *)frame->window.vtable)->on_update_frame_title(frame, TRUE);
                ++next;
            }
        }
    }
}

// ---- 標題、路徑與修改狀態 ----

void __attribute__((thiscall)) MfcDocumentSetTitle(MfcDocument *document, const WCHAR *title) {
    string_assign_pointer(&document->title, title);
    document->vtable->update_frame_counts(document);
}

void __attribute__((thiscall)) MfcDocumentSetPathName(MfcDocument *document, const WCHAR *path, BOOL add_to_mru) {
    if (!path)
        AfxThrowInvalidArgException();
    WCHAR full[MAX_PATH];
    if (wcslen(path) >= MAX_PATH || !AfxFullPath(full, path))
        AfxThrowFileException(3, -1, path);
    string_assign_pointer(&document->path_name, full);
    document->embedded = FALSE;
    WCHAR title[256];
    if (AfxGetFileTitle(full, title, ARRAYSIZE(title)) == 0)
        document->vtable->set_title(document, title);
    if (add_to_mru) {
        MfcWinApp *app = current_app();
        MfcString converted = {0};
        const MfcAppChar *path_text = mfc_app_text_from_wide(&converted, document_text(&document->path_name));
        mfc_app_vtable(app)->add_recent_file(app, path_text);
        mfc_app_text_release(&converted);
    }
}

void __attribute__((thiscall)) MfcDocumentClearPathName(MfcDocument *document) {
    string_empty(&document->path_name, string_wide);
}

BOOL __attribute__((thiscall)) MfcDocumentIsModified(MfcDocument *document) { return document->modified; }
void __attribute__((thiscall)) MfcDocumentSetModifiedFlag(MfcDocument *document, BOOL modified) { document->modified = modified; }
void __attribute__((thiscall)) MfcDocumentDeleteContents(MfcDocument *document) { (void)document; }
void *__attribute__((thiscall)) MfcDocumentGetAdapter(MfcDocument *document) { return document->document_adapter; }

BOOL __attribute__((thiscall)) MfcDocumentIsSearchAndOrganizeHandler(const MfcDocument *document) {
    return document->preview_handler_mode || document->search_mode || document->thumbnail_mode;
}

static MfcDataRecoveryHandler *document_recovery_handler(void) {
    MfcWinApp *app = (MfcWinApp *)AfxGetModuleState()->application;
    return app ? mfc_app_vtable(app)->get_data_recovery_handler(app) : NULL;
}

void __attribute__((thiscall)) MfcDocumentOnDocumentEvent(MfcDocument *document, int event) {
    MfcDataRecoveryHandler *handler = document_recovery_handler();
    if (!handler)
        return;
    switch (event) {
    case document_event_new:
    case document_event_open: handler->vtable->create_document_info(handler, document); break;
    case document_event_save: handler->vtable->update_document_info(handler, document); break;
    case document_event_close:
        if (!handler->vtable->get_shutdown_by_restart_manager(handler))
            handler->vtable->remove_document_info(handler, document);
        break;
    }
}

void __attribute__((thiscall)) MfcDocumentOnIdle(MfcDocument *document) {
    MfcDataRecoveryHandler *handler = document_recovery_handler();
    if (handler && handler->vtable->get_save_document_info_on_idle(handler))
        handler->vtable->autosave_document_info(handler, document, TRUE);
}

BOOL __attribute__((thiscall)) MfcDocumentOnNewDocument(MfcDocument *document) {
    document->vtable->delete_contents(document);
    string_empty(&document->path_name, string_wide);
    document->vtable->set_modified_flag(document, FALSE);
    document->vtable->on_document_event(document, document_event_new);
    return TRUE;
}

// ---- 檔案存取：GetFile／ReleaseFile 與存讀檔例外的提示 ----

MfcFile *__attribute__((thiscall)) MfcDocumentGetFile(MfcDocument *document, const WCHAR *name, UINT flags,
                                                     MfcException *exception) {
    (void)document;
    MfcMirrorFile *file = mirror_file_construct(mfc_allocate(sizeof(MfcMirrorFile)));
    if (!file->base.vtable->open(&file->base, name, flags, exception)) {
        object_release(file);
        return NULL;
    }
    return &file->base;
}

void __attribute__((thiscall)) MfcDocumentReleaseFile(MfcDocument *document, MfcFile *file, BOOL abort) {
    (void)document;
    if (abort)
        file->vtable->abort(file);
    else
        file->vtable->close(file);
    object_release(file);
}

void __attribute__((thiscall)) MfcDocumentReportSaveLoadException(MfcDocument *document, const WCHAR *path,
                                                                 MfcException *exception, BOOL saving, UINT prompt_id) {
    (void)document;
    UINT help = prompt_id;
    MfcString prompt;
    MfcStringInit(&prompt);
    if (exception) {
        if (MfcObjectIsKindOf(exception, &mfc_class_CUserException)) {
            MfcStringDestroy(&prompt);
            return;
        }
        if (MfcObjectIsKindOf(exception, &mfc_class_CArchiveException)) {
            const int cause = ((MfcArchiveException *)exception)->cause;
            if (cause == 3 || (cause >= 5 && cause <= 7))
                prompt_id = mfc_idp_failed_invalid_format;
        } else if (MfcObjectIsKindOf(exception, &mfc_class_CFileException)) {
            MfcFileException *file_exception = (MfcFileException *)exception;
            if (document_string_empty(&file_exception->file_name))
                string_assign_pointer(&file_exception->file_name, path);
            WCHAR *buffer = string_prepare(&prompt, MAX_PATH, string_wide);
            if (!exception->vtable->get_message(exception, buffer, MAX_PATH - 1, &help)) {
                switch (file_exception->cause) {
                case 2:
                case 3: prompt_id = mfc_idp_failed_invalid_path; break;
                case 5: prompt_id = mfc_idp_failed_access_read + (saving != FALSE); break;
                case 13: prompt_id = mfc_idp_failed_disk_full; break;
                default: break;
                }
            }
            string_release_buffer(&prompt, -1, string_wide);
        }
    }
    if (document_string_empty(&prompt)) {
        WCHAR title[MAX_PATH];
        title[0] = 0;
        AfxGetFileTitle(path, title, MAX_PATH);
        const WCHAR *argument = title;
        MfcAfxFormatStringsResource(&prompt, prompt_id, &argument, 1);
    }
    MfcAfxMessageBoxText(document_text(&prompt), MB_ICONEXCLAMATION, help);
    MfcStringDestroy(&prompt);
}

typedef struct DocumentReportCall {
    MfcDocument *document;
    const WCHAR *path;
    MfcException *exception;
    BOOL saving;
    UINT prompt;
} DocumentReportCall;

static void document_report_guarded(void *context) {
    DocumentReportCall *call = context;
    call->document->vtable->report_save_load_exception(call->document, call->path, call->exception, call->saving,
                                                       call->prompt);
}

// 提示本身擲出的 CException 一律吞下並刪除，與 MFC 的 TRY／CATCH_ALL 相同。
static void document_report(MfcDocument *document, const WCHAR *path, MfcException *exception, BOOL saving, UINT prompt) {
    DocumentReportCall call = {document, path, exception, saving, prompt};
    MfcException *nested = mfc_call_guarded(document_report_guarded, &call, NULL);
    if (nested)
        MfcExceptionDelete(nested);
}

static MfcFileException *document_new_file_exception(void) {
    MfcFileException *exception = mfc_allocate(sizeof(*exception));
    exception->base = (MfcException){&file_exception_vtable, TRUE};
    exception->cause = 0;
    exception->os_error = -1;
    string_init_text(&exception->file_name, NULL);
    return exception;
}

typedef struct DocumentSerializeCall {
    MfcDocument *document;
    MfcFile *file;
    MfcArchive *archive;
    BOOL loading;
} DocumentSerializeCall;

static void document_serialize_guarded(void *context) {
    DocumentSerializeCall *call = context;
    MfcWinApp *app = current_app();
    MfcCommandTargetBeginWaitCursor((MfcCommandTarget *)app);
    if (!call->loading || call->file->vtable->get_length(call->file) != 0)
        object_serialize(call->document, call->archive);
    MfcArchiveFlush(call->archive);
    call->archive->file = NULL;
    call->document->vtable->release_file(call->document, call->file, FALSE);
    MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
}

static BOOL document_transfer(MfcDocument *document, const WCHAR *path, BOOL loading) {
    if (!path)
        AfxThrowInvalidArgException();
    MfcFileException *file_exception = document_new_file_exception();
    MfcFile *file = document->vtable->get_file(
        document, path, loading ? file_open_read | file_share_deny_write : file_mode_create | file_mode_write | file_share_exclusive,
        &file_exception->base);
    if (!file) {
        document_report(document, path, &file_exception->base, !loading,
                        loading ? mfc_idp_failed_to_open_doc : 0xf100);
        MfcExceptionDelete(&file_exception->base);
        return FALSE;
    }
    MfcExceptionDelete(&file_exception->base);
    if (loading) {
        document->vtable->delete_contents(document);
        document->vtable->set_modified_flag(document, TRUE);
    }
    MfcArchive archive;
    MfcArchiveConstruct(&archive, file, loading ? 3 : 2, 0x1000, NULL);
    archive.document = document;
    archive.force_flat = FALSE;
    DocumentSerializeCall call = {document, file, &archive, loading};
    MfcException *exception = mfc_call_guarded(document_serialize_guarded, &call, NULL);
    if (exception) {
        document->vtable->release_file(document, file, TRUE);
        if (loading)
            document->vtable->delete_contents(document);
        document_report(document, path, exception, !loading,
                        loading ? mfc_idp_failed_to_open_doc : mfc_idp_failed_to_save_doc);
        MfcExceptionDelete(exception);
        MfcArchiveDestruct(&archive);
        return FALSE;
    }
    document->vtable->set_modified_flag(document, FALSE);
    MfcArchiveDestruct(&archive);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDocumentOnOpenDocument(MfcDocument *document, const WCHAR *path) {
    return document_transfer(document, path, TRUE);
}

BOOL __attribute__((thiscall)) MfcDocumentOnSaveDocument(MfcDocument *document, const WCHAR *path) {
    return document_transfer(document, path, FALSE);
}

// ---- 關閉、儲存與另存 ----

void __attribute__((thiscall)) MfcDocumentPreCloseFrame(MfcDocument *document, MfcFrameWindow *frame) {
    (void)document;
    (void)frame;
}

void __attribute__((thiscall)) MfcDocumentOnCloseDocument(MfcDocument *document) {
    if (MfcDocumentIsSearchAndOrganizeHandler(document) && !document->final_release)
        return;
    const BOOL auto_delete = document->auto_delete;
    document->auto_delete = FALSE;
    while (document->views.head) {
        MfcView *view = document->views.head->data;
        MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
        if (!frame)
            AfxThrowInvalidArgException();
        document->vtable->pre_close_frame(document, frame);
        frame->window.vtable->destroy_window(&frame->window);
    }
    document->auto_delete = auto_delete;
    document->vtable->on_document_event(document, document_event_close);
    document->vtable->delete_contents(document);
    if (document->auto_delete)
        document->vtable->destroy(document, 1);
}

BOOL __attribute__((thiscall)) MfcDocumentCanCloseFrame(MfcDocument *document, MfcFrameWindow *frame) {
    (void)frame;
    for (MfcListNode *node = document->views.head; node; node = node->next) {
        MfcView *view = node->data;
        MfcFrameWindow *parent = MfcWindowGetParentFrame(&view->window);
        if (parent && parent->window_number > 0)
            return TRUE;
    }
    return document->vtable->save_modified(document);
}

BOOL __attribute__((thiscall)) MfcDocumentDoFileSave(MfcDocument *document);

BOOL __attribute__((thiscall)) MfcDocumentSaveModified(MfcDocument *document) {
    if (!document->vtable->is_modified(document))
        return TRUE;
    MfcDataRecoveryHandler *handler = document_recovery_handler();
    if (handler && handler->vtable->get_shutdown_by_restart_manager(handler))
        return TRUE;
    MfcString name;
    MfcStringInit(&name);
    if (document_string_empty(&document->path_name)) {
        string_assign(&name, &document->title, string_wide);
        if (handler) {
            MfcString normal;
            handler->vtable->get_normal_document_title(handler, &normal, document);
            if (!document_string_empty(&normal))
                string_assign(&name, &normal, string_wide);
            MfcStringDestroy(&normal);
        }
        if (document_string_empty(&name) && !string_load_resource(&name, mfc_ids_untitled)) {
            MfcStringDestroy(&name);
            AfxThrowInvalidArgException();
        }
    } else {
        WCHAR title[MAX_PATH];
        title[0] = 0;
        AfxGetFileTitle(document_text(&document->path_name), title, MAX_PATH);
        string_assign_pointer(&name, title);
    }
    MfcString prompt;
    MfcStringInit(&prompt);
    const WCHAR *argument = document_text(&name);
    MfcAfxFormatStringsResource(&prompt, mfc_idp_ask_to_save, &argument, 1);
    const int answer = MfcAfxMessageBoxText(document_text(&prompt), MB_YESNOCANCEL, mfc_idp_ask_to_save);
    MfcStringDestroy(&prompt);
    MfcStringDestroy(&name);
    if (answer == IDCANCEL)
        return FALSE;
    if (answer == IDYES && !document->vtable->do_file_save(document))
        return FALSE;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcAppDoPromptFileName(MfcWinApp *app, MfcString *name, UINT title, DWORD flags,
                                                     BOOL open, MfcDocTemplate *document_template);

static void document_append_default_extension(MfcString *name, const MfcDocTemplate *document_template) {
    MfcString extension;
    MfcStringInit(&extension);
    if (document_template && document_template->vtable->get_doc_string(document_template, &extension, 4) &&
        !document_string_empty(&extension)) {
        const WCHAR *text = document_text(&extension);
        const size_t length = wcscspn(text, L";");
        string_append_text(name, text, (int)length, string_wide);
    }
    MfcStringDestroy(&extension);
}

static void document_remove_guarded(void *context) { MfcFileRemove(context, NULL); }

BOOL __attribute__((thiscall)) MfcDocumentDoSave(MfcDocument *document, const WCHAR *path, BOOL replace) {
    MfcString name;
    string_init_text(&name, path);
    if (document_string_empty(&name)) {
        MfcDocTemplate *document_template = document->doc_template;
        string_assign(&name, &document->path_name, string_wide);
        if (replace && document_string_empty(&name)) {
            string_assign(&name, &document->title, string_wide);
            const WCHAR *text = document_text(&name);
            const size_t cut = wcscspn(text, L":/\\");
            if (text[cut])
                string_set(&name, text, (int)cut, string_wide);
            if (string_data(&name)->length > 256)
                string_set(&name, document_text(&name), 256, string_wide);
            MfcDataRecoveryHandler *handler = document_recovery_handler();
            if (handler) {
                MfcString normal;
                handler->vtable->get_normal_document_title(handler, &normal, document);
                if (!document_string_empty(&normal))
                    string_assign(&name, &normal, string_wide);
                MfcStringDestroy(&normal);
            }
            document_append_default_extension(&name, document_template);
        }
        if (!MfcAppDoPromptFileName(current_app(), &name, replace ? mfc_ids_save_file : mfc_ids_save_file_copy,
                                    OFN_HIDEREADONLY | OFN_PATHMUSTEXIST, FALSE, document_template)) {
            MfcStringDestroy(&name);
            return FALSE;
        }
    }
    MfcWinApp *app = current_app();
    MfcCommandTargetBeginWaitCursor((MfcCommandTarget *)app);
    BOOL saved = document->vtable->on_save_document(document, document_text(&name));
    if (!saved) {
        if (!path) {
            MfcException *exception = mfc_call_guarded(document_remove_guarded, (void *)document_text(&name), NULL);
            if (exception)
                MfcExceptionDelete(exception);
        }
    } else if (replace) {
        document->vtable->set_path_name(document, document_text(&name), TRUE);
        document->vtable->on_document_event(document, document_event_save);
    }
    MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
    MfcStringDestroy(&name);
    return saved;
}

BOOL __attribute__((thiscall)) MfcDocumentDoFileSave(MfcDocument *document) {
    const DWORD attributes = GetFileAttributesW(document_text(&document->path_name));
    const BOOL read_only = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY);
    const BOOL saved = read_only || document_string_empty(&document->path_name)
                           ? document->vtable->do_save(document, NULL, TRUE)
                           : document->vtable->do_save(document, document_text(&document->path_name), TRUE);
    return saved ? TRUE : FALSE;
}

void __attribute__((thiscall)) MfcDocumentOnFileClose(MfcDocument *document) {
    if (document->vtable->save_modified(document))
        document->vtable->close(document);
}

void __attribute__((thiscall)) MfcDocumentOnFileSave(MfcDocument *document) { document->vtable->do_file_save(document); }
void __attribute__((thiscall)) MfcDocumentOnFileSaveAs(MfcDocument *document) { document->vtable->do_save(document, NULL, TRUE); }

HMENU __attribute__((thiscall)) MfcDocumentGetDefaultMenu(MfcDocument *document) { (void)document; return NULL; }
HACCEL __attribute__((thiscall)) MfcDocumentGetDefaultAccelerator(MfcDocument *document) { (void)document; return NULL; }

BOOL __attribute__((thiscall)) MfcDocumentOnCmdMsg(MfcDocument *document, UINT id, int code, void *extra,
                                                  MfcCommandHandlerInfo *info) {
    if (MfcCommandTargetOnCmdMsg(document, id, code, extra, info))
        return TRUE;
    MfcDocTemplate *document_template = document->doc_template;
    return document_template && document_template->vtable->on_command(document_template, id, code, extra, info);
}

void __attribute__((thiscall)) MfcDocumentOnFinalRelease(MfcDocument *document) {
    if (document->preview_handler_mode) {
        if (document->ole_locked) {
            AfxOleUnlockApp();
            document->ole_locked = FALSE;
        }
        document->auto_delete = TRUE;
    }
    document->final_release = TRUE;
    document->vtable->close(document);
}

// ---- 搜尋與整理（IFilter 區塊值清單） ----

typedef struct MfcFilterChunkValue MfcFilterChunkValue;
typedef struct MfcFilterChunkValueVtable {
    void (__attribute__((thiscall)) *destroy)(MfcFilterChunkValue *, UINT);
    void (__attribute__((thiscall)) *clear)(MfcFilterChunkValue *);
    BOOL (__attribute__((thiscall)) *is_valid)(const MfcFilterChunkValue *);
    void *value_slots[5];
    const GUID *(__attribute__((thiscall)) *get_chunk_guid)(const MfcFilterChunkValue *);
    DWORD (__attribute__((thiscall)) *get_chunk_pid)(const MfcFilterChunkValue *);
} MfcFilterChunkValueVtable;
struct MfcFilterChunkValue { const MfcFilterChunkValueVtable *vtable; };

_Static_assert(offsetof(MfcFilterChunkValueVtable, get_chunk_guid) == 0x20 &&
               offsetof(MfcFilterChunkValueVtable, get_chunk_pid) == 0x24, "ATL::IFilterChunkValue");

void __attribute__((thiscall)) MfcDocumentClearChunkList(MfcDocument *document) {
    document->read_chunk = NULL;
    for (MfcListNode *node = document->chunks.head; node; node = node->next) {
        MfcFilterChunkValue *value = node->data;
        if (value)
            value->vtable->destroy(value, 1);
    }
    MfcObListRemoveAll(&document->chunks);
}

void *__attribute__((thiscall)) MfcDocumentFindChunk(MfcDocument *document, const GUID *id, DWORD pid) {
    for (MfcListNode *node = document->chunks.head; node; node = node->next) {
        MfcFilterChunkValue *value = node->data;
        if (!memcmp(value->vtable->get_chunk_guid(value), id, sizeof(GUID)) && value->vtable->get_chunk_pid(value) == pid)
            return node;
    }
    return NULL;
}

BOOL __attribute__((thiscall)) MfcDocumentSetChunkValue(MfcDocument *document, MfcFilterChunkValue *value) {
    if (!value || !value->vtable->is_valid(value))
        return FALSE;
    if (!document->vtable->find_chunk(document, value->vtable->get_chunk_guid(value), value->vtable->get_chunk_pid(value)))
        MfcObListAddTail(&document->chunks, value);
    return TRUE;
}

void __attribute__((thiscall)) MfcDocumentBeginReadChunks(MfcDocument *document) { document->read_chunk = document->chunks.head; }

BOOL __attribute__((thiscall)) MfcDocumentReadNextChunkValue(MfcDocument *document, MfcFilterChunkValue **value) {
    MfcListNode *node = document->read_chunk;
    if (!node || !value)
        return FALSE;
    document->read_chunk = node->next;
    *value = node->data;
    return TRUE;
}

void __attribute__((thiscall)) MfcDocumentRemoveChunk(MfcDocument *document, const GUID *id, DWORD pid) {
    MfcListNode *node = document->vtable->find_chunk(document, id, pid);
    if (!node)
        return;
    MfcOperatorDelete(node->data);
    MfcObListRemoveAt(&document->chunks, (POSITION)node);
}

void __attribute__((thiscall)) MfcDocumentInitializeSearchContent(MfcDocument *document) { (void)document; }
void __attribute__((thiscall)) MfcDocumentNoPreviewNotification(MfcDocument *document) { (void)document; }
void __attribute__((thiscall)) MfcDocumentOnUnloadHandler(MfcDocument *document) { (void)document; }
void __attribute__((thiscall)) MfcDocumentOnDrawThumbnail(MfcDocument *document, MfcDC *dc, RECT *bounds) {
    (void)document;
    (void)dc;
    (void)bounds;
}

// ---- 預覽處理常式 ----

HRESULT __attribute__((thiscall)) MfcDocumentOnLoadDocumentFromStream(MfcDocument *document, IStream *stream, DWORD mode);

HRESULT __attribute__((thiscall)) MfcDocumentLoadDocumentFromStream(MfcDocument *document, IStream *stream, DWORD mode) {
    return document->vtable->on_load_document_from_stream(document, stream, mode);
}

typedef struct DocumentStreamLoad {
    MfcDocument *document;
    MfcArchive *archive;
} DocumentStreamLoad;

static void document_stream_load_guarded(void *context) {
    DocumentStreamLoad *load = context;
    object_serialize(load->document, load->archive);
    MfcArchiveFlush(load->archive);
    load->archive->file = NULL;
}

HRESULT __attribute__((thiscall)) MfcDocumentOnLoadDocumentFromStream(MfcDocument *document, IStream *stream, DWORD mode) {
    (void)mode;
    if (!stream)
        return E_INVALIDARG;
    MfcOleStreamFile file;
    MfcOleStreamFileConstruct(&file, NULL);
    file.stream = stream;
    file.base.close_on_delete = FALSE;
    MfcArchive archive;
    MfcArchiveConstruct(&archive, &file.base, 3, 0x1000, NULL);
    archive.document = document;
    archive.force_flat = FALSE;
    DocumentStreamLoad load = {document, &archive};
    MfcException *exception = mfc_call_guarded(document_stream_load_guarded, &load, NULL);
    HRESULT result = S_OK;
    if (exception) {
        MfcExceptionDelete(exception);
        archive.file = NULL;
        result = E_FAIL;
    }
    MfcArchiveDestruct(&archive);
    file.stream = NULL;
    MfcOleStreamFileDestruct(&file);
    return result;
}

HRESULT __attribute__((thiscall)) MfcDocumentOnPreviewHandlerQueryFocus(MfcDocument *document, HWND *focus) {
    (void)document;
    if (!focus)
        return E_INVALIDARG;
    *focus = GetFocus();
    if (*focus)
        return S_OK;
    const DWORD error = GetLastError();
    return (LONG)error > 0 ? HRESULT_FROM_WIN32(error) : S_OK;
}

HRESULT __attribute__((thiscall)) MfcDocumentOnPreviewHandlerTranslateAccelerator(MfcDocument *document, MSG *message) {
    IUnknown *frame = document->preview_site;
    if (!frame)
        return S_FALSE;
    typedef HRESULT (WINAPI *TranslateAccelerator)(IUnknown *, MSG *);
    return ((TranslateAccelerator)((void *const *)frame->lpVtbl)[4])(frame, message);
}

void __attribute__((thiscall)) MfcFrameWindowSetActiveView(MfcFrameWindow *frame, MfcView *view, BOOL notify);

void __attribute__((thiscall)) MfcDocumentOnRichPreviewUnload(MfcDocument *document) {
    document->modified = FALSE;
    document->vtable->on_unload_handler(document);
    document->vtable->delete_contents(document);
    if (document->preview_site) {
        document->preview_site->lpVtbl->Release(document->preview_site);
        document->preview_site = NULL;
    }
    MfcFrameWindow *frame = document->preview_frame;
    if (frame && IsWindow(frame->window.handle)) {
        MfcFrameWindowSetActiveView(frame, NULL, TRUE);
        DestroyWindow(document->preview_frame ? document->preview_frame->window.handle : NULL);
        document->preview_frame = NULL;
    }
    if (document->stream) {
        document->stream->lpVtbl->Release(document->stream);
        document->stream = NULL;
    }
    document->host_window = NULL;
    SetRectEmpty(&document->host_rect);
    document->stream_mode = 0;
}

void __attribute__((thiscall)) MfcDocumentOnRichPreviewNotification(MfcDocument *document) { (void)document; }

MfcFrameWindow *__attribute__((thiscall)) MfcDocTemplateCreatePreviewFrame(MfcDocTemplate *document_template,
                                                                          MfcWindow *parent, MfcDocument *document);

BOOL __attribute__((thiscall)) MfcDocumentOnCreatePreviewFrame(MfcDocument *document) {
    MfcWinApp *app = (MfcWinApp *)AfxGetModuleState()->application;
    const MfcRuntimeClass *document_class = document->vtable->runtime_class(document);
    for (void *position = app ? MfcAppGetFirstDocTemplatePosition(app) : NULL; position;) {
        MfcDocTemplate *document_template = MfcAppGetNextDocTemplate(app, &position);
        if (document_template->document_class == document_class) {
            document->preview_frame =
                MfcDocTemplateCreatePreviewFrame(document_template, MfcWindowFromHandle(document->host_window), document);
            break;
        }
    }
    MfcFrameWindow *frame = document->preview_frame;
    if (!frame)
        return FALSE;
    // 主要窗格的檢視移到清單最前面，作為預覽的第一個檢視。
    MfcWindow *pane = MfcWindowGetDescendant(frame->window.handle, mfc_idw_pane_first, FALSE);
    if (pane) {
        POSITION position = MfcObListFind(&document->views, pane, NULL);
        if (position) {
            MfcObListRemoveAt(&document->views, position);
            MfcObListAddHead(&document->views, pane);
        }
    }
    MfcWindowModifyExStyle(&frame->window, WS_EX_CLIENTEDGE, 0, 0);
    for (MfcListNode *node = document->views.head; node; node = node->next) {
        MfcView *view = node->data;
        MfcWindowModifyExStyle(&view->window, WS_EX_CLIENTEDGE, 0, 0);
        if (!document->preview_frame->active_view &&
            IsChild(document->preview_frame->window.handle, view ? view->window.handle : NULL))
            document->preview_frame->active_view = view;
    }
    return TRUE;
}

// 以畫面相容 DC 建立 cx×cx 點陣圖，交給 OnDrawThumbnail 繪製；點陣圖所有權轉給呼叫端。
BOOL __attribute__((thiscall)) MfcDocumentGetThumbnail(MfcDocument *document, UINT size, HBITMAP *bitmap, DWORD *alpha) {
    if (alpha)
        *alpha = 0;
    const HDC screen = GetDC(NULL);
    const HDC memory = CreateCompatibleDC(screen);
    if (!memory) {
        ReleaseDC(NULL, screen);
        return FALSE;
    }
    MfcDC dc;
    MfcDCConstruct(&dc);
    MfcDCAttach(&dc, memory);
    const HBITMAP image = CreateCompatibleBitmap(screen, (int)size, (int)size);
    const HGDIOBJ previous = image ? SelectObject(memory, image) : NULL;
    RECT bounds = {0, 0, (LONG)size, (LONG)size};
    document->vtable->on_draw_thumbnail(document, &dc, &bounds);
    if (previous)
        SelectObject(memory, previous);
    ReleaseDC(NULL, screen);
    *bitmap = image;
    MfcDCDestruct(&dc);
    return TRUE;
}

// ---- 巢狀 COM 部件 ----

#define DOCUMENT_PART(part, field) ((MfcDocument *)((BYTE *)(part) - offsetof(MfcDocument, field)))

typedef struct DocumentState {
    MfcStateScope scope;
} DocumentState;

static MfcDocument *document_enter(void *part, size_t offset, DocumentState *state) {
    MfcDocument *document = (MfcDocument *)((BYTE *)part - offset);
    MfcMaintainState(&state->scope, document->target.module);
    return document;
}

static void document_leave(DocumentState *state) { MfcRestoreState(&state->scope); }

#define DOCUMENT_PART_UNKNOWN(name, field)                                                                  \
    static HRESULT WINAPI name##_query(void *part, const GUID *id, void **out) {                            \
        return MfcCommandTargetExternalQuery(&DOCUMENT_PART(part, field)->target, id, out);                \
    }                                                                                                       \
    static ULONG WINAPI name##_add_ref(void *part) {                                                        \
        return MfcCommandTargetExternalAddRef(&DOCUMENT_PART(part, field)->target);                        \
    }                                                                                                       \
    static ULONG WINAPI name##_release(void *part) {                                                        \
        return MfcCommandTargetExternalRelease(&DOCUMENT_PART(part, field)->target);                       \
    }

DOCUMENT_PART_UNKNOWN(document_stream_part, initialize_with_stream)
DOCUMENT_PART_UNKNOWN(document_preview_part, preview_handler)
DOCUMENT_PART_UNKNOWN(document_visuals_part, preview_visuals)
DOCUMENT_PART_UNKNOWN(document_site_part, object_with_site)
DOCUMENT_PART_UNKNOWN(document_window_part, ole_window)
#undef DOCUMENT_PART_UNKNOWN

// IInitializeWithStream::Initialize：保存串流並進入預覽處理常式模式（鎖定應用程式一次）。
HRESULT WINAPI MfcDocumentStreamInitialize(void *part, IStream *stream, DWORD mode) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, initialize_with_stream), &state);
    HRESULT result = E_INVALIDARG;
    if (stream) {
        result = S_OK;
        document->preview_handler_mode = TRUE;
        document->auto_delete = FALSE;
        stream->lpVtbl->AddRef(stream);
        document->stream = stream;
        document->stream_mode = mode;
        if (!document->ole_locked) {
            AfxOleLockApp();
            document->ole_locked = TRUE;
        }
    }
    document_leave(&state);
    return result;
}

HRESULT WINAPI MfcDocumentPreviewSetWindow(void *part, HWND window, const RECT *bounds) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    document->host_window = window;
    if (bounds)
        CopyRect(&document->host_rect, bounds);
    document_leave(&state);
    return S_OK;
}

HRESULT WINAPI MfcDocumentPreviewSetRect(void *part, const RECT *bounds) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    HRESULT result = E_INVALIDARG;
    if (bounds) {
        result = S_OK;
        CopyRect(&document->host_rect, bounds);
        if (document->preview_frame) {
            MfcWindowSetPosition(&document->preview_frame->window, NULL, 0, 0, bounds->right - bounds->left,
                                 document->host_rect.bottom - document->host_rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
            MfcDocumentUpdateAllViews(document, NULL, 0, NULL);
        }
    }
    document_leave(&state);
    return result;
}

typedef struct DocumentPreviewLoad {
    MfcDocument *document;
    HRESULT result;
} DocumentPreviewLoad;

static void document_preview_load_guarded(void *context) {
    DocumentPreviewLoad *load = context;
    load->result = load->document->vtable->load_document_from_stream(load->document, load->document->stream,
                                                                     load->document->stream_mode);
}

HRESULT WINAPI MfcDocumentPreviewDoPreview(void *part) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    HRESULT result = E_FAIL;
    if (document->stream) {
        document->embedded = TRUE;
        document->vtable->on_new_document(document);
        if (document->vtable->on_create_preview_frame(document)) {
            DocumentPreviewLoad load = {document, E_FAIL};
            MfcException *exception = mfc_call_guarded(document_preview_load_guarded, &load, NULL);
            if (exception) {
                MfcExceptionDelete(exception);
                load.result = E_FAIL;
            }
            document->stream->lpVtbl->Release(document->stream);
            document->stream = NULL;
            result = load.result;
            if (result == S_OK) {
                const RECT bounds = document->host_rect;
                MfcWindowSetPosition(&document->preview_frame->window, NULL, bounds.left, bounds.top,
                                     bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
                MfcWindowShow(&document->preview_frame->window, SW_SHOW);
                MfcDocumentSendInitialUpdate(document);
            }
        }
    }
    document_leave(&state);
    return result;
}

HRESULT WINAPI MfcDocumentPreviewUnload(void *part) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    document->vtable->on_rich_preview_unload(document);
    document_leave(&state);
    return S_OK;
}

HRESULT WINAPI MfcDocumentPreviewSetFocus(void *part) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    MfcFrameWindow *frame = document->preview_frame;
    if (frame && IsWindow(frame->window.handle))
        MfcWindowSetFocus(&frame->window);
    document_leave(&state);
    return S_OK;
}

HRESULT WINAPI MfcDocumentPreviewQueryFocus(void *part, HWND *focus) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    const HRESULT result = document->vtable->on_preview_handler_query_focus(document, focus);
    document_leave(&state);
    return result;
}

HRESULT WINAPI MfcDocumentPreviewTranslateAccelerator(void *part, MSG *message) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_handler), &state);
    const HRESULT result = document->vtable->on_preview_handler_translate_accelerator(document, message);
    document_leave(&state);
    return result;
}

HRESULT WINAPI MfcDocumentVisualsSetBackgroundColor(void *part, COLORREF color) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_visuals), &state);
    document->preview_back_color = color;
    document->vtable->on_rich_preview_back_color_changed(document);
    document_leave(&state);
    return S_OK;
}

HRESULT WINAPI MfcDocumentVisualsSetTextColor(void *part, COLORREF color) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_visuals), &state);
    document->preview_text_color = color;
    document->vtable->on_rich_preview_text_color_changed(document);
    document_leave(&state);
    return S_OK;
}

HRESULT WINAPI MfcDocumentVisualsSetFont(void *part, const LOGFONTW *font) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, preview_visuals), &state);
    HRESULT result = E_POINTER;
    if (font) {
        document->vtable->on_before_rich_preview_font_changed(document);
        MfcGdiObject *preview_font = (MfcGdiObject *)&document->preview_font;
        MfcGdiObjectDeleteObject(preview_font);
        MfcGdiObjectAttach(preview_font, CreateFontIndirectW(font));
        document->vtable->on_rich_preview_font_changed(document);
        result = S_OK;
    }
    document_leave(&state);
    return result;
}

static const GUID document_iid_preview_handler_frame = {
    0xfec87aaf, 0x35f9, 0x447a, {0xad, 0xb7, 0x20, 0x23, 0x44, 0x91, 0x40, 0x1a}};

HRESULT WINAPI MfcDocumentSiteSetSite(void *part, IUnknown *site) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, object_with_site), &state);
    if (site)
        site->lpVtbl->AddRef(site);
    if (document->site)
        document->site->lpVtbl->Release(document->site);
    document->site = site;
    if (document->preview_site) {
        document->preview_site->lpVtbl->Release(document->preview_site);
        document->preview_site = NULL;
    }
    if (document->site)
        document->site->lpVtbl->QueryInterface(document->site, &document_iid_preview_handler_frame,
                                               (void **)&document->preview_site);
    document->vtable->on_rich_preview_site_changed(document);
    document_leave(&state);
    return S_OK;
}

HRESULT WINAPI MfcDocumentSiteGetSite(void *part, const GUID *id, void **out) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, object_with_site), &state);
    HRESULT result = E_POINTER;
    if (out) {
        if (document->site) {
            result = document->site->lpVtbl->QueryInterface(document->site, id, out);
        } else {
            *out = NULL;
            result = E_FAIL;
        }
    }
    document_leave(&state);
    return result;
}

HRESULT WINAPI MfcDocumentWindowGetWindow(void *part, HWND *window) {
    DocumentState state;
    MfcDocument *document = document_enter(part, offsetof(MfcDocument, ole_window), &state);
    HRESULT result = E_INVALIDARG;
    if (window) {
        *window = document->host_window;
        result = S_OK;
    }
    document_leave(&state);
    return result;
}

HRESULT WINAPI MfcDocumentWindowContextSensitiveHelp(void *part, BOOL enter) {
    (void)enter;
    DocumentState state;
    document_enter(part, offsetof(MfcDocument, ole_window), &state);
    document_leave(&state);
    return E_NOTIMPL;
}

static const void *const document_stream_part_vtable[] = {
    document_stream_part_query, document_stream_part_add_ref, document_stream_part_release, MfcDocumentStreamInitialize};
static const void *const document_preview_part_vtable[] = {
    document_preview_part_query, document_preview_part_add_ref, document_preview_part_release,
    MfcDocumentPreviewSetWindow, MfcDocumentPreviewSetRect, MfcDocumentPreviewDoPreview, MfcDocumentPreviewUnload,
    MfcDocumentPreviewSetFocus, MfcDocumentPreviewQueryFocus, MfcDocumentPreviewTranslateAccelerator};
static const void *const document_visuals_part_vtable[] = {
    document_visuals_part_query, document_visuals_part_add_ref, document_visuals_part_release,
    MfcDocumentVisualsSetBackgroundColor, MfcDocumentVisualsSetFont, MfcDocumentVisualsSetTextColor};
static const void *const document_site_part_vtable[] = {
    document_site_part_query, document_site_part_add_ref, document_site_part_release, MfcDocumentSiteSetSite,
    MfcDocumentSiteGetSite};
static const void *const document_window_part_vtable[] = {
    document_window_part_query, document_window_part_add_ref, document_window_part_release, MfcDocumentWindowGetWindow,
    MfcDocumentWindowContextSensitiveHelp};

const MfcInterfaceMap *WINAPI MfcDocumentThisInterfaceMap(void) {
    static const GUID initialize_with_stream = {0xb824b49d, 0x22ac, 0x4161, {0xac, 0x8a, 0x99, 0x16, 0xe8, 0xfa, 0x3f, 0x7f}};
    static const GUID preview_handler = {0x8895b1c6, 0xb41f, 0x4c1c, {0xa5, 0x62, 0x0d, 0x56, 0x42, 0x50, 0x83, 0x6f}};
    static const GUID preview_visuals = {0x196bf9a5, 0xb346, 0x4ef0, {0xaa, 0x1e, 0x5d, 0xcd, 0xb7, 0x67, 0x68, 0xb1}};
    static const GUID object_with_site = {0xfc4801a3, 0x2ba9, 0x11cf, {0xa2, 0x29, 0x00, 0xaa, 0x00, 0x3d, 0x73, 0x52}};
    static const GUID ole_window = {0x00000114, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
    static const MfcInterfaceMapEntry entries[] = {
        {&initialize_with_stream, offsetof(MfcDocument, initialize_with_stream)},
        {&preview_handler, offsetof(MfcDocument, preview_handler)},
        {&preview_visuals, offsetof(MfcDocument, preview_visuals)},
        {&object_with_site, offsetof(MfcDocument, object_with_site)},
        {&ole_window, offsetof(MfcDocument, ole_window)},
        {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

const MfcInterfaceMap *__attribute__((thiscall)) MfcDocumentInterfaceMap(const void *object) {
    (void)object;
    return MfcDocumentThisInterfaceMap();
}

const MfcMessageMap *WINAPI MfcDocumentThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_COMMAND, 0, mfc_id_file_close, mfc_id_file_close, 58, MfcDocumentOnFileClose},
        {WM_COMMAND, 0, mfc_id_file_save, mfc_id_file_save, 58, MfcDocumentOnFileSave},
        {WM_COMMAND, 0, mfc_id_file_save_as, mfc_id_file_save_as, 58, MfcDocumentOnFileSaveAs},
        {0}};
    static const MfcMessageMap map = {MfcCommandTargetThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcDocumentMessageMap(const void *object) {
    (void)object;
    return MfcDocumentThisMessageMap();
}

// ---- 傳送郵件（Simple MAPI） ----

typedef struct DocumentMapiFile {
    ULONG reserved, flags, position;
    LPSTR path, name;
    void *type;
} DocumentMapiFile;

typedef struct DocumentMapiMessage {
    ULONG reserved;
    LPSTR subject, text, message_type, date_received, conversation_id;
    ULONG flags;
    void *originator;
    ULONG recipient_count;
    void *recipients;
    ULONG file_count;
    DocumentMapiFile *files;
} DocumentMapiMessage;

_Static_assert(offsetof(DocumentMapiMessage, file_count) == 0x28 && offsetof(DocumentMapiMessage, files) == 0x2c,
               "x86 MapiMessage");

typedef ULONG (WINAPI *DocumentMapiSendMail)(ULONG_PTR, ULONG_PTR, DocumentMapiMessage *, ULONG, ULONG);

static HMODULE document_mapi_module(void) {
    static HMODULE module;
    static LONG loaded;
    if (!InterlockedCompareExchange(&loaded, 0, 0)) {
        WCHAR path[MAX_PATH];
        const UINT length = GetSystemDirectoryW(path, MAX_PATH);
        if (length && length + 14 < MAX_PATH) {
            memcpy(path + length, L"\\MAPI32.DLL", 12 * sizeof(WCHAR));
            module = LoadLibraryW(path);
        }
        InterlockedExchange(&loaded, 1);
    }
    return module;
}

static char *document_ansi(const WCHAR *text) {
    const int bytes = WideCharToMultiByte(CP_THREAD_ACP, 0, text, -1, NULL, 0, NULL, NULL);
    char *buffer = mfc_allocate(bytes > 0 ? (size_t)bytes : 1);
    buffer[0] = 0;
    if (bytes > 0)
        WideCharToMultiByte(CP_THREAD_ACP, 0, text, -1, buffer, bytes, NULL, NULL);
    return buffer;
}

static const WCHAR *document_find_extension(const WCHAR *path) {
    const WCHAR *dot = NULL;
    for (const WCHAR *at = path; *at; ++at) {
        if (*at == '.')
            dot = at;
        else if (*at == '\\' || *at == '/' || *at == ' ')
            dot = NULL;
    }
    return dot ? dot : path + wcslen(path);
}

void __attribute__((thiscall)) MfcDocumentOnFileSendMail(MfcDocument *document) {
    MfcWinApp *app = current_app();
    MfcCommandTargetBeginWaitCursor((MfcCommandTarget *)app);
    const HMODULE mapi = document_mapi_module();
    if (!mapi) {
        MfcAfxMessageBoxResource(mfc_idp_failed_mapi_load, 0, (UINT)-1);
        MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
        return;
    }
    DocumentMapiSendMail send_mail = (DocumentMapiSendMail)(void *)GetProcAddress(mapi, "MAPISendMail");
    if (!send_mail) {
        MfcAfxMessageBoxResource(mfc_idp_invalid_mapi_dll, 0, (UINT)-1);
        MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
        return;
    }
    WCHAR temp[MAX_PATH];
    BOOL remove_temp = FALSE;
    if (!document_string_empty(&document->path_name) && !document->vtable->is_modified(document)) {
        wcsncpy_s(temp, MAX_PATH, document_text(&document->path_name), _TRUNCATE);
    } else {
        WCHAR directory[MAX_PATH];
        GetTempPathW(MAX_PATH, directory);
        AfxGetTempFileName(directory, L"afx", temp, MAX_PATH);
        const BOOL modified = document->vtable->is_modified(document);
        const BOOL saved = document->vtable->do_save(document, temp, FALSE);
        document->vtable->set_modified_flag(document, modified);
        if (!saved) {
            MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
            return;
        }
        remove_temp = TRUE;
    }
    WCHAR title[MAX_PATH];
    title[0] = 0;
    if (!document_string_empty(&document->path_name)) {
        AfxGetFileName(document_text(&document->path_name), title, MAX_PATH);
    } else {
        wcsncpy_s(title, MAX_PATH, document_text(&document->title), _TRUNCATE);
        if (!*document_find_extension(title)) {
            MfcString extension;
            MfcStringInit(&extension);
            if (document->doc_template &&
                document->doc_template->vtable->get_doc_string(document->doc_template, &extension, 4) &&
                wcslen(title) + string_data(&extension)->length < MAX_PATH)
                wcsncat_s(title, MAX_PATH, document_text(&extension), _TRUNCATE);
            MfcStringDestroy(&extension);
        }
    }
    char *path_ansi = document_ansi(temp), *title_ansi = document_ansi(title);
    DocumentMapiFile attachment = {0, 0, (ULONG)-1, path_ansi, title_ansi, NULL};
    DocumentMapiMessage message;
    memset(&message, 0, sizeof message);
    message.file_count = 1;
    message.files = &attachment;

    MfcAppDoEnableModeless(FALSE);
    HWND top = NULL;
    MfcWindow *parent = MfcWindowFromHandle(MfcWindowGetSafeOwnerHandle(NULL, &top));
    SetCapture(parent ? parent->handle : NULL);
    SetFocus(NULL);
    if (parent)
        parent->flags |= 4;
    const ULONG error = send_mail(0, (ULONG_PTR)(parent ? parent->handle : NULL), &message, 9, 0);
    ReleaseCapture();
    if (parent) {
        parent->flags &= ~4u;
        EnableWindow(parent->handle, TRUE);
        SetActiveWindow(NULL);
        SetActiveWindow(parent->handle);
        MfcWindowSetFocus(parent);
    }
    if (top)
        EnableWindow(top, TRUE);
    MfcAppDoEnableModeless(TRUE);
    if (error != 0 && error != 1 && error != 3)
        MfcAfxMessageBoxResource(mfc_idp_failed_mapi_send, 0, (UINT)-1);
    if (remove_temp) {
        MfcException *exception = mfc_call_guarded(document_remove_guarded, temp, NULL);
        if (exception)
            MfcExceptionDelete(exception);
    }
    MfcOperatorDelete(path_ansi);
    MfcOperatorDelete(title_ansi);
    MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
}

// [MAIL] MAPI=1 且找得到 MAPI32.DLL 才啟用；不可用時從選單移除該項與多餘的分隔線。
void __attribute__((thiscall)) MfcDocumentOnUpdateFileSendMail(MfcDocument *document, MfcCommandUi *ui) {
    (void)document;
    static LONG available = -1;
    if (InterlockedCompareExchange(&available, -1, -1) == -1) {
        WCHAR found[MAX_PATH];
        const LONG value = GetProfileIntW(L"MAIL", L"MAPI", 0) && SearchPathW(NULL, L"MAPI32.DLL", NULL, MAX_PATH, found, NULL);
        InterlockedExchange(&available, value);
    }
    ui->vtable->enable(ui, available != 0);
    if (available || !ui->menu)
        return;
    const HMENU menu = ui->menu->handle;
    const UINT before = GetMenuState(menu, ui->index - 1, MF_BYPOSITION);
    const UINT after = GetMenuState(menu, ui->index + 1, MF_BYPOSITION);
    RemoveMenu(menu, ui->index, MF_BYPOSITION);
    if ((before & after & MF_SEPARATOR)) {
        if (before != (UINT)-1)
            RemoveMenu(menu, ui->index - 1, MF_BYPOSITION);
        else if (after != (UINT)-1)
            RemoveMenu(menu, ui->index, MF_BYPOSITION);
    }
}

// ---- 建構、解構與 vtable ----

static void *__attribute__((thiscall)) document_destroy(MfcDocument *document, UINT flags);

// CDocument 的共用槽：衍生的 COleDocument 家族以此為底，再覆寫各自的槽（後出現的初始值生效）。
#define MFC_DOCUMENT_SLOTS \
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4}, \
    .on_command_message = (MfcCommandMessage)MfcDocumentOnCmdMsg, \
    .on_final_release = (MfcFinalRelease)MfcDocumentOnFinalRelease, \
    MFC_COMMAND_TARGET_COM_METHODS, \
    .interface_map = MfcDocumentInterfaceMap, .message_map = MfcDocumentMessageMap, \
    .get_adapter = MfcDocumentGetAdapter, .set_title = MfcDocumentSetTitle, .set_path_name = MfcDocumentSetPathName, \
    .clear_path_name = MfcDocumentClearPathName, .is_modified = MfcDocumentIsModified, \
    .set_modified_flag = MfcDocumentSetModifiedFlag, .first_view = MfcDocumentGetFirstViewPosition, \
    .next_view = MfcDocumentGetNextView, .on_changed_view_list = MfcDocumentOnChangedViewList, \
    .delete_contents = MfcDocumentDeleteContents, .on_new_document = MfcDocumentOnNewDocument, \
    .on_open_document = MfcDocumentOnOpenDocument, .on_save_document = MfcDocumentOnSaveDocument, \
    .close = MfcDocumentOnCloseDocument, .report_save_load_exception = (void *)MfcDocumentReportSaveLoadException, \
    .get_file = (void *)MfcDocumentGetFile, .release_file = (void *)MfcDocumentReleaseFile, \
    .on_before_rich_preview_font_changed = MfcDocumentOnRichPreviewNotification, \
    .on_rich_preview_font_changed = MfcDocumentOnRichPreviewNotification, \
    .on_rich_preview_text_color_changed = MfcDocumentOnRichPreviewNotification, \
    .on_rich_preview_back_color_changed = MfcDocumentOnRichPreviewNotification, \
    .on_rich_preview_site_changed = MfcDocumentOnRichPreviewNotification, \
    .on_rich_preview_unload = MfcDocumentOnRichPreviewUnload, \
    .load_document_from_stream = MfcDocumentLoadDocumentFromStream, .get_thumbnail = (void *)MfcDocumentGetThumbnail, \
    .initialize_search_content = MfcDocumentInitializeSearchContent, .clear_chunk_list = MfcDocumentClearChunkList, \
    .set_chunk_value = (void *)MfcDocumentSetChunkValue, .begin_read_chunks = MfcDocumentBeginReadChunks, \
    .read_next_chunk_value = (void *)MfcDocumentReadNextChunkValue, .remove_chunk = MfcDocumentRemoveChunk, \
    .find_chunk = MfcDocumentFindChunk, .on_document_event = MfcDocumentOnDocumentEvent, \
    .can_close_frame = MfcDocumentCanCloseFrame, .save_modified = MfcDocumentSaveModified, \
    .pre_close_frame = MfcDocumentPreCloseFrame, .do_save = MfcDocumentDoSave, .do_file_save = MfcDocumentDoFileSave, \
    .update_frame_counts = MfcDocumentUpdateFrameCounts, .get_default_menu = MfcDocumentGetDefaultMenu, \
    .get_default_accelerator = MfcDocumentGetDefaultAccelerator, .on_idle = MfcDocumentOnIdle, \
    .on_load_document_from_stream = MfcDocumentOnLoadDocumentFromStream, \
    .on_preview_handler_query_focus = MfcDocumentOnPreviewHandlerQueryFocus, \
    .on_preview_handler_translate_accelerator = MfcDocumentOnPreviewHandlerTranslateAccelerator, \
    .on_create_preview_frame = MfcDocumentOnCreatePreviewFrame, .on_unload_handler = MfcDocumentOnUnloadHandler, \
    .on_draw_thumbnail = (void *)MfcDocumentOnDrawThumbnail

static const MfcDocumentVtable document_vtable = {
    .runtime_class = (void *)MfcClassCDocument, .destroy = (void *)document_destroy, MFC_DOCUMENT_SLOTS,
};

_Static_assert(offsetof(MfcDocumentVtable, do_save) == 0xe8 && offsetof(MfcDocumentVtable, find_chunk) == 0xd4 &&
               offsetof(MfcDocumentVtable, on_draw_thumbnail) == 0x114, "CDocument vtable 槽位");

MfcDocument *__attribute__((thiscall)) MfcDocumentConstruct(MfcDocument *document) {
    MfcCommandTargetInit(&document->target);
    document->vtable = &document_vtable;
    MfcStringInit(&document->title);
    MfcStringInit(&document->path_name);
    MfcPtrListConstruct(&document->views, 10);
    SetRectEmpty(&document->host_rect);
    document->site = NULL;
    MfcPtrListConstruct(&document->chunks, 10);
    font_construct((MfcGdiObject *)&document->preview_font);
    document->initialize_with_stream = document_stream_part_vtable;
    document->preview_handler = document_preview_part_vtable;
    document->preview_visuals = document_visuals_part_vtable;
    document->object_with_site = document_site_part_vtable;
    document->ole_window = document_window_part_vtable;
    document->doc_template = NULL;
    document->modified = FALSE;
    document->auto_delete = TRUE;
    document->embedded = FALSE;
    document->stream = NULL;
    document->host_window = NULL;
    document->preview_frame = NULL;
    document->stream_mode = 0;
    document->thumbnail_mode = document->preview_handler_mode = document->search_mode = FALSE;
    document->read_chunk = NULL;
    document->document_adapter = NULL;
    document->preview_site = NULL;
    document->final_release = document->ole_locked = FALSE;
    document->preview_text_color = 0;
    document->preview_back_color = 0xffffff;
    return document;
}

void __attribute__((thiscall)) MfcDocumentDestruct(MfcDocument *document) {
    MfcDocumentDisconnectViews(document);
    if (document->doc_template)
        document->doc_template->vtable->remove_document(document->doc_template, document);
    if (document->stream) {
        document->stream->lpVtbl->Release(document->stream);
        document->stream = NULL;
    }
    if (document->document_adapter)
        ((MfcDocument **)document->document_adapter)[2] = NULL;
    if (document->preview_site) {
        document->preview_site->lpVtbl->Release(document->preview_site);
        document->preview_site = NULL;
    }
    MfcDocumentClearChunkList(document);
    MfcGdiObjectDestruct((MfcGdiObject *)&document->preview_font);
    MfcObListRemoveAll(&document->chunks);
    if (document->site) {
        document->site->lpVtbl->Release(document->site);
        document->site = NULL;
    }
    MfcObListRemoveAll(&document->views);
    MfcStringDestroy(&document->path_name);
    MfcStringDestroy(&document->title);
    MfcCommandTargetDestroy(&document->target);
}

static void *__attribute__((thiscall)) document_destroy(MfcDocument *document, UINT flags) {
    return object_delete(document, flags, (MfcObjectDestructor)MfcDocumentDestruct, sizeof(*document));
}

static const MfcFileVtable mirror_file_vtable = {
    MFC_SLOT(MfcClassCFile), MFC_SLOT(mirror_file_destroy), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),
    MFC_SLOT(MfcDefault_ret_4),
    MfcFileGetPosition, MfcFileGetFileName, MfcFileGetFileTitle, MfcFileGetFilePath, MfcFileSetFilePath,
    MfcFileOpenTransacted, (void *)MfcMirrorFileOpen, MfcFileDuplicate, MfcFileSeek, MfcFileSetLength, MfcFileGetLength,
    MfcFileRead, MfcFileWrite, MfcFileLockRange, MfcFileUnlockRange, (void *)MfcMirrorFileAbort, MfcFileFlush,
    (void *)MfcMirrorFileClose, MfcFileGetBufferPtr,
};
