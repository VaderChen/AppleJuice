// AFX_MODULE_THREAD_STATE 依「執行緒 × 模組狀態」各一份：目前的 CWinThread、暫時對應表鎖定計數、
// 工具提示與狀態列追蹤欄位都在其中，AfxGetModuleThreadState 回傳客體可直接存取的結構位址。
struct MfcModuleThreadNode {
    MfcModuleThreadNode *next;
    MfcModuleState *module;
    MfcModuleThreadState state;
};

static void *__attribute__((thiscall)) module_thread_state_delete(void *self, unsigned) { return self; }
static const void *const module_thread_state_vtable[] = {(const void *)module_thread_state_delete};

// socket_maps：m_mapSocketHandle、m_mapDeadSockets（CMapPtrToPtr）與 m_plistSocketNotifications（CPtrList）。
static MfcMap *socket_handle_map(MfcModuleThreadState *state) { return (MfcMap *)state->socket_maps; }
static MfcMap *socket_dead_map(MfcModuleThreadState *state) { return (MfcMap *)(state->socket_maps + sizeof(MfcMap)); }
static MfcList *socket_notification_list(MfcModuleThreadState *state) {
    return (MfcList *)(state->socket_maps + 2 * sizeof(MfcMap));
}
_Static_assert(sizeof(((MfcModuleThreadState *)0)->socket_maps) == 2 * sizeof(MfcMap) + sizeof(MfcList),
               "x86 AFX_MODULE_THREAD_STATE socket 對應表");

static void socket_state_construct(MfcModuleThreadState *state) {
    MfcMapPtrToPtrConstruct(socket_handle_map(state), 10);
    MfcMapPtrToPtrConstruct(socket_dead_map(state), 10);
    MfcPtrListConstruct(socket_notification_list(state), 10);
}

// 釋放對應表區塊與未處理的通知（MSG 由 operator new 配置）；通知視窗隨執行緒結束。
static void socket_state_release(MfcModuleThreadState *state) {
    MfcList *queue = socket_notification_list(state);
    if (!queue->vtable)
        return;
    while (queue->count)
        MfcOperatorDelete(MfcObListRemoveHead(queue));
    MfcObListRemoveAll(queue);
    MfcScalarMapRemoveAll(socket_handle_map(state));
    MfcScalarMapRemoveAll(socket_dead_map(state));
}

struct MfcWindowBinding {
    MfcWindowBinding *next;
    MfcModuleState *module;
    HWND handle;
    MfcWindow *window;
    WNDPROC procedure;
    MfcWindow temporary;
};

// CHandleMap：永久物件由 Attach 登錄；FromHandle 找不到時建立暫時物件，閒置時由 DeleteTemp 回收。
// 對應表依「執行緒 × 模組狀態」分開，與 AFX_MODULE_THREAD_STATE 相同。
struct MfcHandleBinding {
    MfcHandleBinding *next;
    MfcModuleState *module;
    HANDLE handle;
    void *object;
    union {
        MfcDC dc;
        MfcGdiObject gdi;
        MfcMenu menu;
        MfcImageList image_list;
    } temporary;
};

static void release_thread_storage(MfcThreadStorage *storage) {
    EnterCriticalSection(&storage_lock);
    if (storage->previous_storage)
        storage->previous_storage->next_storage = storage->next_storage;
    else if (storage_list == storage)
        storage_list = storage->next_storage;
    if (storage->next_storage)
        storage->next_storage->previous_storage = storage->previous_storage;
    LeaveCriticalSection(&storage_lock);
    if (storage->state.creation_hook)
        UnhookWindowsHookEx(storage->state.creation_hook);
    if (storage->state.message_filter_hook)
        UnhookWindowsHookEx(storage->state.message_filter_hook);
    for (int kind = 0; kind < mfc_map_count; ++kind) {
        while (storage->handles[kind]) {
            MfcHandleBinding *node = storage->handles[kind];
            storage->handles[kind] = node->next;
            HeapFree(state_heap, 0, node);
        }
    }
    while (storage->windows) {
        MfcWindowBinding *node = storage->windows;
        storage->windows = node->next;
        HeapFree(state_heap, 0, node);
    }
    while (storage->module_threads) {
        MfcModuleThreadNode *node = storage->module_threads;
        storage->module_threads = node->next;
        socket_state_release(&node->state);
        HeapFree(state_heap, 0, node);
    }
    HeapFree(state_heap, 0, storage);
}

static MfcModuleThreadNode *find_module_thread(const MfcThreadStorage *storage, const MfcModuleState *module) {
    MfcModuleThreadNode *node = storage ? storage->module_threads : NULL;
    while (node && node->module != module)
        node = node->next;
    return node;
}

static MfcModuleThreadState *module_thread_state_for(MfcModuleState *module) {
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MfcModuleThreadNode *node = find_module_thread(storage, module);
    if (!node) {
        // 已解構模組留下的失效節點（module 為 NULL）先回收再用。
        node = find_module_thread(storage, NULL);
        if (node) {
            socket_state_release(&node->state);
            memset(&node->state, 0, sizeof(node->state));
        } else {
            node = HeapAlloc(state_heap, HEAP_ZERO_MEMORY, sizeof(*node));
            if (!node)
                AfxThrowMemoryException();
            node->next = storage->module_threads;
            storage->module_threads = node;
        }
        node->module = module;
        node->state.vtable = module_thread_state_vtable;
        // CTypedSimpleList<CFrameWnd*> 以 m_pNextFrameWnd 串接框架。
        node->state.frame_list_next_offset = offsetof(MfcFrameWindow, next_frame);
        socket_state_construct(&node->state);
    }
    return &node->state;
}

MfcModuleThreadState *WINAPI AfxGetModuleThreadState(void) { return module_thread_state_for(AfxGetModuleState()); }

static void bind_app_thread(MfcWinThread *thread) { module_thread_state_for(thread->module)->current_thread = thread; }

// 執行緒結束只清掉 CWinThread 指標；同一模組在本執行緒上的其他狀態保留到執行緒儲存區釋放。
static void unbind_app_thread(MfcWinThread *thread) {
    const MfcThreadStorage *storage = (const MfcThreadStorage *)current_thread_state();
    for (MfcModuleThreadNode *node = storage ? storage->module_threads : NULL; node; node = node->next)
        if (node->state.current_thread == thread)
            node->state.current_thread = NULL;
}

MfcWinThread *WINAPI AfxGetThread(void) {
    MfcModuleState *module = AfxGetModuleState();
    const MfcModuleThreadNode *node = find_module_thread((const MfcThreadStorage *)current_thread_state(), module);
    if (node && node->state.current_thread)
        return node->state.current_thread;
    MfcWinThread *app = module->application;
    return app && app->id == GetCurrentThreadId() ? app : NULL;
}

static MfcWindowBinding *window_binding(HWND handle, BOOL permanent) {
    MfcModuleState *module = AfxGetModuleState();
    const MfcThreadStorage *storage = (const MfcThreadStorage *)current_thread_state();
    for (MfcWindowBinding *node = storage ? storage->windows : NULL; node; node = node->next)
        if (node->handle == handle && node->module == module && (!permanent || node->window != &node->temporary))
            return node;
    return NULL;
}

static MfcWindowBinding *insert_window_binding(HWND handle) {
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MfcWindowBinding *node = HeapAlloc(state_heap, HEAP_ZERO_MEMORY, sizeof(*node));
    if (!node)
        AfxThrowMemoryException();
    node->next = storage->windows;
    node->module = AfxGetModuleState();
    node->handle = handle;
    storage->windows = node;
    return node;
}

MfcWindow *WINAPI MfcWindowFromHandlePermanent(HWND handle) {
    const MfcWindowBinding *node = handle ? window_binding(handle, TRUE) : NULL;
    return node ? node->window : NULL;
}

BOOL __attribute__((thiscall)) MfcWindowAttach(MfcWindow *window, HWND handle) {
    if (!handle || window->handle || MfcWindowFromHandlePermanent(handle))
        return FALSE;
    MfcWindowBinding *node = insert_window_binding(handle);
    node->window = window;
    window->handle = handle;
    return TRUE;
}

HWND __attribute__((thiscall)) MfcWindowDetach(MfcWindow *window) {
    const HWND handle = window->handle;
    MfcThreadStorage *storage = (MfcThreadStorage *)current_thread_state();
    MfcWindowBinding **link = storage ? &storage->windows : NULL;
    while (link && *link) {
        MfcWindowBinding *node = *link;
        if (node->window == window && window != &node->temporary) {
            *link = node->next;
            HeapFree(state_heap, 0, node);
            break;
        }
        link = &node->next;
    }
    window->handle = NULL;
    return handle;
}

BOOL __attribute__((thiscall)) MfcWindowDestroyWindow(MfcWindow *window) {
    const HWND handle = window->handle;
    MfcControlSite *site = window->control_site;
    if (site)
        return site->vtable->destroy_control(site);
    if (!handle || !DestroyWindow(handle))
        return FALSE;
    // WM_NCDESTROY 可能已由客體視窗程式解除對應。
    if (MfcWindowFromHandlePermanent(handle) == window)
        MfcWindowDetach(window);
    return TRUE;
}

void __attribute__((thiscall)) MfcWindowCalcWindowRect(MfcWindow *, RECT *, UINT);
int __attribute__((thiscall)) MfcWindowOnToolHitTest(const MfcWindow *, POINT, TOOLINFOW *);
BOOL __attribute__((thiscall)) MfcWindowIsFrame(const MfcWindow *);

static const MfcWindowVtable default_window_vtable;

MfcWindow *WINAPI MfcWindowFromHandle(HWND handle) {
    if (!handle)
        return NULL;
    MfcWindowBinding *node = window_binding(handle, FALSE);
    if (!node) {
        node = insert_window_binding(handle);
        node->window = &node->temporary;
        node->temporary = (MfcWindow){.vtable = &default_window_vtable,
                                     .refs = 1, .module = node->module, .handle = handle};
        window_init_accessible_parts(&node->temporary);
    }
    return node->window;
}

void WINAPI MfcWindowDeleteTempMap(void) {
    MfcThreadStorage *storage = (MfcThreadStorage *)current_thread_state();
    MfcModuleState *module = AfxGetModuleState();
    MfcWindowBinding **link = storage ? &storage->windows : NULL;
    while (link && *link) {
        MfcWindowBinding *node = *link;
        if (node->module == module && node->window == &node->temporary) {
            *link = node->next;
            HeapFree(state_heap, 0, node);
        } else {
            link = &node->next;
        }
    }
}

// ---- HDC／HGDIOBJ 對應表 ----

MfcDC *__attribute__((thiscall)) MfcDCConstruct(MfcDC *dc);
void __attribute__((thiscall)) MfcDCDestruct(MfcDC *dc);
static void gdi_object_construct(MfcGdiObject *object);
void __attribute__((thiscall)) MfcGdiObjectDestruct(MfcGdiObject *object);
static const MfcMenuVtable menu_vtable;
static void image_list_construct(MfcImageList *list);

static MfcHandleBinding *handle_binding(unsigned kind, HANDLE handle, BOOL temporary) {
    MfcModuleState *module = AfxGetModuleState();
    const MfcThreadStorage *storage = (const MfcThreadStorage *)current_thread_state();
    for (MfcHandleBinding *node = storage ? storage->handles[kind] : NULL; node; node = node->next)
        if (node->handle == handle && node->module == module &&
            (node->object == &node->temporary) == !!temporary)
            return node;
    return NULL;
}

static void *handle_lookup_permanent(unsigned kind, HANDLE handle) {
    const MfcHandleBinding *node = handle ? handle_binding(kind, handle, FALSE) : NULL;
    return node ? node->object : NULL;
}

static MfcHandleBinding *insert_handle_binding(unsigned kind, HANDLE handle) {
    MfcThreadStorage *storage = (MfcThreadStorage *)AfxGetThreadState();
    MfcHandleBinding *node = HeapAlloc(state_heap, HEAP_ZERO_MEMORY, sizeof(*node));
    if (!node)
        AfxThrowMemoryException();
    node->next = storage->handles[kind];
    node->module = AfxGetModuleState();
    node->handle = handle;
    storage->handles[kind] = node;
    return node;
}

// CHandleMap::SetPermanent：同一控制代碼只保留最後登錄的永久物件。
static void handle_set_permanent(unsigned kind, HANDLE handle, void *object) {
    MfcHandleBinding *node = handle_binding(kind, handle, FALSE);
    if (!node)
        node = insert_handle_binding(kind, handle);
    node->object = object;
}

// CHandleMap::RemoveHandle 只移除永久對應；暫時物件一律留到 DeleteTemp。
static void handle_remove_permanent(unsigned kind, HANDLE handle) {
    MfcThreadStorage *storage = (MfcThreadStorage *)current_thread_state();
    MfcModuleState *module = AfxGetModuleState();
    for (MfcHandleBinding **link = storage ? &storage->handles[kind] : NULL; link && *link; link = &(*link)->next) {
        MfcHandleBinding *node = *link;
        if (node->handle == handle && node->module == module && node->object != &node->temporary) {
            *link = node->next;
            HeapFree(state_heap, 0, node);
            return;
        }
    }
}

static void *handle_from(unsigned kind, HANDLE handle) {
    if (!handle)
        return NULL;
    void *object = handle_lookup_permanent(kind, handle);
    if (object)
        return object;
    MfcHandleBinding *node = handle_binding(kind, handle, TRUE);
    if (!node) {
        node = insert_handle_binding(kind, handle);
        node->object = &node->temporary;
        if (kind == mfc_map_dc)
            MfcDCConstruct(&node->temporary.dc);
        else if (kind == mfc_map_menu)
            node->temporary.menu.vtable = &menu_vtable;
        else if (kind == mfc_map_image_list)
            image_list_construct(&node->temporary.image_list);
        else
            gdi_object_construct(&node->temporary.gdi);
    }
    // 暫時物件被 Detach 過也恢復控制代碼（CHandleMap::FromHandle 的契約）。
    if (kind == mfc_map_dc)
        node->temporary.dc.handle = node->temporary.dc.attribute = handle;
    else if (kind == mfc_map_menu)
        node->temporary.menu.handle = handle;
    else if (kind == mfc_map_image_list)
        node->temporary.image_list.handle = handle;
    else
        node->temporary.gdi.handle = handle;
    return node->object;
}

static void handle_delete_temporary(unsigned kind) {
    MfcThreadStorage *storage = (MfcThreadStorage *)current_thread_state();
    MfcModuleState *module = AfxGetModuleState();
    MfcHandleBinding **link = storage ? &storage->handles[kind] : NULL;
    while (link && *link) {
        MfcHandleBinding *node = *link;
        if (node->module != module || node->object != &node->temporary) {
            link = &node->next;
            continue;
        }
        *link = node->next;
        // 先清掉控制代碼再解構，暫時物件不擁有它包裝的資源。
        if (kind == mfc_map_dc) {
            node->temporary.dc.handle = node->temporary.dc.attribute = NULL;
            MfcDCDestruct(&node->temporary.dc);
        } else if (kind == mfc_map_menu) {
            // CMenu 解構會 DestroyMenu；暫時物件只清掉控制代碼。
            node->temporary.menu.handle = NULL;
        } else if (kind == mfc_map_image_list) {
            // CImageList 解構會 ImageList_Destroy；暫時物件同樣只清掉控制代碼。
            node->temporary.image_list.handle = NULL;
        } else {
            node->temporary.gdi.handle = NULL;
            MfcGdiObjectDestruct(&node->temporary.gdi);
        }
        HeapFree(state_heap, 0, node);
    }
}

void WINAPI MfcDCDeleteTempMap(void) { handle_delete_temporary(mfc_map_dc); }
void WINAPI MfcGdiObjectDeleteTempMap(void) { handle_delete_temporary(mfc_map_gdi); }
void WINAPI MfcMenuDeleteTempMap(void) { handle_delete_temporary(mfc_map_menu); }
void WINAPI MfcImageListDeleteTempMap(void) { handle_delete_temporary(mfc_map_image_list); }

static void delete_temp_maps(void) {
    MfcWindowDeleteTempMap();
    MfcDCDeleteTempMap();
    MfcGdiObjectDeleteTempMap();
    MfcMenuDeleteTempMap();
    MfcImageListDeleteTempMap();
}

// ---- AfxLockTempMaps／AfxUnlockTempMaps：鎖定期間暫時物件不回收 ----

void WINAPI AfxLockTempMaps(void) { ++AfxGetModuleThreadState()->temp_map_lock; }

// bDeleteTemps：0 只解鎖；-1 回收暫時物件但不通知 OLE；其他值另讓 OLE 釋放未用的程式庫。
BOOL WINAPI AfxUnlockTempMaps(BOOL delete_temps) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    if (state->temp_map_lock != 0 && --state->temp_map_lock == 0 && delete_temps) {
        if (delete_temps != -1) {
            MfcWinThread *thread = AfxGetThread();
            if (thread && thread->ole_cleanup)
                thread->ole_cleanup(FALSE, FALSE);
        }
        delete_temp_maps();
    }
    return state->temp_map_lock != 0;
}

static BOOL temp_maps_locked(void) { return AfxGetModuleThreadState()->temp_map_lock != 0; }

BOOL WINAPI MfcWindowWalkPreTranslateTree(HWND stop, MSG *message) {
    for (HWND handle = message->hwnd; handle; handle = GetParent(handle)) {
        MfcWindow *window = MfcWindowFromHandlePermanent(handle);
        if (window && window->vtable && window->vtable->pre_translate &&
            window->vtable->pre_translate(window, message))
            return TRUE;
        if (handle == stop)
            break;
    }
    return FALSE;
}

const MfcWindow MfcWindowBottom = {.vtable = &default_window_vtable, .refs = 1, .handle = HWND_BOTTOM};
const MfcWindow MfcWindowNoTopMost = {.vtable = &default_window_vtable, .refs = 1, .handle = HWND_NOTOPMOST};
const MfcWindow MfcWindowTop = {.vtable = &default_window_vtable, .refs = 1, .handle = HWND_TOP};
const MfcWindow MfcWindowTopMost = {.vtable = &default_window_vtable, .refs = 1, .handle = HWND_TOPMOST};
