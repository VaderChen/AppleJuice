// AfxLoadString／AfxFormatString*：依模組資源鏈載入字串，並以 %1～%9、%A～%Z 代入參數。

// 讀取字串表項目（不含結尾 NUL）；回傳長度，找不到時為 0。
static int resource_string(UINT id, const WCHAR **text) {
    *text = NULL;
    const HINSTANCE module = AfxFindStringResourceHandle(id);
    const int length = module ? LoadStringW(module, id, (WCHAR *)text, 0) : 0;
    return length > 0 && *text ? length : 0;
}

int WINAPI AfxLoadStringW(UINT id, WCHAR *buffer, UINT size) {
    if (!buffer || !size)
        AfxThrowInvalidArgException();
    const WCHAR *text;
    const int length = resource_string(id, &text);
    const UINT count = (UINT)length < size - 1 ? (UINT)length : size - 1;
    for (UINT at = 0; at < count; ++at)
        buffer[at] = text[at];
    buffer[count] = 0;
    return (int)count;
}

int WINAPI AfxLoadStringA(UINT id, char *buffer, UINT size) {
    if (!buffer || !size)
        AfxThrowInvalidArgException();
    const WCHAR *text;
    const int length = resource_string(id, &text);
    const int bytes = length ? WideCharToMultiByte(CP_ACP, 0, text, length, buffer, (int)size - 1, NULL, NULL) : 0;
    buffer[bytes > 0 ? bytes : 0] = 0;
    return bytes > 0 ? bytes : 0;
}

// 由 CString::LoadString 的語義取得字串；失敗時保留原內容並回傳 FALSE。
static BOOL string_load_resource(MfcString *string, UINT id) {
    const WCHAR *text;
    const int length = resource_string(id, &text);
    if (!length)
        return FALSE;
    string_set(string, text, length, string_wide);
    return TRUE;
}

static int format_argument(const WCHAR *at) {
    if (at[0] != '%')
        return -2;
    if (at[1] >= '1' && at[1] <= '9')
        return at[1] - '1';
    if (at[1] >= 'A' && at[1] <= 'Z')
        return 9 + (at[1] - 'A');
    return -2;
}

void WINAPI MfcAfxFormatStringsText(MfcString *out, const WCHAR *format, const WCHAR *const *arguments, int count) {
    if (!format || !arguments)
        AfxThrowInvalidArgException();
    int total = 0;
    for (const WCHAR *at = format; *at;) {
        const int index = format_argument(at);
        if (index == -2) {
            ++at;
            ++total;
            continue;
        }
        at += 2;
        if (index < 0 || index >= count)
            ++total;
        else if (arguments[index])
            total += string_length(arguments[index], string_wide);
    }
    WCHAR *target = string_prepare(out, total, string_wide);
    int written = 0;
    for (const WCHAR *at = format; *at;) {
        const int index = format_argument(at);
        if (index == -2) {
            target[written++] = *at++;
            continue;
        }
        at += 2;
        if (index < 0 || index >= count)
            target[written++] = '?';
        else if (arguments[index])
            for (const WCHAR *text = arguments[index]; *text;)
                target[written++] = *text++;
    }
    string_set_length(out, written, string_wide);
}

void WINAPI MfcAfxFormatStringsResource(MfcString *out, UINT id, const WCHAR *const *arguments, int count) {
    MfcString format;
    MfcStringInit(&format);
    if (string_load_resource(&format, id))
        MfcAfxFormatStringsText(out, format.characters, arguments, count);
    MfcStringDestroy(&format);
}

void WINAPI MfcAfxFormatString1(MfcString *out, UINT id, const WCHAR *first) {
    MfcAfxFormatStringsResource(out, id, &first, 1);
}

void WINAPI MfcAfxFormatString2(MfcString *out, UINT id, const WCHAR *first, const WCHAR *second) {
    const WCHAR *arguments[] = {first, second};
    MfcAfxFormatStringsResource(out, id, arguments, 2);
}

// AfxExtractSubString：取第 index 段（以 separator 分隔）；找不到時清空並回傳 FALSE。
BOOL WINAPI AfxExtractSubString(MfcString *out, const WCHAR *text, int index, WCHAR separator) {
    if (!text)
        return FALSE;
    while (index-- > 0) {
        while (*text && *text != separator)
            ++text;
        if (!*text) {
            string_empty(out, string_wide);
            return FALSE;
        }
        ++text;
    }
    const WCHAR *end = text;
    while (*end && *end != separator)
        ++end;
    // GetBufferSetLength＋ReleaseBuffer：長度以第一個 NUL 為止（separator 為 NUL 時亦同）。
    string_set(out, text, (int)(end - text), string_wide);
    string_set_length(out, string_length(out->characters, string_wide), string_wide);
    return TRUE;
}
