// OLE 統一資料傳輸與拖放（x86 MFC 14 版面）：COleDataObject、COleDataSource、COleDropSource、COleDropTarget、
// CEnumArray／CEnumFormatEtc、COleMessageFilter、COleDialog／COleBusyDialog、COleControlLock，以及 AfxOleInit、
// AfxOleTerm 等 OLE 初始化流程。剪貼簿、拖放迴圈、訊息過濾器登錄與忙碌對話方塊都交給 ole32／oledlg 的宿主實作，
// 資料快取的格式比對、儲存媒體複製、捲動區判定與回覆碼決策在客體完成。

enum {
    ole_lock_object_factory_list = 0,
    ole_lock_drop_source = 3,
    ole_lock_drop_target = 4,
    ole_lock_control_list = 11,
    ole_scroll_idle = 0xffff,
    ole_cache_grow = 10,
    ole_format_grow = 10,
};

#define OLE_OWNER(type, part, field) ((type *)((BYTE *)(part) - offsetof(type, field)))

// 巢狀介面部件的 IUnknown 一律轉給外層 CCmdTarget（聚合時再轉給外部物件）。
#define OLE_PART_UNKNOWN(prefix, type, field)                                                                 \
    static HRESULT WINAPI prefix##_query(void *part, const GUID *id, void **out) {                           \
        return MfcCommandTargetExternalQuery((MfcCommandTarget *)(void *)OLE_OWNER(type, part, field), id, out); \
    }                                                                                                         \
    static ULONG WINAPI prefix##_add_ref(void *part) {                                                       \
        return MfcCommandTargetExternalAddRef((MfcCommandTarget *)(void *)OLE_OWNER(type, part, field));     \
    }                                                                                                         \
    static ULONG WINAPI prefix##_release(void *part) {                                                       \
        return MfcCommandTargetExternalRelease((MfcCommandTarget *)(void *)OLE_OWNER(type, part, field));    \
    }

// _AfxRelease：釋放介面並清空保存位置。
static void ole_release(void *slot) {
    IUnknown **pointer = slot;
    IUnknown *unknown = *pointer;
    if (unknown) {
        unknown->lpVtbl->Release(unknown);
        *pointer = NULL;
    }
}

// 例外轉成 SCODE 後刪除例外物件（CATCH_ALL 中呼叫 COleException::Process 的共用寫法）。
static HRESULT ole_exception_result(MfcException *exception) {
    const HRESULT result = MfcOleExceptionProcess(exception);
    MfcExceptionDelete(exception);
    return result;
}

// _AfxOleCopyTargetDevice：DVTARGETDEVICE 以 tdSize 整塊複製到 CoTaskMem。
static DVTARGETDEVICE *ole_copy_target_device(const DVTARGETDEVICE *device) {
    if (!device)
        return NULL;
    DVTARGETDEVICE *copy = CoTaskMemAlloc(device->tdSize);
    if (copy)
        memcpy(copy, device, device->tdSize);
    return copy;
}

// _AfxCopyGlobalMemory：目標為空時配置可共用的可移動區塊；既有目標必須容得下來源。
static HGLOBAL ole_copy_global_memory(HGLOBAL target, HGLOBAL source) {
    const SIZE_T size = GlobalSize(source);
    BOOL created = FALSE;
    if (!target) {
        target = GlobalAlloc(GMEM_SHARE | GMEM_MOVEABLE, size);
        if (!target)
            return NULL;
        created = TRUE;
    } else if (GlobalSize(target) < size) {
        return NULL;
    }
    void *from = GlobalLock(source);
    void *to = GlobalLock(target);
    if (from && to)
        memcpy(to, from, size);
    if (to)
        GlobalUnlock(target);
    if (from)
        GlobalUnlock(source);
    if (!from || !to) {
        if (created)
            GlobalFree(target);
        return NULL;
    }
    return target;
}

// _AfxCopyStgMedium：目標 tymed 為 TYMED_NULL 時先依來源建立同型目標（串流、儲存區與檔名直接共用或複製即完成），
// 再依來源型別把內容複製到目標既有的媒體上（IDataObject::GetDataHere 的路徑）。
static BOOL ole_copy_medium(CLIPFORMAT format, STGMEDIUM *target, const STGMEDIUM *source) {
    if (target->tymed == TYMED_NULL) {
        switch (source->tymed) {
        case TYMED_HGLOBAL:
        case TYMED_GDI:
        case TYMED_ENHMF:
            target->tymed = source->tymed;
            target->hGlobal = NULL;
            break;
        case TYMED_FILE: {
            target->tymed = TYMED_FILE;
            if (!source->lpszFileName)
                AfxThrowInvalidArgException();
            const SIZE_T bytes = ((SIZE_T)lstrlenW(source->lpszFileName) + 1) * sizeof(WCHAR);
            target->lpszFileName = CoTaskMemAlloc(bytes);
            if (!target->lpszFileName)
                return FALSE;
            memcpy(target->lpszFileName, source->lpszFileName, bytes);
            return TRUE;
        }
        case TYMED_ISTREAM:
            target->pstm = source->pstm;
            target->pstm->lpVtbl->AddRef(target->pstm);
            target->tymed = TYMED_ISTREAM;
            return TRUE;
        case TYMED_ISTORAGE:
            target->pstg = source->pstg;
            target->pstg->lpVtbl->AddRef(target->pstg);
            target->tymed = TYMED_ISTORAGE;
            return TRUE;
        case TYMED_MFPICT: {
            const HGLOBAL copy = ole_copy_global_memory(NULL, source->hMetaFilePict);
            if (!copy)
                return FALSE;
            METAFILEPICT *picture = GlobalLock(copy);
            BOOL copied = FALSE;
            if (picture) {
                picture->hMF = CopyMetaFileW(picture->hMF, NULL);
                copied = picture->hMF != NULL;
                GlobalUnlock(copy);
            }
            if (!copied) {
                GlobalFree(copy);
                return FALSE;
            }
            target->hMetaFilePict = copy;
            target->tymed = TYMED_MFPICT;
            return TRUE;
        }
        default:
            return FALSE;
        }
    }
    switch (source->tymed) {
    case TYMED_HGLOBAL: {
        const HGLOBAL copy = ole_copy_global_memory(target->hGlobal, source->hGlobal);
        if (!copy)
            return FALSE;
        target->hGlobal = copy;
        return TRUE;
    }
    case TYMED_FILE:
        return CopyFileW(source->lpszFileName, target->lpszFileName, FALSE);
    case TYMED_ISTREAM: {
        if (!target->pstm)
            return FALSE;
        STATSTG stat;
        if (source->pstm->lpVtbl->Stat(source->pstm, &stat, STATFLAG_NONAME) != S_OK)
            return FALSE;
        const LARGE_INTEGER start = {.QuadPart = 0};
        target->pstm->lpVtbl->Seek(target->pstm, start, STREAM_SEEK_SET, NULL);
        source->pstm->lpVtbl->Seek(source->pstm, start, STREAM_SEEK_SET, NULL);
        if (source->pstm->lpVtbl->CopyTo(source->pstm, target->pstm, stat.cbSize, NULL, NULL) != S_OK)
            return FALSE;
        target->pstm->lpVtbl->Seek(target->pstm, start, STREAM_SEEK_SET, NULL);
        source->pstm->lpVtbl->Seek(source->pstm, start, STREAM_SEEK_SET, NULL);
        return TRUE;
    }
    case TYMED_ISTORAGE:
        return target->pstg && source->pstg->lpVtbl->CopyTo(source->pstg, 0, NULL, NULL, target->pstg) == S_OK;
    case TYMED_GDI:
    case TYMED_ENHMF:
        if (target->hGlobal)
            return FALSE;
        target->hGlobal = OleDuplicateData(source->hGlobal, format, 0);
        return target->hGlobal != NULL;
    default:
        return FALSE;
    }
}

// _AfxFillFormatEtc：呼叫端未提供 FORMATETC 時以剪貼簿格式建立內容面向、任意索引與任意媒體的描述。
static FORMATETC *ole_fill_format(FORMATETC *format, CLIPFORMAT clip, FORMATETC *fill) {
    if (!format && clip) {
        *fill = (FORMATETC){clip, NULL, DVASPECT_CONTENT, -1, (DWORD)-1};
        format = fill;
    }
    return format;
}

// _AfxFilterDropEffect：建議效果不在允許集合時，複製與移動互為替代，再退為連結；連結不替代。
static DWORD ole_filter_drop_effect(DWORD effect, DWORD allowed) {
    if (effect & allowed)
        return effect;
    switch (effect) {
    case DROPEFFECT_COPY:
        return allowed & DROPEFFECT_MOVE ? DROPEFFECT_MOVE : allowed & DROPEFFECT_LINK ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    case DROPEFFECT_MOVE:
        return allowed & DROPEFFECT_COPY ? DROPEFFECT_COPY : allowed & DROPEFFECT_LINK ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    default:
        return DROPEFFECT_NONE;
    }
}

#define OLE_COMMAND_TARGET_VTABLE(delete_function, map_function)                                            \
    .runtime_class = (void *)MfcClassCCmdTarget, .destroy = (void *)(delete_function),                      \
    .object_slots = {(void *)MfcDefault_ret_4, (void *)MfcDefault_ret_0, (void *)MfcDefault_ret_4},          \
    .on_final_release = (MfcFinalRelease)MfcCommandTargetOnFinalRelease, MFC_COMMAND_TARGET_DEFAULT_COM_METHODS, \
    .interface_map = (map_function), .message_map = MfcCommandTargetMessageMap

// ---- CEnumArray／CEnumFormatEtc ----

typedef struct MfcEnumArray MfcEnumArray;

typedef struct MfcEnumArrayVtable {
    MfcCommandTargetVtable target;
    BOOL (MFC_THISCALL *on_next)(MfcEnumArray *, void *);
    BOOL (MFC_THISCALL *on_skip)(MfcEnumArray *);
    void (MFC_THISCALL *on_reset)(MfcEnumArray *);
    MfcEnumArray *(MFC_THISCALL *on_clone)(MfcEnumArray *);
} MfcEnumArrayVtable;

struct MfcEnumArray {
    MfcCommandTarget target;
    UINT element_size;
    MfcEnumArray *cloned_from;
    BYTE *elements;
    UINT position;
    UINT count;
    BOOL need_free;
    const void *enum_void;
};

typedef struct MfcEnumFormatEtc {
    MfcEnumArray base;
    UINT capacity;
} MfcEnumFormatEtc;

_Static_assert(sizeof(MfcCommandTargetVtable) == 22 * 4 && sizeof(MfcEnumArrayVtable) == 26 * 4, "CEnumArray vtable");
_Static_assert(sizeof(MfcEnumArray) == 60 && offsetof(MfcEnumArray, element_size) == 0x20 &&
               offsetof(MfcEnumArray, cloned_from) == 0x24 && offsetof(MfcEnumArray, position) == 0x2c &&
               offsetof(MfcEnumArray, need_free) == 0x34 && offsetof(MfcEnumArray, enum_void) == 0x38 &&
               sizeof(MfcEnumFormatEtc) == 64,
               "x86 CEnumArray／CEnumFormatEtc");

static const MfcEnumArrayVtable enum_array_vtable, enum_format_vtable;
static const void *const enum_void_part_vtable[7];

static const MfcEnumArrayVtable *enum_methods(const MfcEnumArray *array) {
    return (const MfcEnumArrayVtable *)array->target.vtable;
}

MfcEnumArray *MFC_THISCALL MfcEnumArrayConstruct(MfcEnumArray *array, UINT element_size, const void *elements,
                                                 UINT count, BOOL need_free) {
    MfcCommandTargetInit(&array->target);
    array->target.vtable = &enum_array_vtable.target;
    array->enum_void = enum_void_part_vtable;
    array->element_size = element_size;
    array->cloned_from = NULL;
    array->elements = (BYTE *)elements;
    array->position = 0;
    array->count = count;
    array->need_free = need_free;
    return array;
}

// 複製品只持有來源的參考，不擁有元素陣列；來源自己配置的陣列才由它釋放。
void MFC_THISCALL MfcEnumArrayDestruct(MfcEnumArray *array) {
    array->target.vtable = &enum_array_vtable.target;
    if (array->cloned_from)
        MfcCommandTargetInternalRelease(&array->cloned_from->target);
    if (array->need_free)
        MfcOperatorDelete(array->elements);
    MfcCommandTargetDestroy(&array->target);
}

static void *MFC_THISCALL enum_array_delete(MfcEnumArray *array, UINT flags) {
    return object_delete(array, flags, (MfcObjectDestructor)MfcEnumArrayDestruct, sizeof(MfcEnumArray));
}

BOOL MFC_THISCALL MfcEnumArrayOnNext(MfcEnumArray *array, void *out) {
    if (array->position >= array->count)
        return FALSE;
    memcpy(out, array->elements + (SIZE_T)array->position * array->element_size, array->element_size);
    ++array->position;
    return TRUE;
}

BOOL MFC_THISCALL MfcEnumArrayOnSkip(MfcEnumArray *array) {
    if (array->position >= array->count)
        return FALSE;
    return ++array->position < array->count;
}

void MFC_THISCALL MfcEnumArrayOnReset(MfcEnumArray *array) { array->position = 0; }

MfcEnumArray *MFC_THISCALL MfcEnumArrayOnClone(MfcEnumArray *array) {
    MfcEnumArray *clone = MfcEnumArrayConstruct(mfc_allocate(sizeof(MfcEnumArray)), array->element_size,
                                                array->elements, array->count, FALSE);
    clone->position = array->position;
    return clone;
}

MfcEnumFormatEtc *MFC_THISCALL MfcEnumFormatEtcConstruct(MfcEnumFormatEtc *formats) {
    MfcEnumArrayConstruct(&formats->base, sizeof(FORMATETC), NULL, 0, TRUE);
    formats->base.target.vtable = &enum_format_vtable.target;
    formats->capacity = 0;
    return formats;
}

// 原始列舉器擁有各項目的 DVTARGETDEVICE；複製品共用陣列，不重複釋放。
void MFC_THISCALL MfcEnumFormatEtcDestruct(MfcEnumFormatEtc *formats) {
    formats->base.target.vtable = &enum_format_vtable.target;
    if (!formats->base.cloned_from) {
        FORMATETC *items = (FORMATETC *)(void *)formats->base.elements;
        for (UINT index = 0; index < formats->base.count; ++index)
            CoTaskMemFree(items[index].ptd);
    }
    MfcEnumArrayDestruct(&formats->base);
}

static void *MFC_THISCALL enum_format_delete(MfcEnumFormatEtc *formats, UINT flags) {
    return object_delete(formats, flags, (MfcObjectDestructor)MfcEnumFormatEtcDestruct, sizeof(MfcEnumFormatEtc));
}

void MFC_THISCALL MfcEnumFormatEtcAddFormat(MfcEnumFormatEtc *formats, const FORMATETC *format) {
    if (formats->base.count == formats->capacity) {
        const UINT capacity = formats->capacity + ole_format_grow;
        if (capacity < formats->capacity || capacity > UINT_MAX / sizeof(FORMATETC))
            AfxThrowMemoryException();
        FORMATETC *grown = mfc_allocate((SIZE_T)capacity * sizeof(FORMATETC));
        if (formats->base.count)
            memcpy(grown, formats->base.elements, (SIZE_T)formats->base.count * sizeof(FORMATETC));
        MfcOperatorDelete(formats->base.elements);
        formats->base.elements = (BYTE *)grown;
        formats->capacity = capacity;
    }
    ((FORMATETC *)(void *)formats->base.elements)[formats->base.count++] = *format;
}

// 取出的 FORMATETC 交給呼叫端，目標裝置另外複製一份（呼叫端以 CoTaskMemFree 釋放）。
BOOL MFC_THISCALL MfcEnumFormatEtcOnNext(MfcEnumArray *array, void *out) {
    if (!MfcEnumArrayOnNext(array, out))
        return FALSE;
    FORMATETC *format = out;
    if (format->ptd) {
        format->ptd = ole_copy_target_device(format->ptd);
        if (!format->ptd)
            AfxThrowMemoryException();
    }
    return TRUE;
}

// 格式列舉器的 Clone 仍要是 CEnumFormatEtc，才能在取出時複製目標裝置、並保有 IEnumFORMATETC 的介面對應。
static MfcEnumArray *MFC_THISCALL enum_format_clone(MfcEnumArray *array) {
    MfcEnumFormatEtc *clone = MfcEnumFormatEtcConstruct(mfc_allocate(sizeof(MfcEnumFormatEtc)));
    clone->base.elements = array->elements;
    clone->base.count = clone->capacity = array->count;
    clone->base.position = array->position;
    clone->base.need_free = FALSE;
    return &clone->base;
}

const MfcInterfaceMap *WINAPI MfcEnumFormatEtcThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{&IID_IEnumFORMATETC, offsetof(MfcEnumArray, enum_void)},
                                                   {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL enum_format_interface_map(const void *object) {
    (void)object;
    return MfcEnumFormatEtcThisInterfaceMap();
}

// IEnumXXXX 共用部件（XEnumVOID）：依元素大小逐筆前進，例外一律回報 E_UNEXPECTED。
static MfcEnumArray *enum_enter(void *part, MfcStateScope *scope) {
    MfcEnumArray *array = OLE_OWNER(MfcEnumArray, part, enum_void);
    MfcMaintainState(scope, array->target.module);
    return array;
}

OLE_PART_UNKNOWN(enum_void_part, MfcEnumArray, enum_void)

typedef struct EnumStep {
    MfcEnumArray *array;
    ULONG remaining;
    BYTE *out;
    MfcEnumArray *clone;
} EnumStep;

static void enum_next_guarded(void *context) {
    EnumStep *step = context;
    while (step->remaining && enum_methods(step->array)->on_next(step->array, step->out)) {
        step->out += step->array->element_size;
        --step->remaining;
    }
}

static void enum_skip_guarded(void *context) {
    EnumStep *step = context;
    while (step->remaining && enum_methods(step->array)->on_skip(step->array))
        --step->remaining;
}

static void enum_clone_guarded(void *context) {
    EnumStep *step = context;
    step->clone = enum_methods(step->array)->on_clone(step->array);
}

HRESULT WINAPI MfcEnumArrayXEnumVOIDNext(void *part, ULONG wanted, void *out, ULONG *fetched) {
    MfcStateScope scope;
    MfcEnumArray *array = enum_enter(part, &scope);
    HRESULT result = E_INVALIDARG;
    if (fetched)
        *fetched = 0;
    if (out || !wanted) {
        EnumStep step = {array, wanted, out, NULL};
        MfcException *exception = mfc_call_guarded(enum_next_guarded, &step, NULL);
        if (exception) {
            MfcExceptionDelete(exception);
            result = E_UNEXPECTED;
        } else {
            if (fetched)
                *fetched = wanted - step.remaining;
            result = step.remaining ? S_FALSE : S_OK;
        }
    }
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcEnumArrayXEnumVOIDSkip(void *part, ULONG count) {
    MfcStateScope scope;
    MfcEnumArray *array = enum_enter(part, &scope);
    EnumStep step = {array, count, NULL, NULL};
    MfcException *exception = mfc_call_guarded(enum_skip_guarded, &step, NULL);
    HRESULT result = step.remaining ? S_FALSE : S_OK;
    if (exception) {
        MfcExceptionDelete(exception);
        result = E_UNEXPECTED;
    }
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcEnumArrayXEnumVOIDReset(void *part) {
    MfcStateScope scope;
    MfcEnumArray *array = enum_enter(part, &scope);
    enum_methods(array)->on_reset(array);
    MfcRestoreState(&scope);
    return S_OK;
}

// 複製品記住最初的來源並鎖住它（InternalAddRef），共用的元素陣列因此在複製品存活期間有效。
HRESULT WINAPI MfcEnumArrayXEnumVOIDClone(void *part, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    MfcStateScope scope;
    MfcEnumArray *array = enum_enter(part, &scope);
    EnumStep step = {array, 0, NULL, NULL};
    MfcException *exception = mfc_call_guarded(enum_clone_guarded, &step, NULL);
    HRESULT result = E_UNEXPECTED;
    if (exception) {
        MfcExceptionDelete(exception);
    } else if (step.clone) {
        MfcEnumArray *source = array->cloned_from ? array->cloned_from : array;
        step.clone->cloned_from = source;
        InterlockedIncrement(&source->target.refs);
        *out = &step.clone->enum_void;
        result = S_OK;
    }
    MfcRestoreState(&scope);
    return result;
}

static const void *const enum_void_part_vtable[7] = {
    enum_void_part_query, enum_void_part_add_ref, enum_void_part_release, MfcEnumArrayXEnumVOIDNext,
    MfcEnumArrayXEnumVOIDSkip,       MfcEnumArrayXEnumVOIDReset,        MfcEnumArrayXEnumVOIDClone};

static const MfcEnumArrayVtable enum_array_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(enum_array_delete, MfcCommandTargetInterfaceMap)},
    .on_next = MfcEnumArrayOnNext, .on_skip = MfcEnumArrayOnSkip, .on_reset = MfcEnumArrayOnReset,
    .on_clone = MfcEnumArrayOnClone,
};

static const MfcEnumArrayVtable enum_format_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(enum_format_delete, enum_format_interface_map)},
    .on_next = MfcEnumFormatEtcOnNext, .on_skip = MfcEnumArrayOnSkip, .on_reset = MfcEnumArrayOnReset,
    .on_clone = enum_format_clone,
};

// ---- COleDataObject ----

typedef struct MfcOleDataObject {
    IDataObject *object;
    IEnumFORMATETC *formats;
    BOOL clipboard;
    BOOL auto_release;
} MfcOleDataObject;

_Static_assert(sizeof(MfcOleDataObject) == 16, "x86 COleDataObject");

MfcOleDataObject *MFC_THISCALL MfcOleDataObjectConstruct(MfcOleDataObject *data) {
    data->object = NULL;
    data->formats = NULL;
    data->clipboard = FALSE;
    data->auto_release = TRUE;
    return data;
}

void MFC_THISCALL MfcOleDataObjectRelease(MfcOleDataObject *data) {
    ole_release(&data->formats);
    if (data->object) {
        if (data->auto_release)
            data->object->lpVtbl->Release(data->object);
        data->object = NULL;
    }
    data->clipboard = FALSE;
}

void MFC_THISCALL MfcOleDataObjectAttach(MfcOleDataObject *data, IDataObject *object, BOOL auto_release) {
    MfcOleDataObjectRelease(data);
    data->object = object;
    data->auto_release = auto_release;
}

// 只記下「取剪貼簿」；真正的 OleGetClipboard 延到第一次需要資料物件時才做。
BOOL MFC_THISCALL MfcOleDataObjectAttachClipboard(MfcOleDataObject *data) {
    data->clipboard = TRUE;
    return TRUE;
}

void MFC_THISCALL MfcOleDataObjectEnsureClipboardObject(MfcOleDataObject *data) {
    if (!data->clipboard || data->object)
        return;
    IDataObject *object = NULL;
    if (OleGetClipboard(&object) == S_OK)
        MfcOleDataObjectAttach(data, object, TRUE);
}

IDataObject *MFC_THISCALL MfcOleDataObjectDetach(MfcOleDataObject *data) {
    MfcOleDataObjectEnsureClipboardObject(data);
    IDataObject *object = data->object;
    data->object = NULL;
    data->clipboard = FALSE;
    return object;
}

IDataObject *MFC_THISCALL MfcOleDataObjectGetIDataObject(MfcOleDataObject *data, BOOL add_ref) {
    MfcOleDataObjectEnsureClipboardObject(data);
    if (add_ref && data->object)
        data->object->lpVtbl->AddRef(data->object);
    return data->object;
}

void MFC_THISCALL MfcOleDataObjectBeginEnumFormats(MfcOleDataObject *data) {
    MfcOleDataObjectEnsureClipboardObject(data);
    ole_release(&data->formats);
    if (data->object && data->object->lpVtbl->EnumFormatEtc(data->object, DATADIR_GET, &data->formats) != S_OK)
        data->formats = NULL;
}

BOOL MFC_THISCALL MfcOleDataObjectGetNextFormat(MfcOleDataObject *data, FORMATETC *format) {
    if (!data->formats)
        return FALSE;
    if (data->formats->lpVtbl->Next(data->formats, 1, format, NULL) != S_OK) {
        ole_release(&data->formats);
        return FALSE;
    }
    return TRUE;
}

BOOL MFC_THISCALL MfcOleDataObjectGetData(MfcOleDataObject *data, CLIPFORMAT clip, STGMEDIUM *medium,
                                         FORMATETC *format) {
    MfcOleDataObjectEnsureClipboardObject(data);
    if (!data->object || (!clip && !format))
        return FALSE;
    FORMATETC local;
    format = ole_fill_format(format, clip, &local);
    return SUCCEEDED(data->object->lpVtbl->GetData(data->object, format, medium));
}

// 只接受 HGLOBAL 或中繼檔圖片；帶 pUnkForRelease 的媒體先複製成呼叫端可自行釋放的區塊。
HGLOBAL MFC_THISCALL MfcOleDataObjectGetGlobalData(MfcOleDataObject *data, CLIPFORMAT clip, FORMATETC *format) {
    MfcOleDataObjectEnsureClipboardObject(data);
    if (!data->object || (!clip && !format))
        return NULL;
    FORMATETC local;
    if (!format) {
        format = ole_fill_format(NULL, clip, &local);
        local.tymed = TYMED_HGLOBAL | TYMED_MFPICT;
    }
    STGMEDIUM medium = {.tymed = TYMED_NULL};
    if (FAILED(data->object->lpVtbl->GetData(data->object, format, &medium)))
        return NULL;
    if (medium.tymed != TYMED_HGLOBAL && medium.tymed != TYMED_MFPICT) {
        ReleaseStgMedium(&medium);
        return NULL;
    }
    if (!medium.pUnkForRelease)
        return medium.hGlobal;
    STGMEDIUM copy = {.tymed = TYMED_NULL};
    const BOOL copied = ole_copy_medium(format->cfFormat, &copy, &medium);
    ReleaseStgMedium(&medium);
    return copied ? copy.hGlobal : NULL;
}

typedef struct DataFileCall {
    STGMEDIUM *medium;
    MfcFile *file;
} DataFileCall;

static void data_file_guarded(void *context) {
    DataFileCall *call = context;
    STGMEDIUM *medium = call->medium;
    switch (medium->tymed) {
    case TYMED_HGLOBAL:
    case TYMED_MFPICT: {
        MfcSharedFile *shared = mfc_allocate(sizeof(MfcSharedFile));
        MfcSharedFileConstruct(shared, GMEM_MOVEABLE, 0x1000);
        call->file = &shared->base.base;
        MfcSharedFileSetHandle(shared, medium->hGlobal, TRUE);
        break;
    }
    case TYMED_FILE: {
        MfcFile *file = MfcFileConstruct(mfc_allocate(sizeof(MfcFile)));
        call->file = file;
        // 以讀寫、獨占方式開啟資料來源交付的檔名；開檔失敗就沒有檔案物件可回傳。
        if (!file->vtable->open(file, medium->lpszFileName, 0x12, NULL)) {
            call->file = NULL;
            delete_cobject(file);
        }
        CoTaskMemFree(medium->lpszFileName);
        medium->lpszFileName = NULL;
        break;
    }
    case TYMED_ISTREAM: {
        MfcOleStreamFile *stream = mfc_allocate(sizeof(MfcOleStreamFile));
        MfcOleStreamFileConstruct(stream, medium->pstm);
        call->file = &stream->base;
        break;
    }
    }
}

// 依媒體型別包成 CSharedFile、CFile 或 COleStreamFile，媒體所有權轉給檔案物件。
MfcFile *MFC_THISCALL MfcOleDataObjectGetFileData(MfcOleDataObject *data, CLIPFORMAT clip, FORMATETC *format) {
    MfcOleDataObjectEnsureClipboardObject(data);
    if (!data->object || (!clip && !format))
        return NULL;
    FORMATETC local;
    if (!format) {
        format = ole_fill_format(NULL, clip, &local);
        local.tymed = TYMED_HGLOBAL | TYMED_FILE | TYMED_ISTREAM | TYMED_MFPICT;
    }
    STGMEDIUM medium = {.tymed = TYMED_NULL};
    if (FAILED(data->object->lpVtbl->GetData(data->object, format, &medium)))
        return NULL;
    if (medium.pUnkForRelease) {
        STGMEDIUM copy = {.tymed = TYMED_NULL};
        if (!ole_copy_medium(format->cfFormat, &copy, &medium)) {
            ReleaseStgMedium(&medium);
            return NULL;
        }
        ReleaseStgMedium(&medium);
        medium = copy;
    }
    if (medium.tymed != TYMED_HGLOBAL && medium.tymed != TYMED_FILE && medium.tymed != TYMED_ISTREAM &&
        medium.tymed != TYMED_MFPICT) {
        ReleaseStgMedium(&medium);
        return NULL;
    }
    DataFileCall call = {&medium, NULL};
    MfcException *exception = mfc_call_guarded(data_file_guarded, &call, NULL);
    if (exception) {
        delete_cobject(call.file);
        MfcExceptionDelete(exception);
        return NULL;
    }
    return call.file;
}

// 附加剪貼簿時直接查詢系統剪貼簿格式，不必先取得 IDataObject。
BOOL MFC_THISCALL MfcOleDataObjectIsDataAvailable(MfcOleDataObject *data, CLIPFORMAT clip, FORMATETC *format) {
    if (data->clipboard)
        return IsClipboardFormatAvailable(clip);
    if (!data->object || (!clip && !format))
        return FALSE;
    FORMATETC local;
    format = ole_fill_format(format, clip, &local);
    return data->object->lpVtbl->QueryGetData(data->object, format) == S_OK;
}

// ---- COleDropSource ----

typedef struct MfcOleDropSource MfcOleDropSource;

typedef struct MfcOleDropSourceVtable {
    MfcCommandTargetVtable target;
    HRESULT (MFC_THISCALL *query_continue_drag)(MfcOleDropSource *, BOOL, DWORD);
    HRESULT (MFC_THISCALL *give_feedback)(MfcOleDropSource *, DWORD);
    BOOL (MFC_THISCALL *on_begin_drag)(MfcOleDropSource *, MfcWindow *);
} MfcOleDropSourceVtable;

struct MfcOleDropSource {
    MfcCommandTarget target;
    const void *drop_source;
    RECT start_drag;
    BOOL drag_started;
    DWORD button_cancel;
    DWORD button_drop;
};

_Static_assert(sizeof(MfcOleDropSource) == 64 && offsetof(MfcOleDropSource, drop_source) == 0x20 &&
               offsetof(MfcOleDropSource, start_drag) == 0x24 && offsetof(MfcOleDropSource, drag_started) == 0x34 &&
               offsetof(MfcOleDropSource, button_cancel) == 0x38 && offsetof(MfcOleDropSource, button_drop) == 0x3c,
               "x86 COleDropSource");

// COleDropSource::nDragMinDist／nDragDelay：第一次建構時由 WIN.INI [windows] 讀入，之後由應用程式自行調整。
UINT MfcOleDropSourceDragMinDist;
UINT MfcOleDropSourceDragDelay;
static BOOL drop_source_metrics_loaded;

static const MfcOleDropSourceVtable ole_drop_source_vtable;
static const void *const drop_source_part_vtable[5];

static const MfcOleDropSourceVtable *drop_source_methods(const MfcOleDropSource *drop) {
    return (const MfcOleDropSourceVtable *)drop->target.vtable;
}

MfcOleDropSource *MFC_THISCALL MfcOleDropSourceConstruct(MfcOleDropSource *drop) {
    MfcCommandTargetInit(&drop->target);
    drop->target.vtable = &ole_drop_source_vtable.target;
    drop->drop_source = drop_source_part_vtable;
    SetRectEmpty(&drop->start_drag);
    drop->drag_started = FALSE;
    drop->button_cancel = drop->button_drop = 0;
    AfxLockGlobals(ole_lock_drop_source);
    if (!drop_source_metrics_loaded) {
        MfcOleDropSourceDragMinDist = GetProfileIntW(L"windows", L"DragMinDist", DD_DEFDRAGMINDIST);
        MfcOleDropSourceDragDelay = GetProfileIntW(L"windows", L"DragDelay", DD_DEFDRAGDELAY);
        drop_source_metrics_loaded = TRUE;
    }
    AfxUnlockGlobals(ole_lock_drop_source);
    return drop;
}

static void MFC_THISCALL ole_drop_source_destruct(MfcOleDropSource *drop) {
    drop->target.vtable = &ole_drop_source_vtable.target;
    MfcCommandTargetDestroy(&drop->target);
}

static void *MFC_THISCALL ole_drop_source_delete(MfcOleDropSource *drop, UINT flags) {
    return object_delete(drop, flags, (MfcObjectDestructor)ole_drop_source_destruct, sizeof(MfcOleDropSource));
}

// 拖曳開始前維持預設游標以外的回饋；開始後交給 OLE 使用預設拖放游標。
HRESULT MFC_THISCALL MfcOleDropSourceGiveFeedback(MfcOleDropSource *drop, DWORD effect) {
    (void)effect;
    return drop->drag_started ? DRAGDROP_S_USEDEFAULTCURSORS : S_OK;
}

// Esc 或另一個按鍵取消；啟動拖曳的按鍵仍按著就繼續；放開時已開始拖曳才算放下。
HRESULT MFC_THISCALL MfcOleDropSourceQueryContinueDrag(MfcOleDropSource *drop, BOOL escape, DWORD keys) {
    if (escape || (keys & drop->button_cancel)) {
        drop->drag_started = FALSE;
        return DRAGDROP_S_CANCEL;
    }
    if (keys & drop->button_drop)
        return S_OK;
    return drop->drag_started ? DRAGDROP_S_DROP : DRAGDROP_S_CANCEL;
}

// 擷取滑鼠等待拖曳門檻：游標離開起始矩形或停留超過 nDragDelay 才開始；放開／按下按鍵或 Esc 取消。
BOOL MFC_THISCALL MfcOleDropSourceOnBeginDrag(MfcOleDropSource *drop, MfcWindow *window) {
    drop->drag_started = FALSE;
    drop->button_cancel = drop->button_drop = 0;
    if (GetKeyState(VK_LBUTTON) < 0) {
        drop->button_drop |= MK_LBUTTON;
        drop->button_cancel |= MK_RBUTTON;
    } else if (GetKeyState(VK_RBUTTON) < 0) {
        drop->button_drop |= MK_RBUTTON;
        drop->button_cancel |= MK_LBUTTON;
    }
    const HWND handle = window ? window->handle : NULL;
    const DWORD start = GetTickCount();
    SetCapture(handle);
    while (!drop->drag_started) {
        if (GetCapture() != handle)
            break;
        MSG message;
        if (PeekMessageW(&message, NULL, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE) ||
            PeekMessageW(&message, NULL, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE)) {
            if (message.message == WM_LBUTTONUP || message.message == WM_RBUTTONUP ||
                message.message == WM_LBUTTONDOWN || message.message == WM_RBUTTONDOWN)
                break;
            if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE)
                break;
            drop->drag_started = !PtInRect(&drop->start_drag, message.pt);
        }
        if (GetTickCount() - start > MfcOleDropSourceDragDelay)
            drop->drag_started = TRUE;
    }
    ReleaseCapture();
    return drop->drag_started;
}

const MfcInterfaceMap *WINAPI MfcOleDropSourceThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{&IID_IDropSource, offsetof(MfcOleDropSource, drop_source)},
                                                   {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL drop_source_interface_map(const void *object) {
    (void)object;
    return MfcOleDropSourceThisInterfaceMap();
}

OLE_PART_UNKNOWN(drop_source_part, MfcOleDropSource, drop_source)

HRESULT WINAPI MfcOleDropSourceXQueryContinueDrag(void *part, BOOL escape, DWORD keys) {
    MfcOleDropSource *drop = OLE_OWNER(MfcOleDropSource, part, drop_source);
    return drop_source_methods(drop)->query_continue_drag(drop, escape, keys);
}

HRESULT WINAPI MfcOleDropSourceXGiveFeedback(void *part, DWORD effect) {
    MfcOleDropSource *drop = OLE_OWNER(MfcOleDropSource, part, drop_source);
    MfcStateScope scope;
    MfcMaintainState(&scope, drop->target.module);
    const HRESULT result = drop_source_methods(drop)->give_feedback(drop, effect);
    MfcRestoreState(&scope);
    return result;
}

static const void *const drop_source_part_vtable[5] = {drop_source_part_query, drop_source_part_add_ref,
                                                       drop_source_part_release, MfcOleDropSourceXQueryContinueDrag,
                                                       MfcOleDropSourceXGiveFeedback};

static const MfcOleDropSourceVtable ole_drop_source_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(ole_drop_source_delete, drop_source_interface_map)},
    .query_continue_drag = MfcOleDropSourceQueryContinueDrag, .give_feedback = MfcOleDropSourceGiveFeedback,
    .on_begin_drag = MfcOleDropSourceOnBeginDrag,
};

// ---- COleDataSource ----

typedef struct MfcDataCacheEntry {
    FORMATETC format;
    STGMEDIUM medium;
    DATADIR direction;
} MfcDataCacheEntry;

typedef struct MfcOleDataSource MfcOleDataSource;

typedef struct MfcOleDataSourceVtable {
    MfcCommandTargetVtable target;
    BOOL (MFC_THISCALL *on_render_global_data)(MfcOleDataSource *, FORMATETC *, HGLOBAL *);
    BOOL (MFC_THISCALL *on_render_file_data)(MfcOleDataSource *, FORMATETC *, MfcFile *);
    BOOL (MFC_THISCALL *on_render_data)(MfcOleDataSource *, FORMATETC *, STGMEDIUM *);
    BOOL (MFC_THISCALL *on_set_data)(MfcOleDataSource *, FORMATETC *, STGMEDIUM *, BOOL);
} MfcOleDataSourceVtable;

struct MfcOleDataSource {
    MfcCommandTarget target;
    MfcDataCacheEntry *cache;
    UINT capacity;
    UINT count;
    UINT grow_by;
    const void *data_object;
};

_Static_assert(sizeof(MfcDataCacheEntry) == 0x24 && offsetof(MfcDataCacheEntry, medium) == 0x14 &&
               offsetof(MfcDataCacheEntry, direction) == 0x20, "x86 AFX_DATACACHE_ENTRY");
_Static_assert(sizeof(MfcOleDataSource) == 52 && offsetof(MfcOleDataSource, cache) == 0x20 &&
               offsetof(MfcOleDataSource, count) == 0x28 && offsetof(MfcOleDataSource, grow_by) == 0x2c &&
               offsetof(MfcOleDataSource, data_object) == 0x30 && sizeof(MfcOleDataSourceVtable) == 26 * 4,
               "x86 COleDataSource");

// _AFX_OLE_STATE::m_pClipboardSource：本程序最後放上剪貼簿的資料來源。
static MfcOleDataSource *ole_clipboard_source;

static const MfcOleDataSourceVtable ole_data_source_vtable;
static const void *const data_object_part_vtable[12];

static const MfcOleDataSourceVtable *data_source_methods(const MfcOleDataSource *source) {
    return (const MfcOleDataSourceVtable *)source->target.vtable;
}

MfcOleDataSource *MFC_THISCALL MfcOleDataSourceConstruct(MfcOleDataSource *source) {
    MfcCommandTargetInit(&source->target);
    source->target.vtable = &ole_data_source_vtable.target;
    source->data_object = data_object_part_vtable;
    source->cache = NULL;
    source->capacity = source->count = 0;
    source->grow_by = ole_cache_grow;
    return source;
}

void MFC_THISCALL MfcOleDataSourceEmpty(MfcOleDataSource *source) {
    for (UINT index = 0; index < source->count; ++index) {
        CoTaskMemFree(source->cache[index].format.ptd);
        ReleaseStgMedium(&source->cache[index].medium);
    }
    MfcOperatorDelete(source->cache);
    source->cache = NULL;
    source->capacity = source->count = 0;
}

void MFC_THISCALL MfcOleDataSourceDestruct(MfcOleDataSource *source) {
    source->target.vtable = &ole_data_source_vtable.target;
    if (ole_clipboard_source == source)
        ole_clipboard_source = NULL;
    MfcOleDataSourceEmpty(source);
    MfcCommandTargetDestroy(&source->target);
}

static void *MFC_THISCALL ole_data_source_delete(MfcOleDataSource *source, UINT flags) {
    return object_delete(source, flags, (MfcObjectDestructor)MfcOleDataSourceDestruct, sizeof(MfcOleDataSource));
}

static BOOL ole_same_target_device(const DVTARGETDEVICE *left, const DVTARGETDEVICE *right) {
    if (!left || !right)
        return left == right;
    return left->tdSize == right->tdSize && memcmp(left, right, left->tdSize) == 0;
}

// 格式、媒體、面向與方向相符者為候選；縮圖與圖示面向或延遲呈現的項目不比對 lindex，0 與 -1 視為相容。
// 目標裝置完全相同時立即採用，否則回傳最後一個候選。
MfcDataCacheEntry *MFC_THISCALL MfcOleDataSourceLookup(const MfcOleDataSource *source, const FORMATETC *format,
                                                      DATADIR direction) {
    MfcDataCacheEntry *candidate = NULL;
    for (UINT index = 0; index < source->count; ++index) {
        MfcDataCacheEntry *entry = &source->cache[index];
        const FORMATETC *cached = &entry->format;
        if (cached->cfFormat != format->cfFormat || !(cached->tymed & format->tymed))
            continue;
        const BOOL any_index = cached->dwAspect == DVASPECT_THUMBNAIL || cached->dwAspect == DVASPECT_ICON ||
                               entry->medium.tymed == TYMED_NULL;
        if (!any_index && cached->lindex != format->lindex && !(cached->lindex == 0 && format->lindex == -1) &&
            !(cached->lindex == -1 && format->lindex == 0))
            continue;
        if (cached->dwAspect != format->dwAspect || entry->direction != direction)
            continue;
        candidate = entry;
        if (ole_same_target_device(cached->ptd, format->ptd))
            return entry;
    }
    return candidate;
}

// 相同描述的舊項目先釋放其目標裝置與媒體再重用；否則依 grow_by 擴充陣列。FORMATETC 的 ptd 所有權轉給快取。
MfcDataCacheEntry *MFC_THISCALL MfcOleDataSourceGetCacheEntry(MfcOleDataSource *source, FORMATETC *format,
                                                             DATADIR direction) {
    MfcDataCacheEntry *entry = MfcOleDataSourceLookup(source, format, direction);
    if (entry) {
        CoTaskMemFree(entry->format.ptd);
        ReleaseStgMedium(&entry->medium);
    } else {
        if (source->count == source->capacity) {
            const UINT grow = source->grow_by ? source->grow_by : ole_cache_grow;
            const UINT capacity = source->capacity + grow;
            if (capacity < source->capacity || capacity > UINT_MAX / sizeof(MfcDataCacheEntry))
                AfxThrowMemoryException();
            MfcDataCacheEntry *grown = mfc_allocate((SIZE_T)capacity * sizeof(MfcDataCacheEntry));
            if (source->count)
                memcpy(grown, source->cache, (SIZE_T)source->count * sizeof(MfcDataCacheEntry));
            MfcOperatorDelete(source->cache);
            source->cache = grown;
            source->capacity = capacity;
        }
        entry = &source->cache[source->count++];
    }
    entry->format = *format;
    entry->medium = (STGMEDIUM){.tymed = TYMED_NULL};
    entry->direction = direction;
    return entry;
}

void MFC_THISCALL MfcOleDataSourceCacheData(MfcOleDataSource *source, CLIPFORMAT clip, STGMEDIUM *medium,
                                           FORMATETC *format) {
    if (!medium)
        AfxThrowInvalidArgException();
    FORMATETC local;
    format = ole_fill_format(format, clip, &local);
    if (!format)
        AfxThrowInvalidArgException();
    format->tymed = medium->tymed;
    MfcDataCacheEntry *entry = MfcOleDataSourceGetCacheEntry(source, format, DATADIR_GET);
    entry->medium = *medium;
}

void MFC_THISCALL MfcOleDataSourceCacheGlobalData(MfcOleDataSource *source, CLIPFORMAT clip, HGLOBAL global,
                                                 FORMATETC *format) {
    FORMATETC local;
    format = ole_fill_format(format, clip, &local);
    if (!format)
        AfxThrowInvalidArgException();
    format->tymed = TYMED_HGLOBAL;
    MfcDataCacheEntry *entry = MfcOleDataSourceGetCacheEntry(source, format, DATADIR_GET);
    entry->medium.tymed = TYMED_HGLOBAL;
    entry->medium.hGlobal = global;
    entry->medium.pUnkForRelease = NULL;
}

// 延遲呈現：只登錄格式，取資料時才經 OnRender* 產生；剪貼簿格式參數一律寫回描述。
static void ole_delay_render(MfcOleDataSource *source, CLIPFORMAT clip, FORMATETC *format, DWORD tymed,
                             DATADIR direction) {
    FORMATETC local;
    if (!format) {
        format = ole_fill_format(NULL, clip, &local);
        if (!format)
            AfxThrowInvalidArgException();
        format->tymed = tymed;
    }
    if (clip)
        format->cfFormat = clip;
    MfcOleDataSourceGetCacheEntry(source, format, direction);
}

void MFC_THISCALL MfcOleDataSourceDelayRenderData(MfcOleDataSource *source, CLIPFORMAT clip, FORMATETC *format) {
    ole_delay_render(source, clip, format, TYMED_HGLOBAL, DATADIR_GET);
}

void MFC_THISCALL MfcOleDataSourceDelayRenderFileData(MfcOleDataSource *source, CLIPFORMAT clip, FORMATETC *format) {
    ole_delay_render(source, clip, format, TYMED_ISTREAM | TYMED_HGLOBAL, DATADIR_GET);
}

void MFC_THISCALL MfcOleDataSourceDelaySetData(MfcOleDataSource *source, CLIPFORMAT clip, FORMATETC *format) {
    ole_delay_render(source, clip, format, (DWORD)-1, DATADIR_SET);
}

// 放上剪貼簿後由剪貼簿持有參考，建立者原本的那一份參考隨即交出（InternalRelease）。
void MFC_THISCALL MfcOleDataSourceSetClipboard(MfcOleDataSource *source) {
    IDataObject *object = (IDataObject *)MfcCommandTargetGetInterface(&source->target, &IID_IDataObject);
    const HRESULT result = OleSetClipboard(object);
    if (result != S_OK)
        AfxThrowOleException(result);
    ole_clipboard_source = source;
    MfcCommandTargetInternalRelease(&source->target);
}

MfcOleDataSource *WINAPI MfcOleDataSourceGetClipboardOwner(void) {
    MfcOleDataSource *source = ole_clipboard_source;
    if (!source)
        return NULL;
    IDataObject *object = (IDataObject *)MfcCommandTargetGetInterface(&source->target, &IID_IDataObject);
    if (OleIsCurrentClipboard(object) != S_OK) {
        ole_clipboard_source = NULL;
        return NULL;
    }
    return source;
}

void WINAPI MfcOleDataSourceFlushClipboard(void) {
    if (MfcOleDataSourceGetClipboardOwner())
        OleFlushClipboard();
}

typedef struct DataRenderCall {
    MfcOleDataSource *source;
    FORMATETC *format;
    MfcFile *file;
    MfcSharedFile *shared;
    HGLOBAL attach;
    BOOL result;
} DataRenderCall;

// 借用 GetDataHere 交來的 HGLOBAL 時不允許擴充；空控制代碼由 CSharedFile::SetHandle 擲出無效參數。
static void data_render_file_guarded(void *context) {
    DataRenderCall *call = context;
    if (call->shared)
        MfcSharedFileSetHandle(call->shared, call->attach, FALSE);
    call->result = data_source_methods(call->source)->on_render_file_data(call->source, call->format, call->file);
}

// 先試 OnRenderGlobalData；不成再讓 OnRenderFileData 寫入共用記憶體檔或串流檔。GetDataHere 交來的
// HGLOBAL／IStream 直接作為寫入目標，失敗時歸還，不被暫存檔物件釋放。
BOOL MFC_THISCALL MfcOleDataSourceOnRenderData(MfcOleDataSource *source, FORMATETC *format, STGMEDIUM *medium) {
    const MfcOleDataSourceVtable *methods = data_source_methods(source);
    const void *throw_info = NULL;
    if (format->tymed & TYMED_HGLOBAL) {
        HGLOBAL global = medium->hGlobal;
        if (methods->on_render_global_data(source, format, &global)) {
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = global;
            return TRUE;
        }
        const BOOL borrowed = medium->tymed == TYMED_HGLOBAL;
        MfcSharedFile file;
        MfcSharedFileConstruct(&file, GMEM_MOVEABLE, 0x1000);
        DataRenderCall call = {source, format, &file.base.base, borrowed ? &file : NULL, medium->hGlobal, FALSE};
        MfcException *exception = mfc_call_guarded(data_render_file_guarded, &call, &throw_info);
        if (!exception && call.result) {
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = MfcSharedFileDetach(&file);
            MfcSharedFileDestruct(&file);
            return TRUE;
        }
        if (borrowed)
            MfcSharedFileDetach(&file);
        MfcSharedFileDestruct(&file);
        if (exception)
            mfc_rethrow(exception, throw_info);
    }
    if (format->tymed & TYMED_ISTREAM) {
        MfcOleStreamFile file;
        MfcOleStreamFileConstruct(&file, NULL);
        const BOOL borrowed = medium->tymed == TYMED_ISTREAM;
        if (borrowed) {
            if (!medium->pstm) {
                MfcOleStreamFileDestruct(&file);
                AfxThrowInvalidArgException();
            }
            file.base.close_on_delete = FALSE;
            file.stream = medium->pstm;
        } else if (!MfcOleStreamFileCreateMemoryStream(&file, NULL)) {
            MfcOleStreamFileDestruct(&file);
            AfxThrowMemoryException();
        }
        DataRenderCall call = {source, format, &file.base, NULL, NULL, FALSE};
        MfcException *exception = mfc_call_guarded(data_render_file_guarded, &call, &throw_info);
        if (!exception && call.result) {
            medium->tymed = TYMED_ISTREAM;
            medium->pstm = file.stream;
            file.stream = NULL;
            MfcOleStreamFileDestruct(&file);
            return TRUE;
        }
        if (borrowed) {
            file.stream = NULL;
        } else if (file.stream && !file.base.close_on_delete) {
            file.stream->lpVtbl->Release(file.stream);
            file.stream = NULL;
        }
        MfcOleStreamFileDestruct(&file);
        if (exception)
            mfc_rethrow(exception, throw_info);
    }
    return FALSE;
}

typedef struct DataDragCall {
    MfcOleDataSource *source;
    MfcOleDropSource *drop;
    DWORD effects;
    DWORD result;
} DataDragCall;

static void data_drag_guarded(void *context) {
    DataDragCall *call = context;
    MfcOleDropSource *drop = call->drop;
    if (!drop_source_methods(drop)->on_begin_drag(drop, view_main_window()))
        return;
    IDataObject *object = (IDataObject *)MfcCommandTargetGetInterface(&call->source->target, &IID_IDataObject);
    IDropSource *drop_source = (IDropSource *)MfcCommandTargetGetInterface(&drop->target, &IID_IDropSource);
    DoDragDrop(object, drop_source, call->effects, &call->result);
}

// 起始矩形預設為游標所在點；全零矩形表示立即開始，空矩形則依 nDragMinDist 擴成拖曳門檻。
DWORD MFC_THISCALL MfcOleDataSourceDoDragDrop(MfcOleDataSource *source, DWORD effects, const RECT *start,
                                             MfcOleDropSource *drop) {
    MfcOleDropSource local;
    const BOOL own = drop == NULL;
    if (own)
        drop = MfcOleDropSourceConstruct(&local);
    drop->drag_started = FALSE;
    if (start) {
        CopyRect(&drop->start_drag, start);
    } else {
        POINT cursor = {0, 0};
        GetCursorPos(&cursor);
        SetRect(&drop->start_drag, cursor.x, cursor.y, cursor.x, cursor.y);
    }
    const RECT *bounds = &drop->start_drag;
    if (!bounds->left && !bounds->top && !bounds->right && !bounds->bottom)
        drop->drag_started = TRUE;
    else if (IsRectEmpty(bounds))
        InflateRect(&drop->start_drag, (int)MfcOleDropSourceDragMinDist, (int)MfcOleDropSourceDragMinDist);
    DataDragCall call = {source, drop, effects, DROPEFFECT_NONE};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(data_drag_guarded, &call, &throw_info);
    if (own)
        ole_drop_source_destruct(&local);
    if (exception)
        mfc_rethrow(exception, throw_info);
    return call.result;
}

const MfcInterfaceMap *WINAPI MfcOleDataSourceThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{&IID_IDataObject, offsetof(MfcOleDataSource, data_object)},
                                                   {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL data_source_interface_map(const void *object) {
    (void)object;
    return MfcOleDataSourceThisInterfaceMap();
}

// XDataObject：快取有實際媒體就複製一份給呼叫端，延遲呈現的項目交給 OnRenderData。
OLE_PART_UNKNOWN(data_object_part, MfcOleDataSource, data_object)

static MfcOleDataSource *data_source_enter(void *part, MfcStateScope *scope) {
    MfcOleDataSource *source = OLE_OWNER(MfcOleDataSource, part, data_object);
    MfcMaintainState(scope, source->target.module);
    return source;
}

typedef struct DataGetCall {
    MfcOleDataSource *source;
    FORMATETC *format;
    STGMEDIUM *medium;
    BOOL here;
    HRESULT result;
} DataGetCall;

static void data_get_guarded(void *context) {
    DataGetCall *call = context;
    if (call->here)
        call->format->tymed = call->medium->tymed;
    MfcDataCacheEntry *entry = MfcOleDataSourceLookup(call->source, call->format, DATADIR_GET);
    if (!entry) {
        call->result = DATA_E_FORMATETC;
        return;
    }
    if (!call->here)
        memset(call->medium, 0, sizeof(*call->medium));
    BOOL done;
    if (entry->medium.tymed != TYMED_NULL)
        done = ole_copy_medium(call->format->cfFormat, call->medium, &entry->medium);
    else
        done = data_source_methods(call->source)->on_render_data(call->source, call->format, call->medium);
    call->result = done ? S_OK : DATA_E_FORMATETC;
}

static HRESULT data_object_get(void *part, FORMATETC *format, STGMEDIUM *medium, BOOL here) {
    MfcStateScope scope;
    MfcOleDataSource *source = data_source_enter(part, &scope);
    HRESULT result = E_INVALIDARG;
    if (format && medium) {
        DataGetCall call = {source, format, medium, here, E_UNEXPECTED};
        MfcException *exception = mfc_call_guarded(data_get_guarded, &call, NULL);
        result = exception ? ole_exception_result(exception) : call.result;
    }
    MfcRestoreState(&scope);
    return result;
}

HRESULT WINAPI MfcOleDataSourceXGetData(void *part, FORMATETC *format, STGMEDIUM *medium) {
    return data_object_get(part, format, medium, FALSE);
}

HRESULT WINAPI MfcOleDataSourceXGetDataHere(void *part, FORMATETC *format, STGMEDIUM *medium) {
    return data_object_get(part, format, medium, TRUE);
}

HRESULT WINAPI MfcOleDataSourceXQueryGetData(void *part, FORMATETC *format) {
    if (!format)
        return E_INVALIDARG;
    MfcOleDataSource *source = OLE_OWNER(MfcOleDataSource, part, data_object);
    return MfcOleDataSourceLookup(source, format, DATADIR_GET) ? S_OK : DATA_E_FORMATETC;
}

static HRESULT WINAPI data_object_canonical_format(void *part, FORMATETC *in, FORMATETC *out) {
    (void)part;
    (void)in;
    (void)out;
    return DATA_S_SAMEFORMATETC;
}

typedef struct DataSetCall {
    MfcOleDataSource *source;
    FORMATETC *format;
    STGMEDIUM *medium;
    BOOL release;
    HRESULT result;
} DataSetCall;

static void data_set_guarded(void *context) {
    DataSetCall *call = context;
    if (!MfcOleDataSourceLookup(call->source, call->format, DATADIR_SET)) {
        call->result = DATA_E_FORMATETC;
        return;
    }
    call->result = data_source_methods(call->source)->on_set_data(call->source, call->format, call->medium,
                                                                  call->release)
                       ? S_OK
                       : E_UNEXPECTED;
}

HRESULT WINAPI MfcOleDataSourceXSetData(void *part, FORMATETC *format, STGMEDIUM *medium, BOOL release) {
    MfcStateScope scope;
    MfcOleDataSource *source = data_source_enter(part, &scope);
    HRESULT result = E_INVALIDARG;
    if (format && medium) {
        DataSetCall call = {source, format, medium, release, E_UNEXPECTED};
        MfcException *exception = mfc_call_guarded(data_set_guarded, &call, NULL);
        result = exception ? ole_exception_result(exception) : call.result;
    }
    MfcRestoreState(&scope);
    return result;
}

typedef struct DataEnumCall {
    MfcOleDataSource *source;
    DWORD direction;
    MfcEnumFormatEtc *formats;
} DataEnumCall;

static void data_enum_guarded(void *context) {
    DataEnumCall *call = context;
    call->formats = MfcEnumFormatEtcConstruct(mfc_allocate(sizeof(MfcEnumFormatEtc)));
    for (UINT index = 0; index < call->source->count; ++index) {
        const MfcDataCacheEntry *entry = &call->source->cache[index];
        if (!(entry->direction & call->direction))
            continue;
        FORMATETC format = entry->format;
        format.ptd = ole_copy_target_device(entry->format.ptd);
        if (entry->format.ptd && !format.ptd)
            AfxThrowMemoryException();
        MfcEnumFormatEtcAddFormat(call->formats, &format);
    }
}

// 列舉當下快取中方向相符的格式；列舉器自有一份目標裝置複本，與資料來源的後續變更無關。
HRESULT WINAPI MfcOleDataSourceXEnumFormatEtc(void *part, DWORD direction, IEnumFORMATETC **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    DataEnumCall call = {OLE_OWNER(MfcOleDataSource, part, data_object), direction, NULL};
    MfcException *exception = mfc_call_guarded(data_enum_guarded, &call, NULL);
    if (exception) {
        if (call.formats)
            delete_cobject(call.formats);
        MfcExceptionDelete(exception);
        return E_OUTOFMEMORY;
    }
    *out = (IEnumFORMATETC *)(void *)&call.formats->base.enum_void;
    return S_OK;
}

HRESULT WINAPI MfcOleDataSourceXDAdvise(void *part, FORMATETC *format, DWORD flags, IAdviseSink *sink,
                                         DWORD *connection) {
    (void)part;
    (void)format;
    (void)flags;
    (void)sink;
    if (connection)
        *connection = 0;
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT WINAPI data_object_unadvise(void *part, DWORD connection) {
    (void)part;
    (void)connection;
    return OLE_E_ADVISENOTSUPPORTED;
}

HRESULT WINAPI MfcOleDataSourceXEnumDAdvise(void *part, IEnumSTATDATA **out) {
    (void)part;
    if (out)
        *out = NULL;
    return OLE_E_ADVISENOTSUPPORTED;
}

static const void *const data_object_part_vtable[12] = {
    data_object_part_query,   data_object_part_add_ref,     data_object_part_release,
    MfcOleDataSourceXGetData,     MfcOleDataSourceXGetDataHere,    MfcOleDataSourceXQueryGetData,
    data_object_canonical_format, MfcOleDataSourceXSetData,     MfcOleDataSourceXEnumFormatEtc,
    MfcOleDataSourceXDAdvise,       data_object_unadvise,         MfcOleDataSourceXEnumDAdvise};

static const MfcOleDataSourceVtable ole_data_source_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(ole_data_source_delete, data_source_interface_map)},
    .on_render_global_data = (BOOL (MFC_THISCALL *)(MfcOleDataSource *, FORMATETC *, HGLOBAL *))MfcDefault_zero_8,
    .on_render_file_data = (BOOL (MFC_THISCALL *)(MfcOleDataSource *, FORMATETC *, MfcFile *))MfcDefault_zero_8,
    .on_render_data = MfcOleDataSourceOnRenderData,
    .on_set_data = (BOOL (MFC_THISCALL *)(MfcOleDataSource *, FORMATETC *, STGMEDIUM *, BOOL))MfcDefault_zero_12,
};

// ---- COleDropTarget ----

typedef struct MfcOleDropTarget MfcOleDropTarget;

typedef struct MfcOleDropTargetVtable {
    MfcCommandTargetVtable target;
    void (MFC_THISCALL *revoke)(MfcOleDropTarget *);
    DWORD (MFC_THISCALL *on_drag_enter)(MfcOleDropTarget *, MfcWindow *, MfcOleDataObject *, DWORD, POINT);
    DWORD (MFC_THISCALL *on_drag_over)(MfcOleDropTarget *, MfcWindow *, MfcOleDataObject *, DWORD, POINT);
    BOOL (MFC_THISCALL *on_drop)(MfcOleDropTarget *, MfcWindow *, MfcOleDataObject *, DWORD, POINT);
    DWORD (MFC_THISCALL *on_drop_ex)(MfcOleDropTarget *, MfcWindow *, MfcOleDataObject *, DWORD, DWORD, POINT);
    void (MFC_THISCALL *on_drag_leave)(MfcOleDropTarget *, MfcWindow *);
    DWORD (MFC_THISCALL *on_drag_scroll)(MfcOleDropTarget *, MfcWindow *, DWORD, POINT);
} MfcOleDropTargetVtable;

struct MfcOleDropTarget {
    MfcCommandTarget target;
    HWND window;
    IDataObject *data_object;
    UINT timer_id;
    DWORD last_tick;
    UINT scroll_delay;
    const void *drop_target;
};

_Static_assert(sizeof(MfcOleDropTarget) == 56 && offsetof(MfcOleDropTarget, window) == 0x20 &&
               offsetof(MfcOleDropTarget, timer_id) == 0x28 && offsetof(MfcOleDropTarget, scroll_delay) == 0x30 &&
               offsetof(MfcOleDropTarget, drop_target) == 0x34 && sizeof(MfcOleDropTargetVtable) == 29 * 4,
               "x86 COleDropTarget");
_Static_assert(offsetof(MfcViewVtable, on_scroll) == 92 * 4 && offsetof(MfcViewVtable, on_drag_enter) == 94 * 4 &&
               offsetof(MfcViewVtable, on_drag_scroll) == 99 * 4 && offsetof(MfcSplitterVtable, do_scroll) == 109 * 4,
               "CView 拖放與 CSplitterWnd::DoScroll 槽位");

// COleDropTarget::nScrollInset／nScrollDelay／nScrollInterval：自動捲動的邊框寬度、首次延遲與重複間隔。
int MfcOleDropTargetScrollInset;
UINT MfcOleDropTargetScrollDelay;
UINT MfcOleDropTargetScrollInterval;
static BOOL drop_target_metrics_loaded;

static const MfcOleDropTargetVtable ole_drop_target_vtable;
static const void *const drop_target_part_vtable[7];

static const MfcOleDropTargetVtable *drop_target_methods(const MfcOleDropTarget *target) {
    return (const MfcOleDropTargetVtable *)target->target.vtable;
}

MfcOleDropTarget *MFC_THISCALL MfcOleDropTargetConstruct(MfcOleDropTarget *target) {
    MfcCommandTargetInit(&target->target);
    target->target.vtable = &ole_drop_target_vtable.target;
    target->drop_target = drop_target_part_vtable;
    target->window = NULL;
    target->data_object = NULL;
    target->timer_id = ole_scroll_idle;
    target->last_tick = 0;
    target->scroll_delay = 0;
    AfxLockGlobals(ole_lock_drop_target);
    if (!drop_target_metrics_loaded) {
        MfcOleDropTargetScrollInset = GetProfileIntW(L"windows", L"DragScrollInset", DD_DEFSCROLLINSET);
        MfcOleDropTargetScrollDelay = GetProfileIntW(L"windows", L"DragScrollDelay", DD_DEFSCROLLDELAY);
        MfcOleDropTargetScrollInterval = GetProfileIntW(L"windows", L"DragScrollInterval", DD_DEFSCROLLINTERVAL);
        drop_target_metrics_loaded = TRUE;
    }
    AfxUnlockGlobals(ole_lock_drop_target);
    return target;
}

static void drop_target_revoke_guarded(void *context) {
    MfcOleDropTarget *target = context;
    drop_target_methods(target)->revoke(target);
}

void MFC_THISCALL MfcOleDropTargetDestruct(MfcOleDropTarget *target) {
    target->target.vtable = &ole_drop_target_vtable.target;
    if (target->window) {
        MfcException *exception = mfc_call_guarded(drop_target_revoke_guarded, target, NULL);
        if (exception)
            MfcExceptionDelete(exception);
    }
    MfcCommandTargetDestroy(&target->target);
}

static void *MFC_THISCALL ole_drop_target_delete(MfcOleDropTarget *target, UINT flags) {
    return object_delete(target, flags, (MfcObjectDestructor)MfcOleDropTargetDestruct, sizeof(MfcOleDropTarget));
}

// 外部鎖住物件後才向 OLE 登錄視窗；登錄失敗解除外部鎖。成功後 CWnd::m_pDropTarget 指回本物件。
BOOL MFC_THISCALL MfcOleDropTargetRegister(MfcOleDropTarget *target, MfcWindow *window) {
    IUnknown *unknown = MfcCommandTargetGetInterface(&target->target, &IID_IUnknown);
    if (CoLockObjectExternal(unknown, TRUE, FALSE) != S_OK)
        return FALSE;
    IDropTarget *drop = (IDropTarget *)MfcCommandTargetGetInterface(&target->target, &IID_IDropTarget);
    if (RegisterDragDrop(window->handle, drop) != S_OK) {
        CoLockObjectExternal(unknown, FALSE, FALSE);
        return FALSE;
    }
    target->window = window->handle;
    window->drop_target = target;
    return TRUE;
}

void MFC_THISCALL MfcOleDropTargetRevoke(MfcOleDropTarget *target) {
    if (!target->window)
        return;
    RevokeDragDrop(target->window);
    CoLockObjectExternal(MfcCommandTargetGetInterface(&target->target, &IID_IUnknown), FALSE, TRUE);
    MfcWindowFromHandle(target->window)->drop_target = NULL;
    target->window = NULL;
}

// 預設行為轉給 CView 的同名虛擬函式；一般 CWnd 不接受放下。
DWORD MFC_THISCALL MfcOleDropTargetOnDragEnter(MfcOleDropTarget *target, MfcWindow *window, MfcOleDataObject *data,
                                              DWORD keys, POINT point) {
    (void)target;
    if (!MfcObjectIsKindOf(window, &mfc_class_CView))
        return DROPEFFECT_NONE;
    MfcView *view = (MfcView *)window;
    return view_methods(view)->on_drag_enter(view, data, keys, point);
}

DWORD MFC_THISCALL MfcOleDropTargetOnDragOver(MfcOleDropTarget *target, MfcWindow *window, MfcOleDataObject *data,
                                             DWORD keys, POINT point) {
    (void)target;
    if (!MfcObjectIsKindOf(window, &mfc_class_CView))
        return DROPEFFECT_NONE;
    MfcView *view = (MfcView *)window;
    return view_methods(view)->on_drag_over(view, data, keys, point);
}

BOOL MFC_THISCALL MfcOleDropTargetOnDrop(MfcOleDropTarget *target, MfcWindow *window, MfcOleDataObject *data,
                                        DWORD effect, POINT point) {
    (void)target;
    if (!MfcObjectIsKindOf(window, &mfc_class_CView))
        return FALSE;
    MfcView *view = (MfcView *)window;
    return view_methods(view)->on_drop(view, data, effect, point);
}

DWORD MFC_THISCALL MfcOleDropTargetOnDropEx(MfcOleDropTarget *target, MfcWindow *window, MfcOleDataObject *data,
                                           DWORD effect, DWORD allowed, POINT point) {
    (void)target;
    if (!MfcObjectIsKindOf(window, &mfc_class_CView))
        return (DWORD)-1;
    MfcView *view = (MfcView *)window;
    return view_methods(view)->on_drop_ex(view, data, effect, allowed, point);
}

void MFC_THISCALL MfcOleDropTargetOnDragLeave(MfcOleDropTarget *target, MfcWindow *window) {
    (void)target;
    if (!MfcObjectIsKindOf(window, &mfc_class_CView))
        return;
    MfcView *view = (MfcView *)window;
    view_methods(view)->on_drag_leave(view);
}

static BOOL drop_target_scroll(MfcView *view, MfcWindow *splitter, UINT code, BOOL scroll) {
    if (splitter) {
        MfcSplitterWnd *pane = (MfcSplitterWnd *)splitter;
        return splitter_methods(pane)->do_scroll(pane, view, code, scroll);
    }
    return view_methods(view)->on_scroll(view, code, 0, scroll);
}

// 游標在用戶區內、但落在 nScrollInset 寬的邊框時自動捲動：方向編成捲動碼（低位元組水平、高位元組垂直），
// 先停 nScrollDelay，之後每 nScrollInterval 捲一次。進出捲動區時補送 OnDragLeave／OnDragEnter。
DWORD MFC_THISCALL MfcOleDropTargetOnDragScroll(MfcOleDropTarget *target, MfcWindow *window, DWORD keys,
                                               POINT point) {
    if (!MfcObjectIsKindOf(window, &mfc_class_CView))
        return DROPEFFECT_NONE;
    MfcView *view = (MfcView *)window;
    const DWORD requested = view_methods(view)->on_drag_scroll(view, keys, point);
    if (requested != DROPEFFECT_SCROLL)
        return requested;
    RECT client, inner;
    GetClientRect(window->handle, &client);
    inner = client;
    InflateRect(&inner, -MfcOleDropTargetScrollInset, -MfcOleDropTargetScrollInset);
    UINT timer = ole_scroll_idle;
    MfcWindow *splitter = NULL;
    if (PtInRect(&client, point) && !PtInRect(&inner, point)) {
        if (point.x < inner.left)
            timer = MAKEWORD(SB_LINEUP, HIBYTE(timer));
        else if (point.x >= inner.right)
            timer = MAKEWORD(SB_LINEDOWN, HIBYTE(timer));
        if (point.y < inner.top)
            timer = MAKEWORD(LOBYTE(timer), SB_LINEUP);
        else if (point.y >= inner.bottom)
            timer = MAKEWORD(LOBYTE(timer), SB_LINEDOWN);
        splitter = MfcViewGetParentSplitter(window, FALSE);
        if (!drop_target_scroll(view, splitter, timer, FALSE))
            timer = ole_scroll_idle;
    }
    if (timer == ole_scroll_idle) {
        if (target->timer_id != ole_scroll_idle) {
            MfcOleDataObject data;
            MfcOleDataObjectConstruct(&data);
            MfcOleDataObjectAttach(&data, target->data_object, FALSE);
            drop_target_methods(target)->on_drag_enter(target, window, &data, keys, point);
            MfcOleDataObjectRelease(&data);
            target->timer_id = ole_scroll_idle;
        }
        return DROPEFFECT_NONE;
    }
    const DWORD tick = GetTickCount();
    if (timer != target->timer_id) {
        target->last_tick = tick;
        target->scroll_delay = MfcOleDropTargetScrollDelay;
    }
    if (tick - target->last_tick > target->scroll_delay) {
        drop_target_scroll(view, splitter, timer, TRUE);
        target->last_tick = tick;
        target->scroll_delay = MfcOleDropTargetScrollInterval;
    }
    if (target->timer_id == ole_scroll_idle)
        drop_target_methods(target)->on_drag_leave(target, window);
    target->timer_id = timer;
    if ((keys & (MK_CONTROL | MK_SHIFT)) == (MK_CONTROL | MK_SHIFT))
        return DROPEFFECT_SCROLL | DROPEFFECT_LINK;
    if (keys & MK_CONTROL)
        return DROPEFFECT_SCROLL | DROPEFFECT_COPY;
    return DROPEFFECT_SCROLL | DROPEFFECT_MOVE;
}

const MfcInterfaceMap *WINAPI MfcOleDropTargetThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{&IID_IDropTarget, offsetof(MfcOleDropTarget, drop_target)},
                                                   {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL drop_target_interface_map(const void *object) {
    (void)object;
    return MfcOleDropTargetThisInterfaceMap();
}

OLE_PART_UNKNOWN(drop_target_part, MfcOleDropTarget, drop_target)

typedef struct DropTargetCall {
    MfcOleDropTarget *target;
    IDataObject *object;
    DWORD keys;
    POINT point;
    DWORD *effect;
    BOOL enter;
} DropTargetCall;

static MfcWindow *drop_target_window_point(MfcOleDropTarget *target, POINTL screen, POINT *point) {
    MfcWindow *window = MfcWindowFromHandle(target->window);
    point->x = screen.x;
    point->y = screen.y;
    ScreenToClient(target->window, point);
    return window;
}

static void drop_target_track_guarded(void *context) {
    DropTargetCall *call = context;
    MfcOleDropTarget *target = call->target;
    const MfcOleDropTargetVtable *methods = drop_target_methods(target);
    MfcWindow *window = MfcWindowFromHandle(target->window);
    DWORD effect = methods->on_drag_scroll(target, window, call->keys, call->point);
    if (!(effect & DROPEFFECT_SCROLL)) {
        MfcOleDataObject data;
        MfcOleDataObjectConstruct(&data);
        MfcOleDataObjectAttach(&data, call->enter ? call->object : target->data_object, FALSE);
        effect = call->enter ? methods->on_drag_enter(target, window, &data, call->keys, call->point)
                             : methods->on_drag_over(target, window, &data, call->keys, call->point);
        MfcOleDataObjectRelease(&data);
    }
    *call->effect = ole_filter_drop_effect(effect, *call->effect);
}

static MfcOleDropTarget *drop_target_enter(void *part, MfcStateScope *scope) {
    MfcOleDropTarget *target = OLE_OWNER(MfcOleDropTarget, part, drop_target);
    MfcMaintainState(scope, target->target.module);
    return target;
}

static HRESULT drop_target_finish(MfcStateScope *scope, MfcException *exception) {
    MfcRestoreState(scope);
    if (!exception)
        return S_OK;
    MfcExceptionDelete(exception);
    return E_UNEXPECTED;
}

HRESULT WINAPI MfcOleDropTargetXDragEnter(void *part, IDataObject *object, DWORD keys, POINTL point,
                                             DWORD *effect) {
    if (!object || !effect)
        return E_INVALIDARG;
    MfcStateScope scope;
    MfcOleDropTarget *target = drop_target_enter(part, &scope);
    object->lpVtbl->AddRef(object);
    ole_release(&target->data_object);
    target->data_object = object;
    DropTargetCall call = {target, object, keys, {0, 0}, effect, TRUE};
    drop_target_window_point(target, point, &call.point);
    return drop_target_finish(&scope, mfc_call_guarded(drop_target_track_guarded, &call, NULL));
}

HRESULT WINAPI MfcOleDropTargetXDragOver(void *part, DWORD keys, POINTL point, DWORD *effect) {
    if (!effect)
        return E_INVALIDARG;
    MfcStateScope scope;
    MfcOleDropTarget *target = drop_target_enter(part, &scope);
    DropTargetCall call = {target, NULL, keys, {0, 0}, effect, FALSE};
    drop_target_window_point(target, point, &call.point);
    return drop_target_finish(&scope, mfc_call_guarded(drop_target_track_guarded, &call, NULL));
}

static void drop_target_leave_guarded(void *context) {
    MfcOleDropTarget *target = context;
    drop_target_methods(target)->on_drag_leave(target, MfcWindowFromHandle(target->window));
}

HRESULT WINAPI MfcOleDropTargetXDragLeave(void *part) {
    MfcStateScope scope;
    MfcOleDropTarget *target = drop_target_enter(part, &scope);
    target->timer_id = ole_scroll_idle;
    MfcException *exception = mfc_call_guarded(drop_target_leave_guarded, target, NULL);
    ole_release(&target->data_object);
    return drop_target_finish(&scope, exception);
}

// 放下：先以 OnDragOver 確認可接受的效果，再試 OnDropEx；未實作（-1）時退回 OnDrop，不接受則補送 OnDragLeave。
static void drop_target_drop_guarded(void *context) {
    DropTargetCall *call = context;
    MfcOleDropTarget *target = call->target;
    const MfcOleDropTargetVtable *methods = drop_target_methods(target);
    MfcWindow *window = MfcWindowFromHandle(target->window);
    MfcOleDataObject data;
    MfcOleDataObjectConstruct(&data);
    MfcOleDataObjectAttach(&data, call->object, FALSE);
    DWORD effect = ole_filter_drop_effect(methods->on_drag_over(target, window, &data, call->keys, call->point),
                                          *call->effect);
    const DWORD extended = methods->on_drop_ex(target, window, &data, effect, *call->effect, call->point);
    if (extended != (DWORD)-1) {
        effect = extended;
    } else if (effect != DROPEFFECT_NONE) {
        if (!methods->on_drop(target, window, &data, effect, call->point))
            effect = DROPEFFECT_NONE;
    } else {
        methods->on_drag_leave(target, window);
    }
    MfcOleDataObjectRelease(&data);
    *call->effect = effect;
}

HRESULT WINAPI MfcOleDropTargetXDrop(void *part, IDataObject *object, DWORD keys, POINTL point, DWORD *effect) {
    if (!object || !effect)
        return E_INVALIDARG;
    MfcStateScope scope;
    MfcOleDropTarget *target = drop_target_enter(part, &scope);
    target->timer_id = ole_scroll_idle;
    DropTargetCall call = {target, object, keys, {0, 0}, effect, FALSE};
    drop_target_window_point(target, point, &call.point);
    MfcException *exception = mfc_call_guarded(drop_target_drop_guarded, &call, NULL);
    ole_release(&target->data_object);
    return drop_target_finish(&scope, exception);
}

static const void *const drop_target_part_vtable[7] = {drop_target_part_query,  drop_target_part_add_ref,
                                                       drop_target_part_release, MfcOleDropTargetXDragEnter,
                                                       MfcOleDropTargetXDragOver,   MfcOleDropTargetXDragLeave,
                                                       MfcOleDropTargetXDrop};

static const MfcOleDropTargetVtable ole_drop_target_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(ole_drop_target_delete, drop_target_interface_map)},
    .revoke = MfcOleDropTargetRevoke, .on_drag_enter = MfcOleDropTargetOnDragEnter,
    .on_drag_over = MfcOleDropTargetOnDragOver, .on_drop = MfcOleDropTargetOnDrop,
    .on_drop_ex = MfcOleDropTargetOnDropEx, .on_drag_leave = MfcOleDropTargetOnDragLeave,
    .on_drag_scroll = MfcOleDropTargetOnDragScroll,
};

// ---- COleDialog／COleBusyDialog ----

// OLEUIBUSYW（oledlg.h）的 x86 版面。
typedef struct MfcOleUiBusy {
    DWORD size;
    DWORD flags;
    HWND owner;
    LPCWSTR caption;
    UINT (CALLBACK *hook)(HWND, UINT, WPARAM, LPARAM);
    LPARAM custom;
    HINSTANCE instance;
    LPCWSTR template_name;
    HRSRC resource;
    HTASK task;
    HWND *dialog;
} MfcOleUiBusy;

typedef struct MfcOleDialog {
    MfcDialog dialog;
    UINT last_error;
    DWORD reserved;
} MfcOleDialog;

typedef struct MfcOleBusyDialog {
    MfcOleDialog base;
    MfcOleUiBusy busy;
    UINT selection;
} MfcOleBusyDialog;

_Static_assert(sizeof(MfcOleUiBusy) == 44 && offsetof(MfcOleUiBusy, hook) == 16 && offsetof(MfcOleUiBusy, task) == 36,
               "x86 OLEUIBUSYW");
_Static_assert(offsetof(MfcOleDialog, last_error) == 0xa8 && sizeof(MfcOleDialog) == 176 &&
               offsetof(MfcOleBusyDialog, busy) == 0xb0 && offsetof(MfcOleBusyDialog, selection) == 0xdc &&
               sizeof(MfcOleBusyDialog) == 224,
               "x86 COleDialog／COleBusyDialog");

enum {
    ole_ui_ok = 1,
    ole_ui_cancel = 2,
    ole_ui_switch_to = 0x75,
    ole_ui_retry = 0x76,
    ole_ui_call_unblocked = 0x77,
    ole_ui_help_button = 99,
    ole_busy_not_responding = 8,
    ole_busy_switch_to = 1,
    ole_busy_retry = 2,
    ole_busy_call_unblocked = 3,
};

__declspec(dllimport) UINT WINAPI OleUIBusyW(MfcOleUiBusy *busy);

// AfxOleHookProc：初始化交給 AfxDlgProc 接上 CWnd，OLE 對話方塊的說明按鈕轉成 ID_HELP 命令。
static UINT CALLBACK ole_dialog_hook(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG)
        return (UINT)MfcAfxDlgProc(window, message, wparam, lparam);
    if (message == WM_COMMAND && LOWORD(wparam) == ole_ui_help_button) {
        SendMessageW(window, WM_COMMAND, 0xe146, 0);
        return TRUE;
    }
    return 0;
}

static const MfcDialogVtable ole_busy_dialog_vtable;

MfcOleDialog *MFC_THISCALL MfcOleDialogConstruct(MfcOleDialog *dialog, MfcWindow *parent) {
    MfcDialogConstructId(&dialog->dialog, 0, parent);
    dialog->dialog.window.vtable = &common_dialog_vtable.window;
    dialog->last_error = (UINT)-1;
    dialog->reserved = 0;
    return dialog;
}

int MFC_THISCALL MfcOleDialogMapResult(MfcOleDialog *dialog, UINT result) {
    dialog->last_error = result;
    return result == ole_ui_ok ? IDOK : result == ole_ui_cancel ? IDCANCEL : -1;
}

MfcOleBusyDialog *MFC_THISCALL MfcOleBusyDialogConstruct(MfcOleBusyDialog *dialog, HTASK task, BOOL not_responding,
                                                        DWORD flags, MfcWindow *parent) {
    MfcOleDialogConstruct(&dialog->base, parent);
    dialog->base.dialog.window.vtable = &ole_busy_dialog_vtable.window;
    mfc_zero(&dialog->busy, sizeof(dialog->busy));
    dialog->selection = 0;
    dialog->busy.size = sizeof(dialog->busy);
    dialog->busy.flags = flags | (not_responding ? ole_busy_not_responding : 0);
    dialog->busy.task = task;
    dialog->busy.hook = ole_dialog_hook;
    return dialog;
}

INT_PTR MFC_THISCALL MfcOleBusyDialogDoModal(MfcDialog *dialog) {
    MfcOleBusyDialog *busy = (MfcOleBusyDialog *)dialog;
    busy->busy.owner = MfcDialogPreModal(dialog);
    const UINT result = OleUIBusyW(&busy->busy);
    MfcDialogPostModal(dialog);
    if (result == ole_ui_cancel)
        return IDCANCEL;
    if (result == ole_ui_switch_to)
        busy->selection = ole_busy_switch_to;
    else if (result == ole_ui_retry)
        busy->selection = ole_busy_retry;
    else if (result == ole_ui_call_unblocked)
        busy->selection = ole_busy_call_unblocked;
    else
        busy->selection = (UINT)MfcOleDialogMapResult(&busy->base, result);
    return IDOK;
}

static MfcWindow *MFC_THISCALL ole_busy_dialog_delete(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcCommonDialogDestruct, sizeof(MfcOleBusyDialog));
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcDialogVtable ole_busy_dialog_vtable = {
    .window = {.runtime_class = (const MfcRuntimeClass *(MFC_THISCALL *)(const MfcWindow *))(void *)MfcClassCOleBusyDialog,
               .destroy = ole_busy_dialog_delete, .on_command_message = MfcDialogOnCmdMsg,
               .message_map = common_dialog_message_map, .pre_translate = MfcDialogPreTranslateMessage,
               .check_auto_center = MfcDialogCheckAutoCenter, .set_occ_dialog_info = MfcDialogSetOccDialogInfo,
               .get_occ_dialog_info = MfcDialogGetOccDialogInfo, MFC_WINDOW_COMMON_METHODS},
    .create_id = MfcDialogCreateId, .create = MfcDialogCreate, .create_indirect_handle = MfcDialogCreateIndirectHandle,
    .create_indirect = MfcDialogCreateIndirect, .do_modal = MfcOleBusyDialogDoModal,
    .on_init_dialog = MfcDialogOnInitDialog, .on_set_font = MfcDialogOnSetFontVirtual, .on_ok = MfcCommonDialogOnOK,
    .on_cancel = MfcCommonDialogOnCancel, .pre_init_dialog = MfcDialogPreInitDialog,
};
#pragma GCC diagnostic pop

// ---- COleMessageFilter ----

typedef struct MfcOleMessageFilter MfcOleMessageFilter;

typedef struct MfcOleMessageFilterVtable {
    MfcCommandTargetVtable target;
    void (MFC_THISCALL *begin_busy_state)(MfcOleMessageFilter *);
    void (MFC_THISCALL *end_busy_state)(MfcOleMessageFilter *);
    BOOL (MFC_THISCALL *on_message_pending)(MfcOleMessageFilter *, const MSG *);
    BOOL (MFC_THISCALL *is_significant_message)(MfcOleMessageFilter *, MSG *);
    int (MFC_THISCALL *on_busy_dialog)(MfcOleMessageFilter *, HTASK);
    int (MFC_THISCALL *on_not_responding_dialog)(MfcOleMessageFilter *, HTASK);
} MfcOleMessageFilterVtable;

struct MfcOleMessageFilter {
    MfcCommandTarget target;
    BOOL registered;
    int busy_count;
    BOOL enable_busy;
    BOOL enable_not_responding;
    BOOL unblocking;
    DWORD retry_reply;
    DWORD busy_reply;
    DWORD timeout;
    const void *message_filter;
};

_Static_assert(sizeof(MfcOleMessageFilter) == 68 && offsetof(MfcOleMessageFilter, busy_count) == 0x24 &&
               offsetof(MfcOleMessageFilter, unblocking) == 0x30 && offsetof(MfcOleMessageFilter, timeout) == 0x3c &&
               offsetof(MfcOleMessageFilter, message_filter) == 0x40 && sizeof(MfcOleMessageFilterVtable) == 28 * 4,
               "x86 COleMessageFilter");

static const MfcOleMessageFilterVtable ole_message_filter_vtable;
static const void *const message_filter_part_vtable[6];

static const MfcOleMessageFilterVtable *message_filter_methods(const MfcOleMessageFilter *filter) {
    return (const MfcOleMessageFilterVtable *)filter->target.vtable;
}

MfcOleMessageFilter *MFC_THISCALL MfcOleMessageFilterConstruct(MfcOleMessageFilter *filter) {
    MfcCommandTargetInit(&filter->target);
    filter->target.vtable = &ole_message_filter_vtable.target;
    filter->message_filter = message_filter_part_vtable;
    filter->registered = FALSE;
    filter->busy_count = 0;
    filter->enable_busy = TRUE;
    filter->enable_not_responding = TRUE;
    filter->unblocking = FALSE;
    filter->retry_reply = 10000;
    filter->busy_reply = SERVERCALL_RETRYLATER;
    filter->timeout = 8000;
    return filter;
}

BOOL MFC_THISCALL MfcOleMessageFilterRegister(MfcOleMessageFilter *filter) {
    if (CoRegisterMessageFilter((IMessageFilter *)(void *)&filter->message_filter, NULL) != S_OK)
        return FALSE;
    filter->registered = TRUE;
    return TRUE;
}

void MFC_THISCALL MfcOleMessageFilterRevoke(MfcOleMessageFilter *filter) {
    if (!filter->registered)
        return;
    CoRegisterMessageFilter(NULL, NULL);
    filter->registered = FALSE;
}

void MFC_THISCALL MfcOleMessageFilterDestruct(MfcOleMessageFilter *filter) {
    filter->target.vtable = &ole_message_filter_vtable.target;
    MfcOleMessageFilterRevoke(filter);
    MfcCommandTargetDestroy(&filter->target);
}

static void *MFC_THISCALL ole_message_filter_delete(MfcOleMessageFilter *filter, UINT flags) {
    return object_delete(filter, flags, (MfcObjectDestructor)MfcOleMessageFilterDestruct, sizeof(MfcOleMessageFilter));
}

void MFC_THISCALL MfcOleMessageFilterBeginBusyState(MfcOleMessageFilter *filter) { ++filter->busy_count; }

void MFC_THISCALL MfcOleMessageFilterEndBusyState(MfcOleMessageFilter *filter) {
    if (filter->busy_count)
        --filter->busy_count;
}

// 只處理重繪：等待呼叫完成期間仍讓視窗保持正確外觀。
BOOL MFC_THISCALL MfcOleMessageFilterOnMessagePending(MfcOleMessageFilter *filter, const MSG *pending) {
    (void)filter;
    (void)pending;
    BOOL dispatched = FALSE;
    MSG message;
    while (PeekMessageW(&message, NULL, WM_PAINT, WM_PAINT, PM_REMOVE | PM_NOYIELD)) {
        dispatched = TRUE;
        DispatchMessageW(&message);
    }
    return dispatched;
}

// 鍵盤、計時器以外的使用者輸入（按鍵、點擊）代表使用者正在等待；自動重複的按鍵不算。
BOOL MFC_THISCALL MfcOleMessageFilterIsSignificantMessage(MfcOleMessageFilter *filter, MSG *pending) {
    (void)filter;
    (void)pending;
    static const UINT significant[] = {WM_KEYDOWN,       WM_SYSKEYDOWN,     WM_TIMER,          WM_LBUTTONDOWN,
                                       WM_RBUTTONDOWN,   WM_MBUTTONDOWN,    WM_NCLBUTTONDOWN,  WM_NCRBUTTONDOWN,
                                       WM_NCMBUTTONDOWN, WM_LBUTTONDBLCLK,  WM_RBUTTONDBLCLK,  WM_MBUTTONDBLCLK,
                                       WM_NCLBUTTONDBLCLK, WM_NCRBUTTONDBLCLK, WM_NCMBUTTONDBLCLK};
    for (UINT index = 0; index < ARRAYSIZE(significant); ++index) {
        MSG message;
        if (!PeekMessageW(&message, NULL, significant[index], significant[index], PM_NOREMOVE | PM_NOYIELD))
            continue;
        if ((message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN) &&
            (HIWORD(message.lParam) & KF_REPEAT))
            continue;
        return TRUE;
    }
    return FALSE;
}

typedef struct BusyModalCall {
    MfcOleBusyDialog *dialog;
    INT_PTR result;
} BusyModalCall;

static void busy_modal_guarded(void *context) {
    BusyModalCall *call = context;
    MfcDialog *dialog = &call->dialog->base.dialog;
    call->result = ((const MfcDialogVtable *)dialog->window.vtable)->do_modal(dialog);
}

// 以 COleBusyDialog 詢問使用者；回傳選擇（切換、重試、取消封鎖），取消或例外時為 -1。
static int ole_busy_dialog_ask(HTASK task, BOOL not_responding) {
    MfcOleBusyDialog dialog;
    MfcOleBusyDialogConstruct(&dialog, task, not_responding, 0, NULL);
    BusyModalCall call = {&dialog, IDCANCEL};
    int selection = -1;
    MfcException *exception = mfc_call_guarded(busy_modal_guarded, &call, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    else if (call.result == IDOK)
        selection = (int)dialog.selection;
    MfcCommonDialogDestruct(&dialog.base.dialog);
    return selection;
}

int MFC_THISCALL MfcOleMessageFilterOnBusyDialog(MfcOleMessageFilter *filter, HTASK task) {
    (void)filter;
    return ole_busy_dialog_ask(task, FALSE);
}

int MFC_THISCALL MfcOleMessageFilterOnNotRespondingDialog(MfcOleMessageFilter *filter, HTASK task) {
    (void)filter;
    return ole_busy_dialog_ask(task, TRUE);
}

const MfcInterfaceMap *WINAPI MfcOleMessageFilterThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {
        {&IID_IMessageFilter, offsetof(MfcOleMessageFilter, message_filter)}, {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL message_filter_interface_map(const void *object) {
    (void)object;
    return MfcOleMessageFilterThisInterfaceMap();
}

OLE_PART_UNKNOWN(message_filter_part, MfcOleMessageFilter, message_filter)

// 不忙時接受所有呼叫；頂層呼叫另外排一個 WM_IDLEUPDATECMDUI 讓命令列狀態在呼叫後更新。
// 忙碌時對頂層呼叫回覆 busy_reply（預設 SERVERCALL_RETRYLATER）。
DWORD WINAPI MfcOleMessageFilterXHandleInComingCall(void *part, DWORD type, HTASK caller, DWORD tick, INTERFACEINFO *info) {
    (void)caller;
    (void)tick;
    (void)info;
    MfcOleMessageFilter *filter = OLE_OWNER(MfcOleMessageFilter, part, message_filter);
    const BOOL top_level = type == CALLTYPE_TOPLEVEL || type == CALLTYPE_TOPLEVEL_CALLPENDING;
    if (!filter->busy_count) {
        if (top_level) {
            MSG message;
            if (!PeekMessageW(&message, NULL, 0x36a, 0x36a, PM_NOREMOVE))
                PostThreadMessageW(GetCurrentThreadId(), 0x36a, 0, 0);
        }
        return SERVERCALL_ISHANDLED;
    }
    return top_level ? filter->busy_reply : SERVERCALL_ISHANDLED;
}

// 被拒絕的呼叫：明確拒絕就取消；短時間內立即重試；超過 retry_reply 時視設定詢問使用者。
DWORD WINAPI MfcOleMessageFilterXRetryRejectedCall(void *part, HTASK callee, DWORD tick, DWORD reject) {
    MfcOleMessageFilter *filter = OLE_OWNER(MfcOleMessageFilter, part, message_filter);
    MfcStateScope scope;
    MfcMaintainState(&scope, filter->target.module);
    DWORD result;
    if (reject == SERVERCALL_REJECTED) {
        result = (DWORD)-1;
    } else if (tick <= filter->retry_reply) {
        result = 0;
    } else {
        result = filter->retry_reply;
        if (filter->enable_busy) {
            const int selection = message_filter_methods(filter)->on_busy_dialog(filter, callee);
            if (selection == -1)
                result = (DWORD)-1;
            else if (selection == ole_busy_retry)
                result = 0;
        }
    }
    MfcRestoreState(&scope);
    return result;
}

// 等待外送呼叫期間：超過 timeout 且使用者有重要輸入時清掉輸入並顯示「沒有回應」；否則照常處理待處理訊息。
DWORD WINAPI MfcOleMessageFilterXMessagePending(void *part, HTASK callee, DWORD tick, DWORD type) {
    (void)type;
    MfcOleMessageFilter *filter = OLE_OWNER(MfcOleMessageFilter, part, message_filter);
    const MfcOleMessageFilterVtable *methods = message_filter_methods(filter);
    MfcStateScope scope;
    MfcMaintainState(&scope, filter->target.module);
    DWORD result = PENDINGMSG_WAITNOPROCESS;
    MSG message;
    if (tick > filter->timeout && !filter->unblocking && methods->is_significant_message(filter, &message) &&
        filter->enable_not_responding) {
        filter->unblocking = TRUE;
        while (PeekMessageW(&message, NULL, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE | PM_NOYIELD))
            ;
        while (PeekMessageW(&message, NULL, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE | PM_NOYIELD))
            ;
        methods->on_not_responding_dialog(filter, callee);
        filter->unblocking = FALSE;
    } else if (filter->unblocking) {
        result = PENDINGMSG_WAITDEFPROCESS;
    } else if (PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_NOYIELD)) {
        methods->on_message_pending(filter, &message);
    }
    MfcRestoreState(&scope);
    return result;
}

static const void *const message_filter_part_vtable[6] = {message_filter_part_query, message_filter_part_add_ref,
                                                          message_filter_part_release, MfcOleMessageFilterXHandleInComingCall,
                                                          MfcOleMessageFilterXRetryRejectedCall, MfcOleMessageFilterXMessagePending};

static const MfcOleMessageFilterVtable ole_message_filter_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(ole_message_filter_delete, message_filter_interface_map)},
    .begin_busy_state = MfcOleMessageFilterBeginBusyState, .end_busy_state = MfcOleMessageFilterEndBusyState,
    .on_message_pending = MfcOleMessageFilterOnMessagePending,
    .is_significant_message = MfcOleMessageFilterIsSignificantMessage,
    .on_busy_dialog = MfcOleMessageFilterOnBusyDialog, .on_not_responding_dialog = MfcOleMessageFilterOnNotRespondingDialog,
};

// ---- COleObjectFactory 撤銷、類別識別碼與 COleControlLock ----

// COleObjectFactory 的 x86 版面（撤銷流程只用到串列、登錄 cookie 與 m_bRegistered）。
typedef struct MfcOleObjectFactory {
    MfcCommandTarget target;
    struct MfcOleObjectFactory *next;
    DWORD registration;
    CLSID clsid;
    const MfcRuntimeClass *runtime;
    BOOL multi_instance;
    LPCWSTR prog_id;
    uint8_t flags[8];
    const void *class_factory;
} MfcOleObjectFactory;

_Static_assert(sizeof(MfcOleObjectFactory) == 80 && offsetof(MfcOleObjectFactory, next) == 0x20 &&
               offsetof(MfcOleObjectFactory, registration) == 0x24 && offsetof(MfcOleObjectFactory, flags) + 6 == 0x4a &&
               offsetof(MfcOleObjectFactory, class_factory) == 0x4c,
               "x86 COleObjectFactory");

void MFC_THISCALL MfcOleObjectFactoryRevoke(MfcOleObjectFactory *factory) {
    if (!factory->flags[6])
        return;
    if (factory->registration) {
        CoRevokeClassObject(factory->registration);
        factory->registration = 0;
    }
    factory->flags[6] = FALSE;
}

// 撤銷目前模組與其擴充 DLL 登錄的所有類別工廠。
void WINAPI MfcOleObjectFactoryRevokeAll(void) {
    MfcModuleState *module = AfxGetModuleState();
    AfxLockGlobals(ole_lock_object_factory_list);
    for (MfcOleObjectFactory *factory = *(MfcOleObjectFactory **)(void *)(module->registration + 20); factory;
         factory = factory->next)
        MfcOleObjectFactoryRevoke(factory);
    AfxUnlockGlobals(ole_lock_object_factory_list);
    AfxLockGlobals(mfc_lock_dynlink_list);
    for (MfcLibrary *library = module->first_library; library; library = library->next) {
        for (MfcOleObjectFactory *factory = *(MfcOleObjectFactory **)(void *)(library->registration + 8); factory;
             factory = factory->next)
            MfcOleObjectFactoryRevoke(factory);
    }
    AfxUnlockGlobals(mfc_lock_dynlink_list);
}

// 以 '{' 開頭者視為 CLSID 字串，其餘當作 ProgID 查詢登錄。
HRESULT WINAPI AfxGetClassIDFromString(LPCWSTR text, CLSID *clsid) {
    if (!text || !clsid)
        return E_INVALIDARG;
    return text[0] == L'{' ? CLSIDFromString((LPOLESTR)text, clsid) : CLSIDFromProgID(text, clsid);
}

typedef struct MfcOleControlLock {
    const void *const *vtable;
    CLSID clsid;
    IClassFactory *factory;
    struct MfcOleControlLock *next;
} MfcOleControlLock;

_Static_assert(sizeof(MfcOleControlLock) == 0x1c && offsetof(MfcOleControlLock, factory) == 0x14 &&
               offsetof(MfcOleControlLock, next) == 0x18,
               "x86 COleControlLock");

BOOL WINAPI AfxOleInit(void);
static void *MFC_THISCALL ole_control_lock_delete(MfcOleControlLock *lock, UINT flags);
static const void *const ole_control_lock_vtable[] = {(const void *)ole_control_lock_delete};

// 取得類別工廠並 LockServer，讓控制項的伺服器在多次建立之間保持載入。
MfcOleControlLock *MFC_THISCALL MfcOleControlLockConstruct(MfcOleControlLock *lock, const CLSID *clsid) {
    lock->vtable = ole_control_lock_vtable;
    lock->next = NULL;
    lock->clsid = *clsid;
    lock->factory = NULL;
    if (!AfxGetThreadState()->need_term && !AfxOleInit())
        return lock;
    if (FAILED(CoGetClassObject(clsid, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER, NULL, &IID_IClassFactory,
                                (void **)&lock->factory)))
        return lock;
    if (FAILED(lock->factory->lpVtbl->LockServer(lock->factory, TRUE))) {
        lock->factory->lpVtbl->Release(lock->factory);
        lock->factory = NULL;
    }
    return lock;
}

void MFC_THISCALL MfcOleControlLockDestruct(MfcOleControlLock *lock) {
    lock->vtable = ole_control_lock_vtable;
    if (lock->factory) {
        lock->factory->lpVtbl->LockServer(lock->factory, FALSE);
        lock->factory->lpVtbl->Release(lock->factory);
        lock->factory = NULL;
    }
}

static void *MFC_THISCALL ole_control_lock_delete(MfcOleControlLock *lock, UINT flags) {
    MfcOleControlLockDestruct(lock);
    if (flags & 1)
        MfcOperatorDelete(lock);
    return lock;
}

static void ole_control_lock_free(MfcOleControlLock *lock) {
    ((void *(MFC_THISCALL *)(MfcOleControlLock *, UINT))lock->vtable[0])(lock, 1);
}

static MfcOleControlLock **ole_control_lock_list(MfcModuleState *module) {
    return (MfcOleControlLock **)(void *)module->module_services;
}

typedef struct ControlLockCall {
    const CLSID *clsid;
    MfcOleControlLock *lock;
} ControlLockCall;

static void control_lock_guarded(void *context) {
    ControlLockCall *call = context;
    call->lock = MfcOleControlLockConstruct(mfc_allocate(sizeof(MfcOleControlLock)), call->clsid);
}

// 鎖住成功才串到模組的 m_lockList；配置或初始化擲出的例外視為失敗。
BOOL WINAPI AfxOleLockControlClsid(REFCLSID clsid) {
    ControlLockCall call = {clsid, NULL};
    MfcException *exception = mfc_call_guarded(control_lock_guarded, &call, NULL);
    if (exception) {
        MfcExceptionDelete(exception);
        return FALSE;
    }
    if (!call.lock->factory) {
        ole_control_lock_free(call.lock);
        return FALSE;
    }
    MfcModuleState *module = AfxGetModuleState();
    AfxLockGlobals(ole_lock_control_list);
    MfcOleControlLock **head = ole_control_lock_list(module);
    call.lock->next = *head;
    *head = call.lock;
    AfxUnlockGlobals(ole_lock_control_list);
    return TRUE;
}

BOOL WINAPI AfxOleLockControlName(LPCWSTR name) {
    CLSID clsid;
    if (FAILED(AfxGetClassIDFromString(name, &clsid)))
        return FALSE;
    return AfxOleLockControlClsid(&clsid);
}

// 移除並刪除 CLSID 相符（或全部）的鎖定；回傳是否找到。
static BOOL ole_unlock_controls(const CLSID *clsid) {
    MfcModuleState *module = AfxGetModuleState();
    BOOL found = FALSE;
    AfxLockGlobals(ole_lock_control_list);
    MfcOleControlLock **link = ole_control_lock_list(module);
    while (*link) {
        MfcOleControlLock *lock = *link;
        if (clsid && !IsEqualCLSID(&lock->clsid, clsid)) {
            link = &lock->next;
            continue;
        }
        *link = lock->next;
        ole_control_lock_free(lock);
        found = TRUE;
    }
    AfxUnlockGlobals(ole_lock_control_list);
    return found;
}

BOOL WINAPI AfxOleUnlockControlClsid(REFCLSID clsid) { return ole_unlock_controls(clsid); }

BOOL WINAPI AfxOleUnlockControlName(LPCWSTR name) {
    CLSID clsid;
    if (FAILED(AfxGetClassIDFromString(name, &clsid)))
        return FALSE;
    return ole_unlock_controls(&clsid);
}

void WINAPI AfxOleUnlockAllControls(void) { ole_unlock_controls(NULL); }

// ---- AfxOleInit／AfxOleTerm ----

void WINAPI AfxOleTerm(BOOL just_revoke);

// 閒置時最多每分鐘一次 CoFreeUnusedLibraries；結束時才真正終止 OLE。
void WINAPI AfxOleTermOrFreeLib(BOOL terminate, BOOL just_revoke) {
    static BOOL started;
    static DWORD last_free;
    if (terminate) {
        AfxOleTerm(just_revoke);
        return;
    }
    if (!started) {
        last_free = GetTickCount();
        started = TRUE;
    }
    if (GetTickCount() - last_free > 60000) {
        CoFreeUnusedLibraries();
        last_free = GetTickCount();
    }
}

// DLL 內的模組狀態假定宿主程式已初始化 OLE（need_term = -1）；否則初始化 OLE、掛上閒置／結束清理，
// 並為目前執行緒建立預設的訊息過濾器。
BOOL WINAPI AfxOleInit(void) {
    MfcThreadState *state = AfxGetThreadState();
    if (AfxGetModuleState()->dll) {
        state->need_term = -1;
        return TRUE;
    }
    if (FAILED(OleInitialize(NULL))) {
        AfxOleTerm(FALSE);
        return FALSE;
    }
    state->need_term = TRUE;
    MfcWinThread *thread = AfxGetThread();
    if (!thread)
        AfxThrowInvalidArgException();
    thread->ole_cleanup = AfxOleTermOrFreeLib;
    if (!thread->message_filter) {
        MfcOleMessageFilter *filter = MfcOleMessageFilterConstruct(mfc_allocate(sizeof(MfcOleMessageFilter)));
        thread->message_filter = filter;
        MfcOleMessageFilterRegister(filter);
    }
    return TRUE;
}

void WINAPI AfxOleTerm(BOOL just_revoke) {
    MfcOleDataSourceFlushClipboard();
    MfcOleObjectFactoryRevokeAll();
    AfxOleUnlockAllControls();
    if (just_revoke)
        return;
    MfcWinThread *thread = AfxGetThread();
    if (thread) {
        delete_cobject(thread->message_filter);
        thread->message_filter = NULL;
    }
    MfcThreadState *state = AfxGetThreadState();
    if (state->need_term == TRUE) {
        CoFreeUnusedLibraries();
        OleUninitialize();
        state->need_term = FALSE;
    }
}
