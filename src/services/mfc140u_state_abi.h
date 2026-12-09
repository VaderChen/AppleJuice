#pragma once
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

// ANSI 與 Unicode 共用 x86 物件配置；客體看得到的文字依各自 ABI 儲存。
#ifdef MFC_ANSI_APP
typedef CHAR MfcAppChar;
#define MFC_APP_TEXT(value) value
#define MFC_APP_VARIANT(name) name##A
#else
typedef WCHAR MfcAppChar;
#define MFC_APP_TEXT(value) L##value
#define MFC_APP_VARIANT(name) name##W
#endif

// Microsoft x86 ABI。客體的 inline 存取也使用這些欄位位移。
typedef struct MfcLibrary MfcLibrary;
typedef struct MfcWinThread MfcWinThread;
typedef struct MfcWindow MfcWindow;
typedef struct MfcModuleState {
    const void *vtable;
    MfcWinThread *application;
    HINSTANCE instance;
    HINSTANCE resource;
    const MfcAppChar *application_name;
    uint8_t dll, system, reserved_flags[2];
    uint8_t registration[28];
    volatile LONG object_count;  // AfxOleLockApp／AfxOleUnlockApp 的鎖定計數
    BOOL user_control;
    WCHAR *unregister_classes;
    WNDPROC window_procedure;
    DWORD version;
    void *tooltip_filter;
    // m_libraryList：CTypedSimpleList<CDynLinkLibrary*> 的鏈首與 m_pNextDLL 位移。
    MfcLibrary *first_library;
    int library_next_offset;
    HINSTANCE language;
    struct MfcOccManager *occ_manager;
    uint8_t module_services[52];
    void *thread_local_state;
    BOOL network_address_init, network_address_init_called;
} MfcModuleState;

// AFX_MODULE_THREAD_STATE：每個「執行緒 × 模組狀態」一份，AfxGetModuleThreadState 回傳其位址。
typedef struct MfcModuleThreadState {
    const void *vtable;
    MfcWinThread *current_thread;
    void *frame_list_head;
    int frame_list_next_offset;
    LONG temp_map_lock;
    void *handle_maps[5];
    void *new_handler;
    HWND socket_window;
    uint8_t socket_maps[84];
    MfcWindow *tool_tip;
    MfcWindow *last_hit;
    INT_PTR last_hit_id;
    struct tagTOOLINFOW *last_info;
    INT_PTR last_status_id;
    MfcWindow *last_status;
} MfcModuleThreadState;

struct MfcLibrary {
    uint8_t command_target[32];
    HINSTANCE instance, resource;
    uint8_t registration[16];
    BOOL system;
    MfcLibrary *next;
};

typedef struct MfcThreadState MfcThreadState;
typedef void *(__attribute__((thiscall)) *MfcThreadDelete)(MfcThreadState *, unsigned);
struct MfcThreadState {
    const MfcThreadDelete *vtable;
    MfcModuleState *module, *previous_module;
    void *safety_pool;
    // AFX_EXCEPTION_CONTEXT：舊式 TRY／CATCH 的例外鏈頂端（AFX_EXCEPTION_LINK）。
    struct MfcExceptionLink *exception_link_top;
    MfcWindow *creating_window;
    // m_pAlternateWndInit：Explorer 樣式檔案對話方塊的掛勾子對話方塊由 _AfxCommDlgProc 接上此物件。
    MfcWindow *alternate_window_init;
    // m_dwPropStyle／m_dwPropExStyle：屬性表單建立期間由回呼套用的樣式；m_hWndInit。
    DWORD property_style, property_ex_style;
    HWND window_init;
    HHOOK creation_hook;
    // m_hHookOldMsgFilter：AfxInitThread 裝上的 WH_MSGFILTER 掛勾。
    HHOOK message_filter_hook;
    MSG pump_message;
    POINT last_motion;
    UINT last_motion_message;
    MSG last_sent_message;
    HWND tracking_window;
    HMENU tracking_menu;
    WCHAR temp_class_name[96];
    HWND lockout_notify_window;
    BOOL in_message_filter;
    MfcWindow *routing_view;
    void *push_routing_view;
    MfcWindow *routing_frame;
    void *push_routing_frame;
    BOOL wait_for_data_source;
    MfcWindow *park;
    LONG control_refs;
    BOOL need_term;
};

typedef struct MfcStateScope {
    MfcModuleState *previous_module;
    MfcThreadState *thread;
} MfcStateScope;

_Static_assert(offsetof(MfcThreadState, creating_window) == 0x14 && offsetof(MfcThreadState, alternate_window_init) == 0x18 &&
               offsetof(MfcThreadState, property_style) == 0x1c && offsetof(MfcThreadState, creation_hook) == 0x28,
               "x86 _AFX_THREAD_STATE window creation fields");
_Static_assert(offsetof(MfcThreadState, exception_link_top) == 0x10 && offsetof(MfcThreadState, message_filter_hook) == 0x2c,
               "x86 _AFX_THREAD_STATE exception context and message filter hook");
_Static_assert(sizeof(MfcModuleState) == 156, "x86 AFX_MODULE_STATE");
_Static_assert(offsetof(MfcModuleState, instance) == 8, "MFC instance");
_Static_assert(offsetof(MfcModuleState, resource) == 12, "MFC resource");
_Static_assert(offsetof(MfcModuleState, user_control) == 56, "MFC user control");
_Static_assert(offsetof(MfcModuleState, first_library) == 76, "MFC library list");
_Static_assert(offsetof(MfcModuleState, language) == 84, "MFC language module");
_Static_assert(offsetof(MfcModuleState, occ_manager) == 88 && offsetof(MfcModuleState, thread_local_state) == 144,
               "MFC OLE control manager and module thread state");
_Static_assert(sizeof(MfcModuleThreadState) == 156 && offsetof(MfcModuleThreadState, current_thread) == 4 &&
               offsetof(MfcModuleThreadState, temp_map_lock) == 16 && offsetof(MfcModuleThreadState, tool_tip) == 132 &&
               offsetof(MfcModuleThreadState, last_info) == 144 && offsetof(MfcModuleThreadState, last_status) == 152,
               "x86 AFX_MODULE_THREAD_STATE");
_Static_assert(sizeof(MfcLibrary) == 64, "x86 CDynLinkLibrary");
_Static_assert(offsetof(MfcLibrary, resource) == 36, "MFC extension resource");
_Static_assert(offsetof(MfcLibrary, next) == 60, "MFC next extension");
_Static_assert(sizeof(MfcThreadState) == 356, "x86 _AFX_THREAD_STATE");
_Static_assert(offsetof(MfcThreadState, module) == 4, "MFC thread module");
_Static_assert(offsetof(MfcThreadState, creating_window) == 20 &&
               offsetof(MfcThreadState, creation_hook) == 40, "MFC window creation hook");
_Static_assert(offsetof(MfcThreadState, pump_message) == 48, "MFC pump message");
_Static_assert(offsetof(MfcThreadState, last_motion_message) == 84, "MFC idle state");
_Static_assert(offsetof(MfcThreadState, last_sent_message) == 88, "MFC last sent message");
_Static_assert(offsetof(MfcThreadState, tracking_window) == 116 && offsetof(MfcThreadState, tracking_menu) == 120,
               "MFC popup menu tracking");
_Static_assert(offsetof(MfcThreadState, lockout_notify_window) == 316, "MFC notification lockout");
_Static_assert(offsetof(MfcThreadState, routing_view) == 324, "MFC message routing view");
_Static_assert(offsetof(MfcThreadState, in_message_filter) == 320, "MFC modal message filter guard");
_Static_assert(offsetof(MfcThreadState, routing_frame) == 332 && offsetof(MfcThreadState, push_routing_frame) == 336 &&
               offsetof(MfcThreadState, park) == 344, "MFC message routing frame");
_Static_assert(sizeof(MfcStateScope) == 8, "x86 AFX_MAINTAIN_STATE2");
