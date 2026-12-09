#include "mfc140u_state_abi.h"
#include "mfc140u_gdi_abi.h"
#include <commctrl.h>
#include <richedit.h>
#include <time.h>
#include <uxtheme.h>
#include <oledb.h>
#include <oledberr.h>
#include <msdatsrc.h>
#include <mshtml.h>
#include <exdisp.h>

static DWORD thread_slot = TLS_OUT_OF_INDEXES;
static HANDLE state_heap;
static CRITICAL_SECTION library_lock;
static CRITICAL_SECTION type_library_lock;
static MfcModuleState application_state;
static void module_state_link_lists(MfcModuleState *module);

typedef struct MfcModuleThreadNode MfcModuleThreadNode;
typedef struct MfcWindowBinding MfcWindowBinding;
typedef struct MfcWindowCreation MfcWindowCreation;
typedef struct MfcHandleBinding MfcHandleBinding;
// CHandleMap 的種類：HDC（CDC，兩個控制代碼）、HGDIOBJ（CGdiObject）、HMENU（CMenu）與 HIMAGELIST（CImageList）。
enum { mfc_map_dc, mfc_map_gdi, mfc_map_menu, mfc_map_image_list, mfc_map_count };
typedef struct MfcThreadStorage {
    MfcThreadState state;
    MfcWindow *modal_window;
    MfcModuleThreadNode *module_threads;
    MfcWindowBinding *windows;
    MfcWindowCreation *creating;
    MfcHandleBinding *handles[mfc_map_count];
    HWND edit_find_dialog, edit_find_owner;
    WCHAR edit_find_text[128], edit_replace_text[128];
    DWORD edit_find_flags;
    BOOL edit_find_only;
    // 所有執行緒的儲存區串成一條清單，模組狀態解構時可讓各執行緒對它的節點失效。
    struct MfcThreadStorage *next_storage, *previous_storage;
} MfcThreadStorage;

static CRITICAL_SECTION storage_lock;
static MfcThreadStorage *storage_list;

static void release_thread_storage(MfcThreadStorage *storage);
static void object_attach(void);
static void object_detach(void);
static void gdi_detach(void);
static void aux_data_attach(void);
static void aux_data_detach(void);
static BOOL thread_slots_attach(void);
static void thread_slots_detach(void);
static void thread_detach_cleanup(void);
static void core_library_attach(HINSTANCE instance);
static void tracker_detach(void);
static void internet_attach(void);
static void internet_detach(void);
void WINAPI AfxInitThread(void);
MfcWinThread *WINAPI AfxGetThread(void);
LRESULT WINAPI MfcAfxWindowProc(HWND, UINT, WPARAM, LPARAM);

static void * __attribute__((thiscall)) delete_thread_state(MfcThreadState *thread, unsigned flags) {
    if (flags & 1) {
        if (TlsGetValue(thread_slot) == thread)
            TlsSetValue(thread_slot, NULL);
        release_thread_storage((MfcThreadStorage *)thread);
    }
    return thread;
}

static const MfcThreadDelete thread_vtable[] = {delete_thread_state};

static MfcThreadState *current_thread_state(void) {
    const DWORD error = GetLastError();
    MfcThreadState *thread = TlsGetValue(thread_slot);
    SetLastError(error);
    return thread;
}

BOOL WINAPI MfcModuleEntry(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        thread_slot = TlsAlloc();
        if (thread_slot == TLS_OUT_OF_INDEXES)
            return FALSE;
        state_heap = HeapCreate(0, 0, 0);
        if (!state_heap) {
            TlsFree(thread_slot);
            thread_slot = TLS_OUT_OF_INDEXES;
            return FALSE;
        }
        InitializeCriticalSection(&library_lock);
        InitializeCriticalSection(&type_library_lock);
        InitializeCriticalSection(&storage_lock);
        if (!thread_slots_attach()) {
            DeleteCriticalSection(&storage_lock);
            DeleteCriticalSection(&type_library_lock);
            DeleteCriticalSection(&library_lock);
            HeapDestroy(state_heap);
            TlsFree(thread_slot);
            thread_slot = TLS_OUT_OF_INDEXES;
            return FALSE;
        }
        application_state.instance = GetModuleHandleW(NULL);
        application_state.resource = application_state.instance;
        application_state.user_control = TRUE;
        application_state.window_procedure = MfcAfxWindowProc;
        module_state_link_lists(&application_state);
        object_attach();
        aux_data_attach();
        core_library_attach(instance);
        internet_attach();
        break;
    case DLL_THREAD_DETACH:
        // 與 AfxTermThread(NULL) 相同：工具提示、各模組的執行緒區域物件與本執行緒的 MFC 狀態一併清除。
        thread_detach_cleanup();
        break;
    case DLL_PROCESS_DETACH:
        if (!reserved && thread_slot != TLS_OUT_OF_INDEXES) {
            thread_slots_detach();
            TlsFree(thread_slot);
            HeapDestroy(state_heap);
            DeleteCriticalSection(&storage_lock);
            DeleteCriticalSection(&library_lock);
            DeleteCriticalSection(&type_library_lock);
            aux_data_detach();
            gdi_detach();
            tracker_detach();
            internet_detach();
            object_detach();
        }
        break;
    }
    return TRUE;
}

MfcThreadState *WINAPI AfxGetThreadState(void) {
    MfcThreadState *thread = current_thread_state();
    if (thread)
        return thread;

    const DWORD error = GetLastError();
    thread = HeapAlloc(state_heap, HEAP_ZERO_MEMORY, sizeof(MfcThreadStorage));
    if (!thread || !TlsSetValue(thread_slot, thread)) {
        if (thread)
            HeapFree(state_heap, 0, thread);
        RaiseException((DWORD)STATUS_NO_MEMORY, EXCEPTION_NONCONTINUABLE, 0, NULL);
        return NULL;
    }
    thread->vtable = thread_vtable;
    MfcThreadStorage *storage = (MfcThreadStorage *)thread;
    EnterCriticalSection(&storage_lock);
    storage->next_storage = storage_list;
    if (storage_list)
        storage_list->previous_storage = storage;
    storage_list = storage;
    LeaveCriticalSection(&storage_lock);
    SetLastError(error);
    return thread;
}

MfcModuleState *WINAPI AfxGetModuleState(void) {
    const MfcThreadState *thread = current_thread_state();
    return thread && thread->module ? thread->module : &application_state;
}

MfcModuleState *WINAPI AfxSetModuleState(MfcModuleState *state) {
    MfcThreadState *thread = AfxGetThreadState();
    MfcModuleState *previous = thread->module;
    thread->module = state;
    return previous;
}

MfcStateScope * __attribute__((thiscall)) MfcMaintainState(MfcStateScope *scope,
                                                         MfcModuleState *state) {
    scope->thread = AfxGetThreadState();
    scope->previous_module = scope->thread->module;
    scope->thread->module = state;
    return scope;
}

void __attribute__((thiscall)) MfcRestoreState(MfcStateScope *scope) {
    scope->thread->module = scope->previous_module;
}

HMODULE WINAPI AfxLoadLibraryEx(LPCWSTR path, HANDLE file, DWORD flags) {
    EnterCriticalSection(&library_lock);
    HMODULE module = LoadLibraryExW(path, file, flags);
    const DWORD error = GetLastError();
    LeaveCriticalSection(&library_lock);
    SetLastError(error);
    return module;
}

HMODULE WINAPI AfxLoadLibrary(LPCWSTR path) {
    return AfxLoadLibraryEx(path, NULL, 0);
}

BOOL WINAPI AfxFreeLibrary(HMODULE module) {
    EnterCriticalSection(&library_lock);
    const BOOL result = FreeLibrary(module);
    const DWORD error = GetLastError();
    LeaveCriticalSection(&library_lock);
    SetLastError(error);
    return result;
}

typedef BOOL (*ResourceMatch)(HINSTANCE, const void *);

static HINSTANCE find_resource_module(ResourceMatch matches, const void *query) {
    const MfcModuleState *state = AfxGetModuleState();
    HINSTANCE found = NULL;
    EnterCriticalSection(&library_lock);
    for (unsigned system = 0; system <= 1 && !found; ++system) {
        if (system && state->language && matches(state->language, query))
            found = state->language;
        if (!found && !!state->system == system && state->resource &&
            matches(state->resource, query))
            found = state->resource;
        for (const MfcLibrary *item = state->first_library; item && !found; item = item->next) {
            if (!!item->system == system && item->resource && matches(item->resource, query))
                found = item->resource;
        }
    }
    LeaveCriticalSection(&library_lock);
    return found;
}

typedef struct ResourceName {
    LPCWSTR name, type;
} ResourceName;

static BOOL has_resource(HINSTANCE module, const void *query) {
    const ResourceName *resource = query;
    return FindResourceW(module, resource->name, resource->type) != NULL;
}

HINSTANCE WINAPI AfxFindResourceHandle(LPCWSTR name, LPCWSTR type) {
    const ResourceName query = {name, type};
    return find_resource_module(has_resource, &query);
}

static BOOL has_resource_string(HINSTANCE module, const void *query) {
    const UINT id = *(const UINT *)query;
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(id / 16 + 1), MAKEINTRESOURCEW(6));
    if (!resource)
        return FALSE;
    const WORD *entry = LockResource(LoadResource(module, resource));
    if (!entry)
        return FALSE;
    DWORD remaining = SizeofResource(module, resource) / sizeof(*entry);
    for (UINT at = 0; at <= (id & 15u) && remaining; ++at) {
        const WORD length = *entry++;
        --remaining;
        if (length > remaining)
            return FALSE;
        if (at == (id & 15u))
            return length != 0;
        remaining -= length;
        entry += length;
    }
    return FALSE;
}

HINSTANCE WINAPI AfxFindStringResourceHandle(UINT id) {
    return id <= UINT16_MAX ? find_resource_module(has_resource_string, &id) : NULL;
}

#include "mfc140u_exception_abi.h"
#include "guest_mfc140u_runtime_classes.inc"
#include "guest_mfc140u_modal.inc"
#include "guest_mfc140u_help.inc"
#include "guest_mfc140u_window_services.inc"
#include "guest_mfc140u_scroll.inc"
#include "guest_mfc140u_exceptions.inc"
#include "guest_mfc140u_strings.inc"
#include "guest_mfc140u_string_resources.inc"
#include "guest_mfc140u_object.inc"
#include "guest_mfc140u_string_methods.inc"
#include "guest_mfc140u_collections.inc"
#include "guest_mfc140u_archive.inc"
#include "guest_mfc140u_collection_classes.inc"
#include "guest_mfc140u_defaults.inc"
#include "guest_mfc140u_handle_map.inc"
#include "guest_mfc140u_gdi.inc"
#include "guest_mfc140u_geometry.inc"
#include "guest_mfc140u_command_target.inc"
#include "guest_mfc140u_interfaces.inc"
#include "guest_mfc140u_app.inc"
#include "guest_mfc140u_window_create.inc"
#include "guest_mfc140u_message_map.inc"
#include "guest_mfc140u_dynamic_layout.inc"
#include "guest_mfc140u_dialog.inc"
#include "guest_mfc140u_dialog_data.inc"
#include "guest_mfc140u_stream_file.inc"
#include "guest_mfc140u_registry.inc"
#include "guest_mfc140u_ole_registry.inc"
#include "guest_mfc140u_document.inc"
#include "guest_mfc140u_doc_template.inc"
#include "guest_mfc140u_data_recovery.inc"
#include "guest_mfc140u_frame.inc"
#include "guest_mfc140u_control_bar.inc"
#include "guest_mfc140u_dock.inc"
#include "guest_mfc140u_tooltip.inc"
#include "guest_mfc140u_image_list.inc"
#include "guest_mfc140u_toolbar.inc"
#include "guest_mfc140u_view.inc"
#include "guest_mfc140u_common_dialogs.inc"
#include "guest_mfc140u_app_services.inc"
#include "guest_mfc140u_splitter.inc"
#include "guest_mfc140u_propsheet.inc"
#include "guest_mfc140u_controls.inc"
#include "guest_mfc140u_controls2.inc"
#include "guest_mfc140u_mdi.inc"
#include "guest_mfc140u_threads.inc"
#include "guest_mfc140u_tracker.inc"
#include "guest_mfc140u_print.inc"
#include "guest_mfc140u_edit_view.inc"
#include "guest_mfc140u_ole_data.inc"
#include "guest_mfc140u_automation.inc"
#include "guest_mfc140u_dao.inc"
#include "guest_mfc140u_variant.inc"
#include "guest_mfc140u_occ.inc"
#include "guest_mfc140u_accessibility.inc"
#include "guest_mfc140u_socket.inc"
#include "guest_mfc140u_ole_document.inc"
#include "guest_mfc140u_ole_inplace.inc"
#include "guest_mfc140u_ole_server.inc"
#include "guest_mfc140u_drawing_manager.inc"
#include "guest_mfc140u_internet.inc"
#include "guest_mfc140u_odbc.inc"
#include "guest_mfc140u_recordset.inc"
#include "guest_mfc140u_dhtml.inc"
