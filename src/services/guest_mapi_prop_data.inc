/* mapi32 CreateIProp：記憶體內的 IPropData（IMAPIProp 衍生）屬性物件。
   - 每個屬性 ID 只保留一筆；值以呼叫端提供的 ALLOCATEBUFFER 配置根緩衝區、ALLOCATEMORE 掛上資料，刪除或取代時以 FREEBUFFER 釋放。
     回傳給呼叫端的陣列（GetProps、GetPropList、問題陣列、名稱陣列等）同樣以這組配置器配置。
   - 每筆屬性有存取旗標：IPROP_READONLY／IPROP_READWRITE 與 IPROP_CLEAN／IPROP_DIRTY；SetProps／串流提交使屬性成為 DIRTY，
     SaveChanges 把全部屬性標成 CLEAN（屬性物件沒有後端儲存，KEEP_OPEN_READONLY 使物件轉為唯讀）。
   - PT_OBJECT 屬性只能由 HrAddObjProps 加入佔位，GetPropList 會列出；GetProps 明確要求時回傳 PT_ERROR／MAPI_E_NO_SUPPORT，
     不指定標籤時略過。OpenProperty 只提供 PT_BINARY／PT_STRING8／PT_UNICODE 的 IStream：內容不含結尾 NUL，Commit 後才寫回屬性。
   - 具名屬性：GetIDsFromNames（MAPI_CREATE）由 0x8000 起配發 ID；名稱比對 GUID、種類與數值／字串（字串區分大小寫）。
   - PT_STRING8 與 PT_UNICODE 依要求型別或 MAPI_UNICODE 以 CP_ACP 互轉（含多值）。
   - GetLastError 只描述本物件最近一次失敗的方法與錯誤碼；其他 HRESULT 傳回 NULL。
   - names_owner 不為 NULL 時（.msg 訊息的附件與內嵌訊息），具名屬性對應使用該物件（頂層訊息）的名稱表與鎖，並持有它一份參考；
     mandatory 為 .msg 的 PROPATTR_MANDATORY（SetAttribIMsgOnIStg 設定），這類屬性不可刪除（DeleteProps 回報 MAPI_E_NO_ACCESS）。
   - DeleteProps／MAPI_MOVE 刪除的屬性留下墓碑（deleted）：其他方法都當成不存在，HrGetPropAccess 不指定標籤時仍列出並回報
     存取值 0（文件要求），再次 SetProps／HrAddObjProps 同一 ID 時重用；SaveChanges 清除墓碑。 */
#include <mapiutil.h>

typedef struct PropDataItem {
    LPSPropValue value; /* PT_OBJECT 佔位與墓碑為 NULL */
    ULONG tag, access;
    BOOL deleted, mandatory;
} PropDataItem;

typedef struct PropDataName {
    GUID guid;
    ULONG kind;
    LONG number;
    WCHAR *text;
    ULONG id;
} PropDataName;

typedef struct PropData {
    IPropData iface;
    LONG references;
    CRITICAL_SECTION lock;
    LPALLOCATEBUFFER allocate;
    LPALLOCATEMORE more;
    LPFREEBUFFER release;
    ULONG access;
    PropDataItem *items;
    ULONG count, capacity;
    PropDataName *names;
    ULONG name_count, name_capacity;
    HRESULT last_error;
    const char *last_method;
    struct PropData *names_owner; /* 共用名稱表的物件（持有一份參考），NULL 為自己 */
    const char *component;        /* GetLastError 的元件名稱，NULL 為 IPropData（.msg 的 IMessage／IAttach 沿用本物件） */
} PropData;

enum { PROP_DATA_FIRST_NAMED = 0x8000, PROP_DATA_LAST_NAMED = 0xfffe };

static PropData *prop_data(IPropData *iface) { return (PropData *)iface; }
static PropData *prop_names_holder(PropData *d) { return d->names_owner ? d->names_owner : d; }

static HRESULT prop_result(PropData *d, const char *method, HRESULT hr)
{
    if (FAILED(hr)) {
        EnterCriticalSection(&d->lock);
        d->last_error = hr;
        d->last_method = method;
        LeaveCriticalSection(&d->lock);
    }
    return hr;
}

static BOOL prop_grow(void **array, ULONG *capacity, ULONG needed, ULONG width)
{
    if (needed <= *capacity) return TRUE;
    ULONG next = *capacity ? *capacity : 8, bytes;
    while (next < needed) {
        if (next > UINT32_MAX / 2) return FALSE;
        next *= 2;
    }
    if (!product(next, width, &bytes)) return FALSE;
    void *grown = *array ? HeapReAlloc(GetProcessHeap(), 0, *array, bytes) : HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!grown) return FALSE;
    *array = grown;
    *capacity = next;
    return TRUE;
}

/* 含墓碑的項目位置（同一 ID 只會有一筆） */
static ULONG prop_slot(const PropData *d, ULONG id)
{
    for (ULONG i = 0; i < d->count; ++i)
        if (PROP_ID(d->items[i].tag) == id) return i;
    return d->count;
}

/* 現存屬性的位置；不存在或已刪除傳回 d->count */
static ULONG prop_find(const PropData *d, ULONG id)
{
    const ULONG index = prop_slot(d, id);
    return index < d->count && !d->items[index].deleted ? index : d->count;
}

static BOOL prop_string_type(ULONG type) { type &= ~MV_FLAG; return type == PT_STRING8 || type == PT_UNICODE; }
static ULONG prop_string_as(ULONG type, BOOL wide) { return (type & MV_FLAG) | (wide ? PT_UNICODE : PT_STRING8); }

/* 刪除屬性：釋放值並留下墓碑 */
static void prop_remove(PropData *d, ULONG index)
{
    PropDataItem *item = &d->items[index];
    if (item->value) d->release(item->value);
    item->value = NULL;
    item->deleted = TRUE;
    item->mandatory = FALSE;
    item->access = IPROP_READWRITE | IPROP_DIRTY;
}

/* 呼叫時須持鎖。取得 ID 的項目（重用墓碑或新增）；回傳 NULL 表示記憶體不足 */
static PropDataItem *prop_claim(PropData *d, ULONG id)
{
    const ULONG index = prop_slot(d, id);
    if (index < d->count) return &d->items[index];
    if (!prop_grow((void **)&d->items, &d->capacity, d->count + 1, sizeof(*d->items))) return NULL;
    PropDataItem *item = &d->items[d->count++];
    *item = (PropDataItem){NULL, 0, IPROP_READWRITE | IPROP_DIRTY, TRUE, FALSE};
    return item;
}

/* 以物件配置器複製一個值（根緩衝區即 SPropValue 本身） */
static SCODE prop_store_value(PropData *d, const SPropValue *src, LPSPropValue *out)
{
    LPSPropValue root = NULL;
    SCODE sc = d->allocate(sizeof(SPropValue), (void **)&root);
    if (FAILED(sc)) return sc;
    if (!root) return MAPI_E_NOT_ENOUGH_MEMORY;
    sc = PropCopyMore(root, (LPSPropValue)src, d->more, root);
    if (FAILED(sc)) {
        d->release(root);
        return sc;
    }
    *out = root;
    return S_OK;
}

/* 呼叫時須持鎖。取代同 ID 的現有屬性（保留其唯讀／可寫位元）或新增（含重用墓碑），並標成 DIRTY。 */
static SCODE prop_put(PropData *d, LPSPropValue value)
{
    PropDataItem *item = prop_claim(d, PROP_ID(value->ulPropTag));
    if (!item) return MAPI_E_NOT_ENOUGH_MEMORY;
    if (item->value) d->release(item->value);
    item->access = item->deleted ? IPROP_READWRITE | IPROP_DIRTY : (item->access & (IPROP_READONLY | IPROP_READWRITE)) | IPROP_DIRTY;
    item->value = value;
    item->tag = value->ulPropTag;
    item->deleted = FALSE;
    return S_OK;
}

static SCODE prop_convert_text(const void *text, BOOL to_wide, LPALLOCATEMORE more, void *root, void **out)
{
    *out = NULL;
    if (!text) return S_OK;
    if (to_wide) {
        int n = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
        if (n <= 0) return MAPI_E_CALL_FAILED;
        WCHAR *wide = NULL;
        SCODE sc = more((ULONG)n * sizeof(WCHAR), root, (void **)&wide);
        if (FAILED(sc)) return sc;
        if (!wide || !MultiByteToWideChar(CP_ACP, 0, text, -1, wide, n)) return MAPI_E_CALL_FAILED;
        *out = wide;
    } else {
        int n = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
        if (n <= 0) return MAPI_E_CALL_FAILED;
        char *narrow = NULL;
        SCODE sc = more((ULONG)n, root, (void **)&narrow);
        if (FAILED(sc)) return sc;
        if (!narrow || !WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, n, NULL, NULL)) return MAPI_E_CALL_FAILED;
        *out = narrow;
    }
    return S_OK;
}

/* 把字串屬性轉成另一種字串型別，資料掛在 root 下 */
static SCODE prop_convert_string(const SPropValue *src, ULONG want, LPALLOCATEMORE more, void *root, SPropValue *dst)
{
    const BOOL to_wide = (want & ~MV_FLAG) == PT_UNICODE;
    dst->ulPropTag = PROP_TAG(want, PROP_ID(src->ulPropTag));
    dst->dwAlignPad = 0;
    if (!(want & MV_FLAG))
        return prop_convert_text(to_wide ? (const void *)src->Value.lpszA : (const void *)src->Value.lpszW, to_wide, more, root,
                                 to_wide ? (void **)&dst->Value.lpszW : (void **)&dst->Value.lpszA);
    const ULONG n = src->Value.MVszA.cValues;
    ULONG bytes;
    void **list = NULL;
    if (!product(n ? n : 1, sizeof(void *), &bytes)) return MAPI_E_NOT_ENOUGH_MEMORY;
    SCODE sc = more(bytes, root, (void **)&list);
    if (FAILED(sc)) return sc;
    if (!list) return MAPI_E_NOT_ENOUGH_MEMORY;
    for (ULONG i = 0; i < n; ++i) {
        const void *text = to_wide ? (const void *)src->Value.MVszA.lppszA[i] : (const void *)src->Value.MVszW.lppszW[i];
        sc = prop_convert_text(text, to_wide, more, root, &list[i]);
        if (FAILED(sc)) return sc;
    }
    dst->Value.MVszA.cValues = n;
    if (to_wide) dst->Value.MVszW.lppszW = (LPWSTR *)list;
    else dst->Value.MVszA.lppszA = (LPSTR *)list;
    return S_OK;
}

static void prop_error_value(SPropValue *dst, ULONG id, SCODE code)
{
    dst->ulPropTag = PROP_TAG(PT_ERROR, id);
    dst->dwAlignPad = 0;
    dst->Value.err = code;
}

/* 呼叫時須持鎖。依要求標籤輸出一筆值；回傳 TRUE 表示輸出的是 PT_ERROR。 */
static BOOL prop_value_out(PropData *d, ULONG requested, BOOL wide, void *root, SPropValue *dst, SCODE *fatal)
{
    const ULONG id = PROP_ID(requested), type = PROP_TYPE(requested);
    const ULONG index = prop_find(d, id);
    if (index == d->count) {
        prop_error_value(dst, id, MAPI_E_NOT_FOUND);
        return TRUE;
    }
    const PropDataItem *item = &d->items[index];
    if (!item->value) {
        prop_error_value(dst, id, MAPI_E_NO_SUPPORT);
        return TRUE;
    }
    const ULONG stored = PROP_TYPE(item->tag);
    ULONG want = type;
    if (type == PT_UNSPECIFIED) want = prop_string_type(stored) ? prop_string_as(stored, wide) : stored;
    SCODE sc;
    if (want == stored) {
        sc = PropCopyMore(dst, item->value, d->more, root);
    } else if (prop_string_type(stored) && prop_string_type(want) && (stored & MV_FLAG) == (want & MV_FLAG)) {
        sc = prop_convert_string(item->value, want, d->more, root, dst);
    } else {
        prop_error_value(dst, id, MAPI_E_NOT_FOUND);
        return TRUE;
    }
    if (FAILED(sc)) {
        *fatal = sc;
        prop_error_value(dst, id, sc);
        return TRUE;
    }
    return FALSE;
}

/* GetProps 本體；CopyTo／CopyProps 亦以此取得快照 */
static HRESULT prop_get(PropData *d, const SPropTagArray *tags, ULONG flags, ULONG *count, LPSPropValue *out)
{
    EnterCriticalSection(&d->lock);
    ULONG n = 0;
    if (tags) n = tags->cValues;
    else for (ULONG i = 0; i < d->count; ++i) n += d->items[i].value != NULL;
    ULONG bytes;
    LPSPropValue array = NULL;
    HRESULT hr = product(n ? n : 1, sizeof(SPropValue), &bytes) ? d->allocate(bytes, (void **)&array) : MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr) && !array) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    BOOL warning = FALSE;
    SCODE fatal = S_OK;
    const ULONG scan = tags ? n : d->count;
    for (ULONG i = 0, k = 0; SUCCEEDED(hr) && !FAILED(fatal) && i < scan; ++i) {
        ULONG requested;
        if (tags) requested = tags->aulPropTag[i];
        else if (!d->items[i].value) continue;
        else requested = PROP_TAG(PT_UNSPECIFIED, PROP_ID(d->items[i].tag));
        warning |= prop_value_out(d, requested, (flags & MAPI_UNICODE) != 0, array, &array[k++], &fatal);
    }
    LeaveCriticalSection(&d->lock);
    if (SUCCEEDED(hr) && FAILED(fatal)) hr = fatal;
    if (FAILED(hr) || !n) { /* 不指定標籤且沒有屬性時依文件傳回 NULL */
        if (array) d->release(array);
        if (FAILED(hr)) return hr;
        array = NULL;
    }
    *count = n;
    *out = array;
    return warning ? MAPI_W_ERRORS_RETURNED : S_OK;
}

/* 問題清單：先放在行程堆積，完成時再以物件配置器輸出 */
typedef struct PropProblems {
    SPropProblem *items;
    ULONG count, capacity;
} PropProblems;

static BOOL prop_problem(PropProblems *p, ULONG index, ULONG tag, SCODE code)
{
    if (!prop_grow((void **)&p->items, &p->capacity, p->count + 1, sizeof(*p->items))) return FALSE;
    p->items[p->count++] = (SPropProblem){index, tag, code};
    return TRUE;
}

/* 依方法的最終結果輸出問題陣列：失敗時依文件不輸出（呼叫端不會釋放），只丟棄暫存清單 */
static HRESULT prop_problems_out(PropData *d, PropProblems *p, HRESULT result, LPSPropProblemArray *out)
{
    HRESULT hr = result;
    if (out) {
        *out = NULL;
        if (p->count && SUCCEEDED(result)) {
            LPSPropProblemArray array = NULL;
            hr = d->allocate(CbNewSPropProblemArray(p->count), (void **)&array);
            if (SUCCEEDED(hr) && !array) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            if (SUCCEEDED(hr)) {
                array->cProblem = p->count;
                for (ULONG i = 0; i < p->count; ++i) array->aProblem[i] = p->items[i];
                *out = array;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, p->items);
    p->items = NULL;
    p->count = p->capacity = 0;
    return hr;
}

static BOOL prop_ole_iid(REFIID iid, DWORD number) { return storage_iid(iid, number); }

static HRESULT WINAPI prop_query(IPropData *iface, REFIID iid, void **out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!iid) return MAPI_E_INVALID_PARAMETER;
    if (!prop_ole_iid(iid, 0) && !prop_ole_iid(iid, 0x00020303) && !prop_ole_iid(iid, 0x0002031a)) return MAPI_E_INTERFACE_NOT_SUPPORTED;
    InterlockedIncrement(&prop_data(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI prop_addref(IPropData *iface)
{
    return (ULONG)InterlockedIncrement(&prop_data(iface)->references);
}

static ULONG WINAPI prop_release(IPropData *iface)
{
    PropData *d = prop_data(iface);
    LONG left = InterlockedDecrement(&d->references);
    if (left) return (ULONG)left;
    for (ULONG i = 0; i < d->count; ++i)
        if (d->items[i].value) d->release(d->items[i].value);
    for (ULONG i = 0; i < d->name_count; ++i) HeapFree(GetProcessHeap(), 0, d->names[i].text);
    HeapFree(GetProcessHeap(), 0, d->items);
    HeapFree(GetProcessHeap(), 0, d->names);
    DeleteCriticalSection(&d->lock);
    PropData *owner = d->names_owner;
    HeapFree(GetProcessHeap(), 0, d);
    if (owner) owner->iface.lpVtbl->Release(&owner->iface);
    return 0;
}

/* 物件的 GetLastError 共用：以物件配置器建立 MAPIERROR，元件名稱與「元件::方法 failed」皆為 ASCII，MAPI_UNICODE 時轉成寬字元 */
static HRESULT mapi_error_out(LPALLOCATEBUFFER allocate, LPALLOCATEMORE more, LPFREEBUFFER release, const char *component,
                              const char *method, HRESULT code, ULONG flags, LPMAPIERROR *out)
{
    char text[96];
    ULONG length = 0;
    const char *parts[] = {component, "::", method, " failed"};
    for (unsigned p = 0; p < sizeof(parts) / sizeof(parts[0]); ++p)
        for (const char *c = parts[p]; *c && length < sizeof(text) - 1; ++c) text[length++] = *c;
    text[length] = 0;
    ULONG component_length = 0;
    while (component[component_length]) ++component_length;
    LPMAPIERROR error = NULL;
    HRESULT hr = allocate(sizeof(MAPIERROR), (void **)&error);
    if (SUCCEEDED(hr) && !error) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    error->ulVersion = MAPI_ERROR_VERSION;
    error->ulLowLevelError = (ULONG)code;
    error->ulContext = 0;
    error->lpszComponent = NULL;
    error->lpszError = NULL;
    if (flags & MAPI_UNICODE) {
        hr = prop_convert_text(component, TRUE, more, error, (void **)&error->lpszComponent);
        if (SUCCEEDED(hr)) hr = prop_convert_text(text, TRUE, more, error, (void **)&error->lpszError);
    } else {
        hr = more(component_length + 1, error, (void **)&error->lpszComponent);
        if (SUCCEEDED(hr)) hr = more(length + 1, error, (void **)&error->lpszError);
        if (SUCCEEDED(hr) && (!error->lpszComponent || !error->lpszError)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            copy_bytes((BYTE *)error->lpszComponent, (const BYTE *)component, component_length + 1);
            copy_bytes((BYTE *)error->lpszError, (const BYTE *)text, length + 1);
        }
    }
    if (FAILED(hr)) {
        release(error);
        return hr;
    }
    *out = error;
    return S_OK;
}

static HRESULT WINAPI prop_last_error(IPropData *iface, HRESULT code, ULONG flags, LPMAPIERROR *out)
{
    PropData *d = prop_data(iface);
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (flags & ~MAPI_UNICODE) return MAPI_E_UNKNOWN_FLAGS;
    EnterCriticalSection(&d->lock);
    const char *method = FAILED(code) && code == d->last_error ? d->last_method : NULL;
    LeaveCriticalSection(&d->lock);
    if (!method) return S_OK;
    return mapi_error_out(d->allocate, d->more, d->release, d->component ? d->component : "IPropData", method, code, flags, out);
}

static HRESULT WINAPI prop_save(IPropData *iface, ULONG flags)
{
    PropData *d = prop_data(iface);
    if (flags & ~(KEEP_OPEN_READONLY | KEEP_OPEN_READWRITE | FORCE_SAVE | MAPI_DEFERRED_ERRORS))
        return prop_result(d, "SaveChanges", MAPI_E_UNKNOWN_FLAGS);
    if ((flags & KEEP_OPEN_READONLY) && (flags & KEEP_OPEN_READWRITE))
        return prop_result(d, "SaveChanges", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&d->lock);
    HRESULT hr = d->access == IPROP_READONLY ? MAPI_E_NO_ACCESS : S_OK;
    if (SUCCEEDED(hr)) {
        ULONG kept = 0;
        for (ULONG i = 0; i < d->count; ++i) {
            if (d->items[i].deleted) continue;
            d->items[kept] = d->items[i];
            d->items[kept++].access = (d->items[i].access & ~IPROP_DIRTY) | IPROP_CLEAN;
        }
        d->count = kept;
        if (flags & KEEP_OPEN_READONLY) d->access = IPROP_READONLY;
    }
    LeaveCriticalSection(&d->lock);
    return prop_result(d, "SaveChanges", hr);
}

/* cValues 的上限使 CbNewSPropTagArray 在 32 位元 size_t 也不溢位 */
static BOOL prop_bad_tags(const SPropTagArray *tags)
{
    return !tags || IsBadReadPtr(tags, sizeof(ULONG)) ||
           tags->cValues > (UINT32_MAX - offsetof(SPropTagArray, aulPropTag)) / sizeof(ULONG) ||
           IsBadReadPtr(tags, CbNewSPropTagArray(tags->cValues));
}

static HRESULT WINAPI prop_get_props(IPropData *iface, LPSPropTagArray tags, ULONG flags, ULONG *count, LPSPropValue *out)
{
    PropData *d = prop_data(iface);
    if (!count || !out) return prop_result(d, "GetProps", MAPI_E_INVALID_PARAMETER);
    *count = 0;
    *out = NULL;
    if (flags & ~MAPI_UNICODE) return prop_result(d, "GetProps", MAPI_E_UNKNOWN_FLAGS);
    if (tags && (prop_bad_tags(tags) || !tags->cValues)) return prop_result(d, "GetProps", MAPI_E_INVALID_PARAMETER);
    return prop_result(d, "GetProps", prop_get(d, tags, flags, count, out));
}

static HRESULT WINAPI prop_get_list(IPropData *iface, ULONG flags, LPSPropTagArray *out)
{
    PropData *d = prop_data(iface);
    if (!out) return prop_result(d, "GetPropList", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~MAPI_UNICODE) return prop_result(d, "GetPropList", MAPI_E_UNKNOWN_FLAGS);
    EnterCriticalSection(&d->lock);
    LPSPropTagArray tags = NULL;
    HRESULT hr = d->allocate(CbNewSPropTagArray(d->count), (void **)&tags);
    if (SUCCEEDED(hr) && !tags) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        tags->cValues = 0;
        for (ULONG i = 0; i < d->count; ++i) {
            if (d->items[i].deleted) continue;
            const ULONG type = PROP_TYPE(d->items[i].tag);
            tags->aulPropTag[tags->cValues++] = prop_string_type(type)
                ? PROP_TAG(prop_string_as(type, (flags & MAPI_UNICODE) != 0), PROP_ID(d->items[i].tag)) : d->items[i].tag;
        }
        *out = tags;
    }
    LeaveCriticalSection(&d->lock);
    return prop_result(d, "GetPropList", hr);
}

#include "guest_mapi_prop_stream.inc"

static HRESULT WINAPI prop_set_props(IPropData *iface, ULONG count, LPSPropValue props, LPSPropProblemArray *problems)
{
    PropData *d = prop_data(iface);
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return prop_result(d, "SetProps", MAPI_E_INVALID_PARAMETER);
        *problems = NULL;
    }
    /* 文件：cValues 不可為 0、不可含 PT_OBJECT；PT_NULL 與 PT_ERROR 忽略。值的指標以非嚴格走訪檢查（允許空二進位值） */
    struct Walk walk = {.op = PACKED_BYTES};
    if (!count || count > INT32_MAX || !walk_array(&walk, (int)count, props, 0))
        return prop_result(d, "SetProps", MAPI_E_INVALID_PARAMETER);
    for (ULONG i = 0; i < count; ++i) {
        const ULONG type = PROP_TYPE(props[i].ulPropTag);
        if (type == PT_OBJECT || ((type & MV_FLAG) && !props[i].Value.MVi.cValues))
            return prop_result(d, "SetProps", MAPI_E_INVALID_PARAMETER);
    }
    PropProblems list = {0};
    HRESULT hr = S_OK;
    EnterCriticalSection(&d->lock);
    if (d->access == IPROP_READONLY) hr = MAPI_E_NO_ACCESS;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        const ULONG type = PROP_TYPE(props[i].ulPropTag);
        SCODE problem = S_OK;
        if (type == PT_NULL || type == PT_ERROR) continue; /* PR_NULL 等佔位與錯誤值略過 */
        if (type == PT_UNSPECIFIED) problem = MAPI_E_INVALID_TYPE;
        else {
            const ULONG index = prop_find(d, PROP_ID(props[i].ulPropTag));
            if (index < d->count && (d->items[index].access & IPROP_READONLY)) problem = MAPI_E_NO_ACCESS;
        }
        if (problem != S_OK) {
            if (!prop_problem(&list, i, props[i].ulPropTag, problem)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            continue;
        }
        LPSPropValue value = NULL;
        hr = prop_store_value(d, &props[i], &value);
        if (SUCCEEDED(hr)) {
            hr = prop_put(d, value);
            if (FAILED(hr)) d->release(value);
        }
    }
    LeaveCriticalSection(&d->lock);
    return prop_result(d, "SetProps", prop_problems_out(d, &list, hr, problems));
}

static BOOL prop_tag_matches(ULONG stored, ULONG requested)
{
    const ULONG type = PROP_TYPE(requested), have = PROP_TYPE(stored);
    if (PROP_ID(stored) != PROP_ID(requested)) return FALSE;
    return type == PT_UNSPECIFIED || type == have ||
           (prop_string_type(type) && prop_string_type(have) && (type & MV_FLAG) == (have & MV_FLAG));
}

static HRESULT WINAPI prop_delete_props(IPropData *iface, LPSPropTagArray tags, LPSPropProblemArray *problems)
{
    PropData *d = prop_data(iface);
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return prop_result(d, "DeleteProps", MAPI_E_INVALID_PARAMETER);
        *problems = NULL;
    }
    if (prop_bad_tags(tags)) return prop_result(d, "DeleteProps", MAPI_E_INVALID_PARAMETER);
    PropProblems list = {0};
    HRESULT hr = S_OK;
    EnterCriticalSection(&d->lock);
    if (d->access == IPROP_READONLY) hr = MAPI_E_NO_ACCESS;
    for (ULONG i = 0; SUCCEEDED(hr) && i < tags->cValues; ++i) {
        const ULONG tag = tags->aulPropTag[i];
        const ULONG index = prop_find(d, PROP_ID(tag));
        SCODE problem = S_OK;
        if (index == d->count || !prop_tag_matches(d->items[index].tag, tag)) problem = MAPI_E_NOT_FOUND;
        else if ((d->items[index].access & IPROP_READONLY) || d->items[index].mandatory) problem = MAPI_E_NO_ACCESS;
        if (problem != S_OK) {
            if (!prop_problem(&list, i, tag, problem)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        } else {
            prop_remove(d, index);
        }
    }
    LeaveCriticalSection(&d->lock);
    return prop_result(d, "DeleteProps", prop_problems_out(d, &list, hr, problems));
}

static BOOL prop_listed(const SPropTagArray *tags, ULONG id)
{
    if (!tags) return FALSE;
    for (ULONG i = 0; i < tags->cValues; ++i)
        if (PROP_ID(tags->aulPropTag[i]) == id) return TRUE;
    return FALSE;
}

/* CopyTo／CopyProps 共用的旗標、目的物件與介面識別碼檢查（文件：lpInterface 與 lpDestObj 不可為 NULL） */
static HRESULT prop_copy_arguments(LPCIID iface_id, LPVOID destination, ULONG flags)
{
    if (flags & ~(MAPI_MOVE | MAPI_NOREPLACE | MAPI_DIALOG | MAPI_DECLINE_OK)) return MAPI_E_UNKNOWN_FLAGS;
    if (!iface_id || IsBadReadPtr(iface_id, sizeof(IID))) return MAPI_E_INVALID_PARAMETER;
    if (!destination || IsBadReadPtr(destination, sizeof(void *))) return MAPI_E_INVALID_PARAMETER;
    return S_OK;
}

static const PropDataName *prop_name_of(const PropData *d, ULONG id);

/* CopyTo／CopyProps：具名屬性（ID ≥ 0x8000）依來源名稱表換成目的物件的 ID（目的端 GetIDsFromNames(MAPI_CREATE)），
   同一名稱表時得到相同 ID。來源沒有名稱的 ID 原樣複製。無法對應者把值標成 PT_ERROR（之後略過），
   並以快照順序為索引記入問題。名稱字串由名稱表持有到物件釋放為止，所以可在鎖外交給目的物件。 */
static HRESULT prop_copy_names(PropData *d, LPMAPIPROP target, LPSPropValue values, ULONG count, PropProblems *list)
{
    ULONG wanted = 0;
    for (ULONG i = 0; i < count; ++i)
        if (PROP_TYPE(values[i].ulPropTag) != PT_ERROR && PROP_ID(values[i].ulPropTag) >= PROP_DATA_FIRST_NAMED) ++wanted;
    if (!wanted) return S_OK;
    ULONG *slots = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)wanted * sizeof(ULONG));
    MAPINAMEID *names = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)wanted * sizeof(MAPINAMEID));
    GUID *guids = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)wanted * sizeof(GUID));
    LPMAPINAMEID *pointers = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)wanted * sizeof(LPMAPINAMEID));
    HRESULT hr = slots && names && guids && pointers ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    ULONG n = 0;
    if (SUCCEEDED(hr)) {
        PropData *holder = prop_names_holder(d);
        EnterCriticalSection(&holder->lock);
        for (ULONG i = 0; i < count; ++i) {
            const ULONG tag = values[i].ulPropTag;
            if (PROP_TYPE(tag) == PT_ERROR || PROP_ID(tag) < PROP_DATA_FIRST_NAMED) continue;
            const PropDataName *name = prop_name_of(holder, PROP_ID(tag));
            if (!name) continue;
            guids[n] = name->guid;
            names[n].lpguid = &guids[n];
            names[n].ulKind = name->kind;
            if (name->kind == MNID_ID) names[n].Kind.lID = name->number;
            else names[n].Kind.lpwstrName = name->text;
            pointers[n] = &names[n];
            slots[n++] = i;
        }
        LeaveCriticalSection(&holder->lock);
    }
    if (SUCCEEDED(hr) && n) {
        LPSPropTagArray ids = NULL;
        const HRESULT got = target->lpVtbl->GetIDsFromNames(target, n, pointers, MAPI_CREATE, &ids);
        for (ULONG k = 0; SUCCEEDED(hr) && k < n; ++k) {
            const ULONG i = slots[k], tag = values[i].ulPropTag;
            if (SUCCEEDED(got) && ids && k < ids->cValues && PROP_TYPE(ids->aulPropTag[k]) != PT_ERROR && PROP_ID(ids->aulPropTag[k])) {
                values[i].ulPropTag = PROP_TAG(PROP_TYPE(tag), PROP_ID(ids->aulPropTag[k]));
            } else {
                if (!prop_problem(list, i, tag, FAILED(got) ? got : MAPI_E_NOT_FOUND)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
                values[i].ulPropTag = PROP_TAG(PT_ERROR, PROP_ID(tag));
                values[i].Value.err = MAPI_E_NOT_FOUND;
            }
        }
        if (ids) MAPIFreeBuffer(ids);
    }
    HeapFree(GetProcessHeap(), 0, slots);
    HeapFree(GetProcessHeap(), 0, names);
    HeapFree(GetProcessHeap(), 0, guids);
    HeapFree(GetProcessHeap(), 0, pointers);
    return hr;
}

/* CopyTo／CopyProps 共用：快照本物件的值，交給目的 IMAPIProp::SetProps。include 為 NULL 時複製全部（扣除 exclude）。
   問題陣列的 ulIndex：來源沒有的屬性為 lpIncludeProps 的索引；具名屬性無法對應者為快照順序；
   目的物件回報者與 MAPI_MOVE 無法刪除者為本次寫入值的順序。 */
static HRESULT prop_copy(PropData *d, const SPropTagArray *include, const SPropTagArray *exclude,
                         LPMAPIPROGRESS progress, LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    if (problems) *problems = NULL;
    const HRESULT checked_arguments = prop_copy_arguments(iface_id, destination, flags);
    if (FAILED(checked_arguments)) return checked_arguments;
    IUnknown *unknown = destination;
    IUnknown *checked = NULL;
    HRESULT queried = unknown->lpVtbl->QueryInterface(unknown, iface_id, (void **)&checked);
    if (FAILED(queried) || !checked) return MAPI_E_INTERFACE_NOT_SUPPORTED;
    checked->lpVtbl->Release(checked);
    static const GUID mapi_prop_id = {0x00020303, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
    LPMAPIPROP target = NULL;
    if (FAILED(unknown->lpVtbl->QueryInterface(unknown, &mapi_prop_id, (void **)&target)) || !target)
        return MAPI_E_INTERFACE_NOT_SUPPORTED;
    if ((void *)target == (void *)&d->iface) {
        target->lpVtbl->Release(target);
        return MAPI_E_NO_ACCESS;
    }
    PropProblems list = {0};
    LPSPropTagArray tags = NULL;
    HRESULT hr = S_OK;
    /* 1. 要複製的標籤（依儲存型別），CopyProps 指定但不存在者記為 MAPI_E_NOT_FOUND */
    EnterCriticalSection(&d->lock);
    if ((flags & MAPI_MOVE) && d->access == IPROP_READONLY) hr = MAPI_E_NO_ACCESS;
    if (SUCCEEDED(hr)) {
        const ULONG most = include ? include->cValues : d->count;
        hr = d->allocate(CbNewSPropTagArray(most), (void **)&tags);
        if (SUCCEEDED(hr) && !tags) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    if (SUCCEEDED(hr)) {
        tags->cValues = 0;
        if (include) {
            for (ULONG i = 0; SUCCEEDED(hr) && i < include->cValues; ++i) {
                const ULONG index = prop_find(d, PROP_ID(include->aulPropTag[i]));
                if (index == d->count || !d->items[index].value || !prop_tag_matches(d->items[index].tag, include->aulPropTag[i])) {
                    if (!prop_problem(&list, i, include->aulPropTag[i], MAPI_E_NOT_FOUND)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
                } else if (!prop_listed(tags, PROP_ID(d->items[index].tag))) {
                    tags->aulPropTag[tags->cValues++] = d->items[index].tag;
                }
            }
        } else {
            for (ULONG i = 0; i < d->count; ++i)
                if (d->items[i].value && !prop_listed(exclude, PROP_ID(d->items[i].tag)))
                    tags->aulPropTag[tags->cValues++] = d->items[i].tag;
        }
    }
    LeaveCriticalSection(&d->lock);
    ULONG count = 0;
    LPSPropValue values = NULL;
    if (SUCCEEDED(hr) && tags->cValues) {
        hr = prop_get(d, tags, 0, &count, &values);
        if (hr == MAPI_W_ERRORS_RETURNED) hr = S_OK; /* 期間被刪除者在下方略過 */
    }
    /* 1b. 具名屬性換成目的物件的 ID；tags 保留來源標籤供 MAPI_MOVE 刪除 */
    if (SUCCEEDED(hr) && count) hr = prop_copy_names(d, target, values, count, &list);
    /* 2. MAPI_NOREPLACE：略過目的已有的屬性（以 PT_UNSPECIFIED 查詢，只有 MAPI_E_NOT_FOUND 視為不存在；
          其他 PT_ERROR 如大型值的 MAPI_E_NOT_ENOUGH_MEMORY 表示屬性存在）；並移除快照期間消失（PT_ERROR）的值 */
    LPSPropValue existing = NULL;
    ULONG existing_count = 0;
    if (SUCCEEDED(hr) && count && (flags & MAPI_NOREPLACE)) {
        LPSPropTagArray query = NULL;
        hr = d->allocate(CbNewSPropTagArray(count), (void **)&query);
        if (SUCCEEDED(hr) && !query) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            query->cValues = count;
            for (ULONG i = 0; i < count; ++i) query->aulPropTag[i] = PROP_TAG(PT_UNSPECIFIED, PROP_ID(values[i].ulPropTag));
            HRESULT got = target->lpVtbl->GetProps(target, query, 0, &existing_count, &existing);
            if (FAILED(got)) hr = got;
            d->release(query);
        }
    }
    ULONG kept = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        if (PROP_TYPE(values[i].ulPropTag) == PT_ERROR) continue;
        if (existing && i < existing_count &&
            !(PROP_TYPE(existing[i].ulPropTag) == PT_ERROR && existing[i].Value.err == MAPI_E_NOT_FOUND)) continue;
        values[kept] = values[i];
        tags->aulPropTag[kept++] = tags->aulPropTag[i];
    }
    if (existing) MAPIFreeBuffer(existing);
    /* 3. 寫入目的物件；問題陣列的索引改指向本次複製的標籤順序 */
    LPSPropProblemArray target_problems = NULL;
    if (SUCCEEDED(hr) && kept) {
        hr = target->lpVtbl->SetProps(target, kept, values, &target_problems);
        if (SUCCEEDED(hr)) hr = S_OK;
    }
    if (target_problems) {
        for (ULONG i = 0; SUCCEEDED(hr) && i < target_problems->cProblem; ++i)
            if (!prop_problem(&list, target_problems->aProblem[i].ulIndex, target_problems->aProblem[i].ulPropTag,
                              target_problems->aProblem[i].scode)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    /* 4. MAPI_MOVE：刪除已成功寫入且可寫的來源屬性 */
    if (SUCCEEDED(hr) && (flags & MAPI_MOVE)) {
        EnterCriticalSection(&d->lock);
        for (ULONG i = 0; SUCCEEDED(hr) && i < kept; ++i) {
            BOOL failed = FALSE;
            for (ULONG k = 0; target_problems && k < target_problems->cProblem && !failed; ++k)
                failed = target_problems->aProblem[k].ulIndex == i;
            if (failed) continue;
            const ULONG index = prop_find(d, PROP_ID(tags->aulPropTag[i]));
            if (index == d->count) continue;
            if ((d->items[index].access & IPROP_READONLY) || d->items[index].mandatory) { /* 必要屬性不可刪除 */
                if (!prop_problem(&list, i, tags->aulPropTag[i], MAPI_E_NO_ACCESS)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            } else {
                prop_remove(d, index);
            }
        }
        LeaveCriticalSection(&d->lock);
    }
    if (target_problems) MAPIFreeBuffer(target_problems);
    if (SUCCEEDED(hr) && (flags & MAPI_DIALOG) && progress) {
        ULONG max = 1000;
        if (FAILED(progress->lpVtbl->GetMax(progress, &max)) || !max) max = 1000;
        progress->lpVtbl->Progress(progress, max, kept, kept);
    }
    if (values) d->release(values);
    if (tags) d->release(tags);
    target->lpVtbl->Release(target);
    return prop_problems_out(d, &list, hr, problems);
}

static HRESULT WINAPI prop_copy_to(IPropData *iface, ULONG excluded_count, LPCIID excluded, LPSPropTagArray exclude, ULONG ui,
                                   LPMAPIPROGRESS progress, LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    PropData *d = prop_data(iface);
    (void)ui;
    ULONG excluded_bytes;
    if (excluded_count && (!excluded || !product(excluded_count, sizeof(IID), &excluded_bytes) || IsBadReadPtr(excluded, excluded_bytes)))
        return prop_result(d, "CopyTo", MAPI_E_INVALID_PARAMETER);
    if (exclude && (prop_bad_tags(exclude) || !exclude->cValues)) return prop_result(d, "CopyTo", MAPI_E_INVALID_PARAMETER);
    if (problems) *problems = NULL;
    const HRESULT checked_arguments = prop_copy_arguments(iface_id, destination, flags);
    if (FAILED(checked_arguments)) return prop_result(d, "CopyTo", checked_arguments);
    /* 排除某介面只連帶排除其衍生介面：排除 IUnknown 或 IMAPIProp 才是排除全部已知介面（MAPI_E_INTERFACE_NOT_SUPPORTED）；
       只排除 IMAPIPropData 時屬性都屬 IMAPIProp 層級，照常複製 */
    for (ULONG i = 0; i < excluded_count; ++i)
        if (prop_ole_iid(&excluded[i], 0) || prop_ole_iid(&excluded[i], 0x00020303))
            return prop_result(d, "CopyTo", MAPI_E_INTERFACE_NOT_SUPPORTED);
    return prop_result(d, "CopyTo", prop_copy(d, NULL, exclude, progress, iface_id, destination, flags, problems));
}

static HRESULT WINAPI prop_copy_props(IPropData *iface, LPSPropTagArray include, ULONG ui, LPMAPIPROGRESS progress,
                                      LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    PropData *d = prop_data(iface);
    (void)ui;
    if (prop_bad_tags(include)) return prop_result(d, "CopyProps", MAPI_E_INVALID_PARAMETER); /* 文件：不可為 NULL */
    return prop_result(d, "CopyProps", prop_copy(d, include, NULL, progress, iface_id, destination, flags, problems));
}

#include "guest_mapi_prop_names.inc"

static HRESULT WINAPI prop_set_object_access(IPropData *iface, ULONG access)
{
    PropData *d = prop_data(iface);
    if (access != IPROP_READONLY && access != IPROP_READWRITE) return prop_result(d, "HrSetObjAccess", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&d->lock);
    d->access = access;
    LeaveCriticalSection(&d->lock);
    return S_OK;
}

static BOOL prop_valid_access(ULONG access)
{
    const ULONG mode = access & (IPROP_READONLY | IPROP_READWRITE), state = access & (IPROP_CLEAN | IPROP_DIRTY);
    return !(access & ~(IPROP_READONLY | IPROP_READWRITE | IPROP_CLEAN | IPROP_DIRTY)) &&
           (mode == IPROP_READONLY || mode == IPROP_READWRITE) && (state == IPROP_CLEAN || state == IPROP_DIRTY);
}

static HRESULT WINAPI prop_set_access(IPropData *iface, LPSPropTagArray tags, ULONG *access)
{
    PropData *d = prop_data(iface);
    ULONG access_bytes = 0;
    if (prop_bad_tags(tags) || (tags->cValues && (!access || !product(tags->cValues, sizeof(ULONG), &access_bytes) ||
                                                   IsBadReadPtr(access, access_bytes))))
        return prop_result(d, "HrSetPropAccess", MAPI_E_INVALID_PARAMETER);
    for (ULONG i = 0; i < tags->cValues; ++i)
        if (!prop_valid_access(access[i])) return prop_result(d, "HrSetPropAccess", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&d->lock);
    HRESULT hr = d->access == IPROP_READONLY ? MAPI_E_NO_ACCESS : S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < tags->cValues; ++i) {
        const ULONG index = prop_find(d, PROP_ID(tags->aulPropTag[i]));
        if (index < d->count) d->items[index].access = access[i];
    }
    LeaveCriticalSection(&d->lock);
    return prop_result(d, "HrSetPropAccess", hr);
}

static HRESULT WINAPI prop_get_access(IPropData *iface, LPSPropTagArray *tags_inout, ULONG **access_out)
{
    PropData *d = prop_data(iface);
    if (!tags_inout || !access_out || IsBadWritePtr(tags_inout, sizeof(*tags_inout)) || IsBadWritePtr(access_out, sizeof(*access_out)))
        return prop_result(d, "HrGetPropAccess", MAPI_E_INVALID_PARAMETER);
    LPSPropTagArray tags = *tags_inout;
    *access_out = NULL;
    if (tags && prop_bad_tags(tags)) return prop_result(d, "HrGetPropAccess", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&d->lock);
    LPSPropTagArray made = NULL;
    HRESULT hr = S_OK;
    if (!tags) {
        hr = d->allocate(CbNewSPropTagArray(d->count), (void **)&made);
        if (SUCCEEDED(hr) && !made) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            made->cValues = d->count;
            for (ULONG i = 0; i < d->count; ++i) made->aulPropTag[i] = d->items[i].tag;
            tags = made;
        }
    }
    ULONG *access = NULL;
    if (SUCCEEDED(hr)) {
        ULONG access_bytes = 0;
        hr = product(tags->cValues ? tags->cValues : 1, sizeof(ULONG), &access_bytes) ? d->allocate(access_bytes, (void **)&access)
                                                                                     : MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr) && !access) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    if (SUCCEEDED(hr)) {
        for (ULONG i = 0; i < tags->cValues; ++i) {
            const ULONG index = prop_find(d, PROP_ID(tags->aulPropTag[i]));
            /* 不存在與已刪除（墓碑，不指定標籤時也列出）的屬性依文件回報 0 */
            access[i] = index < d->count && prop_tag_matches(d->items[index].tag, tags->aulPropTag[i]) ? d->items[index].access : 0;
        }
    }
    LeaveCriticalSection(&d->lock);
    if (FAILED(hr)) {
        if (made) d->release(made);
        return prop_result(d, "HrGetPropAccess", hr);
    }
    if (made) *tags_inout = made;
    *access_out = access;
    return S_OK;
}

static HRESULT WINAPI prop_add_objects(IPropData *iface, LPSPropTagArray tags, LPSPropProblemArray *problems)
{
    PropData *d = prop_data(iface);
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return prop_result(d, "HrAddObjProps", MAPI_E_INVALID_PARAMETER);
        *problems = NULL;
    }
    if (prop_bad_tags(tags)) return prop_result(d, "HrAddObjProps", MAPI_E_INVALID_PARAMETER);
    for (ULONG i = 0; i < tags->cValues; ++i)
        if (PROP_TYPE(tags->aulPropTag[i]) != PT_OBJECT) return prop_result(d, "HrAddObjProps", MAPI_E_INVALID_TYPE);
    PropProblems list = {0};
    HRESULT hr = S_OK;
    EnterCriticalSection(&d->lock);
    if (d->access == IPROP_READONLY) hr = MAPI_E_NO_ACCESS;
    for (ULONG i = 0; SUCCEEDED(hr) && i < tags->cValues; ++i) {
        PropDataItem *item = prop_claim(d, PROP_ID(tags->aulPropTag[i]));
        if (!item) {
            hr = MAPI_E_NOT_ENOUGH_MEMORY;
            break;
        }
        if (!item->deleted && (item->access & IPROP_READONLY)) {
            if (!prop_problem(&list, i, tags->aulPropTag[i], MAPI_E_NO_ACCESS)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            continue;
        }
        if (item->value) d->release(item->value);
        item->access = item->deleted ? IPROP_READWRITE | IPROP_DIRTY : (item->access & (IPROP_READONLY | IPROP_READWRITE)) | IPROP_DIRTY;
        item->value = NULL;
        item->tag = tags->aulPropTag[i];
        item->deleted = FALSE;
    }
    LeaveCriticalSection(&d->lock);
    const BOOL partial = list.count != 0;
    hr = prop_problems_out(d, &list, hr, problems);
    if (FAILED(hr)) return prop_result(d, "HrAddObjProps", hr);
    return partial ? MAPI_W_PARTIAL_COMPLETION : S_OK;
}

static IPropDataVtbl prop_data_vtable = {
    prop_query, prop_addref, prop_release, prop_last_error, prop_save, prop_get_props, prop_get_list, prop_open_property,
    prop_set_props, prop_delete_props, prop_copy_to, prop_copy_props, prop_names_from_ids, prop_ids_from_names,
    prop_set_object_access, prop_set_access, prop_get_access, prop_add_objects,
};

SCODE WINAPI CreateIProp(LPCIID iface_id, ALLOCATEBUFFER *allocate, ALLOCATEMORE *more, FREEBUFFER *release, LPVOID reserved,
                         LPPROPDATA *out)
{
    (void)reserved;
    if (!out || IsBadWritePtr(out, sizeof(*out))) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!allocate || !more || !release) return MAPI_E_INVALID_PARAMETER;
    if (iface_id && !prop_ole_iid(iface_id, 0x0002031a) && !prop_ole_iid(iface_id, 0x00020303) && !prop_ole_iid(iface_id, 0))
        return MAPI_E_INTERFACE_NOT_SUPPORTED;
    PropData *d = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*d));
    if (!d) return MAPI_E_NOT_ENOUGH_MEMORY;
    d->iface.lpVtbl = &prop_data_vtable;
    d->references = 1;
    InitializeCriticalSection(&d->lock);
    d->allocate = allocate;
    d->more = more;
    d->release = release;
    d->access = IPROP_READWRITE;
    *out = &d->iface;
    return S_OK;
}
