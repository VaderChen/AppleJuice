// OLE 登錄：伺服器類別、ActiveX 控制項、屬性頁、型別程式庫，以及殼層預覽與縮圖處理常式的登錄與解除。
// 登錄表的每一項是「機碼\0值」相連的兩段字串，%1～%9 由符號表代入：
// %1 CLSID、%2 ProgID、%3 加引號的伺服器路徑、%4 短型別名稱、%5 長型別名稱、%6 應用程式名稱、
// %7 圖示索引、%8 檔案篩選名稱、%9 副檔名。

enum {
    ole_app_type_inplace_server,
    ole_app_type_server,
    ole_app_type_container,
    ole_app_type_dispatch_object,
    ole_app_type_doc_object_server,
    ole_app_type_count,  // 只有上列五種有預設登錄表
    ole_symbol_count = 10,
    ole_guid_text = 39,  // "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}" 含結尾 NUL
    ole_reg_insertable = 1,
    ole_reg_apartment_threading = 2,
    ole_reg_free_threading = 4,
};

#define OLE_PAIR(key, value) key L"\0" value

static const WCHAR *const ole_register_inplace_server[] = {
    OLE_PAIR(L"%2", L"%5"),
    OLE_PAIR(L"%2\\Insertable", L""),
    OLE_PAIR(L"%2\\protocol\\StdFileEditing\\verb\\0", L"&Edit"),
    OLE_PAIR(L"CLSID\\%1", L"%5"),
    OLE_PAIR(L"CLSID\\%1\\Verb\\0", L"&Edit,0,2"),
    OLE_PAIR(L"CLSID\\%1\\Verb\\1", L"&Open,0,2"),
    OLE_PAIR(L"CLSID\\%1\\Insertable", L""),
    OLE_PAIR(L"CLSID\\%1\\AuxUserType\\2", L"%4"),
    OLE_PAIR(L"CLSID\\%1\\AuxUserType\\3", L"%6"),
    OLE_PAIR(L"CLSID\\%1\\MiscStatus", L"32"),
    NULL,
};

static const WCHAR *const ole_register_server[] = {
    OLE_PAIR(L"%2", L"%5"),
    OLE_PAIR(L"%2\\Insertable", L""),
    OLE_PAIR(L"%2\\protocol\\StdFileEditing\\verb\\0", L"&Edit"),
    OLE_PAIR(L"CLSID\\%1", L"%5"),
    OLE_PAIR(L"CLSID\\%1\\Verb\\0", L"&Edit,0,2"),
    OLE_PAIR(L"CLSID\\%1\\Insertable", L""),
    OLE_PAIR(L"CLSID\\%1\\AuxUserType\\2", L"%4"),
    OLE_PAIR(L"CLSID\\%1\\AuxUserType\\3", L"%6"),
    OLE_PAIR(L"CLSID\\%1\\MiscStatus", L"32"),
    NULL,
};

// 容器與 IDispatch 物件只登錄 ProgID 與 CLSID 的顯示名稱。
static const WCHAR *const ole_register_named_class[] = {
    OLE_PAIR(L"%2", L"%5"),
    OLE_PAIR(L"CLSID\\%1", L"%5"),
    NULL,
};

static const WCHAR *const ole_register_doc_object_server[] = {
    OLE_PAIR(L"%2", L"%5"),
    OLE_PAIR(L"%2\\Insertable", L""),
    OLE_PAIR(L"%2\\protocol\\StdFileEditing\\verb\\0", L"&Edit"),
    OLE_PAIR(L"CLSID\\%1", L"%5"),
    OLE_PAIR(L"CLSID\\%1\\Verb\\0", L"&Edit,0,2"),
    OLE_PAIR(L"CLSID\\%1\\Verb\\1", L"&Open,0,2"),
    OLE_PAIR(L"CLSID\\%1\\Insertable", L""),
    OLE_PAIR(L"CLSID\\%1\\AuxUserType\\2", L"%4"),
    OLE_PAIR(L"CLSID\\%1\\AuxUserType\\3", L"%6"),
    OLE_PAIR(L"CLSID\\%1\\MiscStatus", L"32"),
    OLE_PAIR(L"CLSID\\%1\\DocObject", L"0"),
    OLE_PAIR(L"%2\\DocObject", L"0"),
    OLE_PAIR(L"CLSID\\%1\\Printable", L""),
    NULL,
};

// 覆寫表一律以新值取代：伺服器位置、ProgID 對應與預設圖示。EXE 伺服器走 LocalServer32＋OLE 處理常式，
// DLL 伺服器走 InProcServer32。
static const WCHAR *const ole_overwrite_server_exe[] = {
    OLE_PAIR(L"%2\\CLSID", L"%1"),
    OLE_PAIR(L"%2\\protocol\\StdFileEditing\\server", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\ProgID", L"%2"),
    OLE_PAIR(L"CLSID\\%1\\InprocHandler32", L"ole32.dll"),
    OLE_PAIR(L"CLSID\\%1\\LocalServer32", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\DefaultIcon", L"%3,%7"),
    NULL,
};

static const WCHAR *const ole_overwrite_server_dll[] = {
    OLE_PAIR(L"%2\\CLSID", L"%1"),
    OLE_PAIR(L"%2\\protocol\\StdFileEditing\\server", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\ProgID", L"%2"),
    OLE_PAIR(L"CLSID\\%1\\InProcServer32", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\DefaultIcon", L"%3,%7"),
    NULL,
};

static const WCHAR *const ole_overwrite_container[] = {
    OLE_PAIR(L"%2\\CLSID", L"%1"),
    OLE_PAIR(L"CLSID\\%1\\ProgID", L"%2"),
    OLE_PAIR(L"CLSID\\%1\\InprocHandler32", L"ole32.dll"),
    OLE_PAIR(L"CLSID\\%1\\LocalServer32", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\DefaultIcon", L"%3,%7"),
    NULL,
};

static const WCHAR *const ole_overwrite_dispatch_exe[] = {
    OLE_PAIR(L"%2\\CLSID", L"%1"),
    OLE_PAIR(L"CLSID\\%1\\ProgID", L"%2"),
    OLE_PAIR(L"CLSID\\%1\\InprocHandler32", L"ole32.dll"),
    OLE_PAIR(L"CLSID\\%1\\LocalServer32", L"%3"),
    NULL,
};

static const WCHAR *const ole_overwrite_dispatch_dll[] = {
    OLE_PAIR(L"%2\\CLSID", L"%1"),
    OLE_PAIR(L"CLSID\\%1\\ProgID", L"%2"),
    OLE_PAIR(L"CLSID\\%1\\InProcServer32", L"%3"),
    NULL,
};

static const WCHAR *const ole_overwrite_doc_object_server[] = {
    OLE_PAIR(L"%2\\CLSID", L"%1"),
    OLE_PAIR(L"%2\\protocol\\StdFileEditing\\server", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\ProgID", L"%2"),
    OLE_PAIR(L"CLSID\\%1\\InprocHandler32", L"ole32.dll"),
    OLE_PAIR(L"CLSID\\%1\\LocalServer32", L"%3"),
    OLE_PAIR(L"CLSID\\%1\\DefaultIcon", L"%3,%7"),
    OLE_PAIR(L"CLSID\\%1\\DefaultExtension", L"%9, %8"),
    NULL,
};

typedef struct OleAppTypeTables {
    const WCHAR *const *registration, *const *overwrite_exe, *const *overwrite_dll;
} OleAppTypeTables;

static const OleAppTypeTables ole_app_type_tables[ole_app_type_count] = {
    [ole_app_type_inplace_server] = {ole_register_inplace_server, ole_overwrite_server_exe, ole_overwrite_server_dll},
    [ole_app_type_server] = {ole_register_server, ole_overwrite_server_exe, ole_overwrite_server_dll},
    [ole_app_type_container] = {ole_register_named_class, ole_overwrite_container, ole_overwrite_container},
    [ole_app_type_dispatch_object] = {ole_register_named_class, ole_overwrite_dispatch_exe, ole_overwrite_dispatch_dll},
    [ole_app_type_doc_object_server] = {ole_register_doc_object_server, ole_overwrite_doc_object_server,
                                        ole_overwrite_doc_object_server},
};

// 控制項與屬性頁的登錄表以已開啟的 ProgID／CLSID 機碼為根；空機碼代表該機碼本身的預設值。
static const WCHAR *const ole_control_prog_id[] = {
    OLE_PAIR(L"", L"%1"),
    OLE_PAIR(L"CLSID", L"%2"),
    NULL,
};

static const WCHAR *const ole_control_class_id[] = {
    OLE_PAIR(L"", L"%1"),
    OLE_PAIR(L"ProgID", L"%2"),
    OLE_PAIR(L"InprocServer32", L"%3"),
    OLE_PAIR(L"ToolboxBitmap32", L"%3, %4"),
    OLE_PAIR(L"MiscStatus", L"0"),
    OLE_PAIR(L"MiscStatus\\1", L"%5"),
    OLE_PAIR(L"Control", L""),
    OLE_PAIR(L"TypeLib", L"%6"),
    OLE_PAIR(L"Version", L"%7"),
    NULL,
};

static const WCHAR *const ole_property_page_class[] = {
    OLE_PAIR(L"", L"%1"),
    OLE_PAIR(L"InprocServer32", L"%2"),
    NULL,
};

#undef OLE_PAIR

static const WCHAR ole_preview_handlers_path[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers";
static const WCHAR ole_preview_host_interface[] = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
static const WCHAR ole_thumbnail_host_interface[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";

static BOOL ole_string_empty(const MfcString *string) {
    return !string->characters || !*(const WCHAR *)string->characters;
}

static const WCHAR *ole_text(const MfcString *string) {
    return string->characters ? (const WCHAR *)string->characters : L"";
}

static void ole_set_text(MfcString *string, const WCHAR *text) {
    string_set(string, text, text ? (int)wcslen(text) : 0, string_wide);
}

// _AfxRegDeleteKeySucceeded：已刪除、機碼不存在或路徑不存在都算成功。
static BOOL ole_delete_succeeded(LONG status) {
    return status == ERROR_SUCCESS || status == ERROR_BADKEY || status == ERROR_FILE_NOT_FOUND;
}

// 以十進位寫入有號整數，回傳結尾 NUL 的位置以便接續。
static WCHAR *ole_decimal(WCHAR *text, long value) {
    WCHAR digits[12];
    int count = 0;
    unsigned long magnitude = value < 0 ? 0ul - (unsigned long)value : (unsigned long)value;
    do
        digits[count++] = (WCHAR)(L'0' + magnitude % 10);
    while ((magnitude /= 10) != 0);
    if (value < 0)
        *text++ = L'-';
    while (count)
        *text++ = digits[--count];
    *text = 0;
    return text;
}

// AfxGetModuleFileName：模組完整路徑存入 CString。
void WINAPI AfxGetModuleFileName(HINSTANCE instance, MfcString *out) {
    WCHAR path[MAX_PATH];
    const DWORD copied = GetModuleFileNameW(instance, path, ARRAYSIZE(path));
    path[copied < ARRAYSIZE(path) ? copied : ARRAYSIZE(path) - 1] = 0;
    ole_set_text(out, path);
}

// AfxDelRegTreeHelper：先遞迴刪除全部子機碼再刪除本身；HKEY_CLASSES_ROOT 依每使用者登錄設定轉向，
// 子機碼以已開啟的控制代碼為根，不再轉向。
static LONG ole_delete_tree(HKEY root, LPCWSTR path, const MfcAtlTransactionManager *manager) {
    MfcString redirected;
    root = registry_redirect(root, path, &redirected);
    HKEY key = NULL;
    LONG status = registry_manager_open(manager, root, redirected.characters, 0, KEY_READ | KEY_WRITE, &key);
    if (status == ERROR_SUCCESS) {
        WCHAR child[MAX_PATH];
        while ((status = RegEnumKeyW(key, 0, child, ARRAYSIZE(child))) == ERROR_SUCCESS)
            if ((status = ole_delete_tree(key, child, manager)) != ERROR_SUCCESS)
                break;
        RegCloseKey(key);
        if (status == ERROR_NO_MORE_ITEMS || status == ERROR_BADKEY)
            status = registry_manager_delete(manager, root, redirected.characters);
    }
    MfcStringDestroy(&redirected);
    return status;
}

LONG WINAPI AfxDelRegTreeHelper(HKEY root, const MfcString *key, const MfcAtlTransactionManager *manager) {
    return ole_delete_tree(root, ole_text(key), manager);
}

// AfxOleRegisterHelper：依登錄表寫入預設值。不取代時已有值的機碼保留；寫入遭拒（非系統管理員）
// 視為成功並停止，其他錯誤回傳失敗。以 HKEY_CLASSES_ROOT 為根時略過空機碼。
BOOL WINAPI AfxOleRegisterHelper(const LPCWSTR *registration, const LPCWSTR *symbols, int count, BOOL replace,
                                 HKEY root) {
    HKEY class_root = NULL;
    if (root == HKEY_CLASSES_ROOT)
        AfxRegOpenKeyEx(HKEY_CLASSES_ROOT, L"CLSID", 0, KEY_READ, &class_root, NULL);
    MfcString key, value;
    MfcStringInit(&key);
    MfcStringInit(&value);
    BOOL result = TRUE;
    for (; *registration; ++registration) {
        const WCHAR *entry = *registration;
        if (root == HKEY_CLASSES_ROOT && !*entry)
            continue;
        MfcAfxFormatStringsText(&key, entry, symbols, count);
        MfcAfxFormatStringsText(&value, entry + wcslen(entry) + 1, symbols, count);
        if (root == HKEY_CLASSES_ROOT && ole_string_empty(&key))
            continue;
        if (!replace) {
            WCHAR existing[256];
            LONG size = sizeof(existing);
            if (AfxRegQueryValue(root, ole_text(&key), existing, &size) == ERROR_SUCCESS)
                continue;
        }
        const LONG status = AfxRegSetValue(root, ole_text(&key), REG_SZ, ole_text(&value),
                                           (DWORD)(wcslen(ole_text(&value)) * sizeof(WCHAR)));
        if (status != ERROR_SUCCESS) {
            result = status == ERROR_ACCESS_DENIED;
            break;
        }
    }
    if (class_root)
        RegCloseKey(class_root);
    MfcStringDestroy(&value);
    MfcStringDestroy(&key);
    return result;
}

// AfxOleUnregisterHelper：依登錄表刪除 HKEY_CLASSES_ROOT 下的機碼，連同因此變空的上層機碼。
BOOL WINAPI AfxOleUnregisterHelper(const LPCWSTR *registration, const LPCWSTR *symbols, int count, HKEY root) {
    HKEY class_root = NULL;
    if (root == HKEY_CLASSES_ROOT)
        AfxRegOpenKeyEx(HKEY_CLASSES_ROOT, L"CLSID", 0, KEY_READ, &class_root, NULL);
    MfcString key;
    MfcStringInit(&key);
    for (; *registration; ++registration) {
        const WCHAR *entry = *registration;
        if (root == HKEY_CLASSES_ROOT && !*entry)
            continue;
        MfcAfxFormatStringsText(&key, entry, symbols, count);
        if (root == HKEY_CLASSES_ROOT && ole_string_empty(&key))
            continue;
        AfxDeleteRegKeyChain(ole_text(&key));
    }
    if (class_root)
        RegCloseKey(class_root);
    MfcStringDestroy(&key);
    return TRUE;
}

typedef struct OleSymbolTable {
    const WCHAR *view[ole_symbol_count];
    WCHAR class_id[ole_guid_text + 1];
    WCHAR icon[16];
    MfcString path, quoted_path, extension, application;
} OleSymbolTable;

static void ole_symbols_destroy(OleSymbolTable *table) {
    mfc_app_text_release(&table->application);
    MfcStringDestroy(&table->extension);
    MfcStringDestroy(&table->quoted_path);
    MfcStringDestroy(&table->path);
}

// 由篩選名稱「說明 (*.ext)」取出「.ext」；格式不符時為空字串。
static void ole_extension_from_filter(MfcString *out, const WCHAR *filter) {
    const WCHAR *open = filter ? wcschr(filter, L'(') : NULL;
    const WCHAR *dot = open ? wcschr(open + 1, L'.') : NULL;
    const WCHAR *close = dot ? wcschr(dot, L')') : NULL;
    if (!close) {
        ole_set_text(out, L"");
        return;
    }
    string_set(out, dot, (int)(close - dot), string_wide);
}

// _AfxOleMakeSymbolTable：CLSID 字串、ProgID、加引號的模組路徑、型別名稱、應用程式名稱、可取出的圖示索引、
// 篩選名稱與副檔名。
static BOOL ole_symbols_make(OleSymbolTable *table, REFCLSID clsid, LPCWSTR class_name, LPCWSTR short_type,
                             LPCWSTR long_type, int icon_index, LPCWSTR filter_name, LPCWSTR filter_extension) {
    memset(table->view, 0, sizeof(table->view));
    table->application = (MfcString){0};
    MfcStringInit(&table->path);
    MfcStringInit(&table->quoted_path);
    MfcStringInit(&table->extension);
    LPOLESTR text = NULL;
    StringFromCLSID(clsid, &text);
    if (!text)
        return FALSE;
    lstrcpynW(table->class_id, text, ARRAYSIZE(table->class_id));
    CoTaskMemFree(text);

    const MfcModuleState *module = AfxGetModuleState();
    AfxGetModuleFileName(module->instance, &table->path);
    ole_set_text(&table->quoted_path, L"\"");
    MfcStringAppendPointerW(&table->quoted_path, ole_text(&table->path));
    MfcStringAppendPointerW(&table->quoted_path, L"\"");
    if (icon_index) {
        typedef HICON (WINAPI *ExtractIconProc)(HINSTANCE, LPCWSTR, UINT);
        const ExtractIconProc extract = (ExtractIconProc)(void *)registry_shell_proc("ExtractIconW");
        const HICON icon = extract ? extract(module->instance, ole_text(&table->path), (UINT)icon_index) : NULL;
        if (icon)
            DestroyIcon(icon);
        else
            icon_index = 0;  // 模組沒有這個圖示時改用第一個
    }
    ole_decimal(table->icon, icon_index);
    if (filter_extension && *filter_extension)
        ole_set_text(&table->extension, filter_extension);
    else
        ole_extension_from_filter(&table->extension, filter_name);

    table->view[0] = table->class_id;
    table->view[1] = class_name;
    table->view[2] = ole_text(&table->quoted_path);
    table->view[3] = short_type;
    table->view[4] = long_type;
    table->view[5] = mfc_app_text_to_wide(&table->application, module->application_name);
    table->view[6] = table->icon;
    table->view[7] = filter_name;
    table->view[8] = ole_text(&table->extension);
    return TRUE;
}

// 未指定登錄表時依應用程式類型取預設表；覆寫表另依目前模組是 DLL 或 EXE 選擇。
static BOOL ole_server_tables(int app_type, const LPCWSTR **registration, const LPCWSTR **overwrite) {
    if (*registration && *overwrite)
        return TRUE;
    if (app_type < 0 || app_type >= ole_app_type_count)
        return FALSE;
    const OleAppTypeTables *tables = &ole_app_type_tables[app_type];
    if (!*registration)
        *registration = (const LPCWSTR *)tables->registration;
    if (!*overwrite)
        *overwrite = (const LPCWSTR *)(AfxGetModuleState()->dll ? tables->overwrite_dll : tables->overwrite_exe);
    return TRUE;
}

BOOL WINAPI AfxOleRegisterServerClass(REFCLSID clsid, LPCWSTR class_name, LPCWSTR short_type, LPCWSTR long_type,
                                      int app_type, LPCWSTR *registration, LPCWSTR *overwrite, int icon_index,
                                      LPCWSTR filter_name, LPCWSTR filter_extension) {
    const LPCWSTR *entries = (const LPCWSTR *)registration, *replace = (const LPCWSTR *)overwrite;
    if (!ole_server_tables(app_type, &entries, &replace))
        return FALSE;
    OleSymbolTable table;
    BOOL result = FALSE;
    if (ole_symbols_make(&table, clsid, class_name, short_type, long_type, icon_index, filter_name, filter_extension)) {
        result = AfxOleRegisterHelper(entries, table.view, ole_symbol_count, FALSE, HKEY_CLASSES_ROOT);
        if (result && replace)
            result = AfxOleRegisterHelper(replace, table.view, ole_symbol_count, TRUE, HKEY_CLASSES_ROOT);
    }
    ole_symbols_destroy(&table);
    return result;
}

BOOL WINAPI AfxOleRegisterServerClassNoExtension(REFCLSID clsid, LPCWSTR class_name, LPCWSTR short_type,
                                                 LPCWSTR long_type, int app_type, LPCWSTR *registration,
                                                 LPCWSTR *overwrite, int icon_index, LPCWSTR filter_name) {
    return AfxOleRegisterServerClass(clsid, class_name, short_type, long_type, app_type, registration, overwrite,
                                     icon_index, filter_name, NULL);
}

BOOL WINAPI AfxOleUnregisterServerClass(REFCLSID clsid, LPCWSTR class_name, LPCWSTR short_type, LPCWSTR long_type,
                                        int app_type, LPCWSTR *registration, LPCWSTR *overwrite) {
    if (app_type < 0 || app_type >= ole_app_type_count)
        return FALSE;
    const LPCWSTR *entries = (const LPCWSTR *)registration, *replace = (const LPCWSTR *)overwrite;
    ole_server_tables(app_type, &entries, &replace);
    OleSymbolTable table;
    BOOL result = FALSE;
    if (ole_symbols_make(&table, clsid, class_name, short_type, long_type, 0, NULL, NULL)) {
        result = AfxOleUnregisterHelper(entries, table.view, ole_symbol_count, HKEY_CLASSES_ROOT);
        if (result && replace)
            result = AfxOleUnregisterHelper(replace, table.view, ole_symbol_count, HKEY_CLASSES_ROOT);
    }
    ole_symbols_destroy(&table);
    return result;
}

// AfxOleUnregisterClass：同時登錄 16 位元伺服器時只移除 32 位元伺服器與工具箱圖示，
// 否則刪除整個 CLSID 機碼與 ProgID 機碼。
BOOL WINAPI AfxOleUnregisterClass(REFCLSID clsid, LPCWSTR prog_id) {
    WCHAR class_id[ole_guid_text];
    if (StringFromGUID2(clsid, class_id, ARRAYSIZE(class_id)) != ole_guid_text)
        return FALSE;
    MfcString key;
    MfcStringInitPointerW(&key, L"CLSID\\");
    MfcStringAppendPointerW(&key, class_id);
    const int base = (int)wcslen(ole_text(&key));
    MfcStringAppendPointerW(&key, L"\\InprocServer");
    HKEY probe = NULL;
    const LONG status = AfxRegOpenKeyEx(HKEY_CLASSES_ROOT, ole_text(&key), 0, READ_CONTROL, &probe, NULL);
    if (probe)
        RegCloseKey(probe);
    BOOL result;
    if (status == ERROR_SUCCESS) {
        MfcStringAppendPointerW(&key, L"32");
        const BOOL server = ole_delete_succeeded(AfxRegDeleteKey(HKEY_CLASSES_ROOT, ole_text(&key), NULL));
        string_set_length(&key, base, string_wide);
        MfcStringAppendPointerW(&key, L"\\ToolboxBitmap32");
        const LONG bitmap = AfxRegDeleteKey(HKEY_CLASSES_ROOT, ole_text(&key), NULL);
        result = server && ole_delete_succeeded(bitmap);
    } else {
        string_set_length(&key, base, string_wide);
        result = ole_delete_succeeded(ole_delete_tree(HKEY_CLASSES_ROOT, ole_text(&key), NULL));
        if (prog_id && *prog_id) {
            const LONG removed = ole_delete_tree(HKEY_CLASSES_ROOT, prog_id, NULL);
            result = result && ole_delete_succeeded(removed);
        }
    }
    MfcStringDestroy(&key);
    return result;
}

// 型別名稱取自模組資源鏈的字串表，找不到時以 CLSID 字串代替。
static void ole_type_name(MfcString *out, UINT id, const WCHAR *class_id) {
    if (!string_load_resource(out, id))
        ole_set_text(out, class_id);
}

// AfxOleInprocRegisterHelper：加上 Insertable 機碼與 ThreadingModel。EXE 伺服器沒有 InprocServer32 時
// 不需要執行緒模型；任一步失敗即移除剛加的 Insertable 機碼。
BOOL WINAPI AfxOleInprocRegisterHelper(HKEY prog_key, HKEY class_key, int flags) {
    BOOL result = TRUE;
    const BOOL insertable = (flags & ole_reg_insertable) != 0;
    if (insertable) {
        HKEY prog_insertable = NULL, class_insertable = NULL;
        if (RegCreateKeyExW(prog_key, L"Insertable", 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, NULL,
                            &prog_insertable, NULL) != ERROR_SUCCESS ||
            RegCreateKeyExW(class_key, L"Insertable", 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, NULL,
                            &class_insertable, NULL) != ERROR_SUCCESS)
            result = FALSE;
        if (class_insertable)
            RegCloseKey(class_insertable);
        if (prog_insertable)
            RegCloseKey(prog_insertable);
    }
    if (result) {
        const WCHAR *model = NULL;
        if (flags & ole_reg_apartment_threading)
            model = L"Apartment";
        if (flags & ole_reg_free_threading)
            model = L"Free";
        if ((flags & (ole_reg_apartment_threading | ole_reg_free_threading)) ==
            (ole_reg_apartment_threading | ole_reg_free_threading))
            model = L"Both";
        if (model) {
            HKEY server = NULL;
            if (RegOpenKeyExW(class_key, L"InprocServer32", 0, KEY_WRITE, &server) == ERROR_SUCCESS) {
                result = RegSetValueExW(server, L"ThreadingModel", 0, REG_SZ, (const BYTE *)model,
                                        (DWORD)((wcslen(model) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS;
                RegCloseKey(server);
            } else {
                if (!AfxGetModuleState()->dll)
                    return TRUE;
                result = FALSE;
            }
        }
        if (result)
            return TRUE;
    }
    if (insertable) {
        RegDeleteKeyW(class_key, L"Insertable");
        RegDeleteKeyW(prog_key, L"Insertable");
    }
    return FALSE;
}

// AfxOleRegisterControlClass：在 CLSID 與 ProgID 機碼下登錄控制項；每使用者登錄時改寫到
// HKEY_CURRENT_USER\Software\Classes。
BOOL WINAPI AfxOleRegisterControlClass(HINSTANCE instance, REFCLSID clsid, LPCWSTR prog_id, UINT type_name_id,
                                       UINT bitmap_id, int flags, DWORD misc_status, REFGUID type_library,
                                       WORD major, WORD minor) {
    WCHAR class_id[ole_guid_text], library_id[ole_guid_text];
    if (!prog_id || StringFromGUID2(clsid, class_id, ARRAYSIZE(class_id)) != ole_guid_text ||
        StringFromGUID2(type_library, library_id, ARRAYSIZE(library_id)) != ole_guid_text)
        return FALSE;
    MfcString path, type_name, class_path, prog_path;
    MfcStringInit(&path);
    MfcStringInit(&type_name);
    AfxGetModuleFileName(instance, &path);
    ole_type_name(&type_name, type_name_id, class_id);
    WCHAR bitmap[16], misc[16], version[16];
    ole_decimal(bitmap, (long)(int)bitmap_id);
    ole_decimal(misc, (long)misc_status);
    WCHAR *dot = ole_decimal(version, major);
    *dot = L'.';
    ole_decimal(dot + 1, minor);

    HKEY root = HKEY_CLASSES_ROOT;
    const WCHAR *prefix = L"";
    if (AfxGetPerUserRegistration() == TRUE) {
        root = HKEY_CURRENT_USER;
        prefix = L"Software\\Classes\\";
    }
    MfcStringInitPointerW(&class_path, prefix);
    MfcStringAppendPointerW(&class_path, L"CLSID\\");
    MfcStringAppendPointerW(&class_path, class_id);
    MfcStringInitPointerW(&prog_path, prefix);
    MfcStringAppendPointerW(&prog_path, prog_id);

    BOOL result = FALSE;
    HKEY class_key = NULL, prog_key = NULL;
    if (wcslen(ole_text(&class_path)) < MAX_PATH && wcslen(ole_text(&prog_path)) < MAX_PATH &&
        RegCreateKeyExW(root, ole_text(&class_path), 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, NULL,
                        &class_key, NULL) == ERROR_SUCCESS &&
        RegCreateKeyExW(root, ole_text(&prog_path), 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, NULL,
                        &prog_key, NULL) == ERROR_SUCCESS) {
        const WCHAR *prog_symbols[] = {ole_text(&type_name), class_id};
        if (AfxOleRegisterHelper(ole_control_prog_id, prog_symbols, ARRAYSIZE(prog_symbols), TRUE, prog_key)) {
            const WCHAR *class_symbols[] = {ole_text(&type_name), prog_id, ole_text(&path), bitmap, misc,
                                            library_id, version};
            if (AfxOleRegisterHelper(ole_control_class_id, class_symbols, ARRAYSIZE(class_symbols), TRUE, class_key))
                result = AfxOleInprocRegisterHelper(prog_key, class_key, flags);
        }
    }
    if (prog_key)
        RegCloseKey(prog_key);
    if (class_key)
        RegCloseKey(class_key);
    MfcStringDestroy(&prog_path);
    MfcStringDestroy(&class_path);
    MfcStringDestroy(&type_name);
    MfcStringDestroy(&path);
    return result;
}

BOOL WINAPI AfxOleRegisterPropertyPageClass(HINSTANCE instance, REFCLSID clsid, UINT type_name_id, int flags) {
    WCHAR class_id[ole_guid_text];
    if (StringFromGUID2(clsid, class_id, ARRAYSIZE(class_id)) != ole_guid_text)
        return FALSE;
    MfcString path, type_name, key;
    MfcStringInit(&path);
    MfcStringInit(&type_name);
    AfxGetModuleFileName(instance, &path);
    ole_type_name(&type_name, type_name_id, class_id);
    MfcStringInitPointerW(&key, L"CLSID\\");
    MfcStringAppendPointerW(&key, class_id);
    BOOL result = FALSE;
    HKEY class_key = NULL;
    if (AfxRegCreateKey(HKEY_CLASSES_ROOT, ole_text(&key), &class_key, NULL) == ERROR_SUCCESS) {
        const WCHAR *symbols[] = {ole_text(&type_name), ole_text(&path)};
        result = AfxOleRegisterHelper(ole_property_page_class, symbols, ARRAYSIZE(symbols), TRUE, class_key);
        if (result)
            result = AfxOleInprocRegisterHelper(NULL, class_key, flags);
    }
    if (class_key)
        RegCloseKey(class_key);
    MfcStringDestroy(&key);
    MfcStringDestroy(&type_name);
    MfcStringDestroy(&path);
    return result;
}

BOOL WINAPI AfxOleRegisterPropertyPageClassDefault(HINSTANCE instance, REFCLSID clsid, UINT type_name_id) {
    return AfxOleRegisterPropertyPageClass(instance, clsid, type_name_id, 0);
}

// AfxOleRegisterTypeLib：載入模組（或同目錄指定檔名）的型別程式庫，識別碼相符才登錄；
// 每使用者登錄時優先使用 RegisterTypeLibForUser。
BOOL WINAPI AfxOleRegisterTypeLib(HINSTANCE instance, REFGUID type_library, LPCWSTR file_name, LPCWSTR help_dir) {
    MfcString path;
    MfcStringInit(&path);
    AfxGetModuleFileName(instance, &path);
    if (file_name) {
        const WCHAR *slash = wcsrchr(ole_text(&path), L'\\');
        if (slash)
            string_set_length(&path, (int)(slash - ole_text(&path)) + 1, string_wide);
        MfcStringAppendPointerW(&path, file_name);
    }
    ITypeLib *library = NULL;
    BOOL result = FALSE;
    if (SUCCEEDED(LoadTypeLib(ole_text(&path), &library)) && library) {
        GUID actual = GUID_NULL;
        TLIBATTR *attributes = NULL;
        if (SUCCEEDED(library->lpVtbl->GetLibAttr(library, &attributes)) && attributes) {
            actual = attributes->guid;
            library->lpVtbl->ReleaseTLibAttr(library, attributes);
        }
        if (IsEqualGUID(&actual, type_library)) {
            typedef HRESULT (WINAPI *RegisterProc)(ITypeLib *, LPCOLESTR, LPCOLESTR);
            RegisterProc for_user = NULL;
            if (AfxGetPerUserRegistration() == TRUE) {
                const HMODULE automation = GetModuleHandleW(L"OLEAUT32.DLL");
                if (automation)
                    for_user = (RegisterProc)(void *)GetProcAddress(automation, "RegisterTypeLibForUser");
            }
            const WCHAR *help = help_dir ? help_dir : L"";
            const HRESULT status = for_user ? for_user(library, ole_text(&path), help)
                                            : RegisterTypeLib(library, ole_text(&path), help);
            result = SUCCEEDED(status);
        }
        library->lpVtbl->Release(library);
    }
    MfcStringDestroy(&path);
    return result;
}

static BOOL ole_name_is(const WCHAR *name, const WCHAR *expected) {
    return CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, name, -1, expected, -1) == CSTR_EQUAL;
}

// 移除型別程式庫內各介面（含 dispinterface）的 Interface\{IID} 登錄。
static void ole_unregister_interfaces(ITypeLib *library) {
    WCHAR key[64] = L"Interface\\";
    const size_t prefix = wcslen(key);
    const UINT count = library->lpVtbl->GetTypeInfoCount(library);
    for (UINT index = 0; index < count; ++index) {
        TYPEKIND kind;
        if (FAILED(library->lpVtbl->GetTypeInfoType(library, index, &kind)) ||
            (kind != TKIND_DISPATCH && kind != TKIND_INTERFACE))
            continue;
        ITypeInfo *info = NULL;
        if (FAILED(library->lpVtbl->GetTypeInfo(library, index, &info)) || !info)
            continue;
        TYPEATTR *attributes = NULL;
        if (SUCCEEDED(info->lpVtbl->GetTypeAttr(info, &attributes)) && attributes) {
            StringFromGUID2(&attributes->guid, key + prefix, (int)(ARRAYSIZE(key) - prefix));
            ole_delete_tree(HKEY_CLASSES_ROOT, key, NULL);
            info->lpVtbl->ReleaseTypeAttr(info, attributes);
        }
        info->lpVtbl->Release(info);
    }
}

// AfxOleUnregisterTypeLib：逐版本、逐地區設定刪除 TYPELIB\{LIBID}。同一地區設定另有 win64 登錄時只刪 win32，
// 保留其餘登錄；全部刪除後若型別程式庫已無法依登錄載入，再移除其介面登錄。
BOOL WINAPI AfxOleUnregisterTypeLib(REFGUID type_library, WORD major, WORD minor, LCID locale) {
    ITypeLib *library = NULL;
    if (major && FAILED(LoadRegTypeLib(type_library, major, minor, locale, &library)))
        library = NULL;
    WCHAR library_id[ole_guid_text];
    if (StringFromGUID2(type_library, library_id, ARRAYSIZE(library_id)) != ole_guid_text) {
        if (library)
            library->lpVtbl->Release(library);
        return FALSE;
    }
    MfcString key;
    MfcStringInitPointerW(&key, L"TYPELIB\\");
    MfcStringAppendPointerW(&key, library_id);

    BOOL partial = FALSE;
    LONG partial_status = ERROR_SUCCESS;
    HKEY library_key = NULL;
    if (AfxRegOpenKeyEx(HKEY_CLASSES_ROOT, ole_text(&key), 0, KEY_READ | DELETE, &library_key, NULL) ==
        ERROR_SUCCESS) {
        WCHAR version[MAX_PATH], locale_name[MAX_PATH];
        DWORD version_index = 0;
        while (RegEnumKeyW(library_key, version_index, version, ARRAYSIZE(version)) == ERROR_SUCCESS) {
            HKEY version_key = NULL;
            if (RegOpenKeyExW(library_key, version, 0, KEY_READ | DELETE, &version_key) != ERROR_SUCCESS) {
                ++version_index;
                continue;
            }
            BOOL kept_win64 = FALSE;
            DWORD locale_index = 0;
            while (RegEnumKeyW(version_key, locale_index, locale_name, ARRAYSIZE(locale_name)) == ERROR_SUCCESS) {
                if (ole_name_is(locale_name, L"HELPDIR") || ole_name_is(locale_name, L"FLAGS")) {
                    ++locale_index;
                    continue;
                }
                HKEY locale_key = NULL;
                if (RegOpenKeyExW(version_key, locale_name, 0, KEY_READ | DELETE, &locale_key) != ERROR_SUCCESS) {
                    ++locale_index;
                    continue;
                }
                HKEY win64 = NULL;
                if (RegOpenKeyExW(locale_key, L"win64", 0, READ_CONTROL, &win64) == ERROR_SUCCESS) {
                    RegCloseKey(win64);
                    partial_status = ole_delete_tree(locale_key, L"win32", NULL);
                    kept_win64 = TRUE;
                    RegCloseKey(locale_key);
                    ++locale_index;
                    continue;
                }
                RegCloseKey(locale_key);
                // 刪除成功後索引位移，從頭重新列舉。
                if (ole_delete_tree(version_key, locale_name, NULL) == ERROR_SUCCESS)
                    locale_index = 0;
                else
                    ++locale_index;
            }
            RegCloseKey(version_key);
            if (kept_win64) {
                partial = TRUE;
                ++version_index;
            } else if (ole_delete_tree(library_key, version, NULL) == ERROR_SUCCESS) {
                version_index = 0;
            } else {
                ++version_index;
            }
        }
        RegCloseKey(library_key);
    }
    const LONG status = partial ? partial_status : ole_delete_tree(HKEY_CLASSES_ROOT, ole_text(&key), NULL);
    const BOOL result = ole_delete_succeeded(status);
    if (result && library) {
        ITypeLib *remaining = NULL;
        if (SUCCEEDED(LoadRegTypeLib(type_library, major, minor, locale, &remaining)) && remaining)
            remaining->lpVtbl->Release(remaining);
        else
            ole_unregister_interfaces(library);
    }
    if (library)
        library->lpVtbl->Release(library);
    MfcStringDestroy(&key);
    return result;
}

// AfxRegisterPreviewHandler：在 PreviewHandlers 清單登錄說明，並把副檔名的預覽殼層擴充指向該 CLSID。
BOOL WINAPI AfxRegisterPreviewHandler(LPCWSTR class_id, LPCWSTR short_name, LPCWSTR extension) {
    MfcString description, key;
    MfcStringInitPointerW(&description, short_name ? short_name : L"");
    MfcStringAppendPointerW(&description, L" Preview Handler");
    BOOL result = FALSE;
    HKEY handlers = NULL;
    RegCreateKeyExW(HKEY_LOCAL_MACHINE, ole_preview_handlers_path, 0, NULL, REG_OPTION_NON_VOLATILE,
                    KEY_READ | KEY_WRITE, NULL, &handlers, NULL);
    if (RegSetValueExW(handlers, class_id, 0, REG_SZ, (const BYTE *)ole_text(&description),
                       (DWORD)((wcslen(ole_text(&description)) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS) {
        MfcStringInitPointerW(&key, extension ? extension : L"");
        MfcStringAppendPointerW(&key, L"\\ShellEx\\");
        MfcStringAppendPointerW(&key, ole_preview_host_interface);
        HKEY shell = NULL;
        RegCreateKeyExW(HKEY_CLASSES_ROOT, ole_text(&key), 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE,
                        NULL, &shell, NULL);
        const size_t length = class_id ? wcslen(class_id) : 0;
        result = RegSetValueExW(shell, NULL, 0, REG_SZ, (const BYTE *)class_id, (DWORD)(length * sizeof(WCHAR))) ==
                 ERROR_SUCCESS;
        if (shell)
            RegCloseKey(shell);
        MfcStringDestroy(&key);
    }
    if (handlers)
        RegCloseKey(handlers);
    MfcStringDestroy(&description);
    return result;
}

// AfxRegisterThumbnailHandler：副檔名的縮圖殼層擴充指向該 CLSID，並在副檔名機碼寫入 Treatment。
BOOL WINAPI AfxRegisterThumbnailHandler(LPCWSTR class_id, LPCWSTR extension, DWORD treatment) {
    MfcString key;
    MfcStringInitPointerW(&key, extension ? extension : L"");
    MfcStringAppendPointerW(&key, L"\\ShellEx\\");
    MfcStringAppendPointerW(&key, ole_thumbnail_host_interface);
    HKEY handle = NULL;
    RegCreateKeyExW(HKEY_CLASSES_ROOT, ole_text(&key), 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, NULL,
                    &handle, NULL);
    const size_t length = class_id ? wcslen(class_id) : 0;
    BOOL result = FALSE;
    if (RegSetValueExW(handle, NULL, 0, REG_SZ, (const BYTE *)class_id, (DWORD)(length * sizeof(WCHAR))) ==
        ERROR_SUCCESS) {
        if (handle)
            RegCloseKey(handle);
        handle = NULL;
        RegOpenKeyExW(HKEY_CLASSES_ROOT, extension, 0, KEY_READ | KEY_WRITE, &handle);
        RegSetValueExW(handle, L"Treatment", 0, REG_DWORD, (const BYTE *)&treatment, sizeof(treatment));
        result = TRUE;
    }
    if (handle)
        RegCloseKey(handle);
    MfcStringDestroy(&key);
    return result;
}

// AfxUnRegisterPreviewHandler：移除 PreviewHandlers 清單項目與 CLSID 機碼樹。
BOOL WINAPI AfxUnRegisterPreviewHandler(LPCWSTR class_id) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ole_preview_handlers_path, 0, KEY_READ | KEY_WRITE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, class_id);
        RegCloseKey(key);
    }
    key = NULL;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"CLSID", 0, KEY_READ | KEY_WRITE, &key) == ERROR_SUCCESS) {
        if (class_id && *class_id)
            RegDeleteTreeW(key, class_id);
        RegCloseKey(key);
    }
    return TRUE;
}
