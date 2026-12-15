/* 預設資料夾檢視（DefView）：SHCreateShellFolderView／SHCreateShellFolderViewEx 建立的 IShellView。
 * 以 ListView 顯示資料夾（IShellFolder）列舉的項目，依瀏覽器（IShellBrowser）的選單合併、ICommDlgBrowser 篩選與通知、
 * 資料夾檢視回呼（IShellFolderViewCB 或 CSFV 的 LPFNVIEWCALLBACK）的 SFVM_* 通知運作。SHShellFolderView_Message
 * 找到視窗所屬（或其子視窗中）的檢視後直接處理 SFVM_ADDOBJECT 等 8 種訊息。SHFind_InitMenuPopup 傳回把「搜尋」
 * 項目加入選單、以 ShellExecuteEx 的 find 動詞開啟搜尋的 IContextMenu。
 * CSFV 的 fvm 在 CreateViewWindow 傳入的檢視模式無效時使用，再不行才詢問 SFVM_DEFVIEWMODE。
 * 限制：不支援拖放、資料夾內容預覽（縮圖、並排以大圖示代替）與背景列舉（SFVM_BACKGROUNDENUM）；檢視狀態只保存檢視模式與排序欄。 */
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>

#define VIEW_OWNER(pointer, member) CONTAINING_RECORD(pointer, DefView, member)
#define VIEW_NOTIFY (WM_USER + 0x101)
#define VIEW_COLUMNS 16

static const GUID defview_iid = {0x4434ff80,0xef4c,0x11ce,{0xae,0x65,0x08,0x00,0x2b,0x2e,0x12,0x62}};
static const GUID view_large = {0x0057d0e0,0x3573,0x11cf,{0xae,0x69,0x08,0x00,0x2b,0x2e,0x12,0x62}};
static const GUID view_small = {0x089000c0,0x3573,0x11cf,{0xae,0x69,0x08,0x00,0x2b,0x2e,0x12,0x62}};
static const GUID view_list = {0x0e1fa5e0,0x3573,0x11cf,{0xae,0x69,0x08,0x00,0x2b,0x2e,0x12,0x62}};
static const GUID view_details = {0x137e7700,0x3573,0x11cf,{0xae,0x69,0x08,0x00,0x2b,0x2e,0x12,0x62}};
static const GUID view_thumbnails = {0x8bebb290,0x52d0,0x11d0,{0xb7,0xf4,0x00,0xc0,0x4f,0xd7,0x06,0xec}};
static const GUID view_tile = {0x65f125e5,0x7be1,0x4810,{0xba,0x9d,0xd2,0x71,0xc8,0x43,0x2c,0xe3}};
static const WCHAR view_class[] = L"SHELLDLL_DefView";
static const WCHAR view_property[] = L"AppleJuice.DefView";
static const DWORD view_state_magic = 0x57454956; /* 'VIEW' */

typedef struct DefView {
    IShellView2 shell;
    IFolderView folder;
    LONG refs;
    IShellFolder *source;
    IShellFolder2 *details;
    IShellView *outer;
    IShellFolderViewCB *callback;
    IShellBrowser *browser;
    ICommDlgBrowser *dialog;
    FOLDERSETTINGS settings;
    HWND parent, window, list;
    HMENU menu;
    UINT activation, initial_mode;
    ULONG notify;
    UINT columns;
    int sort_column;
    LPITEMIDLIST location;
    LONG events;   /* CSFV.lEvents：變更通知的事件遮罩（0 表示 SHCNE_DISKEVENTS） */
} DefView;

/* CSFV 的 LPFNVIEWCALLBACK 轉成 IShellFolderViewCB，hwndMain 為容納檢視的視窗。 */
typedef struct ViewCallback {
    IShellFolderViewCB callback;
    LONG refs;
    LPFNVIEWCALLBACK function;
    IShellView *outer;
    IShellFolder *source;
    DefView *view;
} ViewCallback;

/* mingw 的 C 版 IShellFolderViewCBVtbl 缺少 IUnknown 的三個方法；依 COM 版面自行宣告。 */
typedef struct ViewCallbackVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IShellFolderViewCB *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IShellFolderViewCB *);
    ULONG (STDMETHODCALLTYPE *Release)(IShellFolderViewCB *);
    HRESULT (STDMETHODCALLTYPE *MessageSFVCB)(IShellFolderViewCB *, UINT, WPARAM, LPARAM);
} ViewCallbackVtbl;
#define CALLBACK_TABLE(callback) ((const ViewCallbackVtbl *)(const void *)(callback)->lpVtbl)

static const IShellView2Vtbl view_vtable;
static const IFolderViewVtbl folder_view_vtable;
static ATOM view_atom;

/* 對瀏覽器與 ICommDlgBrowser 呈現的檢視：有外層檢視（psvOuter，弱參考）時是外層。 */
static IShellView *view_public(DefView *view) {
    return view->outer ? view->outer : (IShellView *)&view->shell;
}
static HRESULT view_message(DefView *view, UINT message, WPARAM wparam, LPARAM lparam) {
    if (!view->callback) return E_NOTIMPL;
    return CALLBACK_TABLE(view->callback)->MessageSFVCB(view->callback, message, wparam, lparam);
}

/* ---- 項目 ---- */
static int view_count(DefView *view) {
    return view->list ? (int)SendMessageW(view->list, LVM_GETITEMCOUNT, 0, 0) : 0;
}
static LPCITEMIDLIST view_item(DefView *view, int index) {
    LVITEMW item = {0};
    item.mask = LVIF_PARAM;
    item.iItem = index;
    return SendMessageW(view->list, LVM_GETITEMW, 0, (LPARAM)&item) ? (LPCITEMIDLIST)item.lParam : NULL;
}
static int view_find(DefView *view, LPCITEMIDLIST pidl) {
    if (!pidl) return -1;
    const int count = view_count(view);
    for (int index = 0; index < count; ++index) {
        LPCITEMIDLIST current = view_item(view, index);
        if (current && IShellFolder_CompareIDs(view->source, 0, current, pidl) == S_OK) return index;
    }
    return -1;
}
static void view_text(DefView *view, int index, LPCITEMIDLIST pidl) {
    WCHAR text[MAX_PATH];
    STRRET name;
    LVITEMW item = {0};
    item.iItem = index;
    text[0] = 0;
    if (SUCCEEDED(IShellFolder_GetDisplayNameOf(view->source, pidl, SHGDN_INFOLDER, &name)))
        StrRetToBufW(&name, pidl, text, MAX_PATH);
    item.pszText = text;
    SendMessageW(view->list, LVM_SETITEMTEXTW, index, (LPARAM)&item);
    for (UINT column = 1; column < view->columns; ++column) {
        DETAILSINFO info = {0};
        SHELLDETAILS detail = {0};
        text[0] = 0;
        info.pidl = pidl;
        if (view_message(view, SFVM_GETDETAILSOF, column, (LPARAM)&info) == S_OK)
            StrRetToBufW(&info.str, pidl, text, MAX_PATH);
        else if (view->details && SUCCEEDED(IShellFolder2_GetDetailsOf(view->details, pidl, column, &detail)))
            StrRetToBufW(&detail.str, pidl, text, MAX_PATH);
        item.iSubItem = (int)column;
        item.pszText = text;
        SendMessageW(view->list, LVM_SETITEMTEXTW, index, (LPARAM)&item);
    }
}
static int view_icon(DefView *view, LPCITEMIDLIST pidl) {
    SHFILEINFOW info = {0};
    if (!view->location) return 0;
    LPITEMIDLIST absolute = ILCombine(view->location, pidl);
    if (!absolute) return 0;
    if (!SHGetFileInfoW((LPCWSTR)absolute, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_SYSICONINDEX)) info.iIcon = 0;
    ILFree(absolute);
    return info.iIcon;
}
/* 加入項目；pidl 的所有權移交檢視（失敗時由此釋放）。 */
static int view_insert(DefView *view, LPITEMIDLIST pidl, int at) {
    LVITEMW item = {0};
    item.mask = LVIF_PARAM | LVIF_IMAGE | LVIF_TEXT;
    item.iItem = at < 0 ? view_count(view) : at;
    item.lParam = (LPARAM)pidl;
    item.iImage = view_icon(view, pidl);
    item.pszText = (WCHAR *)L"";
    const int index = (int)SendMessageW(view->list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    if (index < 0) {
        ILFree(pidl);
        return -1;
    }
    view_text(view, index, pidl);
    return index;
}
/* 取出項目的 PIDL（lParam 改為 0，之後的 LVN_DELETEITEM 不會重複釋放）。清單控制項的刪除通知可能非同步送達或在視窗銷毀時被取消，
   所以檢視自己同步釋放 PIDL。 */
static LPITEMIDLIST view_detach(DefView *view, int index) {
    LPITEMIDLIST pidl = (LPITEMIDLIST)view_item(view, index);
    if (pidl) {
        LVITEMW item = {0};
        item.mask = LVIF_PARAM;
        item.iItem = index;
        item.lParam = 0;
        SendMessageW(view->list, LVM_SETITEMW, 0, (LPARAM)&item);
    }
    return pidl;
}
static void view_free_items(DefView *view) {
    if (!view->list) return;
    const int count = view_count(view);
    for (int index = 0; index < count; ++index) ILFree(view_detach(view, index));
    SendMessageW(view->list, LVM_DELETEALLITEMS, 0, 0);
}
static void view_fill(DefView *view) {
    IEnumIDList *items = NULL;
    SHCONTF flags = SHCONTF_FOLDERS | SHCONTF_NONFOLDERS;
    if (view->settings.fFlags & FWF_NOSUBFOLDERS) flags &= ~SHCONTF_FOLDERS;
    SendMessageW(view->list, WM_SETREDRAW, FALSE, 0);
    view_free_items(view);
    if (IShellFolder_EnumObjects(view->source, view->window, flags, &items) == S_OK && items) {
        LPITEMIDLIST pidl = NULL;
        ULONG fetched = 0;
        while (IEnumIDList_Next(items, 1, &pidl, &fetched) == S_OK && fetched) {
            if (view->dialog && ICommDlgBrowser_IncludeObject(view->dialog, view_public(view), pidl) == S_FALSE) {
                ILFree(pidl);
                continue;
            }
            view_insert(view, pidl, -1);
        }
        IEnumIDList_Release(items);
    }
    SendMessageW(view->list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(view->list, NULL, TRUE);
}

typedef struct SortContext { DefView *view; int column; } SortContext;
static int CALLBACK view_compare(LPARAM first, LPARAM second, LPARAM context) {
    const SortContext *sort = (const SortContext *)context;
    const HRESULT hr = IShellFolder_CompareIDs(sort->view->source, (LPARAM)sort->column,
                                               (LPCITEMIDLIST)first, (LPCITEMIDLIST)second);
    return FAILED(hr) ? 0 : (short)HRESULT_CODE(hr);
}
static void view_sort(DefView *view, int column) {
    SortContext context = {view, column};
    view->sort_column = column;
    if (view->list) SendMessageW(view->list, LVM_SORTITEMS, (WPARAM)&context, (LPARAM)view_compare);
}

static DWORD view_style(UINT mode) {
    switch (mode) {
    case FVM_SMALLICON: return LVS_SMALLICON;
    case FVM_LIST: return LVS_LIST;
    case FVM_DETAILS: return LVS_REPORT;
    default: return LVS_ICON;
    }
}
static const GUID *view_id(UINT mode) {
    switch (mode) {
    case FVM_SMALLICON: return &view_small;
    case FVM_LIST: return &view_list;
    case FVM_DETAILS: return &view_details;
    case FVM_THUMBNAIL: case FVM_THUMBSTRIP: return &view_thumbnails;
    case FVM_TILE: case FVM_CONTENT: return &view_tile;
    default: return &view_large;
    }
}
static UINT view_mode(const GUID *id) {
    if (IsEqualGUID(id, &view_large)) return FVM_ICON;
    if (IsEqualGUID(id, &view_small)) return FVM_SMALLICON;
    if (IsEqualGUID(id, &view_list)) return FVM_LIST;
    if (IsEqualGUID(id, &view_details)) return FVM_DETAILS;
    if (IsEqualGUID(id, &view_thumbnails)) return FVM_THUMBNAIL;
    if (IsEqualGUID(id, &view_tile)) return FVM_TILE;
    return 0;
}

static void view_columns(DefView *view) {
    view->columns = 0;
    for (UINT column = 0; column < VIEW_COLUMNS; ++column) {
        WCHAR text[MAX_PATH];
        DETAILSINFO info = {0};
        SHELLDETAILS detail = {0};
        STRRET *label = NULL;
        int format = LVCFMT_LEFT, width = 20;
        if (view_message(view, SFVM_GETDETAILSOF, column, (LPARAM)&info) == S_OK) {
            label = &info.str;
            format = info.fmt;
            width = info.cxChar;
        } else if (view->details && SUCCEEDED(IShellFolder2_GetDetailsOf(view->details, NULL, column, &detail))) {
            label = &detail.str;
            format = detail.fmt;
            width = detail.cxChar;
        } else if (column) break;
        text[0] = 0;
        if (label) StrRetToBufW(label, NULL, text, MAX_PATH);
        else lstrcpynW(text, L"名稱", MAX_PATH);
        LVCOLUMNW entry = {0};
        entry.mask = LVCF_TEXT | LVCF_FMT | LVCF_WIDTH | LVCF_SUBITEM;
        entry.fmt = format & LVCFMT_JUSTIFYMASK;
        entry.cx = (width > 0 ? width : 20) * 8;
        entry.pszText = text;
        entry.iSubItem = (int)column;
        if (SendMessageW(view->list, LVM_INSERTCOLUMNW, column, (LPARAM)&entry) < 0) break;
        view->columns = column + 1;
    }
}

/* ---- 選取與指令 ---- */
static UINT view_collect(DefView *view, UINT type, LPCITEMIDLIST **out) {
    const int count = view_count(view);
    UINT total = 0;
    *out = NULL;
    if (count <= 0) return 0;
    LPCITEMIDLIST *items = (LPCITEMIDLIST *)LocalAlloc(LPTR, sizeof(*items) * (SIZE_T)count);
    if (!items) return 0;
    int index = -1;
    if (type == SVGIO_SELECTION) {
        while ((index = (int)SendMessageW(view->list, LVM_GETNEXTITEM, index, LVNI_SELECTED)) >= 0 && total < (UINT)count)
            items[total++] = view_item(view, index);
    } else {
        for (index = 0; index < count; ++index) items[total++] = view_item(view, index);
    }
    if (!total) {
        LocalFree(items);
        return 0;
    }
    *out = items;
    return total;
}
static HRESULT view_object(DefView *view, UINT what, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    const UINT type = what & SVGIO_TYPE_MASK;
    if (type == SVGIO_BACKGROUND) return IShellFolder_CreateViewObject(view->source, view->window, iid, out);
    if (type != SVGIO_SELECTION && type != SVGIO_ALLVIEW) return E_INVALIDARG;
    LPCITEMIDLIST *items = NULL;
    const UINT count = view_collect(view, type, &items);
    if (!count) return E_FAIL;
    const HRESULT hr = IShellFolder_GetUIObjectOf(view->source, view->window, count, items, iid, NULL, out);
    LocalFree(items);
    return hr;
}
static void view_invoke(DefView *view, IContextMenu *menu, UINT command, POINT *point) {
    CMINVOKECOMMANDINFOEX info = {0};
    info.cbSize = sizeof(info);
    info.fMask = CMIC_MASK_UNICODE | (point ? CMIC_MASK_PTINVOKE : 0);
    info.hwnd = view->window;
    info.lpVerb = MAKEINTRESOURCEA(command);
    info.lpVerbW = MAKEINTRESOURCEW(command);
    info.nShow = SW_SHOWNORMAL;
    if (point) info.ptInvoke = *point;
    IContextMenu_InvokeCommand(menu, (CMINVOKECOMMANDINFO *)&info);
}
/* 開啟選取項目：資料夾交給瀏覽器，其他執行預設指令；通用對話框先由 OnDefaultCommand 決定。 */
static void view_open(DefView *view) {
    if (view->dialog && ICommDlgBrowser_OnDefaultCommand(view->dialog, view_public(view)) == S_OK) return;
    LPCITEMIDLIST *items = NULL;
    const UINT count = view_collect(view, SVGIO_SELECTION, &items);
    if (!count) return;
    SFGAOF attributes = SFGAO_FOLDER;
    if (count == 1 && view->browser && SUCCEEDED(IShellFolder_GetAttributesOf(view->source, 1, items, &attributes)) &&
        (attributes & SFGAO_FOLDER)) {
        IShellBrowser_BrowseObject(view->browser, items[0], SBSP_SAMEBROWSER | SBSP_RELATIVE);
        LocalFree(items);
        return;
    }
    IContextMenu *menu = NULL;
    if (SUCCEEDED(IShellFolder_GetUIObjectOf(view->source, view->window, count, items, &IID_IContextMenu, NULL, (void **)&menu))) {
        HMENU popup = CreatePopupMenu();
        if (popup) {
            if (SUCCEEDED(IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, CMF_DEFAULTONLY))) {
                const UINT command = GetMenuDefaultItem(popup, FALSE, 0);
                if (command != (UINT)-1 && command >= 1) view_invoke(view, menu, command - 1, NULL);
            }
            DestroyMenu(popup);
        }
        IContextMenu_Release(menu);
    }
    LocalFree(items);
}
static void view_context_menu(DefView *view, POINT point) {
    IContextMenu *menu = NULL;
    const BOOL selection = SendMessageW(view->list, LVM_GETSELECTEDCOUNT, 0, 0) > 0;
    if (FAILED(view_object(view, selection ? SVGIO_SELECTION : SVGIO_BACKGROUND, &IID_IContextMenu, (void **)&menu))) return;
    HMENU popup = CreatePopupMenu();
    if (popup && SUCCEEDED(IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, CMF_NORMAL | CMF_CANRENAME))) {
        const UINT command = (UINT)TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, view->window, NULL);
        if (command >= 1) view_invoke(view, menu, command - 1, &point);
    }
    if (popup) DestroyMenu(popup);
    IContextMenu_Release(menu);
}

/* ---- 選單合併（UIActivate） ---- */
static void view_unmerge(DefView *view) {
    if (!view->menu) return;
    view_message(view, SFVM_UNMERGEMENU, 0, (LPARAM)view->menu);
    if (view->browser) {
        IShellBrowser_SetMenuSB(view->browser, NULL, NULL, NULL);
        IShellBrowser_RemoveMenusSB(view->browser, view->menu);
    }
    DestroyMenu(view->menu);
    view->menu = NULL;
}
static void view_merge(DefView *view) {
    if (view->menu || !view->browser) return;
    HMENU menu = CreateMenu();
    if (!menu) return;
    OLEMENUGROUPWIDTHS widths = {{0}};
    if (FAILED(IShellBrowser_InsertMenusSB(view->browser, menu, &widths))) {
        DestroyMenu(menu);
        return;
    }
    QCMINFO info = {0};
    info.hmenu = menu;
    info.indexMenu = (UINT)(widths.width[0] + widths.width[2] + widths.width[4]);
    info.idCmdFirst = FCIDM_SHVIEWFIRST;
    info.idCmdLast = FCIDM_SHVIEWLAST;
    view_message(view, SFVM_MERGEMENU, 0, (LPARAM)&info);
    view->menu = menu;
    IShellBrowser_SetMenuSB(view->browser, menu, NULL, view->window);
}

/* ---- 檢視狀態（模式與排序欄） ---- */
static void view_save_state(DefView *view) {
    IStream *stream = NULL;
    if (!view->browser || FAILED(IShellBrowser_GetViewStateStream(view->browser, STGM_WRITE, &stream)) || !stream) return;
    const DWORD state[3] = {view_state_magic, view->settings.ViewMode, (DWORD)view->sort_column};
    ULONG written = 0;
    IStream_Write(stream, state, sizeof(state), &written);
    IStream_Release(stream);
}
static void view_load_state(DefView *view) {
    IStream *stream = NULL;
    if (!view->browser || FAILED(IShellBrowser_GetViewStateStream(view->browser, STGM_READ, &stream)) || !stream) return;
    DWORD state[3] = {0};
    ULONG read = 0;
    if (SUCCEEDED(IStream_Read(stream, state, sizeof(state), &read)) && read == sizeof(state) && state[0] == view_state_magic &&
        state[2] < VIEW_COLUMNS)
        view->sort_column = (int)state[2];
    IStream_Release(stream);
}

/* ---- 變更通知 ---- */
static void view_register_notify(DefView *view) {
    LPITEMIDLIST pidl = NULL;
    LONG events = 0;
    SHChangeNotifyEntry entry;
    if (view_message(view, SFVM_GETNOTIFY, (WPARAM)&pidl, (LPARAM)&events) != S_OK || !pidl) {
        /* 沒有 SFVM_GETNOTIFY 時用 CSFV 的資料夾與事件遮罩，再退回 SHCNE_DISKEVENTS。 */
        pidl = view->location;
        events = view->events ? view->events : SHCNE_DISKEVENTS;
    }
    if (!pidl) return;
    entry.pidl = pidl;
    entry.fRecursive = FALSE;
    view->notify = SHChangeNotifyRegister(view->window, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                                          events, VIEW_NOTIFY, 1, &entry);
}
static void view_changed(DefView *view, HANDLE change, DWORD process) {
    LPITEMIDLIST *pidls = NULL;
    LONG event = 0;
    HANDLE lock = SHChangeNotification_Lock(change, process, &pidls, &event);
    if (!lock) return;
    const HRESULT hr = view_message(view, SFVM_FSNOTIFY, (WPARAM)pidls, event);
    SHChangeNotification_Unlock(lock);
    if (hr == S_FALSE) return;
    view_fill(view);
    if (view->sort_column >= 0) view_sort(view, view->sort_column);
}

/* ---- 視窗 ---- */
static LRESULT view_notify(DefView *view, NMHDR *header) {
    if (header->hwndFrom != view->list) return 0;
    switch (header->code) {
    case LVN_DELETEITEM:
        ILFree((LPITEMIDLIST)((NMLISTVIEW *)header)->lParam);
        return 0;
    case LVN_ITEMACTIVATE:
        view_open(view);
        return 0;
    case LVN_COLUMNCLICK: {
        const int column = ((NMLISTVIEW *)header)->iSubItem;
        if (view_message(view, SFVM_COLUMNCLICK, (WPARAM)column, 0) != S_OK) view_sort(view, column);
        return 0;
    }
    case LVN_ITEMCHANGED:
        if (view->dialog && (((NMLISTVIEW *)header)->uChanged & LVIF_STATE) &&
            ((((NMLISTVIEW *)header)->uNewState ^ ((NMLISTVIEW *)header)->uOldState) & LVIS_SELECTED))
            ICommDlgBrowser_OnStateChange(view->dialog, view_public(view), CDBOSC_SELCHANGE);
        return 0;
    case NM_SETFOCUS:
        if (view->browser) IShellBrowser_OnViewWindowActive(view->browser, view_public(view));
        if (view->dialog) ICommDlgBrowser_OnStateChange(view->dialog, view_public(view), CDBOSC_SETFOCUS);
        return 0;
    case NM_KILLFOCUS:
        if (view->dialog) ICommDlgBrowser_OnStateChange(view->dialog, view_public(view), CDBOSC_KILLFOCUS);
        return 0;
    case NM_RCLICK: {
        POINT point;
        GetCursorPos(&point);
        view_context_menu(view, point);
        return 1;   /* 已在此開選單：回傳非零，清單控制項不再送 WM_CONTEXTMENU */
    }
    case LVN_BEGINLABELEDITW: {
        NMLVDISPINFOW *info = (NMLVDISPINFOW *)header;
        LPCITEMIDLIST pidl = (LPCITEMIDLIST)info->item.lParam;
        SFGAOF attributes = SFGAO_CANRENAME;
        return !(pidl && SUCCEEDED(IShellFolder_GetAttributesOf(view->source, 1, &pidl, &attributes)) &&
                 (attributes & SFGAO_CANRENAME));
    }
    case LVN_ENDLABELEDITW: {
        NMLVDISPINFOW *info = (NMLVDISPINFOW *)header;
        LPCITEMIDLIST pidl = view_item(view, info->item.iItem);
        LPITEMIDLIST renamed = NULL;
        if (!info->item.pszText || !pidl ||
            FAILED(IShellFolder_SetNameOf(view->source, view->window, pidl, info->item.pszText, SHGDN_INFOLDER, &renamed)) || !renamed)
            return FALSE;
        LVITEMW item = {0};
        item.mask = LVIF_PARAM;
        item.iItem = info->item.iItem;
        item.lParam = (LPARAM)renamed;
        SendMessageW(view->list, LVM_SETITEMW, 0, (LPARAM)&item);
        ILFree((LPITEMIDLIST)pidl);
        view_text(view, info->item.iItem, renamed);
        return FALSE;
    }
    }
    return 0;
}
static LRESULT CALLBACK view_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    DefView *view = (DefView *)GetPropW(window, view_property);
    if (message == WM_NCCREATE) {
        view = (DefView *)((CREATESTRUCTW *)lparam)->lpCreateParams;
        if (!SetPropW(window, view_property, view)) return FALSE;
        view->window = window;
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if (!view) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
    case WM_CREATE: {
        DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | LVS_SHAREIMAGELISTS | LVS_SHOWSELALWAYS |
                      LVS_EDITLABELS | view_style(view->settings.ViewMode);
        if (view->settings.fFlags & FWF_SINGLESEL) style |= LVS_SINGLESEL;
        if (view->settings.fFlags & FWF_AUTOARRANGE) style |= LVS_AUTOARRANGE;
        if (view->settings.fFlags & FWF_ALIGNLEFT) style |= LVS_ALIGNLEFT;
        if (view->settings.fFlags & FWF_NOCOLUMNHEADER) style |= LVS_NOCOLUMNHEADER;
        view->list = CreateWindowExW((view->settings.fFlags & FWF_NOCLIENTEDGE) ? 0 : WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL, style,
                                     0, 0, 0, 0, window, (HMENU)1, NULL, NULL);
        if (!view->list) return -1;
        SHFILEINFOW info;
        HIMAGELIST large = (HIMAGELIST)SHGetFileInfoW(L"C:\\", 0, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
        HIMAGELIST small = (HIMAGELIST)SHGetFileInfoW(L"C:\\", 0, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
        if (large) SendMessageW(view->list, LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)large);
        if (small) SendMessageW(view->list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)small);
        if (view->settings.fFlags & FWF_FULLROWSELECT)
            SendMessageW(view->list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        view_columns(view);
        view_fill(view);
        if (view->sort_column >= 0) view_sort(view, view->sort_column);
        return 0;
    }
    case WM_SIZE:
        if (view->list) MoveWindow(view->list, 0, 0, LOWORD(lparam), HIWORD(lparam), TRUE);
        view_message(view, SFVM_SIZE, 0, 0);
        return 0;
    case WM_SETFOCUS:
        if (view->list) SetFocus(view->list);
        return 0;
    case WM_NOTIFY:
        return view_notify(view, (NMHDR *)lparam);
    case WM_COMMAND:
        if (!lparam && LOWORD(wparam) <= FCIDM_SHVIEWLAST) view_message(view, SFVM_INVOKECOMMAND, LOWORD(wparam), 0);
        return 0;
    case WM_INITMENUPOPUP:
        view_message(view, SFVM_INITMENUPOPUP, MAKEWPARAM(FCIDM_SHVIEWFIRST, LOWORD(lparam)), (LPARAM)wparam);
        return 0;
    case WM_CONTEXTMENU: {
        POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        if (lparam == -1) GetCursorPos(&point);
        view_context_menu(view, point);
        return 0;
    }
    case VIEW_NOTIFY:
        view_changed(view, (HANDLE)wparam, (DWORD)lparam);
        return 0;
    case WM_DESTROY:
        if (view->notify) {
            SHChangeNotifyDeregister(view->notify);
            view->notify = 0;
        }
        view_free_items(view);   /* 清單控制項銷毀前收回項目的 PIDL */
        return 0;
    case WM_NCDESTROY:
        RemovePropW(window, view_property);
        view->window = NULL;
        view->list = NULL;
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

/* 依視窗或其子視窗找到檢視。 */
static BOOL CALLBACK view_search(HWND window, LPARAM context) {
    DefView **found = (DefView **)context;
    *found = (DefView *)GetPropW(window, view_property);
    return *found == NULL;
}
/* 視窗本身、其祖先（例如清單控制項或其標題列）或子孫中的檢視。 */
static DefView *view_from_window(HWND window) {
    DefView *view = NULL;
    for (HWND current = window; current && !view; current = GetAncestor(current, GA_PARENT))
        view = (DefView *)GetPropW(current, view_property);
    if (!view && window) EnumChildWindows(window, view_search, (LPARAM)&view);
    return view;
}

/* ---- IShellView2 ---- */
static HRESULT STDMETHODCALLTYPE view_query(IShellView2 *self, REFIID iid, void **out) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IOleWindow) || IsEqualIID(iid, &IID_IShellView) ||
        IsEqualIID(iid, &IID_IShellView2) || IsEqualIID(iid, &defview_iid))
        *out = &view->shell;
    else if (IsEqualIID(iid, &IID_IFolderView))
        *out = &view->folder;
    else
        return E_NOINTERFACE;
    InterlockedIncrement(&view->refs);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE view_retain(IShellView2 *self) {
    return (ULONG)InterlockedIncrement(&VIEW_OWNER(self, shell)->refs);
}
static ULONG STDMETHODCALLTYPE view_release(IShellView2 *self) {
    DefView *view = VIEW_OWNER(self, shell);
    const LONG refs = InterlockedDecrement(&view->refs);
    if (!refs) {
        view_unmerge(view);
        if (view->window) DestroyWindow(view->window);
        if (view->dialog) ICommDlgBrowser_Release(view->dialog);
        if (view->browser) IShellBrowser_Release(view->browser);
        if (view->callback) CALLBACK_TABLE(view->callback)->Release(view->callback);
        if (view->details) IShellFolder2_Release(view->details);
        IShellFolder_Release(view->source);
        ILFree(view->location);
        link_free(view);
        InterlockedDecrement(&objects);
    }
    return (ULONG)refs;
}
static HRESULT STDMETHODCALLTYPE view_get_window(IShellView2 *self, HWND *out) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!out) return E_INVALIDARG;
    *out = view->window;
    return view->window ? S_OK : E_FAIL;
}
static HRESULT STDMETHODCALLTYPE view_help(IShellView2 *self, BOOL enter) {
    (void)self; (void)enter;
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE view_accelerator(IShellView2 *self, MSG *message) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!message) return E_INVALIDARG;
    /* 編輯名稱與清單本身的按鍵由清單處理；Enter 開啟選取項目。 */
    if (view->list && message->hwnd == view->list && message->message == WM_KEYDOWN && message->wParam == VK_RETURN &&
        !SendMessageW(view->list, LVM_GETEDITCONTROL, 0, 0)) {
        view_open(view);
        return S_OK;
    }
    return S_FALSE;
}
static HRESULT STDMETHODCALLTYPE view_modeless(IShellView2 *self, BOOL enable) {
    (void)self; (void)enable;
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE view_activate(IShellView2 *self, UINT state) {
    DefView *view = VIEW_OWNER(self, shell);
    if (state == view->activation) return S_OK;
    if (state == SVUIA_DEACTIVATE) {
        view_unmerge(view);
    } else {
        view_merge(view);
        if (state == SVUIA_ACTIVATE_FOCUS && view->list) SetFocus(view->list);
    }
    view->activation = state;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_refresh(IShellView2 *self) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!view->list) return E_FAIL;
    view_fill(view);
    if (view->sort_column >= 0) view_sort(view, view->sort_column);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_create(IShellView2 *self, IShellView *previous, LPCFOLDERSETTINGS settings,
                                             IShellBrowser *browser, RECT *rect, HWND *out) {
    DefView *view = VIEW_OWNER(self, shell);
    (void)previous;
    if (!out) return E_POINTER;
    *out = NULL;
    if (!settings || !browser || !rect) return E_INVALIDARG;
    if (view->window) return E_UNEXPECTED;
    HWND parent = NULL;
    HRESULT hr = IShellBrowser_GetWindow(browser, &parent);
    if (FAILED(hr)) return hr;
    view->settings = *settings;
    if ((view->settings.ViewMode < FVM_FIRST || view->settings.ViewMode > FVM_LAST) && view->initial_mode)
        view->settings.ViewMode = view->initial_mode;
    if (view->settings.ViewMode < FVM_FIRST || view->settings.ViewMode > FVM_LAST) {
        FOLDERVIEWMODE mode = FVM_ICON;
        if (view_message(view, SFVM_DEFVIEWMODE, 0, (LPARAM)&mode) == S_OK && mode >= FVM_FIRST && mode <= FVM_LAST)
            view->settings.ViewMode = (UINT)mode;
        else view->settings.ViewMode = FVM_ICON;
    }
    view->browser = browser;
    IShellBrowser_AddRef(browser);
    if (FAILED(IShellBrowser_QueryInterface(browser, &IID_ICommDlgBrowser, (void **)&view->dialog))) view->dialog = NULL;
    view_load_state(view);
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&controls);
    if (!view_atom) {
        WNDCLASSW type = {0};
        type.style = CS_DBLCLKS;
        type.lpfnWndProc = view_procedure;
        type.hInstance = NULL;
        type.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        type.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        type.lpszClassName = view_class;
        const ATOM atom = RegisterClassW(&type);
        if (atom) view_atom = atom;
        else if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) hr = HRESULT_FROM_WIN32(GetLastError());
    }
    view->parent = parent;
    if (SUCCEEDED(hr) && !CreateWindowExW(0, view_class, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_TABSTOP,
                                          rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                                          parent, NULL, NULL, view))
        hr = E_FAIL;
    if (FAILED(hr) || !view->window) {
        if (view->dialog) ICommDlgBrowser_Release(view->dialog);
        IShellBrowser_Release(view->browser);
        view->dialog = NULL;
        view->browser = NULL;
        return FAILED(hr) ? hr : E_FAIL;
    }
    view_message(view, SFVM_WINDOWCREATED, (WPARAM)view->window, 0);
    view_register_notify(view);
    *out = view->window;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_destroy(IShellView2 *self) {
    DefView *view = VIEW_OWNER(self, shell);
    view_unmerge(view);
    view->activation = SVUIA_DEACTIVATE;
    if (view->window) DestroyWindow(view->window);
    if (view->dialog) ICommDlgBrowser_Release(view->dialog);
    if (view->browser) IShellBrowser_Release(view->browser);
    view->dialog = NULL;
    view->browser = NULL;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_info(IShellView2 *self, LPFOLDERSETTINGS out) {
    if (!out) return E_INVALIDARG;
    *out = VIEW_OWNER(self, shell)->settings;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_pages(IShellView2 *self, DWORD reserved, LPFNSVADDPROPSHEETPAGE function, LPARAM context) {
    DefView *view = VIEW_OWNER(self, shell);
    SFVM_PROPPAGE_DATA data;
    if (!function) return E_INVALIDARG;
    data.dwReserved = reserved;
    data.pfn = function;
    data.lParam = context;
    const HRESULT hr = view_message(view, SFVM_ADDPROPERTYPAGES, 0, (LPARAM)&data);
    return hr == E_NOTIMPL ? S_OK : hr;
}
static HRESULT STDMETHODCALLTYPE view_save(IShellView2 *self) {
    view_save_state(VIEW_OWNER(self, shell));
    return S_OK;
}
static void view_apply(DefView *view, int index, UINT flags) {
    if (index < 0) return;
    LVITEMW item = {0};
    item.stateMask = LVIS_SELECTED | ((flags & SVSI_FOCUSED) ? LVIS_FOCUSED : 0);
    item.state = ((flags & SVSI_SELECT) ? LVIS_SELECTED : 0) | ((flags & SVSI_FOCUSED) ? LVIS_FOCUSED : 0);
    SendMessageW(view->list, LVM_SETITEMSTATE, index, (LPARAM)&item);
    if (flags & SVSI_ENSUREVISIBLE) SendMessageW(view->list, LVM_ENSUREVISIBLE, index, FALSE);
    if ((flags & SVSI_EDIT) == SVSI_EDIT) {
        SetFocus(view->list);
        SendMessageW(view->list, LVM_EDITLABELW, index, 0);
    }
}
static void view_clear_selection(DefView *view) {
    LVITEMW item = {0};
    item.stateMask = LVIS_SELECTED;
    SendMessageW(view->list, LVM_SETITEMSTATE, (WPARAM)-1, (LPARAM)&item);
}
static HRESULT STDMETHODCALLTYPE view_select(IShellView2 *self, LPCITEMIDLIST pidl, SVSIF flags) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!view->list) return E_FAIL;
    if (flags & SVSI_DESELECTOTHERS) view_clear_selection(view);
    if (!pidl) return (flags & SVSI_DESELECTOTHERS) ? S_OK : E_INVALIDARG;
    const int index = view_find(view, pidl);
    if (index < 0) return E_FAIL;
    view_apply(view, index, flags);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_item_object(IShellView2 *self, UINT what, REFIID iid, void **out) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!view->list && (what & SVGIO_TYPE_MASK) != SVGIO_BACKGROUND) {
        if (out) *out = NULL;
        return E_FAIL;
    }
    return view_object(view, what, iid, out);
}
static HRESULT STDMETHODCALLTYPE view_get_view(IShellView2 *self, SHELLVIEWID *out, ULONG which) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!out) return E_POINTER;
    if (which == SV2GV_CURRENTVIEW) *out = *view_id(view->settings.ViewMode ? view->settings.ViewMode : FVM_ICON);
    else if (which == SV2GV_DEFAULTVIEW) {
        FOLDERVIEWMODE mode = FVM_ICON;
        if (view_message(view, SFVM_DEFVIEWMODE, 0, (LPARAM)&mode) != S_OK || mode < FVM_FIRST || mode > FVM_LAST) mode = FVM_ICON;
        *out = *view_id((UINT)mode);
    } else if (which < 6) {
        static const UINT modes[6] = {FVM_ICON, FVM_SMALLICON, FVM_LIST, FVM_DETAILS, FVM_THUMBNAIL, FVM_TILE};
        *out = *view_id(modes[which]);
    } else return E_INVALIDARG;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_create2(IShellView2 *self, LPSV2CVW2_PARAMS params) {
    if (!params) return E_INVALIDARG;
    if (params->cbSize < sizeof(*params) || !params->pfs) return E_INVALIDARG;
    FOLDERSETTINGS settings = *params->pfs;
    if (params->pvid) {
        const UINT mode = view_mode(params->pvid);
        if (!mode) return E_INVALIDARG;
        settings.ViewMode = mode;
    }
    params->hwndView = NULL;
    return view_create(self, params->psvPrev, &settings, params->psbOwner, params->prcView, &params->hwndView);
}
static HRESULT STDMETHODCALLTYPE view_rename(IShellView2 *self, LPCITEMIDLIST renamed) {
    DefView *view = VIEW_OWNER(self, shell);
    if (!renamed) return E_INVALIDARG;
    if (!view->list) return E_FAIL;
    /* 指定的項目進入改名：設為唯一選取與焦點，再開始編輯標籤。 */
    const int index = view_find(view, renamed);
    if (index < 0) return E_FAIL;
    view_clear_selection(view);
    view_apply(view, index, SVSI_EDIT | SVSI_ENSUREVISIBLE);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE view_select_position(IShellView2 *self, LPCITEMIDLIST pidl, UINT flags, POINT *point) {
    DefView *view = VIEW_OWNER(self, shell);
    const HRESULT hr = view_select(self, pidl, flags);
    if (SUCCEEDED(hr) && pidl && point) {
        const int index = view_find(view, pidl);
        if (index >= 0) SendMessageW(view->list, LVM_SETITEMPOSITION32, index, (LPARAM)point);
    }
    return hr;
}
static const IShellView2Vtbl view_vtable = {
    view_query, view_retain, view_release, view_get_window, view_help, view_accelerator, view_modeless, view_activate,
    view_refresh, view_create, view_destroy, view_info, view_pages, view_save, view_select, view_item_object,
    view_get_view, view_create2, view_rename, view_select_position};

/* ---- IFolderView ---- */
static HRESULT STDMETHODCALLTYPE folder_view_query(IFolderView *self, REFIID iid, void **out) {
    return view_query(&VIEW_OWNER(self, folder)->shell, iid, out);
}
static ULONG STDMETHODCALLTYPE folder_view_retain(IFolderView *self) { return view_retain(&VIEW_OWNER(self, folder)->shell); }
static ULONG STDMETHODCALLTYPE folder_view_release(IFolderView *self) { return view_release(&VIEW_OWNER(self, folder)->shell); }
static HRESULT STDMETHODCALLTYPE folder_view_get_mode(IFolderView *self, UINT *out) {
    if (!out) return E_POINTER;
    *out = VIEW_OWNER(self, folder)->settings.ViewMode;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE folder_view_set_mode(IFolderView *self, UINT mode) {
    DefView *view = VIEW_OWNER(self, folder);
    if (mode == (UINT)FVM_AUTO) mode = FVM_ICON;
    if (mode < FVM_FIRST || mode > FVM_LAST) return E_INVALIDARG;
    view->settings.ViewMode = mode;
    if (view->list) {
        const LONG_PTR style = GetWindowLongPtrW(view->list, GWL_STYLE);
        SetWindowLongPtrW(view->list, GWL_STYLE, (style & ~(LONG_PTR)LVS_TYPEMASK) | (LONG_PTR)view_style(mode));
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE folder_view_folder(IFolderView *self, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    return IShellFolder_QueryInterface(VIEW_OWNER(self, folder)->source, iid, out);
}
static HRESULT STDMETHODCALLTYPE folder_view_item(IFolderView *self, int index, PITEMID_CHILD *out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!out) return E_POINTER;
    *out = NULL;
    if (!view->list || index < 0 || index >= view_count(view)) return E_INVALIDARG;
    *out = ILClone(view_item(view, index));
    return *out ? S_OK : E_OUTOFMEMORY;
}
static HRESULT STDMETHODCALLTYPE folder_view_count(IFolderView *self, UINT flags, int *out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!out) return E_POINTER;
    switch (flags & SVGIO_TYPE_MASK) {
    case SVGIO_SELECTION: *out = view->list ? (int)SendMessageW(view->list, LVM_GETSELECTEDCOUNT, 0, 0) : 0; return S_OK;
    case SVGIO_ALLVIEW: *out = view_count(view); return S_OK;
    default: *out = 0; return E_INVALIDARG;
    }
}
static HRESULT STDMETHODCALLTYPE folder_view_items(IFolderView *self, UINT flags, REFIID iid, void **out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!view->list && (flags & SVGIO_TYPE_MASK) != SVGIO_BACKGROUND) {
        if (out) *out = NULL;
        return E_FAIL;
    }
    return view_object(view, flags, iid, out);
}
static HRESULT STDMETHODCALLTYPE folder_view_mark(IFolderView *self, int *out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!out) return E_POINTER;
    *out = view->list ? (int)SendMessageW(view->list, LVM_GETSELECTIONMARK, 0, 0) : -1;
    return *out >= 0 ? S_OK : S_FALSE;
}
static HRESULT STDMETHODCALLTYPE folder_view_focused(IFolderView *self, int *out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!out) return E_POINTER;
    *out = view->list ? (int)SendMessageW(view->list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_FOCUSED) : -1;
    return *out >= 0 ? S_OK : S_FALSE;
}
static HRESULT STDMETHODCALLTYPE folder_view_position(IFolderView *self, PCUITEMID_CHILD pidl, POINT *out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!out) return E_POINTER;
    if (!view->list) return E_FAIL;
    const int index = view_find(view, pidl);
    if (index < 0) return E_INVALIDARG;
    return SendMessageW(view->list, LVM_GETITEMPOSITION, index, (LPARAM)out) ? S_OK : E_FAIL;
}
static HRESULT STDMETHODCALLTYPE folder_view_spacing(IFolderView *self, POINT *out) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!out) return E_POINTER;
    if (!view->list) return E_FAIL;
    const DWORD spacing = (DWORD)SendMessageW(view->list, LVM_GETITEMSPACING, view->settings.ViewMode != FVM_ICON, 0);
    out->x = LOWORD(spacing);
    out->y = HIWORD(spacing);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE folder_view_default_spacing(IFolderView *self, POINT *out) {
    (void)self;
    if (!out) return E_POINTER;
    out->x = GetSystemMetrics(SM_CXICONSPACING);
    out->y = GetSystemMetrics(SM_CYICONSPACING);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE folder_view_auto_arrange(IFolderView *self) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!view->list) return (view->settings.fFlags & FWF_AUTOARRANGE) ? S_OK : S_FALSE;
    return (GetWindowLongPtrW(view->list, GWL_STYLE) & LVS_AUTOARRANGE) ? S_OK : S_FALSE;
}
static HRESULT STDMETHODCALLTYPE folder_view_select(IFolderView *self, int index, DWORD flags) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!view->list) return E_FAIL;
    if (index < 0 || index >= view_count(view)) return E_INVALIDARG;
    if (flags & SVSI_DESELECTOTHERS) view_clear_selection(view);
    view_apply(view, index, flags);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE folder_view_select_position(IFolderView *self, UINT count, PCUITEMID_CHILD_ARRAY pidls,
                                                             POINT *points, DWORD flags) {
    DefView *view = VIEW_OWNER(self, folder);
    if (!view->list) return E_FAIL;
    if (count && !pidls) return E_INVALIDARG;
    if (flags & SVSI_DESELECTOTHERS) view_clear_selection(view);
    for (UINT n = 0; n < count; ++n) {
        const int index = view_find(view, pidls[n]);
        if (index < 0) continue;
        view_apply(view, index, flags & ~(DWORD)SVSI_DESELECTOTHERS);
        if (points) SendMessageW(view->list, LVM_SETITEMPOSITION32, index, (LPARAM)&points[n]);
    }
    return S_OK;
}
static const IFolderViewVtbl folder_view_vtable = {
    folder_view_query, folder_view_retain, folder_view_release, folder_view_get_mode, folder_view_set_mode,
    folder_view_folder, folder_view_item, folder_view_count, folder_view_items, folder_view_mark, folder_view_focused,
    folder_view_position, folder_view_spacing, folder_view_default_spacing, folder_view_auto_arrange, folder_view_select,
    folder_view_select_position};

/* ---- CSFV 回呼轉接 ---- */
#define CALLBACK_OWNER(pointer) CONTAINING_RECORD(pointer, ViewCallback, callback)
static HRESULT STDMETHODCALLTYPE callback_query(IShellFolderViewCB *self, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IShellFolderViewCB)) return E_NOINTERFACE;
    *out = self;
    InterlockedIncrement(&CALLBACK_OWNER(self)->refs);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE callback_retain(IShellFolderViewCB *self) {
    return (ULONG)InterlockedIncrement(&CALLBACK_OWNER(self)->refs);
}
static ULONG STDMETHODCALLTYPE callback_release(IShellFolderViewCB *self) {
    ViewCallback *callback = CALLBACK_OWNER(self);
    const LONG refs = InterlockedDecrement(&callback->refs);
    if (!refs) {
        IShellFolder_Release(callback->source);
        link_free(callback);
        InterlockedDecrement(&objects);
    }
    return (ULONG)refs;
}
static HRESULT STDMETHODCALLTYPE callback_message(IShellFolderViewCB *self, UINT message, WPARAM wparam, LPARAM lparam) {
    ViewCallback *callback = CALLBACK_OWNER(self);
    HWND owner = callback->view ? callback->view->parent : NULL;
    return callback->function(callback->outer, callback->source, owner, message, wparam, lparam);
}
static const ViewCallbackVtbl callback_vtable = {callback_query, callback_retain, callback_release, callback_message};

static HRESULT view_new(IShellFolder *source, IShellView *outer, IShellFolderViewCB *callback, IShellView **out) {
    DefView *view = link_alloc(sizeof(*view));
    if (!view) return E_OUTOFMEMORY;
    ZeroMemory(view, sizeof(*view));
    view->shell.lpVtbl = (IShellView2Vtbl *)&view_vtable;
    view->folder.lpVtbl = (IFolderViewVtbl *)&folder_view_vtable;
    view->refs = 1;
    view->sort_column = -1;
    view->source = source;
    IShellFolder_AddRef(source);
    if (FAILED(IShellFolder_QueryInterface(source, &IID_IShellFolder2, (void **)&view->details))) view->details = NULL;
    view->outer = outer;   /* 外層檢視持有本檢視，只保存弱參考以免循環 */
    view->callback = callback;
    if (callback) CALLBACK_TABLE(callback)->AddRef(callback);
    IPersistFolder2 *persist = NULL;
    if (SUCCEEDED(IShellFolder_QueryInterface(source, &IID_IPersistFolder2, (void **)&persist))) {
        if (FAILED(IPersistFolder2_GetCurFolder(persist, &view->location))) view->location = NULL;
        IPersistFolder2_Release(persist);
    }
    InterlockedIncrement(&objects);
    *out = (IShellView *)&view->shell;
    return S_OK;
}

HRESULT WINAPI shell_view_create(const SFV_CREATE *create, IShellView **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!create || create->cbSize < sizeof(*create) || !create->pshf) return E_INVALIDARG;
    return view_new(create->pshf, create->psvOuter, create->psfvcb, out);
}

HRESULT WINAPI shell_view_create_ex(CSFV *create, IShellView **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!create || create->cbSize < sizeof(*create) || !create->pshf) return E_INVALIDARG;
    ViewCallback *adapter = NULL;
    if (create->pfnCallback) {
        adapter = link_alloc(sizeof(*adapter));
        if (!adapter) return E_OUTOFMEMORY;
        ZeroMemory(adapter, sizeof(*adapter));
        adapter->callback.lpVtbl = (IShellFolderViewCBVtbl *)(void *)&callback_vtable;
        adapter->refs = 1;
        adapter->function = create->pfnCallback;
        adapter->outer = create->psvOuter;   /* 弱參考，同 DefView */
        adapter->source = create->pshf;
        IShellFolder_AddRef(adapter->source);
        InterlockedIncrement(&objects);
    }
    const HRESULT hr = view_new(create->pshf, create->psvOuter, adapter ? &adapter->callback : NULL, out);
    if (SUCCEEDED(hr)) {
        DefView *view = VIEW_OWNER((IShellView2 *)*out, shell);
        if (adapter) adapter->view = view;
        if (create->fvm >= FVM_FIRST && create->fvm <= FVM_LAST) view->initial_mode = (UINT)create->fvm;
        /* 資料夾不提供 IPersistFolder2 時，以 CSFV 的資料夾 PIDL 作為檢視位置（圖示與變更通知）。 */
        if (!view->location && create->pidl) view->location = ILClone(create->pidl);
        view->events = create->lEvents;
    }
    if (adapter) callback_release(&adapter->callback);
    return hr;
}

LRESULT WINAPI shell_view_message(HWND window, UINT message, LPARAM lparam) {
    DefView *view = view_from_window(window);
    if (!view || !view->list) {
        switch (message) {
        case SFVM_ADDOBJECT: case SFVM_REMOVEOBJECT: case SFVM_UPDATEOBJECT: return -1;
        default: return 0;
        }
    }
    switch (message) {
    case SFVM_REARRANGE:
        view_sort(view, (int)lparam);
        return 0;
    case SFVM_ADDOBJECT: {
        LPITEMIDLIST copy = lparam ? ILClone((LPCITEMIDLIST)lparam) : NULL;
        return copy ? view_insert(view, copy, -1) : -1;
    }
    case SFVM_REMOVEOBJECT: {
        const int index = view_find(view, (LPCITEMIDLIST)lparam);
        if (index >= 0) {
            ILFree(view_detach(view, index));
            SendMessageW(view->list, LVM_DELETEITEM, index, 0);
        }
        return index;
    }
    case SFVM_UPDATEOBJECT: {
        LPITEMIDLIST *pair = (LPITEMIDLIST *)lparam;
        if (!pair || !pair[1]) return -1;
        const int index = view_find(view, pair[0]);
        if (index < 0) return -1;
        LPITEMIDLIST previous = (LPITEMIDLIST)view_item(view, index);
        LVITEMW item = {0};
        item.mask = LVIF_PARAM | LVIF_IMAGE;
        item.iItem = index;
        item.lParam = (LPARAM)pair[1];
        item.iImage = view_icon(view, pair[1]);
        if (!SendMessageW(view->list, LVM_SETITEMW, 0, (LPARAM)&item)) return -1;
        ILFree(previous);
        view_text(view, index, pair[1]);
        return index;
    }
    case SFVM_GETSELECTEDOBJECTS: {
        LPITEMIDLIST **out = (LPITEMIDLIST **)lparam;
        if (!out) return 0;
        *out = NULL;
        LPCITEMIDLIST *items = NULL;
        const UINT count = view_collect(view, SVGIO_SELECTION, &items);
        if (!count) return 0;
        LPITEMIDLIST *copies = (LPITEMIDLIST *)LocalAlloc(LPTR, sizeof(*copies) * count);
        UINT made = 0;
        if (copies)
            for (; made < count; ++made)
                if (!(copies[made] = ILClone(items[made]))) break;
        LocalFree(items);
        if (!copies || made < count) {
            for (UINT n = 0; copies && n < made; ++n) ILFree(copies[n]);
            if (copies) LocalFree(copies);
            return 0;
        }
        *out = copies;
        return (LRESULT)count;
    }
    case SFVM_SETITEMPOS: {
        const SFV_SETITEMPOS *position = (const SFV_SETITEMPOS *)lparam;
        if (!position) return 0;
        const int index = view_find(view, position->pidl);
        if (index >= 0) SendMessageW(view->list, LVM_SETITEMPOSITION32, index, (LPARAM)&position->pt);
        return 0;
    }
    case SFVM_SETCLIPBOARD: {
        /* -2：剪下（選取項目以剪下樣式顯示）；-3：複製（清除剪下樣式）。 */
        const BOOL cut = (DWORD)lparam == (DWORD)-2;
        if (!cut && (DWORD)lparam != (DWORD)-3) return 0;
        LVITEMW item = {0};
        item.stateMask = LVIS_CUT;
        SendMessageW(view->list, LVM_SETITEMSTATE, (WPARAM)-1, (LPARAM)&item);
        if (cut) {
            item.state = LVIS_CUT;
            int index = -1;
            while ((index = (int)SendMessageW(view->list, LVM_GETNEXTITEM, index, LVNI_SELECTED)) >= 0)
                SendMessageW(view->list, LVM_SETITEMSTATE, index, (LPARAM)&item);
        }
        return 0;
    }
    case SFVM_SETPOINTS: {
        /* 「Shell Object Offsets」格式：每個選取項目相對第一個選取項目的位置。 */
        IDataObject *data = (IDataObject *)lparam;
        const UINT count = (UINT)SendMessageW(view->list, LVM_GETSELECTEDCOUNT, 0, 0);
        if (!data || !count) return 0;
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(POINT) * count);
        POINT *points = memory ? (POINT *)GlobalLock(memory) : NULL;
        if (!points) {
            if (memory) GlobalFree(memory);
            return 0;
        }
        POINT origin = {0, 0};
        int index = -1;
        for (UINT n = 0; n < count && (index = (int)SendMessageW(view->list, LVM_GETNEXTITEM, index, LVNI_SELECTED)) >= 0; ++n) {
            POINT point = {0, 0};
            SendMessageW(view->list, LVM_GETITEMPOSITION, index, (LPARAM)&point);
            if (!n) origin = point;
            points[n].x = point.x - origin.x;
            points[n].y = point.y - origin.y;
        }
        GlobalUnlock(memory);
        FORMATETC format = {(CLIPFORMAT)RegisterClipboardFormatW(L"Shell Object Offsets"), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium = {0};
        medium.tymed = TYMED_HGLOBAL;
        medium.hGlobal = memory;
        if (!format.cfFormat || FAILED(IDataObject_SetData(data, &format, &medium, TRUE))) GlobalFree(memory);
        return 0;
    }
    }
    return 0;
}

/* ---- SHFind_InitMenuPopup：搜尋子選單 ---- */
typedef struct FindMenu {
    IContextMenu menu;
    LONG refs;
    HWND owner;
    UINT first;
} FindMenu;
#define FIND_OWNER(pointer) CONTAINING_RECORD(pointer, FindMenu, menu)
static const WCHAR find_text[] = L"檔案或資料夾(&F)...";
static const WCHAR find_help[] = L"搜尋檔案或資料夾";
static HRESULT STDMETHODCALLTYPE find_query(IContextMenu *self, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IContextMenu)) return E_NOINTERFACE;
    *out = self;
    InterlockedIncrement(&FIND_OWNER(self)->refs);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE find_retain(IContextMenu *self) { return (ULONG)InterlockedIncrement(&FIND_OWNER(self)->refs); }
static ULONG STDMETHODCALLTYPE find_release(IContextMenu *self) {
    FindMenu *menu = FIND_OWNER(self);
    const LONG refs = InterlockedDecrement(&menu->refs);
    if (!refs) {
        link_free(menu);
        InterlockedDecrement(&objects);
    }
    return (ULONG)refs;
}
static HRESULT STDMETHODCALLTYPE find_menu(IContextMenu *self, HMENU menu, UINT index, UINT first, UINT last, UINT flags) {
    FindMenu *find = FIND_OWNER(self);
    if (flags & CMF_DEFAULTONLY) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
    if (!menu || first > last) return E_INVALIDARG;
    if (!InsertMenuW(menu, index, MF_BYPOSITION | MF_STRING, first, find_text)) return HRESULT_FROM_WIN32(GetLastError());
    find->first = first;
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 1);
}
static HRESULT STDMETHODCALLTYPE find_invoke(IContextMenu *self, CMINVOKECOMMANDINFO *info) {
    FindMenu *find = FIND_OWNER(self);
    if (!info) return E_INVALIDARG;
    const CMINVOKECOMMANDINFOEX *extended = (const CMINVOKECOMMANDINFOEX *)info;
    if (info->cbSize >= sizeof(*extended) && (info->fMask & CMIC_MASK_UNICODE) && extended->lpVerbW) {
        if (!IS_INTRESOURCE(extended->lpVerbW)) {
            if (lstrcmpiW(extended->lpVerbW, L"find")) return E_INVALIDARG;
        } else if (LOWORD(extended->lpVerbW) != 0) return E_INVALIDARG;
    } else if (!IS_INTRESOURCE(info->lpVerb)) {
        if (lstrcmpiA(info->lpVerb, "find")) return E_INVALIDARG;
    } else if (LOWORD(info->lpVerb) != 0) return E_INVALIDARG;
    LPITEMIDLIST desktop = NULL;
    HRESULT hr = SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOP, &desktop);
    if (FAILED(hr)) return hr;
    SHELLEXECUTEINFOW execute = {0};
    execute.cbSize = sizeof(execute);
    execute.fMask = SEE_MASK_IDLIST;
    execute.hwnd = info->hwnd ? info->hwnd : find->owner;
    execute.lpVerb = L"find";
    execute.lpIDList = desktop;
    execute.nShow = info->nShow ? info->nShow : SW_SHOWNORMAL;
    hr = ShellExecuteExW(&execute) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    ILFree(desktop);
    return hr;
}
static HRESULT STDMETHODCALLTYPE find_string(IContextMenu *self, UINT_PTR command, UINT type, UINT *reserved, LPSTR text, UINT size) {
    (void)self; (void)reserved;
    if (command != 0) return E_INVALIDARG;
    if (!text || !size) return E_INVALIDARG;
    switch (type) {
    case GCS_VERBW: lstrcpynW((LPWSTR)text, L"find", (int)size); return S_OK;
    case GCS_VERBA: lstrcpynA(text, "find", (int)size); return S_OK;
    case GCS_HELPTEXTW: lstrcpynW((LPWSTR)text, find_help, (int)size); return S_OK;
    case GCS_HELPTEXTA:
        return WideCharToMultiByte(CP_ACP, 0, find_help, -1, text, (int)size, NULL, NULL) ? S_OK : E_FAIL;
    case GCS_VALIDATEA: case GCS_VALIDATEW: return S_OK;
    default: return E_INVALIDARG;
    }
}
static const IContextMenuVtbl find_vtable = {find_query, find_retain, find_release, find_menu, find_invoke, find_string};

IContextMenu *WINAPI shell_find_menu(HMENU menu, HWND owner, UINT first, UINT last) {
    if (!menu || first > last) return NULL;
    FindMenu *find = link_alloc(sizeof(*find));
    if (!find) return NULL;
    find->menu.lpVtbl = (IContextMenuVtbl *)&find_vtable;
    find->refs = 1;
    find->owner = owner;
    InterlockedIncrement(&objects);
    if (FAILED(find_menu(&find->menu, menu, (UINT)GetMenuItemCount(menu), first, last, CMF_NORMAL))) {
        find_release(&find->menu);
        return NULL;
    }
    return &find->menu;
}
