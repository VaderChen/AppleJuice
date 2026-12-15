/* BuildDisplayTable（由 guest_mapi_packed.c 包含，需在 guest_mapi_table.inc 之後）。
   設計決策與限制：
   - 每個 DTCTL 產生一列（依頁面與控制項的順序），欄為 PR_ROWID（由 0 起依序）、PR_XPOS、PR_YPOS、PR_DELTAX、PR_DELTAY
     （對話框單位，取自 hInstance 的 RT_DIALOG 資源；DTCT_PAGE 為 0,0 與對話框大小）、PR_CONTROL_TYPE、PR_CONTROL_FLAGS、
     PR_CONTROL_STRUCTURE、PR_CONTROL_ID（lpbNotif／cbNotif 的內容）。
   - PR_CONTROL_STRUCTURE 為呼叫端的控制項結構，後接字串，ulb 欄位改寫成相對結構開頭的位元組偏移；字串依 MAPI_UNICODE 為寬字元或
     ANSI（CP_ACP）。標籤一律取自資源（控制項文字；DTCT_PAGE 為對話框標題），資源中找不到該控制項時沿用呼叫端結構中的字串、
     位置與大小為 0。編輯框與下拉方塊的允許字元取自 DTCTL 的 lpszFilter（NULL 時沿用呼叫端結構）。DTCT_PAGE 的說明元件
     依序取自 DTPAGE 的 lpszComponent（不大於 0xFFFF 時視為 ulItemID，從字串資源載入）、DTCTL 的 ulItemID 字串資源、呼叫端結構。
   - 找不到對話框資源傳回 MAPI_E_NOT_FOUND；lpMalloc 不使用。 */

static WORD dlg_word(const BYTE *p) { return (WORD)(p[0] | (p[1] << 8)); }
static DWORD dlg_dword(const BYTE *p) { return (DWORD)dlg_word(p) | ((DWORD)dlg_word(p + 2) << 16); }

/* 以 NUL 結尾的 UTF-16 字串，或 0xFFFF＋序號（text 為 NULL）；回傳下一個位置，越界回傳 NULL */
static const BYTE *dlg_sz_or_ord(const BYTE *p, const BYTE *end, const WCHAR **text, ULONG *length)
{
    if (text) {
        *text = NULL;
        *length = 0;
    }
    if (end - p < 2) return NULL;
    if (dlg_word(p) == 0xffff) return end - p >= 4 ? p + 4 : NULL;
    const BYTE *start = p;
    while (end - p >= 2 && dlg_word(p)) p += 2;
    if (end - p < 2) return NULL;
    if (text) {
        *text = (const WCHAR *)start;
        *length = (ULONG)((p - start) / 2);
    }
    return p + 2;
}

typedef struct DialogItem {
    LONG x, y, cx, cy;
    const WCHAR *text;
    ULONG length;
} DialogItem;

typedef struct DialogInfo {
    const BYTE *base, *items, *end;
    BOOL extended;
    ULONG count;
    LONG cx, cy;
    const WCHAR *caption;
    ULONG caption_length;
} DialogInfo;

static BOOL dlg_parse(const BYTE *p, ULONG size, DialogInfo *info)
{
    const BYTE *end = p + size, *q;
    DWORD style;
    info->base = p;
    info->end = end;
    info->extended = size >= 4 && dlg_word(p) == 1 && dlg_word(p + 2) == 0xffff;
    if (info->extended) {
        if (size < 26) return FALSE;
        style = dlg_dword(p + 12);
        info->count = dlg_word(p + 16);
        info->cx = (SHORT)dlg_word(p + 22);
        info->cy = (SHORT)dlg_word(p + 24);
        q = p + 26;
    } else {
        if (size < 18) return FALSE;
        style = dlg_dword(p);
        info->count = dlg_word(p + 8);
        info->cx = (SHORT)dlg_word(p + 14);
        info->cy = (SHORT)dlg_word(p + 16);
        q = p + 18;
    }
    q = dlg_sz_or_ord(q, end, NULL, NULL);                                 /* 選單 */
    if (q) q = dlg_sz_or_ord(q, end, NULL, NULL);                          /* 視窗類別 */
    if (q) q = dlg_sz_or_ord(q, end, &info->caption, &info->caption_length); /* 標題 */
    if (q && (style & DS_SETFONT)) {
        const ULONG skip = info->extended ? 6 : 2; /* 點數（延伸版另有粗細、斜體、字元集） */
        q = end - q >= (ptrdiff_t)skip ? dlg_sz_or_ord(q + skip, end, NULL, NULL) : NULL;
    }
    info->items = q;
    return q != NULL;
}

/* 找出識別碼為 id 的控制項 */
static BOOL dlg_find(const DialogInfo *info, ULONG id, DialogItem *item)
{
    const BYTE *q = info->items;
    for (ULONG i = 0; i < info->count; ++i) {
        q = info->base + ((q - info->base + 3) & ~(ptrdiff_t)3);
        const ULONG header = info->extended ? 24 : 18;
        if (q > info->end || info->end - q < (ptrdiff_t)header) return FALSE;
        const ULONG item_id = info->extended ? dlg_dword(q + 20) : dlg_word(q + 16);
        const ULONG at = info->extended ? 12 : 8;
        DialogItem current = {(SHORT)dlg_word(q + at), (SHORT)dlg_word(q + at + 2), (SHORT)dlg_word(q + at + 4),
                              (SHORT)dlg_word(q + at + 6), NULL, 0};
        q = dlg_sz_or_ord(q + header, info->end, NULL, NULL); /* 類別 */
        if (q) q = dlg_sz_or_ord(q, info->end, &current.text, &current.length);
        if (!q || info->end - q < 2) return FALSE;
        const WORD extra = dlg_word(q);
        if (info->end - q - 2 < (ptrdiff_t)extra) return FALSE;
        q += 2 + extra;
        if (item_id == id) {
            *item = current;
            return TRUE;
        }
    }
    return FALSE;
}

typedef struct DisplayBytes {
    BYTE *data;
    ULONG size, capacity;
} DisplayBytes;

static BOOL display_reserve(DisplayBytes *b, ULONG extra)
{
    if (extra > 0x7fffffffu - b->size) return FALSE;
    if (b->size + extra <= b->capacity) return TRUE;
    ULONG next = b->capacity ? b->capacity : 64;
    while (next < b->size + extra) next *= 2;
    BYTE *data = b->data ? HeapReAlloc(GetProcessHeap(), 0, b->data, next) : HeapAlloc(GetProcessHeap(), 0, next);
    if (!data) return FALSE;
    b->data = data;
    b->capacity = next;
    return TRUE;
}

/* 在 b 尾端加入一段字串（wide 為來源是否為寬字元；輸出依 unicode），回傳其相對結構開頭的偏移 */
static HRESULT display_string(DisplayBytes *b, const void *text, ULONG length, BOOL wide, BOOL unicode, ULONG *offset)
{
    *offset = b->size;
    if (unicode) {
        const WCHAR *w = text;
        int n = (int)length;
        WCHAR *converted = NULL;
        if (!wide) {
            n = length ? MultiByteToWideChar(CP_ACP, 0, text, (int)length, NULL, 0) : 0;
            if (n < 0 || (length && !n)) return MAPI_E_CALL_FAILED;
            if (n) {
                converted = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n * sizeof(WCHAR));
                if (!converted) return MAPI_E_NOT_ENOUGH_MEMORY;
                MultiByteToWideChar(CP_ACP, 0, text, (int)length, converted, n);
            }
            w = converted;
        }
        HRESULT hr = display_reserve(b, ((ULONG)n + 1) * sizeof(WCHAR)) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            if (n) copy_bytes(b->data + b->size, (const BYTE *)w, (ULONG)n * sizeof(WCHAR));
            b->size += (ULONG)n * sizeof(WCHAR);
            b->data[b->size++] = 0;
            b->data[b->size++] = 0;
        }
        HeapFree(GetProcessHeap(), 0, converted);
        return hr;
    }
    const char *a = text;
    int n = (int)length;
    char *converted = NULL;
    if (wide) {
        n = length ? WideCharToMultiByte(CP_ACP, 0, text, (int)length, NULL, 0, NULL, NULL) : 0;
        if (n < 0 || (length && !n)) return MAPI_E_CALL_FAILED;
        if (n) {
            converted = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n);
            if (!converted) return MAPI_E_NOT_ENOUGH_MEMORY;
            WideCharToMultiByte(CP_ACP, 0, text, (int)length, converted, n, NULL, NULL);
        }
        a = converted;
    }
    HRESULT hr = display_reserve(b, (ULONG)n + 1) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        if (n) copy_bytes(b->data + b->size, (const BYTE *)a, (ULONG)n);
        b->size += (ULONG)n;
        b->data[b->size++] = 0;
    }
    HeapFree(GetProcessHeap(), 0, converted);
    return hr;
}

/* 呼叫端字串（TCHAR 依 unicode）；回傳長度，無效時回傳 FALSE */
static BOOL display_caller_text(const void *text, BOOL unicode, ULONG *length)
{
    *length = 0;
    if (!text) return FALSE;
    if (unicode ? IsBadStringPtrW(text, 0x10000) : IsBadStringPtrA(text, 0x10000)) return FALSE;
    *length = unicode ? (ULONG)lstrlenW(text) : (ULONG)lstrlenA(text);
    return TRUE;
}

/* 控制項結構大小；0 表示不支援的型別 */
static ULONG display_struct_size(ULONG type)
{
    switch (type) {
    case DTCT_LABEL: return sizeof(DTBLLABEL);
    case DTCT_EDIT: return sizeof(DTBLEDIT);
    case DTCT_LBX: return sizeof(DTBLLBX);
    case DTCT_COMBOBOX: return sizeof(DTBLCOMBOBOX);
    case DTCT_DDLBX: return sizeof(DTBLDDLBX);
    case DTCT_CHECKBOX: return sizeof(DTBLCHECKBOX);
    case DTCT_GROUPBOX: return sizeof(DTBLGROUPBOX);
    case DTCT_BUTTON: return sizeof(DTBLBUTTON);
    case DTCT_PAGE: return sizeof(DTBLPAGE);
    case DTCT_RADIOBUTTON: return sizeof(DTBLRADIOBUTTON);
    case DTCT_MVLISTBOX: return sizeof(DTBLMVLISTBOX);
    case DTCT_MVDDLBX: return sizeof(DTBLMVDDLBX);
    default: return 0;
    }
}

/* 寫入一個 ulb 字串欄位：resource（寬字元）優先，其次 override（呼叫端 TCHAR），最後是呼叫端結構中原本的偏移字串 */
static HRESULT display_slot(DisplayBytes *b, ULONG slot, const void *caller_struct, const WCHAR *resource, ULONG resource_length,
                            const void *override, BOOL unicode)
{
    ULONG offset = 0, length = 0;
    HRESULT hr = S_OK;
    ULONG original;
    copy_bytes((BYTE *)&original, (const BYTE *)caller_struct + slot, sizeof(original));
    if (resource) {
        hr = display_string(b, resource, resource_length, TRUE, unicode, &offset);
    } else if (display_caller_text(override, unicode, &length)) {
        hr = display_string(b, override, length, unicode, unicode, &offset);
    } else if (original && display_caller_text((const BYTE *)caller_struct + original, unicode, &length)) {
        hr = display_string(b, (const BYTE *)caller_struct + original, length, unicode, unicode, &offset);
    }
    if (SUCCEEDED(hr)) copy_bytes(b->data + slot, (const BYTE *)&offset, sizeof(offset));
    return hr;
}

/* 由字串資源載入（寬字元，指向資源本身） */
static ULONG display_load_string(HINSTANCE module, ULONG id, const WCHAR **text)
{
    *text = NULL;
    if (!id || id > 0xffff) return 0;
    const int n = LoadStringW(module, (UINT)id, (LPWSTR)(void *)text, 0);
    if (n <= 0) { /* 區塊存在但字串不存在或為空時，LoadStringW 仍可能寫入指標 */
        *text = NULL;
        return 0;
    }
    return (ULONG)n;
}

static HRESULT display_control(HINSTANCE module, const DTPAGE *page, const DialogInfo *info, const DTCTL *ctl, BOOL unicode,
                               DisplayBytes *b, DialogItem *where)
{
    const ULONG size = display_struct_size(ctl->ulCtlType);
    if (!size || !ctl->ctl.lpv || IsBadReadPtr(ctl->ctl.lpv, size)) return MAPI_E_INVALID_PARAMETER;
    if (ctl->cbNotif && (!ctl->lpbNotif || IsBadReadPtr(ctl->lpbNotif, ctl->cbNotif))) return MAPI_E_INVALID_PARAMETER;
    b->size = 0;
    if (!display_reserve(b, size)) return MAPI_E_NOT_ENOUGH_MEMORY;
    copy_bytes(b->data, ctl->ctl.lpv, size);
    b->size = size;
    DialogItem item = {0, 0, 0, 0, NULL, 0};
    BOOL found;
    if (ctl->ulCtlType == DTCT_PAGE) {
        found = TRUE;
        item.cx = info->cx;
        item.cy = info->cy;
        item.text = info->caption;
        item.length = info->caption_length;
    } else {
        found = dlg_find(info, ctl->ulItemID, &item);
    }
    *where = item;
    const void *caller = ctl->ctl.lpv;
    switch (ctl->ulCtlType) {
    case DTCT_LABEL:
    case DTCT_CHECKBOX:
    case DTCT_GROUPBOX:
    case DTCT_BUTTON:
    case DTCT_RADIOBUTTON:
        return display_slot(b, 0, caller, found && item.text ? item.text : NULL, item.length, NULL, unicode);
    case DTCT_EDIT:
    case DTCT_COMBOBOX: return display_slot(b, 0, caller, NULL, 0, ctl->lpszFilter, unicode);
    case DTCT_PAGE: {
        HRESULT hr = display_slot(b, 0, caller, item.text ? item.text : L"", item.text ? item.length : 0, NULL, unicode);
        const WCHAR *component = NULL;
        ULONG length = 0;
        const void *component_text = NULL;
        if ((ULONG_PTR)page->lpszComponent > 0xffff) component_text = page->lpszComponent;
        else length = display_load_string(module, (ULONG)(ULONG_PTR)page->lpszComponent, &component);
        if (!component && !component_text) length = display_load_string(module, ctl->ulItemID, &component);
        if (SUCCEEDED(hr)) hr = display_slot(b, offsetof(DTBLPAGE, ulbLpszComponent), caller, component, length, component_text, unicode);
        return hr;
    }
    default: return S_OK;
    }
}

STDAPI BuildDisplayTable(LPALLOCATEBUFFER allocate, LPALLOCATEMORE more, LPFREEBUFFER release, LPMALLOC unused, HINSTANCE module,
                         UINT page_count, LPDTPAGE pages, ULONG flags, LPMAPITABLE *table_out, LPTABLEDATA *data_out)
{
    (void)unused;
    if (!table_out) return MAPI_E_INVALID_PARAMETER;
    *table_out = NULL;
    if (data_out) *data_out = NULL;
    if (flags & ~MAPI_UNICODE) return MAPI_E_UNKNOWN_FLAGS;
    if (!allocate || !more || !release) return MAPI_E_INVALID_PARAMETER;
    ULONG bytes;
    if (page_count && (!pages || !product(page_count, sizeof(DTPAGE), &bytes) || IsBadReadPtr(pages, bytes))) return MAPI_E_INVALID_PARAMETER;
    const BOOL unicode = (flags & MAPI_UNICODE) != 0;
    static const SizedSPropTagArray(9, columns) = {
        9, {PR_ROWID, PR_XPOS, PR_YPOS, PR_DELTAX, PR_DELTAY, PR_CONTROL_TYPE, PR_CONTROL_FLAGS, PR_CONTROL_STRUCTURE, PR_CONTROL_ID}};
    LPTABLEDATA data = NULL;
    HRESULT hr = CreateTable(NULL, allocate, more, release, NULL, TBLTYPE_DYNAMIC, PR_ROWID, (LPSPropTagArray)&columns, &data);
    if (FAILED(hr)) return hr;
    DisplayBytes structure = {NULL, 0, 0};
    LONG row_id = 0;
    for (UINT p = 0; SUCCEEDED(hr) && p < page_count; ++p) {
        const DTPAGE *page = &pages[p];
        if (page->cctl && (!page->lpctl || !product(page->cctl, sizeof(DTCTL), &bytes) || IsBadReadPtr(page->lpctl, bytes))) {
            hr = MAPI_E_INVALID_PARAMETER;
            break;
        }
        HRSRC found = unicode ? FindResourceW(module, (LPCWSTR)page->lpszResourceName, (LPCWSTR)RT_DIALOG)
                              : FindResourceA(module, (LPCSTR)page->lpszResourceName, (LPCSTR)RT_DIALOG);
        HGLOBAL loaded = found ? LoadResource(module, found) : NULL;
        const BYTE *resource = loaded ? LockResource(loaded) : NULL;
        DialogInfo info;
        if (!resource || !dlg_parse(resource, SizeofResource(module, found), &info)) {
            hr = MAPI_E_NOT_FOUND;
            break;
        }
        for (ULONG c = 0; SUCCEEDED(hr) && c < page->cctl; ++c) {
            const DTCTL *ctl = &page->lpctl[c];
            DialogItem where;
            hr = display_control(module, page, &info, ctl, unicode, &structure, &where);
            if (FAILED(hr)) break;
            SPropValue props[9];
            ZeroMemory(props, sizeof(props));
            props[0].ulPropTag = PR_ROWID;
            props[0].Value.l = row_id++;
            props[1].ulPropTag = PR_XPOS;
            props[1].Value.l = where.x;
            props[2].ulPropTag = PR_YPOS;
            props[2].Value.l = where.y;
            props[3].ulPropTag = PR_DELTAX;
            props[3].Value.l = where.cx;
            props[4].ulPropTag = PR_DELTAY;
            props[4].Value.l = where.cy;
            props[5].ulPropTag = PR_CONTROL_TYPE;
            props[5].Value.l = (LONG)ctl->ulCtlType;
            props[6].ulPropTag = PR_CONTROL_FLAGS;
            props[6].Value.l = (LONG)ctl->ulCtlFlags;
            props[7].ulPropTag = PR_CONTROL_STRUCTURE;
            props[7].Value.bin.cb = structure.size;
            props[7].Value.bin.lpb = structure.data;
            props[8].ulPropTag = PR_CONTROL_ID;
            props[8].Value.bin.cb = ctl->lpbNotif ? ctl->cbNotif : 0;
            props[8].Value.bin.lpb = ctl->lpbNotif;
            SRow row = {0, 9, props};
            hr = data->lpVtbl->HrModifyRow(data, &row);
        }
    }
    HeapFree(GetProcessHeap(), 0, structure.data);
    if (SUCCEEDED(hr)) hr = data->lpVtbl->HrGetView(data, NULL, NULL, 0, table_out);
    if (FAILED(hr) || !data_out) {
        data->lpVtbl->Release(data);
        return hr;
    }
    *data_out = data;
    return S_OK;
}
