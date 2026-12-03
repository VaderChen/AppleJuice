/* Shell 的舊式摘要屬性以 ANSI 字串儲存。透過客體 vtable 操作，可接受應用程式自行提供的儲存物件。 */
#include <shlobj.h>

static HRESULT shell_storage_codepage(IPropertyStorage *store, UINT *page)
{
    const PROPSPEC spec = {.ulKind = PRSPEC_PROPID, .propid = PID_CODEPAGE};
    PROPVARIANT value = {0};
    HRESULT hr = IPropertyStorage_ReadMultiple(store, 1, &spec, &value);
    *page = 0;
    if (SUCCEEDED(hr)) {
        if (value.vt == VT_I2 && value.uiVal) *page = value.uiVal;
        else hr = E_FAIL;
    }
    PropVariantClear(&value);
    return hr;
}

__declspec(dllexport) __typeof__(SHPropStgCreate) GuestSHPropStgCreate;
HRESULT WINAPI GuestSHPropStgCreate(IPropertySetStorage *sets, REFFMTID id, const CLSID *cls,
                                    DWORD flags, DWORD mode, DWORD disposition, IPropertyStorage **out, UINT *page)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (page) *page = 0;
    if (!sets || !id || disposition < CREATE_NEW || disposition > OPEN_ALWAYS) return E_INVALIDARG;
    IPropertyStorage *store = NULL;
    HRESULT hr = IPropertySetStorage_Open(sets, id, mode, &store);
    if (SUCCEEDED(hr) && (disposition == CREATE_NEW || disposition == CREATE_ALWAYS)) {
        IPropertyStorage_Release(store);
        store = NULL;
        if (disposition == CREATE_NEW) return STG_E_FILEALREADYEXISTS;
        hr = IPropertySetStorage_Delete(sets, id);
        if (FAILED(hr)) return hr;
        hr = STG_E_FILENOTFOUND;
    }
    if (hr == STG_E_FILENOTFOUND && disposition != OPEN_EXISTING) {
        hr = IPropertySetStorage_Create(sets, id, cls, flags, mode, &store);
        if (hr == STG_E_FILEALREADYEXISTS && disposition == OPEN_ALWAYS)
            hr = IPropertySetStorage_Open(sets, id, mode, &store);
    }
    if (FAILED(hr)) return hr;
    if (page) shell_storage_codepage(store, page);
    *out = store;
    return S_OK;
}

static BOOL shell_ansi_summary(const STATPROPSETSTG *stat)
{
    static const GUID formats[] = {
        {0xf29f85e0,0x4ff9,0x1068,{0xab,0x91,8,0,0x2b,0x27,0xb3,0xd9}},
        {0xd5cdd502,0x2e9c,0x101b,{0x93,0x97,8,0,0x2b,0x2c,0xf9,0xae}},
        {0xd5cdd505,0x2e9c,0x101b,{0x93,0x97,8,0,0x2b,0x2c,0xf9,0xae}}
    };
    if (!(stat->grfFlags & PROPSETFLAG_ANSI)) return FALSE;
    for (unsigned i = 0; i < sizeof(formats)/sizeof(formats[0]); ++i)
        if (bag_equal(&stat->fmtid, &formats[i])) return TRUE;
    return FALSE;
}

/* 成功時才交出緩衝區；向量元素及巢狀 PROPVARIANT 同樣使用屬性集的字碼頁。 */
static HRESULT shell_convert_string(UINT page, BOOL to_wide, const void *text, void **out)
{
    *out = NULL;
    if (!text) return S_OK;
    int length = to_wide ? MultiByteToWideChar(page, 0, text, -1, NULL, 0)
                         : WideCharToMultiByte(page, 0, text, -1, NULL, 0, NULL, NULL);
    if (!length) return HRESULT_FROM_WIN32(GetLastError());
    void *buffer = CoTaskMemAlloc((SIZE_T)length * (to_wide ? sizeof(WCHAR) : 1));
    if (!buffer) return E_OUTOFMEMORY;
    int written = to_wide ? MultiByteToWideChar(page, 0, text, -1, buffer, length)
                          : WideCharToMultiByte(page, 0, text, -1, buffer, length, NULL, NULL);
    if (!written) {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        CoTaskMemFree(buffer);
        return hr;
    }
    *out = buffer;
    return S_OK;
}

static HRESULT shell_convert_value(PROPVARIANT *value, UINT page, BOOL to_wide)
{
    VARTYPE from = to_wide ? VT_LPSTR : VT_LPWSTR, to = to_wide ? VT_LPWSTR : VT_LPSTR;
    if (value->vt == (VT_VECTOR|VT_VARIANT)) {
        for (ULONG i = 0; i < value->capropvar.cElems; ++i) {
            HRESULT hr = shell_convert_value(&value->capropvar.pElems[i], page, to_wide);
            if (FAILED(hr)) return hr;
        }
    } else if (value->vt == from) {
        void *converted;
        void *original = to_wide ? (void *)value->pszVal : (void *)value->pwszVal;
        HRESULT hr = shell_convert_string(page, to_wide, original, &converted);
        if (FAILED(hr)) return hr;
        CoTaskMemFree(original);
        if (to_wide) value->pwszVal = converted;
        else value->pszVal = converted;
        value->vt = to;
    } else if (value->vt == (VT_VECTOR|from)) {
        /* 兩種字串都用 CoTaskMemFree；即使中途轉換失敗，原先的向量標籤也能安全清理。 */
        for (ULONG i = 0; i < value->calpstr.cElems; ++i) {
            void *converted;
            void *original = to_wide ? (void *)value->calpstr.pElems[i] : (void *)value->calpwstr.pElems[i];
            HRESULT hr = shell_convert_string(page, to_wide, original, &converted);
            if (FAILED(hr)) return hr;
            CoTaskMemFree(original);
            if (to_wide) value->calpwstr.pElems[i] = converted;
            else value->calpstr.pElems[i] = converted;
        }
        value->vt = VT_VECTOR|to;
    }
    return S_OK;
}

__declspec(dllexport) __typeof__(SHPropStgReadMultiple) GuestSHPropStgReadMultiple;
HRESULT WINAPI GuestSHPropStgReadMultiple(IPropertyStorage *store, UINT page, ULONG count,
                                          const PROPSPEC *specs, PROPVARIANT *values)
{
    SIZE_T bytes;
    if (!store || (count && (!specs || !values)) ||
        __builtin_mul_overflow((SIZE_T)count, sizeof(*values), &bytes)) return E_INVALIDARG;
    for (ULONG i = 0; i < count; ++i) values[i] = (PROPVARIANT){0};
    HRESULT hr = IPropertyStorage_ReadMultiple(store, count, specs, values);
    if (FAILED(hr)) return hr;
    STATPROPSETSTG stat;
    if ((!page && FAILED(shell_storage_codepage(store, &page))) ||
        FAILED(IPropertyStorage_Stat(store, &stat)) || !shell_ansi_summary(&stat)) return S_OK;
    for (ULONG i = 0; i < count; ++i) {
        hr = shell_convert_value(&values[i], page == 1200 ? CP_ACP : page, TRUE);
        if (FAILED(hr)) {
            for (ULONG j = 0; j < count; ++j) PropVariantClear(&values[j]);
            return hr;
        }
    }
    return S_OK;
}

__declspec(dllexport) __typeof__(SHPropStgWriteMultiple) GuestSHPropStgWriteMultiple;
HRESULT WINAPI GuestSHPropStgWriteMultiple(IPropertyStorage *store, UINT *page_out, ULONG count,
                                           const PROPSPEC *specs, PROPVARIANT *values, PROPID first)
{
    SIZE_T bytes;
    if (!store || (count && (!specs || !values)) ||
        __builtin_mul_overflow((SIZE_T)count, sizeof(*values), &bytes)) return E_INVALIDARG;
    STATPROPSETSTG stat;
    HRESULT hr = IPropertyStorage_Stat(store, &stat);
    if (FAILED(hr)) return hr;
    UINT page = page_out ? *page_out : 0;
    if (!page) {
        hr = shell_storage_codepage(store, &page);
        if (FAILED(hr)) return hr;
        if (page_out) *page_out = page;
    }
    if (!count || !shell_ansi_summary(&stat)) return IPropertyStorage_WriteMultiple(store, count, specs, values, first);
    /* 未轉換的值直接借用。特別是 VT_BYREF 和資料流，寫入時沿用來源物件的語義。 */
    if (bytes > (SIZE_T)-1 / 2) return E_OUTOFMEMORY;
    PROPVARIANT *copy = CoTaskMemAlloc(2 * bytes);
    if (!copy) return E_OUTOFMEMORY;
    PROPVARIANT *owned = copy + count;
    ULONG initialized = 0;
    while (initialized < count) {
        ULONG i = initialized++;
        VARTYPE type = values[i].vt;
        owned[i] = (PROPVARIANT){0};
        copy[i] = values[i];
        if (type != VT_LPWSTR && type != (VT_VECTOR|VT_LPWSTR) && type != (VT_VECTOR|VT_VARIANT)) continue;
        hr = PropVariantCopy(&owned[i], &values[i]);
        if (FAILED(hr)) break;
        hr = shell_convert_value(&owned[i], page == 1200 ? CP_ACP : page, FALSE);
        if (FAILED(hr)) break;
        copy[i] = owned[i];
    }
    if (SUCCEEDED(hr)) hr = IPropertyStorage_WriteMultiple(store, count, specs, copy, first);
    while (initialized) PropVariantClear(&owned[--initialized]);
    CoTaskMemFree(copy);
    return hr;
}
