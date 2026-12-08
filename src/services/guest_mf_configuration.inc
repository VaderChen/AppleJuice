namespace {
constexpr WCHAR configuration_root[] = L"SOFTWARE\\Microsoft\\Windows Media Foundation";
constexpr WCHAR policy_root[] = L"SOFTWARE\\Policies\\Microsoft\\Windows Media Foundation";
constexpr DWORD writable_store = 0x0001;
constexpr DWORD enumerate_subkeys = 0x1000;

HKEY configuration_hive(DWORD scope) {
    if (scope == 0) return HKEY_LOCAL_MACHINE;
    if (scope == 1) return HKEY_CURRENT_USER;
    return HKEY_USERS;
}

class ConfigurationKey {
    HKEY key_{};
public:
    ConfigurationKey() = default;
    ConfigurationKey(const ConfigurationKey&) = delete;
    ConfigurationKey& operator=(const ConfigurationKey&) = delete;
    ~ConfigurationKey() { if (key_) RegCloseKey(key_); }
    HKEY get() const { return key_; }
    HKEY *put() { return &key_; }
    HKEY take() { const HKEY key = key_; key_ = nullptr; return key; }
};

LSTATUS open_configuration_key(DWORD scope, const WCHAR *root, const WCHAR *subkey, SIZE_T length,
                              REGSAM access, bool create, HKEY *key) {
    const SIZE_T prefix = wcslen(root);
    if (length > SIZE_MAX / sizeof(WCHAR) - prefix - 2) return ERROR_OUTOFMEMORY;
    const SIZE_T size = length ? prefix + length + 2 : prefix + 1;
    auto *path = static_cast<WCHAR *>(HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR)));
    if (!path) return ERROR_OUTOFMEMORY;
    memcpy(path, root, prefix * sizeof(WCHAR));
    if (length) {
        path[prefix] = L'\\';
        memcpy(path + prefix + 1, subkey, length * sizeof(WCHAR));
    }
    path[size - 1] = 0;
    const HKEY hive = configuration_hive(scope);
    const LSTATUS status = create ? RegCreateKeyExW(hive, path, 0, nullptr, REG_OPTION_NON_VOLATILE,
                                                   access, nullptr, key, nullptr)
                                  : RegOpenKeyExW(hive, path, 0, access, key);
    HeapFree(GetProcessHeap(), 0, path);
    return status;
}

HRESULT configuration_value(DWORD scope, const WCHAR *name, DWORD type, void *value, DWORD *size) {
    if (!name) return E_INVALIDARG;
    const WCHAR *separator = wcsrchr(name, L'\\');
    const SIZE_T length = separator ? static_cast<SIZE_T>(separator - name) : 0;
    ConfigurationKey key;
    const LSTATUS opened = open_configuration_key(scope, configuration_root, name, length, KEY_READ, false, key.put());
    if (opened) return HRESULT_FROM_WIN32(opened);
    const WCHAR *entry = separator ? separator + 1 : name;
    // DWORD 空值名稱只檢查機碼，保留呼叫前清成零的輸出。
    if (type == RRF_RT_REG_DWORD && !*entry) return S_OK;
    return RegGetValueW(key.get(), nullptr, entry, type, nullptr, value, size) == ERROR_SUCCESS ? S_OK : E_FAIL;
}

class ConfigurationStore final : public INamedPropertyStore {
    Lifetime life_;
    HKEY key_{};
    bool subkeys_{};
public:
    ConfigurationStore(HKEY key, bool subkeys) : key_(key), subkeys_(subkeys) {}
    ~ConfigurationStore() { if (key_) RegCloseKey(key_); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    HRESULT STDMETHODCALLTYPE GetNamedValue(LPCWSTR name, PROPVARIANT *out) override {
        if (!out) return E_POINTER;
        if (!key_) return E_FAIL;
        DWORD type = 0, size = 0;
        if (RegQueryValueExW(key_, name, nullptr, &type, nullptr, &size)) return MF_E_INVALIDNAME;

        PROPVARIANT result{};
        BYTE *data = nullptr;
        const DWORD original_type = type;
        switch (type) {
        case REG_DWORD:
            result.vt = VT_I4;
            size = sizeof(result.lVal);
            data = reinterpret_cast<BYTE *>(&result.lVal);
            break;
        case REG_QWORD:
            result.vt = VT_I8;
            size = sizeof(result.hVal);
            data = reinterpret_cast<BYTE *>(&result.hVal);
            break;
        case REG_SZ:
        case REG_EXPAND_SZ:
            if (size % sizeof(WCHAR) != 0) return MF_E_INVALIDTYPE;
            if (static_cast<SIZE_T>(size) + sizeof(WCHAR) < size) return E_OUTOFMEMORY;
            result.vt = VT_LPWSTR;
            result.pwszVal = static_cast<WCHAR *>(CoTaskMemAlloc(static_cast<SIZE_T>(size) + sizeof(WCHAR)));
            if (!result.pwszVal) return E_OUTOFMEMORY;
            data = reinterpret_cast<BYTE *>(result.pwszVal);
            break;
        default:
            return MF_E_INVALIDTYPE;
        }
        const LSTATUS status = RegQueryValueExW(key_, name, nullptr, &type, data, &size);
        if (status || type != original_type) {
            if (result.vt == VT_LPWSTR) CoTaskMemFree(result.pwszVal);
            return MF_E_INVALIDNAME;
        }
        if (result.vt == VT_LPWSTR) result.pwszVal[size / sizeof(WCHAR)] = 0;
        *out = result;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetNamedValue(LPCWSTR name, REFPROPVARIANT value) override {
        if (!key_) return E_FAIL;
        if (value.vt == VT_EMPTY) {
            const LSTATUS status = subkeys_ ? RegDeleteKeyW(key_, name) : RegDeleteValueW(key_, name);
            return HRESULT_FROM_WIN32(status);
        }
        if (value.vt == VT_I4) {
            const LSTATUS status = RegSetValueExW(key_, name, 0, REG_DWORD,
                                                  reinterpret_cast<const BYTE *>(&value.lVal), sizeof(value.lVal));
            return HRESULT_FROM_WIN32(status);
        }
        if (value.vt != VT_LPWSTR) return MF_E_INVALIDTYPE;
        const auto *text = value.pwszVal;
        const SIZE_T length = text ? wcslen(text) : 0;
        if (length >= MAXDWORD / sizeof(WCHAR)) return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
        const DWORD bytes = text ? static_cast<DWORD>((length + 1) * sizeof(WCHAR)) : 0;
        const LSTATUS status = RegSetValueExW(key_, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(text), bytes);
        return HRESULT_FROM_WIN32(status);
    }

    HRESULT STDMETHODCALLTYPE GetNameCount(DWORD *out) override {
        if (!out) return E_POINTER;
        DWORD keys = 0, values = 0;
        *out = 0;
        if (key_ && !RegQueryInfoKeyW(key_, nullptr, nullptr, nullptr, &keys, nullptr, nullptr,
                                      &values, nullptr, nullptr, nullptr, nullptr))
            *out = subkeys_ ? keys : values;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetNameAt(DWORD index, BSTR *out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        DWORD key_length = 0, value_length = 0;
        const LSTATUS queried = key_ ? RegQueryInfoKeyW(key_, nullptr, nullptr, nullptr, nullptr, &key_length, nullptr,
                                                        nullptr, &value_length, nullptr, nullptr, nullptr)
                                    : ERROR_INVALID_HANDLE;
        if (queried) return subkeys_ ? HRESULT_FROM_WIN32(queried) : MF_E_INVALIDINDEX;
        DWORD capacity = (subkeys_ ? key_length : value_length) + 1;
        if (!capacity) return E_OUTOFMEMORY;
        BSTR name = SysAllocStringLen(nullptr, capacity - 1);
        if (!name) return E_OUTOFMEMORY;
        const LSTATUS status = subkeys_ ? RegEnumKeyExW(key_, index, name, &capacity, nullptr, nullptr, nullptr, nullptr)
                                       : RegEnumValueW(key_, index, name, &capacity, nullptr, nullptr, nullptr, nullptr);
        if (status) { SysFreeString(name); return HRESULT_FROM_WIN32(status); }
        *out = name;
        return S_OK;
    }
};
}

extern "C" HRESULT WINAPI MFGetConfigurationDWORD(DWORD scope, const WCHAR *name, DWORD *out) {
    if (!out) return E_POINTER;
    *out = 0;
    DWORD bytes = sizeof(*out);
    return configuration_value(scope, name, RRF_RT_REG_DWORD, out, &bytes);
}

extern "C" HRESULT WINAPI MFGetConfigurationString(DWORD scope, const WCHAR *name, WCHAR *out, DWORD *chars) {
    if (!chars) return E_POINTER;
    if (out && *chars > MAXDWORD / sizeof(WCHAR)) return E_INVALIDARG;
    DWORD bytes = out ? *chars * sizeof(WCHAR) : 0;
    const HRESULT status = configuration_value(scope, name, RRF_RT_REG_SZ, out, &bytes);
    if (SUCCEEDED(status)) *chars = bytes / sizeof(WCHAR);
    return status;
}

extern "C" HRESULT WINAPI MFGetConfigurationStore(DWORD scope, const WCHAR *subkey, DWORD flags, INamedPropertyStore **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    const bool writable = (flags & writable_store) != 0;
    ConfigurationKey key;
    // 有效的儲存區物件也可表示尚未存在的設定機碼。
    const LSTATUS status = open_configuration_key(scope, configuration_root, subkey, subkey ? wcslen(subkey) : 0,
                                                  writable ? KEY_READ | KEY_WRITE : KEY_QUERY_VALUE, writable, key.put());
    if (status == ERROR_OUTOFMEMORY) return E_OUTOFMEMORY;
    auto *store = make<ConfigurationStore>(status == ERROR_SUCCESS ? key.get() : nullptr, (flags & enumerate_subkeys) != 0);
    if (!store) return E_OUTOFMEMORY;
    if (status == ERROR_SUCCESS) key.take();
    *out = store;
    return S_OK;
}

extern "C" HRESULT WINAPI MFGetConfigurationPolicy(DWORD scope, const WCHAR *subkey, const WCHAR *enable_value,
                                                    INamedPropertyStore **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    ConfigurationKey key;
    const LSTATUS opened = open_configuration_key(scope, policy_root, subkey, subkey ? wcslen(subkey) : 0,
                                                  KEY_QUERY_VALUE, false, key.put());
    if (opened) return HRESULT_FROM_WIN32(opened);
    DWORD enabled = 0, type = 0, bytes = sizeof(enabled);
    const LSTATUS status = RegQueryValueExW(key.get(), enable_value, nullptr, &type,
                                           reinterpret_cast<BYTE *>(&enabled), &bytes);
    if (status) return HRESULT_FROM_WIN32(status);
    const bool active = type == REG_DWORD && bytes == sizeof(enabled) && enabled == 1;
    auto *store = make<ConfigurationStore>(active ? key.get() : nullptr, false);
    if (!store) return E_OUTOFMEMORY;
    if (active) key.take();
    *out = store;
    return S_OK;
}
