// COleDocument／COleLinkingDoc／COleServerDoc、COleClientItem 的文件側操作與就地編輯框架（x86 MFC 14）。
// 版面與虛擬表槽位依參考映像核對；行為依 OLE 規格與本專案既有 CDocument、COleObjectFactory 實作撰寫。
// 項目（CDocItem 衍生類別）由應用程式提供，這裡一律經虛擬表槽位或 COM 介面呼叫它們。

// ---- 項目版面 ----

typedef struct MfcDocItem {
    MfcCommandTarget target;
    MfcDocument *document;
} MfcDocItem;

_Static_assert(sizeof(MfcDocItem) == 36, "x86 CDocItem");

typedef struct MfcOleClientItem {
    MfcDocItem item;
    IOleObject *object;
    IViewObject2 *view_object;
    DWORD item_number;
    DWORD draw_aspect;
    SCODE last_status;
    IStorage *storage;
    ILockBytes *lock_bytes;
    DWORD connection;
    BYTE link_unavailable, moniker, locked, need_commit, closing;
    IStorage *new_storage;
    int state;
    int type;
    MfcView *view;
    DWORD container_style;
    MfcFrameWindow *in_place_frame;
    MfcFrameWindow *in_place_document;
    HWND server_window;
    BYTE menu_state[12];
    const void *client_site_part, *advise_sink_part, *in_place_site_part;
} MfcOleClientItem;

_Static_assert(sizeof(MfcOleClientItem) == 132 && offsetof(MfcOleClientItem, closing) == 0x48 &&
                   offsetof(MfcOleClientItem, new_storage) == 0x4c && offsetof(MfcOleClientItem, view) == 0x58 &&
                   offsetof(MfcOleClientItem, server_window) == 0x68 &&
                   offsetof(MfcOleClientItem, client_site_part) == 0x78,
               "x86 COleClientItem");

typedef struct MfcOleServerItem {
    MfcDocItem item;
    SIZE extent;
    BOOL need_unlock, auto_delete;
    MfcString item_name;
    IOleAdviseHolder *ole_advise;
    IDataAdviseHolder *data_advise;
    MfcOleDataSource data_source;
    const void *ole_object_part, *data_object_part;
} MfcOleServerItem;

_Static_assert(sizeof(MfcOleServerItem) == 124 && offsetof(MfcOleServerItem, need_unlock) == 0x2c &&
                   offsetof(MfcOleServerItem, ole_advise) == 0x38 && offsetof(MfcOleServerItem, ole_object_part) == 0x74,
               "x86 COleServerItem");

// 項目狀態（COleClientItem::ItemState）與項目虛擬表槽位。
enum {
    client_item_empty = 0, client_item_loaded = 1, client_item_open = 2, client_item_active = 3,
    client_item_active_ui = 4,
};

// OLE_NOTIFICATION（MFC 項目通知碼）。
enum {
    ole_notify_changed = 0, ole_notify_saved = 1, ole_notify_closed = 2, ole_notify_renamed = 3,
    ole_notify_changed_state = 4, ole_notify_changed_aspect = 5,
};

enum {
    doc_item_slot_is_blank = 22,
    client_item_slot_release = 24,
    client_item_slot_do_verb = 25,
    client_item_slot_on_change = 29,
    client_item_slot_on_deactivate_ui = 34,
    client_item_slot_on_deactivate = 40,
    client_item_slot_commit_item = 57,
    server_item_slot_on_update = 24,
};

#define DOC_ITEM_SLOT(item, slot) (((void *const *)*(void *const *)(item))[slot])

static BOOL doc_item_is_blank(const void *item) {
    return ((BOOL(MFC_THISCALL *)(const void *))DOC_ITEM_SLOT(item, doc_item_slot_is_blank))(item);
}

// ---- 文件版面與虛擬表 ----

typedef struct MfcOleDocument {
    MfcDocument base;
    MfcList items;
    DWORD next_item_number;
    BOOL last_visible, compound_file;
    IStorage *root_storage;
    BOOL same_as_load, remember;
    MfcString storage_name;
    DVTARGETDEVICE *print_device;
} MfcOleDocument;

_Static_assert(sizeof(MfcOleDocument) == 276 && offsetof(MfcOleDocument, items) == 0xd8 &&
                   offsetof(MfcOleDocument, root_storage) == 0x100 && offsetof(MfcOleDocument, print_device) == 0x110,
               "x86 COleDocument");

typedef struct MfcOleLinkingDoc {
    MfcOleDocument base;
    MfcOleObjectFactory *factory;
    BOOL defer_errors;
    MfcException *last_exception;
    DWORD registration;
    IMoniker *rot_moniker;
    MfcString moniker_path;
    BOOL visible_lock;
    const void *persist_file_part, *item_container_part;
} MfcOleLinkingDoc;

_Static_assert(sizeof(MfcOleLinkingDoc) == 312 && offsetof(MfcOleLinkingDoc, moniker_path) == 0x128 &&
                   offsetof(MfcOleLinkingDoc, persist_file_part) == 0x130,
               "x86 COleLinkingDoc");

typedef struct MfcOleServerDoc {
    MfcOleLinkingDoc base;
    IOleClientSite *client_site;
    MfcString host_object;
    BOOL container_visible, closing;
    MfcOleServerItem *embedded_item;
    MfcFrameWindow *in_place_frame;
    MfcWindow *original_parent;
    DWORD original_style, original_ex_style;
    MfcCommandTarget *doc_object_server;
    const void *persist_storage_part, *ole_object_part, *data_object_part, *in_place_object_part,
        *in_place_active_part;
} MfcOleServerDoc;

_Static_assert(sizeof(MfcOleServerDoc) == 372 && offsetof(MfcOleServerDoc, embedded_item) == 0x148 &&
                   offsetof(MfcOleServerDoc, doc_object_server) == 0x15c &&
                   offsetof(MfcOleServerDoc, persist_storage_part) == 0x160,
               "x86 COleServerDoc");

typedef struct MfcOleDocumentVtable MfcOleDocumentVtable;
struct MfcOleDocumentVtable {
    MfcDocumentVtable document;
    // COleDocument（槽 70～81）
    MfcOleClientItem *(MFC_THISCALL *get_in_place_active_item)(MfcOleDocument *, MfcWindow *);
    POSITION (MFC_THISCALL *get_start_position)(const MfcOleDocument *);
    MfcDocItem *(MFC_THISCALL *get_next_item)(const MfcOleDocument *, POSITION *);
    void (MFC_THISCALL *add_item)(MfcOleDocument *, MfcDocItem *);
    void (MFC_THISCALL *remove_item)(MfcOleDocument *, MfcDocItem *);
    void (MFC_THISCALL *update_modified_flag)(MfcOleDocument *);
    MfcOleClientItem *(MFC_THISCALL *get_primary_selected_item)(MfcOleDocument *, MfcView *);
    void (MFC_THISCALL *on_show_views)(MfcOleDocument *, BOOL);
    IMoniker *(MFC_THISCALL *get_moniker)(MfcOleDocument *, OLEGETMONIKER);
    IOleItemContainer *(MFC_THISCALL *get_container)(MfcOleDocument *);
    void (MFC_THISCALL *load_from_storage)(MfcOleDocument *);
    void (MFC_THISCALL *save_to_storage)(MfcOleDocument *, void *);
    // COleLinkingDoc（槽 82～84）
    MfcOleServerItem *(MFC_THISCALL *on_get_linked_item)(MfcOleLinkingDoc *, LPCWSTR);
    MfcOleClientItem *(MFC_THISCALL *on_find_embedded_item)(MfcOleLinkingDoc *, LPCWSTR);
    BOOL (MFC_THISCALL *register_if_server_attached)(MfcOleLinkingDoc *, LPCWSTR, BOOL);
    // COleServerDoc（槽 85～105）
    BOOL (MFC_THISCALL *on_update_document)(MfcOleServerDoc *);
    MfcOleServerItem *(MFC_THISCALL *on_get_embedded_item)(MfcOleServerDoc *);
    void (MFC_THISCALL *on_close)(MfcOleServerDoc *, OLECLOSE);
    void (MFC_THISCALL *on_set_host_names)(MfcOleServerDoc *, LPCWSTR, LPCWSTR);
    HRESULT (MFC_THISCALL *on_exec_ole_cmd)(MfcOleServerDoc *, const GUID *, DWORD, DWORD, VARIANT *, VARIANT *);
    MfcCommandTarget *(MFC_THISCALL *get_doc_object_server)(MfcOleServerDoc *, void *);
    void (MFC_THISCALL *on_show_document)(MfcOleServerDoc *, BOOL);
    void (MFC_THISCALL *on_deactivate)(MfcOleServerDoc *);
    void (MFC_THISCALL *on_deactivate_ui)(MfcOleServerDoc *, BOOL);
    void (MFC_THISCALL *on_doc_window_activate)(MfcOleServerDoc *, BOOL);
    void (MFC_THISCALL *on_show_control_bars)(MfcOleServerDoc *, MfcFrameWindow *, BOOL);
    void (MFC_THISCALL *on_set_item_rects)(MfcOleServerDoc *, const RECT *, const RECT *);
    BOOL (MFC_THISCALL *on_reactivate_and_undo)(MfcOleServerDoc *);
    void (MFC_THISCALL *on_frame_window_activate)(MfcOleServerDoc *, BOOL);
    MfcFrameWindow *(MFC_THISCALL *create_in_place_frame)(MfcOleServerDoc *, MfcWindow *);
    void (MFC_THISCALL *destroy_in_place_frame)(MfcOleServerDoc *, MfcFrameWindow *);
    void (MFC_THISCALL *on_resize_border)(MfcOleServerDoc *, const RECT *, IOleInPlaceUIWindow *, BOOL);
    BOOL (MFC_THISCALL *get_file_type_string)(MfcOleServerDoc *, MfcString *);
    void (MFC_THISCALL *on_new_embedding)(MfcOleServerDoc *, IStorage *);
    void (MFC_THISCALL *on_open_embedding)(MfcOleServerDoc *, IStorage *);
    void (MFC_THISCALL *on_save_embedding)(MfcOleServerDoc *, IStorage *);
};

_Static_assert(offsetof(MfcOleDocumentVtable, get_in_place_active_item) == 70 * 4 &&
                   offsetof(MfcOleDocumentVtable, save_to_storage) == 81 * 4 &&
                   offsetof(MfcOleDocumentVtable, register_if_server_attached) == 84 * 4 &&
                   offsetof(MfcOleDocumentVtable, on_save_embedding) == 105 * 4,
               "COleDocument 家族虛擬表槽位");

#define OLE_DOC_VTABLE(document) ((const MfcOleDocumentVtable *)((MfcDocument *)(document))->vtable)

static const WCHAR ole_document_contents[] = {'C', 'o', 'n', 't', 'e', 'n', 't', 's', 0};

static void ole_document_release_root(MfcOleDocument *document) { ole_release(&document->root_storage); }

static IUnknown *ole_document_query(IUnknown *unknown, const GUID *id) {
    void *result = NULL;
    if (unknown && FAILED(unknown->lpVtbl->QueryInterface(unknown, id, &result)))
        result = NULL;
    return result;
}

// ---- COleClientItem 的文件側操作 ----

static void client_item_close(MfcOleClientItem *item, OLECLOSE option) {
    if (item->closing)
        return;
    item->closing = TRUE;
    if (item->object)
        item->last_status = item->object->lpVtbl->Close(item->object, option);
    if (item->locked) {
        OleLockRunning((IUnknown *)item->object, FALSE, TRUE);
        item->locked = FALSE;
    }
    if (item->state != client_item_loaded) {
        if (item->state == client_item_active_ui)
            ((void(MFC_THISCALL *)(void *, BOOL))DOC_ITEM_SLOT(item, client_item_slot_on_deactivate_ui))(item, FALSE);
        if (item->state == client_item_active)
            ((void(MFC_THISCALL *)(void *))DOC_ITEM_SLOT(item, client_item_slot_on_deactivate))(item);
        if (item->state != client_item_loaded) {
            ((void(MFC_THISCALL *)(void *, int, DWORD))DOC_ITEM_SLOT(item, client_item_slot_on_change))(
                item, ole_notify_changed_state, client_item_loaded);
            item->state = client_item_loaded;
        }
    }
    item->closing = FALSE;
}

// COleClientItem::Deactivate：就地停用；物件不支援或失敗時改為關閉（若有變更則儲存）。
void __attribute__((thiscall)) MfcOleClientItemDeactivate(MfcOleClientItem *item) {
    IOleInPlaceObject *in_place = (IOleInPlaceObject *)ole_document_query((IUnknown *)item->object,
                                                                         &IID_IOleInPlaceObject);
    if (in_place) {
        item->last_status = in_place->lpVtbl->InPlaceDeactivate(in_place);
        in_place->lpVtbl->Release(in_place);
        if (SUCCEEDED(item->last_status)) {
            item->state = client_item_loaded;
            return;
        }
    }
    client_item_close(item, OLECLOSE_SAVEIFDIRTY);
}

// COleClientItem::GetInPlaceWindow：只在 UI 作用中回傳伺服器視窗；視窗已消失則關閉項目。
MfcWindow *__attribute__((thiscall)) MfcOleClientItemGetInPlaceWindow(MfcOleClientItem *item) {
    if (item->state != client_item_active_ui)
        return NULL;
    if (item->server_window && !IsWindow(item->server_window)) {
        client_item_close(item, OLECLOSE_SAVEIFDIRTY);
        return NULL;
    }
    return MfcWindowFromHandle(item->server_window);
}

// 未儲存判斷：IsDirty 回傳 S_FALSE 才算乾淨；無法詢問時保守視為已修改。
static BOOL client_item_is_modified(const MfcOleClientItem *item) {
    static const GUID *const kinds[] = {&IID_IPersistStorage, &IID_IPersistStreamInit, &IID_IPersistStream};
    for (size_t index = 0; index < sizeof(kinds) / sizeof(kinds[0]); ++index) {
        IPersistStream *persist = (IPersistStream *)ole_document_query((IUnknown *)item->object, kinds[index]);
        if (!persist)
            continue;
        // IPersistStorage／IPersistStreamInit／IPersistStream 的 IsDirty 都在槽 4。
        const HRESULT dirty = persist->lpVtbl->IsDirty(persist);
        persist->lpVtbl->Release(persist);
        return dirty != S_FALSE;
    }
    return TRUE;
}

// 內嵌項目的子儲存名稱固定為「Embedding <編號>」（與既有複合文件相容）。
static void client_item_name(const MfcOleClientItem *item, WCHAR *buffer, UINT count) {
    static const WCHAR prefix[] = {'E', 'm', 'b', 'e', 'd', 'd', 'i', 'n', 'g', ' ', 0};
    if (!buffer || !count)
        return;
    WCHAR digits[12];
    UINT length = 0;
    DWORD number = item->item_number;
    do {
        digits[length++] = (WCHAR)('0' + number % 10);
        number /= 10;
    } while (number);
    UINT at = 0;
    for (const WCHAR *p = prefix; *p && at + 1 < count; ++p)
        buffer[at++] = *p;
    while (length && at + 1 < count)
        buffer[at++] = digits[--length];
    buffer[at] = 0;
}

// 由 IOleCache 列舉找出第一個帶目標裝置的快取項目（列印外觀）。
static BOOL client_item_print_device_info(MfcOleClientItem *item, IOleCache **cache_out, DVTARGETDEVICE **device_out,
                                          DWORD *connection_out) {
    *cache_out = NULL;
    *device_out = NULL;
    IOleCache *cache = (IOleCache *)ole_document_query((IUnknown *)item->object, &IID_IOleCache);
    if (!cache)
        return FALSE;
    IEnumSTATDATA *list = NULL;
    BOOL found = FALSE;
    if (cache->lpVtbl->EnumCache(cache, &list) == S_OK && list) {
        STATDATA data;
        while (!found && list->lpVtbl->Next(list, 1, &data, NULL) == S_OK) {
            if (data.pAdvSink)
                data.pAdvSink->lpVtbl->Release(data.pAdvSink);
            if (data.formatetc.ptd) {
                found = TRUE;
                *device_out = data.formatetc.ptd;
                if (connection_out)
                    *connection_out = data.dwConnection;
            }
        }
        list->lpVtbl->Release(list);
    }
    if (!found) {
        cache->lpVtbl->Release(cache);
        return FALSE;
    }
    *cache_out = cache;
    return TRUE;
}

static BOOL client_item_target_equal(const DVTARGETDEVICE *first, const DVTARGETDEVICE *second) {
    if (first->tdSize != second->tdSize)
        return FALSE;
    const BYTE *a = (const BYTE *)first, *b = (const BYTE *)second;
    for (DWORD index = 0; index < first->tdSize; ++index)
        if (a[index] != b[index])
            return FALSE;
    return TRUE;
}

// COleClientItem::SetPrintDevice：以列印外觀快取（CF_METAFILEPICT）對應新的目標裝置。
static BOOL client_item_set_print_device(MfcOleClientItem *item, const DVTARGETDEVICE *device) {
    IOleCache *cache = NULL;
    DVTARGETDEVICE *old_device = NULL;
    DWORD connection = 0;
    if (!client_item_print_device_info(item, &cache, &old_device, &connection)) {
        cache = (IOleCache *)ole_document_query((IUnknown *)item->object, &IID_IOleCache);
        if (!cache)
            return FALSE;
    }
    if (!device) {
        if (old_device)
            cache->lpVtbl->Uncache(cache, connection);
        cache->lpVtbl->Release(cache);
        CoTaskMemFree(old_device);
        return TRUE;
    }
    if (old_device && client_item_target_equal(old_device, device)) {
        cache->lpVtbl->Release(cache);
        CoTaskMemFree(old_device);
        return TRUE;
    }
    FORMATETC format = {CF_METAFILEPICT, (DVTARGETDEVICE *)device, DVASPECT_CONTENT, -1, TYMED_MFPICT};
    DWORD new_connection = 0;
    if (cache->lpVtbl->Cache(cache, &format, ADVFCACHE_ONSAVE, &new_connection) != S_OK) {
        cache->lpVtbl->Release(cache);
        CoTaskMemFree(old_device);
        return FALSE;
    }
    if (old_device) {
        cache->lpVtbl->Uncache(cache, connection);
        CoTaskMemFree(old_device);
    }
    cache->lpVtbl->Release(cache);
    return TRUE;
}

// _AfxOleCreateTargetDevice：由 PRINTDLG 的 DEVNAMES／DEVMODE 組出 DVTARGETDEVICE（CoTaskMem）。
static DVTARGETDEVICE *ole_document_create_target_device(const PRINTDLGW *print) {
    if (!print || !print->hDevNames)
        return NULL;
    const DEVNAMES *names = GlobalLock(print->hDevNames);
    if (!names)
        return NULL;
    const DEVMODEW *mode = print->hDevMode ? GlobalLock(print->hDevMode) : NULL;
    const WCHAR *driver = (const WCHAR *)names + names->wDriverOffset;
    const WCHAR *device = (const WCHAR *)names + names->wDeviceOffset;
    const WCHAR *port = (const WCHAR *)names + names->wOutputOffset;
    const DWORD driver_bytes = (DWORD)(wcslen(driver) + 1) * sizeof(WCHAR);
    const DWORD device_bytes = (DWORD)(wcslen(device) + 1) * sizeof(WCHAR);
    const DWORD port_bytes = (DWORD)(wcslen(port) + 1) * sizeof(WCHAR);
    const DWORD mode_bytes = mode ? (DWORD)mode->dmSize + mode->dmDriverExtra : 0;
    const DWORD header = offsetof(DVTARGETDEVICE, tdData);
    const DWORD total = header + driver_bytes + device_bytes + port_bytes + mode_bytes;
    DVTARGETDEVICE *target = CoTaskMemAlloc(total);
    if (target) {
        BYTE *base = (BYTE *)target;
        DWORD at = header;
        target->tdSize = total;
        target->tdDriverNameOffset = (WORD)at;
        mfc_move(base + at, driver, driver_bytes);
        at += driver_bytes;
        target->tdDeviceNameOffset = (WORD)at;
        mfc_move(base + at, device, device_bytes);
        at += device_bytes;
        target->tdPortNameOffset = (WORD)at;
        mfc_move(base + at, port, port_bytes);
        at += port_bytes;
        target->tdExtDevmodeOffset = mode ? (WORD)at : 0;
        if (mode)
            mfc_move(base + at, mode, mode_bytes);
    }
    if (mode)
        GlobalUnlock(print->hDevMode);
    GlobalUnlock(print->hDevNames);
    return target;
}

// ---- COleDocument：項目清單 ----

POSITION __attribute__((thiscall)) MfcOleDocumentGetStartPosition(const MfcOleDocument *document) {
    return (POSITION)document->items.head;
}

MfcDocItem *__attribute__((thiscall)) MfcOleDocumentGetNextItem(const MfcOleDocument *document, POSITION *position) {
    (void)document;
    MfcListNode *node = (MfcListNode *)*position;
    *position = (POSITION)node->next;
    return node->data;
}

void __attribute__((thiscall)) MfcOleDocumentAddItem(MfcOleDocument *document, MfcDocItem *item) {
    MfcObListAddTail(&document->items, item);
    item->document = &document->base;
}

void __attribute__((thiscall)) MfcOleDocumentRemoveItem(MfcOleDocument *document, MfcDocItem *item) {
    POSITION at = MfcObListFind(&document->items, item, NULL);
    if (at)
        MfcObListRemoveAt(&document->items, at);
    item->document = NULL;
}

MfcDocItem *__attribute__((thiscall)) MfcOleDocumentGetNextItemOfKind(const MfcOleDocument *document,
                                                                      POSITION *position,
                                                                      const MfcRuntimeClass *kind) {
    while (*position) {
        MfcDocItem *item = OLE_DOC_VTABLE(document)->get_next_item(document, position);
        if (MfcObjectIsKindOf(item, kind))
            return item;
    }
    return NULL;
}

MfcOleClientItem *__attribute__((thiscall)) MfcOleDocumentGetNextClientItem(const MfcOleDocument *document,
                                                                            POSITION *position) {
    return (MfcOleClientItem *)MfcOleDocumentGetNextItemOfKind(document, position, MfcClassCOleClientItem());
}

MfcOleServerItem *__attribute__((thiscall)) MfcOleDocumentGetNextServerItem(const MfcOleDocument *document,
                                                                            POSITION *position) {
    return (MfcOleServerItem *)MfcOleDocumentGetNextItemOfKind(document, position, MfcClassCOleServerItem());
}

static POSITION ole_document_start(const MfcOleDocument *document) {
    return OLE_DOC_VTABLE(document)->get_start_position(document);
}

BOOL __attribute__((thiscall)) MfcOleDocumentHasBlankItems(const MfcOleDocument *document) {
    POSITION position = ole_document_start(document);
    while (position) {
        MfcDocItem *item = OLE_DOC_VTABLE(document)->get_next_item(document, &position);
        if (doc_item_is_blank(item))
            return TRUE;
    }
    return FALSE;
}

void __attribute__((thiscall)) MfcOleDocumentUpdateModifiedFlag(MfcOleDocument *document) {
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (client_item_is_modified(item)) {
            document->base.vtable->set_modified_flag(&document->base, TRUE);
            return;
        }
    }
}

MfcFrameWindow *__attribute__((thiscall)) MfcOleDocumentGetFirstFrame(MfcOleDocument *document) {
    void *position = document->base.vtable->first_view(&document->base);
    MfcView *view = position ? document->base.vtable->next_view(&document->base, &position) : NULL;
    return view ? MfcWindowGetParentFrame(&view->window) : NULL;
}

MfcOleClientItem *__attribute__((thiscall)) MfcOleDocumentGetInPlaceActiveItem(MfcOleDocument *document,
                                                                               MfcWindow *window) {
    if (!window->vtable->is_frame(window)) {
        MfcFrameWindow *frame = MfcWindowGetParentFrame(window);
        if (frame)
            window = &frame->window;
    }
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (!item->view || (item->state != client_item_active && item->state != client_item_active_ui))
            continue;
        if (&item->view->window == window || (MfcWindow *)MfcWindowGetParentFrame(&item->view->window) == window)
            return item;
    }
    return NULL;
}

MfcOleClientItem *__attribute__((thiscall)) MfcOleDocumentGetPrimarySelectedItem(MfcOleDocument *document,
                                                                                 MfcView *view) {
    const MfcViewVtable *methods = (const MfcViewVtable *)view->window.vtable;
    MfcOleClientItem *selected = NULL;
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (!methods->is_selected(view, item))
            continue;
        if (selected)
            return NULL;
        selected = item;
    }
    return selected;
}

void __attribute__((thiscall)) MfcOleDocumentOnShowViews(MfcOleDocument *document, BOOL visible) {
    (void)document;
    (void)visible;
}

IOleItemContainer *__attribute__((thiscall)) MfcOleDocumentGetContainer(MfcOleDocument *document) {
    (void)document;
    return NULL;
}

IMoniker *__attribute__((thiscall)) MfcOleDocumentGetMoniker(MfcOleDocument *document, OLEGETMONIKER assign) {
    (void)assign;
    if (document_string_empty(&document->base.path_name))
        return NULL;
    IMoniker *moniker = NULL;
    CreateFileMoniker(document_text(&document->base.path_name), &moniker);
    return moniker;
}

void __attribute__((thiscall)) MfcOleDocumentEnableCompoundFile(MfcOleDocument *document, BOOL enable) {
    if (document->root_storage)
        return;
    document->compound_file = enable;
}

// ---- COleDocument：命令、閒置與路徑 ----

BOOL __attribute__((thiscall)) MfcOleDocumentOnCmdMsg(MfcOleDocument *document, UINT id, int code, void *extra,
                                                    MfcCommandHandlerInfo *info) {
    if (code == 0 && ((id >= 0xe210 && id <= 0xe21f) || id == 0xe220)) {
        if (id == 0xe220)
            id = 0xe210;
        MfcThreadState *thread = current_thread_state();
        MfcView *view = thread ? (MfcView *)thread->routing_view : NULL;
        MfcOleClientItem *item = view ? OLE_DOC_VTABLE(document)->get_primary_selected_item(document, view) : NULL;
        if (item) {
            if (info) {
                info->target = &document->base.target;
                return TRUE;
            }
            MfcWinApp *app = current_app();
            MfcCommandTargetBeginWaitCursor((MfcCommandTarget *)app);
            ((BOOL(MFC_THISCALL *)(void *, LONG, MfcView *, MSG *))DOC_ITEM_SLOT(item, client_item_slot_do_verb))(
                item, (LONG)(id - 0xe210), view, NULL);
            MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
            return TRUE;
        }
    }
    return MfcDocumentOnCmdMsg(&document->base, id, code, extra, info);
}

void __attribute__((thiscall)) MfcOleDocumentOnIdle(MfcOleDocument *document) {
    if (MfcDocumentIsSearchAndOrganizeHandler(&document->base))
        return;
    MfcDocumentOnIdle(&document->base);
    BOOL visible = FALSE;
    void *position = document->base.vtable->first_view(&document->base);
    while (position) {
        MfcView *view = document->base.vtable->next_view(&document->base, &position);
        MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
        if (!frame)
            AfxThrowInvalidArgException();
        if (GetWindowLongW(frame->window.handle, GWL_STYLE) & WS_VISIBLE) {
            visible = TRUE;
            break;
        }
    }
    if (visible != document->last_visible) {
        OLE_DOC_VTABLE(document)->on_show_views(document, visible);
        document->last_visible = visible;
    }
}

void __attribute__((thiscall)) MfcOleDocumentSetPathName(MfcOleDocument *document, LPCWSTR path, BOOL add_to_mru) {
    document->same_as_load = AfxComparePath(document_text(&document->storage_name), path);
    MfcDocumentSetPathName(&document->base, path, add_to_mru);
    MfcString converted = {0};
    const WCHAR *application = mfc_app_text_to_wide(&converted, AfxGetModuleState()->application_name);
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (!item->object) {
            mfc_app_text_release(&converted);
            AfxThrowInvalidArgException();
        }
        item->object->lpVtbl->SetHostNames(item->object, application, document_text(&document->base.title));
    }
    mfc_app_text_release(&converted);
}

BOOL __attribute__((thiscall)) MfcOleDocumentDoSave(MfcOleDocument *document, LPCWSTR path, BOOL replace) {
    const BOOL remember = document->remember;
    document->remember = replace;
    const BOOL result = MfcDocumentDoSave(&document->base, path, replace);
    document->remember = remember;
    return result;
}

void __attribute__((thiscall)) MfcOleDocumentPreCloseFrame(MfcOleDocument *document, MfcFrameWindow *frame) {
    MfcOleClientItem *item = OLE_DOC_VTABLE(document)->get_in_place_active_item(document, &frame->window);
    if (item) {
        MfcOleClientItemDeactivate(item);
        client_item_close(item, OLECLOSE_NOSAVE);
    }
}

BOOL __attribute__((thiscall)) MfcOleDocumentApplyPrintDevice(MfcOleDocument *document, const DVTARGETDEVICE *device) {
    DVTARGETDEVICE *copy = NULL;
    if (device) {
        copy = ole_copy_target_device(device);
        if (!copy)
            return FALSE;
    }
    CoTaskMemFree(document->print_device);
    document->print_device = copy;
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL)
        client_item_set_print_device(item, copy);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcOleDocumentApplyPrintDeviceDialog(MfcOleDocument *document, const PRINTDLGW *print) {
    DVTARGETDEVICE *device = print ? ole_document_create_target_device(print) : NULL;
    const BOOL result = MfcOleDocumentApplyPrintDevice(document, device);
    CoTaskMemFree(device);
    return result;
}

// ---- COleDocument：序列化與儲存設施 ----

void __attribute__((thiscall)) MfcOleDocumentSerialize(MfcOleDocument *document, MfcArchive *archive) {
    if (!(archive->mode & 1)) {
        LONG count = 0;
        POSITION position = ole_document_start(document);
        while (position) {
            MfcDocItem *item = OLE_DOC_VTABLE(document)->get_next_item(document, &position);
            if (!doc_item_is_blank(item))
                ++count;
        }
        MfcArchiveWrite(archive, &count, sizeof(count));
        position = ole_document_start(document);
        while (position) {
            MfcDocItem *item = OLE_DOC_VTABLE(document)->get_next_item(document, &position);
            if (!doc_item_is_blank(item))
                MfcArchiveWriteObject(archive, item);
        }
        return;
    }
    LONG count = 0;
    if (MfcArchiveRead(archive, &count, sizeof(count)) != sizeof(count))
        AfxThrowArchiveException(3, NULL);
    while (count-- > 0)
        MfcArchiveReadObject(archive, MfcClassCDocItem());
}

void __attribute__((thiscall)) MfcOleDocumentCommitItems(MfcOleDocument *document, BOOL success, IStorage *new_storage) {
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (item->need_commit && new_storage) {
            if (item->new_storage)
                item->new_storage->lpVtbl->Release(item->new_storage);
            item->new_storage = new_storage;
            new_storage->lpVtbl->AddRef(new_storage);
        }
        ((void(MFC_THISCALL *)(void *, BOOL))DOC_ITEM_SLOT(item, client_item_slot_commit_item))(item, success);
    }
}

void __attribute__((thiscall)) MfcOleDocumentDeleteContents(MfcOleDocument *document) {
    POSITION position = ole_document_start(document);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (!item->object)
            continue;
        ((void(MFC_THISCALL *)(void *, OLECLOSE))DOC_ITEM_SLOT(item, client_item_slot_release))(item, OLECLOSE_NOSAVE);
        OLE_DOC_VTABLE(document)->remove_item(document, &item->item);
        MfcCommandTargetInternalRelease(&item->item.target);
    }
    if (MfcDocumentIsSearchAndOrganizeHandler(&document->base))
        ole_document_release_root(document);
}

// 「Contents」串流失敗時：找不到串流視為格式錯誤，其餘依檔案例外回報。
static void __attribute__((noreturn)) ole_document_throw_stream(const MfcFileException *failure) {
    if (failure->cause == 2)
        AfxThrowArchiveException(7, NULL);
    AfxThrowFileException(failure->cause, failure->os_error, NULL);
}

typedef struct OleStorageTransfer {
    MfcOleDocument *document;
    MfcOleStreamFile *file;
    MfcArchive *archive;
    void *object;
    BOOL loading;
} OleStorageTransfer;

static void ole_storage_transfer_guarded(void *context) {
    OleStorageTransfer *call = context;
    if (!call->loading || call->file->base.vtable->get_length(&call->file->base) != 0) {
        if (call->object)
            object_serialize(call->object, call->archive);
        else
            object_serialize(call->document, call->archive);
    }
    MfcArchiveFlush(call->archive);
    call->archive->file = NULL;
    call->file->base.vtable->close(&call->file->base);
    if (!call->loading) {
        const HRESULT result = call->document->root_storage->lpVtbl->Commit(call->document->root_storage,
                                                                            STGC_ONLYIFCURRENT);
        if (result != S_OK)
            AfxThrowOleException(result);
    }
}

static void ole_document_transfer_storage(MfcOleDocument *document, void *object, BOOL loading) {
    MfcOleStreamFile file;
    MfcOleStreamFileConstruct(&file, NULL);
    MfcFileException failure = {.cause = 0, .os_error = -1};
    BOOL opened;
    if (loading) {
        opened = MfcOleStreamFileOpenStream(&file, document->root_storage, ole_document_contents,
                                            STGM_SHARE_EXCLUSIVE | STGM_READ, &failure.base);
        if (!opened)
            opened = MfcOleStreamFileCreateStream(&file, document->root_storage, ole_document_contents,
                                                  STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READ, &failure.base);
    } else {
        opened = MfcOleStreamFileCreateStream(&file, document->root_storage, ole_document_contents,
                                              STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READWRITE, &failure.base);
    }
    if (!opened) {
        MfcOleStreamFileDestruct(&file);
        ole_document_throw_stream(&failure);
    }
    MfcArchive archive;
    MfcArchiveConstruct(&archive, &file.base, loading ? 3 : 2, 0x1000, NULL);
    archive.document = document;
    archive.force_flat = FALSE;
    OleStorageTransfer call = {document, &file, &archive, object, loading};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(ole_storage_transfer_guarded, &call, &throw_info);
    if (exception) {
        archive.file = NULL;
        file.base.vtable->abort(&file.base);
        if (loading)
            document->base.vtable->delete_contents(&document->base);
        else
            MfcOleDocumentCommitItems(document, FALSE, NULL);
    }
    MfcArchiveDestruct(&archive);
    MfcOleStreamFileDestruct(&file);
    if (exception)
        mfc_rethrow(exception, throw_info);
}

void __attribute__((thiscall)) MfcOleDocumentSaveToStorage(MfcOleDocument *document, void *object) {
    ole_document_transfer_storage(document, object, FALSE);
}

void __attribute__((thiscall)) MfcOleDocumentLoadFromStorage(MfcOleDocument *document) {
    ole_document_transfer_storage(document, NULL, TRUE);
}

BOOL __attribute__((thiscall)) MfcOleDocumentOnNewDocument(MfcOleDocument *document) {
    if (!MfcDocumentOnNewDocument(&document->base))
        return FALSE;
    if (document->compound_file && !document->base.embedded) {
        ole_document_release_root(document);
        IStorage *storage = NULL;
        if (FAILED(StgCreateDocfile(NULL, STGM_DELETEONRELEASE | STGM_SHARE_EXCLUSIVE | STGM_CREATE |
                                              STGM_TRANSACTED | STGM_READWRITE,
                                    0, &storage)))
            return FALSE;
        document->root_storage = storage;
    }
    return TRUE;
}

typedef struct OleDocumentOpen {
    MfcOleDocument *document;
    LPCWSTR path;
} OleDocumentOpen;

static void ole_document_open_guarded(void *context) {
    OleDocumentOpen *call = context;
    MfcOleDocument *document = call->document;
    if (!document->root_storage) {
        IStorage *storage = NULL;
        HRESULT result;
        if (StgIsStorageFile(call->path) == S_FALSE) {
            result = StgCreateDocfile(call->path, STGM_CONVERT | STGM_TRANSACTED | STGM_SHARE_DENY_WRITE | STGM_READWRITE,
                                      0, &storage);
        } else {
            result = StgOpenStorage(call->path, NULL, STGM_TRANSACTED | STGM_SHARE_DENY_WRITE | STGM_READWRITE, NULL, 0,
                                    &storage);
            if (FAILED(result))
                result = StgOpenStorage(call->path, NULL, STGM_TRANSACTED | STGM_READ, NULL, 0, &storage);
            if (FAILED(result))
                result = StgOpenStorage(call->path, NULL, STGM_PRIORITY, NULL, 0, &storage);
        }
        if (FAILED(result))
            AfxThrowOleException(result);
        document->root_storage = storage;
    }
    OLE_DOC_VTABLE(document)->load_from_storage(document);
    document->base.vtable->set_modified_flag(&document->base, FALSE);
}

BOOL __attribute__((thiscall)) MfcOleDocumentOnOpenDocument(MfcOleDocument *document, LPCWSTR path) {
    if (!document->compound_file && !document->root_storage)
        return MfcDocumentOnOpenDocument(&document->base, path);
    document->base.vtable->is_modified(&document->base);
    if (path) {
        document->base.vtable->delete_contents(&document->base);
        ole_document_release_root(document);
    }
    document->base.vtable->set_modified_flag(&document->base, TRUE);
    OleDocumentOpen call = {document, path};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(ole_document_open_guarded, &call, &throw_info);
    BOOL result = TRUE;
    if (exception) {
        document->base.vtable->delete_contents(&document->base);
        ole_document_release_root(document);
        if (!path)
            mfc_rethrow(exception, throw_info);
        document_report(&document->base, path, exception, FALSE, mfc_idp_failed_to_open_doc);
        MfcExceptionDelete(exception);
        result = FALSE;
    }
    string_assign_pointer(&document->base.path_name, path);
    string_assign_pointer(&document->storage_name, path);
    return result;
}

typedef struct OleDocumentSave {
    MfcOleDocument *document;
    LPCWSTR path;
    IStorage *original;
} OleDocumentSave;

static void ole_document_save_guarded(void *context) {
    OleDocumentSave *call = context;
    MfcOleDocument *document = call->document;
    if (call->path && !document->same_as_load) {
        call->original = document->root_storage;
        document->root_storage = NULL;
        IStorage *storage = NULL;
        const HRESULT result = StgCreateDocfile(call->path, STGM_CREATE | STGM_TRANSACTED | STGM_SHARE_DENY_WRITE |
                                                                STGM_READWRITE,
                                                0, &storage);
        if (result != S_OK)
            AfxThrowOleException(result);
        document->root_storage = storage;
    }
    OLE_DOC_VTABLE(document)->save_to_storage(document, NULL);
    if (!call->path)
        return;
    MfcOleDocumentCommitItems(document, document->remember && !document->same_as_load, NULL);
    if (document->remember) {
        document->base.vtable->set_modified_flag(&document->base, FALSE);
        string_assign_pointer(&document->base.path_name, call->path);
        string_assign_pointer(&document->storage_name, call->path);
    }
    if (!document->same_as_load) {
        if (document->remember) {
            if (call->original)
                call->original->lpVtbl->Release(call->original);
        } else {
            ole_document_release_root(document);
            document->root_storage = call->original;
        }
        call->original = NULL;
    }
}

BOOL __attribute__((thiscall)) MfcOleDocumentOnSaveDocument(MfcOleDocument *document, LPCWSTR path) {
    if (!document->compound_file && !document->root_storage)
        return MfcDocumentOnSaveDocument(&document->base, path);
    if (path)
        document->same_as_load = AfxComparePath(document_text(&document->base.path_name), path);
    OleDocumentSave call = {document, path, NULL};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(ole_document_save_guarded, &call, &throw_info);
    BOOL result = TRUE;
    if (exception) {
        if (call.original) {
            ole_document_release_root(document);
            document->root_storage = call.original;
        }
        if (!path) {
            document->same_as_load = TRUE;
            document->remember = TRUE;
            mfc_rethrow(exception, throw_info);
        }
        document_report(&document->base, path, exception, TRUE, mfc_idp_failed_to_save_doc);
        MfcExceptionDelete(exception);
        result = FALSE;
    }
    document->same_as_load = TRUE;
    document->remember = TRUE;
    return result;
}

void __attribute__((thiscall)) MfcOleDocumentOnCloseDocument(MfcOleDocument *document) {
    if (MfcDocumentIsSearchAndOrganizeHandler(&document->base) && !document->base.final_release)
        return;
    const BOOL auto_delete = document->base.auto_delete;
    document->base.auto_delete = FALSE;
    MfcDocumentOnCloseDocument(&document->base);
    ole_document_release_root(document);
    if (auto_delete)
        document->base.vtable->destroy(&document->base, 1);
}

BOOL __attribute__((thiscall)) MfcOleDocumentSaveModified(MfcOleDocument *document) {
    if (InSendMessage()) {
        POSITION position = ole_document_start(document);
        MfcOleClientItem *item;
        while ((item = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
            const HRESULT status = item->object ? item->object->lpVtbl->IsUpToDate(item->object) : S_OK;
            if (status == OLE_E_NOTRUNNING || SUCCEEDED(status))
                continue;
            MfcString name, prompt;
            MfcStringInit(&name);
            MfcStringInit(&prompt);
            if (document_string_empty(&document->base.path_name))
                string_load_id(&name, 0xf003, string_wide);
            else
                string_assign(&name, &document->base.path_name, string_wide);
            const WCHAR *argument = document_text(&name);
            MfcAfxFormatStringsResource(&prompt, 0xf18e, &argument, 1);
            const int answer = MfcAfxMessageBoxText(document_text(&prompt), MB_OKCANCEL | MB_DEFBUTTON2, 0xf18e);
            MfcStringDestroy(&prompt);
            MfcStringDestroy(&name);
            return answer == IDOK;
        }
    }
    OLE_DOC_VTABLE(document)->update_modified_flag(document);
    return MfcDocumentSaveModified(&document->base);
}

typedef struct OleDocumentStreamLoad {
    MfcOleDocument *document;
    MfcArchive *archive;
    IStorage **storage;
    ILockBytes *bytes;
} OleDocumentStreamLoad;

static void ole_document_stream_flat_guarded(void *context) {
    OleDocumentStreamLoad *call = context;
    object_serialize(call->document, call->archive);
    MfcArchiveFlush(call->archive);
    call->archive->file = NULL;
}

static void ole_document_stream_compound_guarded(void *context) {
    OleDocumentStreamLoad *call = context;
    IStorage *storage = NULL;
    const HRESULT result = StgOpenStorageOnILockBytes(call->bytes, NULL, STGM_PRIORITY, NULL, 0, &storage);
    if (FAILED(result))
        AfxThrowOleException(result);
    ole_document_release_root(call->document);
    call->document->root_storage = storage;
    OLE_DOC_VTABLE(call->document)->load_from_storage(call->document);
}

HRESULT __attribute__((thiscall)) MfcOleDocumentOnLoadDocumentFromStream(MfcOleDocument *document, IStream *stream,
                                                                       DWORD mode) {
    (void)mode;
    if (!stream)
        return E_INVALIDARG;
    if (!document->compound_file) {
        MfcOleStreamFile file;
        MfcOleStreamFileConstruct(&file, NULL);
        file.stream = stream;
        file.base.close_on_delete = FALSE;
        MfcArchive archive;
        MfcArchiveConstruct(&archive, &file.base, 1, 0x1000, NULL);
        archive.document = document;
        archive.force_flat = FALSE;
        OleDocumentStreamLoad call = {document, &archive, NULL, NULL};
        MfcException *exception = mfc_call_guarded(ole_document_stream_flat_guarded, &call, NULL);
        HRESULT result = S_OK;
        if (exception) {
            MfcExceptionDelete(exception);
            archive.file = NULL;
            result = E_FAIL;
        }
        MfcArchiveDestruct(&archive);
        file.stream = NULL;
        MfcOleStreamFileDestruct(&file);
        return result;
    }
    // 複合文件：整段讀入可成長的全域記憶體，再以 ILockBytes 開成儲存設施。
    STATSTG stat;
    ULONG size = 0;
    if (SUCCEEDED(stream->lpVtbl->Stat(stream, &stat, STATFLAG_NONAME)) && !stat.cbSize.HighPart)
        size = stat.cbSize.LowPart;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size ? size : 1);
    if (!memory)
        return E_OUTOFMEMORY;
    BYTE *data = GlobalLock(memory);
    ULONG total = 0;
    while (total < size) {
        ULONG read = 0;
        if (FAILED(stream->lpVtbl->Read(stream, data + total, size - total, &read)) || !read)
            break;
        total += read;
    }
    GlobalUnlock(memory);
    ILockBytes *bytes = NULL;
    if (FAILED(CreateILockBytesOnHGlobal(memory, TRUE, &bytes))) {
        GlobalFree(memory);
        return E_FAIL;
    }
    OleDocumentStreamLoad call = {document, NULL, NULL, bytes};
    MfcException *exception = mfc_call_guarded(ole_document_stream_compound_guarded, &call, NULL);
    HRESULT result = S_OK;
    if (exception) {
        MfcExceptionDelete(exception);
        result = E_FAIL;
    }
    bytes->lpVtbl->Release(bytes);
    return result;
}

// ---- COleDocument：建構與解構 ----

static void ole_document_initialize(MfcOleDocument *document) {
    MfcPtrListConstruct(&document->items, 10);
    MfcStringInit(&document->storage_name);
    document->next_item_number = 1;
    document->last_visible = FALSE;
    document->remember = TRUE;
    document->same_as_load = TRUE;
    document->root_storage = NULL;
    document->print_device = NULL;
    document->compound_file = FALSE;
    InterlockedIncrement(&AfxGetModuleState()->object_count);
}

static void ole_document_finalize(MfcOleDocument *document) {
    POSITION position = ole_document_start(document);
    while (position) {
        MfcDocItem *item = OLE_DOC_VTABLE(document)->get_next_item(document, &position);
        item->target.vtable->destroy(&item->target, 1);
    }
    ole_document_release_root(document);
    CoTaskMemFree(document->print_device);
    document->print_device = NULL;
    AfxOleUnlockApp();
    MfcStringDestroy(&document->storage_name);
    MfcObListRemoveAll(&document->items);
}

// ---- COleLinkingDoc：執行中物件表（ROT）登錄與延遲錯誤 ----

static IUnknown *linking_doc_unknown(MfcOleLinkingDoc *document) {
    return MfcCommandTargetGetInterface(&document->base.base.target, &IID_IUnknown);
}

void __attribute__((thiscall)) MfcOleLinkingDocRevoke(MfcOleLinkingDoc *document) {
    if (document->registration) {
        IRunningObjectTable *table = NULL;
        if (SUCCEEDED(GetRunningObjectTable(0, &table)) && table) {
            table->lpVtbl->Revoke(table, document->registration);
            table->lpVtbl->Release(table);
        }
        document->registration = 0;
    }
    ole_release(&document->rot_moniker);
    string_assign_pointer(&document->moniker_path, NULL);
}

BOOL __attribute__((thiscall)) MfcOleLinkingDocRegister(MfcOleLinkingDoc *document, MfcOleObjectFactory *factory,
                                                      LPCWSTR path) {
    BOOL result = TRUE;
    document->factory = factory;
    ole_release(&document->rot_moniker);
    string_assign_pointer(&document->moniker_path, NULL);
    if (path && FAILED(CreateFileMoniker(path, &document->rot_moniker))) {
        document->rot_moniker = NULL;
        result = FALSE;
    }
    if (document->rot_moniker) {
        IRunningObjectTable *table = NULL;
        if (FAILED(GetRunningObjectTable(0, &table)) || !table) {
            result = FALSE;
        } else {
            IUnknown *running = NULL;
            if (table->lpVtbl->GetObject(table, document->rot_moniker, &running) == S_OK) {
                if (running)
                    running->lpVtbl->Release(running);
                table->lpVtbl->Release(table);
                ole_release(&document->rot_moniker);
                return FALSE;
            }
            const HRESULT registered = table->lpVtbl->Register(table, 0, linking_doc_unknown(document),
                                                               document->rot_moniker, &document->registration);
            table->lpVtbl->Release(table);
            string_assign_pointer(&document->moniker_path, path);
            result = result && registered == S_OK;
        }
    }
    POSITION position = ole_document_start(&document->base);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(&document->base, &position)) != NULL) {
        if (item->moniker && item->object)
            item->object->lpVtbl->SetMoniker(item->object, OLEWHICHMK_CONTAINER, document->rot_moniker);
    }
    return result;
}

BOOL __attribute__((thiscall)) MfcOleLinkingDocRegisterIfServerAttached(MfcOleLinkingDoc *document, LPCWSTR path,
                                                                      BOOL message) {
    MfcDocTemplate *document_template = document->base.base.doc_template;
    if (!document_template)
        return TRUE;
    MfcOleObjectFactory *factory = document_template->attached_factory;
    if (!factory)
        return TRUE;
    document->factory = factory;
    if (MfcOleLinkingDocRegister(document, factory, path))
        return TRUE;
    if (message)
        document->base.base.vtable->report_save_load_exception(&document->base.base, path, NULL, FALSE, 0xf185);
    return FALSE;
}

void __attribute__((thiscall)) MfcOleLinkingDocLockExternal(MfcOleLinkingDoc *document, BOOL lock, BOOL remove_refs) {
    CoLockObjectExternal(linking_doc_unknown(document), lock, remove_refs);
    if (lock && !document_string_empty(&document->base.base.path_name)) {
        MfcOleLinkingDocRevoke(document);
        OLE_DOC_VTABLE(document)->register_if_server_attached(document, document_text(&document->base.base.path_name),
                                                              FALSE);
    }
}

void __attribute__((thiscall)) MfcOleLinkingDocUpdateVisibleLock(MfcOleLinkingDoc *document, BOOL visible,
                                                               BOOL remove_refs) {
    if (visible == document->visible_lock)
        return;
    InterlockedIncrement(&document->base.base.target.refs);
    document->visible_lock = visible;
    MfcOleLinkingDocLockExternal(document, visible, remove_refs);
    MfcCommandTargetInternalRelease(&document->base.base.target);
}

void __attribute__((thiscall)) MfcOleLinkingDocBeginDeferErrors(MfcOleLinkingDoc *document) {
    ++document->defer_errors;
}

HRESULT __attribute__((thiscall)) MfcOleLinkingDocEndDeferErrors(MfcOleLinkingDoc *document, HRESULT status) {
    --document->defer_errors;
    MfcException *exception = document->last_exception;
    if (exception) {
        if (status == S_OK)
            status = MfcOleExceptionProcess(exception);
        ++exception->auto_delete;
        document->last_exception = NULL;
        MfcExceptionDelete(exception);
    }
    return status;
}

// 延遲期間只保存例外（暫時取消自動刪除），由 EndDeferErrors 轉成 HRESULT 回給容器。
void __attribute__((thiscall)) MfcOleLinkingDocReportSaveLoadException(MfcOleLinkingDoc *document, LPCWSTR path,
                                                                     MfcException *exception, BOOL saving,
                                                                     UINT prompt) {
    if (!document->defer_errors) {
        MfcDocumentReportSaveLoadException(&document->base.base, path, exception, saving, prompt);
        return;
    }
    MfcException *previous = document->last_exception;
    if (previous && previous != exception) {
        ++previous->auto_delete;
        MfcExceptionDelete(previous);
    }
    if (exception && previous != exception)
        --exception->auto_delete;
    document->last_exception = exception;
}

// ---- COleLinkingDoc：文件覆寫 ----

BOOL __attribute__((thiscall)) MfcOleLinkingDocOnNewDocument(MfcOleLinkingDoc *document) {
    MfcOleLinkingDocRevoke(document);
    OLE_DOC_VTABLE(document)->register_if_server_attached(document, NULL, TRUE);
    if (!MfcOleDocumentOnNewDocument(&document->base))
        return FALSE;
    if (!MfcDocumentIsSearchAndOrganizeHandler(&document->base.base))
        AfxOleSetUserCtrl(TRUE);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcOleLinkingDocOnOpenDocument(MfcOleLinkingDoc *document, LPCWSTR path) {
    MfcOleLinkingDocRevoke(document);
    OLE_DOC_VTABLE(document)->register_if_server_attached(document, path, FALSE);
    if (!MfcOleDocumentOnOpenDocument(&document->base, path)) {
        MfcOleLinkingDocRevoke(document);
        return FALSE;
    }
    // 由殼層列印或 DDE 開啟時不交給使用者掌控，結束列印後應用程式可自行關閉。
    MfcWinApp *app = current_app();
    MfcCommandLineInfo *info = app ? app->command_info : NULL;
    if (!info || (info->command != 4 && info->command != 2))
        AfxOleSetUserCtrl(TRUE);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcOleLinkingDocOnSaveDocument(MfcOleLinkingDoc *document, LPCWSTR path) {
    const BOOL remember = document->base.remember;
    if (!MfcOleDocumentOnSaveDocument(&document->base, path))
        return FALSE;
    if (remember) {
        if (!path)
            string_atl_throw(E_FAIL);
        if (wcscmp(document_text(&document->moniker_path), path) != 0) {
            MfcOleLinkingDocRevoke(document);
            OLE_DOC_VTABLE(document)->register_if_server_attached(document, path, TRUE);
        }
    }
    return TRUE;
}

void __attribute__((thiscall)) MfcOleLinkingDocOnCloseDocument(MfcOleLinkingDoc *document) {
    if (MfcDocumentIsSearchAndOrganizeHandler(&document->base.base) && !document->base.base.final_release)
        return;
    InterlockedIncrement(&document->base.base.target.refs);
    MfcOleLinkingDocUpdateVisibleLock(document, FALSE, FALSE);
    MfcOleLinkingDocRevoke(document);
    if (document->visible_lock) {
        document->visible_lock = FALSE;
        MfcOleLinkingDocLockExternal(document, FALSE, FALSE);
    }
    const BOOL auto_delete = document->base.base.auto_delete;
    document->base.base.auto_delete = FALSE;
    MfcOleDocumentOnCloseDocument(&document->base);
    InterlockedDecrement(&document->base.base.target.refs);
    if (auto_delete)
        document->base.base.vtable->destroy(&document->base.base, 1);
}

IMoniker *__attribute__((thiscall)) MfcOleLinkingDocGetMoniker(MfcOleLinkingDoc *document, OLEGETMONIKER assign) {
    if (document_string_empty(&document->moniker_path))
        return MfcOleDocumentGetMoniker(&document->base, assign);
    IMoniker *moniker = NULL;
    CreateFileMoniker(document_text(&document->moniker_path), &moniker);
    return moniker;
}

IOleItemContainer *__attribute__((thiscall)) MfcOleLinkingDocGetContainer(MfcOleLinkingDoc *document) {
    void *container = NULL;
    MfcCommandTargetInternalQuery(&document->base.base.target, &IID_IOleItemContainer, &container);
    return container;
}

void __attribute__((thiscall)) MfcOleLinkingDocSaveToStorage(MfcOleLinkingDoc *document, void *object) {
    if (document->factory)
        WriteClassStg(document->base.root_storage, &document->factory->clsid);
    MfcOleDocumentSaveToStorage(&document->base, object);
}

void __attribute__((thiscall)) MfcOleLinkingDocOnShowViews(MfcOleLinkingDoc *document, BOOL visible) {
    if (visible)
        MfcOleLinkingDocUpdateVisibleLock(document, visible, TRUE);
}

MfcOleClientItem *__attribute__((thiscall)) MfcOleLinkingDocOnFindEmbeddedItem(MfcOleLinkingDoc *document,
                                                                               LPCWSTR name) {
    POSITION position = ole_document_start(&document->base);
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(&document->base, &position)) != NULL) {
        WCHAR item_name[21];
        client_item_name(item, item_name, 21);
        if (name && lstrcmpW(item_name, name) == 0)
            return item;
    }
    return NULL;
}

MfcOleServerItem *__attribute__((thiscall)) MfcOleLinkingDocOnGetLinkedItem(MfcOleLinkingDoc *document,
                                                                            LPCWSTR name) {
    (void)document;
    (void)name;
    return NULL;
}

// ---- COleLinkingDoc::XPersistFile ----

OLE_PART_UNKNOWN(linking_file, MfcOleLinkingDoc, persist_file_part)

#define LINKING_FROM_FILE(part) OLE_OWNER(MfcOleLinkingDoc, part, persist_file_part)
#define LINKING_FROM_CONTAINER(part) OLE_OWNER(MfcOleLinkingDoc, part, item_container_part)

HRESULT WINAPI MfcOleLinkingDocFileGetClassID(void *part, CLSID *clsid) {
    MfcOleLinkingDoc *document = LINKING_FROM_FILE(part);
    if (!document->factory) {
        *clsid = GUID_NULL;
        return E_FAIL;
    }
    *clsid = document->factory->clsid;
    return S_OK;
}

HRESULT WINAPI MfcOleLinkingDocFileIsDirty(void *part) {
    MfcOleLinkingDoc *document = LINKING_FROM_FILE(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    const BOOL modified = document->base.base.vtable->is_modified(&document->base.base);
    MfcRestoreState(&scope);
    return modified ? S_OK : S_FALSE;
}

typedef struct LinkingFileCall {
    MfcOleLinkingDoc *document;
    LPCWSTR name;
    BOOL user;
    HRESULT status;
} LinkingFileCall;

static void linking_file_load_guarded(void *context) {
    LinkingFileCall *call = context;
    MfcDocument *document = &call->document->base.base;
    if (!document->vtable->on_open_document(document, call->name)) {
        AfxOleSetUserCtrl(call->user);
        return;
    }
    MfcDocumentSendInitialUpdate(document);
    document->vtable->set_path_name(document, call->name, FALSE);
    AfxOleSetUserCtrl(call->user);
    call->status = S_OK;
}

HRESULT WINAPI MfcOleLinkingDocFileLoad(void *part, LPCOLESTR name, DWORD mode) {
    (void)mode;
    MfcOleLinkingDoc *document = LINKING_FROM_FILE(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    MfcOleLinkingDocBeginDeferErrors(document);
    LinkingFileCall call = {document, name, AfxOleGetUserCtrl(), E_FAIL};
    MfcException *exception = mfc_call_guarded(linking_file_load_guarded, &call, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    const HRESULT result = MfcOleLinkingDocEndDeferErrors(document, call.status);
    MfcRestoreState(&scope);
    return result;
}

static void linking_file_save_guarded(void *context) {
    LinkingFileCall *call = context;
    MfcDocument *document = &call->document->base.base;
    document->vtable->on_save_document(document, call->name);
    call->status = S_OK;
}

HRESULT WINAPI MfcOleLinkingDocFileSave(void *part, LPCOLESTR name, BOOL remember) {
    MfcOleLinkingDoc *document = LINKING_FROM_FILE(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    MfcOleLinkingDocBeginDeferErrors(document);
    document->base.remember = remember;
    LinkingFileCall call = {document, name, FALSE, E_FAIL};
    MfcException *exception = mfc_call_guarded(linking_file_save_guarded, &call, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        call.status = E_FAIL;
    }
    const HRESULT result = MfcOleLinkingDocEndDeferErrors(document, call.status);
    MfcRestoreState(&scope);
    return result;
}

static void linking_file_rename_guarded(void *context) {
    LinkingFileCall *call = context;
    MfcDocument *document = &call->document->base.base;
    document->vtable->set_path_name(document, call->name, FALSE);
}

HRESULT WINAPI MfcOleLinkingDocFileSaveCompleted(void *part, LPCOLESTR name) {
    MfcOleLinkingDoc *document = LINKING_FROM_FILE(part);
    if (!name)
        return S_OK;
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    LinkingFileCall call = {document, name, FALSE, S_OK};
    MfcException *exception = mfc_call_guarded(linking_file_rename_guarded, &call, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    MfcRestoreState(&scope);
    return S_OK;
}

static HRESULT ole_task_string(const WCHAR *text, LPOLESTR *out) {
    const size_t bytes = (wcslen(text) + 1) * sizeof(WCHAR);
    *out = CoTaskMemAlloc(bytes);
    if (!*out)
        return E_OUTOFMEMORY;
    mfc_move(*out, text, bytes);
    return S_OK;
}

HRESULT WINAPI MfcOleLinkingDocFileGetCurFile(void *part, LPOLESTR *name) {
    if (!name)
        return E_POINTER;
    *name = NULL;
    MfcOleLinkingDoc *document = LINKING_FROM_FILE(part);
    const MfcString *source = document_string_empty(&document->base.base.path_name) ? &document->base.base.title
                                                                                     : &document->base.base.path_name;
    return ole_task_string(document_text(source), name);
}

static const struct {
    void *query, *add_ref, *release;
    void *get_class_id, *is_dirty, *load, *save, *save_completed, *get_cur_file;
} linking_file_vtable = {
    linking_file_query, linking_file_add_ref, linking_file_release, MfcOleLinkingDocFileGetClassID,
    MfcOleLinkingDocFileIsDirty, MfcOleLinkingDocFileLoad, MfcOleLinkingDocFileSave, MfcOleLinkingDocFileSaveCompleted,
    MfcOleLinkingDocFileGetCurFile,
};

// ---- COleLinkingDoc::XOleItemContainer ----

OLE_PART_UNKNOWN(linking_container, MfcOleLinkingDoc, item_container_part)

static BOOL linking_item_delimiter(WCHAR character) {
    return character == '\\' || character == '/' || character == ':' || character == '!' || character == '[';
}

HRESULT WINAPI MfcOleLinkingDocContainerParseDisplayName(void *part, IBindCtx *context, LPOLESTR name, ULONG *eaten,
                                                       IMoniker **moniker) {
    if (!eaten || !moniker)
        return E_POINTER;
    *moniker = NULL;
    *eaten = 0;
    WCHAR item[256];
    ULONG count = 0;
    const WCHAR *at = name ? name : L"";
    while (*at && linking_item_delimiter(*at)) {
        ++at;
        ++count;
    }
    UINT length = 0;
    while (*at && !linking_item_delimiter(*at) && count < 0xff) {
        item[length++] = *at++;
        ++count;
    }
    item[length] = 0;
    *eaten = count;
    IOleItemContainer *self = (IOleItemContainer *)part;
    IUnknown *object = NULL;
    const HRESULT result = self->lpVtbl->GetObject(self, item, BINDSPEED_INDEFINITE, context, &IID_IUnknown,
                                                   (void **)&object);
    if (result != S_OK)
        return result;
    object->lpVtbl->Release(object);
    static const WCHAR separator[] = {'\\', 0};
    return CreateItemMoniker(separator, item, moniker);
}

// 列舉容器內物件不提供；第三個參數清空後回報未實作（CDHtmlDialog::GetDropTarget 與此共用同一份程式）。
HRESULT WINAPI MfcOleLinkingDocContainerEnumObjects(void *part, DWORD flags, IEnumUnknown **list) {
    (void)part;
    (void)flags;
    if (list)
        *list = NULL;
    return E_NOTIMPL;
}

HRESULT WINAPI MfcOleLinkingDocContainerLockContainer(void *part, BOOL lock) {
    MfcOleLinkingDoc *document = LINKING_FROM_CONTAINER(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    MfcOleLinkingDocLockExternal(document, lock, TRUE);
    MfcRestoreState(&scope);
    return S_OK;
}

typedef struct LinkingObjectCall {
    MfcOleLinkingDoc *document;
    LPCWSTR item;
    DWORD speed;
    const GUID *id;
    void **out;
    HRESULT status;
} LinkingObjectCall;

static void linking_get_object_guarded(void *context) {
    LinkingObjectCall *call = context;
    MfcOleLinkingDoc *document = call->document;
    MfcOleClientItem *client = OLE_DOC_VTABLE(document)->on_find_embedded_item(document, call->item);
    if (client) {
        if (!OleIsRunning(client->object)) {
            if (call->speed != BINDSPEED_INDEFINITE) {
                call->status = MK_E_EXCEEDEDDEADLINE;
                return;
            }
            const HRESULT run = OleRun((IUnknown *)client->object);
            if (FAILED(run)) {
                call->status = run;
                return;
            }
        }
        call->status = client->object->lpVtbl->QueryInterface(client->object, call->id, call->out);
        return;
    }
    MfcOleServerItem *server = OLE_DOC_VTABLE(document)->on_get_linked_item(document, call->item);
    if (server) {
        if (!server->need_unlock) {
            MfcOleLinkingDocLockExternal(document, TRUE, FALSE);
            server->need_unlock = TRUE;
        }
        call->status = MfcCommandTargetExternalQuery(&server->item.target, call->id, call->out);
    }
}

HRESULT WINAPI MfcOleLinkingDocContainerGetObject(void *part, LPOLESTR item, DWORD speed, IBindCtx *context,
                                                const IID *id, void **out) {
    (void)context;
    if (!out)
        return E_POINTER;
    *out = NULL;
    MfcOleLinkingDoc *document = LINKING_FROM_CONTAINER(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    LinkingObjectCall call = {document, item, speed, id, out, MK_E_NOOBJECT};
    MfcException *exception = mfc_call_guarded(linking_get_object_guarded, &call, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    MfcRestoreState(&scope);
    return call.status;
}

HRESULT WINAPI MfcOleLinkingDocContainerGetObjectStorage(void *part, LPOLESTR item, IBindCtx *context, const IID *id,
                                                       void **out) {
    (void)context;
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(id, &IID_IStorage))
        return E_UNEXPECTED;
    MfcOleLinkingDoc *document = LINKING_FROM_CONTAINER(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    MfcOleClientItem *client = OLE_DOC_VTABLE(document)->on_find_embedded_item(document, item);
    HRESULT result = MK_E_NOSTORAGE;
    if (client && client->storage) {
        client->storage->lpVtbl->AddRef(client->storage);
        *out = client->storage;
        result = S_OK;
    }
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcOleLinkingDocContainerIsRunning(void *part, LPOLESTR item) {
    MfcOleLinkingDoc *document = LINKING_FROM_CONTAINER(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, document->base.base.target.module);
    HRESULT result;
    MfcOleClientItem *client = OLE_DOC_VTABLE(document)->on_find_embedded_item(document, item);
    if (client)
        result = OleIsRunning(client->object) ? S_OK : S_FALSE;
    else
        result = OLE_DOC_VTABLE(document)->on_get_linked_item(document, item) ? S_OK : MK_E_NOOBJECT;
    MfcRestoreState(&scope);
    return result;
}

static const struct {
    void *query, *add_ref, *release;
    void *parse_display_name, *enum_objects, *lock_container, *get_object, *get_object_storage, *is_running;
} linking_container_vtable = {
    linking_container_query, linking_container_add_ref, linking_container_release,
    MfcOleLinkingDocContainerParseDisplayName, MfcOleLinkingDocContainerEnumObjects, MfcOleLinkingDocContainerLockContainer,
    MfcOleLinkingDocContainerGetObject, MfcOleLinkingDocContainerGetObjectStorage, MfcOleLinkingDocContainerIsRunning,
};

const MfcInterfaceMap *WINAPI MfcOleLinkingDocThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&IID_IPersist, offsetof(MfcOleLinkingDoc, persist_file_part)},
        {&IID_IPersistFile, offsetof(MfcOleLinkingDoc, persist_file_part)},
        {&IID_IParseDisplayName, offsetof(MfcOleLinkingDoc, item_container_part)},
        {&IID_IOleContainer, offsetof(MfcOleLinkingDoc, item_container_part)},
        {&IID_IOleItemContainer, offsetof(MfcOleLinkingDoc, item_container_part)},
        {NULL, -1}};
    static const MfcInterfaceMap map = {MfcDocumentThisInterfaceMap, entries};
    return &map;
}

const MfcInterfaceMap *__attribute__((thiscall)) MfcOleLinkingDocInterfaceMap(const void *object) {
    (void)object;
    return MfcOleLinkingDocThisInterfaceMap();
}

// ---- 虛擬表、建構與解構（COleDocument／COleLinkingDoc） ----

static void *__attribute__((thiscall)) ole_document_destroy(MfcOleDocument *document, UINT flags);
static void *__attribute__((thiscall)) linking_doc_destroy(MfcOleLinkingDoc *document, UINT flags);

#define MFC_OLE_DOCUMENT_SLOTS                                                                                         \
    .get_in_place_active_item = MfcOleDocumentGetInPlaceActiveItem,                                                   \
    .get_start_position = MfcOleDocumentGetStartPosition, .get_next_item = MfcOleDocumentGetNextItem,                 \
    .add_item = MfcOleDocumentAddItem, .remove_item = MfcOleDocumentRemoveItem,                                       \
    .update_modified_flag = MfcOleDocumentUpdateModifiedFlag,                                                         \
    .get_primary_selected_item = MfcOleDocumentGetPrimarySelectedItem, .on_show_views = MfcOleDocumentOnShowViews,    \
    .get_moniker = MfcOleDocumentGetMoniker, .get_container = MfcOleDocumentGetContainer,                             \
    .load_from_storage = MfcOleDocumentLoadFromStorage, .save_to_storage = MfcOleDocumentSaveToStorage

#define MFC_OLE_DOCUMENT_BASE_OVERRIDES                                                                                \
    MFC_DOCUMENT_SLOTS, .object_slots = {(void *)MfcOleDocumentSerialize, (void *)MfcDefault_ret_0,                  \
                                         (void *)MfcDefault_ret_4},                                                   \
        .on_command_message = (MfcCommandMessage)MfcOleDocumentOnCmdMsg,                                              \
        .set_path_name = (void *)MfcOleDocumentSetPathName, .delete_contents = (void *)MfcOleDocumentDeleteContents,  \
        .on_new_document = (void *)MfcOleDocumentOnNewDocument,                                                       \
        .on_open_document = (void *)MfcOleDocumentOnOpenDocument,                                                     \
        .on_save_document = (void *)MfcOleDocumentOnSaveDocument, .close = (void *)MfcOleDocumentOnCloseDocument,     \
        .save_modified = (void *)MfcOleDocumentSaveModified, .pre_close_frame = (void *)MfcOleDocumentPreCloseFrame,  \
        .do_save = (void *)MfcOleDocumentDoSave, .on_idle = (void *)MfcOleDocumentOnIdle,                            \
        .on_load_document_from_stream = (void *)MfcOleDocumentOnLoadDocumentFromStream

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcOleDocumentVtable ole_document_vtable = {
    .document = {.runtime_class = (void *)MfcClassCOleDocument, .destroy = (void *)ole_document_destroy,
                 MFC_OLE_DOCUMENT_BASE_OVERRIDES},
    MFC_OLE_DOCUMENT_SLOTS,
};

#define MFC_OLE_LINKING_BASE_OVERRIDES                                                                                 \
    MFC_OLE_DOCUMENT_BASE_OVERRIDES, .interface_map = MfcOleLinkingDocInterfaceMap,                                   \
        .on_new_document = (void *)MfcOleLinkingDocOnNewDocument,                                                     \
        .on_open_document = (void *)MfcOleLinkingDocOnOpenDocument,                                                   \
        .on_save_document = (void *)MfcOleLinkingDocOnSaveDocument, .close = (void *)MfcOleLinkingDocOnCloseDocument, \
        .report_save_load_exception = (void *)MfcOleLinkingDocReportSaveLoadException

#define MFC_OLE_LINKING_SLOTS                                                                                          \
    MFC_OLE_DOCUMENT_SLOTS, .on_show_views = (void *)MfcOleLinkingDocOnShowViews,                                     \
        .get_moniker = (void *)MfcOleLinkingDocGetMoniker, .get_container = (void *)MfcOleLinkingDocGetContainer,     \
        .save_to_storage = (void *)MfcOleLinkingDocSaveToStorage, .on_get_linked_item = MfcOleLinkingDocOnGetLinkedItem, \
        .on_find_embedded_item = MfcOleLinkingDocOnFindEmbeddedItem,                                                  \
        .register_if_server_attached = MfcOleLinkingDocRegisterIfServerAttached

static const MfcOleDocumentVtable linking_doc_vtable = {
    .document = {.runtime_class = (void *)MfcClassCOleLinkingDoc, .destroy = (void *)linking_doc_destroy,
                 MFC_OLE_LINKING_BASE_OVERRIDES},
    MFC_OLE_LINKING_SLOTS,
};
#pragma GCC diagnostic pop

MfcOleDocument *__attribute__((thiscall)) MfcOleDocumentConstruct(MfcOleDocument *document) {
    MfcDocumentConstruct(&document->base);
    document->base.vtable = &ole_document_vtable.document;
    ole_document_initialize(document);
    return document;
}

void __attribute__((thiscall)) MfcOleDocumentDestruct(MfcOleDocument *document) {
    document->base.vtable = &ole_document_vtable.document;
    ole_document_finalize(document);
    MfcDocumentDestruct(&document->base);
}

static void *__attribute__((thiscall)) ole_document_destroy(MfcOleDocument *document, UINT flags) {
    return object_delete(document, flags, (MfcObjectDestructor)MfcOleDocumentDestruct, sizeof(*document));
}

static void linking_doc_initialize(MfcOleLinkingDoc *document) {
    MfcStringInit(&document->moniker_path);
    document->persist_file_part = &linking_file_vtable;
    document->item_container_part = &linking_container_vtable;
    document->factory = NULL;
    document->defer_errors = FALSE;
    document->last_exception = NULL;
    document->registration = 0;
    document->rot_moniker = NULL;
    document->visible_lock = FALSE;
}

static void linking_disconnect_guarded(void *context) { MfcCommandTargetExternalDisconnect(context); }

static void linking_doc_finalize(MfcOleLinkingDoc *document) {
    MfcDocumentDisconnectViews(&document->base.base);
    MfcOleLinkingDocRevoke(document);
    MfcException *exception = mfc_call_guarded(linking_disconnect_guarded, &document->base.base.target, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    MfcStringDestroy(&document->moniker_path);
}

MfcOleLinkingDoc *__attribute__((thiscall)) MfcOleLinkingDocConstruct(MfcOleLinkingDoc *document) {
    MfcOleDocumentConstruct(&document->base);
    document->base.base.vtable = &linking_doc_vtable.document;
    linking_doc_initialize(document);
    return document;
}

void __attribute__((thiscall)) MfcOleLinkingDocDestruct(MfcOleLinkingDoc *document) {
    document->base.base.vtable = &linking_doc_vtable.document;
    linking_doc_finalize(document);
    MfcOleDocumentDestruct(&document->base);
}

static void *__attribute__((thiscall)) linking_doc_destroy(MfcOleLinkingDoc *document, UINT flags) {
    return object_delete(document, flags, (MfcObjectDestructor)MfcOleLinkingDocDestruct, sizeof(*document));
}
