// AfxReg*：開啟、建立、刪除、讀寫登錄機碼。啟用「每使用者登錄」時，HKEY_CLASSES_ROOT 轉向
// HKEY_CURRENT_USER\Software\Classes；傳入 CAtlTransactionManager 時依其交易代碼改走交易式登錄 API。

// CAtlTransactionManager 的登錄方法：有交易代碼走交易式 API；沒有時只在允許退回時使用一般 API。
static LSTATUS registry_manager_create(const MfcAtlTransactionManager *manager, HKEY root, LPCWSTR path, DWORD options,
                                       REGSAM rights, HKEY *key) {
    if (!manager)
        return RegCreateKeyExW(root, path, 0, NULL, options, rights, NULL, key, NULL);
    if (manager->handle)
        return RegCreateKeyTransactedW(root, path, 0, NULL, options, rights, NULL, key, NULL, manager->handle, NULL);
    return manager->fallback ? RegCreateKeyExW(root, path, 0, NULL, options, rights, NULL, key, NULL)
                             : ERROR_INVALID_FUNCTION;
}

static LSTATUS registry_manager_open(const MfcAtlTransactionManager *manager, HKEY root, LPCWSTR path, DWORD options,
                                     REGSAM rights, HKEY *key) {
    if (!manager)
        return RegOpenKeyExW(root, path, options, rights, key);
    if (manager->handle)
        return RegOpenKeyTransactedW(root, path, options, rights, key, manager->handle, NULL);
    return manager->fallback ? RegOpenKeyExW(root, path, options, rights, key) : ERROR_INVALID_FUNCTION;
}

static LSTATUS registry_manager_delete(const MfcAtlTransactionManager *manager, HKEY root, LPCWSTR path) {
    if (!manager)
        return RegDeleteKeyW(root, path);
    if (manager->handle)
        return RegDeleteKeyTransactedW(root, path, 0, 0, manager->handle, NULL);
    return manager->fallback ? RegDeleteKeyW(root, path) : ERROR_INVALID_FUNCTION;
}

// 依每使用者登錄設定改寫根機碼與子機碼路徑；path 由呼叫端釋放。
static HKEY registry_redirect(HKEY root, LPCWSTR sub_key, MfcString *path) {
    if (root == HKEY_CLASSES_ROOT && AfxGetPerUserRegistration() == TRUE) {
        MfcStringInitPointerW(path, L"Software\\Classes\\");
        MfcStringAppendPointerW(path, sub_key ? sub_key : L"");
        return HKEY_CURRENT_USER;
    }
    MfcStringInitPointerW(path, sub_key ? sub_key : L"");
    return root;
}

LONG WINAPI AfxRegCreateKey(HKEY root, LPCWSTR sub_key, HKEY *key, const MfcAtlTransactionManager *manager) {
    MfcString path;
    root = registry_redirect(root, sub_key, &path);
    *key = NULL;
    const LONG status = registry_manager_create(manager, root, path.characters, 0, KEY_READ | KEY_WRITE, key);
    MfcStringDestroy(&path);
    return status;
}

LONG WINAPI AfxRegOpenKey(HKEY root, LPCWSTR sub_key, HKEY *key, const MfcAtlTransactionManager *manager) {
    MfcString path;
    root = registry_redirect(root, sub_key, &path);
    const LONG status = registry_manager_open(manager, root, path.characters, 0, KEY_READ | KEY_WRITE, key);
    MfcStringDestroy(&path);
    return status;
}

LONG WINAPI AfxRegOpenKeyEx(HKEY root, LPCWSTR sub_key, DWORD options, REGSAM rights, HKEY *key,
                            const MfcAtlTransactionManager *manager) {
    MfcString path;
    root = registry_redirect(root, sub_key, &path);
    const LONG status = registry_manager_open(manager, root, path.characters, options, rights, key);
    MfcStringDestroy(&path);
    return status;
}

LONG WINAPI AfxRegDeleteKey(HKEY root, LPCWSTR sub_key, const MfcAtlTransactionManager *manager) {
    MfcString path;
    root = registry_redirect(root, sub_key, &path);
    const LONG status = registry_manager_delete(manager, root, path.characters);
    MfcStringDestroy(&path);
    return status;
}

LONG WINAPI AfxRegQueryValue(HKEY root, LPCWSTR sub_key, LPWSTR value, LONG *size) {
    MfcString path;
    root = registry_redirect(root, sub_key, &path);
    const LONG status = RegQueryValueW(root, path.characters, value, size);
    MfcStringDestroy(&path);
    return status;
}

LONG WINAPI AfxRegSetValue(HKEY root, LPCWSTR sub_key, DWORD type, LPCWSTR value, DWORD size) {
    MfcString path;
    root = registry_redirect(root, sub_key, &path);
    const LONG status = RegSetValueW(root, path.characters, type, value, size);
    MfcStringDestroy(&path);
    return status;
}

// _AfxSetRegKey：HKEY_CLASSES_ROOT 下設定機碼預設值或具名字串值。
static BOOL registry_set_class_key(LPCWSTR key, LPCWSTR value, LPCWSTR value_name) {
    const size_t length = wcslen(value);
    if (!value_name)
        return AfxRegSetValue(HKEY_CLASSES_ROOT, key, REG_SZ, value, (DWORD)(length * sizeof(WCHAR))) == ERROR_SUCCESS;
    HKEY handle = NULL;
    if (AfxRegCreateKey(HKEY_CLASSES_ROOT, key, &handle, NULL) != ERROR_SUCCESS)
        return FALSE;
    const LONG status = RegSetValueExW(handle, value_name, 0, REG_SZ, (const BYTE *)value,
                                       (DWORD)((length + 1) * sizeof(WCHAR)));
    return RegCloseKey(handle) == ERROR_SUCCESS && status == ERROR_SUCCESS;
}

// _AfxDeleteRegKey：自最深層往上刪除 HKEY_CLASSES_ROOT 下已無子機碼的各層機碼，遇到仍有子機碼的層即停止。
BOOL WINAPI AfxDeleteRegKeyChain(LPCWSTR key) {
    const size_t length = wcslen(key);
    WCHAR *copy = mfc_allocate((length + 1) * sizeof(WCHAR));
    memcpy(copy, key, (length + 1) * sizeof(WCHAR));
    WCHAR *last = copy + length;
    while (last) {
        *last = 0;
        HKEY handle = NULL;
        if (AfxRegOpenKeyEx(HKEY_CLASSES_ROOT, copy, 0, KEY_ENUMERATE_SUB_KEYS, &handle, NULL) != ERROR_SUCCESS)
            break;
        WCHAR scrap[MAX_PATH + 1];
        const BOOL has_child = RegEnumKeyW(handle, 0, scrap, ARRAYSIZE(scrap)) == ERROR_SUCCESS;
        RegCloseKey(handle);
        if (has_child)
            break;
        AfxRegDeleteKey(HKEY_CLASSES_ROOT, copy, NULL);
        last = wcsrchr(copy, L'\\');
    }
    free(copy);
    return TRUE;
}

void WINAPI AfxGetModuleShortFileName(HINSTANCE instance, MfcString *out) {
    WCHAR path[MAX_PATH];
    const DWORD copied = GetModuleFileNameW(instance, path, ARRAYSIZE(path));
    path[copied < ARRAYSIZE(path) ? copied : ARRAYSIZE(path) - 1] = 0;
    WCHAR *buffer = string_prepare(out, MAX_PATH, string_wide);
    if (!GetShortPathNameW(path, buffer, MAX_PATH)) {
        string_release_buffer(out, 0, string_wide);
        string_set(out, path, (int)wcslen(path), string_wide);
        return;
    }
    string_release_buffer(out, -1, string_wide);
}

// shell32 的函式於第一次使用時才解析，避免每個 MFC 程式啟動就載入殼層。
static FARPROC registry_shell_proc(const char *name) {
    static HMODULE module;
    HMODULE loaded = module;
    if (!loaded) {
        loaded = LoadLibraryW(L"shell32.dll");
        if (!loaded)
            return NULL;
        if (InterlockedCompareExchangePointer((void *volatile *)&module, loaded, NULL) != NULL) {
            FreeLibrary(loaded);
            loaded = module;
        }
    }
    return GetProcAddress(loaded, name);
}

typedef struct RegistryShellFileInfo {
    HICON icon;
    int icon_index;
    DWORD attributes;
    WCHAR display_name[MAX_PATH];
    WCHAR type_name[80];
} RegistryShellFileInfo;

// IShellLinkW 只用到 GetPath（第 3 槽）與 Resolve（第 19 槽）。
typedef struct RegistryShellLinkVtable {
    HRESULT (WINAPI *query_interface)(void *, REFIID, void **);
    ULONG (WINAPI *add_ref)(void *);
    ULONG (WINAPI *release)(void *);
    HRESULT (WINAPI *get_path)(void *, LPWSTR, int, void *, DWORD);
    void *slots_4_18[15];
    HRESULT (WINAPI *resolve)(void *, HWND, DWORD);
} RegistryShellLinkVtable;
_Static_assert(offsetof(RegistryShellLinkVtable, resolve) == 19 * sizeof(void *), "IShellLinkW::Resolve");

static const GUID registry_clsid_shell_link = {0x00021401, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID registry_iid_shell_link = {0x000214f9, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID registry_iid_persist_file = {0x0000010b, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

BOOL WINAPI AfxResolveShortcut(MfcWindow *window, LPCWSTR file, LPWSTR out, int count) {
    enum { shgfi_attributes = 0x800, sfgao_link = 0x10000, slr_any_match = 2 };
    if (!out || count <= 0)
        return FALSE;
    *out = 0;
    if (!window || !file)
        return FALSE;
    typedef DWORD_PTR (WINAPI *GetFileInfoProc)(LPCWSTR, DWORD, RegistryShellFileInfo *, UINT, UINT);
    const GetFileInfoProc get_file_info = (GetFileInfoProc)(void *)registry_shell_proc("SHGetFileInfoW");
    RegistryShellFileInfo info;
    memset(&info, 0, sizeof(info));
    if (!get_file_info || !get_file_info(file, 0, &info, sizeof(info), shgfi_attributes) || !(info.attributes & sfgao_link))
        return FALSE;
    // 與 MFC 相同不自行初始化 COM：執行緒尚未初始化時 CoCreateInstance 失敗，視為不是捷徑。
    void **link = NULL;
    BOOL resolved = FALSE;
    if (SUCCEEDED(CoCreateInstance(&registry_clsid_shell_link, NULL, CLSCTX_INPROC_SERVER, &registry_iid_shell_link,
                                   (void **)&link)) && link) {
        const RegistryShellLinkVtable *table = *(const RegistryShellLinkVtable **)link;
        IPersistFile *persist = NULL;
        if (SUCCEEDED(table->query_interface(link, &registry_iid_persist_file, (void **)&persist)) && persist) {
            if (SUCCEEDED(persist->lpVtbl->Load(persist, file, STGM_READ)) &&
                SUCCEEDED(table->resolve(link, window->handle, slr_any_match))) {
                table->get_path(link, out, count, NULL, 0);
                resolved = TRUE;
            }
            persist->lpVtbl->Release(persist);
        }
        table->release(link);
    }
    return resolved;
}
