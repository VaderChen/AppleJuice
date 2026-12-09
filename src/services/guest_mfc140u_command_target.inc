#include "mfc140u_command_target_abi.h"
#include <oleauto.h>

#define MFC_TYPE_LIBRARY_NO_LOCALE ((LCID)-1)

static void release_type_library(ITypeInfo *info, ITypeLib *library) {
    if (info)
        info->lpVtbl->Release(info);
    if (library)
        library->lpVtbl->Release(library);
}

void __attribute__((thiscall)) MfcTypeLibraryLock(MfcTypeLibraryCache *cache) {
    EnterCriticalSection(&type_library_lock);
    if (cache->locks == 0)
        cache->locale = MFC_TYPE_LIBRARY_NO_LOCALE;
    ++cache->locks;
    LeaveCriticalSection(&type_library_lock);
}

void __attribute__((thiscall)) MfcTypeLibraryUnlock(MfcTypeLibraryCache *cache) {
    EnterCriticalSection(&type_library_lock);
    ITypeInfo *info = NULL;
    ITypeLib *library = NULL;
    // ABI 的最後一個參考對應計數從 0 降為 -1。
    if (cache->locks-- == 0) {
        info = cache->type_info;
        library = cache->library;
        cache->type_info = NULL;
        cache->library = NULL;
    }
    LeaveCriticalSection(&type_library_lock);
    release_type_library(info, library);
}

BOOL __attribute__((thiscall)) MfcTypeLibraryLookup(MfcTypeLibraryCache *cache, LCID locale, ITypeLib **library) {
    if (!library)
        AfxThrowInvalidArgException();
    EnterCriticalSection(&type_library_lock);
    *library = locale != MFC_TYPE_LIBRARY_NO_LOCALE && cache->locale == locale ? cache->library : NULL;
    if (*library)
        (*library)->lpVtbl->AddRef(*library);
    LeaveCriticalSection(&type_library_lock);
    return *library != NULL;
}

void __attribute__((thiscall)) MfcTypeLibraryCacheLibrary(MfcTypeLibraryCache *cache, LCID locale, ITypeLib *library) {
    if (!library)
        return;
    library->lpVtbl->AddRef(library);
    EnterCriticalSection(&type_library_lock);
    ITypeInfo *before_info = cache->type_info;
    ITypeLib *before_library = cache->library;
    cache->locale = locale;
    cache->type_id = (GUID){0};
    cache->type_info = NULL;
    cache->library = library;
    LeaveCriticalSection(&type_library_lock);
    release_type_library(before_info, before_library);
}

BOOL __attribute__((thiscall)) MfcTypeLibraryLookupInfo(MfcTypeLibraryCache *cache, LCID locale, const GUID *id,
                                                        ITypeInfo **info) {
    if (!id || !info)
        AfxThrowInvalidArgException();
    EnterCriticalSection(&type_library_lock);
    *info = locale != MFC_TYPE_LIBRARY_NO_LOCALE && cache->locale == locale &&
        IsEqualGUID(id, &cache->type_id) ? cache->type_info : NULL;
    if (*info)
        (*info)->lpVtbl->AddRef(*info);
    LeaveCriticalSection(&type_library_lock);
    return *info != NULL;
}

void __attribute__((thiscall)) MfcTypeLibraryCacheInfo(MfcTypeLibraryCache *cache, LCID locale,
                                                       const GUID *id, ITypeInfo *info) {
    if (!info)
        return;
    if (!id)
        AfxThrowInvalidArgException();
    EnterCriticalSection(&type_library_lock);
    ITypeInfo *before = NULL;
    if (cache->locale == locale) {
        info->lpVtbl->AddRef(info);
        before = cache->type_info;
        cache->type_id = *id;
        cache->type_info = info;
    }
    LeaveCriticalSection(&type_library_lock);
    release_type_library(before, NULL);
}

static MfcTypeLibraryCache *command_target_type_cache(MfcCommandTarget *target) {
    return target->vtable->get_type_cache ? target->vtable->get_type_cache(target) : NULL;
}

void __attribute__((thiscall)) MfcCommandTargetEnableTypeLibrary(MfcCommandTarget *target) {
    EnterCriticalSection(&type_library_lock);
    MfcTypeLibraryCache *cache = command_target_type_cache(target);
    if (cache)
        MfcTypeLibraryLock(cache);
    LeaveCriticalSection(&type_library_lock);
}

HRESULT __attribute__((thiscall)) MfcCommandTargetGetTypeInfo(MfcCommandTarget *target, LCID locale,
                                                              const GUID *id, ITypeInfo **info) {
    if (!id || !info)
        return E_POINTER;
    *info = NULL;
    EnterCriticalSection(&type_library_lock);
    MfcTypeLibraryCache *cache = command_target_type_cache(target);
    if (cache && MfcTypeLibraryLookupInfo(cache, locale, id, info)) {
        LeaveCriticalSection(&type_library_lock);
        return S_OK;
    }

    ITypeLib *library = NULL;
    HRESULT result = S_OK;
    if (!cache || !MfcTypeLibraryLookup(cache, locale, &library)) {
        if (target->vtable->get_type_library)
            result = target->vtable->get_type_library(target, locale, &library);
        if (FAILED(result) || !library) {
            release_type_library(NULL, library);
            library = NULL;
            MfcModuleState *module = target->module ? target->module : AfxGetModuleState();
            MfcStateScope scope;
            MfcMaintainState(&scope, module);
            WCHAR path[MAX_PATH];
            const DWORD length = GetModuleFileNameW(module->instance, path, ARRAYSIZE(path));
            result = length && length < ARRAYSIZE(path) && SUCCEEDED(LoadTypeLib(path, &library))
                ? S_OK : TYPE_E_CANTLOADLIBRARY;
            MfcRestoreState(&scope);
        }
        if (SUCCEEDED(result) && library && cache)
            MfcTypeLibraryCacheLibrary(cache, locale, library);
    }
    if (SUCCEEDED(result) && library) {
        result = library->lpVtbl->GetTypeInfoOfGuid(library, id, info);
        if (SUCCEEDED(result) && *info && cache)
            MfcTypeLibraryCacheInfo(cache, locale, id, *info);
    } else if (SUCCEEDED(result)) {
        result = TYPE_E_CANTLOADLIBRARY;
    }
    LeaveCriticalSection(&type_library_lock);
    release_type_library(NULL, library);
    return result;
}

void __attribute__((thiscall)) MfcCommandTargetOnFinalRelease(void *object) {
    MfcCommandTarget *target = object;
    EnterCriticalSection(&type_library_lock);
    MfcTypeLibraryCache *cache = command_target_type_cache(target);
    if (cache)
        MfcTypeLibraryUnlock(cache);
    LeaveCriticalSection(&type_library_lock);
    target->vtable->destroy(target, 1);
}

ULONG __attribute__((thiscall)) MfcCommandTargetExternalAddRef(MfcCommandTarget *target) {
    IUnknown *outer = target->outer;
    return outer ? outer->lpVtbl->AddRef(outer) : (ULONG)InterlockedIncrement(&target->refs);
}

ULONG __attribute__((thiscall)) MfcCommandTargetInternalRelease(MfcCommandTarget *target) {
    LONG count;
    do {
        count = InterlockedCompareExchange(&target->refs, 0, 0);
        if (!count)
            return 0;
    } while (InterlockedCompareExchange(&target->refs, count - 1, count) != count);
    if (count == 1) {
        MfcStateScope scope;
        MfcMaintainState(&scope, target->module);
        target->vtable->on_final_release(target);
        MfcRestoreState(&scope);
    }
    return (ULONG)(count - 1);
}

ULONG __attribute__((thiscall)) MfcCommandTargetExternalRelease(MfcCommandTarget *target) {
    IUnknown *outer = target->outer;
    return outer ? outer->lpVtbl->Release(outer) : MfcCommandTargetInternalRelease(target);
}

void __attribute__((thiscall)) MfcWindowOnFinalRelease(void *object) {
    MfcWindow *window = object;
    if (window->handle) {
        window->vtable->destroy_window(window);
    } else if (window->vtable->post_nc_destroy) {
        window->vtable->post_nc_destroy(window);
    }
}
