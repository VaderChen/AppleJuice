// CDocTemplate／CSingleDocTemplate／CMultiDocTemplate、CDocManager，以及 CWinApp 的文件範本、開檔對話方塊、
// 應用程式登錄機碼與殼層檔案類型登錄。

enum {
    doc_string_window_title, doc_string_doc_name, doc_string_file_new_name, doc_string_filter_name,
    doc_string_filter_ext, doc_string_type_id, doc_string_type_name,
};
enum {
    doc_confidence_none, doc_confidence_maybe_foreign, doc_confidence_maybe_native, doc_confidence_yes_foreign,
    doc_confidence_yes_native, doc_confidence_already_open,
};
enum {
    mfc_ids_open_file = 0xf000, mfc_ids_all_filter = 0xf002, mfc_idp_failed_to_create_doc = 0xf104,
    mfc_idd_new_type = 0x7801, mfc_idc_type_list = 100,
    frame_child_clipped = WS_CHILD | WS_CLIPSIBLINGS,
    frame_add_to_title = 0x8000, // FWS_ADDTOTITLE
    frame_default_style = WS_OVERLAPPEDWINDOW | frame_add_to_title,
};

// 若程式在 InitApplication 前就建立範本（全域物件），範本先放在靜態清單，待 AddDocTemplate(NULL) 移入管理器。
static void doc_static_list_add(MfcDocTemplate *item) {
    if (!doc_manager_static_list)
        doc_manager_static_list = MfcPtrListConstruct(mfc_allocate(sizeof(MfcList)), 10);
    if (!doc_manager_static)
        doc_manager_static = MfcDocManagerConstruct(mfc_allocate(sizeof(MfcDocManager)));
    MfcObListAddTail(doc_manager_static_list, item);
}

static MfcDocTemplate *doc_next_template(MfcObjectListNode **node) {
    MfcDocTemplate *item = (*node)->value;
    *node = (*node)->next;
    return item;
}

static void doc_load_menu_pair(UINT id, HMENU *menu, HACCEL *accelerators) {
    if (!id || *menu)
        return;
    const HINSTANCE module = AfxFindResourceHandle(MAKEINTRESOURCEW(LOWORD(id)), (LPCWSTR)RT_MENU);
    *menu = LoadMenuW(module, MAKEINTRESOURCEW(LOWORD(id)));
    *accelerators = LoadAcceleratorsW(module, MAKEINTRESOURCEW(LOWORD(id)));
}

static MfcWindow *doc_main_window(void) {
    MfcWinThread *thread = AfxGetThread();
    return thread && thread->vtable && thread->vtable->get_main_window ? thread->vtable->get_main_window(thread) : NULL;
}

static const MfcFrameWindowVtable *doc_frame_table(const MfcFrameWindow *frame) {
    return (const MfcFrameWindowVtable *)frame->window.vtable;
}

// ---- CDocTemplate ----

void __attribute__((thiscall)) MfcDocTemplateLoadTemplate(MfcDocTemplate *item) {
    if (document_string_empty(&item->doc_strings))
        string_load_resource(&item->doc_strings, item->resource_id);
    doc_load_menu_pair(item->embedding_resource_id, &item->embedding_menu, &item->embedding_accelerators);
    doc_load_menu_pair(item->server_resource_id, &item->in_place_server_menu, &item->in_place_server_accelerators);
    doc_load_menu_pair(item->container_resource_id, &item->in_place_menu, &item->in_place_accelerators);
}

MfcDocTemplate *__attribute__((thiscall)) MfcDocTemplateConstruct(MfcDocTemplate *item, UINT resource,
                                                                 const MfcRuntimeClass *document_class,
                                                                 const MfcRuntimeClass *frame_class,
                                                                 const MfcRuntimeClass *view_class) {
    MfcCommandTargetInit(&item->target);
    MfcStringInit(&item->class_id);
    MfcStringInit(&item->doc_strings);
    item->resource_id = resource;
    item->document_class = document_class;
    item->frame_class = frame_class;
    item->view_class = view_class;
    item->server_resource_id = item->embedding_resource_id = item->container_resource_id = 0;
    item->preview_resource_id = 0;
    item->ole_frame_class = item->ole_view_class = item->preview_frame_class = item->preview_view_class = NULL;
    item->attached_factory = NULL;
    item->in_place_menu = item->embedding_menu = item->in_place_server_menu = NULL;
    item->in_place_accelerators = item->embedding_accelerators = item->in_place_server_accelerators = NULL;
    memset(&item->clsid, 0, sizeof(item->clsid));
    if (doc_manager_static_init) {
        item->auto_delete = FALSE;
        doc_static_list_add(item);
    } else {
        item->auto_delete = TRUE;
        MfcDocTemplateLoadTemplate(item);
    }
    return item;
}

void __attribute__((thiscall)) MfcDocTemplateDestruct(MfcDocTemplate *item) {
    if (item->in_place_menu)
        DestroyMenu(item->in_place_menu);
    if (item->embedding_menu)
        DestroyMenu(item->embedding_menu);
    if (item->in_place_server_menu)
        DestroyMenu(item->in_place_server_menu);
    MfcStringDestroy(&item->doc_strings);
    MfcStringDestroy(&item->class_id);
    MfcCommandTargetDestroy(&item->target);
}

void __attribute__((thiscall)) MfcDocTemplateAddDocument(MfcDocTemplate *item, MfcDocument *document) {
    document->doc_template = item;
}

void __attribute__((thiscall)) MfcDocTemplateRemoveDocument(MfcDocTemplate *item, MfcDocument *document) {
    (void)item;
    document->doc_template = NULL;
}

BOOL __attribute__((thiscall)) MfcDocTemplateGetDocString(const MfcDocTemplate *item, MfcString *out, int index) {
    return AfxExtractSubString(out, document_text(&item->doc_strings), index, L'\n');
}

int __attribute__((thiscall)) MfcDocTemplateMatchDocType(MfcDocTemplate *item, const WCHAR *path, MfcDocument **match) {
    *match = NULL;
    for (void *position = item->vtable->first_document(item); position;) {
        MfcDocument *document = item->vtable->next_document(item, &position);
        if (AfxComparePath(document_text(&document->path_name), path)) {
            *match = document;
            return doc_confidence_already_open;
        }
    }
    int confidence = doc_confidence_yes_foreign;
    MfcString extension;
    MfcStringInit(&extension);
    if (item->vtable->get_doc_string(item, &extension, doc_string_filter_ext) && !document_string_empty(&extension) &&
        AfxComparePath(document_find_extension(path), document_text(&extension)))
        confidence = doc_confidence_yes_native;
    MfcStringDestroy(&extension);
    return confidence;
}

MfcDocument *__attribute__((thiscall)) MfcDocTemplateCreateNewDocument(MfcDocTemplate *item) {
    if (!item->document_class)
        return NULL;
    MfcDocument *document = MfcRuntimeClassCreateObject(item->document_class);
    if (document)
        item->vtable->add_document(item, document);
    return document;
}

MfcFrameWindow *__attribute__((thiscall)) MfcDocTemplateCreateNewFrame(MfcDocTemplate *item, MfcDocument *document,
                                                                      MfcFrameWindow *other) {
    MfcCreateContext context = {item->view_class, document, item, NULL, other};
    if (!item->frame_class)
        return NULL;
    MfcFrameWindow *frame = MfcRuntimeClassCreateObject(item->frame_class);
    if (!frame)
        return NULL;
    return doc_frame_table(frame)->load_frame(frame, item->resource_id, frame_default_style, NULL, &context) ? frame : NULL;
}

MfcFrameWindow *__attribute__((thiscall)) MfcDocTemplateCreateOleFrame(MfcDocTemplate *item, MfcWindow *parent,
                                                                      MfcDocument *document, BOOL create_view) {
    MfcCreateContext context = {create_view ? item->ole_view_class : NULL, document, item, NULL, NULL};
    if (!item->ole_frame_class)
        return NULL;
    MfcFrameWindow *frame = MfcRuntimeClassCreateObject(item->ole_frame_class);
    if (!frame)
        return NULL;
    return doc_frame_table(frame)->load_frame(frame, item->server_resource_id, frame_child_clipped, parent, &context)
               ? frame
               : NULL;
}

const MfcRuntimeClass *__cdecl MfcClassCFrameWnd(void);

MfcFrameWindow *__attribute__((thiscall)) MfcDocTemplateCreatePreviewFrame(MfcDocTemplate *item, MfcWindow *parent,
                                                                          MfcDocument *document) {
    MfcCreateContext context = {item->preview_view_class ? item->preview_view_class : item->view_class, document, NULL,
                                NULL, NULL};
    const MfcRuntimeClass *frame_class = item->preview_frame_class ? item->preview_frame_class : MfcClassCFrameWnd();
    MfcFrameWindow *frame = MfcRuntimeClassCreateObject(frame_class);
    if (!frame)
        return NULL;
    const MfcFrameWindowVtable *table = doc_frame_table(frame);
    if (item->preview_resource_id)
        return table->load_frame(frame, item->preview_resource_id, frame_child_clipped, parent, &context) ? frame : NULL;
    AfxEndDeferRegisterClass(mfc_reg_frameorview);
    WNDCLASSW cls;
    if (!GetClassInfoW(AfxGetModuleState()->instance, mfc_class_frame_or_view, &cls))
        return frame;
    const WCHAR *name = AfxRegisterWndClass(cls.style, cls.hCursor, cls.hbrBackground, NULL);
    const RECT empty = {0, 0, 0, 0};
    return table->create_frame(frame, name, L"", frame_child_clipped, &empty, parent, NULL, 0, &context) ? frame : NULL;
}

void __attribute__((thiscall)) MfcFrameWindowInitialUpdateFrame(MfcFrameWindow *frame, MfcDocument *document,
                                                                BOOL make_visible);

void __attribute__((thiscall)) MfcDocTemplateInitialUpdateFrame(MfcDocTemplate *item, MfcFrameWindow *frame,
                                                                MfcDocument *document, BOOL make_visible) {
    (void)item;
    MfcFrameWindowInitialUpdateFrame(frame, document, make_visible);
}

BOOL __attribute__((thiscall)) MfcDocTemplateSaveAllModified(MfcDocTemplate *item) {
    for (void *position = item->vtable->first_document(item); position;) {
        MfcDocument *document = item->vtable->next_document(item, &position);
        if (!document->vtable->save_modified(document))
            return FALSE;
    }
    return TRUE;
}

void __attribute__((thiscall)) MfcDocTemplateCloseAllDocuments(MfcDocTemplate *item, BOOL end_session) {
    (void)end_session;
    for (void *position = item->vtable->first_document(item); position;) {
        MfcDocument *document = item->vtable->next_document(item, &position);
        document->vtable->close(document);
    }
}

void __attribute__((thiscall)) MfcDocTemplateOnIdle(MfcDocTemplate *item) {
    for (void *position = item->vtable->first_document(item); position;) {
        MfcDocument *document = item->vtable->next_document(item, &position);
        document->vtable->on_idle(document);
    }
}

BOOL __attribute__((thiscall)) MfcDocTemplateOnCmdMsg(MfcDocTemplate *item, UINT id, int code, void *extra,
                                                     MfcCommandHandlerInfo *info) {
    enum { cn_ole_unregister = -4 };
    MfcCommandTarget *factory = AfxDynamicDownCast(MfcClassCCmdTarget(), item->attached_factory);
    if (code == cn_ole_unregister && factory)
        return factory->vtable->on_command_message(factory, id, code, extra, info);
    return MfcCommandTargetOnCmdMsg(item, id, code, extra, info);
}

void __attribute__((thiscall)) MfcDocTemplateSetContainerInfo(MfcDocTemplate *item, UINT container) {
    item->container_resource_id = container;
    if (!doc_manager_static_init)
        item->vtable->load_template(item);
}

void __attribute__((thiscall)) MfcDocTemplateSetServerInfo(MfcDocTemplate *item, UINT embedding, UINT in_place,
                                                          const MfcRuntimeClass *frame_class,
                                                          const MfcRuntimeClass *view_class) {
    item->ole_frame_class = frame_class;
    item->ole_view_class = view_class;
    item->embedding_resource_id = embedding;
    item->server_resource_id = in_place;
    if (!doc_manager_static_init)
        item->vtable->load_template(item);
}

void __attribute__((thiscall)) MfcDocTemplateSetPreviewInfo(MfcDocTemplate *item, UINT resource,
                                                           const MfcRuntimeClass *frame_class,
                                                           const MfcRuntimeClass *view_class) {
    item->preview_resource_id = resource;
    item->preview_frame_class = frame_class;
    item->preview_view_class = view_class;
}

// 新文件預設標題：文件名稱字串（多重範本另加未命名序號），沒有時使用「未命名」資源字串。
static void doc_set_default_title(MfcDocTemplate *item, MfcDocument *document, UINT untitled_number) {
    MfcString name;
    MfcStringInit(&name);
    if (item->vtable->get_doc_string(item, &name, doc_string_doc_name) && !document_string_empty(&name)) {
        if (untitled_number) {
            WCHAR digits[16];
            const int length = swprintf_s(digits, ARRAYSIZE(digits), L"%d", untitled_number);
            string_append_text(&name, digits, length > 0 ? length : 0, string_wide);
        }
    } else if (!string_load_resource(&name, mfc_ids_untitled)) {
        MfcStringDestroy(&name);
        AfxThrowInvalidArgException();
    }
    document->vtable->set_title(document, document_text(&name));
    MfcStringDestroy(&name);
}

// 開檔失敗後的善後：新建立的框架連同文件一併關閉；沿用的文件則還原修改旗標或重設為新文件。
static MfcDocument *doc_open_failed(MfcDocTemplate *item, MfcDocument *document, MfcFrameWindow *frame, BOOL created,
                                    BOOL was_modified) {
    if (created) {
        frame->window.vtable->destroy_window(&frame->window);
    } else if (!document->vtable->is_modified(document)) {
        document->vtable->set_modified_flag(document, was_modified);
    } else {
        item->vtable->set_default_title(item, document);
        document->vtable->on_new_document(document);
    }
    return NULL;
}

// 開啟既有檔案或建立新文件；單一與多重範本共用，差別在文件與框架是否沿用。
static MfcDocument *doc_open_file(MfcDocTemplate *item, MfcDocument *document, MfcFrameWindow *frame, BOOL created,
                                  const WCHAR *path, BOOL add_to_mru, BOOL make_visible, UINT *untitled_count) {
    // 多重範本（有未命名計數）每次都建立新框架，失敗時一律關閉該框架。
    const BOOL owns_frame = created || untitled_count;
    if (!path) {
        item->vtable->set_default_title(item, document);
        if (!make_visible)
            document->embedded = TRUE;
        if (!document->vtable->on_new_document(document)) {
            if (owns_frame)
                frame->window.vtable->destroy_window(&frame->window);
            return NULL;
        }
        if (untitled_count)
            ++*untitled_count;
    } else {
        MfcWinApp *app = current_app();
        MfcCommandTargetBeginWaitCursor((MfcCommandTarget *)app);
        const BOOL was_modified = document->vtable->is_modified(document);
        document->vtable->set_modified_flag(document, FALSE);
        if (!document->vtable->on_open_document(document, path)) {
            doc_open_failed(item, document, frame, owns_frame, was_modified);
            MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
            return NULL;
        }
        document->vtable->set_path_name(document, path, add_to_mru);
        document->vtable->on_document_event(document, document_event_open);
        MfcCommandTargetEndWaitCursor((MfcCommandTarget *)app);
    }
    MfcWinThread *thread = AfxGetThread();
    if (created && thread && !thread->main_window && !untitled_count)
        thread->main_window = &frame->window;
    item->vtable->initial_update_frame(item, frame, document, make_visible);
    return document;
}

// 建立文件專用框架；框架失敗時刪除文件（建立期間暫停自動刪除，避免框架提前銷毀文件）。
static MfcFrameWindow *doc_create_frame(MfcDocTemplate *item, MfcDocument *document) {
    const BOOL auto_delete = document->auto_delete;
    document->auto_delete = FALSE;
    MfcFrameWindow *frame = item->vtable->create_new_frame(item, document, NULL);
    document->auto_delete = auto_delete;
    if (!frame) {
        MfcAfxMessageBoxResource(mfc_idp_failed_to_create_doc, MB_OK, (UINT)-1);
        document->vtable->destroy(document, 1);
    }
    return frame;
}

// ---- CSingleDocTemplate ----

static const MfcDocTemplateVtable single_doc_template_vtable;
static const MfcDocTemplateVtable multi_doc_template_vtable;

MfcSingleDocTemplate *__attribute__((thiscall)) MfcSingleDocTemplateConstruct(MfcSingleDocTemplate *item, UINT resource,
                                                                             const MfcRuntimeClass *document_class,
                                                                             const MfcRuntimeClass *frame_class,
                                                                             const MfcRuntimeClass *view_class) {
    MfcDocTemplateConstruct(&item->base, resource, document_class, frame_class, view_class);
    item->only_document = NULL;
    item->base.vtable = &single_doc_template_vtable;
    return item;
}

void __attribute__((thiscall)) MfcSingleDocTemplateDestruct(MfcSingleDocTemplate *item) {
    item->base.vtable = &single_doc_template_vtable;
    MfcDocTemplateDestruct(&item->base);
}

void __attribute__((thiscall)) MfcSingleDocTemplateAddDocument(MfcSingleDocTemplate *item, MfcDocument *document) {
    document->doc_template = &item->base;
    item->only_document = document;
}

void __attribute__((thiscall)) MfcSingleDocTemplateRemoveDocument(MfcSingleDocTemplate *item, MfcDocument *document) {
    document->doc_template = NULL;
    item->only_document = NULL;
}

void *__attribute__((thiscall)) MfcSingleDocTemplateGetFirstDocPosition(const MfcSingleDocTemplate *item) {
    return item->only_document ? (void *)(intptr_t)-1 : NULL;
}

MfcDocument *__attribute__((thiscall)) MfcSingleDocTemplateGetNextDoc(const MfcSingleDocTemplate *item, void **position) {
    MfcDocument *document = *position == (void *)(intptr_t)-1 ? item->only_document : NULL;
    *position = NULL;
    return document;
}

void __attribute__((thiscall)) MfcSingleDocTemplateSetDefaultTitle(MfcSingleDocTemplate *item, MfcDocument *document) {
    doc_set_default_title(&item->base, document, 0);
}

MfcDocument *__attribute__((thiscall)) MfcSingleDocTemplateOpenDocumentFile(MfcSingleDocTemplate *item, const WCHAR *path,
                                                                           BOOL add_to_mru, BOOL make_visible) {
    MfcDocument *document = item->only_document;
    MfcFrameWindow *frame = NULL;
    BOOL created = FALSE;
    if (document) {
        if (!document->vtable->save_modified(document)) {
            mfc_remove_from_mru = FALSE;
            return NULL;
        }
        frame = (MfcFrameWindow *)doc_main_window();
    } else {
        document = item->base.vtable->create_new_document(&item->base);
        created = TRUE;
        if (!document) {
            MfcAfxMessageBoxResource(mfc_idp_failed_to_create_doc, MB_OK, (UINT)-1);
            return NULL;
        }
    }
    if (!frame) {
        frame = doc_create_frame(&item->base, document);
        if (!frame)
            return NULL;
    }
    return doc_open_file(&item->base, document, frame, created, path, add_to_mru, make_visible, NULL);
}

MfcDocument *__attribute__((thiscall)) MfcSingleDocTemplateOpenDocumentFileVisible(MfcSingleDocTemplate *item,
                                                                                  const WCHAR *path, BOOL make_visible) {
    return item->base.vtable->open_document_file_mru(&item->base, path, TRUE, make_visible);
}

// ---- CMultiDocTemplate ----

void __attribute__((thiscall)) MfcMultiDocTemplateLoadTemplate(MfcMultiDocTemplate *item) {
    MfcDocTemplateLoadTemplate(&item->base);
    doc_load_menu_pair(item->base.resource_id, &item->shared_menu, &item->accelerators);
}

MfcMultiDocTemplate *__attribute__((thiscall)) MfcMultiDocTemplateConstruct(MfcMultiDocTemplate *item, UINT resource,
                                                                           const MfcRuntimeClass *document_class,
                                                                           const MfcRuntimeClass *frame_class,
                                                                           const MfcRuntimeClass *view_class) {
    const BOOL static_init = doc_manager_static_init;
    // 基底建構會在非靜態階段呼叫 CDocTemplate::LoadTemplate；多重範本的共用選單由下方另外載入。
    MfcDocTemplateConstruct(&item->base, resource, document_class, frame_class, view_class);
    item->base.vtable = &multi_doc_template_vtable;
    MfcPtrListConstruct(&item->documents, 10);
    item->shared_menu = NULL;
    item->accelerators = NULL;
    item->untitled_count = 0;
    if (!static_init)
        MfcMultiDocTemplateLoadTemplate(item);
    return item;
}

void __attribute__((thiscall)) MfcMultiDocTemplateDestruct(MfcMultiDocTemplate *item) {
    item->base.vtable = &multi_doc_template_vtable;
    if (item->shared_menu)
        DestroyMenu(item->shared_menu);
    MfcObListRemoveAll(&item->documents);
    MfcDocTemplateDestruct(&item->base);
}

void __attribute__((thiscall)) MfcMultiDocTemplateAddDocument(MfcMultiDocTemplate *item, MfcDocument *document) {
    document->doc_template = &item->base;
    MfcObListAddTail(&item->documents, document);
}

void __attribute__((thiscall)) MfcMultiDocTemplateRemoveDocument(MfcMultiDocTemplate *item, MfcDocument *document) {
    document->doc_template = NULL;
    MfcObListRemoveAt(&item->documents, MfcObListFind(&item->documents, document, NULL));
}

void *__attribute__((thiscall)) MfcMultiDocTemplateGetFirstDocPosition(const MfcMultiDocTemplate *item) {
    return item->documents.head;
}

void __attribute__((thiscall)) MfcMultiDocTemplateSetDefaultTitle(MfcMultiDocTemplate *item, MfcDocument *document) {
    doc_set_default_title(&item->base, document, item->untitled_count + 1);
}

MfcDocument *__attribute__((thiscall)) MfcMultiDocTemplateOpenDocumentFile(MfcMultiDocTemplate *item, const WCHAR *path,
                                                                          BOOL add_to_mru, BOOL make_visible) {
    MfcDocument *document = item->base.vtable->create_new_document(&item->base);
    if (!document) {
        MfcAfxMessageBoxResource(mfc_idp_failed_to_create_doc, MB_OK, (UINT)-1);
        return NULL;
    }
    MfcFrameWindow *frame = doc_create_frame(&item->base, document);
    if (!frame)
        return NULL;
    return doc_open_file(&item->base, document, frame, FALSE, path, add_to_mru, make_visible, &item->untitled_count);
}

MfcDocument *__attribute__((thiscall)) MfcMultiDocTemplateOpenDocumentFileVisible(MfcMultiDocTemplate *item,
                                                                                 const WCHAR *path, BOOL make_visible) {
    return item->base.vtable->open_document_file_mru(&item->base, path, TRUE, make_visible);
}

#define DOC_TEMPLATE_COMMON_METHODS \
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4}, \
    .on_command = (void *)MfcDocTemplateOnCmdMsg, .on_final_release = (MfcFinalRelease)MfcCommandTargetOnFinalRelease, \
    MFC_COMMAND_TARGET_COM_METHODS, \
    .interface_map = MfcCommandTargetInterfaceMap, .message_map = MfcCommandTargetMessageMap, \
    .get_doc_string = MfcDocTemplateGetDocString, .match_doc_type = MfcDocTemplateMatchDocType, \
    .create_new_document = MfcDocTemplateCreateNewDocument, .create_new_frame = MfcDocTemplateCreateNewFrame, \
    .initial_update_frame = MfcDocTemplateInitialUpdateFrame, .save_all_modified = MfcDocTemplateSaveAllModified, \
    .close_all_documents = MfcDocTemplateCloseAllDocuments, .on_idle = MfcDocTemplateOnIdle

static void *__attribute__((thiscall)) single_doc_template_destroy(MfcDocTemplate *item, UINT flags) {
    return object_delete(item, flags, (MfcObjectDestructor)MfcSingleDocTemplateDestruct, sizeof(MfcSingleDocTemplate));
}

static void *__attribute__((thiscall)) multi_doc_template_destroy(MfcDocTemplate *item, UINT flags) {
    return object_delete(item, flags, (MfcObjectDestructor)MfcMultiDocTemplateDestruct, sizeof(MfcMultiDocTemplate));
}

const MfcRuntimeClass *__cdecl MfcClassCSingleDocTemplate(void);
const MfcRuntimeClass *__cdecl MfcClassCMultiDocTemplate(void);

static const MfcDocTemplateVtable single_doc_template_vtable = {
    .runtime_class = (void *)MfcClassCSingleDocTemplate, .destroy = (void *)single_doc_template_destroy,
    DOC_TEMPLATE_COMMON_METHODS,
    .load_template = MfcDocTemplateLoadTemplate,
    .first_document = (void *)MfcSingleDocTemplateGetFirstDocPosition,
    .next_document = (void *)MfcSingleDocTemplateGetNextDoc,
    .add_document = (void *)MfcSingleDocTemplateAddDocument, .remove_document = (void *)MfcSingleDocTemplateRemoveDocument,
    .open_document_file_mru = (void *)MfcSingleDocTemplateOpenDocumentFile,
    .open_document_file = (void *)MfcSingleDocTemplateOpenDocumentFileVisible,
    .set_default_title = (void *)MfcSingleDocTemplateSetDefaultTitle,
};

static const MfcDocTemplateVtable multi_doc_template_vtable = {
    .runtime_class = (void *)MfcClassCMultiDocTemplate, .destroy = (void *)multi_doc_template_destroy,
    DOC_TEMPLATE_COMMON_METHODS,
    .load_template = (void *)MfcMultiDocTemplateLoadTemplate,
    .first_document = (void *)MfcMultiDocTemplateGetFirstDocPosition,
    .next_document = (void *)MfcObjectListNextValue,
    .add_document = (void *)MfcMultiDocTemplateAddDocument, .remove_document = (void *)MfcMultiDocTemplateRemoveDocument,
    .open_document_file_mru = (void *)MfcMultiDocTemplateOpenDocumentFile,
    .open_document_file = (void *)MfcMultiDocTemplateOpenDocumentFileVisible,
    .set_default_title = (void *)MfcMultiDocTemplateSetDefaultTitle,
};
#undef DOC_TEMPLATE_COMMON_METHODS

// ---- CDocManager ----

static const MfcDocManagerVtable doc_manager_vtable;

MfcDocManager *__attribute__((thiscall)) MfcDocManagerConstruct(MfcDocManager *manager) {
    manager->vtable = &doc_manager_vtable;
    MfcPtrListConstruct(&manager->templates, 10);
    return manager;
}

void __attribute__((thiscall)) MfcDocManagerDestruct(MfcDocManager *manager) {
    manager->vtable = &doc_manager_vtable;
    for (MfcObjectListNode *node = manager->first_template; node;) {
        MfcObjectListNode *current = node;
        MfcDocTemplate *item = doc_next_template(&node);
        if (item->auto_delete) {
            MfcObListRemoveAt(&manager->templates, (POSITION)current);
            item->vtable->destroy(item, 1);
        }
    }
    MfcObListRemoveAll(&manager->templates);
}

static void *__attribute__((thiscall)) doc_manager_destroy(MfcDocManager *manager, UINT flags) {
    return object_delete(manager, flags, (MfcObjectDestructor)MfcDocManagerDestruct, sizeof(*manager));
}

void __attribute__((thiscall)) MfcDocManagerAddDocTemplate(MfcDocManager *manager, MfcDocTemplate *item) {
    if (item) {
        item->vtable->load_template(item);
        MfcObListAddTail(&manager->templates, item);
        return;
    }
    MfcList *list = doc_manager_static_list;
    if (list) {
        for (MfcObjectListNode *node = (MfcObjectListNode *)list->head; node;)
            manager->vtable->add_template(manager, doc_next_template(&node));
        MfcObListDestruct(list);
        MfcOperatorDelete(list);
        doc_manager_static_list = NULL;
    }
    doc_manager_static_init = FALSE;
}

void __attribute__((thiscall)) MfcDocManagerCloseAllDocuments(MfcDocManager *manager, BOOL end_session) {
    for (MfcObjectListNode *node = manager->first_template; node;) {
        MfcDocTemplate *item = doc_next_template(&node);
        item->vtable->close_all_documents(item, end_session);
    }
}

BOOL __attribute__((thiscall)) MfcDocManagerSaveAllModified(MfcDocManager *manager) {
    for (MfcObjectListNode *node = manager->first_template; node;) {
        MfcDocTemplate *item = doc_next_template(&node);
        if (!item->vtable->save_all_modified(item))
            return FALSE;
    }
    return TRUE;
}

MfcDocTemplate *__attribute__((thiscall)) MfcDocManagerGetBestTemplate(MfcDocManager *manager, const WCHAR *path) {
    if (!path)
        AfxThrowInvalidArgException();
    MfcDocTemplate *best = NULL;
    int best_match = doc_confidence_none;
    MfcDocument *open = NULL;
    for (MfcObjectListNode *node = manager->first_template; node;) {
        MfcDocTemplate *item = doc_next_template(&node);
        const int match = item->vtable->match_doc_type(item, path, &open);
        if (match > best_match) {
            best_match = match;
            best = item;
        }
    }
    return best;
}

// 篩選字串：「名稱\0*.ext1;*.ext2\0」；第一個副檔名成為預設副檔名，篩選索引指向該範本。
static void doc_append_filter(MfcString *filter, OPENFILENAMEW *ofn, const MfcDocTemplate *item, MfcString *default_ext) {
    MfcString extensions, name;
    MfcStringInit(&extensions);
    MfcStringInit(&name);
    if (item->vtable->get_doc_string(item, &extensions, doc_string_filter_ext) && !document_string_empty(&extensions) &&
        item->vtable->get_doc_string(item, &name, doc_string_filter_name) && !document_string_empty(&name)) {
        if (default_ext)
            string_empty(default_ext, string_wide);
        string_append_text(filter, document_text(&name), string_data(&name)->length, string_wide);
        string_append_text(filter, L"", 1, string_wide);
        BOOL any = FALSE;
        for (const WCHAR *at = document_text(&extensions); *at;) {
            const size_t skip = wcsspn(at, L";");
            at += skip;
            const size_t length = wcscspn(at, L";");
            if (!length)
                break;
            if (default_ext && document_string_empty(default_ext)) {
                string_set(default_ext, at + 1, (int)length - 1, string_wide);
                ofn->lpstrDefExt = document_text(default_ext);
                ofn->nFilterIndex = ofn->nMaxCustFilter + 1;
            }
            if (any)
                string_append_text(filter, L";", 1, string_wide);
            string_append_text(filter, L"*", 1, string_wide);
            string_append_text(filter, at, (int)length, string_wide);
            any = TRUE;
            at += length;
        }
        if (any)
            string_append_text(filter, L"", 1, string_wide);
        ++ofn->nMaxCustFilter;
    }
    MfcStringDestroy(&name);
    MfcStringDestroy(&extensions);
}

// 一般檔案對話方塊的強制回應包裝：停用應用程式非強制回應視窗、決定擁有者並於結束後恢復。
static BOOL doc_run_file_dialog(OPENFILENAMEW *ofn, BOOL open) {
    const BOOL has_app = AfxGetModuleState()->application != NULL;
    if (has_app)
        MfcAppDoEnableModeless(FALSE);
    HWND top = NULL;
    ofn->hwndOwner = MfcWindowGetSafeOwnerHandle(ofn->hwndOwner, &top);
    const BOOL accepted = open ? GetOpenFileNameW(ofn) : GetSaveFileNameW(ofn);
    if (top && IsWindow(top))
        EnableWindow(top, TRUE);
    if (has_app)
        MfcAppDoEnableModeless(TRUE);
    return accepted;
}

BOOL __attribute__((thiscall)) MfcDocManagerDoPromptFileName(MfcDocManager *manager, MfcString *file_name, UINT title_id,
                                                            DWORD flags, BOOL open, MfcDocTemplate *item) {
    MfcString title, filter, default_ext, all_filter;
    MfcStringInit(&title);
    if (!string_load_resource(&title, title_id)) {
        MfcStringDestroy(&title);
        AfxThrowInvalidArgException();
    }
    MfcStringInit(&filter);
    MfcStringInit(&default_ext);
    MfcStringInit(&all_filter);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hInstance = AfxGetModuleState()->resource;
    ofn.Flags = OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER | OFN_ENABLESIZING | flags;
    if (item) {
        doc_append_filter(&filter, &ofn, item, &default_ext);
    } else {
        BOOL first = TRUE;
        for (MfcObjectListNode *node = manager->first_template; node; first = FALSE)
            doc_append_filter(&filter, &ofn, doc_next_template(&node), first ? &default_ext : NULL);
    }
    string_load_resource(&all_filter, mfc_ids_all_filter);
    string_append_text(&filter, document_text(&all_filter), string_data(&all_filter)->length, string_wide);
    string_append_text(&filter, L"\0*.*\0", 5, string_wide);
    ++ofn.nMaxCustFilter;
    ofn.lpstrFilter = document_text(&filter);
    ofn.lpstrTitle = document_text(&title);
    ofn.lpstrFile = string_prepare(file_name, MAX_PATH, string_wide);
    ofn.nMaxFile = MAX_PATH;
    // nMaxCustFilter 只是 MFC 計數篩選組數用的欄位；沒有自訂篩選緩衝時必須歸零交給系統。
    ofn.nMaxCustFilter = 0;
    const BOOL accepted = doc_run_file_dialog(&ofn, open);
    string_release_buffer(file_name, -1, string_wide);
    MfcStringDestroy(&all_filter);
    MfcStringDestroy(&default_ext);
    MfcStringDestroy(&filter);
    MfcStringDestroy(&title);
    return accepted;
}

// 「新增」選擇文件類型：清單只列出有「新檔名稱」的範本；只有一種時直接選取。
typedef struct DocNewTypeState {
    MfcDocManager *manager;
    MfcDocTemplate *selected;
} DocNewTypeState;

static INT_PTR CALLBACK doc_new_type_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) {
    DocNewTypeState *state = (DocNewTypeState *)GetWindowLongPtrW(dialog, DWLP_USER);
    switch (message) {
    case WM_INITDIALOG: {
        state = (DocNewTypeState *)lparam;
        SetWindowLongPtrW(dialog, DWLP_USER, lparam);
        const HWND list = GetDlgItem(dialog, mfc_idc_type_list);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (MfcObjectListNode *node = state->manager->first_template; node;) {
            MfcDocTemplate *item = doc_next_template(&node);
            MfcString name;
            MfcStringInit(&name);
            if (item->vtable->get_doc_string(item, &name, doc_string_file_new_name) && !document_string_empty(&name)) {
                const LRESULT index = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)document_text(&name));
                if (index < 0) {
                    MfcStringDestroy(&name);
                    EndDialog(dialog, -1);
                    return FALSE;
                }
                SendMessageW(list, LB_SETITEMDATA, (WPARAM)index, (LPARAM)item);
            }
            MfcStringDestroy(&name);
        }
        const LRESULT count = SendMessageW(list, LB_GETCOUNT, 0, 0);
        if (count <= 0) {
            EndDialog(dialog, -1);
        } else if (count == 1) {
            state->selected = (MfcDocTemplate *)SendMessageW(list, LB_GETITEMDATA, 0, 0);
            EndDialog(dialog, IDOK);
        } else {
            SendMessageW(list, LB_SETCURSEL, 0, 0);
        }
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK || (LOWORD(wparam) == mfc_idc_type_list && HIWORD(wparam) == LBN_DBLCLK)) {
            const HWND list = GetDlgItem(dialog, mfc_idc_type_list);
            const LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
            state->selected = index == LB_ERR ? NULL : (MfcDocTemplate *)SendMessageW(list, LB_GETITEMDATA, (WPARAM)index, 0);
            EndDialog(dialog, IDOK);
            return TRUE;
        }
        if (LOWORD(wparam) == IDCANCEL) {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static HINSTANCE doc_own_module(void) {
    HMODULE module = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(void *)doc_new_type_proc, &module);
    return module;
}

static MfcDocTemplate *doc_choose_new_type(MfcDocManager *manager) {
    DocNewTypeState state = {manager, NULL};
    LPCWSTR name = MAKEINTRESOURCEW(mfc_idd_new_type);
    HINSTANCE module = AfxFindResourceHandle(name, (LPCWSTR)RT_DIALOG);
    if (!module || !FindResourceW(module, name, (LPCWSTR)RT_DIALOG))
        module = doc_own_module();
    const BOOL has_app = AfxGetModuleState()->application != NULL;
    if (has_app)
        MfcAppDoEnableModeless(FALSE);
    HWND top = NULL;
    const HWND owner = MfcWindowGetSafeOwnerHandle(NULL, &top);
    const INT_PTR result = DialogBoxParamW(module, name, owner, doc_new_type_proc, (LPARAM)&state);
    if (top && IsWindow(top))
        EnableWindow(top, TRUE);
    if (has_app)
        MfcAppDoEnableModeless(TRUE);
    return result == IDOK ? state.selected : NULL;
}

void __attribute__((thiscall)) MfcDocManagerOnFileNew(MfcDocManager *manager) {
    if (!manager->templates.count) {
        MfcAfxMessageBoxResource(mfc_idp_failed_to_create_doc, MB_OK, (UINT)-1);
        return;
    }
    MfcDocTemplate *item = manager->first_template->value;
    if (manager->templates.count > 1) {
        item = doc_choose_new_type(manager);
        if (!item)
            return;
    }
    item->vtable->open_document_file(item, NULL, TRUE);
}

void __attribute__((thiscall)) MfcDocManagerOnFileOpen(MfcDocManager *manager) {
    MfcString name;
    MfcStringInit(&name);
    if (manager->vtable->prompt_file_name(manager, &name, mfc_ids_open_file, OFN_HIDEREADONLY | OFN_FILEMUSTEXIST, TRUE,
                                          NULL)) {
        MfcWinApp *app = current_app();
        mfc_app_open_document_wide(app, document_text(&name));
    }
    MfcStringDestroy(&name);
}

MfcDocument *__attribute__((thiscall)) MfcDocManagerOpenDocumentFile(MfcDocManager *manager, const WCHAR *path) {
    return manager->vtable->open_with_mru(manager, path, TRUE);
}

MfcDocument *__attribute__((thiscall)) MfcDocManagerOpenDocumentFileMru(MfcDocManager *manager, const WCHAR *path,
                                                                       BOOL add_to_mru) {
    if (!path)
        AfxThrowInvalidArgException();
    WCHAR unquoted[MAX_PATH], full[MAX_PATH], link[MAX_PATH];
    wcsncpy_s(unquoted, ARRAYSIZE(unquoted), *path == L'"' ? path + 1 : path, _TRUNCATE);
    WCHAR *quote = wcsrchr(unquoted, L'"');
    if (quote)
        *quote = 0;
    if (!AfxFullPath(full, unquoted))
        return NULL;
    if (AfxResolveShortcut(doc_main_window(), full, link, ARRAYSIZE(link)))
        wcscpy_s(full, ARRAYSIZE(full), link);

    MfcDocTemplate *best = NULL;
    int best_match = doc_confidence_none;
    MfcDocument *open = NULL;
    for (MfcObjectListNode *node = manager->first_template; node;) {
        MfcDocTemplate *item = doc_next_template(&node);
        const int match = item->vtable->match_doc_type(item, full, &open);
        if (match > best_match) {
            best_match = match;
            best = item;
        }
        if (match == doc_confidence_already_open)
            break;
    }
    if (open) {
        void *position = open->vtable->first_view(open);
        if (position) {
            MfcView *view = open->vtable->next_view(open, &position);
            MfcFrameWindow *frame = MfcWindowGetParentFrame((MfcWindow *)view);
            if (frame) {
                doc_frame_table(frame)->activate_frame(frame, -1);
                if (MfcWindowFromHandle(GetParent(frame->window.handle))) {
                    MfcWinApp *app = current_app();
                    MfcFrameWindow *main = app ? (MfcFrameWindow *)app->thread.main_window : NULL;
                    if (main && main != frame)
                        doc_frame_table(main)->activate_frame(main, -1);
                }
            }
        }
        return open;
    }
    if (!best) {
        MfcAfxMessageBoxResource(mfc_idp_failed_to_open_doc, MB_OK, (UINT)-1);
        return NULL;
    }
    return best->vtable->open_document_file_mru(best, full, add_to_mru, TRUE);
}

// ---- 殼層檔案類型登錄 ----

static void doc_registry_path(MfcString *out, const WCHAR *type_id, const WCHAR *verb, const WCHAR *leaf) {
    string_empty(out, string_wide);
    MfcStringAppendPointerW(out, type_id);
    MfcStringAppendPointerW(out, verb);
    if (leaf) {
        MfcStringAppendPointerW(out, L"\\");
        MfcStringAppendPointerW(out, leaf);
    }
}

typedef struct DocShellStrings {
    MfcString type_id, type_name, temp, extension, open, print, print_to, icon;
} DocShellStrings;

static void doc_shell_strings_init(DocShellStrings *strings) {
    MfcString *all = (MfcString *)strings;
    for (unsigned at = 0; at < sizeof(*strings) / sizeof(MfcString); ++at)
        MfcStringInit(&all[at]);
}

static void doc_shell_strings_destroy(DocShellStrings *strings) {
    MfcString *all = (MfcString *)strings;
    for (unsigned at = 0; at < sizeof(*strings) / sizeof(MfcString); ++at)
        MfcStringDestroy(&all[at]);
}

static BOOL doc_get_string(const MfcDocTemplate *item, MfcString *out, int index) {
    return item->vtable->get_doc_string(item, out, index) && !document_string_empty(out);
}

// 讀取副檔名目前對應的類型；沒有對應、空白或已是本程式類型時回傳 TRUE（可登錄／可移除）。
static BOOL doc_extension_is_ours(DocShellStrings *strings) {
    LONG size = MAX_PATH * 2 * sizeof(WCHAR);
    WCHAR *buffer = string_prepare(&strings->temp, MAX_PATH * 2, string_wide);
    const LONG status = AfxRegQueryValue(HKEY_CLASSES_ROOT, document_text(&strings->extension), buffer, &size);
    string_release_buffer(&strings->temp, -1, string_wide);
    return status != ERROR_SUCCESS || document_string_empty(&strings->temp) ||
           wcscmp(document_text(&strings->temp), document_text(&strings->type_id)) == 0;
}

// 範本有 CLSID 時另外登錄預覽處理常式，並把文件類型登錄為 IDispatch 物件伺服器。
static void doc_register_server(const MfcDocTemplate *item, DocShellStrings *strings, BOOL unregister) {
    if (document_string_empty(&item->class_id))
        return;
    MfcString new_name, type_id, long_name, short_name;
    MfcStringInit(&new_name);
    MfcStringInit(&type_id);
    MfcStringInit(&long_name);
    MfcStringInit(&short_name);
    if (unregister) {
        AfxUnRegisterPreviewHandler(document_text(&item->class_id));
    } else {
        item->vtable->get_doc_string(item, &new_name, doc_string_file_new_name);
        AfxRegisterPreviewHandler(document_text(&item->class_id), document_text(&new_name),
                                  document_text(&strings->extension));
    }
    if (doc_get_string(item, &type_id, doc_string_type_id)) {
        if (!item->vtable->get_doc_string(item, &long_name, doc_string_type_name))
            string_assign(&long_name, &type_id, string_wide);
        if (!item->vtable->get_doc_string(item, &short_name, doc_string_file_new_name))
            string_assign(&short_name, &long_name, string_wide);
        if (unregister)
            AfxOleUnregisterServerClass(&item->clsid, document_text(&type_id), document_text(&short_name),
                                        document_text(&long_name), ole_app_type_dispatch_object, NULL, NULL);
        else
            AfxOleRegisterServerClass(&item->clsid, document_text(&type_id), document_text(&short_name),
                                      document_text(&long_name), ole_app_type_dispatch_object, NULL, NULL, 0, NULL,
                                      NULL);
    }
    MfcStringDestroy(&short_name);
    MfcStringDestroy(&long_name);
    MfcStringDestroy(&type_id);
    MfcStringDestroy(&new_name);
}

static BOOL doc_register_template(const MfcDocTemplate *item, const MfcString *module_path, int index, BOOL compat) {
    DocShellStrings strings;
    doc_shell_strings_init(&strings);
    string_assign(&strings.open, module_path, string_wide);
    string_assign(&strings.print, module_path, string_wide);
    string_assign(&strings.print_to, module_path, string_wide);
    string_assign(&strings.icon, module_path, string_wide);
    BOOL done = FALSE;
    if (compat) {
        typedef HICON (WINAPI *ExtractIconProc)(HINSTANCE, LPCWSTR, UINT);
        const ExtractIconProc extract = (ExtractIconProc)(void *)registry_shell_proc("ExtractIconW");
        const HICON icon = extract ? extract(AfxGetModuleState()->instance, document_text(module_path), (UINT)index) : NULL;
        WCHAR digits[16];
        const int length = swprintf_s(digits, ARRAYSIZE(digits), L",%d", icon ? index : 0);
        if (icon)
            DestroyIcon(icon);
        string_append_text(&strings.icon, digits, length > 0 ? length : 0, string_wide);
    }
    if (!doc_get_string(item, &strings.type_id, doc_string_type_id))
        goto finish;
    if (!item->vtable->get_doc_string(item, &strings.type_name, doc_string_type_name))
        string_assign(&strings.type_name, &strings.type_id, string_wide);
    const WCHAR *type_id = document_text(&strings.type_id);
    if (!registry_set_class_key(type_id, document_text(&strings.type_name), NULL))
        goto finish;
    MfcWinApp *app = current_app();
    if (app && app->windows7 && app->app_id && *app->app_id) {
        MfcString converted = {0};
        registry_set_class_key(type_id, mfc_app_text_to_wide(&converted, app->app_id), L"AppUserModelID");
        mfc_app_text_release(&converted);
    }
    if (compat) {
        doc_registry_path(&strings.temp, type_id, L"\\DefaultIcon", NULL);
        if (!registry_set_class_key(document_text(&strings.temp), document_text(&strings.icon), NULL))
            goto finish;
    }
    if (!doc_get_string(item, &strings.temp, doc_string_window_title)) {
        // 多重文件程式：透過 DDE 交給執行中的實例。
        doc_registry_path(&strings.temp, type_id, L"\\shell\\open", L"ddeexec");
        if (!registry_set_class_key(document_text(&strings.temp), L"[open(\"%1\")]", NULL))
            goto finish;
        if (compat) {
            doc_registry_path(&strings.temp, type_id, L"\\shell\\print", L"ddeexec");
            if (!registry_set_class_key(document_text(&strings.temp), L"[print(\"%1\")]", NULL))
                goto finish;
            doc_registry_path(&strings.temp, type_id, L"\\shell\\printto", L"ddeexec");
            if (!registry_set_class_key(document_text(&strings.temp), L"[printto(\"%1\",\"%2\",\"%3\",\"%4\")]", NULL))
                goto finish;
            MfcStringAppendPointerW(&strings.open, L" /dde");
            MfcStringAppendPointerW(&strings.print, L" /ddenoshow");
            MfcStringAppendPointerW(&strings.print_to, L" /ddenoshow");
        } else {
            MfcStringAppendPointerW(&strings.open, L" \"%1\"");
        }
    } else {
        MfcStringAppendPointerW(&strings.open, L" \"%1\"");
        if (compat) {
            MfcStringAppendPointerW(&strings.print, L" /p \"%1\"");
            MfcStringAppendPointerW(&strings.print_to, L" /pt \"%1\" \"%2\" \"%3\" \"%4\"");
        }
    }
    doc_registry_path(&strings.temp, type_id, L"\\shell\\open", L"command");
    if (!registry_set_class_key(document_text(&strings.temp), document_text(&strings.open), NULL))
        goto finish;
    if (compat) {
        doc_registry_path(&strings.temp, type_id, L"\\shell\\print", L"command");
        if (!registry_set_class_key(document_text(&strings.temp), document_text(&strings.print), NULL))
            goto finish;
        doc_registry_path(&strings.temp, type_id, L"\\shell\\printto", L"command");
        if (!registry_set_class_key(document_text(&strings.temp), document_text(&strings.print_to), NULL))
            goto finish;
    }
    item->vtable->get_doc_string(item, &strings.extension, doc_string_filter_ext);
    if (document_string_empty(&strings.extension))
        goto finish;
    if (doc_extension_is_ours(&strings)) {
        if (!registry_set_class_key(document_text(&strings.extension), type_id, NULL))
            goto finish;
        if (compat) {
            doc_registry_path(&strings.temp, document_text(&strings.extension), L"\\ShellNew", NULL);
            registry_set_class_key(document_text(&strings.temp), L"", L"NullFile");
        }
    }
    doc_register_server(item, &strings, FALSE);
    done = TRUE;
finish:
    doc_shell_strings_destroy(&strings);
    return done;
}

void __attribute__((thiscall)) MfcDocManagerRegisterShellFileTypes(MfcDocManager *manager, BOOL compat) {
    MfcString module_path;
    MfcStringInit(&module_path);
    AfxGetModuleShortFileName(AfxGetModuleState()->instance, &module_path);
    int index = 1;
    for (MfcObjectListNode *node = manager->first_template; node; ++index)
        doc_register_template(doc_next_template(&node), &module_path, index, compat);
    MfcStringDestroy(&module_path);
}

void __attribute__((thiscall)) MfcDocManagerUnregisterShellFileTypes(MfcDocManager *manager) {
    static const WCHAR *const verbs[] = {L"\\shell\\open", L"\\shell\\print", L"\\shell\\printto"};
    for (MfcObjectListNode *node = manager->first_template; node;) {
        MfcDocTemplate *item = doc_next_template(&node);
        DocShellStrings strings;
        doc_shell_strings_init(&strings);
        if (doc_get_string(item, &strings.type_id, doc_string_type_id)) {
            const WCHAR *type_id = document_text(&strings.type_id);
            doc_registry_path(&strings.temp, type_id, L"\\DefaultIcon", NULL);
            AfxDeleteRegKeyChain(document_text(&strings.temp));
            const BOOL dde = !doc_get_string(item, &strings.temp, doc_string_window_title);
            for (unsigned at = 0; dde && at < ARRAYSIZE(verbs); ++at) {
                doc_registry_path(&strings.temp, type_id, verbs[at], L"ddeexec");
                AfxDeleteRegKeyChain(document_text(&strings.temp));
            }
            for (unsigned at = 0; at < ARRAYSIZE(verbs); ++at) {
                doc_registry_path(&strings.temp, type_id, verbs[at], L"command");
                AfxDeleteRegKeyChain(document_text(&strings.temp));
            }
            item->vtable->get_doc_string(item, &strings.extension, doc_string_filter_ext);
            if (!document_string_empty(&strings.extension)) {
                if (doc_extension_is_ours(&strings)) {
                    doc_registry_path(&strings.temp, document_text(&strings.extension), L"\\ShellNew", NULL);
                    AfxDeleteRegKeyChain(document_text(&strings.temp));
                    AfxDeleteRegKeyChain(document_text(&strings.extension));
                }
                doc_register_server(item, &strings, TRUE);
            }
        }
        doc_shell_strings_destroy(&strings);
    }
}

const MfcRuntimeClass *__cdecl MfcClassCDocManager(void);

static const MfcDocManagerVtable doc_manager_vtable = {
    .runtime_class = (void *)MfcClassCDocManager, .destroy = (void *)doc_manager_destroy,
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},
    .add_template = MfcDocManagerAddDocTemplate, .first_template = MfcDocManagerFirstTemplate,
    .next_template = (void *)MfcObjectListNextValue, .register_shell_file_types = MfcDocManagerRegisterShellFileTypes,
    .open_with_mru = MfcDocManagerOpenDocumentFileMru, .open = MfcDocManagerOpenDocumentFile,
    .save_all = MfcDocManagerSaveAllModified, .close_all = MfcDocManagerCloseAllDocuments,
    .count_open = MfcDocManagerOpenDocumentCount, .best_template = MfcDocManagerGetBestTemplate,
    .prompt_file_name = MfcDocManagerDoPromptFileName, .on_dde = MfcDocManagerOnDdeCommand,
    .file_new = MfcDocManagerOnFileNew, .file_open = MfcDocManagerOnFileOpen,
};

// ---- CWinApp：文件範本、開檔對話方塊、登錄機碼 ----

void __attribute__((thiscall)) MfcAppAddDocTemplate(MfcWinApp *app, MfcDocTemplate *item) {
    if (!app->document_manager)
        app->document_manager = MfcDocManagerConstruct(mfc_allocate(sizeof(MfcDocManager)));
    MfcDocManager *manager = app->document_manager;
    manager->vtable->add_template(manager, item);
}

BOOL __attribute__((thiscall)) MfcAppDoPromptFileName(MfcWinApp *app, MfcString *name, UINT title, DWORD flags,
                                                     BOOL open, MfcDocTemplate *item) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
    return manager->vtable->prompt_file_name(manager, name, title, flags, open, item);
}

void __attribute__((thiscall)) MfcAppRegisterShellFileTypes(MfcWinApp *app, BOOL compat) {
    MfcDocManager *manager = app->document_manager;
    if (!manager)
        AfxThrowInvalidArgException();
    manager->vtable->register_shell_file_types(manager, compat);
}

void __attribute__((thiscall)) MfcAppUnregisterShellFileTypes(MfcWinApp *app) {
    if (!app->document_manager)
        AfxThrowInvalidArgException();
    MfcDocManagerUnregisterShellFileTypes(app->document_manager);
}

HKEY __attribute__((thiscall)) MfcAppGetAppRegistryKey(MfcWinApp *app, const MfcAtlTransactionManager *manager) {
    MfcString registry = {0}, profile = {0};
    const WCHAR *vendor = mfc_app_text_to_wide(&registry, app->registry_key);
    const WCHAR *name = mfc_app_text_to_wide(&profile, app->profile_name);
    HKEY software = NULL, company = NULL, key = NULL;
    const REGSAM rights = KEY_WRITE | KEY_READ;
    if (registry_manager_open(manager, HKEY_CURRENT_USER, L"software", 0, rights, &software) == ERROR_SUCCESS &&
        registry_manager_create(manager, software, vendor, REG_OPTION_NON_VOLATILE, rights, &company) == ERROR_SUCCESS)
        registry_manager_create(manager, company, name, REG_OPTION_NON_VOLATILE, rights, &key);
    mfc_app_text_release(&profile);
    mfc_app_text_release(&registry);
    if (software)
        RegCloseKey(software);
    if (company)
        RegCloseKey(company);
    return key;
}

HKEY __attribute__((thiscall)) MfcAppGetSectionKey(MfcWinApp *app, LPCWSTR section,
                                                  const MfcAtlTransactionManager *manager) {
    HKEY key = NULL;
    const HKEY app_key = MfcAppGetAppRegistryKey(app, manager);
    if (!app_key)
        return NULL;
    registry_manager_create(manager, app_key, section, REG_OPTION_NON_VOLATILE, KEY_WRITE | KEY_READ, &key);
    RegCloseKey(app_key);
    return key;
}
