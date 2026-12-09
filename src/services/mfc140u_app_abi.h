#pragma once
#include "mfc140u_window_abi.h"
#include "mfc140u_string_abi.h"
#include "mfc140u_collections_abi.h"

typedef struct MfcWinApp MfcWinApp;
typedef struct MfcDocument MfcDocument;
typedef struct MfcDocTemplate MfcDocTemplate;
typedef struct MfcDocManager MfcDocManager;
typedef struct MfcCommandLineInfo MfcCommandLineInfo;
typedef struct MfcRecentFiles MfcRecentFiles;
typedef struct MfcCommandUi MfcCommandUi;
typedef struct MfcCommandLineVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcCommandLineInfo *);
    MfcCommandLineInfo *(__attribute__((thiscall)) *destroy)(MfcCommandLineInfo *, UINT);
    void (__attribute__((thiscall)) *serialize)(MfcCommandLineInfo *, void *);
    void (__attribute__((thiscall)) *assert_valid)(const MfcCommandLineInfo *);
    void (__attribute__((thiscall)) *dump)(const MfcCommandLineInfo *, void *);
    void (__attribute__((thiscall)) *parse_ansi)(MfcCommandLineInfo *, LPCSTR, BOOL, BOOL);
    void (__attribute__((thiscall)) *parse_wide)(MfcCommandLineInfo *, LPCWSTR, BOOL, BOOL);
} MfcCommandLineVtable;

struct MfcCommandLineInfo {
    const MfcCommandLineVtable *vtable;
    BOOL show_splash, run_embedded, run_automated, register_per_user;
    int command;
    MfcString file_name, printer_name, driver_name, port_name, restart_identifier;
};

typedef struct MfcObjectListNode {
    struct MfcObjectListNode *next, *previous;
    void *value;
} MfcObjectListNode;

typedef struct MfcMessageMapEntry {
    UINT message, code, first_id, last_id, signature;
    const void *method;
} MfcMessageMapEntry;

struct MfcMessageMap {
    const MfcMessageMap * (WINAPI *base)(void);
    const MfcMessageMapEntry *entries;
};

#define MFC_THISCALL __attribute__((thiscall))

// CCreateContext：建立框架／檢視時傳遞的文件、範本與檢視類別。
struct MfcCreateContext {
    const MfcRuntimeClass *new_view_class;
    MfcDocument *current_document;
    MfcDocTemplate *new_doc_template;
    MfcView *last_view;
    MfcFrameWindow *current_frame;
};

typedef struct MfcDocManagerVtable {
    const MfcRuntimeClass *(MFC_THISCALL *runtime_class)(const MfcDocManager *);
    MfcDocManager *(MFC_THISCALL *destroy)(MfcDocManager *, UINT);
    void *object_slots[3];
    void (MFC_THISCALL *add_template)(MfcDocManager *, MfcDocTemplate *);
    void *(MFC_THISCALL *first_template)(const MfcDocManager *);
    MfcDocTemplate *(MFC_THISCALL *next_template)(const MfcDocManager *, void **);
    void (MFC_THISCALL *register_shell_file_types)(MfcDocManager *, BOOL);
    MfcDocument *(MFC_THISCALL *open_with_mru)(MfcDocManager *, LPCWSTR, BOOL);
    MfcDocument *(MFC_THISCALL *open)(MfcDocManager *, LPCWSTR);
    BOOL (MFC_THISCALL *save_all)(MfcDocManager *);
    void (MFC_THISCALL *close_all)(MfcDocManager *, BOOL);
    int (MFC_THISCALL *count_open)(MfcDocManager *);
    MfcDocTemplate *(MFC_THISCALL *best_template)(MfcDocManager *, LPCWSTR);
    BOOL (MFC_THISCALL *prompt_file_name)(MfcDocManager *, MfcString *, UINT, DWORD, BOOL, MfcDocTemplate *);
    BOOL (MFC_THISCALL *on_dde)(MfcDocManager *, LPWSTR);
    void (MFC_THISCALL *file_new)(MfcDocManager *);
    void (MFC_THISCALL *file_open)(MfcDocManager *);
} MfcDocManagerVtable;

// CDocManager：只有範本清單（CPtrList）；舊欄位名稱 first_template 對應清單開頭節點。
struct MfcDocManager {
    const MfcDocManagerVtable *vtable;
    union {
        MfcList templates;
        struct {
            const void *list_vtable;
            MfcObjectListNode *first_template;
        };
    };
};

typedef struct MfcDocTemplateVtable {
    const MfcRuntimeClass *(MFC_THISCALL *runtime_class)(const MfcDocTemplate *);
    MfcDocTemplate *(MFC_THISCALL *destroy)(MfcDocTemplate *, UINT);
    void *object_slots[3];
    BOOL (MFC_THISCALL *on_command)(MfcDocTemplate *, UINT, int, void *, void *);
    MfcFinalRelease on_final_release;
    MFC_COMMAND_TARGET_COM_SLOTS;
    void (MFC_THISCALL *load_template)(MfcDocTemplate *);
    void *(MFC_THISCALL *first_document)(const MfcDocTemplate *);
    MfcDocument *(MFC_THISCALL *next_document)(const MfcDocTemplate *, void **);
    void (MFC_THISCALL *add_document)(MfcDocTemplate *, MfcDocument *);
    void (MFC_THISCALL *remove_document)(MfcDocTemplate *, MfcDocument *);
    BOOL (MFC_THISCALL *get_doc_string)(const MfcDocTemplate *, MfcString *, int);
    int (MFC_THISCALL *match_doc_type)(MfcDocTemplate *, LPCWSTR, MfcDocument **);
    MfcDocument *(MFC_THISCALL *create_new_document)(MfcDocTemplate *);
    MfcFrameWindow *(MFC_THISCALL *create_new_frame)(MfcDocTemplate *, MfcDocument *, MfcFrameWindow *);
    void (MFC_THISCALL *initial_update_frame)(MfcDocTemplate *, MfcFrameWindow *, MfcDocument *, BOOL);
    BOOL (MFC_THISCALL *save_all_modified)(MfcDocTemplate *);
    void (MFC_THISCALL *close_all_documents)(MfcDocTemplate *, BOOL);
    MfcDocument *(MFC_THISCALL *open_document_file_mru)(MfcDocTemplate *, LPCWSTR, BOOL, BOOL);
    MfcDocument *(MFC_THISCALL *open_document_file)(MfcDocTemplate *, LPCWSTR, BOOL);
    void (MFC_THISCALL *set_default_title)(MfcDocTemplate *, MfcDocument *);
    void (MFC_THISCALL *on_idle)(MfcDocTemplate *);
} MfcDocTemplateVtable;

// CDocTemplate（136）、CSingleDocTemplate（140）、CMultiDocTemplate（176）。
struct MfcDocTemplate {
    union {
        const MfcDocTemplateVtable *vtable;
        MfcCommandTarget target;
    };
    BOOL auto_delete;
    void *attached_factory;
    MfcString class_id;
    GUID clsid;
    // 容器就地編輯、伺服器開啟內嵌、伺服器就地編輯三組選單與快速鍵（各自成對）。
    HMENU in_place_menu;
    HACCEL in_place_accelerators;
    HMENU embedding_menu;
    HACCEL embedding_accelerators;
    HMENU in_place_server_menu;
    HACCEL in_place_server_accelerators;
    UINT resource_id, server_resource_id, embedding_resource_id, container_resource_id, preview_resource_id;
    const MfcRuntimeClass *document_class, *frame_class, *view_class;
    const MfcRuntimeClass *ole_frame_class, *ole_view_class, *preview_frame_class, *preview_view_class;
    MfcString doc_strings;
};

typedef struct MfcSingleDocTemplate {
    MfcDocTemplate base;
    MfcDocument *only_document;
} MfcSingleDocTemplate;

typedef struct MfcMultiDocTemplate {
    MfcDocTemplate base;
    HMENU shared_menu;
    HACCEL accelerators;
    MfcList documents;
    UINT untitled_count;
} MfcMultiDocTemplate;

typedef struct MfcDocumentVtable {
    const MfcRuntimeClass *(MFC_THISCALL *runtime_class)(const MfcDocument *);
    MfcDocument *(MFC_THISCALL *destroy)(MfcDocument *, UINT);
    void *object_slots[3];
    MfcCommandMessage on_command_message;
    MfcFinalRelease on_final_release;
    MFC_COMMAND_TARGET_COM_SLOTS;
    void *(MFC_THISCALL *get_adapter)(MfcDocument *);
    void (MFC_THISCALL *set_title)(MfcDocument *, LPCWSTR);
    void (MFC_THISCALL *set_path_name)(MfcDocument *, LPCWSTR, BOOL);
    void (MFC_THISCALL *clear_path_name)(MfcDocument *);
    BOOL (MFC_THISCALL *is_modified)(MfcDocument *);
    void (MFC_THISCALL *set_modified_flag)(MfcDocument *, BOOL);
    void *(MFC_THISCALL *first_view)(const MfcDocument *);
    MfcView *(MFC_THISCALL *next_view)(const MfcDocument *, void **);
    void (MFC_THISCALL *on_changed_view_list)(MfcDocument *);
    void (MFC_THISCALL *delete_contents)(MfcDocument *);
    BOOL (MFC_THISCALL *on_new_document)(MfcDocument *);
    BOOL (MFC_THISCALL *on_open_document)(MfcDocument *, LPCWSTR);
    BOOL (MFC_THISCALL *on_save_document)(MfcDocument *, LPCWSTR);
    void (MFC_THISCALL *close)(MfcDocument *);
    void (MFC_THISCALL *report_save_load_exception)(MfcDocument *, LPCWSTR, void *, BOOL, UINT);
    void *(MFC_THISCALL *get_file)(MfcDocument *, LPCWSTR, UINT, void *);
    void (MFC_THISCALL *release_file)(MfcDocument *, void *, BOOL);
    void (MFC_THISCALL *on_before_rich_preview_font_changed)(MfcDocument *);
    void (MFC_THISCALL *on_rich_preview_font_changed)(MfcDocument *);
    void (MFC_THISCALL *on_rich_preview_text_color_changed)(MfcDocument *);
    void (MFC_THISCALL *on_rich_preview_back_color_changed)(MfcDocument *);
    void (MFC_THISCALL *on_rich_preview_site_changed)(MfcDocument *);
    void (MFC_THISCALL *on_rich_preview_unload)(MfcDocument *);
    HRESULT (MFC_THISCALL *load_document_from_stream)(MfcDocument *, IStream *, DWORD);
    BOOL (MFC_THISCALL *get_thumbnail)(MfcDocument *, UINT, HBITMAP *, DWORD *);
    void (MFC_THISCALL *initialize_search_content)(MfcDocument *);
    void (MFC_THISCALL *clear_chunk_list)(MfcDocument *);
    BOOL (MFC_THISCALL *set_chunk_value)(MfcDocument *, void *);
    void (MFC_THISCALL *begin_read_chunks)(MfcDocument *);
    BOOL (MFC_THISCALL *read_next_chunk_value)(MfcDocument *, void **);
    void (MFC_THISCALL *remove_chunk)(MfcDocument *, const GUID *, DWORD);
    void *(MFC_THISCALL *find_chunk)(MfcDocument *, const GUID *, DWORD);
    void (MFC_THISCALL *on_document_event)(MfcDocument *, int);
    BOOL (MFC_THISCALL *can_close_frame)(MfcDocument *, MfcFrameWindow *);
    BOOL (MFC_THISCALL *save_modified)(MfcDocument *);
    void (MFC_THISCALL *pre_close_frame)(MfcDocument *, MfcFrameWindow *);
    BOOL (MFC_THISCALL *do_save)(MfcDocument *, LPCWSTR, BOOL);
    BOOL (MFC_THISCALL *do_file_save)(MfcDocument *);
    void (MFC_THISCALL *update_frame_counts)(MfcDocument *);
    HMENU (MFC_THISCALL *get_default_menu)(MfcDocument *);
    HACCEL (MFC_THISCALL *get_default_accelerator)(MfcDocument *);
    void (MFC_THISCALL *on_idle)(MfcDocument *);
    HRESULT (MFC_THISCALL *on_load_document_from_stream)(MfcDocument *, IStream *, DWORD);
    HRESULT (MFC_THISCALL *on_preview_handler_query_focus)(MfcDocument *, HWND *);
    HRESULT (MFC_THISCALL *on_preview_handler_translate_accelerator)(MfcDocument *, MSG *);
    BOOL (MFC_THISCALL *on_create_preview_frame)(MfcDocument *);
    void (MFC_THISCALL *on_unload_handler)(MfcDocument *);
    void (MFC_THISCALL *on_draw_thumbnail)(MfcDocument *, void *, RECT *);
} MfcDocumentVtable;

// CDocument（x86 MFC 14，sizeof 216），之後是五個巢狀 COM 介面（預覽處理常式與搜尋）。
struct MfcDocument {
    union {
        const MfcDocumentVtable *vtable;
        MfcCommandTarget target;
    };
    MfcString title, path_name;
    MfcDocTemplate *doc_template;
    MfcList views;
    BOOL modified, final_release, ole_locked;
    HWND host_window;
    RECT host_rect;
    IStream *stream;
    DWORD stream_mode;
    MfcFrameWindow *preview_frame;
    IUnknown *site;
    MfcList chunks;
    void *read_chunk;
    void *document_adapter;
    BOOL auto_delete, embedded, thumbnail_mode, preview_handler_mode, search_mode;
    COLORREF preview_back_color, preview_text_color;
    struct { const void *vtable; HGDIOBJ handle; } preview_font;
    const void *initialize_with_stream, *preview_handler, *preview_visuals, *object_with_site, *ole_window;
    IUnknown *preview_site;
};

typedef struct MfcViewVtable {
    MfcWindowVtable window;
    BOOL (MFC_THISCALL *is_selected)(const MfcView *, const void *);
    BOOL (MFC_THISCALL *on_scroll)(MfcView *, UINT, UINT, BOOL);
    BOOL (MFC_THISCALL *on_scroll_by)(MfcView *, SIZE, BOOL);
    DWORD (MFC_THISCALL *on_drag_enter)(MfcView *, void *, DWORD, POINT);
    DWORD (MFC_THISCALL *on_drag_over)(MfcView *, void *, DWORD, POINT);
    void (MFC_THISCALL *on_drag_leave)(MfcView *);
    BOOL (MFC_THISCALL *on_drop)(MfcView *, void *, DWORD, POINT);
    DWORD (MFC_THISCALL *on_drop_ex)(MfcView *, void *, DWORD, DWORD, POINT);
    DWORD (MFC_THISCALL *on_drag_scroll)(MfcView *, DWORD, POINT);
    void (MFC_THISCALL *on_prepare_dc)(MfcView *, void *, void *);
    void (MFC_THISCALL *on_initial_update)(MfcView *);
    void (MFC_THISCALL *on_activate_view)(MfcView *, BOOL, MfcView *, MfcView *);
    void (MFC_THISCALL *on_activate_frame)(MfcView *, UINT, MfcFrameWindow *);
    void (MFC_THISCALL *on_update)(MfcView *, MfcView *, LPARAM, void *);
    void (MFC_THISCALL *on_draw)(MfcView *, void *);
    BOOL (MFC_THISCALL *on_prepare_printing)(MfcView *, void *);
    void (MFC_THISCALL *on_begin_printing)(MfcView *, void *, void *);
    void (MFC_THISCALL *on_print)(MfcView *, void *, void *);
    void (MFC_THISCALL *on_end_printing)(MfcView *, void *, void *);
    void (MFC_THISCALL *on_end_print_preview)(MfcView *, void *, void *, POINT, void *);
} MfcViewVtable;

struct MfcView {
    MfcWindow window;
    MfcDocument *document;
    BOOL initial_redraw;
};

typedef struct MfcScrollViewVtable {
    MfcViewVtable view;
    SIZE *(MFC_THISCALL *get_wheel_scroll_distance)(MfcView *, SIZE *, SIZE, BOOL, BOOL);
} MfcScrollViewVtable;

// CScrollView（184）：映射模式、邏輯／裝置大小與置中狀態。
typedef struct MfcScrollView {
    MfcView view;
    void *anchor_window;
    int map_mode;
    SIZE total_log, total_dev, page_dev, line_dev;
    BOOL center, inside_update;
} MfcScrollView;

// CFormView（208）：對話方塊範本、建立內容與焦點控制項。
typedef struct MfcFormView {
    MfcScrollView scroll;
    LPCWSTR template_name;
    MfcCreateContext *create_context;
    HWND focus;
    BOOL init_dialog_completed;
    MfcOccDialogInfo *occ_info, *created_occ_info;
} MfcFormView;

// CMDIFrameWnd／CMDIChildWnd（296）。
typedef struct MfcMdiFrameWindow {
    MfcFrameWindow frame;
    HWND client;
} MfcMdiFrameWindow;

typedef struct MfcMdiChildWindow {
    MfcFrameWindow frame;
    HMENU shared_menu;
    BOOL pseudo_inactive;
} MfcMdiChildWindow;

typedef struct MfcMdiFrameWindowVtable {
    MfcFrameWindowVtable frame;
    BOOL (MFC_THISCALL *create_client)(MfcMdiFrameWindow *, CREATESTRUCTW *, MfcMenu *);
    HMENU (MFC_THISCALL *get_window_menu_popup)(MfcMdiFrameWindow *, HMENU);
} MfcMdiFrameWindowVtable;

typedef struct MfcMdiChildWindowVtable {
    MfcFrameWindowVtable frame;
    BOOL (MFC_THISCALL *create_child)(MfcMdiChildWindow *, LPCWSTR, LPCWSTR, DWORD, const RECT *, MfcMdiFrameWindow *,
                                     MfcCreateContext *);
    void (MFC_THISCALL *on_update_child_menu)(MfcMdiChildWindow *, BOOL, MfcWindow *, HMENU);
    BOOL (MFC_THISCALL *is_tabbed_mdi_child)(MfcMdiChildWindow *);
} MfcMdiChildWindowVtable;

// CDataRecoveryHandler（x86 MFC 14，sizeof 204）：重新啟動管理員的自動儲存與文件復原。
typedef struct MfcDataRecoveryHandler MfcDataRecoveryHandler;
typedef struct MfcDataRecoveryHandlerVtable {
    const MfcRuntimeClass *(MFC_THISCALL *runtime_class)(const MfcDataRecoveryHandler *);
    MfcDataRecoveryHandler *(MFC_THISCALL *destroy)(MfcDataRecoveryHandler *, UINT);
    void *object_slots[3];
    BOOL (MFC_THISCALL *initialize)(MfcDataRecoveryHandler *);
    int (MFC_THISCALL *get_autosave_interval)(const MfcDataRecoveryHandler *);
    void (MFC_THISCALL *set_autosave_interval)(MfcDataRecoveryHandler *, int);
    MfcString *(MFC_THISCALL *get_autosave_path)(const MfcDataRecoveryHandler *, MfcString *);
    void (MFC_THISCALL *set_autosave_path)(MfcDataRecoveryHandler *, const MfcString *);
    MfcString *(MFC_THISCALL *get_restart_identifier)(const MfcDataRecoveryHandler *, MfcString *);
    void (MFC_THISCALL *set_restart_identifier)(MfcDataRecoveryHandler *, const MfcString *);
    BOOL (MFC_THISCALL *get_save_document_info_on_idle)(const MfcDataRecoveryHandler *);
    void (MFC_THISCALL *set_save_document_info_on_idle)(MfcDataRecoveryHandler *, BOOL);
    BOOL (MFC_THISCALL *get_shutdown_by_restart_manager)(const MfcDataRecoveryHandler *);
    void (MFC_THISCALL *set_shutdown_by_restart_manager)(MfcDataRecoveryHandler *, BOOL);
    BOOL (MFC_THISCALL *save_open_document_list)(MfcDataRecoveryHandler *);
    BOOL (MFC_THISCALL *read_open_document_list)(MfcDataRecoveryHandler *);
    BOOL (MFC_THISCALL *autosave_document_info)(MfcDataRecoveryHandler *, MfcDocument *, BOOL);
    BOOL (MFC_THISCALL *autosave_all_document_info)(MfcDataRecoveryHandler *);
    BOOL (MFC_THISCALL *create_document_info)(MfcDataRecoveryHandler *, MfcDocument *);
    BOOL (MFC_THISCALL *update_document_info)(MfcDataRecoveryHandler *, MfcDocument *);
    BOOL (MFC_THISCALL *remove_document_info)(MfcDataRecoveryHandler *, MfcDocument *);
    BOOL (MFC_THISCALL *delete_autosaved_file)(MfcDataRecoveryHandler *, const MfcString *);
    BOOL (MFC_THISCALL *delete_all_autosaved_files)(MfcDataRecoveryHandler *);
    BOOL (MFC_THISCALL *reopen_previous_documents)(MfcDataRecoveryHandler *);
    void (MFC_THISCALL *query_restore_autosaved_documents)(MfcDataRecoveryHandler *);
    BOOL (MFC_THISCALL *restore_autosaved_documents)(MfcDataRecoveryHandler *);
    MfcString *(MFC_THISCALL *get_document_list_name)(const MfcDataRecoveryHandler *, MfcString *, MfcDocument *);
    MfcString *(MFC_THISCALL *generate_autosave_file_name)(const MfcDataRecoveryHandler *, MfcString *, const MfcString *);
    MfcString *(MFC_THISCALL *get_recovered_document_title)(const MfcDataRecoveryHandler *, MfcString *, const MfcString *);
    MfcString *(MFC_THISCALL *get_normal_document_title)(const MfcDataRecoveryHandler *, MfcString *, MfcDocument *);
} MfcDataRecoveryHandlerVtable;

// 五個對應表在 MFC 為 CMap 樣板；這裡以同尺寸的 CMapStringToString／CMapStringToPtr／CMapPtrToPtr 承接。
struct MfcDataRecoveryHandler {
    const MfcDataRecoveryHandlerVtable *vtable;
    MfcMap autosave_by_name;      // 文件名稱 → 自動儲存檔
    MfcMap document_by_name;      // 文件名稱 → 重新開啟的 CDocument*
    MfcMap restore_by_name;       // 文件名稱 → 是否還原自動儲存
    MfcMap name_by_document;      // CDocument* → 文件名稱（值為配置的 CString*）
    MfcMap title_by_document;     // CDocument* → 原始標題（值為配置的 CString*）
    MfcList autosaves_to_delete;  // 刪除失敗、留待解構再刪的自動儲存檔
    MfcString autosave_path, restart_identifier;
    DWORD flags;
    int autosave_interval;
    BOOL save_on_idle, shutdown_by_restart_manager, restoring;
    UINT_PTR timer;
};

_Static_assert(sizeof(MfcDataRecoveryHandler) == 0xcc && offsetof(MfcDataRecoveryHandler, autosaves_to_delete) == 0x90 &&
               offsetof(MfcDataRecoveryHandler, autosave_path) == 0xac && offsetof(MfcDataRecoveryHandler, flags) == 0xb4 &&
               offsetof(MfcDataRecoveryHandler, timer) == 0xc8 &&
               offsetof(MfcDataRecoveryHandlerVtable, get_normal_document_title) == 31 * 4, "x86 CDataRecoveryHandler");

typedef struct MfcAtlTransactionManager {
    HANDLE handle;
    BOOL fallback;
} MfcAtlTransactionManager;

typedef struct MfcCommandUiVtable {
    void (__attribute__((thiscall)) *enable)(MfcCommandUi *, BOOL);
    void (__attribute__((thiscall)) *set_check)(MfcCommandUi *, int);
    void (__attribute__((thiscall)) *set_radio)(MfcCommandUi *, BOOL);
    void (__attribute__((thiscall)) *set_text)(MfcCommandUi *, LPCWSTR);
} MfcCommandUiVtable;

// CCmdUI：選單項目（m_pMenu／m_nIndex）或控制項（m_pOther）的更新代理。
struct MfcCommandUi {
    const MfcCommandUiVtable *vtable;
    UINT id, index;
    MfcMenu *menu, *sub_menu;
    MfcWindow *other;
    BOOL enable_changed, continue_routing;
    UINT index_max;
    MfcMenu *parent_menu;
};

// CTestCmdUI：OnCommand 用來詢問命令是否仍啟用。
typedef struct MfcTestCommandUi {
    MfcCommandUi ui;
    BOOL enabled;
} MfcTestCommandUi;

// COleCmdUI：IOleCommandTarget 查詢使用的延伸欄位。
typedef struct MfcOleCommandUi {
    MfcCommandUi ui;
    DWORD text_flag;
    void *commands;
    const GUID *command_group;
    MfcString text;
} MfcOleCommandUi;

// CRecentFileList：MSVC 把同名的兩個 Add 虛擬函式依宣告反序排列。
typedef struct MfcRecentFilesVtable {
    void (__attribute__((thiscall)) *remove)(MfcRecentFiles *, int);
    void (__attribute__((thiscall)) *add_app)(MfcRecentFiles *, LPCWSTR, LPCWSTR);
    void (__attribute__((thiscall)) *add)(MfcRecentFiles *, LPCWSTR);
    BOOL (__attribute__((thiscall)) *get_display_name)(const MfcRecentFiles *, MfcString *, int, LPCWSTR, int, BOOL);
    void (__attribute__((thiscall)) *update_menu)(MfcRecentFiles *, MfcCommandUi *);
    void (__attribute__((thiscall)) *read_list)(MfcRecentFiles *);
    void (__attribute__((thiscall)) *write_list)(MfcRecentFiles *);
    MfcRecentFiles *(__attribute__((thiscall)) *destroy)(MfcRecentFiles *, UINT);
} MfcRecentFilesVtable;

// m_arrNames 是 new CString[m_nSize]：陣列前 4 位元組存元素個數。
struct MfcRecentFiles {
    const MfcRecentFilesVtable *vtable;
    int count;
    MfcString *paths;
    MfcString section, entry_format;
    UINT start;
    int max_display_length;
    MfcString original_text;
};

typedef struct MfcWinAppVtable {
    MfcWinThreadVtable thread;
    UINT (__attribute__((thiscall)) *get_profile_int)(MfcWinApp *, const MfcAppChar *, const MfcAppChar *, int);
    BOOL (__attribute__((thiscall)) *write_profile_int)(MfcWinApp *, const MfcAppChar *, const MfcAppChar *, int);
    MfcString *(__attribute__((thiscall)) *get_profile_string)(MfcWinApp *, MfcString *, const MfcAppChar *, const MfcAppChar *, const MfcAppChar *);
    BOOL (__attribute__((thiscall)) *write_profile_string)(MfcWinApp *, const MfcAppChar *, const MfcAppChar *, const MfcAppChar *);
    BOOL (__attribute__((thiscall)) *get_profile_binary)(MfcWinApp *, const MfcAppChar *, const MfcAppChar *, BYTE **, UINT *);
    BOOL (__attribute__((thiscall)) *write_profile_binary)(MfcWinApp *, const MfcAppChar *, const MfcAppChar *, BYTE *, UINT);
    void (__attribute__((thiscall)) *init_lib_id)(MfcWinApp *);
    BOOL (__attribute__((thiscall)) *register_app)(MfcWinApp *);
    BOOL (__attribute__((thiscall)) *unregister_app)(MfcWinApp *);
    MfcDocument *(__attribute__((thiscall)) *open_document_with_mru)(MfcWinApp *, const MfcAppChar *, BOOL);
    MfcDocument *(__attribute__((thiscall)) *open_document)(MfcWinApp *, const MfcAppChar *);
    void (__attribute__((thiscall)) *add_recent_file)(MfcWinApp *, const MfcAppChar *);
    BOOL (__attribute__((thiscall)) *init_application)(MfcWinApp *);
    BOOL (__attribute__((thiscall)) *save_all_modified)(MfcWinApp *);
    int (__attribute__((thiscall)) *message_box)(MfcWinApp *, const MfcAppChar *, UINT, UINT);
    void (__attribute__((thiscall)) *wait_cursor)(MfcWinApp *, int);
    BOOL (__attribute__((thiscall)) *on_dde)(MfcWinApp *, MfcAppChar *);
    void (__attribute__((thiscall)) *win_help)(MfcWinApp *, DWORD_PTR, UINT);
    void (__attribute__((thiscall)) *html_help)(MfcWinApp *, DWORD_PTR, UINT);
    void (__attribute__((thiscall)) *win_help_internal)(MfcWinApp *, DWORD_PTR, UINT);
    HRESULT (__attribute__((thiscall)) *register_restart)(MfcWinApp *, LPCWSTR, DWORD,
                                                           APPLICATION_RECOVERY_CALLBACK, void *, DWORD, DWORD);
    HRESULT (__attribute__((thiscall)) *register_default_restart)(MfcWinApp *, BOOL, const MfcString *);
    DWORD (__attribute__((thiscall)) *recovery_callback)(MfcWinApp *, void *);
    BOOL (__attribute__((thiscall)) *supports_restart)(const MfcWinApp *);
    BOOL (__attribute__((thiscall)) *supports_recovery)(const MfcWinApp *);
    BOOL (__attribute__((thiscall)) *supports_autosave_at_restart)(const MfcWinApp *);
    BOOL (__attribute__((thiscall)) *supports_autosave_at_interval)(const MfcWinApp *);
    BOOL (__attribute__((thiscall)) *reopen_previous_files)(const MfcWinApp *);
    BOOL (__attribute__((thiscall)) *restore_autosaved_files)(const MfcWinApp *);
    DWORD (__attribute__((thiscall)) *restart_flags)(const MfcWinApp *);
    void *(__attribute__((thiscall)) *recovery_parameter)(const MfcWinApp *);
    DWORD (__attribute__((thiscall)) *recovery_interval)(const MfcWinApp *);
    MfcDataRecoveryHandler *(__attribute__((thiscall)) *get_data_recovery_handler)(MfcWinApp *);
    BOOL (__attribute__((thiscall)) *is_taskbar_interaction_enabled)(MfcWinApp *);
    BOOL (__attribute__((thiscall)) *restart_instance)(MfcWinApp *);
    HINSTANCE (__attribute__((thiscall)) *load_language)(MfcWinApp *);
    BOOL (__attribute__((thiscall)) *load_policies)(MfcWinApp *);
} MfcWinAppVtable;

struct MfcWinApp {
    MfcWinThread thread;
    HINSTANCE instance;
    MfcAppChar *command_line;
    int show_command;
    const MfcAppChar *name, *app_id, *registry_key;
    void *document_manager;
    BOOL help_mode;
    const MfcAppChar *exe_name, *help_path, *profile_name;
    unsigned help_type;
    HGLOBAL device_mode, device_names;
    DWORD prompt_context;
    HINSTANCE language;
    int wait_cursor_count;
    HCURSOR saved_cursor;
    void *recent_files, *data_recovery_handler;
    MfcCommandLineInfo *command_info;
    ATOM app_atom, system_topic_atom;
    UINT preview_pages, safety_pool_size;
    void (WINAPI *dao_terminate)(void);
    DWORD policies, restart_support;
    int autosave_interval;
    BOOL taskbar_enabled, windows7, com_initialized, taskbar_available;
    struct IUnknown *taskbar, *taskbar3;
};

_Static_assert(sizeof(MfcWinApp) == 204 && sizeof(MfcWinAppVtable) == 280, "x86 CWinApp");
_Static_assert(offsetof(MfcWinApp, instance) == 68 && offsetof(MfcWinApp, name) == 80, "MFC app identity");
_Static_assert(offsetof(MfcWinApp, help_mode) == 96 && offsetof(MfcWinApp, help_path) == 104 &&
               offsetof(MfcWinApp, help_type) == 112, "MFC app help");
_Static_assert(offsetof(MfcWinApp, language) == 128 && offsetof(MfcWinApp, policies) == 168 &&
               offsetof(MfcWinApp, restart_support) == 172, "MFC app runtime fields");
_Static_assert(offsetof(MfcWinApp, command_info) == 148 && offsetof(MfcWinApp, app_atom) == 152 &&
               offsetof(MfcWinApp, system_topic_atom) == 154, "MFC shell command and DDE fields");
_Static_assert(sizeof(MfcCommandLineInfo) == 44 && offsetof(MfcCommandLineInfo, command) == 20 &&
               offsetof(MfcCommandLineInfo, file_name) == 24 &&
               offsetof(MfcCommandLineInfo, restart_identifier) == 40 &&
               offsetof(MfcCommandLineVtable, parse_wide) == 24, "x86 MFC command line info");
_Static_assert(offsetof(MfcWinAppVtable, init_lib_id) == 156 && offsetof(MfcWinAppVtable, init_application) == 180 &&
               offsetof(MfcWinAppVtable, register_default_restart) == 216 &&
               offsetof(MfcWinAppVtable, load_language) == 272 && offsetof(MfcWinAppVtable, load_policies) == 276 &&
               offsetof(MfcWinAppVtable, get_data_recovery_handler) == 260 &&
               offsetof(MfcWinAppVtable, recovery_callback) == 220 &&
               offsetof(MfcWinAppVtable, restore_autosaved_files) == 244 &&
               offsetof(MfcWinAppVtable, restart_instance) == 268 &&
               offsetof(MfcWinAppVtable, supports_restart) == 224,
               "MFC app vtable slots");
_Static_assert(sizeof(MfcMessageMapEntry) == 24 && sizeof(MfcMessageMap) == 8, "x86 MFC message maps");
_Static_assert(sizeof(MfcCommandUi) == 40 && offsetof(MfcCommandUi, other) == 20 &&
               offsetof(MfcCommandUi, continue_routing) == 28 && offsetof(MfcCommandUi, index_max) == 32 &&
               sizeof(MfcTestCommandUi) == 44 && sizeof(MfcOleCommandUi) == 56 &&
               offsetof(MfcOleCommandUi, command_group) == 48, "x86 CCmdUI family");
_Static_assert(offsetof(MfcWinAppVtable, open_document_with_mru) == 168 &&
               offsetof(MfcWinAppVtable, open_document) == 172 &&
               offsetof(MfcWinAppVtable, add_recent_file) == 176 &&
               offsetof(MfcWinAppVtable, save_all_modified) == 184 &&
               offsetof(MfcWinAppVtable, message_box) == 188 &&
               offsetof(MfcWinAppVtable, wait_cursor) == 192 &&
               offsetof(MfcWinAppVtable, on_dde) == 196, "MFC app document, dialog and DDE slots");
_Static_assert(offsetof(MfcWinAppVtable, register_app) == 160 &&
               offsetof(MfcWinAppVtable, unregister_app) == 164, "MFC application registration slots");
_Static_assert(offsetof(MfcDocManagerVtable, first_template) == 24 &&
               offsetof(MfcDocManagerVtable, next_template) == 28, "MFC document template positions");
_Static_assert(offsetof(MfcDocManagerVtable, open_with_mru) == 36 && offsetof(MfcDocManagerVtable, count_open) == 52 &&
               offsetof(MfcDocManagerVtable, on_dde) == 64 &&
               offsetof(MfcDocManagerVtable, file_new) == 68 && offsetof(MfcDocManagerVtable, file_open) == 72,
               "MFC document manager slots");
_Static_assert(offsetof(MfcDocManager, first_template) == 8 && offsetof(MfcObjectListNode, value) == 8 &&
               offsetof(MfcDocumentVtable, close) == 140, "MFC document list and close");
_Static_assert(sizeof(MfcCreateContext) == 20 && sizeof(MfcDocManager) == 32 && sizeof(MfcDocManagerVtable) == 19 * 4,
               "x86 CCreateContext／CDocManager");
_Static_assert(offsetof(MfcDocTemplate, in_place_menu) == 0x3c && offsetof(MfcDocTemplate, embedding_menu) == 0x44 &&
               offsetof(MfcDocTemplate, in_place_server_accelerators) == 0x50, "CDocTemplate 選單／快速鍵");
_Static_assert(sizeof(MfcDocTemplate) == 136 && offsetof(MfcDocTemplate, resource_id) == 84 &&
               offsetof(MfcDocTemplate, document_class) == 104 && offsetof(MfcDocTemplate, preview_view_class) == 128 &&
               sizeof(MfcSingleDocTemplate) == 140 && sizeof(MfcMultiDocTemplate) == 176 &&
               offsetof(MfcMultiDocTemplate, documents) == 144 && offsetof(MfcMultiDocTemplate, untitled_count) == 172 &&
               sizeof(MfcDocTemplateVtable) == 38 * 4, "x86 CDocTemplate family");
_Static_assert(sizeof(MfcDocument) == 216 && offsetof(MfcDocument, doc_template) == 40 && offsetof(MfcDocument, views) == 44 &&
               offsetof(MfcDocument, modified) == 72 && offsetof(MfcDocument, host_rect) == 88 &&
               offsetof(MfcDocument, stream) == 104 && offsetof(MfcDocument, site) == 116 &&
               offsetof(MfcDocument, chunks) == 120 && offsetof(MfcDocument, read_chunk) == 148 &&
               offsetof(MfcDocument, auto_delete) == 156 && offsetof(MfcDocument, preview_font) == 184 &&
               offsetof(MfcDocument, initialize_with_stream) == 192 && offsetof(MfcDocument, preview_site) == 212 &&
               sizeof(MfcDocumentVtable) == 70 * 4 && offsetof(MfcDocumentVtable, on_document_event) == 54 * 4,
               "x86 CDocument");
_Static_assert(sizeof(MfcView) == 136 && sizeof(MfcViewVtable) == 111 * 4 && sizeof(MfcScrollView) == 184 &&
               offsetof(MfcScrollView, line_dev) == 168 && sizeof(MfcFormView) == 208 &&
               offsetof(MfcFormView, created_occ_info) == 204 && sizeof(MfcScrollViewVtable) == 112 * 4,
               "x86 CView family");
_Static_assert(sizeof(MfcMdiFrameWindow) == 296 && offsetof(MfcMdiFrameWindow, client) == 288 &&
               sizeof(MfcMdiChildWindow) == 296 && offsetof(MfcMdiChildWindow, pseudo_inactive) == 292 &&
               sizeof(MfcMdiFrameWindowVtable) == 116 * 4 && sizeof(MfcMdiChildWindowVtable) == 117 * 4,
               "x86 MDI frames");
_Static_assert(offsetof(MfcRecentFiles, paths) == 8 && offsetof(MfcRecentFilesVtable, update_menu) == 16 &&
               sizeof(MfcRecentFiles) == 0x20 && offsetof(MfcRecentFiles, start) == 0x14 &&
               offsetof(MfcRecentFiles, original_text) == 0x1c && sizeof(MfcRecentFilesVtable) == 32,
               "MFC recent file list ABI");
_Static_assert(offsetof(MfcDocTemplateVtable, on_command) == 20 &&
               offsetof(MfcDocTemplateVtable, on_idle) == 37 * 4 && offsetof(MfcDocTemplateVtable, load_template) == 22 * 4 &&
               offsetof(MfcDocTemplateVtable, first_document) == 92 &&
               offsetof(MfcDocTemplateVtable, next_document) == 96, "MFC document template callbacks");
_Static_assert(sizeof(MfcAtlTransactionManager) == 8 && offsetof(MfcAtlTransactionManager, fallback) == 4,
               "x86 CAtlTransactionManager");
