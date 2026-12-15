/* HrValidateIPMSubtree（由 guest_mapi_packed.c 包含）。
   設計決策與限制：
   - 一律確保存放區根資料夾下的「IPM Subtree」「Search Root」與 IPM Subtree 下的「Deleted Items」；MAPI_FULL_IPM_TREE 另確保
     IPM Subtree 下的「Inbox」「Outbox」「Sent Items」與根資料夾下的「Folder Views」「Common Views」。
   - 資料夾有效＝PR_VALID_FOLDER_MASK 有對應位元且存放區有其項目識別碼（收件匣以 "IPM" 的接收資料夾判斷）；
     MAPI_FORCE_CREATE 時另以 OpenEntry 確認仍是資料夾。無效者以 CreateFolder(OPEN_IF_EXISTS) 建立或沿用同名資料夾。
   - 在存放區設定 PR_VALID_FOLDER_MASK（保留其他位元）與各項目識別碼並 SaveChanges（不支援時略過）；建立收件匣時把它設為
     "IPM" 與預設（空字串）訊息類別的接收資料夾。
   - lppValues 非 NULL 時以 MAPIAllocateBuffer 傳回 PR_VALID_FOLDER_MASK、各有效資料夾的項目識別碼，以及收件匣的
     PROP_TAG(PT_BINARY, PROP_ID_NULL)；傳入的舊值不讀取也不釋放。失敗時若 lpperr 非 NULL，取存放區的 GetLastError。 */
typedef struct IpmFolder {
    ULONG bit, tag; /* tag 為 0：收件匣（接收資料夾） */
    const char *name;
    BOOL in_subtree, always;
} IpmFolder;

static const IpmFolder ipm_folders[] = {
    {FOLDER_IPM_SUBTREE_VALID, PR_IPM_SUBTREE_ENTRYID, "IPM Subtree", FALSE, TRUE},
    {FOLDER_FINDER_VALID, PR_FINDER_ENTRYID, "Search Root", FALSE, TRUE},
    {FOLDER_IPM_WASTEBASKET_VALID, PR_IPM_WASTEBASKET_ENTRYID, "Deleted Items", TRUE, TRUE},
    {FOLDER_IPM_INBOX_VALID, 0, "Inbox", TRUE, FALSE},
    {FOLDER_IPM_OUTBOX_VALID, PR_IPM_OUTBOX_ENTRYID, "Outbox", TRUE, FALSE},
    {FOLDER_IPM_SENTMAIL_VALID, PR_IPM_SENTMAIL_ENTRYID, "Sent Items", TRUE, FALSE},
    {FOLDER_VIEWS_VALID, PR_VIEWS_ENTRYID, "Folder Views", FALSE, FALSE},
    {FOLDER_COMMON_VIEWS_VALID, PR_COMMON_VIEWS_ENTRYID, "Common Views", FALSE, FALSE},
};
enum { IPM_FOLDERS = sizeof(ipm_folders) / sizeof(ipm_folders[0]) };

typedef struct IpmEntry {
    SBinary id;
    void *root; /* 需以 MAPIFreeBuffer 釋放的緩衝區（NULL：屬於存放區屬性的結果） */
    BOOL valid, created;
} IpmEntry;

static HRESULT ipm_open_folder(LPMDB store, ULONG size, LPENTRYID id, ULONG flags, LPMAPIFOLDER *out)
{
    *out = NULL;
    ULONG type = 0;
    LPUNKNOWN object = NULL;
    HRESULT hr = store->lpVtbl->OpenEntry(store, size, id, NULL, flags, &type, &object);
    if (FAILED(hr)) return hr;
    if (!object) return MAPI_E_NOT_FOUND;
    if (type != MAPI_FOLDER) {
        object->lpVtbl->Release(object);
        return MAPI_E_NOT_FOUND;
    }
    *out = (LPMAPIFOLDER)object;
    return S_OK;
}

static HRESULT ipm_create(LPMAPIFOLDER parent, const char *name, IpmEntry *entry)
{
    LPMAPIFOLDER folder = NULL;
    HRESULT hr = parent->lpVtbl->CreateFolder(parent, FOLDER_GENERIC, (LPTSTR)name, NULL, NULL, OPEN_IF_EXISTS, &folder);
    if (FAILED(hr)) return hr;
    if (!folder) return MAPI_E_CALL_FAILED;
    SizedSPropTagArray(1, tags) = {1, {PR_ENTRYID}};
    ULONG count = 0;
    LPSPropValue value = NULL;
    hr = folder->lpVtbl->GetProps(folder, (LPSPropTagArray)&tags, 0, &count, &value);
    folder->lpVtbl->Release(folder);
    if (SUCCEEDED(hr) && (!value || !count || value->ulPropTag != PR_ENTRYID || !value->Value.bin.cb)) hr = MAPI_E_CALL_FAILED;
    if (FAILED(hr)) {
        if (value) MAPIFreeBuffer(value);
        return hr;
    }
    entry->id = value->Value.bin;
    entry->root = value;
    entry->valid = entry->created = TRUE;
    return S_OK;
}

static void ipm_release(IpmEntry *entries)
{
    for (ULONG i = 0; i < IPM_FOLDERS; ++i)
        if (entries[i].root) MAPIFreeBuffer(entries[i].root);
}

static HRESULT ipm_validate(LPMDB store, ULONG flags, IpmEntry *entries, ULONG *mask_out)
{
    SizedSPropTagArray(8, tags) = {8, {PR_VALID_FOLDER_MASK, PR_IPM_SUBTREE_ENTRYID, PR_FINDER_ENTRYID, PR_IPM_WASTEBASKET_ENTRYID,
                                       PR_IPM_OUTBOX_ENTRYID, PR_IPM_SENTMAIL_ENTRYID, PR_VIEWS_ENTRYID, PR_COMMON_VIEWS_ENTRYID}};
    ULONG count = 0;
    LPSPropValue current = NULL;
    HRESULT hr = store->lpVtbl->GetProps(store, (LPSPropTagArray)&tags, 0, &count, &current);
    if (FAILED(hr)) return hr;
    ULONG mask = 0;
    if (current && count && current[0].ulPropTag == PR_VALID_FOLDER_MASK) mask = (ULONG)current[0].Value.l;
    LPMAPIFOLDER root = NULL, subtree = NULL;
    hr = S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < IPM_FOLDERS; ++i) {
        const IpmFolder *f = &ipm_folders[i];
        IpmEntry *e = &entries[i];
        if (f->tag) {
            for (ULONG k = 0; current && k < count; ++k)
                if (current[k].ulPropTag == f->tag && current[k].Value.bin.cb) e->id = current[k].Value.bin;
        } else {
            ULONG size = 0;
            LPENTRYID id = NULL;
            if (SUCCEEDED(store->lpVtbl->GetReceiveFolder(store, (LPTSTR) "IPM", 0, &size, &id, NULL)) && id) {
                e->root = id;
                if (size) {
                    e->id.cb = size;
                    e->id.lpb = (LPBYTE)id;
                }
            }
        }
        e->valid = (mask & f->bit) && e->id.cb;
        if (e->valid && (flags & MAPI_FORCE_CREATE)) {
            LPMAPIFOLDER check = NULL;
            e->valid = SUCCEEDED(ipm_open_folder(store, e->id.cb, (LPENTRYID)e->id.lpb, 0, &check));
            if (check) check->lpVtbl->Release(check);
        }
        if (!e->valid && (f->always || (flags & MAPI_FULL_IPM_TREE))) {
            if (e->root) MAPIFreeBuffer(e->root);
            e->root = NULL;
            e->id.cb = 0;
            e->id.lpb = NULL;
            LPMAPIFOLDER *parent = f->in_subtree ? &subtree : &root;
            if (!*parent) {
                if (f->in_subtree) hr = ipm_open_folder(store, entries[0].id.cb, (LPENTRYID)entries[0].id.lpb, MAPI_MODIFY, parent);
                else hr = ipm_open_folder(store, 0, NULL, MAPI_MODIFY, parent);
            }
            if (SUCCEEDED(hr)) hr = ipm_create(*parent, f->name, e);
        }
        if (e->valid) mask |= f->bit;
        else mask &= ~f->bit;
    }
    if (subtree) subtree->lpVtbl->Release(subtree);
    if (root) root->lpVtbl->Release(root);
    /* 存放區屬性的結果要在寫回前複製出來：之後才釋放 current */
    for (ULONG i = 0; SUCCEEDED(hr) && i < IPM_FOLDERS; ++i) {
        IpmEntry *e = &entries[i];
        if (e->root || !e->id.cb) continue;
        void *copy = NULL;
        hr = MAPIAllocateBuffer(e->id.cb, &copy);
        if (SUCCEEDED(hr) && !copy) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (FAILED(hr)) break;
        copy_bytes(copy, e->id.lpb, e->id.cb);
        e->id.lpb = copy;
        e->root = copy;
    }
    if (current) MAPIFreeBuffer(current);
    *mask_out = mask;
    return hr;
}

static HRESULT ipm_store(LPMDB store, const IpmEntry *entries, ULONG mask)
{
    SPropValue values[IPM_FOLDERS];
    ULONG n = 0;
    values[n].ulPropTag = PR_VALID_FOLDER_MASK;
    values[n].dwAlignPad = 0;
    values[n++].Value.l = (LONG)mask;
    for (ULONG i = 0; i < IPM_FOLDERS; ++i) {
        if (!ipm_folders[i].tag || !entries[i].valid) continue;
        values[n].ulPropTag = ipm_folders[i].tag;
        values[n].dwAlignPad = 0;
        values[n++].Value.bin = entries[i].id;
    }
    LPSPropProblemArray problems = NULL;
    HRESULT hr = store->lpVtbl->SetProps(store, n, values, &problems);
    if (problems) {
        if (SUCCEEDED(hr) && problems->cProblem) hr = problems->aProblem[0].scode;
        MAPIFreeBuffer(problems);
    }
    if (SUCCEEDED(hr)) {
        const HRESULT saved = store->lpVtbl->SaveChanges(store, KEEP_OPEN_READWRITE);
        if (FAILED(saved) && saved != MAPI_E_NO_SUPPORT) hr = saved;
    }
    for (ULONG i = 0; SUCCEEDED(hr) && i < IPM_FOLDERS; ++i) {
        if (ipm_folders[i].tag || !entries[i].created) continue;
        hr = store->lpVtbl->SetReceiveFolder(store, (LPTSTR) "IPM", 0, entries[i].id.cb, (LPENTRYID)entries[i].id.lpb);
        if (SUCCEEDED(hr)) hr = store->lpVtbl->SetReceiveFolder(store, (LPTSTR) "", 0, entries[i].id.cb, (LPENTRYID)entries[i].id.lpb);
    }
    return hr;
}

static HRESULT ipm_values(const IpmEntry *entries, ULONG mask, ULONG *count_out, LPSPropValue *values_out)
{
    LPSPropValue values = NULL;
    HRESULT hr = MAPIAllocateBuffer((ULONG)(sizeof(SPropValue) * (IPM_FOLDERS + 1)), (void **)&values);
    if (SUCCEEDED(hr) && !values) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    ULONG n = 0;
    values[n].ulPropTag = PR_VALID_FOLDER_MASK;
    values[n].dwAlignPad = 0;
    values[n++].Value.l = (LONG)mask;
    for (ULONG i = 0; SUCCEEDED(hr) && i < IPM_FOLDERS; ++i) {
        if (!entries[i].valid) continue;
        SPropValue source = {ipm_folders[i].tag ? ipm_folders[i].tag : PROP_TAG(PT_BINARY, PROP_ID_NULL), 0, {.bin = entries[i].id}};
        hr = PropCopyMore(&values[n], &source, MAPIAllocateMore, values);
        if (SUCCEEDED(hr)) ++n;
    }
    if (FAILED(hr)) {
        MAPIFreeBuffer(values);
        return hr;
    }
    *count_out = n;
    *values_out = values;
    return S_OK;
}

STDAPI HrValidateIPMSubtree(LPMDB store, ULONG flags, ULONG *count_out, LPSPropValue *values_out, LPMAPIERROR *error_out)
{
    if (error_out) *error_out = NULL;
    if (!store || (values_out && !count_out)) return MAPI_E_INVALID_PARAMETER;
    if (flags & ~(MAPI_FORCE_CREATE | MAPI_FULL_IPM_TREE)) return MAPI_E_UNKNOWN_FLAGS;
    IpmEntry entries[IPM_FOLDERS];
    ZeroMemory(entries, sizeof(entries));
    ULONG mask = 0;
    HRESULT hr = ipm_validate(store, flags, entries, &mask);
    if (SUCCEEDED(hr)) hr = ipm_store(store, entries, mask);
    if (SUCCEEDED(hr) && values_out) hr = ipm_values(entries, mask, count_out, values_out);
    ipm_release(entries);
    if (FAILED(hr) && error_out) {
        LPMAPIERROR error = NULL;
        if (SUCCEEDED(store->lpVtbl->GetLastError(store, hr, 0, &error))) *error_out = error;
    }
    return hr;
}
