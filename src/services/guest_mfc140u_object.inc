// CObject 基礎設施：MFC 配置子、全域鎖、執行期類別登錄與 TRY／END_TRY 等價的例外攔截。
#include <stdlib.h>

// ---- 配置子（??2／??3／??_U／??_V） ----

typedef int (__cdecl *MfcNewHandler)(size_t);
int __cdecl AfxNewHandler(size_t size);
static DWORD new_handler_slot = TLS_OUT_OF_INDEXES;

// AFX_MODULE_THREAD_STATE::m_pfnNewHandler 的預設值是 AfxNewHandler；TLS 值以 0 表示未設定。
static MfcNewHandler current_new_handler(void) {
    if (new_handler_slot == TLS_OUT_OF_INDEXES)
        return AfxNewHandler;
    const DWORD error = GetLastError();
    const uintptr_t stored = (uintptr_t)TlsGetValue(new_handler_slot);
    SetLastError(error);
    return stored == 0 ? AfxNewHandler : stored == 1 ? NULL : (MfcNewHandler)stored;
}

int __cdecl AfxNewHandler(size_t size) {
    (void)size;
    AfxThrowMemoryException();
    return 0;
}

MfcNewHandler WINAPI AfxSetNewHandler(MfcNewHandler handler) {
    MfcNewHandler previous = current_new_handler();
    if (new_handler_slot != TLS_OUT_OF_INDEXES)
        TlsSetValue(new_handler_slot, handler ? (void *)handler : (void *)1);
    return previous;
}

MfcNewHandler WINAPI AfxGetNewHandler(void) { return current_new_handler(); }

void *__cdecl MfcOperatorNew(size_t size) {
    MfcNewHandler handler = NULL;
    BOOL loaded = FALSE;
    for (;;) {
        void *block = malloc(size);
        if (block)
            return block;
        if (!loaded) {
            handler = current_new_handler();
            loaded = TRUE;
        }
        if (!handler || handler(size) == 0)
            return NULL;
    }
}

void __cdecl MfcOperatorDelete(void *block) { free(block); }

// MFC 內部配置一律經 operator new；回傳 NULL 時（處理常式拒絕）以記憶體例外結束。
static void *mfc_allocate(size_t size) {
    void *block = MfcOperatorNew(size);
    if (!block)
        AfxThrowMemoryException();
    return block;
}

// ---- 全域鎖（AfxLockGlobals：CRIT_* 共 17 種） ----

enum { mfc_global_lock_count = 17 };
static CRITICAL_SECTION global_locks[mfc_global_lock_count];
// AfxCriticalTerm 會刪除各鎖；之後再次 AfxLockGlobals 時由 global_lock_init 保護重新建立。
static volatile LONG global_lock_ready[mfc_global_lock_count];
static CRITICAL_SECTION global_lock_init;

static void object_attach(void) {
    InitializeCriticalSection(&global_lock_init);
    for (int index = 0; index < mfc_global_lock_count; ++index) {
        InitializeCriticalSection(&global_locks[index]);
        global_lock_ready[index] = TRUE;
    }
    new_handler_slot = TlsAlloc();
}

void WINAPI AfxCriticalTerm(void) {
    EnterCriticalSection(&global_lock_init);
    for (int index = 0; index < mfc_global_lock_count; ++index) {
        if (global_lock_ready[index]) {
            DeleteCriticalSection(&global_locks[index]);
            InterlockedExchange(&global_lock_ready[index], FALSE);
        }
    }
    LeaveCriticalSection(&global_lock_init);
}

static void object_detach(void) {
    AfxCriticalTerm();
    DeleteCriticalSection(&global_lock_init);
    if (new_handler_slot != TLS_OUT_OF_INDEXES)
        TlsFree(new_handler_slot);
}

void WINAPI AfxLockGlobals(int type) {
    if ((unsigned)type >= mfc_global_lock_count)
        AfxThrowInvalidArgException();
    if (!global_lock_ready[type]) {
        EnterCriticalSection(&global_lock_init);
        if (!global_lock_ready[type]) {
            InitializeCriticalSection(&global_locks[type]);
            InterlockedExchange(&global_lock_ready[type], TRUE);
        }
        LeaveCriticalSection(&global_lock_init);
    }
    EnterCriticalSection(&global_locks[type]);
}

void WINAPI AfxUnlockGlobals(int type) {
    if ((unsigned)type >= mfc_global_lock_count)
        AfxThrowInvalidArgException();
    LeaveCriticalSection(&global_locks[type]);
}

enum { mfc_lock_runtime_class_list = 0 };

BOOL WINAPI AfxIsValidAddress(const void *address, UINT_PTR size, BOOL writable) {
    (void)size;
    (void)writable;
    return address != NULL;
}

BOOL WINAPI AfxIsValidString(const void *text, int length) {
    (void)length;
    return text != NULL;
}

// ---- TRY／END_TRY：在客體 SEH 鏈登錄框架，攔截 MSVC 擲出的 CException*。 ----

typedef struct MfcGuard {
    struct MfcGuard *previous;
    void *handler;
    void *resume[5];
    MfcException *volatile exception;
    const void *volatile throw_info;
} MfcGuard;

typedef struct MfcCxxThrowRecord {
    UINT flags;
    void *destroy, *forward;
    const struct { int count; const struct { UINT properties; const char *type; } *types[]; } *catchable;
} MfcCxxThrowRecord;

__declspec(dllimport) void WINAPI RtlUnwind(void *, void *, EXCEPTION_RECORD *, void *);

static BOOL throw_matches_exception(const EXCEPTION_RECORD *record) {
    if (record->ExceptionCode != 0xE06D7363u || record->NumberParameters < 3 ||
        record->ExceptionInformation[0] < 0x19930520u || record->ExceptionInformation[0] > 0x19930522u)
        return FALSE;
    const MfcCxxThrowRecord *info = (const MfcCxxThrowRecord *)record->ExceptionInformation[2];
    if (!info || !info->catchable)
        return FALSE;
    static const char wanted[] = ".PAVCException@@";
    for (int index = 0; index < info->catchable->count; ++index) {
        // TypeDescriptor：vftable、spare，之後是修飾名。
        const char *name = info->catchable->types[index]->type + 8;
        int at = 0;
        while (wanted[at] && name[at] == wanted[at])
            ++at;
        if (!wanted[at] && !name[at])
            return TRUE;
    }
    return FALSE;
}

static EXCEPTION_DISPOSITION __cdecl mfc_guard_handler(EXCEPTION_RECORD *record, void *frame, CONTEXT *context,
                                                       void *dispatcher) {
    (void)context;
    (void)dispatcher;
    if (record->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND) || !throw_matches_exception(record))
        return ExceptionContinueSearch;
    MfcGuard *guard = frame;
    guard->exception = *(MfcException **)record->ExceptionInformation[1];
    guard->throw_info = (const void *)record->ExceptionInformation[2];
    RtlUnwind(guard, NULL, record, NULL);
    __asm__ volatile("movl %0, %%fs:0" ::"r"(guard->previous) : "memory");
    __builtin_longjmp(guard->resume, 1);
}

typedef void (*MfcGuardedCall)(void *);

// 呼叫 call(context)；若其間擲出 CException*，展開後回傳該例外，否則回傳 NULL。
// throw_info 取得原本的 MSVC ThrowInfo，供 THROW_LAST 以相同型別重新擲出。
static __attribute__((noinline)) MfcException *mfc_call_guarded(MfcGuardedCall call, void *context,
                                                                const void **throw_info) {
    MfcGuard guard = {.handler = (void *)mfc_guard_handler};
    if (__builtin_setjmp(guard.resume) == 0) {
        __asm__ volatile("movl %%fs:0, %0" : "=r"(guard.previous));
        __asm__ volatile("movl %0, %%fs:0" ::"r"(&guard) : "memory");
        call(context);
        __asm__ volatile("movl %0, %%fs:0" ::"r"(guard.previous) : "memory");
        return NULL;
    }
    if (throw_info)
        *throw_info = guard.throw_info;
    return guard.exception;
}

// THROW_LAST：以攔截時的 ThrowInfo 重新擲出同一個例外物件。
static void __attribute__((noreturn)) mfc_rethrow(MfcException *exception, const void *throw_info) {
    _CxxThrowException(&exception, throw_info);
}

// ---- CRuntimeClass ----

typedef struct MfcClassList { MfcRuntimeClass *head; int next_offset; } MfcClassList;

static MfcClassList *module_class_list(MfcModuleState *state) {
    return (MfcClassList *)(state->registration + 8);
}
static MfcClassList *library_class_list(MfcLibrary *library) { return (MfcClassList *)library->registration; }

_Static_assert(offsetof(MfcModuleState, registration) + 8 == 32, "AFX_MODULE_STATE::m_classList");
_Static_assert(offsetof(MfcLibrary, registration) == 40, "CDynLinkLibrary::m_classList");

void WINAPI AfxClassInit(MfcRuntimeClass *runtime) {
    MfcModuleState *state = AfxGetModuleState();
    AfxLockGlobals(mfc_lock_runtime_class_list);
    MfcClassList *list = module_class_list(state);
    runtime->next = list->head;
    list->head = runtime;
    list->next_offset = offsetof(MfcRuntimeClass, next);
    AfxUnlockGlobals(mfc_lock_runtime_class_list);
}

static BOOL class_name_equal(const char *left, const char *right) {
    return lstrcmpA(left, right) == 0;
}

const MfcRuntimeClass *WINAPI MfcRuntimeClassFromNameA(const char *name) {
    if (!name)
        AfxThrowInvalidArgException();
    MfcModuleState *state = AfxGetModuleState();
    const MfcRuntimeClass *found = NULL;
    AfxLockGlobals(mfc_lock_runtime_class_list);
    for (const MfcRuntimeClass *item = module_class_list(state)->head; item && !found; item = item->next)
        if (class_name_equal(name, item->name))
            found = item;
    for (MfcLibrary *library = state->first_library; library && !found; library = library->next)
        for (const MfcRuntimeClass *item = library_class_list(library)->head; item && !found; item = item->next)
            if (class_name_equal(name, item->name))
                found = item;
    for (size_t index = 0; index < ARRAYSIZE(mfc_serial_classes) && !found; ++index)
        if (class_name_equal(name, mfc_serial_classes[index]->name))
            found = mfc_serial_classes[index];
    AfxUnlockGlobals(mfc_lock_runtime_class_list);
    return found;
}

const MfcRuntimeClass *WINAPI MfcRuntimeClassFromNameW(const WCHAR *name) {
    if (!name)
        AfxThrowInvalidArgException();
    char buffer[256];
    const int bytes = WideCharToMultiByte(CP_ACP, 0, name, -1, buffer, sizeof(buffer), NULL, NULL);
    if (bytes > 0)
        return MfcRuntimeClassFromNameA(buffer);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return NULL;
    const int needed = WideCharToMultiByte(CP_ACP, 0, name, -1, NULL, 0, NULL, NULL);
    char *heap = mfc_allocate((size_t)needed);
    WideCharToMultiByte(CP_ACP, 0, name, -1, heap, needed, NULL, NULL);
    const MfcRuntimeClass *found = MfcRuntimeClassFromNameA(heap);
    MfcOperatorDelete(heap);
    return found;
}

typedef struct MfcCreateCall { const MfcRuntimeClass *runtime; void *object; } MfcCreateCall;

static void create_object_call(void *context) {
    MfcCreateCall *call = context;
    call->object = call->runtime->create();
}

void *__attribute__((thiscall)) MfcRuntimeClassCreateObject(const MfcRuntimeClass *runtime) {
    if (!runtime)
        AfxThrowInvalidArgException();
    if (!runtime->create)
        return NULL;
    MfcCreateCall call = {runtime, NULL};
    MfcException *exception = mfc_call_guarded(create_object_call, &call, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        return NULL;
    }
    return call.object;
}

void *WINAPI MfcRuntimeClassCreateNamedA(const char *name) {
    const MfcRuntimeClass *runtime = MfcRuntimeClassFromNameA(name);
    return runtime ? MfcRuntimeClassCreateObject(runtime) : NULL;
}

void *WINAPI MfcRuntimeClassCreateNamedW(const WCHAR *name) {
    const MfcRuntimeClass *runtime = MfcRuntimeClassFromNameW(name);
    return runtime ? MfcRuntimeClassCreateObject(runtime) : NULL;
}

// CObject::IsSerializable：m_wSchema 不是 0xFFFF 就可序列化。
BOOL __attribute__((thiscall)) MfcObjectIsSerializable(const void *object) {
    typedef const MfcRuntimeClass *(__attribute__((thiscall)) *RuntimeClassMethod)(const void *);
    const RuntimeClassMethod get_class = (*(const RuntimeClassMethod *const *)object)[0];
    return get_class(object)->schema != 0xffffu;
}
