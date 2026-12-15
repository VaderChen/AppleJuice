/* IPropData 的具名屬性對應（由 guest_mapi_prop_data.inc 包含）。GetIDsFromNames 以 MAPI_CREATE 依序配發 0x8000～0xFFFE，
   配發後不回收；名稱以 GUID、種類（MNID_ID／MNID_STRING）與數值或字串（區分大小寫）比對。回傳的陣列以物件配置器配置，
   GetNamesFromIDs 的每個 MAPINAMEID 及其 GUID、字串都掛在名稱陣列下，呼叫端以一次 FREEBUFFER 釋放。 */
static BOOL prop_same_guid(const GUID *a, const GUID *b)
{
    const BYTE *x = (const BYTE *)a, *y = (const BYTE *)b;
    for (unsigned i = 0; i < sizeof(GUID); ++i)
        if (x[i] != y[i]) return FALSE;
    return TRUE;
}

static BOOL prop_name_matches(const PropDataName *n, const MAPINAMEID *name)
{
    if (n->kind != name->ulKind || !prop_same_guid(&n->guid, name->lpguid)) return FALSE;
    if (n->kind == MNID_ID) return n->number == name->Kind.lID;
    const WCHAR *a = n->text, *b = name->Kind.lpwstrName;
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

/* 呼叫時須持鎖 */
static const PropDataName *prop_name_of(const PropData *d, ULONG id)
{
    if (id < PROP_DATA_FIRST_NAMED || id - PROP_DATA_FIRST_NAMED >= d->name_count) return NULL;
    return &d->names[id - PROP_DATA_FIRST_NAMED];
}

/* 呼叫時須持鎖。新增一筆對應，傳回配發的 ID；失敗傳回 0 並設定 *hr（ID 用盡依文件為 MAPI_E_TOO_BIG） */
static ULONG prop_name_add(PropData *d, const MAPINAMEID *name, HRESULT *hr)
{
    if (d->name_count > PROP_DATA_LAST_NAMED - PROP_DATA_FIRST_NAMED) {
        *hr = MAPI_E_TOO_BIG;
        return 0;
    }
    if (!prop_grow((void **)&d->names, &d->name_capacity, d->name_count + 1, sizeof(*d->names))) {
        *hr = MAPI_E_NOT_ENOUGH_MEMORY;
        return 0;
    }
    PropDataName entry = {.guid = *name->lpguid, .kind = name->ulKind, .id = PROP_DATA_FIRST_NAMED + d->name_count};
    if (name->ulKind == MNID_ID) {
        entry.number = name->Kind.lID;
    } else {
        ULONG length = (ULONG)lstrlenW(name->Kind.lpwstrName) + 1;
        entry.text = HeapAlloc(GetProcessHeap(), 0, length * sizeof(WCHAR));
        if (!entry.text) {
            *hr = MAPI_E_NOT_ENOUGH_MEMORY;
            return 0;
        }
        copy_bytes((BYTE *)entry.text, (const BYTE *)name->Kind.lpwstrName, length * sizeof(WCHAR));
    }
    d->names[d->name_count++] = entry;
    return entry.id;
}

static HRESULT WINAPI prop_ids_from_names(IPropData *iface, ULONG count, LPMAPINAMEID *names, ULONG flags, LPSPropTagArray *out)
{
    PropData *d = prop_data(iface);
    if (!out) return prop_result(d, "GetIDsFromNames", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~MAPI_CREATE) return prop_result(d, "GetIDsFromNames", MAPI_E_UNKNOWN_FLAGS);
    /* 文件：MAPI_CREATE 時必須指定名稱；不指定名稱只用於列出全部對應 */
    if ((flags & MAPI_CREATE) && (!count || !names)) return prop_result(d, "GetIDsFromNames", MAPI_E_INVALID_PARAMETER);
    if (count && (!names || FBadRglpNameID(names, count))) return prop_result(d, "GetIDsFromNames", MAPI_E_INVALID_PARAMETER);
    for (ULONG i = 0; i < count; ++i)
        if (names[i]->ulKind != MNID_ID && names[i]->ulKind != MNID_STRING) return prop_result(d, "GetIDsFromNames", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&d->lock);
    HRESULT hr = count && (flags & MAPI_CREATE) && d->access == IPROP_READONLY ? MAPI_E_NO_ACCESS : S_OK;
    LeaveCriticalSection(&d->lock);
    PropData *h = prop_names_holder(d); /* 附件與內嵌訊息使用頂層訊息的名稱表 */
    EnterCriticalSection(&h->lock);
    const ULONG n = count ? count : h->name_count; /* 0 個名稱：列出全部已配發的 ID */
    LPSPropTagArray tags = NULL;
    if (SUCCEEDED(hr)) {
        hr = d->allocate(CbNewSPropTagArray(n), (void **)&tags);
        if (SUCCEEDED(hr) && !tags) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    BOOL warning = FALSE;
    if (SUCCEEDED(hr)) {
        tags->cValues = n;
        for (ULONG i = 0; i < n && SUCCEEDED(hr); ++i) {
            if (!count) {
                tags->aulPropTag[i] = PROP_TAG(PT_UNSPECIFIED, h->names[i].id);
                continue;
            }
            ULONG id = 0;
            for (ULONG k = 0; k < h->name_count && !id; ++k)
                if (prop_name_matches(&h->names[k], names[i])) id = h->names[k].id;
            if (!id && (flags & MAPI_CREATE)) id = prop_name_add(h, names[i], &hr);
            if (id) tags->aulPropTag[i] = PROP_TAG(PT_UNSPECIFIED, id);
            else {
                tags->aulPropTag[i] = PROP_TAG(PT_ERROR, 0);
                warning = TRUE;
            }
        }
    }
    LeaveCriticalSection(&h->lock);
    if (FAILED(hr)) {
        if (tags) d->release(tags);
        return prop_result(d, "GetIDsFromNames", hr);
    }
    *out = tags;
    return warning ? MAPI_W_ERRORS_RETURNED : S_OK;
}

static BOOL prop_name_listed(const PropDataName *n, const GUID *set, ULONG flags)
{
    if (set && !prop_same_guid(&n->guid, set)) return FALSE;
    if (n->kind == MNID_ID) return !(flags & MAPI_NO_IDS);
    return !(flags & MAPI_NO_STRINGS);
}

static HRESULT WINAPI prop_names_from_ids(IPropData *iface, LPSPropTagArray *tags_inout, LPGUID set, ULONG flags, ULONG *count,
                                          LPMAPINAMEID **out)
{
    PropData *d = prop_data(iface);
    if (!tags_inout || !count || !out || IsBadWritePtr(tags_inout, sizeof(*tags_inout)))
        return prop_result(d, "GetNamesFromIDs", MAPI_E_INVALID_PARAMETER);
    *count = 0;
    *out = NULL;
    if (flags & ~(MAPI_NO_IDS | MAPI_NO_STRINGS)) return prop_result(d, "GetNamesFromIDs", MAPI_E_UNKNOWN_FLAGS);
    if (set && IsBadReadPtr(set, sizeof(GUID))) return prop_result(d, "GetNamesFromIDs", MAPI_E_INVALID_PARAMETER);
    LPSPropTagArray tags = *tags_inout;
    if (tags && (prop_bad_tags(tags) || !tags->cValues)) return prop_result(d, "GetNamesFromIDs", MAPI_E_INVALID_PARAMETER);
    PropData *h = prop_names_holder(d);
    EnterCriticalSection(&h->lock);
    HRESULT hr = S_OK;
    LPSPropTagArray made = NULL;
    if (!tags) { /* 列出（指定屬性集內、符合種類篩選的）全部對應 */
        ULONG listed = 0;
        for (ULONG i = 0; i < h->name_count; ++i) listed += prop_name_listed(&h->names[i], set, flags);
        hr = d->allocate(CbNewSPropTagArray(listed), (void **)&made);
        if (SUCCEEDED(hr) && !made) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            made->cValues = 0;
            for (ULONG i = 0; i < h->name_count; ++i)
                if (prop_name_listed(&h->names[i], set, flags)) made->aulPropTag[made->cValues++] = PROP_TAG(PT_UNSPECIFIED, h->names[i].id);
            tags = made;
        }
    }
    LPMAPINAMEID *array = NULL;
    ULONG bytes = 0;
    if (SUCCEEDED(hr)) {
        hr = product(tags->cValues ? tags->cValues : 1, sizeof(LPMAPINAMEID), &bytes) ? d->allocate(bytes, (void **)&array)
                                                                                   : MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr) && !array) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    BOOL warning = FALSE;
    for (ULONG i = 0; SUCCEEDED(hr) && i < tags->cValues; ++i) {
        array[i] = NULL;
        const PropDataName *n = prop_name_of(h, PROP_ID(tags->aulPropTag[i]));
        /* 文件：明確指定標籤時忽略屬性集合，只有列出全部（made）時才依集合篩選 */
        if (!n || !prop_name_listed(n, made ? set : NULL, flags)) {
            warning = TRUE;
            continue;
        }
        MAPINAMEID *name = NULL;
        GUID *guid = NULL;
        hr = d->more(sizeof(*name), array, (void **)&name);
        if (SUCCEEDED(hr)) hr = d->more(sizeof(*guid), array, (void **)&guid);
        if (SUCCEEDED(hr) && (!name || !guid)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (FAILED(hr)) break;
        *guid = n->guid;
        name->lpguid = guid;
        name->ulKind = n->kind;
        if (n->kind == MNID_ID) {
            name->Kind.lID = n->number;
        } else {
            const ULONG length = (ULONG)lstrlenW(n->text) + 1;
            hr = d->more(length * sizeof(WCHAR), array, (void **)&name->Kind.lpwstrName);
            if (SUCCEEDED(hr) && !name->Kind.lpwstrName) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            if (FAILED(hr)) break;
            copy_bytes((BYTE *)name->Kind.lpwstrName, (const BYTE *)n->text, length * sizeof(WCHAR));
        }
        array[i] = name;
    }
    const ULONG total = SUCCEEDED(hr) ? tags->cValues : 0;
    LeaveCriticalSection(&h->lock);
    if (FAILED(hr)) {
        if (array) d->release(array);
        if (made) d->release(made);
        return prop_result(d, "GetNamesFromIDs", hr);
    }
    if (!total) { /* 沒有名稱可回傳（只會發生在列出全部時）：文件要求輸出 cValues 為 0 的標籤陣列、名稱陣列為 NULL */
        d->release(array);
        *tags_inout = made;
        return S_OK;
    }
    if (made) *tags_inout = made;
    *count = total;
    *out = array;
    return warning ? MAPI_W_ERRORS_RETURNED : S_OK;
}
