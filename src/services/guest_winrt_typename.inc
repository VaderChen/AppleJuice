/* 參數化型別名稱依前序拆成 HSTRING。以明確的引數計數堆疊處理巢狀名稱，
   呼叫端擁有每個字串及 CoTaskMem 配置的結果陣列。 */
static int ro_space(WCHAR c) {return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';}
static int ro_separator(WCHAR c) {return c == L'`' || c == L'<' || c == L'>' || c == L',' || ro_space(c);}

HRESULT WINAPI RoParseTypeName(HSTRING type, DWORD *count, HSTRING **out) {
    if (!count || !out) return E_INVALIDARG;
    *count = 0;
    *out = NULL;
    UINT32 len;
    const WCHAR *text = WindowsGetStringRawBuffer(type, &len);
    if (!len) return E_INVALIDARG;
    const HRESULT invalid_format = (HRESULT)0x80000011;
    size_t part_count = 1, open_count = 0, bytes;
    for (UINT32 i = 0; i < len; ++i) {
        if (!text[i]) return invalid_format;
        if (text[i] == L'<') ++open_count;
        if (text[i] == L',' || text[i] == L'<') ++part_count;
    }
    if (part_count > UINT32_MAX || __builtin_mul_overflow(part_count, sizeof(HSTRING), &bytes)) return E_OUTOFMEMORY;
    HSTRING *parts = CoTaskMemAlloc(bytes);
    BYTE *remaining = open_count ? HeapAlloc(GetProcessHeap(), 0, open_count) : NULL;
    if (!parts || (open_count && !remaining)) {
        CoTaskMemFree(parts);
        if (remaining) HeapFree(GetProcessHeap(), 0, remaining);
        return E_OUTOFMEMORY;
    }
    UINT32 at = 0, used = 0;
    size_t depth = 0;
    HRESULT hr = invalid_format;
    while (at < len) {
        UINT32 start = at;
        while (at < len && !ro_separator(text[at])) ++at;
        if (at == start) break;
        unsigned arity = 0;
        if (at < len && text[at] == L'`') {
            ++at;
            if (at == len || text[at] < L'1' || text[at] > L'9') break;
            arity = text[at++] - L'0';
        }
        UINT32 end = at;
        while (at < len && ro_space(text[at])) ++at;
        HRESULT status = WindowsCreateString(text + start, end - start, parts + used);
        if (FAILED(status)) {hr = status; break;}
        ++used;
        if (arity) {
            if (at == len || text[at++] != L'<') break;
            remaining[depth++] = (BYTE)arity;
        } else {
            while (depth && --remaining[depth - 1] == 0) {
                if (at == len || text[at++] != L'>') goto finished;
                --depth;
                while (at < len && ro_space(text[at])) ++at;
            }
            if (!depth) {
                if (at == len) hr = S_OK;
                break;
            }
            if (at == len || text[at++] != L',') break;
        }
        while (at < len && ro_space(text[at])) ++at;
    }
finished:
    if (remaining) HeapFree(GetProcessHeap(), 0, remaining);
    if (FAILED(hr)) {
        for (UINT32 i = 0; i < used; ++i) WindowsDeleteString(parts[i]);
        CoTaskMemFree(parts);
    } else {
        *count = used;
        *out = parts;
    }
    return hr;
}
