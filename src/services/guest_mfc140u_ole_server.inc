// ---- OLE 伺服器：COleServerItem（含 CItemDataSource）與 COleServerDoc（x86 MFC 14） ----
// 版面與虛擬表槽位依參考映像核對；行為依 OLE 規格（IOleObject、IDataObject、IPersistStorage、
// IOleInPlaceObject、IOleInPlaceActiveObject）與本專案既有 COleDocument、COleDataSource 實作撰寫。
// 應用程式衍生的項目與文件一律經虛擬表槽位呼叫；容器一律經 COM 介面呼叫。

void MfcDefault_one_0(void);
void MfcDefault_zero_0(void);
void MfcDefault_zero_4(void);
void MfcDefault_zero_8(void);
void MfcDefault_zero_12(void);

// ---- 剪貼簿格式與共用輔助 ----

enum {
    ole_format_embed_source,
    ole_format_embedded_object,
    ole_format_link_source,
    ole_format_object_descriptor,
    ole_format_link_source_descriptor,
    ole_format_count,
};

// OLE 規格的標準剪貼簿格式名稱；第一次使用時註冊，同名格式在系統中只有一個識別碼。
static CLIPFORMAT ole_server_format(int which) {
    static const WCHAR *const names[ole_format_count] = {
        L"Embed Source", L"Embedded Object", L"Link Source", L"Object Descriptor", L"Link Source Descriptor",
    };
    static volatile LONG formats[ole_format_count];
    LONG format = formats[which];
    if (!format) {
        format = (LONG)RegisterClipboardFormatW(names[which]);
        InterlockedExchange(&formats[which], format);
    }
    return (CLIPFORMAT)format;
}

// OBJECTDESCRIPTOR：類別、完整使用者型別名稱、雜項狀態與複製來源（物件完整 moniker 的顯示名稱，
// 沒有 moniker 時用使用者型別名稱），字串接在結構之後，偏移以結構開頭起算。
static HGLOBAL ole_object_descriptor(IOleObject *object, DWORD aspect, POINTL point, SIZEL size) {
    CLSID clsid = CLSID_NULL;
    LPOLESTR user_type = NULL, display = NULL;
    DWORD status = 0;
    if (object) {
        object->lpVtbl->GetUserClassID(object, &clsid);
        object->lpVtbl->GetUserType(object, USERCLASSTYPE_FULL, &user_type);
        object->lpVtbl->GetMiscStatus(object, aspect, &status);
        IMoniker *moniker = NULL;
        if (object->lpVtbl->GetMoniker(object, OLEGETMONIKER_TEMPFORUSER, OLEWHICHMK_OBJFULL, &moniker) == S_OK &&
            moniker) {
            IBindCtx *context = NULL;
            if (SUCCEEDED(CreateBindCtx(0, &context)) && context) {
                if (FAILED(moniker->lpVtbl->GetDisplayName(moniker, context, NULL, &display)))
                    display = NULL;
                context->lpVtbl->Release(context);
            }
            moniker->lpVtbl->Release(moniker);
        }
    }
    const WCHAR *source = display ? display : user_type;
    const SIZE_T type_bytes = user_type ? (wcslen(user_type) + 1) * sizeof(WCHAR) : 0;
    const SIZE_T source_bytes = source ? (wcslen(source) + 1) * sizeof(WCHAR) : 0;
    const SIZE_T total = sizeof(OBJECTDESCRIPTOR) + type_bytes + source_bytes;
    HGLOBAL global = GlobalAlloc(GMEM_MOVEABLE | GMEM_SHARE | GMEM_ZEROINIT, total);
    OBJECTDESCRIPTOR *descriptor = global ? GlobalLock(global) : NULL;
    if (descriptor) {
        descriptor->cbSize = (ULONG)total;
        descriptor->clsid = clsid;
        descriptor->dwDrawAspect = aspect;
        descriptor->sizel = size;
        descriptor->pointl = point;
        descriptor->dwStatus = status;
        BYTE *strings = (BYTE *)(descriptor + 1);
        if (type_bytes) {
            descriptor->dwFullUserTypeName = sizeof(OBJECTDESCRIPTOR);
            memcpy(strings, user_type, type_bytes);
        }
        if (source_bytes) {
            descriptor->dwSrcOfCopy = (DWORD)(sizeof(OBJECTDESCRIPTOR) + type_bytes);
            memcpy(strings + type_bytes, source, source_bytes);
        }
        GlobalUnlock(global);
    } else if (global) {
        GlobalFree(global);
        global = NULL;
    }
    CoTaskMemFree(user_type);
    CoTaskMemFree(display);
    return global;
}

// 依 DVTARGETDEVICE 建立屬性 DC；沒有目標裝置時用螢幕。
static HDC ole_create_dc(const DVTARGETDEVICE *device) {
    if (!device)
        return CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    const BYTE *base = (const BYTE *)device;
    const DEVMODEW *mode = device->tdExtDevmodeOffset ? (const DEVMODEW *)(base + device->tdExtDevmodeOffset) : NULL;
    return CreateDCW((const WCHAR *)(base + device->tdDriverNameOffset),
                     (const WCHAR *)(base + device->tdDeviceNameOffset),
                     (const WCHAR *)(base + device->tdPortNameOffset), mode);
}

// ---- COleServerItem：虛擬表 ----

typedef struct MfcOleServerItemVtable {
    MfcCommandTargetVtable target;
    BOOL (MFC_THISCALL *is_blank)(const MfcOleServerItem *);
    BOOL (MFC_THISCALL *on_draw)(MfcOleServerItem *, MfcDC *, SIZE *);
    void (MFC_THISCALL *on_update)(MfcOleServerItem *, MfcOleServerItem *, LPARAM, void *, DVASPECT);
    BOOL (MFC_THISCALL *on_draw_ex)(MfcOleServerItem *, MfcDC *, DVASPECT, SIZE *);
    BOOL (MFC_THISCALL *on_set_extent)(MfcOleServerItem *, DVASPECT, const SIZE *);
    BOOL (MFC_THISCALL *on_get_extent)(MfcOleServerItem *, DVASPECT, SIZE *);
    void (MFC_THISCALL *on_do_verb)(MfcOleServerItem *, LONG);
    BOOL (MFC_THISCALL *on_set_color_scheme)(MfcOleServerItem *, const LOGPALETTE *);
    MfcOleDataSource *(MFC_THISCALL *on_get_clipboard_data)(MfcOleServerItem *, BOOL, POINT *, SIZE *);
    BOOL (MFC_THISCALL *on_query_update_items)(MfcOleServerItem *);
    void (MFC_THISCALL *on_update_items)(MfcOleServerItem *);
    void (MFC_THISCALL *on_show)(MfcOleServerItem *);
    void (MFC_THISCALL *on_open)(MfcOleServerItem *);
    void (MFC_THISCALL *on_hide)(MfcOleServerItem *);
    BOOL (MFC_THISCALL *on_init_from_data)(MfcOleServerItem *, MfcOleDataObject *, BOOL);
    BOOL (MFC_THISCALL *on_render_global_data)(MfcOleServerItem *, FORMATETC *, HGLOBAL *);
    BOOL (MFC_THISCALL *on_render_file_data)(MfcOleServerItem *, FORMATETC *, MfcFile *);
    BOOL (MFC_THISCALL *on_render_data)(MfcOleServerItem *, FORMATETC *, STGMEDIUM *);
    BOOL (MFC_THISCALL *on_set_data)(MfcOleServerItem *, FORMATETC *, STGMEDIUM *, BOOL);
    BOOL (MFC_THISCALL *get_metafile_data)(MfcOleServerItem *, FORMATETC *, STGMEDIUM *);
    void (MFC_THISCALL *on_save_embedding)(MfcOleServerItem *, IStorage *);
} MfcOleServerItemVtable;

_Static_assert(offsetof(MfcOleServerItemVtable, is_blank) == 22 * 4 &&
                   offsetof(MfcOleServerItemVtable, on_update) == server_item_slot_on_update * 4 &&
                   offsetof(MfcOleServerItemVtable, on_save_embedding) == 42 * 4,
               "COleServerItem 虛擬表槽位");
_Static_assert(offsetof(MfcOleServerItem, data_source) == 0x40 && offsetof(MfcOleServerItem, data_object_part) == 0x78,
               "x86 COleServerItem 資料來源與介面部件");

static const MfcOleServerItemVtable *server_item_table(const MfcOleServerItem *item) {
    return (const MfcOleServerItemVtable *)item->item.target.vtable;
}

static MfcOleServerDoc *server_item_document(const MfcOleServerItem *item) {
    MfcOleServerDoc *document = (MfcOleServerDoc *)item->item.document;
    MFC_ENSURE(document);
    return document;
}

static MfcCommandTarget *server_doc_target(MfcOleServerDoc *document) {
    return &document->base.base.base.target;
}

static const MfcOleServerItemVtable server_item_vtable;
static const MfcOleDataSourceVtable item_data_source_vtable;
static const void *const server_item_ole_object_vtable[24];
static const void *const server_item_data_object_vtable[12];

// ---- COleServerItem：建構與解構 ----

MfcOleServerItem *MFC_THISCALL MfcOleServerItemConstruct(MfcOleServerItem *item, MfcOleServerDoc *document,
                                                         BOOL auto_delete) {
    MfcCommandTargetInit(&item->item.target);
    item->item.target.vtable = &server_item_vtable.target;
    item->item.document = NULL;
    item->extent.cx = item->extent.cy = 0;
    MfcStringInit(&item->item_name);
    MfcOleDataSourceConstruct(&item->data_source);
    item->data_source.target.vtable = &item_data_source_vtable.target;
    item->data_source.grow_by = 1;
    item->ole_object_part = server_item_ole_object_vtable;
    item->data_object_part = server_item_data_object_vtable;
    item->auto_delete = auto_delete;
    item->item.target.refs = 0;
    item->need_unlock = FALSE;
    item->ole_advise = NULL;
    item->data_advise = NULL;
    // 中繼檔呈現一律延遲到容器要求時才繪製。
    FORMATETC format = {CF_METAFILEPICT, NULL, DVASPECT_CONTENT, -1, TYMED_MFPICT};
    MfcOleDataSourceDelayRenderData(&item->data_source, 0, &format);
    if (document)
        OLE_DOC_VTABLE(document)->add_item(&document->base.base, &item->item);
    AfxOleLockApp();
    return item;
}

void MFC_THISCALL MfcOleServerItemDestruct(MfcOleServerItem *item) {
    item->item.target.vtable = &server_item_vtable.target;
    item->auto_delete = FALSE;
    ole_release(&item->ole_advise);
    ole_release(&item->data_advise);
    MfcCommandTargetExternalDisconnect(&item->item.target);
    MfcOleServerDoc *document = (MfcOleServerDoc *)item->item.document;
    if (document) {
        if (item->need_unlock) {
            MfcOleLinkingDocLockExternal(&document->base, FALSE, TRUE);
            item->need_unlock = FALSE;
        }
        if (document->embedded_item == item)
            document->embedded_item = NULL;
        OLE_DOC_VTABLE(document)->remove_item(&document->base.base, &item->item);
    }
    AfxOleUnlockApp();
    MfcOleDataSourceDestruct(&item->data_source);
    MfcStringDestroy(&item->item_name);
    MfcCommandTargetDestroy(&item->item.target);
}

static void *MFC_THISCALL server_item_delete(MfcCommandTarget *target, UINT flags) {
    return object_delete(target, flags, (MfcObjectDestructor)MfcOleServerItemDestruct, sizeof(MfcOleServerItem));
}

// ---- COleServerItem：連線、介面與通知 ----

BOOL MFC_THISCALL MfcOleServerItemIsConnected(const MfcOleServerItem *item) {
    if (item->item.target.refs)
        return TRUE;
    const MfcOleServerDoc *document = (const MfcOleServerDoc *)item->item.document;
    return document && document->embedded_item == item && document->client_site;
}

IOleObject *MFC_THISCALL MfcOleServerItemGetOleObject(MfcOleServerItem *item) {
    return (IOleObject *)MfcCommandTargetGetInterface(&item->item.target, &IID_IOleObject);
}

IDataObject *MFC_THISCALL MfcOleServerItemGetDataObject(MfcOleServerItem *item) {
    return (IDataObject *)MfcCommandTargetGetInterface(&item->item.target, &IID_IDataObject);
}

void MFC_THISCALL MfcOleServerItemNotifyClient(MfcOleServerItem *item, int code, DWORD_PTR parameter) {
    switch (code) {
    case ole_notify_changed:
        if (item->data_advise)
            item->data_advise->lpVtbl->SendOnDataChange(item->data_advise, MfcOleServerItemGetDataObject(item),
                                                       (DWORD)parameter, 0);
        break;
    case ole_notify_saved:
        if (item->ole_advise)
            item->ole_advise->lpVtbl->SendOnSave(item->ole_advise);
        break;
    case ole_notify_closed:
        if (item->ole_advise)
            item->ole_advise->lpVtbl->SendOnClose(item->ole_advise);
        break;
    case ole_notify_renamed:
        if (item->ole_advise)
            item->ole_advise->lpVtbl->SendOnRename(item->ole_advise, (IMoniker *)parameter);
        break;
    default:
        break;
    }
}

IMoniker *MFC_THISCALL MfcOleServerItemGetMoniker(MfcOleServerItem *item, OLEGETMONIKER assign) {
    IOleObject *object = MfcOleServerItemGetOleObject(item);
    IMoniker *moniker = NULL;
    if (object)
        object->lpVtbl->GetMoniker(object, assign, OLEWHICHMK_OBJFULL, &moniker);
    return moniker;
}

// 最後一個外部參照消失：解除文件的外部鎖定，自動刪除的項目在此刪除；期間文件保持存活。
void MFC_THISCALL MfcOleServerItemOnFinalRelease(MfcOleServerItem *item) {
    MfcOleServerDoc *document = server_item_document(item);
    InterlockedIncrement(&server_doc_target(document)->refs);
    if (item->need_unlock) {
        MfcOleLinkingDocLockExternal(&document->base, FALSE, TRUE);
        item->need_unlock = FALSE;
    }
    if (item->auto_delete)
        item->item.target.vtable->destroy(&item->item.target, 1);
    MfcCommandTargetInternalRelease(server_doc_target(document));
}

// ---- COleServerItem：動詞、顯示與更新 ----

// 預設動詞與「顯示」走 OnShow，「開啟」與「隱藏」另有正向別名；不認得的負數動詞回報未實作，
// 不認得的正數動詞依 OLE 規格改執行主要動詞並回報 OLEOBJ_S_INVALIDVERB。
void MFC_THISCALL MfcOleServerItemOnDoVerb(MfcOleServerItem *item, LONG verb) {
    const MfcOleServerItemVtable *methods = server_item_table(item);
    switch (verb) {
    case OLEIVERB_OPEN:
    case 1:
        methods->on_open(item);
        break;
    case OLEIVERB_PRIMARY:
    case OLEIVERB_SHOW:
        methods->on_show(item);
        break;
    case OLEIVERB_HIDE:
    case 2:
        methods->on_hide(item);
        break;
    default:
        if (verb < 0)
            AfxThrowOleException(E_NOTIMPL);
        methods->on_do_verb(item, OLEIVERB_PRIMARY);
        AfxThrowOleException(OLEOBJ_S_INVALIDVERB);
    }
}

BOOL MFC_THISCALL MfcOleServerItemOnDrawEx(MfcOleServerItem *item, MfcDC *dc, DVASPECT aspect, SIZE *size) {
    if (aspect != DVASPECT_CONTENT)
        return FALSE;
    return server_item_table(item)->on_draw(item, dc, size);
}

BOOL MFC_THISCALL MfcOleServerDocActivateInPlace(MfcOleServerDoc *document);

void MFC_THISCALL MfcOleServerItemOnShow(MfcOleServerItem *item) {
    MfcOleServerDoc *document = server_item_document(item);
    if (!MfcOleServerDocActivateInPlace(document))
        server_item_table(item)->on_open(item);
}

void MFC_THISCALL MfcOleServerItemOnOpen(MfcOleServerItem *item) {
    MfcOleServerDoc *document = server_item_document(item);
    OLE_DOC_VTABLE(document)->on_show_document(document, TRUE);
}

void MFC_THISCALL MfcOleServerItemOnHide(MfcOleServerItem *item) {
    MfcOleServerDoc *document = server_item_document(item);
    OLE_DOC_VTABLE(document)->on_show_document(document, FALSE);
}

void MFC_THISCALL MfcOleServerItemOnUpdate(MfcOleServerItem *item, MfcOleServerItem *sender, LPARAM hint,
                                           void *hint_object, DVASPECT aspect) {
    (void)sender;
    (void)hint;
    (void)hint_object;
    MfcOleServerItemNotifyClient(item, ole_notify_changed, (DWORD_PTR)aspect);
}

// 文件中任何內嵌或連結的項目過期，這個項目就需要更新。
BOOL MFC_THISCALL MfcOleServerItemOnQueryUpdateItems(MfcOleServerItem *item) {
    MfcOleDocument *document = &server_item_document(item)->base.base;
    POSITION position = ole_document_start(document);
    MfcOleClientItem *client;
    while ((client = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (client->object && client->object->lpVtbl->IsUpToDate(client->object) != S_OK)
            return TRUE;
    }
    return FALSE;
}

void MFC_THISCALL MfcOleServerItemOnUpdateItems(MfcOleServerItem *item) {
    MfcOleDocument *document = &server_item_document(item)->base.base;
    POSITION position = ole_document_start(document);
    MfcOleClientItem *client;
    while ((client = MfcOleDocumentGetNextClientItem(document, &position)) != NULL) {
        if (client->object && client->object->lpVtbl->IsUpToDate(client->object) != S_OK)
            client->object->lpVtbl->Update(client->object);
    }
}

BOOL MFC_THISCALL MfcOleServerItemOnGetExtent(MfcOleServerItem *item, DVASPECT aspect, SIZE *size) {
    (void)item;
    (void)aspect;
    size->cx = size->cy = 0;
    return FALSE;
}

BOOL MFC_THISCALL MfcOleServerItemOnSetExtent(MfcOleServerItem *item, DVASPECT aspect, const SIZE *size) {
    if (aspect != DVASPECT_CONTENT)
        return FALSE;
    item->extent = *size;
    return TRUE;
}

BOOL MFC_THISCALL MfcOleServerItemOnInitFromData(MfcOleServerItem *item, MfcOleDataObject *data, BOOL creation) {
    (void)item;
    (void)data;
    (void)creation;
    AfxThrowOleException(E_NOTIMPL);
}

// ---- COleServerItem：剪貼簿與拖放資料 ----

void MFC_THISCALL MfcOleServerItemGetEmbedSourceData(MfcOleServerItem *item, STGMEDIUM *medium);
BOOL MFC_THISCALL MfcOleServerItemGetLinkSourceData(MfcOleServerItem *item, STGMEDIUM *medium);
void MFC_THISCALL MfcOleServerItemGetObjectDescriptorData(MfcOleServerItem *item, POINT *offset, SIZE *size,
                                                          STGMEDIUM *medium);

// 項目自己的資料物件提供的其餘格式一併放進來源；需要另行釋放的媒體不快取。
void MFC_THISCALL MfcOleServerItemAddOtherClipboardData(MfcOleServerItem *item, MfcOleDataSource *source) {
    IDataObject *object = MfcOleServerItemGetDataObject(item);
    IEnumFORMATETC *formats = NULL;
    if (!object || object->lpVtbl->EnumFormatEtc(object, DATADIR_GET, &formats) != S_OK || !formats)
        return;
    FORMATETC format;
    while (formats->lpVtbl->Next(formats, 1, &format, NULL) == S_OK) {
        STGMEDIUM medium;
        memset(&medium, 0, sizeof(medium));
        if (object->lpVtbl->GetData(object, &format, &medium) != S_OK) {
            CoTaskMemFree(format.ptd);
        } else if (medium.pUnkForRelease) {
            ReleaseStgMedium(&medium);
            CoTaskMemFree(format.ptd);
        } else {
            MfcOleDataSourceCacheData(source, 0, &medium, &format);
        }
    }
    formats->lpVtbl->Release(formats);
}

void MFC_THISCALL MfcOleServerItemGetClipboardData(MfcOleServerItem *item, MfcOleDataSource *source, BOOL link,
                                                   POINT *offset, SIZE *size) {
    STGMEDIUM medium;
    MfcOleServerItemGetEmbedSourceData(item, &medium);
    MfcOleDataSourceCacheData(source, ole_server_format(ole_format_embed_source), &medium, NULL);
    MfcOleServerItemGetObjectDescriptorData(item, offset, size, &medium);
    MfcOleDataSourceCacheData(source, ole_server_format(ole_format_object_descriptor), &medium, NULL);
    MfcOleServerItemAddOtherClipboardData(item, source);
    if (link && MfcOleServerItemGetLinkSourceData(item, &medium)) {
        MfcOleDataSourceCacheData(source, ole_server_format(ole_format_link_source), &medium, NULL);
        MfcOleServerItemGetObjectDescriptorData(item, offset, size, &medium);
        MfcOleDataSourceCacheData(source, ole_server_format(ole_format_link_source_descriptor), &medium, NULL);
    }
}

typedef struct ServerClipboardCall {
    MfcOleServerItem *item;
    MfcOleDataSource *source;
    BOOL link;
    POINT *offset;
    SIZE *size;
} ServerClipboardCall;

static void server_clipboard_guarded(void *context) {
    ServerClipboardCall *call = context;
    MfcOleServerItemGetClipboardData(call->item, call->source, call->link, call->offset, call->size);
}

MfcOleDataSource *MFC_THISCALL MfcOleServerItemOnGetClipboardData(MfcOleServerItem *item, BOOL link, POINT *offset,
                                                                  SIZE *size) {
    MfcOleDataSource *source = MfcOleDataSourceConstruct(MfcOperatorNew(sizeof(MfcOleDataSource)));
    ServerClipboardCall call = {item, source, link, offset, size};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_clipboard_guarded, &call, &throw_info);
    if (exception) {
        source->target.vtable->destroy(&source->target, 1);
        mfc_rethrow(exception, throw_info);
    }
    return source;
}

void MFC_THISCALL MfcOleServerItemCopyToClipboard(MfcOleServerItem *item, BOOL link) {
    MfcOleDataSource *source = server_item_table(item)->on_get_clipboard_data(item, link, NULL, NULL);
    MfcOleDataSourceSetClipboard(source);
}

typedef struct ServerDragCall {
    MfcOleDataSource *source;
    DWORD effects;
    const RECT *start;
    DWORD result;
} ServerDragCall;

static void server_drag_guarded(void *context) {
    ServerDragCall *call = context;
    call->result = MfcOleDataSourceDoDragDrop(call->source, call->effects, call->start, NULL);
}

// 有連結來源資料時允許建立連結；拖曳門檻矩形預設是項目左上角的空矩形。
DWORD MFC_THISCALL MfcOleServerItemDoDragDrop(MfcOleServerItem *item, const RECT *rect, POINT offset, BOOL link,
                                              DWORD effects, const RECT *start) {
    SIZE size = {rect->right - rect->left, rect->bottom - rect->top};
    MfcOleDataSource *source = server_item_table(item)->on_get_clipboard_data(item, link, &offset, &size);
    FORMATETC format = {ole_server_format(ole_format_link_source), NULL, DVASPECT_CONTENT, -1,
                        TYMED_HGLOBAL | TYMED_FILE | TYMED_ISTREAM | TYMED_ISTORAGE | TYMED_GDI | TYMED_MFPICT |
                            TYMED_ENHMF};
    if (MfcOleDataSourceXQueryGetData((void *)&source->data_object, &format) == S_OK)
        effects |= DROPEFFECT_LINK;
    RECT default_start;
    if (!start) {
        SetRect(&default_start, rect->left, rect->top, rect->left, rect->top);
        start = &default_start;
    }
    ServerDragCall call = {source, effects, start, DROPEFFECT_NONE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_drag_guarded, &call, &throw_info);
    MfcCommandTargetInternalRelease(&source->target);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

typedef struct ServerEmbedCall {
    MfcOleServerItem *item;
    MfcOleServerDoc *document;
    IStorage *storage;
} ServerEmbedCall;

static void server_embed_guarded(void *context) {
    ServerEmbedCall *call = context;
    server_item_table(call->item)->on_save_embedding(call->item, call->storage);
    MfcOleDocumentCommitItems(&call->document->base.base, FALSE, NULL);
}

// 「Embed Source」：把項目存進記憶體中的複合文件，以 IStorage 交給容器。
void MFC_THISCALL MfcOleServerItemGetEmbedSourceData(MfcOleServerItem *item, STGMEDIUM *medium) {
    ILockBytes *bytes = NULL;
    HRESULT result = CreateILockBytesOnHGlobal(NULL, TRUE, &bytes);
    if (FAILED(result))
        AfxThrowOleException(result);
    IStorage *storage = NULL;
    result = StgCreateDocfileOnILockBytes(bytes, STGM_SHARE_EXCLUSIVE | STGM_CREATE | STGM_READWRITE, 0, &storage);
    if (FAILED(result)) {
        bytes->lpVtbl->Release(bytes);
        AfxThrowOleException(result);
    }
    MfcOleServerDoc *document = server_item_document(item);
    document->base.base.same_as_load = FALSE;
    document->base.base.remember = FALSE;
    ServerEmbedCall call = {item, document, storage};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_embed_guarded, &call, &throw_info);
    document->base.base.same_as_load = TRUE;
    document->base.base.remember = TRUE;
    bytes->lpVtbl->Release(bytes);
    if (exception) {
        storage->lpVtbl->Release(storage);
        mfc_rethrow(exception, throw_info);
    }
    medium->tymed = TYMED_ISTORAGE;
    medium->pstg = storage;
    medium->pUnkForRelease = NULL;
}

// 「Link Source」：物件完整 moniker 加上文件類別識別碼，存進記憶體資料流。
BOOL MFC_THISCALL MfcOleServerItemGetLinkSourceData(MfcOleServerItem *item, STGMEDIUM *medium) {
    IOleObject *object = MfcOleServerItemGetOleObject(item);
    IMoniker *moniker = NULL;
    if (!object ||
        object->lpVtbl->GetMoniker(object, OLEGETMONIKER_TEMPFORUSER, OLEWHICHMK_OBJFULL, &moniker) != S_OK ||
        !moniker)
        return FALSE;
    IStream *stream = NULL;
    if (CreateStreamOnHGlobal(NULL, TRUE, &stream) != S_OK) {
        moniker->lpVtbl->Release(moniker);
        AfxThrowMemoryException();
    }
    HRESULT result = OleSaveToStream((IPersistStream *)moniker, stream);
    moniker->lpVtbl->Release(moniker);
    if (result != S_OK) {
        stream->lpVtbl->Release(stream);
        AfxThrowOleException(result);
    }
    MfcOleServerDoc *document = server_item_document(item);
    const MfcOleObjectFactory *factory = document->base.factory;
    result = WriteClassStm(stream, factory ? &factory->clsid : &CLSID_NULL);
    if (result != S_OK) {
        stream->lpVtbl->Release(stream);
        AfxThrowOleException(result);
    }
    medium->tymed = TYMED_ISTREAM;
    medium->pstm = stream;
    medium->pUnkForRelease = NULL;
    return TRUE;
}

// 「Object Descriptor」：位移與大小由裝置座標換成 HIMETRIC。
void MFC_THISCALL MfcOleServerItemGetObjectDescriptorData(MfcOleServerItem *item, POINT *offset, SIZE *size,
                                                          STGMEDIUM *medium) {
    POINTL point = {0, 0};
    if (offset) {
        SIZE converted = {offset->x, offset->y};
        MfcDCDPtoHIMETRIC(NULL, &converted);
        point.x = converted.cx;
        point.y = converted.cy;
    }
    SIZEL extent = {0, 0};
    if (size) {
        SIZE converted = *size;
        MfcDCDPtoHIMETRIC(NULL, &converted);
        extent.cx = converted.cx;
        extent.cy = converted.cy;
    }
    // 建立描述元時會向自己查詢介面，暫時持有一個參照避免中途被釋放。
    InterlockedIncrement(&item->item.target.refs);
    HGLOBAL global = ole_object_descriptor(MfcOleServerItemGetOleObject(item), DVASPECT_CONTENT, point, extent);
    InterlockedDecrement(&item->item.target.refs);
    if (!global)
        AfxThrowMemoryException();
    medium->tymed = TYMED_HGLOBAL;
    medium->hGlobal = global;
    medium->pUnkForRelease = NULL;
}

typedef struct ServerDrawCall {
    MfcOleServerItem *item;
    MfcDC *dc;
    DVASPECT aspect;
    SIZE *size;
    BOOL result;
} ServerDrawCall;

static void server_draw_guarded(void *context) {
    ServerDrawCall *call = context;
    call->result = server_item_table(call->item)->on_draw_ex(call->item, call->dc, call->aspect, call->size);
}

// 依要求的目標裝置建立屬性 DC，把項目畫進記憶體中繼檔，再包成 METAFILEPICT（HIMETRIC 範圍）。
BOOL MFC_THISCALL MfcOleServerItemGetMetafileData(MfcOleServerItem *item, FORMATETC *format, STGMEDIUM *medium) {
    if (!(format->tymed & TYMED_MFPICT) || medium->hMetaFilePict)
        return FALSE;
    MfcDC dc;
    MfcMetaFileDCConstruct(&dc);
    HDC metafile = CreateMetaFileW(NULL);
    if (!metafile) {
        MfcMetaFileDCDestruct(&dc);
        return FALSE;
    }
    MfcDCAttach(&dc, metafile);
    HDC attribute = ole_create_dc(format->ptd);
    if (!attribute) {
        MfcMetaFileDCDestruct(&dc);
        return FALSE;
    }
    MfcMetaFileDCSetAttribDC(&dc, attribute);
    SIZE size = {0, 0};
    ServerDrawCall call = {item, &dc, (DVASPECT)format->dwAspect, &size, FALSE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_draw_guarded, &call, &throw_info);
    MfcMetaFileDCSetAttribDC(&dc, NULL);
    DeleteDC(attribute);
    if (exception) {
        MfcMetaFileDCDestruct(&dc);
        mfc_rethrow(exception, throw_info);
    }
    if (!call.result) {
        MfcMetaFileDCDestruct(&dc);
        return FALSE;
    }
    HMETAFILE handle = CloseMetaFile(MfcDCDetach(&dc));
    MfcMetaFileDCDestruct(&dc);
    if (!handle)
        return FALSE;
    HGLOBAL picture = GlobalAlloc(GMEM_SHARE | GMEM_MOVEABLE, sizeof(METAFILEPICT));
    METAFILEPICT *info = picture ? GlobalLock(picture) : NULL;
    if (!info) {
        DeleteMetaFile(handle);
        if (picture)
            GlobalFree(picture);
        return FALSE;
    }
    info->mm = MM_ANISOTROPIC;
    info->hMF = handle;
    if (size.cx == 0 && size.cy == 0)
        server_item_table(item)->on_get_extent(item, (DVASPECT)format->dwAspect, &size);
    info->xExt = size.cx;
    info->yExt = size.cy < 0 ? -size.cy : size.cy;
    GlobalUnlock(picture);
    medium->tymed = TYMED_MFPICT;
    medium->hMetaFilePict = picture;
    medium->pUnkForRelease = NULL;
    return TRUE;
}

BOOL MFC_THISCALL MfcOleServerItemOnRenderData(MfcOleServerItem *item, FORMATETC *format, STGMEDIUM *medium) {
    if (format->lindex != -1 || format->cfFormat != CF_METAFILEPICT)
        return FALSE;
    return server_item_table(item)->get_metafile_data(item, format, medium);
}

typedef struct ServerSaveCall {
    MfcOleServerItem *item;
    MfcOleServerDoc *document;
} ServerSaveCall;

static void server_save_guarded(void *context) {
    ServerSaveCall *call = context;
    OLE_DOC_VTABLE(call->document)->save_to_storage(&call->document->base.base, call->item);
}

// 暫時把文件的根儲存體換成指定的儲存體，只序列化這個項目。
void MFC_THISCALL MfcOleServerItemOnSaveEmbedding(MfcOleServerItem *item, IStorage *storage) {
    MfcOleServerDoc *document = server_item_document(item);
    IStorage *saved = document->base.base.root_storage;
    document->base.base.root_storage = storage;
    ServerSaveCall call = {item, document};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_save_guarded, &call, &throw_info);
    document->base.base.root_storage = saved;
    if (exception)
        mfc_rethrow(exception, throw_info);
}

// ---- COleServerItem::CItemDataSource：呈現要求轉給所屬項目 ----

static MfcOleServerItem *item_of_source(MfcOleDataSource *source) {
    return OLE_OWNER(MfcOleServerItem, source, data_source);
}

BOOL MFC_THISCALL MfcOleServerItemDataSourceOnRenderGlobalData(MfcOleDataSource *source, FORMATETC *format,
                                                               HGLOBAL *global) {
    MfcOleServerItem *item = item_of_source(source);
    return server_item_table(item)->on_render_global_data(item, format, global);
}

BOOL MFC_THISCALL MfcOleServerItemDataSourceOnRenderFileData(MfcOleDataSource *source, FORMATETC *format,
                                                             MfcFile *file) {
    MfcOleServerItem *item = item_of_source(source);
    return server_item_table(item)->on_render_file_data(item, format, file);
}

BOOL MFC_THISCALL MfcOleServerItemDataSourceOnRenderData(MfcOleDataSource *source, FORMATETC *format,
                                                         STGMEDIUM *medium) {
    MfcOleServerItem *item = item_of_source(source);
    if (server_item_table(item)->on_render_data(item, format, medium))
        return TRUE;
    return MfcOleDataSourceOnRenderData(source, format, medium);
}

BOOL MFC_THISCALL MfcOleServerItemDataSourceOnSetData(MfcOleDataSource *source, FORMATETC *format,
                                                      STGMEDIUM *medium, BOOL release) {
    MfcOleServerItem *item = item_of_source(source);
    return server_item_table(item)->on_set_data(item, format, medium, release);
}

// ---- COleServerItem::XOleObject ----

OLE_PART_UNKNOWN(server_item_object, MfcOleServerItem, ole_object_part)
OLE_PART_UNKNOWN(server_item_data, MfcOleServerItem, data_object_part)

#define ITEM_FROM_OBJECT(part) OLE_OWNER(MfcOleServerItem, part, ole_object_part)
#define ITEM_FROM_DATA(part) OLE_OWNER(MfcOleServerItem, part, data_object_part)

// 兩個部件（+0x74、+0x78）各自的通知持有者（+0x38、+0x3c）都在部件前 0x3c 處，且兩種持有者的
// Unadvise／EnumAdvise 在虛擬表的位置相同，所以 IOleObject 與 IDataObject 的這兩個方法共用實作。
_Static_assert(offsetof(MfcOleServerItem, ole_object_part) - offsetof(MfcOleServerItem, ole_advise) == 0x3c &&
                   offsetof(MfcOleServerItem, data_object_part) - offsetof(MfcOleServerItem, data_advise) == 0x3c,
               "COleServerItem 通知持有者與介面部件的相對位置");

static IUnknown *server_item_part_holder(void *part) { return *(IUnknown **)((BYTE *)part - 0x3c); }

HRESULT WINAPI MfcOleServerItemXUnadvise(void *part, DWORD connection) {
    IOleAdviseHolder *holder = (IOleAdviseHolder *)server_item_part_holder(part);
    return holder ? holder->lpVtbl->Unadvise(holder, connection) : E_FAIL;
}

HRESULT WINAPI MfcOleServerItemXEnumAdvise(void *part, IEnumSTATDATA **out) {
    IOleAdviseHolder *holder = (IOleAdviseHolder *)server_item_part_holder(part);
    return holder ? holder->lpVtbl->EnumAdvise(holder, out) : E_FAIL;
}

// 項目不是獨立的 OLE 物件：容器站台、主機名稱、關閉與初始化都由文件處理。
HRESULT WINAPI MfcOleServerItemXGetClientSite(void *part, IOleClientSite **site) {
    (void)part;
    *site = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI server_item_not_implemented_4(void *part, void *argument) {
    (void)part;
    (void)argument;
    return E_NOTIMPL;
}

static HRESULT WINAPI server_item_set_host_names(void *part, LPCOLESTR application, LPCOLESTR object) {
    (void)part;
    (void)application;
    (void)object;
    return E_NOTIMPL;
}

static HRESULT WINAPI server_item_set_moniker(void *part, DWORD which, IMoniker *moniker) {
    (void)part;
    (void)which;
    (void)moniker;
    return E_NOTIMPL;
}

static HRESULT WINAPI server_item_init_from_data(void *part, IDataObject *data, BOOL creation, DWORD reserved) {
    (void)part;
    (void)data;
    (void)creation;
    (void)reserved;
    return E_NOTIMPL;
}

static HRESULT WINAPI server_item_set_extent(void *part, DWORD aspect, SIZEL *size) {
    (void)part;
    (void)aspect;
    (void)size;
    return E_FAIL;
}

HRESULT WINAPI MfcOleServerItemXGetMoniker(void *part, DWORD assign, DWORD which, IMoniker **out) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    *out = NULL;
    MfcOleServerDoc *document = (MfcOleServerDoc *)item->item.document;
    if (document) {
        const MfcOleDocumentVtable *methods = OLE_DOC_VTABLE(document);
        switch (which) {
        case OLEWHICHMK_CONTAINER:
            *out = methods->get_moniker(&document->base.base, (OLEGETMONIKER)assign);
            break;
        case OLEWHICHMK_OBJREL:
            // 只有具名項目才有相對 moniker；文件本身也必須能命名。
            if (!document_string_empty(&item->item_name) &&
                (assign == OLEGETMONIKER_ONLYIFTHERE || assign == OLEGETMONIKER_FORCEASSIGN ||
                 assign == OLEGETMONIKER_TEMPFORUSER)) {
                IMoniker *container = methods->get_moniker(&document->base.base, (OLEGETMONIKER)assign);
                if (container) {
                    container->lpVtbl->Release(container);
                    CreateItemMoniker(L"\\", document_text(&item->item_name), out);
                }
            }
            break;
        case OLEWHICHMK_OBJFULL: {
            IMoniker *container = NULL, *relative = NULL;
            MfcOleServerItemXGetMoniker(part, assign, OLEWHICHMK_CONTAINER, &container);
            MfcOleServerItemXGetMoniker(part, assign, OLEWHICHMK_OBJREL, &relative);
            if (container && relative)
                CreateGenericComposite(container, relative, out);
            else if (container && document_string_empty(&item->item_name)) {
                *out = container;
                container = NULL;
            }
            if (container)
                container->lpVtbl->Release(container);
            if (relative)
                relative->lpVtbl->Release(relative);
            break;
        }
        default:
            break;
        }
    }
    MfcRestoreState(&scope);
    return *out ? S_OK : E_FAIL;
}

typedef struct ServerItemCall {
    MfcOleServerItem *item;
    LONG verb;
    HRESULT result;
} ServerItemCall;

static void server_item_verb_guarded(void *context) {
    ServerItemCall *call = context;
    server_item_table(call->item)->on_do_verb(call->item, call->verb);
}

HRESULT WINAPI MfcOleServerItemXDoVerb(void *part, LONG verb, MSG *message, IOleClientSite *site, LONG index,
                                       HWND parent, const RECT *rect) {
    (void)message;
    (void)site;
    (void)index;
    (void)parent;
    (void)rect;
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    InterlockedIncrement(&item->item.target.refs);
    ServerItemCall call = {item, verb, S_OK};
    MfcException *exception = mfc_call_guarded(server_item_verb_guarded, &call, NULL);
    const HRESULT result = exception ? ole_exception_result(exception) : S_OK;
    MfcCommandTargetInternalRelease(&item->item.target);
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcOleServerItemXGetUserClassID(void *part, CLSID *clsid) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    if (!clsid)
        return E_POINTER;
    MfcOleServerDoc *document = (MfcOleServerDoc *)item->item.document;
    if (!document) {
        *clsid = CLSID_NULL;
        return E_FAIL;
    }
    return MfcOleLinkingDocFileGetClassID((void *)&document->base.persist_file_part, clsid);
}

HRESULT WINAPI MfcOleServerItemXEnumVerbs(void *part, IEnumOLEVERB **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    CLSID clsid;
    const HRESULT result = MfcOleServerItemXGetUserClassID(part, &clsid);
    return result == S_OK ? OleRegEnumVerbs(&clsid, out) : result;
}

HRESULT WINAPI MfcOleServerItemXGetUserType(void *part, DWORD form, LPOLESTR *out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    CLSID clsid;
    const HRESULT result = MfcOleServerItemXGetUserClassID(part, &clsid);
    return result == S_OK ? OleRegGetUserType(&clsid, form, out) : result;
}

HRESULT WINAPI MfcOleServerItemXGetMiscStatus(void *part, DWORD aspect, DWORD *status) {
    if (!status)
        return E_POINTER;
    *status = 0;
    CLSID clsid;
    const HRESULT result = MfcOleServerItemXGetUserClassID(part, &clsid);
    return result == S_OK ? OleRegGetMiscStatus(&clsid, aspect, status) : result;
}

typedef struct ServerClipboardObjectCall {
    MfcOleServerItem *item;
    IDataObject **out;
} ServerClipboardObjectCall;

static void server_item_clipboard_object_guarded(void *context) {
    ServerClipboardObjectCall *call = context;
    MfcOleDataSource *source = server_item_table(call->item)->on_get_clipboard_data(call->item, TRUE, NULL, NULL);
    *call->out = (IDataObject *)MfcCommandTargetGetInterface(&source->target, &IID_IDataObject);
}

HRESULT WINAPI MfcOleServerItemXGetClipboardData(void *part, DWORD reserved, IDataObject **out) {
    (void)reserved;
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    if (!out)
        return E_POINTER;
    *out = NULL;
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    ServerClipboardObjectCall call = {item, out};
    MfcException *exception = mfc_call_guarded(server_item_clipboard_object_guarded, &call, NULL);
    const HRESULT result = exception ? ole_exception_result(exception) : (*out ? S_OK : E_FAIL);
    MfcRestoreState(&scope);
    return result;
}

typedef struct ServerItemQueryCall {
    MfcOleServerItem *item;
    BOOL result;
} ServerItemQueryCall;

static void server_item_query_guarded(void *context) {
    ServerItemQueryCall *call = context;
    call->result = server_item_table(call->item)->on_query_update_items(call->item);
}

static void server_item_update_guarded(void *context) {
    ServerItemQueryCall *call = context;
    server_item_table(call->item)->on_update_items(call->item);
}

HRESULT WINAPI MfcOleServerItemXUpdate(void *part) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    ServerItemQueryCall call = {item, FALSE};
    MfcException *exception = mfc_call_guarded(server_item_update_guarded, &call, NULL);
    const HRESULT result = exception ? ole_exception_result(exception) : S_OK;
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcOleServerItemXIsUpToDate(void *part) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    ServerItemQueryCall call = {item, FALSE};
    MfcException *exception = mfc_call_guarded(server_item_query_guarded, &call, NULL);
    const HRESULT result = exception ? ole_exception_result(exception) : (call.result ? S_FALSE : S_OK);
    MfcRestoreState(&scope);
    return result;
}

typedef struct ServerExtentCall {
    MfcOleServerItem *item;
    DWORD aspect;
    SIZE size;
    BOOL result;
} ServerExtentCall;

static void server_item_extent_guarded(void *context) {
    ServerExtentCall *call = context;
    call->result = server_item_table(call->item)->on_get_extent(call->item, (DVASPECT)call->aspect, &call->size);
}

HRESULT WINAPI MfcOleServerItemXGetExtent(void *part, DWORD aspect, SIZEL *size) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    ServerExtentCall call = {item, aspect, {0, 0}, FALSE};
    MfcException *exception = mfc_call_guarded(server_item_extent_guarded, &call, NULL);
    HRESULT result = E_INVALIDARG;
    if (exception) {
        result = ole_exception_result(exception);
    } else if (call.result && size) {
        size->cx = call.size.cx;
        size->cy = call.size.cy < 0 ? -call.size.cy : call.size.cy;
        result = S_OK;
    }
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcOleServerItemXAdvise(void *part, IAdviseSink *sink, DWORD *connection) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    if (!item->ole_advise && CreateOleAdviseHolder(&item->ole_advise) != S_OK) {
        item->ole_advise = NULL;
        return E_OUTOFMEMORY;
    }
    return item->ole_advise->lpVtbl->Advise(item->ole_advise, sink, connection);
}

typedef struct ServerSchemeCall {
    MfcOleServerItem *item;
    const LOGPALETTE *palette;
    BOOL result;
} ServerSchemeCall;

static void server_item_scheme_guarded(void *context) {
    ServerSchemeCall *call = context;
    call->result = server_item_table(call->item)->on_set_color_scheme(call->item, call->palette);
}

HRESULT WINAPI MfcOleServerItemXSetColorScheme(void *part, LOGPALETTE *palette) {
    MfcOleServerItem *item = ITEM_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, item->item.target.module);
    ServerSchemeCall call = {item, palette, FALSE};
    MfcException *exception = mfc_call_guarded(server_item_scheme_guarded, &call, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    MfcRestoreState(&scope);
    return !exception && call.result ? S_OK : E_NOTIMPL;
}

static const void *const server_item_ole_object_vtable[24] = {
    server_item_object_query,         server_item_object_add_ref,       server_item_object_release,
    server_item_not_implemented_4,    MfcOleServerItemXGetClientSite,   server_item_set_host_names,
    server_item_not_implemented_4,    server_item_set_moniker,          MfcOleServerItemXGetMoniker,
    server_item_init_from_data,       MfcOleServerItemXGetClipboardData, MfcOleServerItemXDoVerb,
    MfcOleServerItemXEnumVerbs,       MfcOleServerItemXUpdate,          MfcOleServerItemXIsUpToDate,
    MfcOleServerItemXGetUserClassID,  MfcOleServerItemXGetUserType,     server_item_set_extent,
    MfcOleServerItemXGetExtent,       MfcOleServerItemXAdvise,          MfcOleServerItemXUnadvise,
    MfcOleServerItemXEnumAdvise,      MfcOleServerItemXGetMiscStatus,   MfcOleServerItemXSetColorScheme,
};

// ---- COleServerItem::XDataObject：資料交給內建的資料來源，通知交給項目自己的持有者 ----

static void *server_item_source_part(void *part) { return (void *)&ITEM_FROM_DATA(part)->data_source.data_object; }

HRESULT WINAPI MfcOleServerItemXGetData(void *part, FORMATETC *format, STGMEDIUM *medium) {
    return MfcOleDataSourceXGetData(server_item_source_part(part), format, medium);
}

HRESULT WINAPI MfcOleServerItemXGetDataHere(void *part, FORMATETC *format, STGMEDIUM *medium) {
    return MfcOleDataSourceXGetDataHere(server_item_source_part(part), format, medium);
}

HRESULT WINAPI MfcOleServerItemXQueryGetData(void *part, FORMATETC *format) {
    return MfcOleDataSourceXQueryGetData(server_item_source_part(part), format);
}

HRESULT WINAPI MfcOleServerItemXSetData(void *part, FORMATETC *format, STGMEDIUM *medium, BOOL release) {
    return MfcOleDataSourceXSetData(server_item_source_part(part), format, medium, release);
}

HRESULT WINAPI MfcOleServerItemXEnumFormatEtc(void *part, DWORD direction, IEnumFORMATETC **out) {
    return MfcOleDataSourceXEnumFormatEtc(server_item_source_part(part), direction, out);
}

// 圖示面向的中繼檔可由內容面向畫出；萬用格式（全部欄位不限）不檢查是否可提供。
HRESULT WINAPI MfcOleServerItemXDAdvise(void *part, FORMATETC *format, DWORD flags, IAdviseSink *sink,
                                        DWORD *connection) {
    MfcOleServerItem *item = ITEM_FROM_DATA(part);
    if (!format)
        return E_INVALIDARG;
    if (!connection)
        return E_POINTER;
    *connection = 0;
    FORMATETC query = *format;
    if (query.cfFormat == CF_METAFILEPICT && query.dwAspect == DVASPECT_ICON)
        query.dwAspect = DVASPECT_CONTENT;
    const BOOL wildcard = format->cfFormat == 0 && !format->ptd && format->dwAspect == (DWORD)-1 &&
                          format->lindex == -1 && format->tymed == (DWORD)-1;
    if (!wildcard && MfcOleServerItemXQueryGetData(part, &query) != S_OK)
        return DATA_E_FORMATETC;
    if (!item->data_advise && CreateDataAdviseHolder(&item->data_advise) != S_OK) {
        item->data_advise = NULL;
        return E_OUTOFMEMORY;
    }
    return item->data_advise->lpVtbl->Advise(item->data_advise, (IDataObject *)part, format, flags, sink, connection);
}

static const void *const server_item_data_object_vtable[12] = {
    server_item_data_query,        server_item_data_add_ref,      server_item_data_release,
    MfcOleServerItemXGetData,      MfcOleServerItemXGetDataHere,  MfcOleServerItemXQueryGetData,
    data_object_canonical_format,  MfcOleServerItemXSetData,      MfcOleServerItemXEnumFormatEtc,
    MfcOleServerItemXDAdvise,      MfcOleServerItemXUnadvise,     MfcOleServerItemXEnumAdvise,
};

// ---- COleServerItem：介面對應與虛擬表 ----

const MfcInterfaceMap *WINAPI MfcOleServerItemThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&IID_IOleObject, offsetof(MfcOleServerItem, ole_object_part)},
        {&IID_IDataObject, offsetof(MfcOleServerItem, data_object_part)},
        {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL server_item_interface_map(const void *object) {
    (void)object;
    return MfcOleServerItemThisInterfaceMap();
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcOleDataSourceVtable item_data_source_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(ole_data_source_delete, data_source_interface_map)},
    .on_render_global_data = MfcOleServerItemDataSourceOnRenderGlobalData,
    .on_render_file_data = MfcOleServerItemDataSourceOnRenderFileData,
    .on_render_data = MfcOleServerItemDataSourceOnRenderData,
    .on_set_data = MfcOleServerItemDataSourceOnSetData,
};

static const MfcOleServerItemVtable server_item_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(server_item_delete, server_item_interface_map),
               .runtime_class = (void *)MfcClassCOleServerItem,
               .on_final_release = (MfcFinalRelease)MfcOleServerItemOnFinalRelease},
    .is_blank = (void *)MfcDefault_one_0,
    .on_draw = (void *)_purecall,
    .on_update = MfcOleServerItemOnUpdate,
    .on_draw_ex = MfcOleServerItemOnDrawEx,
    .on_set_extent = MfcOleServerItemOnSetExtent,
    .on_get_extent = MfcOleServerItemOnGetExtent,
    .on_do_verb = MfcOleServerItemOnDoVerb,
    .on_set_color_scheme = (void *)MfcDefault_zero_4,
    .on_get_clipboard_data = MfcOleServerItemOnGetClipboardData,
    .on_query_update_items = MfcOleServerItemOnQueryUpdateItems,
    .on_update_items = MfcOleServerItemOnUpdateItems,
    .on_show = MfcOleServerItemOnShow,
    .on_open = MfcOleServerItemOnOpen,
    .on_hide = MfcOleServerItemOnHide,
    .on_init_from_data = MfcOleServerItemOnInitFromData,
    .on_render_global_data = (void *)MfcDefault_zero_8,
    .on_render_file_data = (void *)MfcDefault_zero_8,
    .on_render_data = MfcOleServerItemOnRenderData,
    .on_set_data = (void *)MfcDefault_zero_12,
    .get_metafile_data = MfcOleServerItemGetMetafileData,
    .on_save_embedding = MfcOleServerItemOnSaveEmbedding,
};
#pragma GCC diagnostic pop

// ---- COleServerDoc：共用定義 ----

void MfcDefault_const_20_80004001(void);

enum {
    server_ids_title_format = 0xe003,     // 內嵌文件的視窗標題：「檔案類型 in 容器物件」
    server_ids_in_place_title = 0xe005,   // 就地啟用時交給容器的物件名稱
    server_ids_update_menu = 0xf089,      // 「更新 容器物件」選單文字
    server_ids_exit_menu = 0xf08c,        // 「結束並返回 容器物件」選單文字
    server_idp_ask_to_update = 0xf187,
    server_idp_failed_to_update = 0xf188,
    server_id_file_update = 0xe10a,
    server_id_file_save_copy_as = 0xe10b,
    server_id_app_exit = 0xe141,
    server_id_context_help = 0xe145,
    server_doc_file_new_name = 2,         // CDocTemplate::fileNewName
    server_bar_hidden_in_place = 4,       // 控制列因就地介面停用而暫時隱藏
};

// CDocObjectServer 的前段版面（ActiveX 文件伺服器）；伺服器文件只需要釋放它持有的文件站台。
typedef struct MfcDocObjectServer {
    MfcCommandTarget target;
    IOleDocumentSite *doc_site;
    MfcOleServerDoc *owner;
    BYTE state[8];
    IOleInPlaceSite *view_site;
    const void *parts[5];
} MfcDocObjectServer;

_Static_assert(sizeof(MfcDocObjectServer) == 72 && offsetof(MfcDocObjectServer, doc_site) == 0x20 &&
                   offsetof(MfcDocObjectServer, view_site) == 0x30,
               "x86 CDocObjectServer");

void MFC_THISCALL MfcDocObjectServerReleaseDocSite(MfcDocObjectServer *server) { ole_release(&server->doc_site); }

static MfcDocument *server_document(MfcOleServerDoc *document) { return &document->base.base.base; }
static MfcOleDocument *server_ole(MfcOleServerDoc *document) { return &document->base.base; }
static MfcOleIPFrameWnd *server_ip_frame(const MfcOleServerDoc *document) {
    return (MfcOleIPFrameWnd *)document->in_place_frame;
}
static MfcModuleState *server_module(MfcOleServerDoc *document) { return document->base.base.base.target.module; }

static IOleInPlaceSite *server_in_place_site(MfcOleServerDoc *document) {
    return (IOleInPlaceSite *)ole_document_query((IUnknown *)document->client_site, &IID_IOleInPlaceSite);
}

static MfcWinThread *server_thread(void) {
    MfcWinThread *thread = AfxGetThread();
    MFC_ENSURE(thread);
    return thread;
}

// ---- COleServerDoc：項目與通知 ----

MfcOleServerItem *MFC_THISCALL MfcOleServerDocGetEmbeddedItem(MfcOleServerDoc *document) {
    if (!document->embedded_item) {
        MfcOleServerItem *item = OLE_DOC_VTABLE(document)->on_get_embedded_item(document);
        MFC_ENSURE(item);
        document->embedded_item = item;
        MfcCommandTargetExternalAddRef(&item->item.target);
    }
    return document->embedded_item;
}

void MFC_THISCALL MfcOleServerDocNotifyAllItems(MfcOleServerDoc *document, int code, DWORD_PTR parameter) {
    POSITION position = ole_document_start(server_ole(document));
    MfcOleServerItem *item;
    while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL)
        MfcOleServerItemNotifyClient(item, code, parameter);
}

void MFC_THISCALL MfcOleServerDocUpdateAllItems(MfcOleServerDoc *document, MfcOleServerItem *sender, LPARAM hint,
                                                void *hint_object, DVASPECT aspect) {
    POSITION position = ole_document_start(server_ole(document));
    MfcOleServerItem *item;
    while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL) {
        if (item != sender)
            server_item_table(item)->on_update(item, sender, hint, hint_object, aspect);
    }
}

// 文件改名：重新登錄執行中物件表，並把每個項目的新 moniker 告訴容器。
void MFC_THISCALL MfcOleServerDocNotifyRename(MfcOleServerDoc *document, LPCWSTR path) {
    if (document->base.factory) {
        MfcOleLinkingDocRevoke(&document->base);
        MfcOleLinkingDocRegister(&document->base, document->base.factory, path);
        POSITION position = ole_document_start(server_ole(document));
        MfcOleServerItem *item;
        while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL) {
            IMoniker *moniker = MfcOleServerItemGetMoniker(item, OLEGETMONIKER_ONLYIFTHERE);
            MfcOleServerItemNotifyClient(item, ole_notify_renamed, (DWORD_PTR)moniker);
            if (moniker)
                moniker->lpVtbl->Release(moniker);
        }
    }
}

MfcOleServerItem *MFC_THISCALL MfcOleServerDocOnGetLinkedItem(MfcOleLinkingDoc *linking, LPCWSTR name) {
    MfcOleDocument *document = &linking->base;
    POSITION position = ole_document_start(document);
    MfcOleServerItem *item;
    while ((item = MfcOleDocumentGetNextServerItem(document, &position)) != NULL) {
        if (lstrcmpW(document_text(&item->item_name), name ? name : L"") == 0)
            return item;
    }
    return NULL;
}

// ---- COleServerDoc：位置與容器協調 ----

void MFC_THISCALL MfcOleServerDocGetItemPosition(const MfcOleServerDoc *document, RECT *rect) {
    const MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (frame)
        *rect = frame->position;
    else
        SetRectEmpty(rect);
}

void MFC_THISCALL MfcOleServerDocGetItemClipRect(const MfcOleServerDoc *document, RECT *rect) {
    const MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (frame)
        *rect = frame->clip;
    else
        SetRectEmpty(rect);
}

// 縮放比例＝容器給的物件大小 ÷ 項目自然大小（HIMETRIC 換成裝置座標）；比例不是 1:1 時回傳 TRUE。
BOOL MFC_THISCALL MfcOleServerDocGetZoomFactor(const MfcOleServerDoc *document, SIZE *numerator, SIZE *denominator,
                                               const RECT *position) {
    SIZE scratch_numerator, scratch_denominator;
    if (!numerator)
        numerator = &scratch_numerator;
    if (!denominator)
        denominator = &scratch_denominator;
    const MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (!frame) {
        numerator->cx = numerator->cy = 1;
        *denominator = *numerator;
        return FALSE;
    }
    const RECT *bounds = position ? position : &frame->position;
    const LONG width = bounds->right - bounds->left, height = bounds->bottom - bounds->top;
    SIZE natural = {0, 0};
    MfcOleServerItem *item = MfcOleServerDocGetEmbeddedItem((MfcOleServerDoc *)document);
    server_item_table(item)->on_get_extent(item, DVASPECT_CONTENT, &natural);
    if (natural.cx == 0 || natural.cy == 0)
        server_item_table(item)->on_get_extent(item, DVASPECT_CONTENT, &natural);
    MfcDCHIMETRICtoDP(NULL, &natural);
    if (natural.cx == 0 || natural.cy == 0) {
        natural.cx = width;
        natural.cy = height;
    }
    numerator->cx = width;
    numerator->cy = height;
    *denominator = natural;
    return width != natural.cx || height != natural.cy;
}

void MFC_THISCALL MfcOleServerDocRequestPositionChange(MfcOleServerDoc *document, const RECT *rect) {
    IOleInPlaceSite *site = server_in_place_site(document);
    if (site) {
        site->lpVtbl->OnPosRectChange(site, rect);
        site->lpVtbl->Release(site);
    }
}

BOOL MFC_THISCALL MfcOleServerDocScrollContainerBy(MfcOleServerDoc *document, SIZE amount) {
    IOleInPlaceSite *site = server_in_place_site(document);
    if (!site)
        return FALSE;
    const HRESULT result = site->lpVtbl->Scroll(site, amount);
    site->lpVtbl->Release(site);
    return result == S_OK;
}

BOOL MFC_THISCALL MfcOleServerDocDeactivateAndUndo(MfcOleServerDoc *document) {
    IOleInPlaceSite *site = server_in_place_site(document);
    if (!site)
        return FALSE;
    const HRESULT result = site->lpVtbl->DeactivateAndUndo(site);
    site->lpVtbl->Release(site);
    return result == S_OK;
}

BOOL MFC_THISCALL MfcOleServerDocDiscardUndoState(MfcOleServerDoc *document) {
    IOleInPlaceSite *site = server_in_place_site(document);
    if (!site)
        return FALSE;
    const HRESULT result = site->lpVtbl->DiscardUndoState(site);
    site->lpVtbl->Release(site);
    return result == S_OK;
}

// ---- COleServerDoc：儲存、更新與關閉 ----

// 請容器保存物件（容器會回頭呼叫 IPersistStorage::Save）；在 SendMessage 處理中不可呼叫。
void MFC_THISCALL MfcOleServerDocSaveEmbedding(MfcOleServerDoc *document) {
    if (document->client_site && !InSendMessage()) {
        const HRESULT result = document->client_site->lpVtbl->SaveObject(document->client_site);
        if (result != S_OK)
            AfxThrowOleException(result);
    }
}

static void server_doc_save_embedding_guarded(void *context) { MfcOleServerDocSaveEmbedding(context); }

BOOL MFC_THISCALL MfcOleServerDocOnUpdateDocument(MfcOleServerDoc *document) {
    MfcDocument *base = server_document(document);
    if (!base->vtable->is_modified(base))
        return TRUE;
    MfcException *exception = mfc_call_guarded(server_doc_save_embedding_guarded, document, NULL);
    if (exception) {
        MfcAfxMessageBoxResource(server_idp_failed_to_update, 0, (UINT)-1);
        MfcExceptionDelete(exception);
        return FALSE;
    }
    return TRUE;
}

BOOL MFC_THISCALL MfcOleServerDocSaveModified(MfcOleServerDoc *document) {
    if (document->client_site) {
        if (!document->in_place_frame) {
            OLE_DOC_VTABLE(document)->update_modified_flag(server_ole(document));
            OLE_DOC_VTABLE(document)->on_update_document(document);
        }
        return TRUE;
    }
    return MfcOleDocumentSaveModified(server_ole(document));
}

// 內嵌文件關閉時詢問是否更新容器中的物件。
BOOL MFC_THISCALL MfcOleServerDocSaveModifiedPrompt(MfcOleServerDoc *document) {
    MfcDocument *base = server_document(document);
    if (!document->client_site)
        return base->vtable->save_modified(base);
    OLE_DOC_VTABLE(document)->update_modified_flag(server_ole(document));
    if (!base->vtable->is_modified(base))
        return TRUE;
    MfcString prompt;
    MfcStringInit(&prompt);
    const WCHAR *arguments[1] = {document_text(&base->title)};
    MfcAfxFormatStringsResource(&prompt, server_idp_ask_to_update, arguments, 1);
    const int answer = MfcAfxMessageBoxText(document_text(&prompt), MB_YESNOCANCEL, server_idp_ask_to_update);
    MfcStringDestroy(&prompt);
    if (answer == IDCANCEL)
        return FALSE;
    if (answer == IDYES)
        OLE_DOC_VTABLE(document)->on_update_document(document);
    return TRUE;
}

typedef struct ServerCloseCall {
    MfcOleServerDoc *document;
    OLECLOSE option;
} ServerCloseCall;

static void server_doc_close_guarded(void *context) {
    ServerCloseCall *call = context;
    MfcDocument *base = server_document(call->document);
    if (!base->vtable->is_modified(base))
        return;
    switch (call->option) {
    case OLECLOSE_SAVEIFDIRTY:
        MfcOleServerDocSaveEmbedding(call->document);
        break;
    case OLECLOSE_PROMPTSAVE:
        if (!MfcOleServerDocSaveModifiedPrompt(call->document))
            AfxThrowOleException(OLE_E_PROMPTSAVECANCELLED);
        break;
    default:
        break;
    }
}

// 容器要求關閉：看得見的文件一律先存回容器，然後結束就地工作階段並關閉文件（不自動刪除）。
void MFC_THISCALL MfcOleServerDocOnClose(MfcOleServerDoc *document, OLECLOSE option) {
    if (document->closing)
        return;
    MfcFrameWindow *frame = MfcOleDocumentGetFirstFrame(server_ole(document));
    if (frame && IsWindowVisible(frame->window.handle))
        option = OLECLOSE_SAVEIFDIRTY;
    ServerCloseCall call = {document, option};
    MfcException *exception = mfc_call_guarded(server_doc_close_guarded, &call, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    if (document->in_place_frame)
        OLE_DOC_VTABLE(document)->on_deactivate(document);
    MfcDocument *base = server_document(document);
    const BOOL auto_delete = base->auto_delete;
    base->auto_delete = FALSE;
    base->vtable->close(base);
    base->auto_delete = auto_delete;
}

BOOL MFC_THISCALL MfcOleServerDocOnSaveDocument(MfcOleServerDoc *document, LPCWSTR path) {
    MfcDocument *base = server_document(document);
    const BOOL modified = base->vtable->is_modified(base);
    const BOOL remember = document->base.base.remember;
    if (!MfcOleLinkingDocOnSaveDocument(&document->base, path))
        return FALSE;
    if (!remember)
        base->vtable->set_modified_flag(base, modified);
    if (path && remember && AfxComparePath(document_text(&base->path_name), path))
        MfcOleServerDocNotifyAllItems(document, ole_notify_saved, 0);
    return TRUE;
}

// 還有檢視時由就地框架銷毀流程再關閉；關閉時通知容器並中斷所有外部連線，必要時刪除自己。
void MFC_THISCALL MfcOleServerDocOnCloseDocument(MfcOleServerDoc *document) {
    MfcDocument *base = server_document(document);
    if (MfcDocumentIsSearchAndOrganizeHandler(base) && !base->final_release)
        return;
    if (document->in_place_frame) {
        if (MfcDocumentGetFirstViewPosition(base))
            return;
        document->in_place_frame = NULL;
    }
    InterlockedIncrement(&base->target.refs);
    MfcOleLinkingDocUpdateVisibleLock(&document->base, FALSE, FALSE);
    if (document->client_site && document->container_visible) {
        document->client_site->lpVtbl->OnShowWindow(document->client_site, FALSE);
        document->container_visible = FALSE;
    }
    MfcOleServerDocNotifyAllItems(document, ole_notify_closed, 0);
    const BOOL auto_delete = base->auto_delete;
    base->auto_delete = FALSE;
    MfcOleLinkingDocOnCloseDocument(&document->base);
    ole_release(&document->client_site);
    IUnknown *unknown = MfcCommandTargetGetInterface(&base->target, &IID_IUnknown);
    if (unknown)
        CoDisconnectObject(unknown, 0);
    InterlockedDecrement(&base->target.refs);
    if (auto_delete)
        base->vtable->destroy(base, 1);
}

BOOL MFC_THISCALL MfcOleServerDocCanCloseFrame(MfcOleServerDoc *document, MfcFrameWindow *frame) {
    document->closing = TRUE;
    if (!MfcDocumentCanCloseFrame(server_document(document), frame)) {
        document->closing = FALSE;
        return FALSE;
    }
    return TRUE;
}

// 自動刪除的項目隨內容一起刪除，其餘項目只放掉文件持有的參照。
void MFC_THISCALL MfcOleServerDocDeleteContents(MfcOleServerDoc *document) {
    MfcOleDocumentDeleteContents(server_ole(document));
    POSITION position = ole_document_start(server_ole(document));
    MfcOleServerItem *item;
    while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL)
        InterlockedIncrement(&item->item.target.refs);
    position = ole_document_start(server_ole(document));
    while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL) {
        if (item->auto_delete)
            item->item.target.vtable->destroy(&item->item.target, 1);
    }
    position = ole_document_start(server_ole(document));
    while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL)
        MfcCommandTargetInternalRelease(&item->item.target);
}

HMENU MFC_THISCALL MfcOleServerDocGetDefaultMenu(MfcOleServerDoc *document) {
    const MfcDocTemplate *template = server_document(document)->doc_template;
    if (!template)
        return NULL;
    if (document->in_place_frame)
        return template->in_place_server_menu;
    return document->client_site ? template->embedding_menu : NULL;
}

HACCEL MFC_THISCALL MfcOleServerDocGetDefaultAccelerator(MfcOleServerDoc *document) {
    const MfcDocTemplate *template = server_document(document)->doc_template;
    if (!template)
        return NULL;
    if (document->in_place_frame)
        return template->in_place_server_accelerators;
    return document->client_site ? template->embedding_accelerators : NULL;
}

BOOL MFC_THISCALL MfcOleServerDocGetFileTypeString(MfcOleServerDoc *document, MfcString *text) {
    MfcDocTemplate *template = server_document(document)->doc_template;
    if (!template)
        return FALSE;
    template->vtable->get_doc_string(template, text, server_doc_file_new_name);
    return !document_string_empty(text);
}

// ActiveX 文件伺服器提供的介面優先於文件自己的介面對應表。
IUnknown *MFC_THISCALL MfcOleServerDocGetInterfaceHook(MfcCommandTarget *target, const GUID *id) {
    MfcOleServerDoc *document = (MfcOleServerDoc *)target;
    if (document->doc_object_server && !IsEqualGUID(id, &IID_IUnknown))
        return MfcCommandTargetGetInterface(document->doc_object_server, id);
    return NULL;
}

IMoniker *MFC_THISCALL MfcOleServerDocGetMoniker(MfcOleServerDoc *document, OLEGETMONIKER assign) {
    if (document->client_site) {
        IMoniker *moniker = NULL;
        if (document->client_site->lpVtbl->GetMoniker(document->client_site, assign, OLEWHICHMK_OBJFULL, &moniker) !=
            S_OK)
            moniker = NULL;
        return moniker;
    }
    return MfcOleLinkingDocGetMoniker(&document->base, assign);
}

// ---- COleServerDoc：內嵌儲存體 ----

typedef struct ServerEmbeddingCall {
    MfcOleServerDoc *document;
    IStorage *storage;
    BOOL open;
} ServerEmbeddingCall;

static void server_doc_load_embedding_guarded(void *context) {
    ServerEmbeddingCall *call = context;
    MfcOleServerDoc *document = call->document;
    MfcDocument *base = server_document(document);
    base->vtable->delete_contents(base);
    call->storage->lpVtbl->AddRef(call->storage);
    ole_document_release_root(server_ole(document));
    document->base.base.root_storage = call->storage;
    if (call->open) {
        if (!base->vtable->on_open_document(base, NULL))
            AfxThrowMemoryException();
        string_empty(&base->path_name, string_wide);
        base->embedded = TRUE;
    } else {
        string_empty(&base->path_name, string_wide);
        base->embedded = TRUE;
        if (!base->vtable->on_new_document(base))
            AfxThrowMemoryException();
    }
}

// 新內嵌與開啟內嵌共用：根儲存體改成容器給的儲存體，文件路徑清空並標成內嵌文件。
static void server_doc_load_embedding(MfcOleServerDoc *document, IStorage *storage, BOOL open) {
    const BOOL user = AfxOleGetUserCtrl();
    ServerEmbeddingCall call = {document, storage, open};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_doc_load_embedding_guarded, &call, &throw_info);
    AfxOleSetUserCtrl(user);
    if (exception)
        mfc_rethrow(exception, throw_info);
    MfcDocument *base = server_document(document);
    base->vtable->set_modified_flag(base, !open);
    MfcDocumentSendInitialUpdate(base);
}

void MFC_THISCALL MfcOleServerDocOnNewEmbedding(MfcOleServerDoc *document, IStorage *storage) {
    server_doc_load_embedding(document, storage, FALSE);
}

void MFC_THISCALL MfcOleServerDocOnOpenEmbedding(MfcOleServerDoc *document, IStorage *storage) {
    server_doc_load_embedding(document, storage, TRUE);
}

static void server_doc_save_document_guarded(void *context) {
    MfcDocument *base = server_document(context);
    if (!base->vtable->on_save_document(base, NULL))
        AfxThrowMemoryException();
}

// 存到容器給的儲存體；與載入時相同的儲存體就直接寫回根儲存體。
void MFC_THISCALL MfcOleServerDocOnSaveEmbedding(MfcOleServerDoc *document, IStorage *storage) {
    const BOOL user = AfxOleGetUserCtrl();
    IStorage *saved = document->base.base.root_storage;
    if (!document->base.base.same_as_load)
        document->base.base.root_storage = storage;
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(server_doc_save_document_guarded, document, &throw_info);
    AfxOleSetUserCtrl(user);
    document->base.base.root_storage = saved;
    if (exception)
        mfc_rethrow(exception, throw_info);
}

// ---- COleServerDoc：命令 ----

static void server_doc_save_copy_guarded(void *context) {
    MfcDocument *base = server_document(context);
    base->vtable->do_save(base, NULL, FALSE);
}

// 另存複本：暫時不使用容器儲存體，也不記住新路徑。
void MFC_THISCALL MfcOleServerDocOnFileSaveCopyAs(MfcOleServerDoc *document) {
    IStorage *saved = document->base.base.root_storage;
    document->base.base.root_storage = NULL;
    document->base.base.remember = FALSE;
    MfcException *exception = mfc_call_guarded(server_doc_save_copy_guarded, document, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    document->base.base.root_storage = saved;
    document->base.base.remember = TRUE;
}

void MFC_THISCALL MfcOleServerDocOnFileUpdate(MfcOleServerDoc *document) {
    OLE_DOC_VTABLE(document)->update_modified_flag(server_ole(document));
    OLE_DOC_VTABLE(document)->on_update_document(document);
}

// 選單項目文字帶入容器物件名稱。
void MFC_THISCALL MfcOleServerDocUpdateUsingHostObj(MfcOleServerDoc *document, UINT id, MfcCommandUi *ui) {
    if (!document->client_site)
        return;
    MfcString text;
    MfcStringInit(&text);
    const WCHAR *arguments[1] = {document_text(&document->host_object)};
    MfcAfxFormatStringsResource(&text, id, arguments, 1);
    if (!document_string_empty(&text))
        ui->vtable->set_text(ui, document_text(&text));
    MfcStringDestroy(&text);
}

void MFC_THISCALL MfcOleServerDocOnUpdateFileExit(MfcOleServerDoc *document, MfcCommandUi *ui) {
    MfcOleServerDocUpdateUsingHostObj(document, server_ids_exit_menu, ui);
}

void MFC_THISCALL MfcOleServerDocOnUpdateFileUpdate(MfcOleServerDoc *document, MfcCommandUi *ui) {
    MfcOleServerDocUpdateUsingHostObj(document, server_ids_update_menu, ui);
}

// ---- COleServerDoc：主機名稱、項目位置與控制列 ----

void MFC_THISCALL MfcOleServerDocOnSetHostNames(MfcOleServerDoc *document, LPCWSTR application, LPCWSTR object) {
    (void)application;
    if (!document->client_site)
        return;
    if (object)
        string_assign_pointer(&document->host_object, object);
    else
        string_load_id(&document->host_object, mfc_ids_untitled, string_wide);
    MfcString type, title;
    MfcStringInit(&type);
    if (OLE_DOC_VTABLE(document)->get_file_type_string(document, &type)) {
        MfcStringInit(&title);
        MfcAfxFormatString2(&title, server_ids_title_format, document_text(&type), document_text(&document->host_object));
        MfcDocument *base = server_document(document);
        base->vtable->set_title(base, document_text(&title));
        MfcStringDestroy(&title);
    }
    MfcStringDestroy(&type);
}

void MFC_THISCALL MfcOleServerDocOnSetItemRects(MfcOleServerDoc *document, const RECT *position, const RECT *clip) {
    MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (frame)
        ip_frame_table(frame)->reposition_frame(frame, position, clip);
}

// 就地介面停用時把停駐的控制列暫時藏起來並做記號，重新啟用時只顯示做過記號的控制列。
void MFC_THISCALL MfcOleServerDocOnShowControlBars(MfcOleServerDoc *document, MfcFrameWindow *frame, BOOL show) {
    if (!frame)
        return;
    const MfcOleIPFrameWnd *in_place = server_ip_frame(document);
    for (MfcListNode *node = frame->control_bars.head; node; node = node->next) {
        MfcControlBar *bar = node->data;
        if (show) {
            if ((!in_place || !in_place->preview_mode) && (bar->state_flags & server_bar_hidden_in_place)) {
                bar->state_flags &= ~(UINT)server_bar_hidden_in_place;
                MfcFrameWindowShowControlBar(frame, &bar->window, TRUE, TRUE);
            }
        } else if (frame_bar_is_visible(&bar->window) && !MfcControlBarIsFloating(bar)) {
            bar->state_flags |= server_bar_hidden_in_place;
            MfcFrameWindowShowControlBar(frame, &bar->window, FALSE, TRUE);
        }
    }
}

// ---- COleServerDoc：開啟與隱藏伺服器視窗 ----

static void server_doc_hide_frame(MfcOleServerDoc *document, MfcFrameWindow *frame, MfcFrameWindow *first) {
    MfcDocument *base = server_document(document);
    base->vtable->pre_close_frame(base, frame);
    if (frame == first)
        frame_table(frame)->activate_frame(frame, SW_HIDE);
    else
        frame->window.vtable->destroy_window(&frame->window);
}

// 隱藏時第一個框架只隱藏，其餘框架關閉；仍是作用中子框架的那個留到最後處理。
static void server_doc_hide_frames(MfcOleServerDoc *document) {
    MfcDocument *base = server_document(document);
    MfcFrameWindow *first = MfcOleDocumentGetFirstFrame(server_ole(document));
    INT_PTR count = base->views.count;
    if (count <= 0)
        return;
    MfcFrameWindow **frames = MfcOperatorNew((size_t)count * sizeof(*frames));
    INT_PTR used = 0;
    void *position = MfcDocumentGetFirstViewPosition(base);
    while (position && used < count) {
        MfcView *view = MfcDocumentGetNextView(base, &position);
        MfcFrameWindow *frame = MfcWindowGetParentFrame(&view->window);
        MFC_ENSURE(frame);
        BOOL seen = FALSE;
        for (INT_PTR index = 0; index < used && !seen; ++index)
            seen = frames[index] == frame;
        if (!seen)
            frames[used++] = frame;
    }
    MfcFrameWindow *deferred = NULL;
    for (INT_PTR index = 0; index < used; ++index) {
        MfcFrameWindow *frame = frames[index];
        MfcFrameWindow *parent = MfcWindowGetParentFrame(&frame->window);
        if (parent && frame_table(parent)->get_active_frame(parent) == frame)
            deferred = frame;
        else
            server_doc_hide_frame(document, frame, first);
    }
    MfcOperatorDelete(frames);
    if (deferred)
        server_doc_hide_frame(document, deferred, first);
}

void MFC_THISCALL MfcOleServerDocOnShowDocument(MfcOleServerDoc *document, BOOL show) {
    MfcModuleState *state = AfxGetModuleState();
    MfcWinThread *application = state->application;
    MfcDocument *base = server_document(document);
    if (show) {
        if (document->in_place_frame)
            OLE_DOC_VTABLE(document)->on_deactivate(document);
        MfcFrameWindow *frame = MfcOleDocumentGetFirstFrame(server_ole(document));
        if (frame) {
            if (!IsWindowVisible(frame->window.handle) && document->client_site)
                document->client_site->lpVtbl->ShowObject(document->client_site);
            frame_table(frame)->activate_frame(frame, -1);
            MfcFrameWindow *parent = MfcWindowGetParentFrame(&frame->window);
            if (parent) {
                frame = parent;
                frame_table(parent)->activate_frame(parent, -1);
            }
            SetForegroundWindow(GetLastActivePopup(frame->window.handle));
            frame_table(frame)->on_update_frame_menu(frame, NULL);
            frame_table(frame)->on_update_frame_title(frame, TRUE);
        } else if (application && application->main_window) {
            MfcWindow *main = view_main_window();
            if (main) {
                if (!IsWindowVisible(main->handle) && document->client_site)
                    document->client_site->lpVtbl->ShowObject(document->client_site);
                ShowWindow(main->handle, SW_SHOW);
                SetActiveWindow(main->handle);
                SetForegroundWindow(main->handle);
            }
        }
        if (!base->embedded)
            state->user_control = TRUE;
    } else {
        if (document->in_place_frame) {
            if (server_ip_frame(document)->ui_active)
                OLE_DOC_VTABLE(document)->on_deactivate_ui(document, FALSE);
            if (document->in_place_frame)
                frame_table(document->in_place_frame)->activate_frame(document->in_place_frame, SW_HIDE);
            return;
        }
        server_doc_hide_frames(document);
        MfcWindow *main = view_main_window();
        if (!state->user_control && main && IsWindowEnabled(main->handle) && main->vtable->is_frame(main)) {
            MfcFrameWindow *main_frame = (MfcFrameWindow *)main;
            if (frame_table(main_frame)->get_active_frame(main_frame) == main_frame && application)
                MfcAppHideApplication((MfcWinApp *)application);
        }
    }
    if (document->client_site && (show || document->container_visible)) {
        document->client_site->lpVtbl->OnShowWindow(document->client_site, show);
        document->container_visible = show;
    }
    if (show)
        MfcOleLinkingDocUpdateVisibleLock(&document->base, TRUE, FALSE);
}

// ---- COleServerDoc：就地框架 ----

// 檢視從原框架搬到新父視窗，並設成新框架的作用中檢視；原框架保留原本的作用中檢視以接收控制項通知。
void MFC_THISCALL MfcOleServerDocConnectView(MfcOleServerDoc *document, MfcWindow *parent, MfcView *view) {
    (void)document;
    SetParent(view->window.handle, parent->handle);
    MfcFrameWindow *frame = parent->vtable->is_frame(parent) ? (MfcFrameWindow *)parent : MfcWindowGetParentFrame(parent);
    MFC_ENSURE(frame);
    MfcFrameWindowSetActiveView(frame, view, FALSE);
    frame_table(frame)->recalc_layout(frame, TRUE);
}

// 盡量沿用既有檢視：就地框架不另建檢視，把第一個框架的主要窗格搬過去。
MfcFrameWindow *MFC_THISCALL MfcOleServerDocCreateInPlaceFrame(MfcOleServerDoc *document, MfcWindow *parent) {
    MfcDocument *base = server_document(document);
    MfcDocTemplate *template = base->doc_template;
    MFC_ENSURE(template);
    MfcWindow *view_parent = NULL;
    MfcView *view = NULL;
    MfcFrameWindow *first = MfcOleDocumentGetFirstFrame(server_ole(document));
    if (first) {
        MfcWindow *pane = MfcWindowGetDescendant(first->window.handle, mfc_idw_pane_first, TRUE);
        if (pane) {
            view = (MfcView *)pane;
            HWND parent_handle = GetParent(pane->handle);
            view_parent = parent_handle ? MfcWindowFromHandle(parent_handle) : NULL;
            document->original_style = MfcWindowGetStyle(pane);
            document->original_ex_style = MfcWindowGetExStyle(pane);
        }
    }
    MfcFrameWindow *frame = MfcDocTemplateCreateOleFrame(template, parent, base, view == NULL);
    if (!frame)
        return NULL;
    if (view) {
        MfcOleServerDocConnectView(document, &frame->window, view);
        MfcWindowModifyExStyle(&view->window, WS_EX_CLIENTEDGE, 0, SWP_FRAMECHANGED);
    }
    document->original_parent = view_parent;
    if (!view)
        template->vtable->initial_update_frame(template, frame, base, FALSE);
    return frame;
}

void MFC_THISCALL MfcOleServerDocDestroyInPlaceFrame(MfcOleServerDoc *document, MfcFrameWindow *frame) {
    if (document->original_parent) {
        MfcWindow *pane = MfcWindowGetDescendant(frame->window.handle, mfc_idw_pane_first, TRUE);
        MFC_ENSURE(pane);
        MfcView *view = (MfcView *)pane;
        // 焦點留在即將搬走的檢視上會讓啟用狀態錯亂，先移到安全的位置。
        if (GetFocus() == pane->handle) {
            HWND parent = GetParent(frame->window.handle);
            if (parent)
                SetFocus(parent);
            if (GetFocus() == pane->handle)
                SetFocus(NULL);
        }
        MfcOleServerDocConnectView(document, document->original_parent, view);
        document->original_parent = NULL;
        if (!(document->original_style & (WS_HSCROLL | WS_VSCROLL)) &&
            (MfcWindowGetStyle(pane) & (WS_HSCROLL | WS_VSCROLL))) {
            SetScrollRange(pane->handle, SB_HORZ, 0, 0, TRUE);
            SetScrollRange(pane->handle, SB_VERT, 0, 0, TRUE);
        }
        MfcWindowModifyExStyle(pane, 0, document->original_ex_style & WS_EX_CLIENTEDGE, SWP_FRAMECHANGED);
        MfcWindow *splitter = MfcViewGetParentSplitter(pane, TRUE);
        if (splitter)
            splitter_methods((MfcSplitterWnd *)splitter)->recalc_layout((MfcSplitterWnd *)splitter);
    }
    MfcFrameWindowSetActiveView(frame, NULL, TRUE);
    frame->window.vtable->destroy_window(&frame->window);
}

void MFC_THISCALL MfcOleServerDocOnFrameWindowActivate(MfcOleServerDoc *document, BOOL activate) {
    MfcFrameWindow *frame = document->in_place_frame;
    if (!frame)
        return;
    MfcWinThread *thread = server_thread();
    if (activate) {
        thread->active_window = &frame->window;
        SendMessageW(frame->window.handle, WM_ACTIVATEAPP, TRUE, 0);
        SendMessageW(frame->window.handle, WM_ACTIVATE, WA_ACTIVE, 0);
    } else if (thread->active_window == &frame->window) {
        SendMessageW(frame->window.handle, WM_ACTIVATEAPP, FALSE, 0);
        SendMessageW(frame->window.handle, WM_ACTIVATE, WA_INACTIVE, 0);
        if (frame->active_view)
            view_methods(frame->active_view)->on_activate_view(frame->active_view, FALSE, frame->active_view,
                                                              frame->active_view);
        thread->active_window = NULL;
    }
}

// 就地停用：先停用介面，拆掉共用選單與容器介面，銷毀就地框架後通知容器。
void MFC_THISCALL MfcOleServerDocOnDeactivate(MfcOleServerDoc *document) {
    MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (!frame)
        return;
    if (frame->ui_active) {
        OLE_DOC_VTABLE(document)->on_deactivate_ui(document, FALSE);
        frame = server_ip_frame(document);
        if (!frame)
            return;
    }
    ip_frame_table(frame)->destroy_shared_menu(frame);
    ole_release(&frame->ole_frame);
    ole_release(&frame->ole_doc_frame);
    OLE_DOC_VTABLE(document)->destroy_in_place_frame(document, &frame->frame);
    document->in_place_frame = NULL;
    IOleInPlaceSite *site = server_in_place_site(document);
    if (site) {
        site->lpVtbl->OnInPlaceDeactivate(site);
        site->lpVtbl->Release(site);
    }
}

// 代理框架暫時脫離控制代碼對應表但保留控制代碼，介面重新啟用時再接回。
static void server_doc_detach_proxy(MfcOleCntrFrameWnd *proxy) {
    if (proxy) {
        HWND handle = MfcWindowDetach(&proxy->frame.window);
        proxy->frame.window.handle = handle;
    }
}

static void server_doc_attach_proxy(MfcOleCntrFrameWnd *proxy) {
    if (proxy)
        MfcWindowAttach(&proxy->frame.window, MfcWindowDetach(&proxy->frame.window));
}

void MFC_THISCALL MfcOleServerDocOnDeactivateUI(MfcOleServerDoc *document, BOOL undoable) {
    MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (!frame || !frame->ui_active)
        return;
    if (frame->ole_frame)
        frame->ole_frame->lpVtbl->SetActiveObject(frame->ole_frame, NULL, NULL);
    if (frame->ole_doc_frame)
        frame->ole_doc_frame->lpVtbl->SetActiveObject(frame->ole_doc_frame, NULL, NULL);
    const MfcOleDocumentVtable *methods = OLE_DOC_VTABLE(document);
    methods->on_show_control_bars(document, frame->main_frame ? &frame->main_frame->frame : NULL, FALSE);
    if (frame->ole_doc_frame)
        methods->on_show_control_bars(document, frame->doc_frame ? &frame->doc_frame->frame : NULL, FALSE);
    if (!document->doc_object_server) {
        MfcFrameWindowShowOwnedWindows(&frame->frame, FALSE);
        ShowWindow(frame->frame.window.handle, SW_HIDE);
        frame->frame.show_delay = SW_HIDE;
        if (frame->main_frame)
            frame->main_frame->frame.show_delay = SW_HIDE;
    }
    server_doc_detach_proxy(frame->main_frame);
    server_doc_detach_proxy(frame->doc_frame);
    frame->ui_active = FALSE;
    MfcWinThread *thread = AfxGetThread();
    if (thread && thread->active_window == &frame->frame.window)
        thread->active_window = NULL;
    IOleInPlaceSite *site = server_in_place_site(document);
    if (site) {
        site->lpVtbl->OnUIDeactivate(site, undoable);
        site->lpVtbl->Release(site);
    }
}

// 容器的文件視窗切換啟用：重新協商框線空間並裝回共用選單，或收起控制列並脫離代理框架。
void MFC_THISCALL MfcOleServerDocOnDocWindowActivate(MfcOleServerDoc *document, BOOL activate) {
    MfcOleIPFrameWnd *frame = server_ip_frame(document);
    if (!frame)
        return;
    MfcWinThread *thread = server_thread();
    const MfcOleDocumentVtable *methods = OLE_DOC_VTABLE(document);
    MfcFrameWindow *main = frame->main_frame ? &frame->main_frame->frame : NULL;
    MfcFrameWindow *document_frame = frame->doc_frame ? &frame->doc_frame->frame : NULL;
    if (activate) {
        server_doc_attach_proxy(frame->main_frame);
        server_doc_attach_proxy(frame->doc_frame);
        thread->active_window = &frame->frame.window;
        if (document_frame)
            methods->on_show_control_bars(document, document_frame, TRUE);
        methods->on_show_control_bars(document, main, TRUE);
        MfcFrameWindowShowOwnedWindows(&frame->frame, TRUE);
        if (frame->ole_doc_frame)
            methods->on_resize_border(document, NULL, frame->ole_doc_frame, FALSE);
        if (frame->ole_frame) {
            methods->on_resize_border(document, NULL, (IOleInPlaceUIWindow *)frame->ole_frame, TRUE);
            frame->ole_frame->lpVtbl->SetMenu(frame->ole_frame, frame->shared_menu, frame->ole_menu,
                                              frame->frame.window.handle);
        }
        SendMessageW(frame->frame.window.handle, WM_ACTIVATE, WA_ACTIVE, 0);
    } else {
        if (thread->active_window == &frame->frame.window)
            thread->active_window = NULL;
        MfcFrameWindowShowOwnedWindows(&frame->frame, FALSE);
        if (document_frame)
            methods->on_show_control_bars(document, document_frame, FALSE);
        methods->on_show_control_bars(document, main, FALSE);
        if (frame->ole_doc_frame)
            methods->on_resize_border(document, NULL, frame->ole_doc_frame, FALSE);
        if (frame->ole_frame)
            methods->on_resize_border(document, NULL, (IOleInPlaceUIWindow *)frame->ole_frame, TRUE);
        MfcView *view = frame->frame.active_view;
        if (view)
            view_methods(view)->on_activate_view(view, FALSE, view, view);
        SendMessageW(frame->frame.window.handle, WM_ACTIVATE, WA_INACTIVE, 0);
        server_doc_detach_proxy(frame->main_frame);
        server_doc_detach_proxy(frame->doc_frame);
    }
}

// 框線協商：先量出控制列需要的空間，容器同意才把控制列排在容器框架的邊上，否則收起控制列。
void MFC_THISCALL MfcOleServerDocOnResizeBorder(MfcOleServerDoc *document, const RECT *rect, IOleInPlaceUIWindow *ui,
                                                BOOL is_frame) {
    MFC_ENSURE(ui);
    MfcOleIPFrameWnd *frame = server_ip_frame(document);
    MFC_ENSURE(frame);
    RECT border;
    if (rect) {
        border = *rect;
    } else if (ui->lpVtbl->GetBorder(ui, &border) != S_OK) {
        ui->lpVtbl->SetBorderSpace(ui, NULL);
        return;
    }
    MfcOleCntrFrameWnd *proxy = is_frame ? frame->main_frame : frame->doc_frame;
    MFC_ENSURE(proxy);
    MfcFrameWindow *target = &proxy->frame;
    const MfcOleDocumentVtable *methods = OLE_DOC_VTABLE(document);
    if (server_thread()->active_window == &frame->frame.window)
        methods->on_show_control_bars(document, target, TRUE);
    RECT layout = border;
    MfcWindowRepositionBars(&target->window, 0, 0xffff, 0, ip_repos_query, &layout, &border, TRUE);
    BORDERWIDTHS space = {layout.left - border.left, layout.top - border.top, border.right - layout.right,
                          border.bottom - layout.bottom};
    static const BORDERWIDTHS zero = {0, 0, 0, 0};
    const BOOL no_space = space.left == 0 && space.top == 0 && space.right == 0 && space.bottom == 0;
    if ((no_space && target->control_bars.count == 0) ||
        ui->lpVtbl->RequestBorderSpace(ui, &space) != S_OK) {
        methods->on_show_control_bars(document, target, FALSE);
        ui->lpVtbl->SetBorderSpace(ui, &zero);
        return;
    }
    ui->lpVtbl->SetBorderSpace(ui, &space);
    MfcWindowRepositionBars(&target->window, 0, 0xffff, 0, 0, NULL, &border, TRUE);
    for (MfcListNode *node = target->control_bars.head; node; node = node->next) {
        MfcControlBar *bar = node->data;
        if (!MfcControlBarIsFloating(bar))
            UpdateWindow(bar->window.handle);
    }
}

static void server_doc_fail_activation(MfcOleServerDoc *document, IOleInPlaceSite *site, BOOL ui_activated) {
    if (ui_activated)
        site->lpVtbl->OnUIDeactivate(site, FALSE);
    if (document->in_place_frame) {
        OLE_DOC_VTABLE(document)->destroy_in_place_frame(document, document->in_place_frame);
        document->in_place_frame = NULL;
    }
    site->lpVtbl->OnInPlaceDeactivate(site);
    site->lpVtbl->Release(site);
}

static MfcOleCntrFrameWnd *server_doc_new_proxy(MfcOleIPFrameWnd *frame, HWND handle) {
    MfcOleCntrFrameWnd *proxy = MfcOleCntrFrameWndConstruct(MfcOperatorNew(sizeof(MfcOleCntrFrameWnd)), frame);
    MfcWindowAttach(&proxy->frame.window, handle);
    return proxy;
}

// 就地啟用：與容器協商啟用、建立就地框架、合併選單、為容器框架建立代理並排好控制列，最後顯示並取得焦點。
BOOL MFC_THISCALL MfcOleServerDocActivateInPlace(MfcOleServerDoc *document) {
    if (!document->client_site)
        return FALSE;
    MfcOleIPFrameWnd *existing = server_ip_frame(document);
    if (existing) {
        if (existing->ui_active) {
            document->client_site->lpVtbl->ShowObject(document->client_site);
            return TRUE;
        }
        OLE_DOC_VTABLE(document)->on_deactivate(document);
    }
    MfcFrameWindow *first = MfcOleDocumentGetFirstFrame(server_ole(document));
    MFC_ENSURE(first);
    if (IsWindowVisible(first->window.handle))
        return FALSE;
    const MfcOleDocumentVtable *methods = OLE_DOC_VTABLE(document);
    MfcString type, title;
    MfcStringInit(&type);
    if (!methods->get_file_type_string(document, &type)) {
        MfcStringDestroy(&type);
        return FALSE;
    }
    MfcStringInit(&title);
    MfcString converted = {0};
    const WCHAR *application = mfc_app_text_to_wide(&converted, AfxGetModuleState()->application_name);
    MfcAfxFormatString2(&title, server_ids_in_place_title, application, document_text(&type));
    mfc_app_text_release(&converted);
    MfcStringDestroy(&type);
    IOleInPlaceSite *site = server_in_place_site(document);
    if (!site) {
        MfcStringDestroy(&title);
        return FALSE;
    }
    if (site->lpVtbl->CanInPlaceActivate(site) != S_OK || site->lpVtbl->OnInPlaceActivate(site) != S_OK) {
        site->lpVtbl->Release(site);
        MfcStringDestroy(&title);
        return FALSE;
    }
    HWND container = NULL;
    site->lpVtbl->GetWindow(site, &container);
    MfcFrameWindow *created = methods->create_in_place_frame(document, container ? MfcWindowFromHandle(container) : NULL);
    if (!created) {
        site->lpVtbl->OnInPlaceDeactivate(site);
        site->lpVtbl->Release(site);
        MfcStringDestroy(&title);
        return FALSE;
    }
    document->in_place_frame = created;
    MfcOleIPFrameWnd *frame = (MfcOleIPFrameWnd *)created;
    if (site->lpVtbl->OnUIActivate(site) != S_OK) {
        server_doc_fail_activation(document, site, FALSE);
        MfcStringDestroy(&title);
        return FALSE;
    }
    RECT position, clip;
    if (site->lpVtbl->GetWindowContext(site, &frame->ole_frame, &frame->ole_doc_frame, &position, &clip,
                                       &frame->frame_info) != S_OK ||
        !frame->ole_frame || !ip_frame_table(frame)->build_shared_menu(frame)) {
        server_doc_fail_activation(document, site, TRUE);
        MfcStringDestroy(&title);
        return FALSE;
    }
    HWND frame_handle = NULL;
    frame->ole_frame->lpVtbl->GetWindow(frame->ole_frame, &frame_handle);
    if ((ULONG_PTR)frame_handle <= 0xffff) {
        // 只給出 16 位元控制代碼的容器：經由它的 DC 取回完整的視窗控制代碼。
        HDC dc = GetDC(frame_handle);
        HWND full = dc ? WindowFromDC(dc) : NULL;
        if (dc)
            ReleaseDC(frame_handle, dc);
        if (full)
            frame_handle = full;
    }
    frame->main_frame = server_doc_new_proxy(frame, frame_handle);
    if (frame->ole_doc_frame) {
        HWND document_handle = NULL;
        frame->ole_doc_frame->lpVtbl->GetWindow(frame->ole_doc_frame, &document_handle);
        if (document_handle != frame_handle)
            frame->doc_frame = server_doc_new_proxy(frame, document_handle);
        else
            ole_release(&frame->ole_doc_frame);
    }
    frame->position = IsRectEmpty(&position) ? clip : position;
    frame->clip = clip;
    if (!ip_frame_table(frame)->on_create_control_bars(frame, &frame->main_frame->frame,
                                                       frame->doc_frame ? &frame->doc_frame->frame : NULL)) {
        server_doc_fail_activation(document, site, TRUE);
        MfcStringDestroy(&title);
        return FALSE;
    }
    const RECT item_position = frame->position;
    methods->on_set_item_rects(document, &item_position, &clip);
    IOleInPlaceActiveObject *active = (IOleInPlaceActiveObject *)MfcCommandTargetGetInterface(
        &server_document(document)->target, &IID_IOleInPlaceActiveObject);
    frame->ole_frame->lpVtbl->SetActiveObject(frame->ole_frame, active, document_text(&title));
    if (frame->ole_doc_frame)
        frame->ole_doc_frame->lpVtbl->SetActiveObject(frame->ole_doc_frame, active, document_text(&title));
    MfcStringDestroy(&title);
    methods->on_show_control_bars(document, &frame->main_frame->frame, TRUE);
    if (frame->doc_frame)
        methods->on_show_control_bars(document, &frame->doc_frame->frame, TRUE);
    MfcFrameWindowShowOwnedWindows(&frame->frame, TRUE);
    methods->on_resize_border(document, NULL, (IOleInPlaceUIWindow *)frame->ole_frame, TRUE);
    if (frame->ole_doc_frame)
        methods->on_resize_border(document, NULL, frame->ole_doc_frame, FALSE);
    frame->ole_frame->lpVtbl->SetMenu(frame->ole_frame, frame->shared_menu, frame->ole_menu, frame->frame.window.handle);
    document->client_site->lpVtbl->ShowObject(document->client_site);
    ShowWindow(frame->frame.window.handle, SW_SHOW);
    SetFocus(frame->frame.window.handle);
    UpdateWindow(frame->frame.window.handle);
    MfcOleLinkingDocUpdateVisibleLock(&document->base, TRUE, FALSE);
    methods->on_frame_window_activate(document, TRUE);
    frame->ui_active = TRUE;
    site->lpVtbl->Release(site);
    return TRUE;
}

// ---- COleServerDoc：巢狀介面的共用呼叫外殼 ----

typedef struct ServerDocCall {
    MfcOleServerDoc *document;
    DWORD value;
    const void *first;
    const void *second;
    void *out;
    HRESULT result;
} ServerDocCall;

// failure 為 S_OK 時，例外依 COleException::Process 轉成 SCODE；否則一律回報 failure。
static HRESULT server_doc_invoke(ServerDocCall *call, MfcGuardedCall function, HRESULT failure, BOOL hold) {
    MfcOleServerDoc *document = call->document;
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    if (hold)
        InterlockedIncrement(&server_document(document)->target.refs);
    MfcException *exception = mfc_call_guarded(function, call, NULL);
    HRESULT result = call->result;
    if (exception) {
        if (failure == S_OK) {
            result = ole_exception_result(exception);
        } else {
            MfcExceptionDelete(exception);
            result = failure;
        }
    }
    if (hold)
        MfcCommandTargetInternalRelease(&server_document(document)->target);
    MfcRestoreState(&scope);
    return result;
}

static MfcOleServerItem *server_doc_item(ServerDocCall *call) { return MfcOleServerDocGetEmbeddedItem(call->document); }

static void server_doc_item_guarded(void *context) { server_doc_item(context); }

#define SERVER_FROM(part, field) OLE_OWNER(MfcOleServerDoc, part, field)

OLE_PART_UNKNOWN(server_storage, MfcOleServerDoc, persist_storage_part)
OLE_PART_UNKNOWN(server_object, MfcOleServerDoc, ole_object_part)
OLE_PART_UNKNOWN(server_data, MfcOleServerDoc, data_object_part)
OLE_PART_UNKNOWN(server_in_place, MfcOleServerDoc, in_place_object_part)
OLE_PART_UNKNOWN(server_active, MfcOleServerDoc, in_place_active_part)

// ---- COleServerDoc::XPersistStorage ----

HRESULT WINAPI MfcOleServerDocXGetClassID(void *part, CLSID *clsid) {
    MfcOleServerDoc *document = SERVER_FROM(part, persist_storage_part);
    return MfcOleLinkingDocFileGetClassID((void *)&document->base.persist_file_part, clsid);
}

HRESULT WINAPI MfcOleServerDocXIsDirty(void *part) {
    MfcOleServerDoc *document = SERVER_FROM(part, persist_storage_part);
    return MfcOleLinkingDocFileIsDirty((void *)&document->base.persist_file_part);
}

static void server_doc_init_new_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_new_embedding(call->document, (IStorage *)call->first);
}

HRESULT WINAPI MfcOleServerDocXInitNew(void *part, IStorage *storage) {
    ServerDocCall call = {SERVER_FROM(part, persist_storage_part), 0, storage, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_init_new_guarded, S_OK, FALSE);
}

static void server_doc_load_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_open_embedding(call->document, (IStorage *)call->first);
}

HRESULT WINAPI MfcOleServerDocXLoad(void *part, IStorage *storage) {
    MfcOleServerDoc *document = SERVER_FROM(part, persist_storage_part);
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    MfcOleLinkingDocBeginDeferErrors(&document->base);
    ServerDocCall call = {document, 0, storage, NULL, NULL, S_OK};
    MfcException *exception = mfc_call_guarded(server_doc_load_guarded, &call, NULL);
    HRESULT result = exception ? ole_exception_result(exception) : S_OK;
    result = MfcOleLinkingDocEndDeferErrors(&document->base, result);
    MfcRestoreState(&scope);
    return result;
}

static void server_doc_save_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerDoc *document = call->document;
    const BOOL same = call->value;
    document->base.base.same_as_load = same;
    document->base.base.remember = FALSE;
    OLE_DOC_VTABLE(document)->on_save_embedding(document, (IStorage *)call->first);
    if (same) {
        MfcDocument *base = server_document(document);
        base->vtable->set_modified_flag(base, FALSE);
        MfcOleServerDocNotifyAllItems(document, ole_notify_saved, 0);
    }
}

HRESULT WINAPI MfcOleServerDocXSave(void *part, IStorage *storage, BOOL same_as_load) {
    MfcOleServerDoc *document = SERVER_FROM(part, persist_storage_part);
    MfcDocument *base = server_document(document);
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    if (same_as_load && !base->vtable->is_modified(base)) {
        MfcRestoreState(&scope);
        return S_OK;
    }
    MfcOleLinkingDocBeginDeferErrors(&document->base);
    ServerDocCall call = {document, (DWORD)same_as_load, storage, NULL, NULL, S_OK};
    MfcException *exception = mfc_call_guarded(server_doc_save_guarded, &call, NULL);
    HRESULT result = exception ? ole_exception_result(exception) : S_OK;
    result = MfcOleLinkingDocEndDeferErrors(&document->base, result);
    document->base.base.remember = TRUE;
    MfcRestoreState(&scope);
    return result;
}

static void server_doc_save_completed_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerDoc *document = call->document;
    IStorage *storage = (IStorage *)call->first;
    MfcOleDocumentCommitItems(server_ole(document), storage != NULL, storage);
    if (storage) {
        storage->lpVtbl->AddRef(storage);
        ole_document_release_root(server_ole(document));
        document->base.base.root_storage = storage;
        MfcDocument *base = server_document(document);
        string_empty(&base->path_name, string_wide);
        base->embedded = TRUE;
        MfcOleServerDocNotifyAllItems(document, ole_notify_saved, 0);
    }
}

HRESULT WINAPI MfcOleServerDocXSaveCompleted(void *part, IStorage *storage) {
    ServerDocCall call = {SERVER_FROM(part, persist_storage_part), 0, storage, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_save_completed_guarded, S_OK, FALSE);
}

// 交出儲存體：內嵌項目先各自放手，文件最後放掉根儲存體，之後儲存須重新提交項目。
HRESULT WINAPI MfcOleServerDocXHandsOffStorage(void *part) {
    MfcOleServerDoc *document = SERVER_FROM(part, persist_storage_part);
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    if (document->base.base.root_storage) {
        POSITION position = ole_document_start(server_ole(document));
        MfcOleClientItem *item;
        while ((item = MfcOleDocumentGetNextClientItem(server_ole(document), &position)) != NULL) {
            IPersistStorage *persist =
                (IPersistStorage *)ole_document_query((IUnknown *)item->object, &IID_IPersistStorage);
            if (persist) {
                persist->lpVtbl->HandsOffStorage(persist);
                persist->lpVtbl->Release(persist);
            }
            item->need_commit = TRUE;
        }
        ole_document_release_root(server_ole(document));
    }
    MfcRestoreState(&scope);
    return S_OK;
}

static const struct {
    void *query, *add_ref, *release, *get_class_id, *is_dirty, *init_new, *load, *save, *save_completed,
        *hands_off_storage;
} server_storage_vtable = {
    server_storage_query, server_storage_add_ref, server_storage_release, MfcOleServerDocXGetClassID,
    MfcOleServerDocXIsDirty, MfcOleServerDocXInitNew, MfcOleServerDocXLoad, MfcOleServerDocXSave,
    MfcOleServerDocXSaveCompleted, MfcOleServerDocXHandsOffStorage,
};

// ---- COleServerDoc::XOleObject ----

#define DOC_FROM_OBJECT(part) SERVER_FROM(part, ole_object_part)

// 容器站台改變時一併更新 ActiveX 文件伺服器：容器支援 IOleDocumentSite 才建立或沿用它。
HRESULT WINAPI MfcOleServerDocXSetClientSite(void *part, IOleClientSite *site) {
    MfcOleServerDoc *document = DOC_FROM_OBJECT(part);
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    if (site)
        site->lpVtbl->AddRef(site);
    ole_release(&document->client_site);
    document->client_site = site;
    MfcDocObjectServer *server = (MfcDocObjectServer *)document->doc_object_server;
    if (server)
        MfcDocObjectServerReleaseDocSite(server);
    if (site) {
        IOleDocumentSite *doc_site = (IOleDocumentSite *)ole_document_query((IUnknown *)site, &IID_IOleDocumentSite);
        if (doc_site) {
            if (server) {
                MfcDocObjectServerReleaseDocSite(server);
                server->doc_site = doc_site;
            } else {
                document->doc_object_server = OLE_DOC_VTABLE(document)->get_doc_object_server(document, doc_site);
                if (!document->doc_object_server)
                    doc_site->lpVtbl->Release(doc_site);
            }
        }
    } else if (server) {
        server->target.vtable->destroy(&server->target, 1);
        document->doc_object_server = NULL;
    }
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcOleServerDocXGetClientSite(void *part, IOleClientSite **site) {
    MfcOleServerDoc *document = DOC_FROM_OBJECT(part);
    if (!site)
        return E_POINTER;
    *site = document->client_site;
    if (!document->client_site)
        return E_FAIL;
    document->client_site->lpVtbl->AddRef(document->client_site);
    return S_OK;
}

static void server_doc_host_names_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_set_host_names(call->document, call->first, call->second);
}

HRESULT WINAPI MfcOleServerDocXSetHostNames(void *part, LPCOLESTR application, LPCOLESTR object) {
    ServerDocCall call = {DOC_FROM_OBJECT(part), 0, application, object, NULL, S_OK};
    server_doc_invoke(&call, server_doc_host_names_guarded, E_FAIL, FALSE);
    return S_OK;
}

static void server_doc_close_object_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_close(call->document, (OLECLOSE)call->value);
}

HRESULT WINAPI MfcOleServerDocXClose(void *part, DWORD option) {
    ServerDocCall call = {DOC_FROM_OBJECT(part), option, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_close_object_guarded, S_OK, TRUE);
}

// 文件的 moniker 改變：通知連結到內嵌物件的項目新的容器 moniker，再通知所有連結的容器。
HRESULT WINAPI MfcOleServerDocXSetMoniker(void *part, DWORD which, IMoniker *moniker) {
    (void)which;
    (void)moniker;
    MfcOleServerDoc *document = DOC_FROM_OBJECT(part);
    if (!document->client_site)
        return E_FAIL;
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    IMoniker *full = NULL;
    if (document->client_site->lpVtbl->GetMoniker(document->client_site, OLEGETMONIKER_ONLYIFTHERE,
                                                  OLEWHICHMK_OBJFULL, &full) != S_OK)
        full = NULL;
    POSITION position = ole_document_start(server_ole(document));
    MfcOleClientItem *item;
    while ((item = MfcOleDocumentGetNextClientItem(server_ole(document), &position)) != NULL) {
        if (item->moniker && item->object)
            item->object->lpVtbl->SetMoniker(item->object, OLEWHICHMK_CONTAINER, full);
    }
    MfcOleServerDocNotifyAllItems(document, ole_notify_renamed, (DWORD_PTR)full);
    if (full)
        full->lpVtbl->Release(full);
    MfcRestoreState(&scope);
    return S_OK;
}

HRESULT WINAPI MfcOleServerDocXGetMoniker(void *part, DWORD assign, DWORD which, IMoniker **out) {
    (void)which;
    MfcOleServerDoc *document = DOC_FROM_OBJECT(part);
    if (!out)
        return E_POINTER;
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    *out = OLE_DOC_VTABLE(document)->get_moniker(server_ole(document), (OLEGETMONIKER)assign);
    MfcRestoreState(&scope);
    return *out ? S_OK : E_FAIL;
}

static void server_doc_init_from_data_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    MfcOleDataObject data;
    MfcOleDataObjectConstruct(&data);
    MfcOleDataObjectAttach(&data, (IDataObject *)call->first, FALSE);
    const BOOL accepted = server_item_table(item)->on_init_from_data(item, &data, (BOOL)call->value);
    MfcOleDataObjectRelease(&data);
    call->result = accepted ? S_OK : S_FALSE;
}

HRESULT WINAPI MfcOleServerDocXInitFromData(void *part, IDataObject *data, BOOL creation, DWORD reserved) {
    (void)reserved;
    ServerDocCall call = {DOC_FROM_OBJECT(part), (DWORD)creation, data, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_init_from_data_guarded, S_OK, FALSE);
}

static void server_doc_clipboard_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    MfcOleDataSource *source = server_item_table(item)->on_get_clipboard_data(item, TRUE, NULL, NULL);
    *(IDataObject **)call->out = (IDataObject *)MfcCommandTargetGetInterface(&source->target, &IID_IDataObject);
}

HRESULT WINAPI MfcOleServerDocXGetClipboardData(void *part, DWORD reserved, IDataObject **out) {
    (void)reserved;
    if (!out)
        return E_POINTER;
    *out = NULL;
    ServerDocCall call = {DOC_FROM_OBJECT(part), 0, NULL, NULL, out, S_OK};
    return server_doc_invoke(&call, server_doc_clipboard_guarded, S_OK, FALSE);
}

static void server_doc_verb_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    server_item_table(item)->on_do_verb(item, (LONG)call->value);
}

HRESULT WINAPI MfcOleServerDocXDoVerb(void *part, LONG verb, MSG *message, IOleClientSite *site, LONG index,
                                      HWND parent, const RECT *rect) {
    (void)message;
    (void)site;
    (void)index;
    (void)parent;
    (void)rect;
    ServerDocCall call = {DOC_FROM_OBJECT(part), (DWORD)verb, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_verb_guarded, S_OK, TRUE);
}

HRESULT WINAPI MfcOleServerDocXGetUserClassID(void *part, CLSID *clsid) {
    MfcOleServerDoc *document = DOC_FROM_OBJECT(part);
    if (!clsid)
        return E_POINTER;
    return MfcOleLinkingDocFileGetClassID((void *)&document->base.persist_file_part, clsid);
}

HRESULT WINAPI MfcOleServerDocXEnumVerbs(void *part, IEnumOLEVERB **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    CLSID clsid;
    const HRESULT result = MfcOleServerDocXGetUserClassID(part, &clsid);
    return result == S_OK ? OleRegEnumVerbs(&clsid, out) : result;
}

HRESULT WINAPI MfcOleServerDocXGetUserType(void *part, DWORD form, LPOLESTR *out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    CLSID clsid;
    const HRESULT result = MfcOleServerDocXGetUserClassID(part, &clsid);
    return result == S_OK ? OleRegGetUserType(&clsid, form, out) : result;
}

HRESULT WINAPI MfcOleServerDocXGetMiscStatus(void *part, DWORD aspect, DWORD *status) {
    if (!status)
        return E_POINTER;
    *status = 0;
    CLSID clsid;
    const HRESULT result = MfcOleServerDocXGetUserClassID(part, &clsid);
    return result == S_OK ? OleRegGetMiscStatus(&clsid, aspect, status) : result;
}

static void server_doc_update_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    server_item_table(item)->on_update_items(item);
}

HRESULT WINAPI MfcOleServerDocXUpdate(void *part) {
    ServerDocCall call = {DOC_FROM_OBJECT(part), 0, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_update_guarded, S_OK, FALSE);
}

static void server_doc_up_to_date_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    call->result = server_item_table(item)->on_query_update_items(item) ? S_FALSE : S_OK;
}

HRESULT WINAPI MfcOleServerDocXIsUpToDate(void *part) {
    ServerDocCall call = {DOC_FROM_OBJECT(part), 0, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_up_to_date_guarded, S_OK, FALSE);
}

static void server_doc_set_extent_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    const SIZEL *requested = call->first;
    const SIZE size = {requested->cx, requested->cy};
    call->result = server_item_table(item)->on_set_extent(item, (DVASPECT)call->value, &size) ? S_OK : E_FAIL;
}

HRESULT WINAPI MfcOleServerDocXSetExtent(void *part, DWORD aspect, SIZEL *size) {
    if (!size)
        return E_INVALIDARG;
    ServerDocCall call = {DOC_FROM_OBJECT(part), aspect, size, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_set_extent_guarded, S_OK, FALSE);
}

static void server_doc_get_extent_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    SIZE size = {0, 0};
    if (server_item_table(item)->on_get_extent(item, (DVASPECT)call->value, &size) && call->out) {
        SIZEL *out = call->out;
        out->cx = size.cx;
        out->cy = size.cy < 0 ? -size.cy : size.cy;
        call->result = S_OK;
    } else {
        call->result = E_INVALIDARG;
    }
}

HRESULT WINAPI MfcOleServerDocXGetExtent(void *part, DWORD aspect, SIZEL *size) {
    ServerDocCall call = {DOC_FROM_OBJECT(part), aspect, NULL, NULL, size, S_OK};
    return server_doc_invoke(&call, server_doc_get_extent_guarded, S_OK, FALSE);
}

// 通知連線由內嵌項目自己的持有者管理；取不到內嵌項目時視為記憶體不足。
static MfcOleServerItem *server_doc_embedded_or_null(MfcOleServerDoc *document) {
    ServerDocCall call = {document, 0, NULL, NULL, NULL, S_OK};
    MfcException *exception = mfc_call_guarded(server_doc_item_guarded, &call, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        return NULL;
    }
    return document->embedded_item;
}

HRESULT WINAPI MfcOleServerDocXAdvise(void *part, IAdviseSink *sink, DWORD *connection) {
    MfcOleServerItem *item = server_doc_embedded_or_null(DOC_FROM_OBJECT(part));
    return item ? MfcOleServerItemXAdvise((void *)&item->ole_object_part, sink, connection) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXUnadvise(void *part, DWORD connection) {
    MfcOleServerItem *item = server_doc_embedded_or_null(DOC_FROM_OBJECT(part));
    return item ? MfcOleServerItemXUnadvise((void *)&item->ole_object_part, connection) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXEnumAdvise(void *part, IEnumSTATDATA **out) {
    MfcOleServerItem *item = server_doc_embedded_or_null(DOC_FROM_OBJECT(part));
    return item ? MfcOleServerItemXEnumAdvise((void *)&item->ole_object_part, out) : E_OUTOFMEMORY;
}

static void server_doc_color_scheme_guarded(void *context) {
    ServerDocCall *call = context;
    MfcOleServerItem *item = server_doc_item(call);
    call->result = server_item_table(item)->on_set_color_scheme(item, call->first) ? S_OK : E_NOTIMPL;
}

HRESULT WINAPI MfcOleServerDocXSetColorScheme(void *part, LOGPALETTE *palette) {
    ServerDocCall call = {DOC_FROM_OBJECT(part), 0, palette, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_color_scheme_guarded, E_NOTIMPL, FALSE);
}

static const void *const server_ole_object_vtable[24] = {
    server_object_query,             server_object_add_ref,           server_object_release,
    MfcOleServerDocXSetClientSite,   MfcOleServerDocXGetClientSite,   MfcOleServerDocXSetHostNames,
    MfcOleServerDocXClose,           MfcOleServerDocXSetMoniker,      MfcOleServerDocXGetMoniker,
    MfcOleServerDocXInitFromData,    MfcOleServerDocXGetClipboardData, MfcOleServerDocXDoVerb,
    MfcOleServerDocXEnumVerbs,       MfcOleServerDocXUpdate,          MfcOleServerDocXIsUpToDate,
    MfcOleServerDocXGetUserClassID,  MfcOleServerDocXGetUserType,     MfcOleServerDocXSetExtent,
    MfcOleServerDocXGetExtent,       MfcOleServerDocXAdvise,          MfcOleServerDocXUnadvise,
    MfcOleServerDocXEnumAdvise,      MfcOleServerDocXGetMiscStatus,   MfcOleServerDocXSetColorScheme,
};

// ---- COleServerDoc::XDataObject：全部交給內嵌項目的 IDataObject ----

#define DOC_DATA_ITEM(part) server_doc_embedded_or_null(SERVER_FROM(part, data_object_part))

HRESULT WINAPI MfcOleServerDocXGetData(void *part, FORMATETC *format, STGMEDIUM *medium) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXGetData((void *)&item->data_object_part, format, medium) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXGetDataHere(void *part, FORMATETC *format, STGMEDIUM *medium) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXGetDataHere((void *)&item->data_object_part, format, medium) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXQueryGetData(void *part, FORMATETC *format) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXQueryGetData((void *)&item->data_object_part, format) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXSetData(void *part, FORMATETC *format, STGMEDIUM *medium, BOOL release) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXSetData((void *)&item->data_object_part, format, medium, release) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXEnumFormatEtc(void *part, DWORD direction, IEnumFORMATETC **out) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXEnumFormatEtc((void *)&item->data_object_part, direction, out) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXDAdvise(void *part, FORMATETC *format, DWORD flags, IAdviseSink *sink,
                                       DWORD *connection) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXDAdvise((void *)&item->data_object_part, format, flags, sink, connection)
                : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXDUnadvise(void *part, DWORD connection) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXUnadvise((void *)&item->data_object_part, connection) : E_OUTOFMEMORY;
}

HRESULT WINAPI MfcOleServerDocXEnumDAdvise(void *part, IEnumSTATDATA **out) {
    MfcOleServerItem *item = DOC_DATA_ITEM(part);
    return item ? MfcOleServerItemXEnumAdvise((void *)&item->data_object_part, out) : E_OUTOFMEMORY;
}

static const void *const server_data_object_vtable[12] = {
    server_data_query,          server_data_add_ref,         server_data_release,
    MfcOleServerDocXGetData,    MfcOleServerDocXGetDataHere, MfcOleServerDocXQueryGetData,
    data_object_canonical_format, MfcOleServerDocXSetData,   MfcOleServerDocXEnumFormatEtc,
    MfcOleServerDocXDAdvise,    MfcOleServerDocXDUnadvise,   MfcOleServerDocXEnumDAdvise,
};

// ---- COleServerDoc::XOleInPlaceActiveObject ----

#define DOC_FROM_ACTIVE(part) SERVER_FROM(part, in_place_active_part)

HRESULT WINAPI MfcOleServerDocXActiveGetWindow(void *part, HWND *window) {
    MfcOleServerDoc *document = DOC_FROM_ACTIVE(part);
    if (!window)
        return E_POINTER;
    *window = document->in_place_frame ? document->in_place_frame->window.handle : NULL;
    return *window ? S_OK : E_FAIL;
}

HRESULT WINAPI MfcOleServerDocXActiveContextSensitiveHelp(void *part, BOOL enter) {
    MfcOleServerDoc *document = DOC_FROM_ACTIVE(part);
    MfcFrameWindow *frame = document->in_place_frame;
    if (!frame)
        return E_UNEXPECTED;
    MfcStateScope scope;
    MfcMaintainState(&scope, server_module(document));
    HRESULT result = S_OK;
    if (enter) {
        if (frame->help_mode == frame_help_inactive &&
            !(MfcFrameWindowCanEnterHelpMode(frame) &&
              PostMessageW(frame->window.handle, WM_COMMAND, server_id_context_help, 0)))
            result = E_UNEXPECTED;
    } else {
        frame_table(frame)->exit_help_mode(frame);
    }
    MfcRestoreState(&scope);
    return result;
}

static void server_doc_translate_guarded(void *context) {
    ServerDocCall *call = context;
    MfcFrameWindow *frame = call->document->in_place_frame;
    MSG *message = call->out;
    call->result = frame && frame->window.vtable->pre_translate(&frame->window, message) ? S_OK : S_FALSE;
}

HRESULT WINAPI MfcOleServerDocXTranslateAccelerator(void *part, MSG *message) {
    if (!message)
        return E_INVALIDARG;
    MSG copy = *message;
    ServerDocCall call = {DOC_FROM_ACTIVE(part), 0, NULL, NULL, &copy, S_FALSE};
    const HRESULT result = server_doc_invoke(&call, server_doc_translate_guarded, E_UNEXPECTED, TRUE);
    *message = copy;
    return result;
}

static void server_doc_frame_activate_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_frame_window_activate(call->document, (BOOL)call->value);
}

HRESULT WINAPI MfcOleServerDocXOnFrameWindowActivate(void *part, BOOL activate) {
    ServerDocCall call = {DOC_FROM_ACTIVE(part), (DWORD)activate, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_frame_activate_guarded, E_UNEXPECTED, FALSE);
}

static void server_doc_doc_activate_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_doc_window_activate(call->document, (BOOL)call->value);
}

HRESULT WINAPI MfcOleServerDocXOnDocWindowActivate(void *part, BOOL activate) {
    ServerDocCall call = {DOC_FROM_ACTIVE(part), (DWORD)activate, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_doc_activate_guarded, E_UNEXPECTED, FALSE);
}

static void server_doc_resize_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_resize_border(call->document, call->first, (IOleInPlaceUIWindow *)call->out,
                                                     (BOOL)call->value);
}

HRESULT WINAPI MfcOleServerDocXResizeBorder(void *part, const RECT *rect, IOleInPlaceUIWindow *ui, BOOL is_frame) {
    ServerDocCall call = {DOC_FROM_ACTIVE(part), (DWORD)is_frame, rect, NULL, ui, S_OK};
    return server_doc_invoke(&call, server_doc_resize_guarded, E_UNEXPECTED, FALSE);
}

static void server_doc_modeless_guarded(void *context) {
    ServerDocCall *call = context;
    MfcFrameWindow *frame = call->document->in_place_frame;
    if (!frame)
        return;
    if (!call->value) {
        // 容器開啟強制回應對話方塊：伺服器框架進入強制回應狀態，但保留頂層視窗原本的啟用狀態。
        if (frame->modal_stack == 0) {
            MfcWindow *top = MfcWindowGetTopLevelParent(&frame->window);
            MFC_ENSURE(top);
            const BOOL enabled = IsWindowEnabled(top->handle);
            MfcFrameWindowBeginModalState(&frame->window);
            MfcWindowEnable(top, enabled);
        }
    } else if (frame->modal_stack) {
        MfcFrameWindowEndModalState(&frame->window);
    }
}

HRESULT WINAPI MfcOleServerDocXEnableModeless(void *part, BOOL enable) {
    ServerDocCall call = {DOC_FROM_ACTIVE(part), (DWORD)enable, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_modeless_guarded, E_UNEXPECTED, FALSE);
}

static const void *const server_active_vtable[10] = {
    server_active_query,
    server_active_add_ref,
    server_active_release,
    MfcOleServerDocXActiveGetWindow,
    MfcOleServerDocXActiveContextSensitiveHelp,
    MfcOleServerDocXTranslateAccelerator,
    MfcOleServerDocXOnFrameWindowActivate,
    MfcOleServerDocXOnDocWindowActivate,
    MfcOleServerDocXResizeBorder,
    MfcOleServerDocXEnableModeless,
};

// ---- COleServerDoc::XOleInPlaceObject ----

#define DOC_FROM_IN_PLACE(part) SERVER_FROM(part, in_place_object_part)

HRESULT WINAPI MfcOleServerDocXInPlaceGetWindow(void *part, HWND *window) {
    MfcOleServerDoc *document = DOC_FROM_IN_PLACE(part);
    return MfcOleServerDocXActiveGetWindow((void *)&document->in_place_active_part, window);
}

HRESULT WINAPI MfcOleServerDocXInPlaceContextSensitiveHelp(void *part, BOOL enter) {
    MfcOleServerDoc *document = DOC_FROM_IN_PLACE(part);
    return MfcOleServerDocXActiveContextSensitiveHelp((void *)&document->in_place_active_part, enter);
}

static void server_doc_in_place_deactivate_guarded(void *context) {
    ServerDocCall *call = context;
    if (call->document->in_place_frame)
        OLE_DOC_VTABLE(call->document)->on_deactivate(call->document);
}

HRESULT WINAPI MfcOleServerDocXInPlaceDeactivate(void *part) {
    ServerDocCall call = {DOC_FROM_IN_PLACE(part), 0, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_in_place_deactivate_guarded, E_UNEXPECTED, TRUE);
}

static void server_doc_ui_deactivate_guarded(void *context) {
    ServerDocCall *call = context;
    const MfcOleIPFrameWnd *frame = server_ip_frame(call->document);
    if (frame && frame->ui_active)
        OLE_DOC_VTABLE(call->document)->on_deactivate_ui(call->document, FALSE);
}

HRESULT WINAPI MfcOleServerDocXUIDeactivate(void *part) {
    ServerDocCall call = {DOC_FROM_IN_PLACE(part), 0, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_ui_deactivate_guarded, E_UNEXPECTED, FALSE);
}

static void server_doc_object_rects_guarded(void *context) {
    ServerDocCall *call = context;
    OLE_DOC_VTABLE(call->document)->on_set_item_rects(call->document, call->first, call->second);
}

HRESULT WINAPI MfcOleServerDocXSetObjectRects(void *part, const RECT *position, const RECT *clip) {
    if (!position || !clip)
        return E_INVALIDARG;
    ServerDocCall call = {DOC_FROM_IN_PLACE(part), 0, position, clip, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_object_rects_guarded, E_UNEXPECTED, FALSE);
}

static void server_doc_reactivate_guarded(void *context) {
    ServerDocCall *call = context;
    call->result = OLE_DOC_VTABLE(call->document)->on_reactivate_and_undo(call->document) ? S_OK
                                                                                            : INPLACE_E_NOTUNDOABLE;
}

HRESULT WINAPI MfcOleServerDocXReactivateAndUndo(void *part) {
    ServerDocCall call = {DOC_FROM_IN_PLACE(part), 0, NULL, NULL, NULL, S_OK};
    return server_doc_invoke(&call, server_doc_reactivate_guarded, S_OK, FALSE);
}

static const void *const server_in_place_vtable[9] = {
    server_in_place_query,
    server_in_place_add_ref,
    server_in_place_release,
    MfcOleServerDocXInPlaceGetWindow,
    MfcOleServerDocXInPlaceContextSensitiveHelp,
    MfcOleServerDocXInPlaceDeactivate,
    MfcOleServerDocXUIDeactivate,
    MfcOleServerDocXSetObjectRects,
    MfcOleServerDocXReactivateAndUndo,
};

// ---- COleServerDoc：對應表、虛擬表、建構與解構 ----

const MfcInterfaceMap *WINAPI MfcOleServerDocThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&IID_IPersistStorage, offsetof(MfcOleServerDoc, persist_storage_part)},
        {&IID_IOleObject, offsetof(MfcOleServerDoc, ole_object_part)},
        {&IID_IDataObject, offsetof(MfcOleServerDoc, data_object_part)},
        {&IID_IOleWindow, offsetof(MfcOleServerDoc, in_place_object_part)},
        {&IID_IOleInPlaceObject, offsetof(MfcOleServerDoc, in_place_object_part)},
        {&IID_IOleInPlaceActiveObject, offsetof(MfcOleServerDoc, in_place_active_part)},
        {NULL, -1}};
    static const MfcInterfaceMap map = {MfcOleLinkingDocThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL server_doc_interface_map(const void *object) {
    (void)object;
    return MfcOleServerDocThisInterfaceMap();
}

const MfcMessageMap *WINAPI MfcOleServerDocThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {WM_COMMAND, 0, server_id_file_update, server_id_file_update, 58, MfcOleServerDocOnFileUpdate},
        {WM_COMMAND, 0, server_id_file_save_copy_as, server_id_file_save_copy_as, 58, MfcOleServerDocOnFileSaveCopyAs},
        {WM_COMMAND, 0xffffffffu, server_id_app_exit, server_id_app_exit, 66, MfcOleServerDocOnUpdateFileExit},
        {WM_COMMAND, 0xffffffffu, server_id_file_update, server_id_file_update, 66, MfcOleServerDocOnUpdateFileUpdate},
        {0},
    };
    static const MfcMessageMap map = {MfcDocumentThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL server_doc_message_map(const void *object) {
    (void)object;
    return MfcOleServerDocThisMessageMap();
}

static void *MFC_THISCALL server_doc_destroy(MfcOleServerDoc *document, UINT flags);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcOleDocumentVtable server_doc_vtable = {
    .document = {.runtime_class = (void *)MfcClassCOleServerDoc, .destroy = (void *)server_doc_destroy,
                 MFC_OLE_LINKING_BASE_OVERRIDES, .message_map = server_doc_message_map,
                 .interface_map = server_doc_interface_map, .get_interface_hook = MfcOleServerDocGetInterfaceHook,
                 .delete_contents = (void *)MfcOleServerDocDeleteContents,
                 .on_save_document = (void *)MfcOleServerDocOnSaveDocument,
                 .close = (void *)MfcOleServerDocOnCloseDocument,
                 .can_close_frame = (void *)MfcOleServerDocCanCloseFrame,
                 .save_modified = (void *)MfcOleServerDocSaveModified,
                 .get_default_menu = (void *)MfcOleServerDocGetDefaultMenu,
                 .get_default_accelerator = (void *)MfcOleServerDocGetDefaultAccelerator},
    MFC_OLE_LINKING_SLOTS,
    .get_moniker = (void *)MfcOleServerDocGetMoniker,
    .on_get_linked_item = MfcOleServerDocOnGetLinkedItem,
    .on_update_document = MfcOleServerDocOnUpdateDocument,
    .on_get_embedded_item = (void *)_purecall,
    .on_close = MfcOleServerDocOnClose,
    .on_set_host_names = MfcOleServerDocOnSetHostNames,
    .on_exec_ole_cmd = (void *)MfcDefault_const_20_80004001,
    .get_doc_object_server = (void *)MfcDefault_zero_4,
    .on_show_document = MfcOleServerDocOnShowDocument,
    .on_deactivate = MfcOleServerDocOnDeactivate,
    .on_deactivate_ui = MfcOleServerDocOnDeactivateUI,
    .on_doc_window_activate = MfcOleServerDocOnDocWindowActivate,
    .on_show_control_bars = MfcOleServerDocOnShowControlBars,
    .on_set_item_rects = MfcOleServerDocOnSetItemRects,
    .on_reactivate_and_undo = (void *)MfcDefault_zero_0,
    .on_frame_window_activate = MfcOleServerDocOnFrameWindowActivate,
    .create_in_place_frame = MfcOleServerDocCreateInPlaceFrame,
    .destroy_in_place_frame = MfcOleServerDocDestroyInPlaceFrame,
    .on_resize_border = MfcOleServerDocOnResizeBorder,
    .get_file_type_string = MfcOleServerDocGetFileTypeString,
    .on_new_embedding = MfcOleServerDocOnNewEmbedding,
    .on_open_embedding = MfcOleServerDocOnOpenEmbedding,
    .on_save_embedding = MfcOleServerDocOnSaveEmbedding,
};
#pragma GCC diagnostic pop

MfcOleServerDoc *MFC_THISCALL MfcOleServerDocConstruct(MfcOleServerDoc *document) {
    MfcOleLinkingDocConstruct(&document->base);
    server_document(document)->vtable = &server_doc_vtable.document;
    document->client_site = NULL;
    MfcStringInit(&document->host_object);
    document->container_visible = document->closing = FALSE;
    document->embedded_item = NULL;
    document->in_place_frame = NULL;
    document->original_parent = NULL;
    document->original_style = document->original_ex_style = 0;
    document->doc_object_server = NULL;
    document->persist_storage_part = &server_storage_vtable;
    document->ole_object_part = server_ole_object_vtable;
    document->data_object_part = server_data_object_vtable;
    document->in_place_object_part = server_in_place_vtable;
    document->in_place_active_part = server_active_vtable;
    return document;
}

void MFC_THISCALL MfcOleServerDocDestruct(MfcOleServerDoc *document) {
    MfcDocument *base = server_document(document);
    base->vtable = &server_doc_vtable.document;
    MfcOleServerDocDeleteContents(document);
    if (document->embedded_item) {
        // 放掉內嵌項目時文件可能已無參照，暫時持有一個以免項目的最終釋放再次關閉文件。
        InterlockedIncrement(&base->target.refs);
        MfcCommandTargetExternalRelease(&document->embedded_item->item.target);
        document->embedded_item = NULL;
        InterlockedDecrement(&base->target.refs);
    }
    POSITION position = ole_document_start(server_ole(document));
    MfcOleServerItem *item;
    while ((item = MfcOleDocumentGetNextServerItem(server_ole(document), &position)) != NULL)
        MfcOleDocumentRemoveItem(server_ole(document), &item->item);
    if (document->doc_object_server) {
        document->doc_object_server->vtable->destroy(document->doc_object_server, 1);
        document->doc_object_server = NULL;
    }
    ole_document_release_root(server_ole(document));
    ole_release(&document->client_site);
    MfcStringDestroy(&document->host_object);
    MfcOleLinkingDocDestruct(&document->base);
}

static void *MFC_THISCALL server_doc_destroy(MfcOleServerDoc *document, UINT flags) {
    return object_delete(document, flags, (MfcObjectDestructor)MfcOleServerDocDestruct, sizeof(*document));
}
