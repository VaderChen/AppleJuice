// DHTML 事件接收器（x86 MFC 14 版面）：CDHtmlControlSink（ActiveX 控制項的預設來源介面）、CDHtmlElementEventSink
// （單一元素的事件連接點）、CDHtmlEventSink（文件事件依事件對應表分派）與 CHtmlView::GetHtmlDocument。
// 控制項事件由控制項的型別程式庫找出預設來源介面與函式描述，再經 oleaut32 的 DispCallFunc 以 stdcall 轉接呼叫
// 處理常式；元素事件取文件視窗目前的事件物件與來源元素，依 id、class 或標籤名稱比對對應表。
// 對應表、處理常式的 this 調整與錯誤碼依 MFC 14 的 ABI；指標為空時改回報錯誤，不讓客體程式在本 DLL 內故障。

// 本檔使用的 ICF 折疊預設成員（定義於 guest_mfc140u_defaults.inc）。
void MfcDefault_one_4(void);
void MfcDefault_const_24_80004001(void);

// 事件對應表項目（0x18 位元組）：+0x10／+0x14 是處理常式成員函式指標的位址與 this 調整量。
enum {
    dhtml_entry_by_id = 0,
    dhtml_entry_by_class = 1,
    dhtml_entry_by_tag = 2,
    dhtml_entry_element = 3,
    dhtml_entry_control = 4,
    dhtml_entry_end = 5,
};

typedef struct MfcDHtmlEventMapEntry {
    int type;
    DISPID dispid;
    const WCHAR *name;
    DWORD padding;
    void *function;
    INT_PTR adjust;
} MfcDHtmlEventMapEntry;
_Static_assert(sizeof(MfcDHtmlEventMapEntry) == 0x18, "DHtmlEventMapEntry");

// CDHtmlSinkHandler／CDHtmlEventSink 的虛擬表：前七格是 IDispatch，[7] GetDHtmlEventMap、[8] DHtmlEventHook、
// [9] GetDHtmlDocument（皆為 thiscall）。
typedef struct MfcDHtmlSinkHandler {
    const void *const *vtable;
} MfcDHtmlSinkHandler;

typedef const MfcDHtmlEventMapEntry *(MFC_THISCALL *MfcDHtmlGetEventMap)(MfcDHtmlSinkHandler *);
typedef BOOL(MFC_THISCALL *MfcDHtmlEventHook)(MfcDHtmlSinkHandler *, HRESULT *, DISPID, DISPPARAMS *, VARIANT *,
                                              EXCEPINFO *, UINT *);
typedef HRESULT(MFC_THISCALL *MfcDHtmlGetDocument)(MfcDHtmlSinkHandler *, IHTMLDocument2 **);
typedef HRESULT(MFC_THISCALL *MfcDHtmlElementHandler)(void *, IHTMLElement *);
typedef ULONG(WINAPI *MfcDHtmlAddRef)(MfcDHtmlSinkHandler *);

// ATL 的 _ATL_FUNC_INFO（預設最多八個參數型別）。
typedef struct MfcAtlFuncInfo {
    CALLCONV convention;
    VARTYPE returned;
    SHORT count;
    VARTYPE types[8];
} MfcAtlFuncInfo;
_Static_assert(sizeof(MfcAtlFuncInfo) == 0x18, "_ATL_FUNC_INFO");

typedef struct MfcDHtmlControlSink {
    const void *const *vtable;
    const WCHAR *control_id;
    DWORD cookie;
    IDispatch *control;
    IID iid;
    GUID library;
    WORD major;
    WORD minor;
    ITypeInfo *type_info;
    MfcDHtmlSinkHandler *handler;
    DWORD_PTR thunk_offset;
} MfcDHtmlControlSink;
_Static_assert(sizeof(MfcDHtmlControlSink) == 0x40, "CDHtmlControlSink");
_Static_assert(offsetof(MfcDHtmlControlSink, type_info) == 0x34, "CDHtmlControlSink::m_spTypeInfo");

typedef struct MfcDHtmlElementEventSink {
    const void *const *vtable;
    MfcDHtmlSinkHandler *handler;
    IUnknown *element;
    DWORD cookie;
} MfcDHtmlElementEventSink;
_Static_assert(sizeof(MfcDHtmlElementEventSink) == 0x10, "CDHtmlElementEventSink");

static const GUID dhtml_iid_html_element = {0x3050f1ff, 0x98b5, 0x11cf, {0xbb, 0x82, 0x00, 0xaa, 0x00, 0xbd, 0xce, 0x0b}};

static const MfcDHtmlEventMapEntry *dhtml_event_map(MfcDHtmlSinkHandler *handler) {
    return ((MfcDHtmlGetEventMap)handler->vtable[7])(handler);
}

static HRESULT dhtml_document(MfcDHtmlSinkHandler *handler, IHTMLDocument2 **document) {
    return ((MfcDHtmlGetDocument)handler->vtable[9])(handler, document);
}

// 對應表與控制項 id 都可能是空指標；空字串與空指標視為相同文字。
static BOOL dhtml_same_text(const WCHAR *left, const WCHAR *right) {
    return !wcscmp(left ? left : L"", right ? right : L"");
}

static void dhtml_release(IUnknown **object) {
    if (*object) {
        (*object)->lpVtbl->Release(*object);
        *object = NULL;
    }
}

// AtlAdvise／AtlUnadvise：由連接點容器找到指定介面的連接點後登錄或取消接收器。
static HRESULT dhtml_advise(IUnknown *source, IUnknown *sink, REFIID iid, DWORD *cookie) {
    if (!source)
        return E_INVALIDARG;
    IConnectionPointContainer *points = NULL;
    IConnectionPoint *point = NULL;
    HRESULT result = source->lpVtbl->QueryInterface(source, &IID_IConnectionPointContainer, (void **)&points);
    if (SUCCEEDED(result))
        result = points ? points->lpVtbl->FindConnectionPoint(points, iid, &point) : E_NOINTERFACE;
    if (SUCCEEDED(result))
        result = point ? point->lpVtbl->Advise(point, sink, cookie) : E_NOINTERFACE;
    dhtml_release((IUnknown **)&point);
    dhtml_release((IUnknown **)&points);
    return result;
}

static HRESULT dhtml_unadvise(IUnknown *source, REFIID iid, DWORD cookie) {
    if (!source)
        return E_INVALIDARG;
    IConnectionPointContainer *points = NULL;
    IConnectionPoint *point = NULL;
    HRESULT result = source->lpVtbl->QueryInterface(source, &IID_IConnectionPointContainer, (void **)&points);
    if (SUCCEEDED(result))
        result = points ? points->lpVtbl->FindConnectionPoint(points, iid, &point) : E_NOINTERFACE;
    if (SUCCEEDED(result))
        result = point ? point->lpVtbl->Unadvise(point, cookie) : E_NOINTERFACE;
    dhtml_release((IUnknown **)&point);
    dhtml_release((IUnknown **)&points);
    return result;
}

// 沒有 IProvideClassInfo2 時，以 IPersist 的類別識別碼在型別程式庫找 coclass，取第一個「預設＋來源」的實作介面。
static HRESULT dhtml_default_source(IUnknown *object, ITypeLib *library, IID *iid) {
    IPersist *persist = NULL;
    ITypeInfo *coclass = NULL;
    CLSID clsid;
    HRESULT result = object->lpVtbl->QueryInterface(object, &IID_IPersist, (void **)&persist);
    if (SUCCEEDED(result))
        result = persist ? persist->lpVtbl->GetClassID(persist, &clsid) : E_NOINTERFACE;
    if (SUCCEEDED(result))
        result = library->lpVtbl->GetTypeInfoOfGuid(library, &clsid, &coclass);
    if (SUCCEEDED(result) && coclass) {
        TYPEATTR *attributes = NULL;
        coclass->lpVtbl->GetTypeAttr(coclass, &attributes);
        if (attributes) {
            for (UINT index = 0; index < attributes->cImplTypes; ++index) {
                INT flags = 0;
                result = coclass->lpVtbl->GetImplTypeFlags(coclass, index, &flags);
                if (FAILED(result) || flags != (IMPLTYPEFLAG_FDEFAULT | IMPLTYPEFLAG_FSOURCE))
                    continue;
                HREFTYPE reference = 0;
                ITypeInfo *source = NULL;
                result = coclass->lpVtbl->GetRefTypeOfImplType(coclass, index, &reference);
                if (SUCCEEDED(result))
                    result = coclass->lpVtbl->GetRefTypeInfo(coclass, reference, &source);
                if (SUCCEEDED(result) && source) {
                    TYPEATTR *source_attributes = NULL;
                    source->lpVtbl->GetTypeAttr(source, &source_attributes);
                    if (source_attributes) {
                        *iid = source_attributes->guid;
                        source->lpVtbl->ReleaseTypeAttr(source, source_attributes);
                    }
                }
                dhtml_release((IUnknown **)&source);
                break;
            }
            coclass->lpVtbl->ReleaseTypeAttr(coclass, attributes);
        }
    }
    dhtml_release((IUnknown **)&coclass);
    dhtml_release((IUnknown **)&persist);
    return result;
}

// AtlGetObjectSourceInterface：物件所屬型別程式庫的識別碼、版本與預設來源（事件）介面。
static HRESULT dhtml_source_interface(IUnknown *object, GUID *library_id, IID *iid, WORD *major, WORD *minor) {
    if (!object)
        return E_INVALIDARG;
    if (!library_id || !iid || !major || !minor)
        return E_POINTER;
    *library_id = GUID_NULL;
    *iid = IID_NULL;
    *major = *minor = 0;
    IDispatch *dispatch = NULL;
    ITypeInfo *info = NULL;
    ITypeLib *library = NULL;
    HRESULT result = object->lpVtbl->QueryInterface(object, &IID_IDispatch, (void **)&dispatch);
    if (SUCCEEDED(result))
        result = dispatch ? dispatch->lpVtbl->GetTypeInfo(dispatch, 0, 0, &info) : E_NOINTERFACE;
    if (SUCCEEDED(result) && info) {
        UINT index = 0;
        result = info->lpVtbl->GetContainingTypeLib(info, &library, &index);
    }
    if (SUCCEEDED(result) && library) {
        TLIBATTR *attributes = NULL;
        result = library->lpVtbl->GetLibAttr(library, &attributes);
        if (SUCCEEDED(result) && attributes) {
            *library_id = attributes->guid;
            *major = attributes->wMajorVerNum;
            *minor = attributes->wMinorVerNum;
            library->lpVtbl->ReleaseTLibAttr(library, attributes);
            IProvideClassInfo2 *provider = NULL;
            result = object->lpVtbl->QueryInterface(object, &IID_IProvideClassInfo2, (void **)&provider);
            if (SUCCEEDED(result) && provider)
                result = provider->lpVtbl->GetGUID(provider, GUIDKIND_DEFAULT_SOURCE_DISP_IID, iid);
            else
                result = dhtml_default_source(object, library, iid);
            dhtml_release((IUnknown **)&provider);
        }
    }
    dhtml_release((IUnknown **)&library);
    dhtml_release((IUnknown **)&info);
    dhtml_release((IUnknown **)&dispatch);
    return result;
}

// AtlGetUserDefinedType：別名取其基礎型別（別名鏈遞迴展開）、列舉為 VT_I4，其餘維持 VT_USERDEFINED。
static VARTYPE dhtml_user_type(ITypeInfo *type, HREFTYPE reference) {
    if (!type)
        AfxThrowOleException(E_INVALIDARG);
    VARTYPE result = VT_USERDEFINED;
    ITypeInfo *target = NULL;
    if (SUCCEEDED(type->lpVtbl->GetRefTypeInfo(type, reference, &target)) && target) {
        TYPEATTR *attributes = NULL;
        if (SUCCEEDED(target->lpVtbl->GetTypeAttr(target, &attributes)) && attributes &&
            (attributes->typekind == TKIND_ALIAS || attributes->typekind == TKIND_ENUM)) {
            if (attributes->tdescAlias.vt == VT_USERDEFINED)
                result = dhtml_user_type(target, attributes->tdescAlias.hreftype);
            else
                result = attributes->typekind == TKIND_ENUM ? VT_I4 : attributes->tdescAlias.vt;
        }
        if (attributes)
            target->lpVtbl->ReleaseTypeAttr(target, attributes);
    }
    dhtml_release((IUnknown **)&target);
    return result;
}

// AtlGetFuncInfoFromId：依 DISPID 找函式描述，轉成 DispCallFunc 使用的參數型別、回傳型別與呼叫慣例。
static HRESULT dhtml_func_info(ITypeInfo *type, DISPID dispid, MfcAtlFuncInfo *info) {
    if (!type)
        return E_INVALIDARG;
    TYPEATTR *attributes = NULL;
    HRESULT result = type->lpVtbl->GetTypeAttr(type, &attributes);
    if (FAILED(result))
        return result;
    FUNCDESC *function = NULL;
    for (UINT index = 0; attributes && index < attributes->cFuncs; ++index) {
        result = type->lpVtbl->GetFuncDesc(type, index, &function);
        if (FAILED(result)) {
            type->lpVtbl->ReleaseTypeAttr(type, attributes);
            return result;
        }
        if (function && function->memid == dispid)
            break;
        if (function)
            type->lpVtbl->ReleaseFuncDesc(type, function);
        function = NULL;
    }
    if (attributes)
        type->lpVtbl->ReleaseTypeAttr(type, attributes);
    if (!function)
        return E_FAIL;
    if (function->cParams > (SHORT)ARRAYSIZE(info->types)) {
        type->lpVtbl->ReleaseFuncDesc(type, function);
        return E_FAIL;
    }
    for (SHORT index = 0; index < function->cParams; ++index) {
        const TYPEDESC *description = &function->lprgelemdescParam[index].tdesc;
        VARTYPE type_code = description->vt;
        if (type_code == VT_PTR)
            type_code = (VARTYPE)(description->lptdesc->vt | VT_BYREF);
        if (type_code == VT_SAFEARRAY)
            type_code = (VARTYPE)(description->lptdesc->vt | VT_ARRAY);
        if (type_code == VT_USERDEFINED)
            type_code = dhtml_user_type(type, description->hreftype);
        info->types[index] = type_code;
    }
    VARTYPE returned = function->elemdescFunc.tdesc.vt;
    if (returned == VT_INT)
        returned = VT_I4;
    else if (returned == VT_UINT)
        returned = VT_UI4;
    else if (returned == VT_VOID)
        returned = VT_EMPTY;
    else if (returned == VT_HRESULT)
        returned = VT_ERROR;
    info->returned = returned;
    info->convention = function->callconv;
    info->count = function->cParams;
    type->lpVtbl->ReleaseFuncDesc(type, function);
    return S_OK;
}

// CComStdCallThunk：DispCallFunc 把轉接物件當作第一個參數呼叫 vtable[0]；轉接常式換成處理常式的 this 後跳到成員函式。
__asm__(".text\n"
        ".globl _MfcDHtmlStdCallThunkHelper\n_MfcDHtmlStdCallThunkHelper:\n"
        "movl 4(%esp), %eax\nmovl 4(%eax), %edx\nmovl %edx, 4(%esp)\nmovl 8(%eax), %eax\njmp *%eax\n");
void MfcDHtmlStdCallThunkHelper(void);

typedef struct MfcDHtmlStdCallThunk {
    const void *const *vtable;
    void *self;
    void *function;
    INT_PTR adjust;
    const void *helper[1];
} MfcDHtmlStdCallThunk;

// ---- CDHtmlControlSink ----

void MFC_THISCALL MfcDHtmlControlSinkDestruct(MfcDHtmlControlSink *sink);

static MfcDHtmlControlSink *MFC_THISCALL dhtml_control_sink_delete(MfcDHtmlControlSink *sink, unsigned flags) {
    MfcDHtmlControlSinkDestruct(sink);
    if (flags & 1)
        MfcOperatorDelete(sink);
    return sink;
}

HRESULT WINAPI MfcDHtmlControlSinkQueryInterface(MfcDHtmlControlSink *sink, REFIID iid, void **object);
HRESULT WINAPI MfcDHtmlSinkGetTypeInfo(void *sink, UINT index, LCID locale, ITypeInfo **info);
HRESULT WINAPI MfcDHtmlControlSinkInvoke(MfcDHtmlControlSink *sink, DISPID dispid, REFIID iid, LCID locale, WORD flags,
                                         DISPPARAMS *parameters, VARIANT *result, EXCEPINFO *exception,
                                         UINT *argument_error);

// AddRef／Release 固定回傳 1：接收器的存續由擁有它的對話方塊管理。
static const void *const dhtml_control_sink_vtable[8] = {
    MfcDHtmlControlSinkQueryInterface, MfcDefault_one_4, MfcDefault_one_4, MfcOleServerItemXGetClientSite,
    MfcDHtmlSinkGetTypeInfo, MfcDefault_const_24_80004001, MfcDHtmlControlSinkInvoke, dhtml_control_sink_delete};

static void dhtml_assign_dispatch(IDispatch **slot, IDispatch *value) {
    if (value)
        value->lpVtbl->AddRef(value);
    IDispatch *previous = *slot;
    *slot = value;
    if (previous)
        previous->lpVtbl->Release(previous);
}

HRESULT MFC_THISCALL MfcDHtmlControlSinkConnectToControl(MfcDHtmlControlSink *sink, IUnknown *control) {
    dhtml_assign_dispatch(&sink->control, (IDispatch *)control);
    HRESULT result = dhtml_source_interface(control, &sink->library, &sink->iid, &sink->major, &sink->minor);
    if (FAILED(result))
        return result;
    ITypeLib *library = NULL;
    result = LoadRegTypeLib(&sink->library, sink->major, sink->minor, LOCALE_USER_DEFAULT, &library);
    if (SUCCEEDED(result) && library) {
        dhtml_release((IUnknown **)&sink->type_info);
        result = library->lpVtbl->GetTypeInfoOfGuid(library, &sink->iid, &sink->type_info);
    }
    if (SUCCEEDED(result))
        result = dhtml_advise(control, (IUnknown *)sink, &sink->iid, &sink->cookie);
    dhtml_release((IUnknown **)&library);
    return result;
}

MfcDHtmlControlSink *MFC_THISCALL MfcDHtmlControlSinkConstruct(MfcDHtmlControlSink *sink, IUnknown *control,
                                                               MfcDHtmlSinkHandler *handler, const WCHAR *control_id,
                                                               DWORD_PTR thunk_offset) {
    sink->vtable = dhtml_control_sink_vtable;
    sink->control = NULL;
    sink->type_info = NULL;
    sink->cookie = 0;
    sink->handler = handler;
    sink->control_id = control_id;
    sink->thunk_offset = thunk_offset;
    MfcDHtmlControlSinkConnectToControl(sink, control);
    return sink;
}

MfcDHtmlControlSink *MFC_THISCALL MfcDHtmlControlSinkConstructDefault(MfcDHtmlControlSink *sink) {
    sink->vtable = dhtml_control_sink_vtable;
    sink->control = NULL;
    sink->type_info = NULL;
    sink->cookie = 0;
    sink->handler = NULL;
    sink->thunk_offset = 0;
    memset(&sink->iid, 0, sizeof(sink->iid));
    return sink;
}

void MFC_THISCALL MfcDHtmlControlSinkDestruct(MfcDHtmlControlSink *sink) {
    sink->vtable = dhtml_control_sink_vtable;
    if (sink->cookie)
        dhtml_unadvise((IUnknown *)sink->control, &sink->iid, sink->cookie);
    dhtml_release((IUnknown **)&sink->type_info);
    dhtml_release((IUnknown **)&sink->control);
}

HRESULT WINAPI MfcDHtmlControlSinkQueryInterface(MfcDHtmlControlSink *sink, REFIID iid, void **object) {
    if (!object)
        return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IDispatch) && !IsEqualGUID(iid, &sink->iid))
        return E_NOINTERFACE;
    *object = sink;
    return S_OK;
}

// CDHtmlControlSink、CDHtmlElementEventSink 與 CDHtmlEventSink 共用：不提供型別資訊。
HRESULT WINAPI MfcDHtmlSinkGetTypeInfo(void *sink, UINT index, LCID locale, ITypeInfo **info) {
    (void)sink;
    (void)index;
    (void)locale;
    if (info)
        *info = NULL;
    return E_NOTIMPL;
}

VARTYPE MFC_THISCALL MfcDHtmlControlSinkGetUserDefinedType(MfcDHtmlControlSink *sink, ITypeInfo *type,
                                                           HREFTYPE reference) {
    (void)sink;
    return dhtml_user_type(type, reference);
}

HRESULT MFC_THISCALL MfcDHtmlControlSinkGetFuncInfoFromId(MfcDHtmlControlSink *sink, REFIID iid, DISPID dispid,
                                                          LCID locale, MfcAtlFuncInfo *info) {
    (void)iid;
    (void)locale;
    if (!sink->type_info)
        return E_FAIL;
    return dhtml_func_info(sink->type_info, dispid, info);
}

// 參數依型別描述由左到右排列（DISPPARAMS 內是反向），處理常式的 this 為擁有者位址減去轉接位移。
// MFC 14 對零參數的函式描述回報 E_OUTOFMEMORY 且不呼叫處理常式，這裡保持相同結果。
HRESULT MFC_THISCALL MfcDHtmlControlSinkInvokeFromFuncInfo(MfcDHtmlControlSink *sink, void *function, INT_PTR adjust,
                                                           MfcAtlFuncInfo *info, DISPPARAMS *parameters,
                                                           VARIANT *result) {
    const SHORT count = info->count;
    if (count < 0)
        return E_INVALIDARG;
    if (!count)
        return E_OUTOFMEMORY;
    if (!parameters || !parameters->rgvarg || parameters->cArgs < (UINT)count)
        return DISP_E_BADPARAMCOUNT;
    if (!sink->handler)
        return E_POINTER;
    VARIANTARG *local_arguments[8];
    VARIANTARG **arguments = count <= (SHORT)ARRAYSIZE(local_arguments)
                                 ? local_arguments
                                 : (VARIANTARG **)malloc(sizeof(VARIANTARG *) * (size_t)count);
    if (!arguments)
        return E_OUTOFMEMORY;
    for (SHORT index = 0; index < count; ++index)
        arguments[index] = &parameters->rgvarg[count - 1 - index];
    MfcDHtmlStdCallThunk thunk;
    thunk.helper[0] = (const void *)MfcDHtmlStdCallThunkHelper;
    thunk.vtable = thunk.helper;
    thunk.self = (char *)sink->handler - sink->thunk_offset;
    thunk.function = function;
    thunk.adjust = adjust;
    VARIANT scratch;
    VariantInit(&scratch);
    HRESULT status = DispCallFunc(&thunk, 0, info->convention, info->returned, (UINT)count, info->types, arguments,
                                  result ? result : &scratch);
    VariantClear(&scratch);
    if (arguments != local_arguments)
        free(arguments);
    return status;
}

HRESULT WINAPI MfcDHtmlControlSinkInvoke(MfcDHtmlControlSink *sink, DISPID dispid, REFIID iid, LCID locale, WORD flags,
                                         DISPPARAMS *parameters, VARIANT *result, EXCEPINFO *exception,
                                         UINT *argument_error) {
    (void)iid;
    (void)flags;
    (void)exception;
    (void)argument_error;
    const MfcDHtmlEventMapEntry *entry = sink->handler ? dhtml_event_map(sink->handler) : NULL;
    for (; entry && entry->type != dhtml_entry_end; ++entry)
        if (entry->type == dhtml_entry_control && entry->dispid == dispid &&
            dhtml_same_text(entry->name, sink->control_id))
            break;
    if (!entry || entry->type == dhtml_entry_end)
        return DISP_E_MEMBERNOTFOUND;
    MfcAtlFuncInfo info;
    if (FAILED(MfcDHtmlControlSinkGetFuncInfoFromId(sink, &sink->iid, dispid, locale, &info)))
        return S_OK;
    return MfcDHtmlControlSinkInvokeFromFuncInfo(sink, entry->function, entry->adjust, &info, parameters, result);
}

// ---- CDHtmlEventSink ----

static void dhtml_set_bool_result(VARIANT *result, HRESULT handled) {
    if (result) {
        V_VT(result) = VT_BOOL;
        V_BOOL(result) = handled == S_OK ? VARIANT_TRUE : VARIANT_FALSE;
    }
}

HRESULT WINAPI MfcDHtmlEventSinkHandlerQueryInterface(MfcDHtmlSinkHandler *handler, REFIID iid, void **object) {
    if (!object)
        return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(iid, &IID_IDispatch) && !IsEqualGUID(iid, &IID_IUnknown))
        return E_NOINTERFACE;
    *object = handler;
    ((MfcDHtmlAddRef)handler->vtable[1])(handler);
    return S_OK;
}

HRESULT MFC_THISCALL MfcDHtmlEventSinkConnectToConnectionPoint(MfcDHtmlSinkHandler *handler, IUnknown *source,
                                                               REFIID iid, DWORD *cookie) {
    return dhtml_advise(source, (IUnknown *)handler, iid, cookie);
}

void MFC_THISCALL MfcDHtmlEventSinkDisconnectFromConnectionPoint(MfcDHtmlSinkHandler *handler, IUnknown *source,
                                                                 REFIID iid, DWORD *cookie) {
    (void)handler;
    dhtml_unadvise(source, iid, cookie ? *cookie : 0);
}

// 由文件視窗目前的事件取得來源元素，依項目種類比對 id（區分大小寫）、class（區分大小寫）或標籤（不分大小寫）。
// 沒有來源元素時，DISPID 相同的 id 項目即視為命中。命中時 *element 保留來源元素的參考，否則釋放並清空。
int MFC_THISCALL MfcDHtmlEventSinkFindDHtmlEventEntry(MfcDHtmlSinkHandler *handler, const MfcDHtmlEventMapEntry *map,
                                                      DISPID dispid, IHTMLElement **element) {
    if (!element)
        return E_POINTER;
    *element = NULL;
    if (!map)
        return -1;
    int found = -1;
    IHTMLDocument2 *document = NULL;
    IHTMLWindow2 *window = NULL;
    IHTMLEventObj *event = NULL;
    BSTR id = NULL, class_name = NULL, tag = NULL;
    dhtml_document(handler, &document);
    if (document)
        document->lpVtbl->get_parentWindow(document, &window);
    if (window && SUCCEEDED(window->lpVtbl->get_event(window, &event)) && event) {
        event->lpVtbl->get_srcElement(event, element);
        IHTMLElement *source = *element;
        for (int index = 0; found < 0 && map[index].type != dhtml_entry_end; ++index) {
            const MfcDHtmlEventMapEntry *entry = &map[index];
            if (entry->dispid != dispid)
                continue;
            BOOL match = FALSE;
            if (entry->type == dhtml_entry_by_id) {
                if (!id && source)
                    source->lpVtbl->get_id(source, &id);
                match = !source || (id && entry->name && !wcscmp(id, entry->name));
            } else if (entry->type == dhtml_entry_by_class) {
                if (!class_name && source)
                    source->lpVtbl->get_className(source, &class_name);
                match = class_name && entry->name && !wcscmp(class_name, entry->name);
            } else if (entry->type == dhtml_entry_by_tag) {
                if (!tag && source)
                    source->lpVtbl->get_tagName(source, &tag);
                match = tag && entry->name && !_wcsicmp(tag, entry->name);
            }
            if (match)
                found = index;
        }
    }
    if (found < 0)
        dhtml_release((IUnknown **)element);
    SysFreeString(tag);
    SysFreeString(class_name);
    SysFreeString(id);
    dhtml_release((IUnknown **)&event);
    dhtml_release((IUnknown **)&window);
    dhtml_release((IUnknown **)&document);
    return found;
}

// 先給 DHtmlEventHook 攔截；未攔截時依對應表呼叫處理常式（this 加上成員指標的調整量），結果以 VT_BOOL 回報。
HRESULT WINAPI MfcDHtmlEventSinkInvoke(MfcDHtmlSinkHandler *handler, DISPID dispid, REFIID iid, LCID locale, WORD flags,
                                       DISPPARAMS *parameters, VARIANT *result, EXCEPINFO *exception,
                                       UINT *argument_error) {
    (void)iid;
    (void)locale;
    (void)flags;
    HRESULT status = S_OK;
    if (result)
        VariantInit(result);
    if (((MfcDHtmlEventHook)handler->vtable[8])(handler, &status, dispid, parameters, result, exception,
                                                 argument_error))
        return status;
    const MfcDHtmlEventMapEntry *map = dhtml_event_map(handler);
    IHTMLElement *element = NULL;
    const int index = MfcDHtmlEventSinkFindDHtmlEventEntry(handler, map, dispid, &element);
    if (index < 0)
        return DISP_E_MEMBERNOTFOUND;
    const MfcDHtmlEventMapEntry *entry = &map[index];
    status = ((MfcDHtmlElementHandler)entry->function)((char *)handler + entry->adjust, element);
    if (entry->type != dhtml_entry_control)
        dhtml_set_bool_result(result, status);
    dhtml_release((IUnknown **)&element);
    return status;
}

// ---- CDHtmlElementEventSink ----

HRESULT WINAPI MfcDHtmlElementEventSinkQueryInterface(MfcDHtmlElementEventSink *sink, REFIID iid, void **object);
HRESULT WINAPI MfcDHtmlElementEventSinkInvoke(MfcDHtmlElementEventSink *sink, DISPID dispid, REFIID iid, LCID locale,
                                              WORD flags, DISPPARAMS *parameters, VARIANT *result,
                                              EXCEPINFO *exception, UINT *argument_error);

static MfcDHtmlElementEventSink *MFC_THISCALL dhtml_element_sink_delete(MfcDHtmlElementEventSink *sink,
                                                                       unsigned flags) {
    dhtml_release(&sink->element);
    if (flags & 1)
        MfcOperatorDelete(sink);
    return sink;
}

static const void *const dhtml_element_sink_vtable[8] = {
    MfcDHtmlElementEventSinkQueryInterface, MfcDefault_one_4, MfcDefault_one_4, MfcOleServerItemXGetClientSite,
    MfcDHtmlSinkGetTypeInfo, MfcDefault_const_24_80004001, MfcDHtmlElementEventSinkInvoke, dhtml_element_sink_delete};

MfcDHtmlElementEventSink *MFC_THISCALL MfcDHtmlElementEventSinkConstruct(MfcDHtmlElementEventSink *sink,
                                                                         MfcDHtmlSinkHandler *handler,
                                                                         IDispatch *element) {
    sink->vtable = dhtml_element_sink_vtable;
    sink->element = NULL;
    sink->handler = handler;
    if (element)
        element->lpVtbl->QueryInterface(element, &IID_IUnknown, (void **)&sink->element);
    sink->cookie = 0;
    return sink;
}

HRESULT WINAPI MfcDHtmlElementEventSinkQueryInterface(MfcDHtmlElementEventSink *sink, REFIID iid, void **object) {
    if (!object)
        return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IDispatch))
        return E_NOINTERFACE;
    *object = sink;
    return S_OK;
}

HRESULT MFC_THISCALL MfcDHtmlElementEventSinkAdvise(MfcDHtmlElementEventSink *sink, IUnknown *source, REFIID iid) {
    return dhtml_advise(source, (IUnknown *)sink, iid, &sink->cookie);
}

// 只比對「元素」項目：接收器所連元素的 id 與項目名稱相同、DISPID 相同者，以文件事件的來源元素呼叫處理常式。
HRESULT WINAPI MfcDHtmlElementEventSinkInvoke(MfcDHtmlElementEventSink *sink, DISPID dispid, REFIID iid, LCID locale,
                                              WORD flags, DISPPARAMS *parameters, VARIANT *result,
                                              EXCEPINFO *exception, UINT *argument_error) {
    (void)iid;
    (void)locale;
    (void)flags;
    (void)parameters;
    (void)exception;
    (void)argument_error;
    HRESULT status = S_OK;
    IHTMLElement *element = NULL, *source = NULL;
    IHTMLDocument2 *document = NULL;
    IHTMLWindow2 *window = NULL;
    IHTMLEventObj *event = NULL;
    BSTR id = NULL;
    if (result)
        VariantInit(result);
    if (!sink->element || !sink->handler)
        return E_POINTER;
    status = sink->element->lpVtbl->QueryInterface(sink->element, &dhtml_iid_html_element, (void **)&element);
    if (element) {
        status = element->lpVtbl->get_id(element, &id);
        if (SUCCEEDED(status))
            status = dhtml_document(sink->handler, &document);
        if (SUCCEEDED(status))
            status = document ? document->lpVtbl->get_parentWindow(document, &window) : E_POINTER;
        if (SUCCEEDED(status))
            status = window ? window->lpVtbl->get_event(window, &event) : E_POINTER;
        if (SUCCEEDED(status))
            status = event ? event->lpVtbl->get_srcElement(event, &source) : E_POINTER;
        if (SUCCEEDED(status)) {
            const MfcDHtmlEventMapEntry *map = dhtml_event_map(sink->handler);
            const MfcDHtmlEventMapEntry *entry = map;
            for (; entry && entry->type != dhtml_entry_end; ++entry)
                if (entry->type == dhtml_entry_element && entry->dispid == dispid && entry->name &&
                    dhtml_same_text(entry->name, id))
                    break;
            if (!entry || entry->type == dhtml_entry_end) {
                status = DISP_E_MEMBERNOTFOUND;
            } else {
                const HRESULT handled =
                    ((MfcDHtmlElementHandler)entry->function)((char *)sink->handler + entry->adjust, source);
                dhtml_set_bool_result(result, handled);
                status = S_OK;
            }
        }
    }
    SysFreeString(id);
    dhtml_release((IUnknown **)&event);
    dhtml_release((IUnknown **)&source);
    dhtml_release((IUnknown **)&element);
    dhtml_release((IUnknown **)&document);
    dhtml_release((IUnknown **)&window);
    return status;
}

// ---- CHtmlView ----

// CHtmlView 的 m_pBrowserApp（IWebBrowser2*）位於 +0x150；文件取自瀏覽器控制項的 get_Document。
IDispatch *MFC_THISCALL MfcHtmlViewGetHtmlDocument(const void *view) {
    IWebBrowser2 *browser = *(IWebBrowser2 *const *)((const char *)view + 0x150);
    IDispatch *document = NULL;
    if (!browser || FAILED(browser->lpVtbl->get_Document(browser, &document)))
        return NULL;
    return document;
}
