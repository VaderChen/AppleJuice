/* 可見區域使用與 DirectDraw 相同的螢幕座標及 GDI 遮蔽計算。 */
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <dciman.h>
#include <ddraw.h>
#include <stdint.h>

typedef struct WindowWatch {
    struct WindowWatch *next;
    HWINWATCH id;
    HWND window;
    IDirectDrawClipper *clipper;
    HWINEVENTHOOK hook;
    WINWATCHNOTIFYPROC notify;
    LPARAM parameter;
    LONG refs;
    BOOL dirty, destroyed;
} WindowWatch;

static SRWLOCK watch_lock;
static WindowWatch *watches;
static ULONG_PTR next_watch;

static IDirectDrawClipper *window_clipper(HWND window) {
    IDirectDrawClipper *clipper = NULL;
    if (!window || !IsWindow(window) || FAILED(DirectDrawCreateClipper(0, &clipper, NULL))) return NULL;
    if (FAILED(IDirectDrawClipper_SetHWnd(clipper, 0, window))) {
        IDirectDrawClipper_Release(clipper);
        return NULL;
    }
    return clipper;
}

static DWORD clip_data(IDirectDrawClipper *clipper, RECT *rect, DWORD size, RGNDATA *data) {
    HRESULT result = IDirectDrawClipper_GetClipList(clipper, rect, data, &size);
    if (result == DDERR_REGIONTOOSMALL) SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return SUCCEEDED(result) ? size : 0;
}

DWORD WINAPI GetDCRegionData(HDC dc, DWORD size, RGNDATA *data) {
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (!region) return 0;
    DWORD written = GetRandomRgn(dc, region, SYSRGN) == 1 ? GetRegionData(region, size, data) : 0;
    DeleteObject(region);
    return written;
}

DWORD WINAPI GetWindowRegionData(HWND window, DWORD size, RGNDATA *data) {
    IDirectDrawClipper *clipper = window_clipper(window);
    if (!clipper) return 0;
    DWORD written = clip_data(clipper, NULL, size, data);
    IDirectDrawClipper_Release(clipper);
    return written;
}

/* 查表後持有引用。通知端可以在回呼中查詢、撤銷通知或關閉同一個監視器。 */
static WindowWatch *acquire_watch(HWINWATCH id, HWINEVENTHOOK hook) {
    AcquireSRWLockShared(&watch_lock);
    WindowWatch *watch = watches;
    while (watch && (hook ? watch->hook != hook : watch->id != id)) watch = watch->next;
    if (watch) InterlockedIncrement(&watch->refs);
    ReleaseSRWLockShared(&watch_lock);
    return watch;
}

static void release_watch(WindowWatch *watch) {
    if (!InterlockedDecrement(&watch->refs)) {
        IDirectDrawClipper_Release(watch->clipper);
        HeapFree(GetProcessHeap(), 0, watch);
    }
}

static void refresh_watch(WindowWatch *watch) {
    BOOL changed = FALSE;
    WINWATCHNOTIFYPROC notify = NULL;
    LPARAM parameter = 0;
    AcquireSRWLockExclusive(&watch_lock);
    if (!watch->destroyed) {
        if (SUCCEEDED(IDirectDrawClipper_IsClipListChanged(watch->clipper, &changed)) && changed) {
            watch->dirty = TRUE;
            notify = watch->notify;
            parameter = watch->parameter;
        }
    }
    ReleaseSRWLockExclusive(&watch_lock);
    if (notify) {
        notify(watch->id, watch->window, WINWATCHNOTIFY_CHANGING, parameter);
        AcquireSRWLockShared(&watch_lock);
        BOOL current = watch->notify == notify && watch->parameter == parameter && !watch->destroyed;
        ReleaseSRWLockShared(&watch_lock);
        if (current) notify(watch->id, watch->window, WINWATCHNOTIFY_CHANGED, parameter);
    }
}

static void CALLBACK window_event(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child,
                                  DWORD thread, DWORD time) {
    (void)thread; (void)time;
    if (!window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    WindowWatch *watch = acquire_watch(NULL, hook);
    if (!watch) return;
    if (event == EVENT_OBJECT_DESTROY && watch->window == window) {
        AcquireSRWLockExclusive(&watch_lock);
        WINWATCHNOTIFYPROC notify = watch->destroyed ? NULL : watch->notify;
        LPARAM parameter = watch->parameter;
        watch->destroyed = TRUE;
        watch->dirty = TRUE;
        ReleaseSRWLockExclusive(&watch_lock);
        if (notify) notify(watch->id, window, WINWATCHNOTIFY_DESTROY, parameter);
    } else {
        /* 其他視窗的移動、遮蔽或顯示也可能改變本視窗的可見區域。 */
        refresh_watch(watch);
    }
    release_watch(watch);
}

HWINWATCH WINAPI WinWatchOpen(HWND window) {
    IDirectDrawClipper *clipper = window_clipper(window);
    if (!clipper) return NULL;
    WindowWatch *watch = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *watch);
    if (!watch) { IDirectDrawClipper_Release(clipper); return NULL; }
    watch->clipper = clipper;
    watch->window = window;
    watch->refs = 1;
    watch->dirty = TRUE;
    AcquireSRWLockExclusive(&watch_lock);
    if (!++next_watch) ++next_watch;
    HWINWATCH id = (HWINWATCH)next_watch;
    watch->id = id;
    watch->next = watches;
    watches = watch;
    ReleaseSRWLockExclusive(&watch_lock);
    return id;
}

UINT WINAPI WinWatchGetClipList(HWINWATCH id, RECT *rect, UINT size, RGNDATA *data) {
    WindowWatch *watch = acquire_watch(id, NULL);
    if (!watch) return 0;
    refresh_watch(watch);
    AcquireSRWLockExclusive(&watch_lock);
    DWORD result = watch->destroyed ? 0 : clip_data(watch->clipper, rect, size, data);
    if (result && data) watch->dirty = FALSE;
    ReleaseSRWLockExclusive(&watch_lock);
    release_watch(watch);
    return result;
}

BOOL WINAPI WinWatchDidStatusChange(HWINWATCH id) {
    WindowWatch *watch = acquire_watch(id, NULL);
    if (!watch) return FALSE;
    refresh_watch(watch);
    AcquireSRWLockShared(&watch_lock);
    BOOL dirty = watch->dirty;
    ReleaseSRWLockShared(&watch_lock);
    release_watch(watch);
    return dirty;
}

BOOL WINAPI WinWatchNotify(HWINWATCH id, WINWATCHNOTIFYPROC proc, LPARAM parameter) {
    WindowWatch *watch = acquire_watch(id, NULL);
    if (!watch) return FALSE;
    HWINEVENTHOOK next = NULL;
    if (proc) {
        /* 先保存目前的裁切區域，註冊時只通知 START。 */
        refresh_watch(watch);
        next = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE, NULL, window_event, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!next && GetLastError() == ERROR_NOT_SUPPORTED) {
            DWORD process;
            if (GetWindowThreadProcessId(watch->window, &process))
                next = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE, NULL, window_event,
                                       process, 0, WINEVENT_OUTOFCONTEXT);
        }
        if (!next) { release_watch(watch); return FALSE; }
    }
    AcquireSRWLockExclusive(&watch_lock);
    if (watch->destroyed) {
        ReleaseSRWLockExclusive(&watch_lock);
        if (next) UnhookWinEvent(next);
        release_watch(watch);
        return FALSE;
    }
    WINWATCHNOTIFYPROC previous = watch->notify;
    LPARAM old_parameter = watch->parameter;
    HWINEVENTHOOK old = watch->hook;
    watch->hook = next; watch->notify = proc; watch->parameter = parameter;
    ReleaseSRWLockExclusive(&watch_lock);
    if (old) UnhookWinEvent(old);
    if (previous) previous(id, watch->window, WINWATCHNOTIFY_STOP, old_parameter);
    AcquireSRWLockShared(&watch_lock);
    BOOL current = !watch->destroyed && watch->hook == next;
    ReleaseSRWLockShared(&watch_lock);
    if (proc && current) proc(id, watch->window, WINWATCHNOTIFY_START, parameter);
    release_watch(watch);
    return TRUE;
}

void WINAPI WinWatchClose(HWINWATCH id) {
    AcquireSRWLockExclusive(&watch_lock);
    WindowWatch **link = &watches;
    while (*link && (*link)->id != id) link = &(*link)->next;
    WindowWatch *watch = *link;
    if (!watch) { ReleaseSRWLockExclusive(&watch_lock); return; }
    *link = watch->next;
    HWINEVENTHOOK hook = watch->hook;
    WINWATCHNOTIFYPROC notify = watch->notify;
    LPARAM parameter = watch->parameter;
    watch->hook = NULL; watch->notify = NULL; watch->destroyed = TRUE;
    ReleaseSRWLockExclusive(&watch_lock);
    if (hook) UnhookWinEvent(hook);
    if (notify) notify(id, watch->window, WINWATCHNOTIFY_STOP, parameter);
    release_watch(watch);
}

#include "guest_dci_surface.inc"

BOOL WINAPI DciModuleEntry(HINSTANCE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        discard_dci_surfaces();
        /* 動態卸載時移除尚存的事件註冊。載入器鎖內不呼叫應用程式的通知程序。 */
        AcquireSRWLockExclusive(&watch_lock);
        WindowWatch *remaining = watches;
        watches = NULL;
        ReleaseSRWLockExclusive(&watch_lock);
        while (remaining) {
            WindowWatch *next = remaining->next;
            if (remaining->hook) UnhookWinEvent(remaining->hook);
            release_watch(remaining);
            remaining = next;
        }
    }
    return TRUE;
}
