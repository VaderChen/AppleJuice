#include <stdlib.h>

#include "guest_mfc140u_app_text.inc"
#include "guest_mfc140u_app_profile.inc"

static const MfcWinThreadVtable default_win_thread_vtable;
static const MfcWinAppVtable default_win_app_vtable;

// m_dwRestartManagerSupportFlags 的各個位元（AFX_RESTART_MANAGER_*）。
enum {
    mfc_restart_registered = 1,
    mfc_recovery_registered = 2,
    mfc_restart_autosave_at_restart = 0x04,
    mfc_restart_autosave_at_interval = 0x08,
    mfc_restart_reopen_previous_files = 0x10,
    mfc_restart_restore_autosaved_files = 0x20,
    mfc_idle_update_command_ui = 0x0363,
    mfc_signature_thread_message = 31,
    mfc_shell_register = 6,
    mfc_shell_unregister = 7,
};

static const MfcWinAppVtable *mfc_app_vtable(const MfcWinApp *app) {
    return (const MfcWinAppVtable *)app->thread.vtable;
}

static MfcWinApp *current_app(void) { return (MfcWinApp *)AfxGetModuleState()->application; }

// 內部文件與控制項使用 UTF-16。呼叫客體衍生類的虛擬方法時回到該模組的文字 ABI。
static UINT mfc_app_get_profile_int_wide(MfcWinApp *app, LPCWSTR section, LPCWSTR entry, int fallback) {
    MfcString section_text = {0}, entry_text = {0};
    const MfcAppChar *key = mfc_app_text_from_wide(&section_text, section);
    const MfcAppChar *name = mfc_app_text_from_wide(&entry_text, entry);
    const UINT result = mfc_app_vtable(app)->get_profile_int(app, key, name, fallback);
    mfc_app_text_release(&entry_text);
    mfc_app_text_release(&section_text);
    return result;
}

static BOOL mfc_app_write_profile_int_wide(MfcWinApp *app, LPCWSTR section, LPCWSTR entry, int value) {
    MfcString section_text = {0}, entry_text = {0};
    const MfcAppChar *key = mfc_app_text_from_wide(&section_text, section);
    const MfcAppChar *name = mfc_app_text_from_wide(&entry_text, entry);
    const BOOL result = mfc_app_vtable(app)->write_profile_int(app, key, name, value);
    mfc_app_text_release(&entry_text);
    mfc_app_text_release(&section_text);
    return result;
}

static BOOL mfc_app_write_profile_string_wide(MfcWinApp *app, LPCWSTR section, LPCWSTR entry, LPCWSTR value) {
    MfcString section_text = {0}, entry_text = {0}, value_text = {0};
    const MfcAppChar *key = mfc_app_text_from_wide(&section_text, section);
    const MfcAppChar *name = mfc_app_text_from_wide(&entry_text, entry);
    const MfcAppChar *data = mfc_app_text_from_wide(&value_text, value);
    const BOOL result = mfc_app_vtable(app)->write_profile_string(app, key, name, data);
    mfc_app_text_release(&value_text);
    mfc_app_text_release(&entry_text);
    mfc_app_text_release(&section_text);
    return result;
}

static void mfc_app_get_profile_string_wide(MfcWinApp *app, MfcString *out, LPCWSTR section, LPCWSTR entry, LPCWSTR fallback) {
#ifdef MFC_ANSI_APP
    MfcString section_text = {0}, entry_text = {0}, fallback_text = {0}, result;
    const MfcAppChar *key = mfc_app_text_from_wide(&section_text, section);
    const MfcAppChar *name = mfc_app_text_from_wide(&entry_text, entry);
    const MfcAppChar *data = mfc_app_text_from_wide(&fallback_text, fallback);
    mfc_app_vtable(app)->get_profile_string(app, &result, key, name, data);
    MfcStringInitOtherCountW(out, result.characters, string_data(&result)->length);
    MfcStringDestroy(&result);
    mfc_app_text_release(&fallback_text);
    mfc_app_text_release(&entry_text);
    mfc_app_text_release(&section_text);
#else
    mfc_app_vtable(app)->get_profile_string(app, out, section, entry, fallback);
#endif
}

#include "guest_mfc140u_message_box.inc"

const MfcMessageMap *WINAPI MfcCommandTargetThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {{0}};
    static const MfcMessageMap map = {NULL, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcCommandTargetMessageMap(const void *object) {
    (void)object;
    return MfcCommandTargetThisMessageMap();
}

// 介面對應與其他 CCmdTarget COM 對應表由 guest_mfc140u_interfaces.inc 提供。

void *__attribute__((thiscall)) MfcAppGetFirstDocTemplatePosition(const MfcWinApp *app) {
    const MfcDocManager *manager = app->document_manager;
    return manager ? manager->vtable->first_template(manager) : NULL;
}

MfcDocTemplate *__attribute__((thiscall)) MfcAppGetNextDocTemplate(const MfcWinApp *app, void **position) {
    const MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
    return manager->vtable->next_template(manager, position);
}

BOOL __attribute__((thiscall)) MfcAppRegister(MfcWinApp *app) {
    // 基底沒有應用程式自訂的註冊工作，衍生類可覆寫此虛擬方法。
    (void)app;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcAppUnregister(MfcWinApp *app) {
    enum { cn_ole_unregister = -4 };
    for (void *position = MfcAppGetFirstDocTemplatePosition(app); position;) {
        MfcDocTemplate *doc_template = MfcAppGetNextDocTemplate(app, &position);
        if (doc_template)
            doc_template->vtable->on_command(doc_template, 0, cn_ole_unregister, NULL, NULL);
    }
    unregister_app_profile(app);
    return TRUE;
}

MfcDocument *__attribute__((thiscall)) MfcDocManagerOpenDocumentFile(MfcDocManager *, LPCWSTR);
MfcDocument *__attribute__((thiscall)) MfcDocManagerOpenDocumentFileMru(MfcDocManager *, LPCWSTR, BOOL);
MfcDocument *__attribute__((thiscall)) MfcAppOpenDocumentWithMru(MfcWinApp *, const MfcAppChar *, BOOL);

MfcDocument *__attribute__((thiscall)) MfcAppOpenDocument(MfcWinApp *app, const MfcAppChar *name) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
#ifdef MFC_ANSI_APP
    if (manager->vtable->open == MfcDocManagerOpenDocumentFile)
        return MfcAppOpenDocumentWithMru(app, name, TRUE);
    typedef MfcDocument *(__attribute__((thiscall)) *OpenDocument)(MfcDocManager *, LPCSTR);
    return ((OpenDocument)(void *)manager->vtable->open)(manager, name);
#else
    return manager->vtable->open(manager, name);
#endif
}

MfcDocument *__attribute__((thiscall)) MfcAppOpenDocumentWithMru(MfcWinApp *app, const MfcAppChar *name, BOOL add_to_mru) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
#ifdef MFC_ANSI_APP
    if (manager->vtable->open_with_mru != MfcDocManagerOpenDocumentFileMru) {
        typedef MfcDocument *(__attribute__((thiscall)) *OpenDocument)(MfcDocManager *, LPCSTR, BOOL);
        return ((OpenDocument)(void *)manager->vtable->open_with_mru)(manager, name, add_to_mru);
    }
#endif
    MfcString converted = {0};
    MfcDocument *document = manager->vtable->open_with_mru(manager, mfc_app_text_to_wide(&converted, name), add_to_mru);
    mfc_app_text_release(&converted);
    return document;
}

static MfcDocument *mfc_app_open_document_wide(MfcWinApp *app, LPCWSTR name) {
    const MfcWinAppVtable *table = mfc_app_vtable(app);
    MfcString converted = {0};
    const MfcAppChar *native = mfc_app_text_from_wide(&converted, name);
    MfcDocument *document = (table && table->open_document ? table->open_document : MfcAppOpenDocument)(app, native);
    mfc_app_text_release(&converted);
    return document;
}

static MfcDocument *mfc_app_open_document_with_mru_wide(MfcWinApp *app, LPCWSTR name, BOOL add_to_mru) {
    MfcString converted = {0};
    MfcDocument *document = mfc_app_vtable(app)->open_document_with_mru(app, mfc_app_text_from_wide(&converted, name), add_to_mru);
    mfc_app_text_release(&converted);
    return document;
}

BOOL __attribute__((thiscall)) MfcAppSaveAllModified(MfcWinApp *app) {
    MfcDocManager *manager = app->document_manager;
    return manager ? manager->vtable->save_all(manager) : TRUE;
}

void __attribute__((thiscall)) MfcAppCloseAllDocuments(MfcWinApp *app, BOOL end_session) {
    MfcDocManager *manager = app->document_manager;
    if (manager)
        manager->vtable->close_all(manager, end_session);
}

int __attribute__((thiscall)) MfcAppGetOpenDocumentCount(MfcWinApp *app) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
    return manager->vtable->count_open(manager);
}

void __attribute__((thiscall)) MfcAppOnFileNew(MfcWinApp *app) {
    MfcDocManager *manager = app->document_manager;
    if (manager)
        manager->vtable->file_new(manager);
}

void __attribute__((thiscall)) MfcAppOnFileOpen(MfcWinApp *app) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
    manager->vtable->file_open(manager);
}

void __attribute__((thiscall)) MfcRecentFilesAddWithAppId(MfcRecentFiles *, LPCWSTR, LPCWSTR);

void __attribute__((thiscall)) MfcAppAddRecentFile(MfcWinApp *app, const MfcAppChar *path) {
    if (!path)
        AfxThrowInvalidArgException();
    MfcRecentFiles *recent = app->recent_files;
    if (!recent)
        return;
#ifdef MFC_ANSI_APP
    if (recent->vtable->add_app != MfcRecentFilesAddWithAppId) {
        typedef void (__attribute__((thiscall)) *AddFile)(MfcRecentFiles *, LPCSTR, LPCSTR);
        ((AddFile)(void *)recent->vtable->add_app)(recent, path, app->app_id);
        return;
    }
#endif
    MfcString file_name = {0}, app_id = {0};
    const WCHAR *wide_path = mfc_app_text_to_wide(&file_name, path);
    const WCHAR *wide_app_id = mfc_app_text_to_wide(&app_id, app->app_id);
    recent->vtable->add_app(recent, wide_path, wide_app_id);
    mfc_app_text_release(&app_id);
    mfc_app_text_release(&file_name);
}

void __attribute__((thiscall)) MfcAppUpdateRecentFileMenu(MfcWinApp *app, MfcCommandUi *ui) {
    if (!ui)
        AfxThrowInvalidArgException();
    MfcRecentFiles *recent = app->recent_files;
    if (recent)
        recent->vtable->update_menu(recent, ui);
    else
        ui->vtable->enable(ui, FALSE);
}

enum { mfc_id_file_mru_first = 0xe110, mfc_id_file_mru_last = 0xe11f, mfc_id_app_exit = 0xe141 };

BOOL __attribute__((thiscall)) MfcAppOpenRecentFile(MfcWinApp *app, UINT id) {
    MfcRecentFiles *recent = app->recent_files;
    if (!recent || id < mfc_id_file_mru_first || id - mfc_id_file_mru_first >= (UINT)recent->count)
        return FALSE;
    const int index = (int)(id - mfc_id_file_mru_first);
    MfcDocument *opened;
#ifdef MFC_ANSI_APP
    if (recent->vtable->add_app != MfcRecentFilesAddWithAppId) {
        const MfcWinAppVtable *table = mfc_app_vtable(app);
        opened = (table && table->open_document ? table->open_document : MfcAppOpenDocument)(app, recent->paths[index].characters);
    } else
#endif
        opened = mfc_app_open_document_wide(app, recent->paths[index].characters);
    if (!opened)
        recent->vtable->remove(recent, index);
    return TRUE;
}

void __attribute__((thiscall)) MfcAppOnExitCommand(MfcWinApp *app) {
    if (app->thread.main_window)
        SendMessageW(app->thread.main_window->handle, WM_CLOSE, 0, 0);
}

const MfcMessageMap *WINAPI MfcAppThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_COMMAND, 0, mfc_id_app_exit, mfc_id_app_exit, 58, MfcAppOnExitCommand},
        {WM_COMMAND, (UINT)-1, mfc_id_file_mru_first, mfc_id_file_mru_first, 66, MfcAppUpdateRecentFileMenu},
        {WM_COMMAND, 0, mfc_id_file_mru_first, mfc_id_file_mru_last, 61, MfcAppOpenRecentFile},
        {0}
    };
    static const MfcMessageMap map = {MfcCommandTargetThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *__attribute__((thiscall)) MfcAppMessageMap(const void *object) {
    (void)object;
    return MfcAppThisMessageMap();
}

void __attribute__((thiscall)) MfcAppWaitCursor(MfcWinApp *app, int action) {
    if (action < -1 || action > 1)
        AfxThrowInvalidArgException();
    HCURSOR waiting = LoadCursorW(NULL, MAKEINTRESOURCEW(32514));
    if (!waiting)
        AfxThrowInvalidArgException();
    EnterCriticalSection(&library_lock);
    app->wait_cursor_count += action;
    if (app->wait_cursor_count > 0) {
        const HCURSOR previous = SetCursor(waiting);
        if (action == 1 && app->wait_cursor_count == 1)
            app->saved_cursor = previous;
    } else {
        app->wait_cursor_count = 0;
        SetCursor(app->saved_cursor);
    }
    LeaveCriticalSection(&library_lock);
}

LRESULT WINAPI AfxInternalProcessWndProcException(MfcException *exception, const MSG *message) {
    (void)exception;
    if (message->message == WM_CREATE)
        return -1;
    if (message->message == WM_PAINT)
        ValidateRect(message->hwnd, NULL);
    return 0;
}

LRESULT __attribute__((thiscall)) MfcThreadProcessWndProcException(MfcWinThread *thread, MfcException *exception,
                                                                 const MSG *message) {
    (void)thread;
    return AfxInternalProcessWndProcException(exception, message);
}

LRESULT __attribute__((thiscall)) MfcAppProcessWndProcException(MfcWinThread *thread, MfcException *exception,
                                                              const MSG *message) {
    if (!exception || !message)
        AfxThrowInvalidArgException();
    if (message->message == WM_CREATE || message->message == WM_PAINT)
        return MfcThreadProcessWndProcException(thread, exception, message);

    enum { failed_operation = 0xf108, failed_command = 0xf109 };
    const BOOL command = message->message == WM_COMMAND;
    const UINT failure = command && !message->lParam ? failed_command : failed_operation;
    const MfcRuntimeClass *runtime = exception->vtable->runtime_class(exception);
    if (MfcClassIsDerivedFrom(runtime, memory_runtime_class(NULL)))
        exception->vtable->report_error(exception, MB_SYSTEMMODAL | MB_ICONEXCLAMATION, failure);
    else if (!MfcClassIsDerivedFrom(runtime, user_exception_runtime_class(NULL)))
        exception->vtable->report_error(exception, MB_ICONHAND, failure);
    return command;
}

LRESULT WINAPI AfxProcessWndProcException(MfcException *exception, const MSG *message) {
    MfcWinThread *thread = AfxGetThread();
    return thread && thread->vtable && thread->vtable->process_exception
        ? thread->vtable->process_exception(thread, exception, message)
        : AfxInternalProcessWndProcException(exception, message);
}

MfcWindow *__attribute__((thiscall)) MfcThreadGetMainWnd(MfcWinThread *thread) {
    if (thread->active_window)
        return thread->active_window;
    if (thread->main_window)
        return thread->main_window;
    return MfcWindowFromHandle(GetActiveWindow());
}

BOOL __attribute__((thiscall)) MfcThreadDispatchThreadMessage(MfcWinThread *thread, MSG *message) {
    if (message->hwnd || !thread->vtable || !thread->vtable->message_map)
        return FALSE;
    const MfcMessageMap *map = thread->vtable->message_map(thread);
    for (; map; map = map->base ? map->base() : NULL) {
        const MfcMessageMapEntry *entry = map->entries;
        for (; entry && entry->signature; ++entry) {
            const BOOL registered = entry->message == 0xc000 && entry->signature >= 0x10000;
            if (!registered && entry->signature != mfc_signature_thread_message)
                continue;
            const UINT id = registered ? *(const UINT *)(uintptr_t)entry->signature : entry->message;
            if (id == message->message && entry->code == 0 && entry->first_id == 0 && entry->last_id == 0) {
                typedef void (__attribute__((thiscall)) *ThreadMessage)(MfcWinThread *, WPARAM, LPARAM);
                ((ThreadMessage)entry->method)(thread, message->wParam, message->lParam);
                return TRUE;
            }
        }
    }
    return FALSE;
}

static BOOL thread_pre_translate(MfcWinThread *thread, MSG *message) {
    if (thread && !message->hwnd && MfcThreadDispatchThreadMessage(thread, message))
        return TRUE;
    MfcWindow *main = thread ? thread->main_window : NULL;
    if (MfcWindowWalkPreTranslateTree(main ? main->handle : NULL, message))
        return TRUE;
    return main && main->vtable && main->vtable->pre_translate && message->hwnd &&
        main->handle != message->hwnd && !IsChild(main->handle, message->hwnd) &&
        main->vtable->pre_translate(main, message);
}

BOOL __cdecl AfxInternalPreTranslateMessage(MSG *message) { return thread_pre_translate(AfxGetThread(), message); }

BOOL __attribute__((thiscall)) MfcThreadPreTranslateMessage(MfcWinThread *thread, MSG *message) {
    return thread_pre_translate(thread, message);
}

BOOL __attribute__((thiscall)) MfcThreadProcessMessageFilter(MfcWinThread *thread, int code, MSG *message) {
    if (!message)
        return FALSE;
    if (code == MSGF_MENU) {
        enum { id_help = 0xe146 };
        MfcFrameWindow *frame = MfcWindowGetTopLevelFrame(MfcWindowFromHandle(message->hwnd));
        if (!frame || !MfcFrameIsTracking(frame) || !frame->help_mode || !thread->main_window)
            return FALSE;
        if (message->message != WM_LBUTTONUP && (message->message != WM_KEYDOWN || message->wParam != VK_RETURN))
            return FALSE;
        MfcWindow *main = current_app() ? mfc_application_main_window() : thread->main_window;
        if (!main)
            return FALSE;
        SendMessageW(main->handle, WM_COMMAND, id_help, 0);
        return TRUE;
    }
    if (code != MSGF_DIALOGBOX || !thread->active_window ||
        message->message < WM_KEYFIRST || message->message > WM_KEYLAST)
        return FALSE;

    MfcThreadState *state = AfxGetThreadState();
    if (state->in_message_filter)
        return FALSE;
    state->in_message_filter = TRUE;
    MSG copy = *message;
    const MfcWinThreadVtable *table = thread->vtable;
    const BOOL handled = MfcWindowIsEnabled(thread->active_window) &&
        (table && table->pre_translate ? table->pre_translate : MfcThreadPreTranslateMessage)(thread, &copy);
    state->in_message_filter = FALSE;
    return handled;
}

static void update_idle_children(HWND parent) {
    for (HWND child = GetWindow(parent, GW_CHILD); child;) {
        const HWND next = GetWindow(child, GW_HWNDNEXT);
        if (MfcWindowFromHandlePermanent(child))
            SendMessageW(child, mfc_idle_update_command_ui, TRUE, 0);
        if (IsWindow(child))
            update_idle_children(child);
        child = next;
    }
}

BOOL __attribute__((thiscall)) MfcThreadOnIdle(MfcWinThread *thread, LONG count) {
    if (count <= 0 && thread->main_window) {
        const HWND window = thread->main_window->handle;
        if (window && IsWindowVisible(window)) {
            SendMessageW(window, mfc_idle_update_command_ui, TRUE, 0);
            update_idle_children(window);
        }
    }
    // 其餘框架（m_frameList）：先處理延後顯示，再更新可見或待顯示框架的命令 UI。
    if (count <= 0) {
        for (MfcFrameWindow *frame = AfxGetModuleThreadState()->frame_list_head; frame; frame = frame->next_frame) {
            const HWND window = frame->window.handle;
            if (!window || &frame->window == thread->main_window)
                continue;
            if (frame->show_delay == SW_HIDE)
                MfcWindowShow(&frame->window, frame->show_delay);
            if (IsWindowVisible(window) || frame->show_delay >= 0) {
                SendMessageW(window, mfc_idle_update_command_ui, TRUE, 0);
                update_idle_children(window);
            }
            if (frame->show_delay > SW_HIDE)
                MfcWindowShow(&frame->window, frame->show_delay);
            frame->show_delay = -1;
        }
    }
    // CWinThread::OnIdle：未鎖定時以 AfxLockTempMaps／AfxUnlockTempMaps 回收暫時物件並讓 OLE 釋放程式庫。
    if (count > 0 && !temp_maps_locked()) {
        AfxLockTempMaps();
        AfxUnlockTempMaps(TRUE);
    }
    return count < 1;
}

int __attribute__((thiscall)) MfcThreadExitInstance(MfcWinThread *thread) {
    (void)thread;
    return (int)AfxGetCurrentMessage()->wParam;
}

int __attribute__((thiscall)) MfcThreadRun(MfcWinThread *thread) {
    MSG *message = AfxGetCurrentMessage();
    BOOL idle = TRUE;
    LONG count = 0;
    for (;;) {
        while (idle && !MFC_APP_VARIANT(PeekMessage)(message, NULL, 0, 0, PM_NOREMOVE)) {
            const MfcWinThreadVtable *table = thread->vtable;
            idle = (table && table->on_idle ? table->on_idle : MfcThreadOnIdle)(thread, count);
            if (count != LONG_MAX)
                ++count;
        }
        do {
            const MfcWinThreadVtable *table = thread->vtable;
            if (!(table && table->pump ? table->pump : MfcThreadPumpMessage)(thread)) {
                const MfcThreadRoutine exit_instance = table ? table->exit_instance : NULL;
                return (exit_instance ? exit_instance : MfcThreadExitInstance)(thread);
            }
            if ((table && table->is_idle ? table->is_idle : MfcThreadIsIdleMessage)(thread, message)) {
                idle = TRUE;
                count = 0;
            }
        } while (MFC_APP_VARIANT(PeekMessage)(message, NULL, 0, 0, PM_NOREMOVE));
    }
}

BOOL __attribute__((thiscall)) MfcThreadInitInstance(MfcWinThread *thread) {
    // CWinThread 的 UI 模式由衍生類別建立視窗。一般 worker 由自己的程序進入。
    (void)thread;
    return FALSE;
}

MfcWinThread *__attribute__((thiscall)) MfcThreadInit(MfcWinThread *thread) {
    *thread = (MfcWinThread){.vtable = &default_win_thread_vtable, .refs = 1,
                             .module = AfxGetModuleState(), .auto_delete = TRUE};
    MfcThreadState *state = AfxGetThreadState();
    state->pump_message.message = WM_NULL;
    state->last_motion_message = WM_NULL;
    GetCursorPos(&state->last_motion);
    return thread;
}

MfcWinThread *__attribute__((thiscall)) MfcThreadInitWorker(MfcWinThread *thread, void *worker, void *argument) {
    MfcThreadInit(thread);
    thread->worker = worker;
    thread->worker_argument = argument;
    return thread;
}

void __attribute__((thiscall)) MfcThreadDestroy(MfcWinThread *thread) {
    unbind_app_thread(thread);
    if (thread->thread && thread->thread != GetCurrentThread())
        CloseHandle(thread->thread);
    thread->thread = NULL;
}

static MfcWinThread *__attribute__((thiscall)) delete_win_thread(MfcWinThread *thread, UINT flags) {
    MfcThreadDestroy(thread);
    if (flags & 1)
        free(thread);
    return thread;
}

void __attribute__((thiscall)) MfcWinThreadDelete(MfcWinThread *thread) {
    if (thread->auto_delete) {
        const MfcWinThreadVtable *table = thread->vtable;
        (table && table->destroy ? table->destroy : delete_win_thread)(thread, 1);
    }
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcThreadGetRuntimeClass(const MfcWinThread *thread) {
    (void)thread;
    return &mfc_class_CWinThread;
}
const MfcRuntimeClass *__attribute__((thiscall)) MfcAppGetRuntimeClass(const MfcWinThread *thread) {
    (void)thread;
    return &mfc_class_CWinApp;
}

static MfcAppChar *mfc_copy_app_text(const MfcAppChar *text, const MfcAppChar *suffix) {
    const size_t length = string_length(text, sizeof(*text)), tail = string_length(suffix, sizeof(*suffix));
    if (length >= SIZE_MAX / sizeof(*text) || tail > SIZE_MAX / sizeof(*text) - length - 1)
        AfxThrowMemoryException();
    MfcAppChar *result = malloc((length + tail + 1) * sizeof(*result));
    if (!result)
        AfxThrowMemoryException();
    string_move(result, text, length * sizeof(*result));
    string_move(result + length, suffix, tail * sizeof(*result));
    result[length + tail] = 0;
    return result;
}

static MfcAppChar *mfc_copy_app_text_from_wide(LPCWSTR text, const MfcAppChar *suffix) {
    MfcString converted = {0};
    MfcAppChar *result = mfc_copy_app_text(mfc_app_text_from_wide(&converted, text), suffix);
    mfc_app_text_release(&converted);
    return result;
}

MfcWinApp *__attribute__((thiscall)) MfcAppInit(MfcWinApp *app, const MfcAppChar *name) {
    MfcAppChar *owned_name = name ? mfc_copy_app_text(name, NULL) : NULL;
    *app = (MfcWinApp){0};
    MfcThreadInit(&app->thread);
    app->thread.vtable = &default_win_app_vtable.thread;
    app->thread.thread = GetCurrentThread();
    app->thread.id = GetCurrentThreadId();
    app->name = owned_name;
    app->safety_pool_size = 512;
    app->autosave_interval = 300000;
    app->taskbar_enabled = TRUE;
    app->taskbar_available = TRUE;
    OSVERSIONINFOW version = {.dwOSVersionInfoSize = sizeof(version)};
    app->windows7 = GetVersionExW(&version) && (version.dwMajorVersion > 6 ||
                             (version.dwMajorVersion == 6 && version.dwMinorVersion >= 1));
    bind_app_thread(&app->thread);
    EnterCriticalSection(&library_lock);
    app->thread.module->application = &app->thread;
    LeaveCriticalSection(&library_lock);
    return app;
}

static void release_app_language(MfcWinApp *app) {
    const HINSTANCE language = app->language;
    if (!language)
        return;
    MfcModuleState *module = app->thread.module;
    if (module && module->language == language)
        module->language = NULL;
    if (module && module->resource == language)
        module->resource = module->instance;
    app->language = NULL;
    AfxFreeLibrary(language);
}

static void delete_owned_object(void **slot, unsigned index) {
    void *object = *slot;
    if (object) {
        typedef void *(__attribute__((thiscall)) *DeletingDestructor)(void *, UINT);
        const DeletingDestructor destroy = (*(const DeletingDestructor **)object)[index];
        *slot = NULL;
        destroy(object, 1);
    }
}

void __attribute__((thiscall)) MfcAppDestroy(MfcWinApp *app) {
    MfcModuleState *module = app->thread.module;
    if (app->taskbar)
        app->taskbar->lpVtbl->Release(app->taskbar);
    if (app->taskbar3)
        app->taskbar3->lpVtbl->Release(app->taskbar3);
    if (app->com_initialized)
        CoUninitialize();
    delete_owned_object(&app->document_manager, 1);
    delete_owned_object(&app->recent_files, 7);
    delete_owned_object(&app->data_recovery_handler, 1);
    if (app->device_mode)
        GlobalFree(app->device_mode);
    if (app->device_names)
        GlobalFree(app->device_names);
    if (app->app_atom)
        GlobalDeleteAtom(app->app_atom);
    if (app->system_topic_atom)
        GlobalDeleteAtom(app->system_topic_atom);
    release_app_language(app);
    if (module) {
        EnterCriticalSection(&library_lock);
        if (module->application == &app->thread)
            module->application = NULL;
        if (module->application_name == app->name)
            module->application_name = NULL;
        LeaveCriticalSection(&library_lock);
    }
    // m_pszAppID 可能指向呼叫端的字面字串（SetAppID 不複製），MFC 解構時也不釋放它。
    free((void *)app->name);
    free((void *)app->registry_key);
    free((void *)app->exe_name);
    free((void *)app->help_path);
    free((void *)app->profile_name);
    MfcThreadDestroy(&app->thread);
}

static MfcWinThread *__attribute__((thiscall)) delete_win_app(MfcWinThread *thread, UINT flags) {
    MfcAppDestroy((MfcWinApp *)thread);
    if (flags & 1)
        free(thread);
    return thread;
}

static WCHAR *app_module_path(HINSTANCE instance, unsigned spare) {
    for (DWORD capacity = MAX_PATH; capacity <= 32768; capacity = capacity == 32768 ? 65536 :
                                                               capacity > 16384 ? 32768 : capacity * 2) {
        WCHAR *path = malloc((capacity + spare) * sizeof(*path));
        if (!path)
            AfxThrowMemoryException();
        const DWORD length = GetModuleFileNameW(instance, path, capacity);
        if (length && length < capacity)
            return path;
        free(path);
        if (!length)
            break;
    }
    return NULL;
}

static WCHAR *app_base_name(WCHAR *path) {
    WCHAR *name = path;
    for (WCHAR *at = path; *at; ++at)
        if (*at == '\\' || *at == '/')
            name = at + 1;
    return name;
}

static WCHAR *app_remove_extension(WCHAR *path) {
    WCHAR *extension = NULL, *end = app_base_name(path);
    for (; *end; ++end)
        if (*end == '.')
            extension = end;
    if (extension) {
        *extension = 0;
        return extension;
    }
    return end;
}

#include "guest_mfc140u_shell_command.inc"

// CWinApp::SetCurrentHandles：模組控制代碼、執行檔名、標題（AFX_IDS_APP_TITLE）、AppID（AFX_IDS_APP_ID）、
// 說明檔與設定檔名。已由應用程式指定的欄位保持不變。
static void app_set_current_handles(MfcWinApp *app) {
    MfcModuleState *module = app->thread.module ? app->thread.module : AfxGetModuleState();
    module->instance = app->instance;
    module->resource = app->instance;
    WCHAR *path = app_module_path(app->instance, 0);
    if (!path)
        AfxThrowUserException();
    app_remove_extension(path);
    const WCHAR *base = app_base_name(path);
    if (!app->exe_name)
        app->exe_name = mfc_copy_app_text_from_wide(base, NULL);
    if (!app->name) {
        WCHAR title[256];
        app->name = AfxLoadStringW(0xe000, title, ARRAYSIZE(title)) ? mfc_copy_app_text_from_wide(title, NULL)
                                                                 : mfc_copy_app_text(app->exe_name, NULL);
    }
    if (!app->app_id) {
        // 資源沒有 AppID 時與 MFC 相同使用常數空字串；解構不釋放 m_pszAppID。
        WCHAR id[256];
        app->app_id = AfxLoadStringW(0xe006, id, ARRAYSIZE(id)) ? mfc_copy_app_text_from_wide(id, NULL) : MFC_APP_TEXT("");
    }
    module->application_name = app->name;
    if (!app->help_path)
        app->help_path = mfc_copy_app_text_from_wide(path, app->help_type == 1 ? MFC_APP_TEXT(".CHM") : MFC_APP_TEXT(".HLP"));
    if (!app->profile_name)
        app->profile_name = mfc_copy_app_text_from_wide(base, MFC_APP_TEXT(".INI"));
    free(path);
}

void __attribute__((thiscall)) MfcAppSetCurrentHandles(MfcWinApp *app) { app_set_current_handles(app); }

BOOL WINAPI AfxWinInit(HINSTANCE instance, HINSTANCE previous, MfcAppChar *command_line, int show) {
    (void)previous;
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    MfcModuleState *module = AfxGetModuleState();
    module->instance = instance;
    module->resource = instance;
    MfcWinApp *app = current_app();
    if (app) {
        app->instance = instance;
        app->command_line = command_line;
        app->show_command = show;
        app_set_current_handles(app);
    }
    // 主執行緒同樣裝上訊息篩選掛勾（一般 DLL 的模組狀態除外）。
    if (!module->dll)
        AfxInitThread();
    return TRUE;
}

void WINAPI AfxWinTerm(void) {
    MfcWinApp *app = current_app();
    if (app && app->thread.ole_cleanup)
        app->thread.ole_cleanup(TRUE, FALSE);
    if (!AfxGetModuleState()->dll) {
        MfcThreadState *state = AfxGetThreadState();
        if (state->message_filter_hook) {
            UnhookWindowsHookEx(state->message_filter_hook);
            state->message_filter_hook = NULL;
        }
    }
    delete_temp_maps();
}

int WINAPI AfxWinMain(HINSTANCE instance, HINSTANCE previous, MfcAppChar *command_line, int show) {
    MfcWinThread *thread = AfxGetThread();
    MfcWinApp *app = current_app();
    int result = -1;
    if (AfxWinInit(instance, previous, command_line, show) && thread) {
        const MfcWinAppVtable *app_table = app ? mfc_app_vtable(app) : NULL;
        if (!app_table || !app_table->init_application || app_table->init_application(app)) {
            const MfcWinThreadVtable *table = thread->vtable;
            if (table && table->init_instance && table->init_instance(thread)) {
                result = (table->run ? table->run : MfcThreadRun)(thread);
            } else {
                MfcWindow *main = thread->main_window;
                if (main)
                    (main->vtable && main->vtable->destroy_window ? main->vtable->destroy_window : MfcWindowDestroyWindow)(main);
                result = (table && table->exit_instance ? table->exit_instance : MfcThreadExitInstance)(thread);
            }
        }
    }
    AfxWinTerm();
    return result;
}

typedef struct MfcPolicyValue { const WCHAR *name; DWORD bit; } MfcPolicyValue;
static const MfcPolicyValue explorer_policies[] = {
    {L"NoRun", 1}, {L"NoDrives", 2}, {L"RestrictRun", 4}, {L"NoNetConnectDisconnect", 8},
    {L"NoRecentDocsHistory", 32}, {L"NoClose", 64}, {NULL, 0}
};
static const MfcPolicyValue network_policies[] = {{L"NoEntireNetwork", 16}, {NULL, 0}};
static const MfcPolicyValue dialog_policies[] = {{L"NoPlacesBar", 128}, {L"NoBackButton", 256}, {L"NoFileMru", 512}, {NULL, 0}};
static const struct { const WCHAR *path; const MfcPolicyValue *values; } app_policies[] = {
    {L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer", explorer_policies},
    {L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Network", network_policies},
    {L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Comdlg32", dialog_policies},
};

BOOL __attribute__((thiscall)) MfcAppLoadSysPolicies(MfcWinApp *app) {
    DWORD result = 0;
    for (size_t index = 0; index < ARRAYSIZE(app_policies); ++index) {
        HKEY key;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, app_policies[index].path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
            continue;
        for (const MfcPolicyValue *value = app_policies[index].values; value->name; ++value) {
            DWORD type, data, size = sizeof(data);
            if (RegQueryValueExW(key, value->name, NULL, &type, (BYTE *)&data, &size) == ERROR_SUCCESS &&
                type == REG_DWORD && size == sizeof(data) && data)
                result |= value->bit;
        }
        RegCloseKey(key);
    }
    app->policies = result;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcAppGetSysPolicyValue(MfcWinApp *app, DWORD mask, BOOL *value) {
    if (!value)
        return FALSE;
    *value = (app->policies & mask) != 0;
    return TRUE;
}

void __attribute__((thiscall)) MfcAppSetRegistryKey(MfcWinApp *app, const MfcAppChar *key) {
    MfcAppChar *name = mfc_copy_app_text(app->name, NULL);
    MfcAppChar *registry = key ? mfc_copy_app_text(key, NULL) : NULL;
    free((void *)app->registry_key);
    free((void *)app->profile_name);
    app->registry_key = registry;
    app->profile_name = name;
}

void __attribute__((thiscall)) MfcAppSetRegistryKeyResource(MfcWinApp *app, UINT resource) {
    const HINSTANCE module = AfxFindStringResourceHandle(resource);
    WCHAR key[256];
    if (module && LoadStringW(module, resource, key, ARRAYSIZE(key))) {
        MfcString converted = {0};
        MfcAppSetRegistryKey(app, mfc_app_text_from_wide(&converted, key));
        mfc_app_text_release(&converted);
    }
}

// CDocManager 的靜態成員（bStaticInit、pStaticList、pStaticDocManager）：InitApplication 之前建立的範本暫存於此。
static BOOL doc_manager_static_init = TRUE;
static MfcList *doc_manager_static_list;
static MfcDocManager *doc_manager_static;
// 開啟最近使用檔案失敗時是否從清單移除（單一文件範本拒絕關閉目前文件時清除）。
static BOOL mfc_remove_from_mru = TRUE;

MfcDocManager *__attribute__((thiscall)) MfcDocManagerConstruct(MfcDocManager *manager);

BOOL __attribute__((thiscall)) MfcAppInitApplication(MfcWinApp *app) {
    if (doc_manager_static) {
        if (!app->document_manager)
            app->document_manager = doc_manager_static;
        doc_manager_static = NULL;
    }
    MfcDocManager *manager = app->document_manager;
    if (manager)
        manager->vtable->add_template(manager, NULL);
    else
        doc_manager_static_init = FALSE;
    const MfcWinAppVtable *table = mfc_app_vtable(app);
    (table && table->load_policies ? table->load_policies : MfcAppLoadSysPolicies)(app);
    return TRUE;
}

void __attribute__((thiscall)) MfcAppInitLibId(MfcWinApp *app) { (void)app; }

HINSTANCE __attribute__((thiscall)) MfcAppLoadLanguage(MfcWinApp *app) {
    WCHAR *path = app_module_path(app->instance, 8);
    if (!path)
        return NULL;
    WCHAR *extension = app_remove_extension(path);
    const LANGID languages[] = {GetUserDefaultUILanguage(), GetSystemDefaultUILanguage(), MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US)};
    HINSTANCE module = NULL;
    for (unsigned index = 0; index < ARRAYSIZE(languages) && !module; ++index) {
        if (index && (languages[index] == languages[0] || (index == 2 && languages[1] == languages[2])))
            continue;
        WCHAR suffix[4];
        if (GetLocaleInfoW(MAKELCID(languages[index], SORT_DEFAULT), LOCALE_SABBREVLANGNAME, suffix, ARRAYSIZE(suffix)) != 4)
            continue;
        string_move(extension, suffix, 3 * sizeof(WCHAR));
        string_move(extension + 3, L".dll", sizeof(L".dll"));
        module = AfxLoadLibraryEx(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    }
    free(path);
    return module;
}

static BOOL __attribute__((thiscall)) app_supports_restart(const MfcWinApp *app) {
    return (app->restart_support & mfc_restart_registered) != 0;
}
static BOOL __attribute__((thiscall)) app_supports_recovery(const MfcWinApp *app) {
    return (app->restart_support & mfc_recovery_registered) != 0;
}
// 下列四項在 MFC 是標頭內嵌的虛擬函式，預設虛擬表以相同位元判斷承接。
static BOOL __attribute__((thiscall)) app_supports_autosave_at_restart(const MfcWinApp *app) {
    return (app->restart_support & mfc_restart_autosave_at_restart) != 0;
}
static BOOL __attribute__((thiscall)) app_supports_autosave_at_interval(const MfcWinApp *app) {
    return (app->restart_support & mfc_restart_autosave_at_interval) != 0;
}
static BOOL __attribute__((thiscall)) app_reopen_previous_files(const MfcWinApp *app) {
    return (app->restart_support & mfc_restart_reopen_previous_files) != 0;
}
static BOOL __attribute__((thiscall)) app_restore_autosaved_files(const MfcWinApp *app) {
    return (app->restart_support & mfc_restart_restore_autosaved_files) != 0;
}
static DWORD __attribute__((thiscall)) app_recovery_ping_interval(const MfcWinApp *app) {
    (void)app;
    return RECOVERY_DEFAULT_PING_INTERVAL;
}

BOOL __attribute__((thiscall)) MfcAppIsTaskbarInteractionEnabled(MfcWinApp *app) {
    return app->windows7 && app->taskbar_enabled;
}

HRESULT __attribute__((thiscall)) MfcAppRegisterRestart(MfcWinApp *app, LPCWSTR command, DWORD flags,
                                                        APPLICATION_RECOVERY_CALLBACK callback, void *context,
                                                        DWORD interval, DWORD recovery_flags) {
    (void)app;
    HRESULT status = RegisterApplicationRestart(command, flags);
    if (SUCCEEDED(status) && callback)
        status = RegisterApplicationRecoveryCallback(callback, context, interval, recovery_flags);
    return status;
}

// 註冊給重新啟動管理員的復原回呼：轉給目前應用程式的 ApplicationRecoveryCallback 虛擬函式。
DWORD WINAPI AfxApplicationRecoveryWrapper(void *context) {
    MfcWinApp *app = current_app();
    return app ? mfc_app_vtable(app)->recovery_callback(app, context) : 0;
}

HRESULT __attribute__((thiscall)) MfcAppRegisterDefaultRestart(MfcWinApp *app, BOOL recover, const MfcString *restart_id) {
    const MfcWinAppVtable *table = mfc_app_vtable(app);
    WCHAR arguments[1025];
    WCHAR generated[39];
    MfcString command_text = {0}, identifier_text = {0};
    const LPCWSTR command = mfc_app_text_to_wide(&command_text, app->command_line ? app->command_line : MFC_APP_TEXT(""));
    size_t length = string_length(command, string_wide);
    size_t id_length = restart_id ? string_data(restart_id)->length : 0;
    const WCHAR *id = id_length ? restart_id->characters : NULL;
#ifdef MFC_ANSI_APP
    if (id_length) {
        MfcStringInitOtherCountW(&identifier_text, restart_id->characters, id_length);
        id_length = string_data(&identifier_text)->length;
        id = identifier_text.characters;
    }
#endif
    if (!id_length) {
        GUID guid;
        const HRESULT status = CoCreateGuid(&guid);
        if (FAILED(status)) {
            mfc_app_text_release(&command_text);
            mfc_app_text_release(&identifier_text);
            return status;
        }
        if (!StringFromGUID2(&guid, generated, ARRAYSIZE(generated))) {
            mfc_app_text_release(&command_text);
            mfc_app_text_release(&identifier_text);
            return E_FAIL;
        }
        id = generated + 1;
        id_length = 36;
    }
    static const WCHAR marker[] = L" /RestartByRestartManager:";
    const size_t prefix = ARRAYSIZE(marker) - 1;
    if (length >= ARRAYSIZE(arguments) || id_length + prefix >= ARRAYSIZE(arguments) - length) {
        mfc_app_text_release(&command_text);
        mfc_app_text_release(&identifier_text);
        return E_INVALIDARG;
    }
    string_move(arguments, command, length * sizeof(*arguments));
    string_move(arguments + length, marker, prefix * sizeof(*arguments));
    length += prefix;
    string_move(arguments + length, id, id_length * sizeof(*arguments));
    length += id_length;
    arguments[length] = 0;
    mfc_app_text_release(&command_text);
    mfc_app_text_release(&identifier_text);
    const DWORD flags = table && table->restart_flags ? table->restart_flags(app) : 0;
    void *parameter = recover && table && table->recovery_parameter ? table->recovery_parameter(app) : NULL;
    const DWORD interval = recover && table && table->recovery_interval ? table->recovery_interval(app) : RECOVERY_DEFAULT_PING_INTERVAL;
    return (table && table->register_restart ? table->register_restart : MfcAppRegisterRestart)(
        app, arguments, flags, recover ? AfxApplicationRecoveryWrapper : NULL, parameter, interval, 0);
}

BOOL __attribute__((thiscall)) MfcAppInitInstance(MfcWinThread *thread) {
    MfcWinApp *app = (MfcWinApp *)thread;
    const MfcWinAppVtable *table = mfc_app_vtable(app);
    (table && table->init_lib_id ? table->init_lib_id : MfcAppInitLibId)(app);
    const HINSTANCE language = (table && table->load_language ? table->load_language : MfcAppLoadLanguage)(app);
    if (app->language && app->language != language)
        release_app_language(app);
    app->language = language;
    if (language) {
        MfcModuleState *module = app->thread.module ? app->thread.module : AfxGetModuleState();
        module->resource = language;
        module->language = language;
    }
    if ((table && table->supports_restart ? table->supports_restart : app_supports_restart)(app)) {
        const BOOL recover = (table && table->supports_recovery ? table->supports_recovery : app_supports_recovery)(app);
        MfcString restart_id;
        MfcStringInit(&restart_id);
        (table && table->register_default_restart ? table->register_default_restart : MfcAppRegisterDefaultRestart)(app, recover, &restart_id);
        MfcStringDestroy(&restart_id);
    }
    return TRUE;
}

int __attribute__((thiscall)) MfcAppRun(MfcWinThread *thread) {
    if (!thread->main_window && AfxGetModuleState()->user_control)
        AfxPostQuitMessage(0);
    return MfcThreadRun(thread);
}

BOOL __attribute__((thiscall)) MfcAppOnIdle(MfcWinThread *thread, LONG count) {
    MfcWinApp *app = (MfcWinApp *)thread;
    if (count <= 1)
        MfcThreadOnIdle(thread, count);
    if (count <= 0) {
        for (void *position = MfcAppGetFirstDocTemplatePosition(app); position;) {
            MfcDocTemplate *document_template = MfcAppGetNextDocTemplate(app, &position);
            document_template->vtable->on_idle(document_template);
        }
        // 各文件已在 CDocument::OnIdle 依旗標自動儲存，這裡清除閒置自動儲存旗標。
        MfcDataRecoveryHandler *handler = mfc_app_vtable(app)->get_data_recovery_handler(app);
        if (handler)
            handler->vtable->set_save_document_info_on_idle(handler, FALSE);
    }
    return count < 1;
}

int __attribute__((thiscall)) MfcAppExitInstance(MfcWinThread *thread) {
    MfcWinApp *app = (MfcWinApp *)thread;
    const int command = is_dde_show_command(app->command_info) ? -1 : app->command_info->command;
    if (command != mfc_shell_register && command != mfc_shell_unregister && !AfxGetModuleState()->dll) {
        const MfcWinAppVtable *table = mfc_app_vtable(app);
        if (app->preview_pages && table && table->write_profile_int)
            table->write_profile_int(app, MFC_APP_TEXT("Settings"), MFC_APP_TEXT("PreviewPages"), app->preview_pages);
        if (app->recent_files) {
            MfcRecentFiles *recent = app->recent_files;
            recent->vtable->write_list(recent);
        }
    }
    if (app->dao_terminate)
        app->dao_terminate();
    release_app_language(app);
    return MfcThreadExitInstance(thread);
}

void MfcDefault_zero_0(void);
MfcDataRecoveryHandler *__attribute__((thiscall)) MfcAppGetDataRecoveryHandler(MfcWinApp *app);
BOOL __attribute__((thiscall)) MfcAppRestartInstance(MfcWinApp *app);
DWORD __attribute__((thiscall)) MfcAppApplicationRecoveryCallback(MfcWinApp *app, void *context);

#define MFC_THREAD_METHODS \
    .pre_translate = MfcThreadPreTranslateMessage, .pump = MfcThreadPumpMessage, \
    .on_final_release = MfcCommandTargetOnFinalRelease, \
    .is_idle = MfcThreadIsIdleMessage, .get_main_window = MfcThreadGetMainWnd, \
    .message_filter = MfcThreadProcessMessageFilter, \
    .interface_map = MfcCommandTargetInterfaceMap, \
    MFC_COMMAND_TARGET_DEFAULT_COM_METHODS, \
    .delete_thread = MfcWinThreadDelete

static const MfcWinThreadVtable default_win_thread_vtable = {
    MFC_THREAD_METHODS,
    .message_map = MfcCommandTargetMessageMap,
    .process_exception = MfcThreadProcessWndProcException,
    .runtime_class = MfcThreadGetRuntimeClass, .destroy = delete_win_thread,
    .init_instance = MfcThreadInitInstance, .run = MfcThreadRun,
    .on_idle = MfcThreadOnIdle, .exit_instance = MfcThreadExitInstance,
};

static const MfcWinAppVtable default_win_app_vtable = {
    .thread = {MFC_THREAD_METHODS,
        .message_map = MfcAppMessageMap,
        .process_exception = MfcAppProcessWndProcException,
        .runtime_class = MfcAppGetRuntimeClass, .destroy = delete_win_app,
        .init_instance = MfcAppInitInstance, .run = MfcAppRun,
        .on_idle = MfcAppOnIdle, .exit_instance = MfcAppExitInstance},
    .get_profile_int = MfcAppGetProfileInt, .write_profile_int = MfcAppWriteProfileInt,
    .get_profile_string = MfcAppGetProfileString, .write_profile_string = MfcAppWriteProfileString,
    .get_profile_binary = MfcAppGetProfileBinary, .write_profile_binary = MfcAppWriteProfileBinary,
    .init_lib_id = MfcAppInitLibId, .init_application = MfcAppInitApplication,
    .register_app = MfcAppRegister, .unregister_app = MfcAppUnregister,
    .message_box = MfcAppDoMessageBox,
    .open_document = MfcAppOpenDocument, .open_document_with_mru = MfcAppOpenDocumentWithMru,
    .add_recent_file = MfcAppAddRecentFile, .save_all_modified = MfcAppSaveAllModified, .wait_cursor = MfcAppWaitCursor,
    .on_dde = MfcAppOnDdeCommand,
    .win_help = MfcAppWinHelp, .html_help = MfcAppHtmlHelp, .win_help_internal = MfcAppWinHelpInternal,
    .register_restart = MfcAppRegisterRestart, .register_default_restart = MfcAppRegisterDefaultRestart,
    .supports_restart = app_supports_restart, .supports_recovery = app_supports_recovery,
    .recovery_callback = MfcAppApplicationRecoveryCallback,
    .supports_autosave_at_restart = app_supports_autosave_at_restart,
    .supports_autosave_at_interval = app_supports_autosave_at_interval,
    .reopen_previous_files = app_reopen_previous_files, .restore_autosaved_files = app_restore_autosaved_files,
    .restart_flags = (void *)MfcDefault_zero_0, .recovery_parameter = (void *)MfcDefault_zero_0,
    .recovery_interval = app_recovery_ping_interval,
    .get_data_recovery_handler = MfcAppGetDataRecoveryHandler,
    .is_taskbar_interaction_enabled = MfcAppIsTaskbarInteractionEnabled, .restart_instance = MfcAppRestartInstance,
    .load_language = MfcAppLoadLanguage, .load_policies = MfcAppLoadSysPolicies,
};
#undef MFC_THREAD_METHODS
