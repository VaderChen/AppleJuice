// 執行緒區域資料（CThreadSlotData／CThreadLocalObject／CProcessLocalObject）、AFX_MODULE_STATE 與擴充 DLL
// （CDynLinkLibrary、AfxInitExtensionModule），CWinThread 的建立與結束，舊式 TRY／CATCH 的例外鏈，
// 同步物件（CSyncObject、CEvent、CMutex、CSemaphore、CSingleLock、CMultiLock）與 CFileFind。

// ---- CThreadSlotData：每個槽位在每條執行緒各有一個 CNoTrackObject 值 ----

enum { thread_slot_used = 1, thread_slot_growth = 32 };

typedef struct MfcSlotData {
    DWORD flags;
    HINSTANCE instance;
} MfcSlotData;

typedef struct MfcThreadData MfcThreadData;
struct MfcThreadData {
    const void *const *vtable;
    MfcThreadData *next;
    int count;
    void **values;
};

typedef struct MfcThreadSlotData {
    DWORD tls_index;
    int allocated;
    int rover;
    int maximum;
    MfcSlotData *slots;
    struct {
        MfcThreadData *head;
        int next_offset;
    } list;
    CRITICAL_SECTION lock;
} MfcThreadSlotData;

typedef struct MfcThreadLocalObject {
    int slot;
} MfcThreadLocalObject;

typedef struct MfcProcessLocalObject {
    void *object;
} MfcProcessLocalObject;

typedef void *(WINAPI *MfcNoTrackCreate)(void);

_Static_assert(sizeof(MfcThreadSlotData) == 52 && offsetof(MfcThreadSlotData, list) == 20 &&
               offsetof(MfcThreadSlotData, lock) == 28, "x86 CThreadSlotData");
_Static_assert(sizeof(MfcThreadData) == 16 && offsetof(MfcThreadData, values) == 12, "x86 CThreadData");

static MfcThreadSlotData thread_slots;
static BOOL thread_slots_ready;

// delete (CNoTrackObject *)value：第 0 槽是 scalar deleting destructor。
static void no_track_delete(void *value) {
    if (value) {
        typedef void *(__attribute__((thiscall)) *Delete)(void *, unsigned);
        ((const Delete *)*(const void *const *)value)[0](value, 1);
    }
}

static void *__attribute__((thiscall)) thread_data_delete(MfcThreadData *data, unsigned flags) {
    if (flags & 1)
        MfcNoTrackObjectDelete(data);
    return data;
}

static const void *const thread_data_vtable[] = {(const void *)thread_data_delete};

static BOOL thread_slot_data_init(MfcThreadSlotData *data) {
    *data = (MfcThreadSlotData){.rover = 1};
    data->list.next_offset = offsetof(MfcThreadData, next);
    data->tls_index = TlsAlloc();
    if (data->tls_index == TLS_OUT_OF_INDEXES)
        return FALSE;
    InitializeCriticalSection(&data->lock);
    return TRUE;
}

MfcThreadSlotData *MFC_THISCALL MfcThreadSlotDataConstruct(MfcThreadSlotData *data) {
    if (!thread_slot_data_init(data))
        AfxThrowMemoryException();
    return data;
}

static void thread_list_remove(MfcThreadSlotData *data, MfcThreadData *target) {
    for (MfcThreadData **link = &data->list.head; *link; link = &(*link)->next) {
        if (*link == target) {
            *link = target->next;
            return;
        }
    }
}

// 刪除一條執行緒在指定模組（NULL 為全部）的值；其他模組都沒有值時連同 CThreadData 一起釋放。
void MFC_THISCALL MfcThreadSlotDataDeleteThreadValues(MfcThreadSlotData *data, MfcThreadData *thread, HINSTANCE instance) {
    BOOL release = TRUE;
    for (int slot = 1; slot < thread->count; ++slot) {
        if (!instance || (slot < data->allocated && data->slots[slot].instance == instance)) {
            void *value = thread->values[slot];
            thread->values[slot] = NULL;
            no_track_delete(value);
        } else if (thread->values[slot]) {
            release = FALSE;
        }
    }
    if (!release)
        return;
    EnterCriticalSection(&data->lock);
    thread_list_remove(data, thread);
    LeaveCriticalSection(&data->lock);
    if (thread->values)
        HeapFree(state_heap, 0, thread->values);
    if (TlsGetValue(data->tls_index) == thread)
        TlsSetValue(data->tls_index, NULL);
    no_track_delete(thread);
}

void MFC_THISCALL MfcThreadSlotDataDeleteValues(MfcThreadSlotData *data, HINSTANCE instance, BOOL all) {
    EnterCriticalSection(&data->lock);
    if (!all) {
        MfcThreadData *thread = TlsGetValue(data->tls_index);
        if (thread)
            MfcThreadSlotDataDeleteThreadValues(data, thread, instance);
    } else {
        for (MfcThreadData *thread = data->list.head; thread;) {
            MfcThreadData *next = thread->next;
            MfcThreadSlotDataDeleteThreadValues(data, thread, instance);
            thread = next;
        }
    }
    LeaveCriticalSection(&data->lock);
}

void MFC_THISCALL MfcThreadSlotDataDestruct(MfcThreadSlotData *data) {
    for (MfcThreadData *thread = data->list.head; thread;) {
        MfcThreadData *next = thread->next;
        MfcThreadSlotDataDeleteThreadValues(data, thread, NULL);
        thread = next;
    }
    if (data->tls_index != TLS_OUT_OF_INDEXES)
        TlsFree(data->tls_index);
    if (data->slots)
        HeapFree(state_heap, 0, data->slots);
    DeleteCriticalSection(&data->lock);
    data->slots = NULL;
    data->tls_index = TLS_OUT_OF_INDEXES;
}

int MFC_THISCALL MfcThreadSlotDataAllocSlot(MfcThreadSlotData *data) {
    EnterCriticalSection(&data->lock);
    int slot = data->rover;
    if (slot >= data->allocated || (data->slots[slot].flags & thread_slot_used)) {
        for (slot = 1; slot < data->allocated && (data->slots[slot].flags & thread_slot_used); ++slot)
            ;
        if (slot >= data->allocated) {
            const int grown = data->allocated + thread_slot_growth;
            MfcSlotData *slots = data->slots
                ? HeapReAlloc(state_heap, HEAP_ZERO_MEMORY, data->slots, grown * sizeof(*slots))
                : HeapAlloc(state_heap, HEAP_ZERO_MEMORY, grown * sizeof(*slots));
            if (!slots) {
                LeaveCriticalSection(&data->lock);
                AfxThrowMemoryException();
            }
            data->slots = slots;
            data->allocated = grown;
        }
    }
    if (slot >= data->maximum)
        data->maximum = slot + 1;
    data->slots[slot].flags |= thread_slot_used;
    data->rover = slot + 1;
    LeaveCriticalSection(&data->lock);
    return slot;
}

// 尚未指定模組的使用中槽位歸給 instance，之後 AfxTermLocalData／AfxTermThread 可依模組刪除。
void MFC_THISCALL MfcThreadSlotDataAssignInstance(MfcThreadSlotData *data, HINSTANCE instance) {
    EnterCriticalSection(&data->lock);
    for (int slot = 1; slot < data->maximum; ++slot) {
        if ((data->slots[slot].flags & thread_slot_used) && !data->slots[slot].instance)
            data->slots[slot].instance = instance;
    }
    LeaveCriticalSection(&data->lock);
}

void MFC_THISCALL MfcThreadSlotDataFreeSlot(MfcThreadSlotData *data, int slot) {
    EnterCriticalSection(&data->lock);
    if (slot > 0 && slot < data->maximum) {
        for (MfcThreadData *thread = data->list.head; thread; thread = thread->next) {
            if (slot < thread->count) {
                void *value = thread->values[slot];
                thread->values[slot] = NULL;
                no_track_delete(value);
            }
        }
        data->slots[slot].flags &= ~(DWORD)thread_slot_used;
        data->slots[slot].instance = NULL;
    }
    LeaveCriticalSection(&data->lock);
}

static void *thread_slot_value(MfcThreadSlotData *data, int slot) {
    EnterCriticalSection(&data->lock);
    const MfcThreadData *thread = TlsGetValue(data->tls_index);
    void *value = thread && slot > 0 && slot < thread->count ? thread->values[slot] : NULL;
    LeaveCriticalSection(&data->lock);
    return value;
}

void MFC_THISCALL MfcThreadSlotDataSetValue(MfcThreadSlotData *data, int slot, void *value) {
    EnterCriticalSection(&data->lock);
    if (slot <= 0 || slot >= data->maximum) {
        LeaveCriticalSection(&data->lock);
        return;
    }
    MfcThreadData *thread = TlsGetValue(data->tls_index);
    if (!thread || (slot >= thread->count && value)) {
        if (!thread) {
            thread = MfcNoTrackObjectNew(sizeof(*thread));
            thread->vtable = thread_data_vtable;
            thread->next = data->list.head;
            data->list.head = thread;
        }
        void **values = thread->values
            ? HeapReAlloc(state_heap, HEAP_ZERO_MEMORY, thread->values, data->maximum * sizeof(void *))
            : HeapAlloc(state_heap, HEAP_ZERO_MEMORY, data->maximum * sizeof(void *));
        if (!values) {
            LeaveCriticalSection(&data->lock);
            AfxThrowMemoryException();
        }
        thread->values = values;
        thread->count = data->maximum;
        TlsSetValue(data->tls_index, thread);
    }
    if (slot < thread->count)
        thread->values[slot] = value;
    LeaveCriticalSection(&data->lock);
}

static BOOL thread_slots_attach(void) {
    thread_slots_ready = thread_slot_data_init(&thread_slots);
    return thread_slots_ready;
}

static void thread_slots_detach(void) {
    if (thread_slots_ready) {
        MfcThreadSlotDataDestruct(&thread_slots);
        thread_slots_ready = FALSE;
    }
}

// CThreadLocal<T>：第一次使用才配置槽位；本執行緒沒有值時以 pfnCreateObject 建立並記下。
void *MFC_THISCALL MfcThreadLocalObjectGetData(MfcThreadLocalObject *local, MfcNoTrackCreate create) {
    if (!local->slot) {
        EnterCriticalSection(&thread_slots.lock);
        if (!local->slot)
            local->slot = MfcThreadSlotDataAllocSlot(&thread_slots);
        LeaveCriticalSection(&thread_slots.lock);
    }
    void *value = thread_slot_value(&thread_slots, local->slot);
    if (!value) {
        value = create();
        MfcThreadSlotDataSetValue(&thread_slots, local->slot, value);
    }
    return value;
}

void *MFC_THISCALL MfcThreadLocalObjectGetDataNA(MfcThreadLocalObject *local) {
    return local->slot ? thread_slot_value(&thread_slots, local->slot) : NULL;
}

void MFC_THISCALL MfcThreadLocalObjectDestruct(MfcThreadLocalObject *local) {
    if (local->slot && thread_slots_ready)
        MfcThreadSlotDataFreeSlot(&thread_slots, local->slot);
    local->slot = 0;
}

enum { mfc_lock_process_local = 16 };

typedef struct ProcessLocalCreation {
    MfcProcessLocalObject *local;
    MfcNoTrackCreate create;
} ProcessLocalCreation;

static void process_local_create(void *context) {
    ProcessLocalCreation *creation = context;
    if (!creation->local->object)
        creation->local->object = creation->create();
}

void *MFC_THISCALL MfcProcessLocalObjectGetData(MfcProcessLocalObject *local, MfcNoTrackCreate create) {
    if (!local->object) {
        ProcessLocalCreation creation = {local, create};
        const void *info = NULL;
        AfxLockGlobals(mfc_lock_process_local);
        MfcException *failure = mfc_call_guarded(process_local_create, &creation, &info);
        AfxUnlockGlobals(mfc_lock_process_local);
        if (failure)
            mfc_rethrow(failure, info);
    }
    return local->object;
}

void MFC_THISCALL MfcProcessLocalObjectDestruct(MfcProcessLocalObject *local) {
    no_track_delete(local->object);
    local->object = NULL;
}

void WINAPI AfxInitLocalData(HINSTANCE instance) {
    if (thread_slots_ready)
        MfcThreadSlotDataAssignInstance(&thread_slots, instance);
}

// ---- 執行緒儲存區與模組狀態的對應 ----

// 模組狀態不再使用：各執行緒對它的 AFX_MODULE_THREAD_STATE 節點失效，之後由同執行緒回收。
static void module_threads_forget(BOOL (*matches)(const MfcModuleState *, const void *), const void *query, BOOL all) {
    EnterCriticalSection(&storage_lock);
    MfcThreadStorage *current = (MfcThreadStorage *)current_thread_state();
    for (MfcThreadStorage *storage = all ? storage_list : current; storage;
         storage = all ? storage->next_storage : NULL) {
        for (MfcModuleThreadNode *node = storage->module_threads; node; node = node->next) {
            MfcModuleState *module = node->module;
            if (module && matches(module, query))
                node->module = NULL;
        }
    }
    LeaveCriticalSection(&storage_lock);
}

static BOOL module_is(const MfcModuleState *module, const void *query) { return module == query; }
static BOOL module_instance_is(const MfcModuleState *module, const void *query) { return module->instance == query; }

void WINAPI AfxTermLocalData(HINSTANCE instance, BOOL all) {
    if (thread_slots_ready)
        MfcThreadSlotDataDeleteValues(&thread_slots, instance, all);
    if (instance)
        module_threads_forget(module_instance_is, instance, all);
}

static void destroy_thread_tool_tip(void) {
    MfcThreadStorage *storage = (MfcThreadStorage *)current_thread_state();
    MfcModuleThreadNode *node = storage ? find_module_thread(storage, AfxGetModuleState()) : NULL;
    MfcWindow *tip = node ? node->state.tool_tip : NULL;
    if (!tip)
        return;
    node->state.tool_tip = NULL;
    (tip->vtable->destroy_window ? tip->vtable->destroy_window : MfcWindowDestroyWindow)(tip);
    tip->vtable->destroy(tip, 1);
}

typedef struct ThreadTermination {
    HINSTANCE instance;
} ThreadTermination;

// 暫時物件（FromHandle 建立的 CWnd、CDC 等）在執行緒或模組結束時一律回收；從未使用 MFC 的執行緒沒有儲存區可清。
static void release_thread_temp_maps(void *context) {
    (void)context;
    AfxLockTempMaps();
    AfxUnlockTempMaps(-1);
}

static void terminate_thread_body(void *context) {
    const ThreadTermination *termination = context;
    if (!termination->instance)
        destroy_thread_tool_tip();
    if (thread_slots_ready)
        MfcThreadSlotDataDeleteValues(&thread_slots, termination->instance, FALSE);
    if (termination->instance)
        module_threads_forget(module_instance_is, termination->instance, FALSE);
}

// AfxTermThread：NULL 時清掉本執行緒全部的 MFC 執行緒資料；指定模組時只清該模組的部分。例外一律吞下。
void WINAPI AfxTermThread(HINSTANCE instance) {
    ThreadTermination termination = {instance};
    MfcException *failure = current_thread_state() ? mfc_call_guarded(release_thread_temp_maps, NULL, NULL) : NULL;
    if (failure)
        MfcExceptionDelete(failure);
    failure = mfc_call_guarded(terminate_thread_body, &termination, NULL);
    if (failure)
        MfcExceptionDelete(failure);
    if (!instance) {
        MfcThreadState *thread = current_thread_state();
        if (thread) {
            TlsSetValue(thread_slot, NULL);
            release_thread_storage((MfcThreadStorage *)thread);
        }
    }
}

static void thread_detach_cleanup(void) { AfxTermThread(NULL); }

// ---- AFX_MODULE_STATE、AFX_MAINTAIN_STATE ----

// COleObjectFactory::m_pNextFactory、COleControlLock::m_pNextLock 的位移，CTypedSimpleList 以它們串接。
enum { ole_factory_next_offset = 32, ole_control_lock_next_offset = 24 };
_Static_assert(offsetof(MfcModuleState, registration) + 24 == 48 && offsetof(MfcModuleState, module_services) == 92,
               "AFX_MODULE_STATE::m_factoryList／m_lockList");

static MfcModuleState *__attribute__((thiscall)) module_state_delete(MfcModuleState *, unsigned);
static const void *const module_state_vtable[] = {(const void *)module_state_delete};

// m_classList、m_libraryList、m_factoryList（COleObjectFactory::m_pNextFactory）、m_lockList
// （COleControlLock::m_pNextLock）的串接位移，m_typeLibCache 的地區設定以 -1 表示尚未快取。
// 行程的應用程式模組狀態是靜態物件，載入時同樣經此設定。
static void module_state_link_lists(MfcModuleState *module) {
    module_class_list(module)->next_offset = offsetof(MfcRuntimeClass, next);
    module->library_next_offset = offsetof(MfcLibrary, next);
    *(int *)(void *)(module->registration + 24) = ole_factory_next_offset;
    *(int *)(void *)(module->module_services + 4) = ole_control_lock_next_offset;
    *(LCID *)(void *)(module->module_services + 16) = (LCID)-1;
}

MfcModuleState *MFC_THISCALL MfcModuleStateConstruct(MfcModuleState *module, BOOL dll, WNDPROC procedure, DWORD version,
                                                     BOOL system) {
    memset(module, 0, sizeof(*module));
    module->vtable = module_state_vtable;
    module->dll = (uint8_t)dll;
    module->system = (uint8_t)system;
    MfcStringInit((MfcString *)(void *)&module->unregister_classes);
    module->user_control = TRUE;
    module->window_procedure = procedure;
    module->version = version;
    module_state_link_lists(module);
    return module;
}

void MFC_THISCALL MfcModuleStateDestruct(MfcModuleState *module) {
    module->vtable = module_state_vtable;
    MfcThreadLocalObjectDestruct((MfcThreadLocalObject *)(void *)&module->thread_local_state);
    module_threads_forget(module_is, module, TRUE);
    MfcStringDestroy((MfcString *)(void *)&module->unregister_classes);
}

static MfcModuleState *__attribute__((thiscall)) module_state_delete(MfcModuleState *module, unsigned flags) {
    MfcModuleStateDestruct(module);
    if (flags & 1)
        MfcNoTrackObjectDelete(module);
    return module;
}

MfcModuleState *WINAPI AfxGetAppModuleState(void) { return &application_state; }

typedef struct MfcMaintainStateOld {
    MfcModuleState *previous;
} MfcMaintainStateOld;

MfcMaintainStateOld *MFC_THISCALL MfcMaintainStateOldConstruct(MfcMaintainStateOld *scope, MfcModuleState *module) {
    MfcThreadState *thread = AfxGetThreadState();
    scope->previous = thread->module;
    thread->module = module;
    return scope;
}

void MFC_THISCALL MfcMaintainStateOldDestruct(MfcMaintainStateOld *scope) { AfxGetThreadState()->module = scope->previous; }

// ---- CDynLinkLibrary 與擴充 DLL ----

typedef struct MfcExtensionModule {
    BOOL initialized;
    HMODULE module;
    HMODULE resource;
    MfcRuntimeClass *first_class;
    void *first_factory;
} MfcExtensionModule;

_Static_assert(sizeof(MfcExtensionModule) == 20, "x86 AFX_EXTENSION_MODULE");
_Static_assert(sizeof(MfcLibrary) == 64 && offsetof(MfcLibrary, next) == 60, "x86 CDynLinkLibrary");

enum { mfc_lock_dynlink_list = 0 };

static void *__attribute__((thiscall)) dyn_link_library_delete(MfcLibrary *, UINT);

static const MfcCommandTargetVtable dyn_link_library_vtable = {
    .runtime_class = (void *)MfcClassCDynLinkLibrary, .destroy = (void *)dyn_link_library_delete,
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},
    .on_final_release = (MfcFinalRelease)MfcCommandTargetOnFinalRelease,
    MFC_COMMAND_TARGET_DEFAULT_COM_METHODS,
    .interface_map = MfcCommandTargetInterfaceMap, .message_map = MfcCommandTargetMessageMap,
};

// 資源搜尋鏈的串接先取 library_lock 再取 CRIT_DYNLINKLIST，與 AfxLoadLibrary 持鎖載入時的次序一致。
static void library_list_lock(void) {
    EnterCriticalSection(&library_lock);
    AfxLockGlobals(mfc_lock_dynlink_list);
}

static void library_list_unlock(void) {
    AfxUnlockGlobals(mfc_lock_dynlink_list);
    LeaveCriticalSection(&library_lock);
}

static MfcLibrary *dyn_link_library_init(MfcLibrary *library, HINSTANCE module, HINSTANCE resource,
                                         MfcRuntimeClass *classes, void *factories, BOOL system) {
    MfcCommandTargetInit((MfcCommandTarget *)(void *)library);
    *(const void **)(void *)library = &dyn_link_library_vtable;
    library->instance = module;
    library->resource = resource;
    MfcClassList *list = library_class_list(library);
    list->head = classes;
    list->next_offset = offsetof(MfcRuntimeClass, next);
    *(void **)(void *)(library->registration + 8) = factories;
    *(int *)(void *)(library->registration + 12) = ole_factory_next_offset;
    library->system = system;
    // 新的擴充 DLL 排在鏈首，先於核心 DLL 搜尋；鏈掛在 CCmdTarget 建構時記下的模組狀態。
    MfcModuleState *state = ((MfcCommandTarget *)(void *)library)->module;
    library_list_lock();
    library->next = state->first_library;
    state->first_library = library;
    library_list_unlock();
    return library;
}

MfcLibrary *MFC_THISCALL MfcDynLinkLibraryConstruct(MfcLibrary *library, MfcExtensionModule *extension, BOOL system) {
    return dyn_link_library_init(library, extension->module, extension->resource, extension->first_class,
                                 extension->first_factory, system);
}

MfcLibrary *MFC_THISCALL MfcDynLinkLibraryConstructHandles(MfcLibrary *library, HINSTANCE module, HINSTANCE resource) {
    return dyn_link_library_init(library, module, resource, NULL, NULL, FALSE);
}

void MFC_THISCALL MfcDynLinkLibraryDestruct(MfcLibrary *library) {
    *(const void **)(void *)library = &dyn_link_library_vtable;
    MfcModuleState *state = ((MfcCommandTarget *)(void *)library)->module;
    library_list_lock();
    for (MfcLibrary **link = &state->first_library; *link; link = &(*link)->next) {
        if (*link == library) {
            *link = library->next;
            break;
        }
    }
    library_list_unlock();
    MfcCommandTargetDestroy((MfcCommandTarget *)(void *)library);
}

static void *__attribute__((thiscall)) dyn_link_library_delete(MfcLibrary *library, UINT flags) {
    MfcDynLinkLibraryDestruct(library);
    if (flags & 1)
        MfcOperatorDelete(library);
    return library;
}

// 擴充 DLL 初始化：把載入期間登錄到目前模組狀態的類別與 class factory 移到擴充模組，模組狀態恢復成先前的鏈首。
BOOL WINAPI AfxInitExtensionModule(MfcExtensionModule *extension, HMODULE module) {
    if (extension->initialized) {
        AfxInitLocalData(module);
        return TRUE;
    }
    extension->initialized = TRUE;
    extension->module = module;
    extension->resource = module;
    MfcModuleState *state = AfxGetModuleState();
    MfcClassList *classes = module_class_list(state);
    MfcClassList *factories = (MfcClassList *)(void *)(state->registration + 20);
    extension->first_class = classes->head;
    classes->head = *(MfcRuntimeClass **)(void *)(state->registration + 4);
    extension->first_factory = factories->head;
    factories->head = *(MfcRuntimeClass **)(void *)(state->registration + 16);
    return TRUE;
}

void WINAPI AfxTermExtensionModule(MfcExtensionModule *extension, BOOL all) {
    if (!extension->initialized)
        return;
    MfcModuleState *state = AfxGetModuleState();
    library_list_lock();
    for (MfcLibrary *library = state->first_library; library;) {
        MfcLibrary *next = library->next;
        if (all || library->instance == extension->module)
            ((const MfcCommandTargetVtable *)*(const void *const *)library)->destroy((MfcCommandTarget *)(void *)library, 1);
        library = next;
    }
    library_list_unlock();
    AfxTermLocalData(extension->module, TRUE);
    AfxResetMsgCache();
}

static HINSTANCE core_instance;

// 與 MFC 共用 DLL 相同：載入時把本 DLL 以系統程式庫掛上應用程式模組狀態的資源鏈，標準資源（預覽工具列、
// 列印中對話方塊、放大游標、列印字串）排在應用程式與擴充 DLL 之後搜尋。
static void core_library_attach(HINSTANCE instance) {
    core_instance = instance;
    MfcLibrary *library = MfcOperatorNew(sizeof(*library));  // 載入期間不擲例外：配置失敗只是少了標準資源
    if (library)
        dyn_link_library_init(library, instance, instance, NULL, NULL, TRUE);
}

// 一般 DLL 的模組狀態也能搜尋 MFC 本身的資源；語言資源 DLL 沿用應用程式的設定。
void WINAPI AfxCoreInitModule(void) {
    MfcModuleState *state = AfxGetModuleState();
    if (!core_instance)
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(void *)AfxCoreInitModule, &core_instance);
    MfcLibrary *library = mfc_allocate(sizeof(*library));
    dyn_link_library_init(library, core_instance, core_instance, NULL, NULL, TRUE);
    if (!state->language)
        state->language = application_state.language;
}

// ---- CWinThread 的建立與結束 ----

static LRESULT CALLBACK thread_message_filter(int code, WPARAM wparam, LPARAM lparam) {
    MfcThreadState *state = AfxGetThreadState();
    MfcWinThread *thread = NULL;
    if (AfxGetModuleState()->dll || (code < 0 && code != MSGF_DDEMGR) || !(thread = AfxGetThread()))
        return CallNextHookEx(state->message_filter_hook, code, wparam, lparam);
    const MfcWinThreadVtable *table = thread->vtable;
    return (table->message_filter ? table->message_filter : MfcThreadProcessMessageFilter)(thread, code, (MSG *)lparam);
}

void WINAPI AfxInitThread(void) {
    if (AfxGetModuleState()->dll)
        return;
    MfcThreadState *state = AfxGetThreadState();
    if (!state->message_filter_hook)
        state->message_filter_hook = SetWindowsHookExW(WH_MSGFILTER, thread_message_filter, NULL, GetCurrentThreadId());
}

void MFC_THISCALL MfcThreadCommonConstruct(MfcWinThread *thread) {
    thread->main_window = thread->active_window = NULL;
    thread->thread = NULL;
    thread->id = 0;
    MfcThreadState *state = AfxGetThreadState();
    state->pump_message.message = WM_NULL;
    state->last_motion_message = WM_NULL;
    GetCursorPos(&state->last_motion);
    thread->auto_delete = TRUE;
    thread->message_filter = NULL;
    thread->ole_cleanup = NULL;
}

typedef struct MfcThreadStartup {
    MfcThreadState *creator;
    MfcWinThread *thread;
    HANDLE started, resumed;
    DWORD flags;
    BOOL failed;
} MfcThreadStartup;

typedef struct ThreadEntryInit {
    MfcThreadStartup *startup;
    MfcWindow *inherited;
} ThreadEntryInit;

static void thread_entry_init(void *context) {
    ThreadEntryInit *init = context;
    MfcWinThread *thread = init->startup->thread;
    AfxGetThreadState()->module = init->startup->creator->module;
    MfcModuleState *module = AfxGetModuleState();
    thread->module = module;
    module_thread_state_for(module)->current_thread = thread;
    AfxInitThread();
    MfcWindow *main = current_app() ? mfc_application_main_window() : NULL;
    if (!thread->main_window && main && main->handle) {
        MfcWindowAttach(init->inherited, main->handle);
        thread->main_window = init->inherited;
    }
}

void WINAPI AfxEndThread(UINT code, BOOL delete_thread);

static DWORD WINAPI thread_entry(void *parameter) {
    MfcThreadStartup *startup = parameter;
    MfcWinThread *thread = startup->thread;
    MfcWindow inherited;
    MfcWindowInit(&inherited);
    ThreadEntryInit init = {startup, &inherited};
    MfcException *failure = mfc_call_guarded(thread_entry_init, &init, NULL);
    if (failure) {
        MfcExceptionDelete(failure);
        MfcWindowDetach(&inherited);
        startup->failed = TRUE;
        SetEvent(startup->started);
        AfxEndThread((UINT)-1, FALSE);
    }
    // SetEvent 之後 startup 屬於建立者，只保留第二個事件的控制代碼。
    const HANDLE resumed = startup->resumed;
    SetEvent(startup->started);
    WaitForSingleObject(resumed, INFINITE);
    CloseHandle(resumed);

    const MfcWinThreadVtable *table = thread->vtable;
    DWORD result;
    if (thread->worker)
        result = ((UINT(__cdecl *)(void *))thread->worker)(thread->worker_argument);
    else if (!(table->init_instance ? table->init_instance : MfcThreadInitInstance)(thread))
        result = (DWORD)(table->exit_instance ? table->exit_instance : MfcThreadExitInstance)(thread);
    else
        result = (DWORD)(table->run ? table->run : MfcThreadRun)(thread);
    MfcWindowDetach(&inherited);
    AfxEndThread(result, TRUE);
    return 0;
}

// 先以暫停狀態建立，讓新執行緒完成 MFC 初始化後才回到呼叫端；指定 CREATE_SUSPENDED 時維持暫停到 ResumeThread。
BOOL MFC_THISCALL MfcThreadCreateThread(MfcWinThread *thread, DWORD flags, UINT stack_size, SECURITY_ATTRIBUTES *security) {
    if (thread->thread)
        AfxThrowInvalidArgException();
    MfcThreadStartup startup = {.creator = AfxGetThreadState(), .thread = thread, .flags = flags};
    startup.started = CreateEventW(NULL, TRUE, FALSE, NULL);
    startup.resumed = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!startup.started || !startup.resumed) {
        if (startup.started)
            CloseHandle(startup.started);
        if (startup.resumed)
            CloseHandle(startup.resumed);
        return FALSE;
    }
    thread->thread = CreateThread(security, stack_size, thread_entry, &startup, flags | CREATE_SUSPENDED, &thread->id);
    if (!thread->thread) {
        CloseHandle(startup.started);
        CloseHandle(startup.resumed);
        return FALSE;
    }
    ResumeThread(thread->thread);
    WaitForSingleObject(startup.started, INFINITE);
    CloseHandle(startup.started);
    // 初始化失敗的執行緒正在 AfxEndThread 結束，先等它離開，不能再把它暫停。
    if (startup.failed) {
        WaitForSingleObject(thread->thread, INFINITE);
        CloseHandle(thread->thread);
        thread->thread = NULL;
        CloseHandle(startup.resumed);
        return FALSE;
    }
    if (flags & CREATE_SUSPENDED)
        SuspendThread(thread->thread);
    SetEvent(startup.resumed);
    return TRUE;
}

static void thread_delete(MfcWinThread *thread) {
    const MfcWinThreadVtable *table = thread->vtable;
    (table->delete_thread ? table->delete_thread : MfcWinThreadDelete)(thread);
}

static MfcWinThread *begin_thread(MfcWinThread *thread, int priority, UINT stack_size, DWORD flags,
                                  SECURITY_ATTRIBUTES *security) {
    if (!MfcThreadCreateThread(thread, flags | CREATE_SUSPENDED, stack_size, security)) {
        thread_delete(thread);
        return NULL;
    }
    SetThreadPriority(thread->thread, priority);
    if (!(flags & CREATE_SUSPENDED))
        ResumeThread(thread->thread);
    return thread;
}

MfcWinThread *WINAPI AfxBeginThreadWorker(void *worker, void *argument, int priority, UINT stack_size, DWORD flags,
                                          SECURITY_ATTRIBUTES *security) {
    MfcWinThread *thread = mfc_allocate(sizeof(*thread));
    MfcThreadInitWorker(thread, worker, argument);
    return begin_thread(thread, priority, stack_size, flags, security);
}

MfcWinThread *WINAPI AfxBeginThreadClass(const MfcRuntimeClass *runtime, int priority, UINT stack_size, DWORD flags,
                                         SECURITY_ATTRIBUTES *security) {
    MfcWinThread *thread = MfcRuntimeClassCreateObject(runtime);
    if (!thread)
        AfxThrowMemoryException();
    thread->worker_argument = NULL;
    return begin_thread(thread, priority, stack_size, flags, security);
}

void WINAPI AfxEndThread(UINT code, BOOL delete_thread) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    MfcWinThread *thread = state->current_thread;
    if (thread) {
        if (thread->ole_cleanup)
            thread->ole_cleanup(TRUE, FALSE);
        if (delete_thread)
            thread_delete(thread);
        state->current_thread = NULL;
    }
    AfxTermThread(NULL);
    ExitThread(code);
}

// 舊名：只轉給 DispatchThreadMessageEx。
void MFC_THISCALL MfcThreadDispatchThreadMessageOld(MfcWinThread *thread, MSG *message) {
    MfcThreadDispatchThreadMessage(thread, message);
}

// ---- 舊式 TRY／CATCH：AFX_EXCEPTION_LINK 串在執行緒狀態的例外鏈 ----

struct MfcExceptionLink {
    struct MfcExceptionLink *previous;
    MfcException *exception;
};

struct MfcExceptionLink *MFC_THISCALL MfcExceptionLinkConstruct(struct MfcExceptionLink *link) {
    MfcThreadState *state = AfxGetThreadState();
    link->exception = NULL;
    link->previous = state->exception_link_top;
    state->exception_link_top = link;
    return link;
}

void WINAPI AfxTryCleanup(void) {
    MfcThreadState *state = AfxGetThreadState();
    struct MfcExceptionLink *top = state->exception_link_top;
    if (!top)
        return;
    if (top->exception)
        MfcExceptionDelete(top->exception);
    state->exception_link_top = top->previous;
}

// ---- 同步物件 ----

typedef struct MfcSyncObject {
    const void *const *vtable;
    HANDLE handle;
} MfcSyncObject;

typedef BOOL (__attribute__((thiscall)) *MfcSyncLock)(MfcSyncObject *, DWORD);
typedef BOOL (__attribute__((thiscall)) *MfcSyncUnlockCount)(MfcSyncObject *, LONG, LONG *);
typedef BOOL (__attribute__((thiscall)) *MfcSyncUnlock)(MfcSyncObject *);
// 槽位：CObject 五槽之後是 Lock、Unlock(LONG, LPLONG)、Unlock()（同名多載依 MSVC 次序反向排列）。
enum { sync_slot_lock = 5, sync_slot_unlock_count = 6, sync_slot_unlock = 7 };

static BOOL sync_lock(MfcSyncObject *object, DWORD timeout) {
    return ((const MfcSyncLock *)object->vtable)[sync_slot_lock](object, timeout);
}
static BOOL sync_unlock(MfcSyncObject *object) {
    return ((const MfcSyncUnlock *)object->vtable)[sync_slot_unlock](object);
}
static BOOL sync_unlock_count(MfcSyncObject *object, LONG count, LONG *previous) {
    return ((const MfcSyncUnlockCount *)object->vtable)[sync_slot_unlock_count](object, count, previous);
}

static const MfcSlot sync_object_vtable[], event_vtable[], mutex_vtable[], semaphore_vtable[];

MfcSyncObject *MFC_THISCALL MfcSyncObjectConstruct(MfcSyncObject *object, LPCWSTR name) {
    (void)name;
    object->vtable = (const void *const *)sync_object_vtable;
    object->handle = NULL;
    return object;
}

void MFC_THISCALL MfcSyncObjectDestruct(MfcSyncObject *object) {
    object->vtable = (const void *const *)sync_object_vtable;
    if (object->handle) {
        CloseHandle(object->handle);
        object->handle = NULL;
    }
}

BOOL MFC_THISCALL MfcSyncObjectLock(MfcSyncObject *object, DWORD timeout) {
    const DWORD result = WaitForSingleObject(object->handle, timeout);
    return result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
}

static BOOL MFC_THISCALL sync_unlock_count_default(MfcSyncObject *object, LONG count, LONG *previous) {
    (void)object;
    (void)count;
    (void)previous;
    return TRUE;
}

static void *MFC_THISCALL sync_object_delete(MfcSyncObject *object, unsigned flags) {
    MfcSyncObjectDestruct(object);
    if (flags & 1)
        MfcOperatorDelete(object);
    return object;
}

MfcSyncObject *MFC_THISCALL MfcEventConstruct(MfcSyncObject *object, BOOL initially_set, BOOL manual_reset, LPCWSTR name,
                                              SECURITY_ATTRIBUTES *security) {
    MfcSyncObjectConstruct(object, name);
    object->vtable = (const void *const *)event_vtable;
    object->handle = CreateEventW(security, manual_reset, initially_set, name);
    if (!object->handle)
        AfxThrowResourceException();
    return object;
}

MfcSyncObject *MFC_THISCALL MfcMutexConstruct(MfcSyncObject *object, BOOL initially_owned, LPCWSTR name,
                                              SECURITY_ATTRIBUTES *security) {
    MfcSyncObjectConstruct(object, name);
    object->vtable = (const void *const *)mutex_vtable;
    object->handle = CreateMutexW(security, initially_owned, name);
    if (!object->handle)
        AfxThrowResourceException();
    return object;
}

BOOL MFC_THISCALL MfcMutexUnlock(MfcSyncObject *object) { return ReleaseMutex(object->handle); }

MfcSyncObject *MFC_THISCALL MfcSemaphoreConstruct(MfcSyncObject *object, LONG initial, LONG maximum, LPCWSTR name,
                                                  SECURITY_ATTRIBUTES *security) {
    MfcSyncObjectConstruct(object, name);
    object->vtable = (const void *const *)semaphore_vtable;
    object->handle = CreateSemaphoreW(security, initial, maximum, name);
    if (!object->handle)
        AfxThrowResourceException();
    return object;
}

BOOL MFC_THISCALL MfcSemaphoreUnlockCount(MfcSyncObject *object, LONG count, LONG *previous) {
    return ReleaseSemaphore(object->handle, count, previous);
}

static BOOL MFC_THISCALL semaphore_unlock(MfcSyncObject *object) { return MfcSemaphoreUnlockCount(object, 1, NULL); }

static BOOL MFC_THISCALL event_unlock(MfcSyncObject *object) {
    (void)object;
    return TRUE;
}

#define SYNC_VTABLE(name, class_function, unlock_count, unlock) \
    static const MfcSlot name[] = {MFC_SLOT(class_function), MFC_SLOT(sync_object_delete), MFC_SLOT(MfcDefault_ret_4), \
                                   MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcSyncObjectLock), \
                                   MFC_SLOT(unlock_count), MFC_SLOT(unlock)}
SYNC_VTABLE(sync_object_vtable, MfcClassCSyncObject, sync_unlock_count_default, _purecall);
SYNC_VTABLE(event_vtable, MfcClassCEvent, sync_unlock_count_default, event_unlock);
SYNC_VTABLE(mutex_vtable, MfcClassCMutex, sync_unlock_count_default, MfcMutexUnlock);
SYNC_VTABLE(semaphore_vtable, MfcClassCSemaphore, MfcSemaphoreUnlockCount, semaphore_unlock);
#undef SYNC_VTABLE

typedef struct MfcSingleLock {
    MfcSyncObject *object;
    HANDLE handle;
    BOOL acquired;
} MfcSingleLock;

BOOL MFC_THISCALL MfcSingleLockLock(MfcSingleLock *lock, DWORD timeout) {
    lock->acquired = sync_lock(lock->object, timeout);
    return lock->acquired;
}

MfcSingleLock *MFC_THISCALL MfcSingleLockConstruct(MfcSingleLock *lock, MfcSyncObject *object, BOOL initial_lock) {
    if (!object)
        AfxThrowInvalidArgException();
    lock->object = object;
    lock->handle = object->handle;
    lock->acquired = FALSE;
    if (initial_lock)
        MfcSingleLockLock(lock, INFINITE);
    return lock;
}

BOOL MFC_THISCALL MfcSingleLockUnlock(MfcSingleLock *lock) {
    if (lock->acquired)
        lock->acquired = !sync_unlock(lock->object);
    return !lock->acquired;
}

BOOL MFC_THISCALL MfcSingleLockUnlockCount(MfcSingleLock *lock, LONG count, LONG *previous) {
    if (lock->acquired)
        lock->acquired = !sync_unlock_count(lock->object, count, previous);
    return !lock->acquired;
}

enum { multi_lock_preallocated = 8 };

typedef struct MfcMultiLock {
    HANDLE preallocated_handles[multi_lock_preallocated];
    BOOL preallocated_locked[multi_lock_preallocated];
    MfcSyncObject **objects;
    HANDLE *handles;
    BOOL *locked;
    DWORD count;
} MfcMultiLock;

_Static_assert(sizeof(MfcMultiLock) == 80 && offsetof(MfcMultiLock, objects) == 64, "x86 CMultiLock");

DWORD MFC_THISCALL MfcMultiLockLock(MfcMultiLock *lock, DWORD timeout, BOOL wait_all, DWORD wake_mask) {
    const DWORD result = wake_mask ? MsgWaitForMultipleObjects(lock->count, lock->handles, wait_all, timeout, wake_mask)
                                   : WaitForMultipleObjects(lock->count, lock->handles, wait_all, timeout);
    if (result < WAIT_OBJECT_0 + lock->count) {
        if (wait_all) {
            for (DWORD index = 0; index < lock->count; ++index)
                lock->locked[index] = TRUE;
        } else {
            lock->locked[result - WAIT_OBJECT_0] = TRUE;
        }
    }
    return result;
}

MfcMultiLock *MFC_THISCALL MfcMultiLockConstruct(MfcMultiLock *lock, MfcSyncObject **objects, DWORD count, BOOL initial_lock) {
    if (!objects)
        AfxThrowInvalidArgException();
    lock->objects = objects;
    lock->count = count;
    if (count > multi_lock_preallocated) {
        lock->handles = mfc_allocate(count * sizeof(HANDLE));
        lock->locked = mfc_allocate(count * sizeof(BOOL));
    } else {
        lock->handles = lock->preallocated_handles;
        lock->locked = lock->preallocated_locked;
    }
    for (DWORD index = 0; index < count; ++index) {
        if (!objects[index])
            AfxThrowInvalidArgException();
        lock->handles[index] = objects[index]->handle;
        lock->locked[index] = FALSE;
    }
    if (initial_lock)
        MfcMultiLockLock(lock, INFINITE, TRUE, 0);
    return lock;
}

BOOL MFC_THISCALL MfcMultiLockUnlock(MfcMultiLock *lock) {
    for (DWORD index = 0; index < lock->count; ++index) {
        if (lock->locked[index])
            lock->locked[index] = !sync_unlock(lock->objects[index]);
    }
    return TRUE;
}

// 每個已鎖定的物件都呼叫計數版 Unlock：CSemaphore 依計數釋放，其他類別沿用 CSyncObject 的預設（回報成功），
// 因此鎖定旗標一併清除。至少處理一個物件時回傳 TRUE。
BOOL MFC_THISCALL MfcMultiLockUnlockCount(MfcMultiLock *lock, LONG count, LONG *previous) {
    BOOL released = FALSE;
    for (DWORD index = 0; index < lock->count; ++index) {
        if (lock->locked[index] && lock->objects[index]) {
            released = TRUE;
            lock->locked[index] = !sync_unlock_count(lock->objects[index], count, previous);
        }
    }
    return released;
}

void MFC_THISCALL MfcMultiLockDestruct(MfcMultiLock *lock) {
    MfcMultiLockUnlock(lock);
    if (lock->handles != lock->preallocated_handles) {
        MfcOperatorDelete(lock->locked);
        MfcOperatorDelete(lock->handles);
    }
}

// ---- CFileFind ----

typedef struct MfcTransactionManager {
    HANDLE transaction;
    BOOL fallback;
} MfcTransactionManager;

typedef struct MfcFileFind {
    const void *const *vtable;
    WIN32_FIND_DATAW *found, *next;
    HANDLE context;
    MfcString root;
    WCHAR separator;
    MfcTransactionManager *transaction;
} MfcFileFind;

_Static_assert(sizeof(MfcFileFind) == 28 && offsetof(MfcFileFind, transaction) == 24, "x86 CFileFind");

typedef BOOL (__attribute__((thiscall)) *MfcFindNext)(MfcFileFind *);
typedef void (__attribute__((thiscall)) *MfcFindClose)(MfcFileFind *);
enum { find_slot_next = 19, find_slot_close_context = 20 };

static const MfcSlot file_find_vtable[];

MfcFileFind *MFC_THISCALL MfcFileFindConstructTransacted(MfcFileFind *find, MfcTransactionManager *transaction) {
    find->vtable = (const void *const *)file_find_vtable;
    find->found = find->next = NULL;
    find->context = NULL;
    MfcStringInit(&find->root);
    find->separator = L'\\';
    find->transaction = transaction;
    return find;
}

MfcFileFind *MFC_THISCALL MfcFileFindConstruct(MfcFileFind *find) { return MfcFileFindConstructTransacted(find, NULL); }

void MFC_THISCALL MfcFileFindCloseContext(MfcFileFind *find) { FindClose(find->context); }

void MFC_THISCALL MfcFileFindClose(MfcFileFind *find) {
    MfcOperatorDelete(find->found);
    find->found = NULL;
    MfcOperatorDelete(find->next);
    find->next = NULL;
    if (find->context) {
        if (find->context != INVALID_HANDLE_VALUE)
            ((const MfcFindClose *)find->vtable)[find_slot_close_context](find);
        find->context = NULL;
    }
}

void MFC_THISCALL MfcFileFindDestruct(MfcFileFind *find) {
    find->vtable = (const void *const *)file_find_vtable;
    MfcFileFindClose(find);
    MfcStringDestroy(&find->root);
}

static void *MFC_THISCALL file_find_delete(MfcFileFind *find, unsigned flags) {
    MfcFileFindDestruct(find);
    if (flags & 1)
        MfcOperatorDelete(find);
    return find;
}

typedef HANDLE (WINAPI *MfcFindFirstTransacted)(LPCWSTR, FINDEX_INFO_LEVELS, void *, FINDEX_SEARCH_OPS, void *, DWORD, HANDLE);

// CAtlTransactionManager::FindFirstFile：有交易時走交易版；沒有交易但允許退回時用一般版本。
static HANDLE transacted_find_first(const MfcTransactionManager *transaction, LPCWSTR name, WIN32_FIND_DATAW *data) {
    if (transaction->transaction) {
        const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        const MfcFindFirstTransacted find_first =
            kernel ? (MfcFindFirstTransacted)(void *)GetProcAddress(kernel, "FindFirstFileTransactedW") : NULL;
        if (find_first)
            return find_first(name, FindExInfoStandard, data, FindExSearchNameMatch, NULL, 0, transaction->transaction);
        if (!transaction->fallback) {
            SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
            return INVALID_HANDLE_VALUE;
        }
    } else if (!transaction->fallback) {
        SetLastError(ERROR_INVALID_FUNCTION);
        return INVALID_HANDLE_VALUE;
    }
    return FindFirstFileW(name, data);
}

BOOL MFC_THISCALL MfcFileFindFindFile(MfcFileFind *find, LPCWSTR name, DWORD unused) {
    (void)unused;
    MfcFileFindClose(find);
    if (!name)
        name = L"*.*";
    else if (lstrlenW(name) >= MAX_PATH) {
        SetLastError(ERROR_BAD_ARGUMENTS);
        return FALSE;
    }
    find->next = mfc_allocate(sizeof(*find->next));
    lstrcpynW(find->next->cFileName, name, MAX_PATH);
    find->context = find->transaction ? transacted_find_first(find->transaction, name, find->next)
                                      : FindFirstFileW(name, find->next);
    if (find->context == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        MfcFileFindClose(find);
        SetLastError(error);
        return FALSE;
    }
    // 搜尋根目錄：完整路徑去掉最後一段，保留結尾的分隔字元。
    WCHAR full[MAX_PATH];
    const DWORD length = GetFullPathNameW(name, MAX_PATH, full, NULL);
    if (!length || length >= MAX_PATH) {
        string_empty(&find->root, string_wide);
        MfcFileFindClose(find);
        SetLastError(ERROR_INVALID_NAME);
        return FALSE;
    }
    int end = (int)length;
    while (end > 0 && full[end - 1] != L'\\' && full[end - 1] != L'/')
        --end;
    string_set(&find->root, full, end, string_wide);
    return TRUE;
}

BOOL MFC_THISCALL MfcFileFindFindNextFile(MfcFileFind *find) {
    if (!find->context)
        return FALSE;
    if (!find->found)
        find->found = mfc_allocate(sizeof(*find->found));
    WIN32_FIND_DATAW *swap = find->found;
    find->found = find->next;
    find->next = swap;
    return FindNextFileW(find->context, find->next);
}

static const WCHAR *found_name(const MfcFileFind *find) { return find->found ? find->found->cFileName : L""; }

MfcString *MFC_THISCALL MfcFileFindGetFileName(const MfcFileFind *find, MfcString *out) {
    MfcStringInit(out);
    string_set(out, found_name(find), lstrlenW(found_name(find)), string_wide);
    return out;
}

MfcString *MFC_THISCALL MfcFileFindGetRoot(const MfcFileFind *find, MfcString *out) {
    MfcStringInit(out);
    string_assign(out, &find->root, string_wide);
    return out;
}

MfcString *MFC_THISCALL MfcFileFindGetFilePath(const MfcFileFind *find, MfcString *out) {
    MfcFileFindGetRoot(find, out);
    const int length = string_data(out)->length;
    const WCHAR last = length ? ((const WCHAR *)out->characters)[length - 1] : 0;
    if (last != L'\\' && last != L'/')
        string_append_char(out, find->separator, string_wide);
    string_append_text(out, found_name(find), lstrlenW(found_name(find)), string_wide);
    return out;
}

// 檔名去掉最後一個副檔名（以最後一個 '.' 為界）。
MfcString *MFC_THISCALL MfcFileFindGetFileTitle(const MfcFileFind *find, MfcString *out) {
    const WCHAR *name = found_name(find);
    int length = lstrlenW(name), end = length;
    while (end > 0 && name[end - 1] != L'.')
        --end;
    MfcStringInit(out);
    string_set(out, name, end ? end - 1 : length, string_wide);
    return out;
}

MfcString *MFC_THISCALL MfcFileFindGetFileURL(const MfcFileFind *find, MfcString *out) {
    MfcString path;
    MfcFileFindGetFilePath(find, &path);
    MfcStringInit(out);
    string_set(out, L"file://", 7, string_wide);
    string_append_text(out, (const WCHAR *)path.characters, string_data(&path)->length, string_wide);
    MfcStringDestroy(&path);
    return out;
}

static const FILETIME *found_time(const MfcFileFind *find, unsigned which) {
    if (!find->found)
        return NULL;
    return which == 0 ? &find->found->ftLastWriteTime : which == 1 ? &find->found->ftLastAccessTime
                                                                   : &find->found->ftCreationTime;
}

static BOOL find_file_time(const MfcFileFind *find, unsigned which, FILETIME *out) {
    const FILETIME *time = found_time(find, which);
    if (!time || !out)
        return FALSE;
    *out = *time;
    return TRUE;
}

// CTime(FILETIME)：UTC 轉本地時間再轉 SYSTEMTIME；無法轉換的時間戳記給 0。
static BOOL find_time(const MfcFileFind *find, unsigned which, MfcTime *out) {
    const FILETIME *time = found_time(find, which);
    if (!time)
        return FALSE;
    FILETIME local;
    SYSTEMTIME system;
    if (FileTimeToLocalFileTime(time, &local) && FileTimeToSystemTime(&local, &system))
        *out = time_from_system(&system, -1);
    else
        *out = (MfcTime){0};
    return TRUE;
}

BOOL MFC_THISCALL MfcFileFindGetLastWriteTimeFile(const MfcFileFind *find, FILETIME *out) { return find_file_time(find, 0, out); }
BOOL MFC_THISCALL MfcFileFindGetLastAccessTimeFile(const MfcFileFind *find, FILETIME *out) { return find_file_time(find, 1, out); }
BOOL MFC_THISCALL MfcFileFindGetCreationTimeFile(const MfcFileFind *find, FILETIME *out) { return find_file_time(find, 2, out); }
BOOL MFC_THISCALL MfcFileFindGetLastWriteTime(const MfcFileFind *find, MfcTime *out) { return find_time(find, 0, out); }
BOOL MFC_THISCALL MfcFileFindGetLastAccessTime(const MfcFileFind *find, MfcTime *out) { return find_time(find, 1, out); }
BOOL MFC_THISCALL MfcFileFindGetCreationTime(const MfcFileFind *find, MfcTime *out) { return find_time(find, 2, out); }

BOOL MFC_THISCALL MfcFileFindMatchesMask(const MfcFileFind *find, DWORD mask) {
    return find->found && (find->found->dwFileAttributes & mask) != 0;
}

BOOL MFC_THISCALL MfcFileFindIsDots(const MfcFileFind *find) {
    if (!find->found || !(find->found->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return FALSE;
    const WCHAR *name = find->found->cFileName;
    return name[0] == L'.' && (!name[1] || (name[1] == L'.' && !name[2]));
}

ULONGLONG MFC_THISCALL MfcFileFindGetLength(const MfcFileFind *find) {
    return find->found ? (ULONGLONG)find->found->nFileSizeHigh << 32 | find->found->nFileSizeLow : 0;
}

// 槽位 5～20：GetFileName、GetFilePath、GetFileTitle、GetFileURL、GetRoot，三組時間（同名多載依宣告反序，
// CTime& 版在前、FILETIME* 版在後），MatchesMask、IsDots、FindFile、FindNextFile、CloseContext。
static const MfcSlot file_find_vtable[] = {
    MFC_SLOT(MfcClassCFileFind), MFC_SLOT(file_find_delete), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),
    MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcFileFindGetFileName), MFC_SLOT(MfcFileFindGetFilePath),
    MFC_SLOT(MfcFileFindGetFileTitle), MFC_SLOT(MfcFileFindGetFileURL), MFC_SLOT(MfcFileFindGetRoot),
    MFC_SLOT(MfcFileFindGetLastWriteTime), MFC_SLOT(MfcFileFindGetLastWriteTimeFile),
    MFC_SLOT(MfcFileFindGetLastAccessTime), MFC_SLOT(MfcFileFindGetLastAccessTimeFile),
    MFC_SLOT(MfcFileFindGetCreationTime), MFC_SLOT(MfcFileFindGetCreationTimeFile), MFC_SLOT(MfcFileFindMatchesMask),
    MFC_SLOT(MfcFileFindIsDots), MFC_SLOT(MfcFileFindFindFile), MFC_SLOT(MfcFileFindFindNextFile),
    MFC_SLOT(MfcFileFindCloseContext),
};

// ---- 字元集轉換輔助 ----

WCHAR *WINAPI AfxA2WHelper(WCHAR *wide, const char *ansi, int count) {
    if (!ansi || !wide)
        return NULL;
    wide[0] = 0;
    MultiByteToWideChar(CP_ACP, 0, ansi, -1, wide, count);
    return wide;
}

char *WINAPI AfxW2AHelper(char *ansi, const WCHAR *wide, int count) {
    if (!wide || !ansi)
        return NULL;
    ansi[0] = 0;
    WideCharToMultiByte(CP_ACP, 0, wide, -1, ansi, count, NULL, NULL);
    return ansi;
}

// CFrameWnd::rectDefault 即 guest_mfc140u_frame.inc 的 MfcFrameRectDefault。
