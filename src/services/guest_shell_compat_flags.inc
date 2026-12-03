/* ShellCompatibility 登錄值以名稱表示旗標，值的型別及內容不影響位元。 */
struct ShellCompatFlag { PCWSTR name; DWORD bits; };
static DWORD shell_key_flags(HKEY key, const struct ShellCompatFlag *map, size_t count)
{
    DWORD flags = 0;
    for (size_t i = 0; i < count; ++i) {
        DWORD bytes;
        if (RegQueryValueExW(key, map[i].name, NULL, NULL, NULL, &bytes) == ERROR_SUCCESS)
            flags |= map[i].bits;
    }
    return flags;
}

__declspec(dllexport) DWORD WINAPI ShellObjectCompatFlags(IUnknown *object, const CLSID *id)
{
    static const struct ShellCompatFlag flags[] = {
        {L"OTNEEDSSFCACHE",1},{L"NO_WEBVIEW",2},{L"UNBINDABLE",4},{L"PINDLL",8},
        {L"NEEDSFILESYSANCESTOR",0x10},{L"NOTAFILESYSTEM",0x20},{L"CTXMENU_NOVERBS",0x40},
        {L"CTXMENU_LIMITEDQI",0x80},{L"COCREATESHELLFOLDERONLY",0x100},
        {L"NEEDSSTORAGEANCESTOR",0x200},{L"NOLEGACYWEBVIEW",0x400},{L"CTXMENU_XPQCMFLAGS",0x1000}
    };
    static const struct ShellCompatFlag defaults[] = {
        {L"{00F43EE0-EB46-11D1-8443-444553540000}",2}, {L"{2BBBB600-3F0A-11D1-8AEB-00C04FD28D85}",9},
        {L"{49707377-6974-6368-2E4A-756E6F644A01}",9}, {L"{49707377-6974-6368-2E4A-756E6F644A0A}",4},
        {L"{61E285C0-DCF4-11CF-9FF4-444553540000}",0x20}, {L"{7877C8E0-8B13-11D0-92C2-00AA004B256F}",0x10},
        {L"{921BD320-8CB5-11CF-84CF-885835D9DC01}",8}, {L"{969223C0-26AA-11D0-90EE-444553540000}",0x80},
        {L"{B8777200-D640-11CE-B9AA-444553540000}",8}, {L"{CD949A20-BDC8-11CE-8919-00608C39D066}",0x40},
        {L"{D1069700-932E-11CF-AB59-00608CBF2CE0}",2}, {L"{E9779583-939D-11CE-8A77-444553540000}",3}
    };
    CLSID resolved;
    if (object) {
        if (shell_persist_class(object, &resolved) != S_OK) return 0;
        id = &resolved;
    }
    WCHAR text[39];
    if (!id || StringFromGUID2(id, text, ARRAYSIZE(text)) != 39) return 0;
    DWORD value = 0;
    for (size_t i = 0; i < ARRAYSIZE(defaults); ++i)
        if (!lstrcmpiW(text, defaults[i].name)) { value |= defaults[i].bits; break; }
    HKEY root, key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\ShellCompatibility\\Objects",
                      0, KEY_READ, &root) == ERROR_SUCCESS) {
        if (RegOpenKeyExW(root, text, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
            /* 專案呈現 Shell 6.0；Vista 起另支援 XP 內容選單查詢旗標。 */
            size_t count = ARRAYSIZE(flags) - (LOBYTE(LOWORD(GetVersion())) < 6);
            value |= shell_key_flags(key, flags, count);
            RegCloseKey(key);
        }
        RegCloseKey(root);
    }
    return value;
}

static const struct ShellCompatFlag shell_app_flags[] = {
    {L"CONTEXTMENU",1},{L"FLUSHNOWAITALWAYS",1},{L"DOCOBJECT",2},{L"CORELINTERNETENUM",4},
    {L"OLDCREATEVIEWWND",4},{L"WIN95DEFVIEW",4},{L"MYCOMPUTERFIRST",8},{L"OLDREGITEMGDN",0x10},
    {L"LOADCOLUMNHANDLER",0x40},{L"ANSI",0x80},{L"WIN95SHLEXEC",0x200},{L"STAROFFICE5PRINTER",0x400},
    {L"NOVALIDATEFSIDS",0x800},{L"FILEOPENNEEDSEXT",0x1000},{L"WIN95BINDTOOBJECT",0x2000},
    {L"IGNOREENUMRESET",0x4000},{L"ANSIDISPLAYNAMES",0x10000},{L"FILEOPENBOGUSCTRLID",0x20000},
    {L"FORCELFNIDLIST",0x40000},{L"RETURNALLATTRIBS",0x2000000},{L"NODEFVIEWMSGPUMP",0x4000000}
};

struct ShellAppVersion { PCWSTR path; BYTE *block; PCWSTR text; BOOL loaded; };
static PCWSTR shell_product_version(struct ShellAppVersion *version)
{
    if (version->loaded) return version->text;
    version->loaded = TRUE;
    DWORD bytes = GetFileVersionInfoSizeW(version->path, NULL);
    if (!bytes || bytes > 4096) return NULL;
    version->block = CoTaskMemAlloc(bytes);
    if (!version->block || !GetFileVersionInfoW(version->path, 0, bytes, version->block)) return NULL;
    static const PCWSTR fields[] = {
        L"\\StringFileInfo\\040904E4\\ProductVersion",
        L"\\StringFileInfo\\040704E4\\ProductVersion",
        L"\\StringFileInfo\\040904B0\\ProductVersion",
        L"\\StringFileInfo\\04090000\\ProductVersion",
        L"\\StringFileInfo\\100904B0\\ProductVersion",
        L"\\StringFileInfo\\041104B0\\ProductVersion",
        L"\\StringFileInfo\\041D04B0\\ProductVersion",
    };
    for (size_t i = 0; i < ARRAYSIZE(fields); ++i) {
        LPVOID data;
        UINT length;
        if (VerQueryValueW(version->block, fields[i], &data, &length) && length && *(WCHAR *)data) {
            version->text = data;
            break;
        }
    }
    return version->text;
}

static BOOL shell_version_matches(struct ShellAppVersion *version, PCWSTR patterns)
{
    if (!patterns) return TRUE;
    PCWSTR actual = shell_product_version(version);
    if (!actual) return FALSE;
    while (*patterns) {
        PCWSTR end = patterns;
        while (*end && *end != L';') ++end;
        BOOL major = *patterns == 1;
        PCWSTR begin = patterns + major, prefix = begin;
        while (prefix < end && (major || *prefix != L'*')) ++prefix;
        int n = (int)(prefix - begin);
        int len = 0;
        while (actual[len] && (!major || (actual[len] != L'.' && actual[len] != L','))) ++len;
        if (len >= n && (prefix != end || len == n) &&
            (!n || CompareStringOrdinal(actual,n,begin,n,TRUE) == CSTR_EQUAL)) return TRUE;
        patterns = *end ? end + 1 : end;
    }
    return FALSE;
}

static DWORD shell_builtin_app_flags(PCWSTR filename, struct ShellAppVersion *version)
{
    /* Windows 舊程式相容性資料。共用版本比對器亦處理登錄提供的條件。 */
    static const struct { PCWSTR name, version; DWORD bits; } rules[] = {
        {L"abcmm.exe",NULL,0x40},{L"autorun.exe",L"4.00.950;4.10.1998",0x80},
        {L"coreldrw.exe",L"\0017",0x10},{L"dad9.exe",L"\0019",4},{L"filler51.exe",NULL,0x10},
        {L"hotdog4.exe",NULL,2},{L"msmoney.exe",L"7.05.1107",0x200},
        {L"pdexplo.exe",L"\0011;\0012",9},{L"pdexplo.exe",L"\0013",0x18},
        {L"pdxwin32.exe",NULL,0x15},{L"pfim80.exe",NULL,0x15},{L"powerpnt.exe",L"\0018",0x200},
        {L"pp70.exe",NULL,0x40},{L"pp80.exe",NULL,0x40},{L"prwin70.exe",NULL,5},
        {L"prwin8.exe",NULL,0x14},{L"prwin9.exe",L"\0019",4},{L"ps80.exe",NULL,0x15},
        {L"qfinder.exe",NULL,0x14},{L"qpw.exe",L"\0017",1},{L"qpw.exe",L"\0018",0x10014},
        {L"qpw.exe",L"\0019",4},{L"rnaapp.exe",NULL,1},{L"sitebuilder.exe",NULL,0x15},
        {L"sizemgr.exe",L"\0013",0x14},{L"softice.exe",L"\0015",0x400},{L"smartctr.exe",L"96.0",1},
        {L"ua80.exe",NULL,0x15},{L"ue32.exe",L"2.00.0.0",0x10},{L"wpwin7.exe",NULL,5},
        {L"wpwin8.exe",NULL,0x14},{L"wpwin9.exe",L"\0019",4}
    };
    for (size_t i = 0; i < ARRAYSIZE(rules); ++i)
        if (!lstrcmpiW(filename,rules[i].name) && shell_version_matches(version,rules[i].version))
            return rules[i].bits;
    return 0;
}

/* 傳統規則也允許將 ANSI 文字以 REG_BINARY 存入。沒有條件的值保留空指標。 */
static BOOL shell_read_constraint(HKEY key, PCWSTR name, WCHAR **text)
{
    *text = NULL;
    DWORD type, bytes = 0;
    LONG status = RegQueryValueExW(key, name, NULL, &type, NULL, &bytes);
    if (status == ERROR_FILE_NOT_FOUND) return TRUE;
    if (status != ERROR_SUCCESS || bytes > INT_MAX - 2) return FALSE;
    BYTE *data = CoTaskMemAlloc((SIZE_T)bytes + 2);
    if (!data) return FALSE;
    status = RegQueryValueExW(key, name, NULL, &type, data, &bytes);
    if (status != ERROR_SUCCESS) { CoTaskMemFree(data); return FALSE; }
    data[bytes] = data[bytes+1] = 0;
    if (type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ) {
        if (bytes % 2) { CoTaskMemFree(data); return FALSE; }
        *text = (WCHAR *)data;
        return TRUE;
    }
    int chars = MultiByteToWideChar(CP_ACP,0,(PCSTR)data,-1,NULL,0);
    if (chars > 0 && (SIZE_T)chars <= SIZE_MAX/sizeof(WCHAR)) {
        *text = CoTaskMemAlloc((SIZE_T)chars * sizeof(WCHAR));
        if (*text && !MultiByteToWideChar(CP_ACP,0,(PCSTR)data,-1,*text,chars)) {
            CoTaskMemFree(*text); *text = NULL;
        }
    }
    CoTaskMemFree(data);
    return *text != NULL;
}

static DWORD shell_app_key_flags(HKEY key, PCWSTR path, struct ShellAppVersion *version)
{
    WCHAR *file = NULL, *patterns = NULL;
    DWORD result = 0;
    if (!shell_read_constraint(key,L"RequiredFile",&file) || !shell_read_constraint(key,L"Version",&patterns))
        goto cleanup;
    if (file && *file) {
        WCHAR resolved[MAX_PATH];
        if (!PathIsRelativeW(file)) {
            if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES) goto cleanup;
        } else {
            if ((unsigned)lstrlenW(path) >= ARRAYSIZE(resolved)) goto cleanup;
            for (int i = 0; (resolved[i] = path[i]) != 0; ++i) {}
            PathRemoveFileSpecW(resolved);
            if (!PathAppendW(resolved,file) || GetFileAttributesW(resolved)==INVALID_FILE_ATTRIBUTES) goto cleanup;
        }
    }
    if (!patterns || shell_version_matches(version,patterns))
        result = shell_key_flags(key,shell_app_flags,ARRAYSIZE(shell_app_flags));
cleanup:
    CoTaskMemFree(file);
    CoTaskMemFree(patterns);
    return result;
}

static DWORD shell_filename_flags(void)
{
    if (GetProcessVersion(0) >= 0x50000) return 0;
    WCHAR path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL,path,ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path)) return 0;
    PCWSTR name = PathFindFileNameW(path);
    struct ShellAppVersion version = {.path=path};
    DWORD flags = shell_builtin_app_flags(name,&version);
    HKEY apps, key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"Software\\Microsoft\\Windows\\CurrentVersion\\ShellCompatibility\\Applications",
                      0,KEY_READ,&apps) == ERROR_SUCCESS) {
        if (RegOpenKeyExW(apps,name,0,KEY_READ,&key) == ERROR_SUCCESS) {
            flags |= shell_app_key_flags(key,path,&version);
            WCHAR subkey[256]; /* Windows 登錄的單一索引鍵名稱上限為 255 個字元。 */
            for (DWORD index = 0;; ++index) {
                DWORD length = ARRAYSIZE(subkey);
                if (RegEnumKeyExW(key,index,subkey,&length,NULL,NULL,NULL,NULL) != ERROR_SUCCESS) break;
                HKEY sub;
                if (RegOpenKeyExW(key,subkey,0,KEY_QUERY_VALUE,&sub) == ERROR_SUCCESS) {
                    flags |= shell_app_key_flags(sub,path,&version);
                    RegCloseKey(sub);
                }
            }
            RegCloseKey(key);
        }
        RegCloseKey(apps);
    }
    CoTaskMemFree(version.block);
    return flags;
}

#define SHELL_WINDOW_FLAGS 0x01000100u
static BOOL CALLBACK shell_class_flags(HWND window, LPARAM found)
{
    DWORD owner = 0;
    GetWindowThreadProcessId(window,&owner);
    if (owner != GetCurrentProcessId()) return TRUE;
    WCHAR name[256];
    int len = GetClassNameW(window,name,ARRAYSIZE(name));
    static const PCWSTR prefixes[] = {L"bosa_sdm_",L"File Open Message Window"};
    for (size_t i=0; i<ARRAYSIZE(prefixes); ++i) {
        int n = lstrlenW(prefixes[i]);
        if (len >= n && CompareStringOrdinal(name,n,prefixes[i],n,TRUE) == CSTR_EQUAL) {
            *(DWORD *)found = SHELL_WINDOW_FLAGS;
            return FALSE;
        }
    }
    return TRUE;
}

/* 此狀態獨佔客體資料區段，由載入器依程序映射為可寫。 */
__declspec(dllexport) struct {
    SRWLOCK lock;
    BOOL filename_done;
    DWORD bits;
} ShellCompatState __attribute__((section(".shstate"))) = {.bits=0x80000000u};

__declspec(dllexport) DWORD WINAPI ShellAppCompatFlags(DWORD mask)
{
    AcquireSRWLockExclusive(&ShellCompatState.lock);
    if (!ShellCompatState.filename_done) {
        for (size_t i = 0; i < ARRAYSIZE(shell_app_flags); ++i) {
            if (!(mask & shell_app_flags[i].bits)) continue;
            ShellCompatState.bits |= shell_filename_flags();
            ShellCompatState.filename_done = TRUE;
            break;
        }
    }
    if ((mask & SHELL_WINDOW_FLAGS) && (ShellCompatState.bits & 0x80000000u)) {
        DWORD found = 0;
        EnumWindows(shell_class_flags,(LPARAM)&found);
        ShellCompatState.bits = (ShellCompatState.bits & ~0x80000000u) | found;
    }
    DWORD result = ShellCompatState.bits;
    ReleaseSRWLockExclusive(&ShellCompatState.lock);
    return result;
}
#undef SHELL_WINDOW_FLAGS
