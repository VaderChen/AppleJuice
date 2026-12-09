#pragma once
#include "mfc140u_command_target_abi.h"
#include "mfc140u_collections_abi.h"

typedef BOOL (__attribute__((thiscall)) *MfcThreadPump)(MfcWinThread *);
typedef BOOL (__attribute__((thiscall)) *MfcThreadMessage)(MfcWinThread *, MSG *);
typedef BOOL (__attribute__((thiscall)) *MfcContinueModal)(MfcWindow *);
typedef BOOL (__attribute__((thiscall)) *MfcWindowMessage)(MfcWindow *, MSG *);
typedef void (WINAPI *MfcOleCleanup)(BOOL, BOOL);
typedef MfcWindow *(__attribute__((thiscall)) *MfcScrollBarControl)(const MfcWindow *, int);
typedef WNDPROC *(__attribute__((thiscall)) *MfcSuperProcSlot)(MfcWindow *);
typedef LRESULT (__attribute__((thiscall)) *MfcDefaultWindowProc)(MfcWindow *, UINT, WPARAM, LPARAM);
typedef BOOL (__attribute__((thiscall)) *MfcChildNotify)(MfcWindow *, UINT, WPARAM, LPARAM, LRESULT *);

typedef struct MfcException MfcException;
typedef int (__attribute__((thiscall)) *MfcThreadRoutine)(MfcWinThread *);
typedef void (__attribute__((thiscall)) *MfcThreadAction)(MfcWinThread *);
typedef MfcWindow *(__attribute__((thiscall)) *MfcGetMainWindow)(MfcWinThread *);

typedef struct MfcControlContainer MfcControlContainer;
typedef struct MfcControlSite MfcControlSite;
typedef struct MfcMenu MfcMenu;
// _AFX_OCC_DIALOG_INFO：COccManager 拆出 OLE 控制項後的新範本與項目清單。
typedef struct MfcOccDialogInfo {
    DLGTEMPLATE *new_template;
    void **ole_items;
    unsigned count;
    void *item_info;
} MfcOccDialogInfo;
typedef struct MfcMenuVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcMenu *);
    MfcMenu *(__attribute__((thiscall)) *destroy)(MfcMenu *, UINT);
    void *object_slots[3];
    void (__attribute__((thiscall)) *draw_item)(MfcMenu *, DRAWITEMSTRUCT *);
    void (__attribute__((thiscall)) *measure_item)(MfcMenu *, MEASUREITEMSTRUCT *);
} MfcMenuVtable;
struct MfcMenu { const MfcMenuVtable *vtable; HMENU handle; };
typedef void (__attribute__((thiscall)) *MfcWindowAction)(MfcWindow *);
typedef BOOL (__attribute__((thiscall)) *MfcWindowCreateExMethod)(MfcWindow *, DWORD, LPCWSTR, LPCWSTR, DWORD,
                                                                 int, int, int, int, HWND, HMENU, void *);

typedef struct MfcControlContainerVtable {
    void *command_target[22];
    void (__attribute__((thiscall)) *broadcast_ambient_change)(MfcControlContainer *, DISPID);
    MfcControlSite *(__attribute__((thiscall)) *find_item)(MfcControlContainer *, UINT);
    BOOL (__attribute__((thiscall)) *get_ambient_property)(MfcControlContainer *, MfcControlSite *, DISPID, VARIANT *);
    void (__attribute__((thiscall)) *scroll_children)(MfcControlContainer *, int, int);
    void (__attribute__((thiscall)) *on_ui_activate)(MfcControlContainer *, MfcControlSite *);
    void (__attribute__((thiscall)) *on_ui_deactivate)(MfcControlContainer *, MfcControlSite *);
    void (__attribute__((thiscall)) *check_dialog_button)(MfcControlContainer *, int, UINT);
    void (__attribute__((thiscall)) *check_radio_button)(MfcControlContainer *, int, int, int);
    void (__attribute__((thiscall)) *get_dialog_item_handle)(MfcControlContainer *, int, HWND *);
    MfcWindow *(__attribute__((thiscall)) *get_dialog_item)(MfcControlContainer *, int);
    UINT (__attribute__((thiscall)) *get_dialog_item_int)(MfcControlContainer *, int, BOOL *, BOOL);
    int (__attribute__((thiscall)) *get_dialog_item_text)(MfcControlContainer *, int, LPWSTR, int);
    LRESULT (__attribute__((thiscall)) *send_dialog_item_message)(MfcControlContainer *, int, UINT, WPARAM, LPARAM);
    void (__attribute__((thiscall)) *set_dialog_item_int)(MfcControlContainer *, int, UINT, BOOL);
    void (__attribute__((thiscall)) *set_dialog_item_text)(MfcControlContainer *, int, LPCWSTR);
    UINT (__attribute__((thiscall)) *is_dialog_button_checked)(MfcControlContainer *, int);
    BOOL (__attribute__((thiscall)) *handle_set_focus)(MfcControlContainer *);
    BOOL (__attribute__((thiscall)) *handle_windowless_message)(MfcControlContainer *, UINT, WPARAM, LPARAM, LRESULT *);
    BOOL (__attribute__((thiscall)) *on_paint)(MfcControlContainer *, void *);
} MfcControlContainerVtable;

typedef struct MfcControlSiteVtable {
    void *before_destroy_control[24];
    BOOL (__attribute__((thiscall)) *destroy_control)(MfcControlSite *);
    void *before_style[7];
    DWORD (__attribute__((thiscall)) *get_style)(MfcControlSite *);
    DWORD (__attribute__((thiscall)) *get_ex_style)(MfcControlSite *);
    BOOL (__attribute__((thiscall)) *modify_style)(MfcControlSite *, DWORD, DWORD, UINT);
    BOOL (__attribute__((thiscall)) *modify_ex_style)(MfcControlSite *, DWORD, DWORD, UINT);
    void (__attribute__((thiscall)) *set_window_text)(MfcControlSite *, LPCWSTR);
    void (__attribute__((thiscall)) *get_window_text)(MfcControlSite *, void *);
    int (__attribute__((thiscall)) *get_id)(MfcControlSite *);
    int (__attribute__((thiscall)) *set_id)(MfcControlSite *, int);
    void (__attribute__((thiscall)) *move)(MfcControlSite *, int, int, int, int);
    BOOL (__attribute__((thiscall)) *set_position)(MfcControlSite *, const MfcWindow *, int, int, int, int, UINT);
    BOOL (__attribute__((thiscall)) *show)(MfcControlSite *, int);
    BOOL (__attribute__((thiscall)) *is_enabled)(MfcControlSite *);
    BOOL (__attribute__((thiscall)) *enable)(MfcControlSite *, BOOL);
    MfcWindow *(__attribute__((thiscall)) *set_focus_message)(MfcControlSite *, MSG *);
    MfcWindow *(__attribute__((thiscall)) *set_focus)(MfcControlSite *);
} MfcControlSiteVtable;

// COleControlContainer 的前段：m_pWnd、m_siteMap（CMapPtrToPtr，28 位元組）與無視窗控制項計數。
struct MfcControlContainer {
    const MfcControlContainerVtable *vtable;
    uint8_t command_target[28];
    MfcWindow *window;
    uint8_t site_map[28];
    uint8_t sites_or_windows[28];
    COLORREF back_color, fore_color;
    void *font;
    MfcControlSite *ui_active_site, *capture_site, *focus_site;
    int windowless_controls;
    void *frame_interfaces[2];
};
struct MfcControlSite { const MfcControlSiteVtable *vtable; };
// COleControlSite 的連結欄位：m_pWndCtrl（+0x28）與 m_pObject（+0x50，GetControlUnknown）。
typedef struct MfcControlSiteLinks {
    const MfcControlSiteVtable *vtable;
    uint8_t before_window[36];
    MfcWindow *window;
    uint8_t before_object[36];
    struct IUnknown *object;
} MfcControlSiteLinks;
_Static_assert(offsetof(MfcControlSiteLinks, window) == 40 && offsetof(MfcControlSiteLinks, object) == 80,
               "MFC COleControlSite window and object links");

// COccManager（afxOccManager）：OLE 控制項事件、對話方塊範本拆分與控制項建立的轉送點。
typedef struct MfcOccManager MfcOccManager;
typedef struct MfcOccManagerVtable {
    void *destroy;
    BOOL (__attribute__((thiscall)) *on_event)(MfcOccManager *, void *, UINT, void *, MfcCommandHandlerInfo *);
    void *create_container_site[3];
    const DLGTEMPLATE *(__attribute__((thiscall)) *pre_create_dialog)(MfcOccManager *, MfcOccDialogInfo *, const DLGTEMPLATE *);
    void (__attribute__((thiscall)) *post_create_dialog)(MfcOccManager *, MfcOccDialogInfo *);
    void *split_dialog_template;
    BOOL (__attribute__((thiscall)) *create_dialog_controls_data)(MfcOccManager *, MfcWindow *, void *, MfcOccDialogInfo *);
    BOOL (__attribute__((thiscall)) *create_dialog_controls)(MfcOccManager *, MfcWindow *, LPCWSTR, MfcOccDialogInfo *);
    BOOL (__attribute__((thiscall)) *is_dialog_message)(MfcOccManager *, MfcWindow *, MSG *);
} MfcOccManagerVtable;
struct MfcOccManager { const MfcOccManagerVtable *vtable; };
_Static_assert(offsetof(MfcOccManagerVtable, on_event) == 4 && offsetof(MfcOccManagerVtable, is_dialog_message) == 40 &&
               offsetof(MfcOccManagerVtable, pre_create_dialog) == 20 && offsetof(MfcOccManagerVtable, post_create_dialog) == 24 &&
               offsetof(MfcOccManagerVtable, create_dialog_controls_data) == 32 &&
               offsetof(MfcOccManagerVtable, create_dialog_controls) == 36,
               "MFC COccManager dialog slots");

typedef struct MfcWinThreadVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcWinThread *);
    MfcWinThread *(__attribute__((thiscall)) *destroy)(MfcWinThread *, UINT);
    MFC_COMMAND_TARGET_OBJECT_SLOTS;
    MfcFinalRelease on_final_release;
    MFC_COMMAND_TARGET_COM_SLOTS;
    MfcThreadRoutine init_instance;
    MfcThreadRoutine run;
    MfcThreadMessage pre_translate;
    MfcThreadPump pump;
    BOOL (__attribute__((thiscall)) *on_idle)(MfcWinThread *, LONG);
    MfcThreadMessage is_idle;
    MfcThreadRoutine exit_instance;
    LRESULT (__attribute__((thiscall)) *process_exception)(MfcWinThread *, MfcException *, const MSG *);
    BOOL (__attribute__((thiscall)) *message_filter)(MfcWinThread *, int, MSG *);
    MfcGetMainWindow get_main_window;
    MfcThreadAction delete_thread;
} MfcWinThreadVtable;

struct MfcWinThread {
    const MfcWinThreadVtable *vtable;
    LONG refs;
    uint8_t automation[20];
    MfcModuleState *module;
    MfcWindow *main_window, *active_window;
    BOOL auto_delete;
    HANDLE thread;
    DWORD id;
    void *worker_argument, *worker;
    MfcOleCleanup ole_cleanup;
    void *message_filter;
};

struct tagTOOLINFOW;

typedef struct MfcWindowVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcWindow *);
    MfcWindow *(__attribute__((thiscall)) *destroy)(MfcWindow *, UINT);
    MFC_COMMAND_TARGET_OBJECT_SLOTS;
    MfcFinalRelease on_final_release;
    MFC_COMMAND_TARGET_COM_SLOTS;
    MfcWindowAction pre_subclass;
    BOOL (__attribute__((thiscall)) *create)(MfcWindow *, LPCWSTR, LPCWSTR, DWORD, const RECT *,
                                            MfcWindow *, UINT, void *);
    BOOL (__attribute__((thiscall)) *create_rect)(MfcWindow *, DWORD, LPCWSTR, LPCWSTR, DWORD,
                                                 const RECT *, MfcWindow *, UINT, void *);
    MfcWindowCreateExMethod create_ex;
    BOOL (__attribute__((thiscall)) *destroy_window)(MfcWindow *);
    BOOL (__attribute__((thiscall)) *pre_create)(MfcWindow *, CREATESTRUCTW *);
    void (__attribute__((thiscall)) *calc_window_rect)(MfcWindow *, RECT *, UINT);
    MfcMenu *(__attribute__((thiscall)) *get_menu)(const MfcWindow *);
    BOOL (__attribute__((thiscall)) *set_menu)(MfcWindow *, const MfcMenu *);
    int (__attribute__((thiscall)) *tool_hit_test)(const MfcWindow *, POINT, struct tagTOOLINFOW *);
    MfcScrollBarControl get_scrollbar_control;
    void *help_slots[3];
    MfcContinueModal continue_modal;
    void (__attribute__((thiscall)) *end_modal_loop)(MfcWindow *, int);
    void *draw_iconic_preview;
    HRESULT (__attribute__((thiscall)) *ensure_standard_object)(MfcWindow *);
    // IAccessible 的 21 個方法依 MSAA 介面順序；put_accValue 與 put_accName 共用同一個實作。
    HRESULT (__attribute__((thiscall)) *get_acc_parent)(MfcWindow *, IDispatch **);
    HRESULT (__attribute__((thiscall)) *get_acc_child_count)(MfcWindow *, LONG *);
    HRESULT (__attribute__((thiscall)) *get_acc_child)(MfcWindow *, VARIANT, IDispatch **);
    HRESULT (__attribute__((thiscall)) *get_acc_name)(MfcWindow *, VARIANT, BSTR *);
    HRESULT (__attribute__((thiscall)) *get_acc_value)(MfcWindow *, VARIANT, BSTR *);
    HRESULT (__attribute__((thiscall)) *get_acc_description)(MfcWindow *, VARIANT, BSTR *);
    HRESULT (__attribute__((thiscall)) *get_acc_role)(MfcWindow *, VARIANT, VARIANT *);
    HRESULT (__attribute__((thiscall)) *get_acc_state)(MfcWindow *, VARIANT, VARIANT *);
    HRESULT (__attribute__((thiscall)) *get_acc_help)(MfcWindow *, VARIANT, BSTR *);
    HRESULT (__attribute__((thiscall)) *get_acc_help_topic)(MfcWindow *, BSTR *, VARIANT, LONG *);
    HRESULT (__attribute__((thiscall)) *get_acc_keyboard_shortcut)(MfcWindow *, VARIANT, BSTR *);
    HRESULT (__attribute__((thiscall)) *get_acc_focus)(MfcWindow *, VARIANT *);
    HRESULT (__attribute__((thiscall)) *get_acc_selection)(MfcWindow *, VARIANT *);
    HRESULT (__attribute__((thiscall)) *get_acc_default_action)(MfcWindow *, VARIANT, BSTR *);
    HRESULT (__attribute__((thiscall)) *acc_select)(MfcWindow *, LONG, VARIANT);
    HRESULT (__attribute__((thiscall)) *acc_location)(MfcWindow *, LONG *, LONG *, LONG *, LONG *, VARIANT);
    HRESULT (__attribute__((thiscall)) *acc_navigate)(MfcWindow *, LONG, VARIANT, VARIANT *);
    HRESULT (__attribute__((thiscall)) *acc_hit_test)(MfcWindow *, LONG, LONG, VARIANT *);
    HRESULT (__attribute__((thiscall)) *acc_do_default_action)(MfcWindow *, VARIANT);
    HRESULT (__attribute__((thiscall)) *put_acc_name)(MfcWindow *, VARIANT, BSTR);
    HRESULT (__attribute__((thiscall)) *put_acc_value)(MfcWindow *, VARIANT, BSTR);
    HRESULT (__attribute__((thiscall)) *set_proxy)(MfcWindow *, void *);
    HRESULT (__attribute__((thiscall)) *create_accessible_proxy)(MfcWindow *, WPARAM, LPARAM, LRESULT *);
    BOOL (__attribute__((thiscall)) *on_command)(MfcWindow *, WPARAM, LPARAM);
    BOOL (__attribute__((thiscall)) *on_notify)(MfcWindow *, WPARAM, LPARAM, LRESULT *);
    MfcSuperProcSlot super_proc_slot;
    void (__attribute__((thiscall)) *do_data_exchange)(MfcWindow *, void *);
    void (__attribute__((thiscall)) *begin_modal_state)(MfcWindow *);
    void (__attribute__((thiscall)) *end_modal_state)(MfcWindow *);
    MfcWindowMessage pre_translate;
    BOOL (__attribute__((thiscall)) *on_ambient_property)(MfcWindow *, MfcControlSite *, DISPID, VARIANT *);
    MfcDefaultWindowProc window_proc;
    BOOL (__attribute__((thiscall)) *window_message)(MfcWindow *, UINT, WPARAM, LPARAM, LRESULT *);
    MfcDefaultWindowProc default_proc;
    MfcWindowAction post_nc_destroy;
    MfcChildNotify child_notify;
    BOOL (__attribute__((thiscall)) *on_touch_inputs)(MfcWindow *, UINT, TOUCHINPUT *);
    BOOL (__attribute__((thiscall)) *on_touch_input)(MfcWindow *, POINT, int, int, TOUCHINPUT *);
    DWORD (__attribute__((thiscall)) *get_gesture_status)(MfcWindow *, POINT);
    BOOL (__attribute__((thiscall)) *on_gesture_zoom)(MfcWindow *, POINT, long);
    BOOL (__attribute__((thiscall)) *on_gesture_pan)(MfcWindow *, POINT, POINT);
    BOOL (__attribute__((thiscall)) *on_gesture_rotate)(MfcWindow *, POINT, double);
    BOOL (__attribute__((thiscall)) *on_gesture_two_finger_tap)(MfcWindow *, POINT);
    BOOL (__attribute__((thiscall)) *on_gesture_press_and_tap)(MfcWindow *, POINT, long);
    void (__attribute__((thiscall)) *resize_dynamic_layout)(MfcWindow *);
    BOOL (__attribute__((thiscall)) *check_auto_center)(MfcWindow *);
    BOOL (__attribute__((thiscall)) *is_frame)(const MfcWindow *);
    BOOL (__attribute__((thiscall)) *create_control_container)(MfcWindow *, MfcControlContainer **);
    BOOL (__attribute__((thiscall)) *create_control_site)(MfcWindow *, MfcControlContainer *, MfcControlSite **, UINT,
                                                          REFCLSID);
    BOOL (__attribute__((thiscall)) *set_occ_dialog_info)(MfcWindow *, MfcOccDialogInfo *);
    MfcOccDialogInfo *(__attribute__((thiscall)) *get_occ_dialog_info)(MfcWindow *);
} MfcWindowVtable;

struct MfcWindow {
    const MfcWindowVtable *vtable;
    LONG refs;
    uint8_t automation[20];
    MfcModuleState *module;
    HWND handle;
    uint8_t accessibility_enabled, accessibility_padding[3];
    struct IAccessible *standard_accessible;
    void *accessible_proxy;
    const void *accessible_vtable, *accessible_server_vtable;
    BOOL touch_registered;
    POINT gesture_from;
    ULONGLONG gesture_argument;
    BOOL gesture_initialized;
    GESTUREINFO *gesture_info;
    void *dynamic_layout;
    HWND owner;
    UINT flags;
    WNDPROC super;
    int modal_result;
    void *drop_target;
    MfcControlContainer *control_container;
    MfcControlSite *control_site;
    void *mfc_control_container;
    void *render_target;
};

// COleFrameHook：就地編輯伺服器掛在框架上的通知鉤（CCmdTarget 之後的第 22～33 槽），m_pFrameWnd 在 +0x20。
typedef struct MfcOleFrameHook MfcOleFrameHook;
typedef struct MfcOleFrameHookVtable {
    void *command_target_slots[22];
    void (__attribute__((thiscall)) *on_recalc_layout)(MfcOleFrameHook *);
    BOOL (__attribute__((thiscall)) *on_pre_translate_message)(MfcOleFrameHook *, MSG *);
    void (__attribute__((thiscall)) *on_activate)(MfcOleFrameHook *, BOOL);
    BOOL (__attribute__((thiscall)) *on_doc_activate)(MfcOleFrameHook *, BOOL);
    BOOL (__attribute__((thiscall)) *on_context_help)(MfcOleFrameHook *, BOOL);
    void (__attribute__((thiscall)) *enable_modeless)(MfcOleFrameHook *, BOOL);
    BOOL (__attribute__((thiscall)) *on_update_frame_title)(MfcOleFrameHook *);
    void (__attribute__((thiscall)) *on_palette_changed)(MfcOleFrameHook *, MfcWindow *);
    BOOL (__attribute__((thiscall)) *on_query_new_palette)(MfcOleFrameHook *);
    BOOL (__attribute__((thiscall)) *on_init_menu_popup)(MfcOleFrameHook *, MfcMenu *, int, BOOL);
    void (__attribute__((thiscall)) *on_init_menu)(MfcOleFrameHook *, MfcMenu *);
    BOOL (__attribute__((thiscall)) *on_menu_select)(MfcOleFrameHook *, UINT, UINT, HMENU);
} MfcOleFrameHookVtable;
struct MfcOleFrameHook {
    const MfcOleFrameHookVtable *vtable;
    uint8_t command_target[28];
    struct MfcFrameWindow *frame;
};

typedef struct MfcView MfcView;
typedef struct MfcDocument MfcDocument;
typedef struct MfcCreateContext MfcCreateContext;
typedef struct MfcPrintPreviewState MfcPrintPreviewState;

// CFrameWnd（x86 MFC 14，sizeof 288）：選單、加速鍵、說明模式、控制列清單、作用中檢視與狀態列訊息。
typedef struct MfcFrameWindow {
    MfcWindow window;
    BOOL auto_menu_enable;
    int window_number;
    HMENU default_menu;
    HACCEL accelerators;
    DWORD prompt_context;
    BOOL help_mode;
    struct MfcFrameWindow *next_frame;
    RECT border;
    MfcOleFrameHook *notify_hook;
    MfcList control_bars;
    int show_delay;
    UINT help_id, tracking_id, last_message_id;
    MfcView *active_view;
    void (CALLBACK *close_proc)(struct MfcFrameWindow *);
    UINT modal_stack;
    HWND *disabled_windows;
    HMENU alt_menu;
    MfcString title;
    BOOL in_recalc_layout;
    const MfcRuntimeClass *floating_frame_class;
    DWORD menu_bar_visibility, menu_bar_state;
    HMENU menu;
    BOOL temp_show_menu, mouse_hit_menu;
    int progress_min, progress_max;
    UINT idle_flags;
} MfcFrameWindow;

typedef struct MfcFrameWindowVtable {
    MfcWindowVtable window;
    BOOL (__attribute__((thiscall)) *create_frame)(MfcFrameWindow *, LPCWSTR, LPCWSTR, DWORD, const RECT *, MfcWindow *,
                                                  LPCWSTR, DWORD, MfcCreateContext *);
    BOOL (__attribute__((thiscall)) *load_frame)(MfcFrameWindow *, UINT, DWORD, MfcWindow *, MfcCreateContext *);
    MfcDocument *(__attribute__((thiscall)) *get_active_document)(MfcFrameWindow *);
    MfcFrameWindow *(__attribute__((thiscall)) *get_active_frame)(MfcFrameWindow *);
    void (__attribute__((thiscall)) *get_message_string)(const MfcFrameWindow *, UINT, MfcString *);
    void (__attribute__((thiscall)) *recalc_layout)(MfcFrameWindow *, BOOL);
    void (__attribute__((thiscall)) *activate_frame)(MfcFrameWindow *, int);
    UINT (__attribute__((thiscall)) *get_tracking_id)(MfcFrameWindow *);
    void (__attribute__((thiscall)) *set_menu_bar_visibility)(MfcFrameWindow *, DWORD);
    DWORD (__attribute__((thiscall)) *get_menu_bar_visibility)(const MfcFrameWindow *);
    BOOL (__attribute__((thiscall)) *set_menu_bar_state)(MfcFrameWindow *, DWORD);
    DWORD (__attribute__((thiscall)) *get_menu_bar_state)(const MfcFrameWindow *);
    void (__attribute__((thiscall)) *on_set_preview_mode)(MfcFrameWindow *, BOOL, MfcPrintPreviewState *);
    MfcWindow *(__attribute__((thiscall)) *get_message_bar)(MfcFrameWindow *);
    BOOL (__attribute__((thiscall)) *negotiate_border_space)(MfcFrameWindow *, UINT, RECT *);
    BOOL (__attribute__((thiscall)) *on_create_client)(MfcFrameWindow *, CREATESTRUCTW *, MfcCreateContext *);
    void (__attribute__((thiscall)) *on_update_frame_title)(MfcFrameWindow *, BOOL);
    void (__attribute__((thiscall)) *on_update_frame_menu)(MfcFrameWindow *, HMENU);
    HACCEL (__attribute__((thiscall)) *get_default_accelerator)(MfcFrameWindow *);
    void (__attribute__((thiscall)) *delay_update_frame_menu)(MfcFrameWindow *, HMENU);
    void (__attribute__((thiscall)) *exit_help_mode)(MfcFrameWindow *);
    void (__attribute__((thiscall)) *on_show_menu_bar)(MfcFrameWindow *);
    void (__attribute__((thiscall)) *on_hide_menu_bar)(MfcFrameWindow *);
} MfcFrameWindowVtable;

// CDialog：CWnd 之後的範本來源、擁有者與 OLE 控制項對話方塊資訊。
typedef struct MfcDialog {
    MfcWindow window;
    UINT help_id;
    LPCWSTR template_name;
    HGLOBAL template_handle;
    const DLGTEMPLATE *template_data;
    void *dialog_init;
    MfcWindow *parent;
    HWND top_window;
    BOOL closed_by_end_dialog;
    MfcOccDialogInfo *occ_info;
} MfcDialog;

typedef struct MfcDialogVtable {
    MfcWindowVtable window;
    BOOL (__attribute__((thiscall)) *create_id)(MfcDialog *, UINT, MfcWindow *);
    BOOL (__attribute__((thiscall)) *create)(MfcDialog *, LPCWSTR, MfcWindow *);
    BOOL (__attribute__((thiscall)) *create_indirect_handle)(MfcDialog *, HGLOBAL, MfcWindow *);
    BOOL (__attribute__((thiscall)) *create_indirect)(MfcDialog *, const DLGTEMPLATE *, MfcWindow *, void *);
    INT_PTR (__attribute__((thiscall)) *do_modal)(MfcDialog *);
    BOOL (__attribute__((thiscall)) *on_init_dialog)(MfcDialog *);
    void (__attribute__((thiscall)) *on_set_font)(MfcDialog *, void *);
    void (__attribute__((thiscall)) *on_ok)(MfcDialog *);
    void (__attribute__((thiscall)) *on_cancel)(MfcDialog *);
    void (__attribute__((thiscall)) *pre_init_dialog)(MfcDialog *);
} MfcDialogVtable;

// CDialogTemplate：可修改字型的範本副本（GlobalAlloc 另留 64 位元組供 SetFont 擴充）。
typedef struct MfcDialogTemplate {
    HGLOBAL handle;
    DWORD size;
    BOOL system_font;
} MfcDialogTemplate;

_Static_assert(sizeof(MfcWinThread) == 68, "x86 CWinThread");
_Static_assert(offsetof(MfcWinThread, id) == 48, "MFC thread ID");
_Static_assert(offsetof(MfcWinThread, module) == 28, "MFC thread module state");
_Static_assert(offsetof(MfcWinThread, ole_cleanup) == 60, "MFC thread OLE termination");
_Static_assert(offsetof(MfcWinThreadVtable, init_instance) == 88, "MFC thread InitInstance");
_Static_assert(offsetof(MfcWinThreadVtable, interface_map) == 64, "MFC CCmdTarget interface map");
_Static_assert(offsetof(MfcWinThreadVtable, run) == 92, "MFC thread Run");
_Static_assert(offsetof(MfcWinThreadVtable, pre_translate) == 96, "MFC thread PreTranslateMessage");
_Static_assert(offsetof(MfcWinThreadVtable, pump) == 100, "MFC thread PumpMessage");
_Static_assert(offsetof(MfcWinThreadVtable, is_idle) == 108, "MFC thread IsIdleMessage");
_Static_assert(offsetof(MfcWinThreadVtable, exit_instance) == 112, "MFC thread ExitInstance");
_Static_assert(offsetof(MfcWinThreadVtable, process_exception) == 116, "MFC thread ProcessWndProcException");
_Static_assert(offsetof(MfcWinThreadVtable, message_filter) == 120, "MFC thread ProcessMessageFilter");
_Static_assert(offsetof(MfcWinThreadVtable, get_main_window) == 124, "MFC thread GetMainWnd");
_Static_assert(offsetof(MfcWinThreadVtable, delete_thread) == 128, "MFC thread Delete");
_Static_assert(sizeof(MfcWindow) == 128, "x86 CWnd");
_Static_assert(offsetof(MfcWindow, handle) == 32, "MFC window handle");
_Static_assert(offsetof(MfcWindow, standard_accessible) == 40, "MFC standard IAccessible");
_Static_assert(offsetof(MfcWindow, owner) == 92, "MFC owner window");
_Static_assert(offsetof(MfcWindow, flags) == 96, "MFC window flags");
_Static_assert(offsetof(MfcWindow, modal_result) == 104, "MFC modal result");
_Static_assert(offsetof(MfcWindow, control_container) == 112, "MFC control container");
_Static_assert(offsetof(MfcWindow, control_site) == 116, "MFC control site");
_Static_assert(offsetof(MfcWindowVtable, get_scrollbar_control) == 128, "MFC GetScrollBarCtrl");
_Static_assert(offsetof(MfcWindowVtable, destroy_window) == 104, "MFC DestroyWindow");
_Static_assert(offsetof(MfcWindowVtable, create_ex) == 100 && offsetof(MfcWindowVtable, pre_create) == 108 &&
               offsetof(MfcWindowVtable, pre_subclass) == 88 && offsetof(MfcWindowVtable, set_menu) == 120,
               "MFC window creation slots");
_Static_assert(offsetof(MfcWindowVtable, calc_window_rect) == 112, "MFC CalcWindowRect");
_Static_assert(offsetof(MfcWindowVtable, tool_hit_test) == 124, "MFC OnToolHitTest");
_Static_assert(offsetof(MfcWindowVtable, continue_modal) == 144, "MFC ContinueModal");
_Static_assert(offsetof(MfcWindowVtable, super_proc_slot) == 260, "MFC superclass window procedure slot");
_Static_assert(offsetof(MfcWindowVtable, pre_translate) == 276, "MFC window PreTranslateMessage");
_Static_assert(offsetof(MfcWindowVtable, default_proc) == 292, "MFC DefWindowProc");
_Static_assert(offsetof(MfcWindowVtable, window_proc) == 284 && offsetof(MfcWindowVtable, post_nc_destroy) == 296,
               "MFC window procedure and cleanup slots");
_Static_assert(offsetof(MfcWindowVtable, child_notify) == 300, "MFC OnChildNotify");
_Static_assert(offsetof(MfcWindowVtable, is_frame) == 344, "MFC IsFrameWnd");
_Static_assert(sizeof(MfcWindowVtable) == 364, "x86 CWnd vtable has 91 slots");
_Static_assert(offsetof(MfcWindowVtable, on_command_message) == 20 && offsetof(MfcWindowVtable, ensure_standard_object) == 156 &&
               offsetof(MfcWindowVtable, set_proxy) == 244 && offsetof(MfcWindowVtable, create_accessible_proxy) == 248 &&
               offsetof(MfcWindowVtable, on_command) == 252 && offsetof(MfcWindowVtable, on_notify) == 256 &&
               offsetof(MfcWindowVtable, do_data_exchange) == 264 && offsetof(MfcWindowVtable, on_ambient_property) == 280 &&
               offsetof(MfcWindowVtable, window_message) == 288 && offsetof(MfcWindowVtable, on_touch_inputs) == 304 &&
               offsetof(MfcWindowVtable, on_touch_input) == 308 && offsetof(MfcWindowVtable, get_gesture_status) == 312 &&
               offsetof(MfcWindowVtable, on_gesture_press_and_tap) == 332 &&
               offsetof(MfcWindowVtable, resize_dynamic_layout) == 336 && offsetof(MfcWindowVtable, check_auto_center) == 340,
               "MFC CWnd routing, touch and dialog slots");
_Static_assert(offsetof(MfcWindow, touch_registered) == 56 && offsetof(MfcWindow, gesture_from) == 60 &&
               offsetof(MfcWindow, gesture_argument) == 72 && offsetof(MfcWindow, gesture_initialized) == 80 &&
               offsetof(MfcWindow, gesture_info) == 84 && offsetof(MfcWindow, dynamic_layout) == 88 &&
               offsetof(MfcWindow, drop_target) == 108 && offsetof(MfcWindow, render_target) == 124,
               "MFC CWnd gesture, layout and drop-target fields");
_Static_assert(sizeof(MfcMenu) == 8 && sizeof(MfcMenuVtable) == 28, "x86 CMenu");
_Static_assert(offsetof(MfcControlContainer, window) == 32 && offsetof(MfcControlContainer, site_map) == 36 &&
               offsetof(MfcControlContainer, windowless_controls) == 116 && sizeof(MfcControlContainer) == 128,
               "x86 COleControlContainer");
_Static_assert(offsetof(MfcControlContainerVtable, broadcast_ambient_change) == 88 &&
               offsetof(MfcControlContainerVtable, on_ui_activate) == 104 &&
               offsetof(MfcControlContainerVtable, check_dialog_button) == 112 &&
               offsetof(MfcControlContainerVtable, get_dialog_item_text) == 132 &&
               offsetof(MfcControlContainerVtable, send_dialog_item_message) == 136 &&
               offsetof(MfcControlContainerVtable, set_dialog_item_text) == 144 &&
               offsetof(MfcControlContainerVtable, handle_set_focus) == 152 &&
               offsetof(MfcControlContainerVtable, handle_windowless_message) == 156 &&
               offsetof(MfcControlContainerVtable, on_paint) == 160, "MFC control container slots");
_Static_assert(offsetof(MfcControlSiteVtable, set_window_text) == 144 &&
               offsetof(MfcControlSiteVtable, get_window_text) == 148 &&
               offsetof(MfcControlSiteVtable, set_focus) == 184, "MFC control site text and focus slots");
_Static_assert(offsetof(MfcFrameWindow, help_mode) == 148, "MFC frame help mode");
// CWnd 含 ULONGLONG，CDialog 依 8 位元組對齊為 0xa8（m_nObjectSize 168）。
_Static_assert(sizeof(MfcDialog) == 0xa8 && offsetof(MfcDialog, help_id) == 0x80 && offsetof(MfcDialog, parent) == 0x94 &&
               offsetof(MfcDialog, occ_info) == 0xa0, "x86 CDialog");
_Static_assert(sizeof(MfcDialogVtable) == 404 && offsetof(MfcDialogVtable, do_modal) == 380 &&
               offsetof(MfcDialogVtable, on_ok) == 392 && offsetof(MfcDialogVtable, pre_init_dialog) == 400,
               "x86 CDialog vtable has 101 slots");
_Static_assert(offsetof(MfcWindowVtable, set_occ_dialog_info) == 356 && offsetof(MfcWindowVtable, get_occ_dialog_info) == 360,
               "MFC OLE control dialog information slots");
_Static_assert(sizeof(MfcDialogTemplate) == 12 && sizeof(MfcOccDialogInfo) == 16, "x86 CDialogTemplate");
_Static_assert(offsetof(MfcControlContainerVtable, find_item) == 92 &&
               offsetof(MfcControlContainerVtable, check_radio_button) == 116 &&
               offsetof(MfcControlContainerVtable, get_dialog_item_int) == 128 &&
               offsetof(MfcControlContainerVtable, set_dialog_item_int) == 140 &&
               offsetof(MfcControlContainerVtable, is_dialog_button_checked) == 148, "MFC control container dialog slots");
_Static_assert(offsetof(MfcFrameWindow, notify_hook) == 172 &&
               offsetof(MfcOleFrameHookVtable, enable_modeless) == 108, "MFC OLE frame modeless notification");
_Static_assert(offsetof(MfcOleFrameHookVtable, on_recalc_layout) == 0x58 &&
               offsetof(MfcOleFrameHookVtable, on_pre_translate_message) == 0x5c &&
               offsetof(MfcOleFrameHookVtable, on_activate) == 0x60 && offsetof(MfcOleFrameHookVtable, on_doc_activate) == 0x64 &&
               offsetof(MfcOleFrameHookVtable, on_update_frame_title) == 0x70 &&
               offsetof(MfcOleFrameHookVtable, on_init_menu_popup) == 0x7c &&
               offsetof(MfcOleFrameHookVtable, on_menu_select) == 0x84 && offsetof(MfcOleFrameHook, frame) == 0x20,
               "x86 COleFrameHook notifications");
_Static_assert(offsetof(MfcFrameWindow, tracking_id) == 212, "MFC frame tracking ID");
_Static_assert(offsetof(MfcFrameWindowVtable, get_tracking_id) == 392, "MFC GetTrackingID");
_Static_assert(sizeof(MfcFrameWindow) == 288 && offsetof(MfcFrameWindow, control_bars) == 176 &&
               offsetof(MfcFrameWindow, show_delay) == 204 && offsetof(MfcFrameWindow, active_view) == 220 &&
               offsetof(MfcFrameWindow, alt_menu) == 236 && offsetof(MfcFrameWindow, title) == 240 &&
               offsetof(MfcFrameWindow, menu_bar_visibility) == 252 && offsetof(MfcFrameWindow, menu) == 260 &&
               offsetof(MfcFrameWindow, idle_flags) == 280, "x86 CFrameWnd");
_Static_assert(sizeof(MfcFrameWindowVtable) == 114 * 4 && offsetof(MfcFrameWindowVtable, create_frame) == 91 * 4 &&
               offsetof(MfcFrameWindowVtable, on_create_client) == 106 * 4, "x86 CFrameWnd vtable");
_Static_assert(offsetof(MfcControlContainerVtable, scroll_children) == 100, "MFC ScrollChildren");
_Static_assert(offsetof(MfcControlContainerVtable, get_dialog_item_handle) == 120, "MFC GetDlgItem HWND");
_Static_assert(offsetof(MfcControlContainerVtable, get_dialog_item) == 124, "MFC GetDlgItem CWnd");
_Static_assert(offsetof(MfcControlSiteVtable, get_style) == 128, "MFC control style");
_Static_assert(offsetof(MfcControlSiteVtable, get_ex_style) == 132, "MFC control extended style");
_Static_assert(offsetof(MfcControlSiteVtable, modify_style) == 136, "MFC control ModifyStyle");
_Static_assert(offsetof(MfcControlSiteVtable, modify_ex_style) == 140, "MFC control ModifyStyleEx");
_Static_assert(offsetof(MfcControlSiteVtable, get_id) == 152, "MFC control GetDlgCtrlID");
_Static_assert(offsetof(MfcControlSiteVtable, set_id) == 156, "MFC control SetDlgCtrlID");
_Static_assert(offsetof(MfcControlSiteVtable, move) == 160, "MFC control MoveWindow");
_Static_assert(offsetof(MfcControlSiteVtable, set_position) == 164, "MFC control SetWindowPos");
_Static_assert(offsetof(MfcControlSiteVtable, show) == 168, "MFC control ShowWindow");
_Static_assert(offsetof(MfcControlSiteVtable, is_enabled) == 172, "MFC control IsWindowEnabled");
_Static_assert(offsetof(MfcControlSiteVtable, enable) == 176, "MFC control EnableWindow");

enum {
    MFC_WF_MODALLOOP = 0x0008,
    MFC_WF_CONTINUEMODAL = 0x0010,
    MFC_MLF_NOIDLEMSG = 1,
    MFC_MLF_NOKICKIDLE = 2,
    MFC_MLF_SHOWONIDLE = 4,
    MFC_WM_KICKIDLE = 0x036a,
    MFC_WM_SYSTIMER = 0x0118,
    MFC_WF_TOOLTIPS = 0x0001,
    MFC_WF_OLECTLCONTAINER = 0x0100,
};
