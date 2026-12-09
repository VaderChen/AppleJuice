#include <oleacc.h>

typedef struct MfcDc {
    const void *vtable;
    HDC output, attributes;
    BOOL printing;
} MfcDc;

_Static_assert(sizeof(MfcDc) == 16 && offsetof(MfcDc, output) == 4, "x86 CDC");
_Static_assert(sizeof(RECT) == 16 && sizeof(SIZE) == 8, "x86 CRect / CSize");
_Static_assert(sizeof(VARIANT) == 16, "x86 MSAA VARIANT");

void __attribute__((thiscall)) MfcWindowDrawIconicPreview(MfcWindow *window, MfcDc *dc,
                                                         RECT bounds, SIZE required_size,
                                                         BOOL thumbnail, BOOL *alpha_set) {
    (void)bounds;
    (void)required_size;
    (void)thumbnail;
    (void)alpha_set;
    SendMessageW(window->handle, WM_PRINT, (WPARAM)(dc ? dc->output : NULL),
                 PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
}

static const IID accessible_id = {0x618736e0,0x3c3d,0x11cf,{0x81,0x0c,0,0xaa,0,0x38,0x9b,0x71}};

HRESULT __attribute__((thiscall)) MfcWindowEnsureStdObj(MfcWindow *window) {
    if(window->standard_accessible)
        return S_OK;
    IAccessible *created = NULL;
    const HRESULT status = CreateStdAccessibleObject(window->handle, OBJID_CLIENT,
                                                     &accessible_id, (void **)&created);
    if(FAILED(status))
        return status;
    if(!created)
        return E_NOINTERFACE;
    window->standard_accessible = created;
    return S_OK;
}

static HRESULT standard_object(MfcWindow *window, IAccessible **object) {
    // 直接呼叫 CWnd 基底方法的客體也可取得同一個標準物件。
    const HRESULT status = MfcWindowEnsureStdObj(window);
    *object = SUCCEEDED(status) ? window->standard_accessible : NULL;
    return status;
}

#define MFC_ACCESSIBLE_METHOD(name, signature, ...) \
    HRESULT __attribute__((thiscall)) MfcWindow_##name signature { \
        IAccessible *object; \
        const HRESULT status = standard_object(window, &object); \
        return SUCCEEDED(status) ? object->lpVtbl->name(object, __VA_ARGS__) : status; \
    }

MFC_ACCESSIBLE_METHOD(get_accParent, (MfcWindow *window, IDispatch **parent), parent)
MFC_ACCESSIBLE_METHOD(get_accChildCount, (MfcWindow *window, LONG *count), count)
MFC_ACCESSIBLE_METHOD(get_accChild, (MfcWindow *window, VARIANT child, IDispatch **result), child, result)
MFC_ACCESSIBLE_METHOD(get_accName, (MfcWindow *window, VARIANT child, BSTR *name), child, name)
MFC_ACCESSIBLE_METHOD(get_accValue, (MfcWindow *window, VARIANT child, BSTR *value), child, value)
MFC_ACCESSIBLE_METHOD(get_accDescription, (MfcWindow *window, VARIANT child, BSTR *description), child, description)
MFC_ACCESSIBLE_METHOD(get_accRole, (MfcWindow *window, VARIANT child, VARIANT *role), child, role)
MFC_ACCESSIBLE_METHOD(get_accState, (MfcWindow *window, VARIANT child, VARIANT *state), child, state)
MFC_ACCESSIBLE_METHOD(get_accHelp, (MfcWindow *window, VARIANT child, BSTR *help), child, help)
MFC_ACCESSIBLE_METHOD(get_accHelpTopic, (MfcWindow *window, BSTR *file, VARIANT child, LONG *topic), file, child, topic)
MFC_ACCESSIBLE_METHOD(get_accKeyboardShortcut, (MfcWindow *window, VARIANT child, BSTR *shortcut), child, shortcut)
MFC_ACCESSIBLE_METHOD(get_accFocus, (MfcWindow *window, VARIANT *focus), focus)
MFC_ACCESSIBLE_METHOD(get_accSelection, (MfcWindow *window, VARIANT *selection), selection)
MFC_ACCESSIBLE_METHOD(get_accDefaultAction, (MfcWindow *window, VARIANT child, BSTR *action), child, action)
MFC_ACCESSIBLE_METHOD(accSelect, (MfcWindow *window, LONG flags, VARIANT child), flags, child)
MFC_ACCESSIBLE_METHOD(accLocation, (MfcWindow *window, LONG *x, LONG *y, LONG *width, LONG *height, VARIANT child),
                      x, y, width, height, child)
MFC_ACCESSIBLE_METHOD(accNavigate, (MfcWindow *window, LONG direction, VARIANT start, VARIANT *target),
                      direction, start, target)
MFC_ACCESSIBLE_METHOD(accHitTest, (MfcWindow *window, LONG x, LONG y, VARIANT *child), x, y, child)
MFC_ACCESSIBLE_METHOD(accDoDefaultAction, (MfcWindow *window, VARIANT child), child)
// 此版 x86 MFC 的兩個 put_acc 序號共用相同的 put_accName 跳板。
MFC_ACCESSIBLE_METHOD(put_accName, (MfcWindow *window, VARIANT child, BSTR value), child, value)
#undef MFC_ACCESSIBLE_METHOD

// ---- CWnd 的 IAccessible／IAccessibleServer 巢狀介面與 oleacc 代理協定 ----
// IAccessibleProxy／IAccessibleServer 是 MFC 與無障礙代理物件之間的私有協定，標頭沒有提供，依公開 IDL 的槽序自行宣告。
typedef struct MfcAccessibleServer MfcAccessibleServer;
typedef struct MfcAccessibleProxy MfcAccessibleProxy;

typedef struct MfcAccessibleServerVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(MfcAccessibleServer *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(MfcAccessibleServer *);
    ULONG (STDMETHODCALLTYPE *Release)(MfcAccessibleServer *);
    HRESULT (STDMETHODCALLTYPE *SetProxy)(MfcAccessibleServer *, MfcAccessibleProxy *);
    HRESULT (STDMETHODCALLTYPE *GetHWND)(MfcAccessibleServer *, HWND *);
    HRESULT (STDMETHODCALLTYPE *GetEnumVariant)(MfcAccessibleServer *, IEnumVARIANT **);
} MfcAccessibleServerVtbl;

typedef struct MfcAccessibleProxyVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(MfcAccessibleProxy *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(MfcAccessibleProxy *);
    ULONG (STDMETHODCALLTYPE *Release)(MfcAccessibleProxy *);
    HRESULT (STDMETHODCALLTYPE *SetServer)(MfcAccessibleProxy *, IAccessible *, MfcAccessibleServer *);
} MfcAccessibleProxyVtbl;

struct MfcAccessibleServer { const MfcAccessibleServerVtbl *lpVtbl; };
struct MfcAccessibleProxy { const MfcAccessibleProxyVtbl *lpVtbl; };

_Static_assert(offsetof(MfcWindow, accessible_vtable) == 0x30 && offsetof(MfcWindow, accessible_server_vtable) == 0x34 &&
                   offsetof(MfcWindow, accessible_proxy) == 0x2c && offsetof(MfcWindow, gesture_from) == 0x3c,
               "x86 CWnd accessibility parts");

// 兩個巢狀介面的虛擬表定義在 guest_mfc140u_accessibility.inc；這裡先暫定宣告，供 CWnd 建構時掛上。
static const IAccessibleVtbl window_accessible_part_vtable;
static const MfcAccessibleServerVtbl window_accessible_server_part_vtable;

// CWnd 建構時掛上 m_xAccessible／m_xAccessibleServer，手勢起點設為「尚未開始」(-1, -1)。
static void window_init_accessible_parts(MfcWindow *window) {
    window->accessible_vtable = &window_accessible_part_vtable;
    window->accessible_server_vtable = &window_accessible_server_part_vtable;
    window->gesture_from = (POINT){-1, -1};
}

HRESULT __attribute__((thiscall)) MfcWindowSetProxy(MfcWindow *window, void *proxy);
HRESULT __attribute__((thiscall)) MfcWindowCreateAccessibleProxy(MfcWindow *window, WPARAM wparam, LPARAM lparam,
                                                                 LRESULT *result);

// 代理物件可能比視窗活得久（用戶端仍持有）：切斷它對兩個巢狀介面的弱參照，並清掉視窗這邊的代理指標。
static void window_disconnect_accessible_proxy(MfcWindow *window) {
    MfcAccessibleProxy *proxy = window->accessible_proxy;
    window->accessible_proxy = NULL;
    if (proxy)
        proxy->lpVtbl->SetServer(proxy, NULL, NULL);
}
