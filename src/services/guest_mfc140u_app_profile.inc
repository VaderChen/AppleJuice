static void app_registry_vendor(MfcString *path, const MfcAppChar *vendor) {
    MFC_APP_VARIANT(MfcStringInitPointer)(path, MFC_APP_TEXT("Software\\"));
    MFC_APP_VARIANT(MfcStringAppendPointer)(path, vendor);
}

static HKEY app_profile_key(const MfcWinApp *app, const MfcAppChar *section, REGSAM rights, BOOL create) {
    MfcString path;
    app_registry_vendor(&path, app->registry_key);
    MFC_APP_VARIANT(MfcStringAppendPointer)(&path, MFC_APP_TEXT("\\"));
    MFC_APP_VARIANT(MfcStringAppendPointer)(&path, app->profile_name ? app->profile_name : app->name);
    if (section) {
        MFC_APP_VARIANT(MfcStringAppendPointer)(&path, MFC_APP_TEXT("\\"));
        MFC_APP_VARIANT(MfcStringAppendPointer)(&path, section);
    }
    HKEY key = NULL;
    if (create)
        MFC_APP_VARIANT(RegCreateKeyEx)(HKEY_CURRENT_USER, path.characters, 0, NULL, 0, rights, NULL, &key, NULL);
    else
        MFC_APP_VARIANT(RegOpenKeyEx)(HKEY_CURRENT_USER, path.characters, 0, rights, &key);
    MfcStringDestroy(&path);
    return key;
}

static volatile LONG app_per_user_registration;

BOOL WINAPI AfxGetPerUserRegistration(void) {
    return InterlockedCompareExchange(&app_per_user_registration, 0, 0);
}

void WINAPI AfxSetPerUserRegistration(BOOL per_user) {
    InterlockedExchange(&app_per_user_registration, per_user);
}

static LSTATUS delete_registration_tree(HKEY root, LPCWSTR path, const MfcAtlTransactionManager *manager) {
    if (!manager)
        return RegDeleteTreeW(root, path);
    if (!manager->handle)
        return manager->fallback ? RegDeleteTreeW(root, path) : ERROR_INVALID_FUNCTION;

    HKEY key = NULL;
    const REGSAM access = DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE;
    LSTATUS status = RegOpenKeyTransactedW(root, path, 0, access, &key, manager->handle, NULL);
    if (status != ERROR_SUCCESS)
        return status;
    status = RegDeleteTreeW(key, NULL);
    RegCloseKey(key);
    return status == ERROR_SUCCESS ? RegDeleteKeyTransactedW(root, path, 0, 0, manager->handle, NULL) : status;
}

LSTATUS __attribute__((thiscall)) MfcAppDeleteRegistryTree(MfcWinApp *app, HKEY root, const MfcString *key,
                                                          const MfcAtlTransactionManager *manager) {
    (void)app;
    if (!key || !key->characters || !*(const WCHAR *)key->characters)
        return ERROR_INVALID_PARAMETER;
    if (root != HKEY_CLASSES_ROOT || AfxGetPerUserRegistration() != TRUE)
        return delete_registration_tree(root, key->characters, manager);

    MfcString path;
    MfcStringInitPointerW(&path, L"Software\\Classes\\");
    MfcStringAppendPointerW(&path, key->characters);
    const LSTATUS status = delete_registration_tree(HKEY_CURRENT_USER, path.characters, manager);
    MfcStringDestroy(&path);
    return status;
}

static void unregister_app_profile(const MfcWinApp *app) {
    if (!app->registry_key)
        return;
    if (!app->profile_name || !*app->profile_name)
        AfxThrowInvalidArgException();

    MfcString vendor, profile;
    app_registry_vendor(&vendor, app->registry_key);
    MFC_APP_VARIANT(MfcStringInitCopy)(&profile, &vendor);
    MFC_APP_VARIANT(MfcStringAppendPointer)(&profile, MFC_APP_TEXT("\\"));
    MFC_APP_VARIANT(MfcStringAppendPointer)(&profile, app->profile_name);
    MFC_APP_VARIANT(RegDeleteTree)(HKEY_CURRENT_USER, profile.characters);
    MfcStringDestroy(&profile);
    // RegDeleteKeyW 只移除無子鍵的供應商鍵，其他程式與並行新增的子鍵仍保留。
    if (*app->registry_key)
        MFC_APP_VARIANT(RegDeleteKey)(HKEY_CURRENT_USER, vendor.characters);
    MfcStringDestroy(&vendor);
}

UINT __attribute__((thiscall)) MfcAppGetProfileInt(MfcWinApp *app, const MfcAppChar *section, const MfcAppChar *entry, int fallback) {
    if (!section || !entry)
        return (UINT)fallback;
    if (!app->registry_key)
        return app->profile_name ? MFC_APP_VARIANT(GetPrivateProfileInt)(section, entry, fallback, app->profile_name) : (UINT)fallback;
    HKEY key = app_profile_key(app, section, KEY_QUERY_VALUE, FALSE);
    if (!key)
        return (UINT)fallback;
    DWORD type, data, size = sizeof(data);
    const LSTATUS status = MFC_APP_VARIANT(RegQueryValueEx)(key, entry, NULL, &type, (BYTE *)&data, &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(data) ? (UINT)data : (UINT)fallback;
}

BOOL __attribute__((thiscall)) MfcAppWriteProfileInt(MfcWinApp *app, const MfcAppChar *section, const MfcAppChar *entry, int value) {
    if (!section || !entry)
        return FALSE;
    if (app->registry_key) {
        HKEY key = app_profile_key(app, section, KEY_SET_VALUE, TRUE);
        if (!key)
            return FALSE;
        const LSTATUS status = MFC_APP_VARIANT(RegSetValueEx)(key, entry, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
        RegCloseKey(key);
        return status == ERROR_SUCCESS;
    }
    MfcAppChar buffer[12], *at = buffer + ARRAYSIZE(buffer);
    unsigned magnitude = value < 0 ? 0u - (unsigned)value : (unsigned)value;
    *--at = 0;
    do {
        *--at = (MfcAppChar)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (value < 0)
        *--at = '-';
    return app->profile_name && MFC_APP_VARIANT(WritePrivateProfileString)(section, entry, at, app->profile_name);
}

MfcString *__attribute__((thiscall)) MfcAppGetProfileString(MfcWinApp *app, MfcString *out, const MfcAppChar *section,
                                                           const MfcAppChar *entry, const MfcAppChar *fallback) {
    MfcStringInit(out);
    if (!fallback)
        fallback = MFC_APP_TEXT("");
    if (section && entry && app->registry_key) {
        HKEY key = app_profile_key(app, section, KEY_QUERY_VALUE, FALSE);
        if (key) {
            DWORD bytes = 0, type;
            LSTATUS status = MFC_APP_VARIANT(RegQueryValueEx)(key, entry, NULL, &type, NULL, &bytes);
            for (unsigned attempt = 0; attempt != 4 && (status == ERROR_SUCCESS || status == ERROR_MORE_DATA); ++attempt) {
                if (type != REG_SZ || bytes % sizeof(MfcAppChar) || bytes / sizeof(MfcAppChar) >= INT_MAX)
                    break;
                RegCloseKey(key);
                key = NULL;
                MfcAppChar *buffer = MFC_APP_VARIANT(MfcStringGetBufferN)(out, bytes / sizeof(MfcAppChar));
                key = app_profile_key(app, section, KEY_QUERY_VALUE, FALSE);
                if (!key)
                    break;
                status = MFC_APP_VARIANT(RegQueryValueEx)(key, entry, NULL, &type, (BYTE *)buffer, &bytes);
                if (status == ERROR_SUCCESS && type == REG_SZ && bytes % sizeof(MfcAppChar) == 0) {
                    RegCloseKey(key);
                    const DWORD units = bytes / sizeof(MfcAppChar);
                    MFC_APP_VARIANT(MfcStringSetLength)(out, units && !buffer[units-1] ? units - 1 : units);
                    return out;
                }
                if (status != ERROR_MORE_DATA)
                    break;
            }
            if (key)
                RegCloseKey(key);
        }
    } else if (section && entry && app->profile_name) {
        for (int capacity = 256; capacity <= INT_MAX / 2; capacity *= 2) {
            MfcAppChar *buffer = MFC_APP_VARIANT(MfcStringGetBufferN)(out, capacity);
            const DWORD count = MFC_APP_VARIANT(GetPrivateProfileString)(section, entry, fallback, buffer, capacity, app->profile_name);
            if (count < (DWORD)capacity - 1) {
                MFC_APP_VARIANT(MfcStringSetLength)(out, count);
                return out;
            }
        }
    }
    MFC_APP_VARIANT(MfcStringSetString)(out, fallback);
    return out;
}

BOOL __attribute__((thiscall)) MfcAppWriteProfileString(MfcWinApp *app, const MfcAppChar *section, const MfcAppChar *entry, const MfcAppChar *value) {
    if (!section)
        return FALSE;
    if (!app->registry_key)
        return app->profile_name && MFC_APP_VARIANT(WritePrivateProfileString)(section, entry, value, app->profile_name);
    const REGSAM rights = entry ? KEY_SET_VALUE : DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE;
    HKEY key = app_profile_key(app, entry ? section : NULL, rights, value && entry);
    if (!key)
        return FALSE;
    LSTATUS status;
    if (!entry)
        status = MFC_APP_VARIANT(RegDeleteTree)(key, section);
    else if (!value)
        status = MFC_APP_VARIANT(RegDeleteValue)(key, entry);
    else
        status = MFC_APP_VARIANT(RegSetValueEx)(key, entry, 0, REG_SZ, (const BYTE *)value, (string_length(value, sizeof(MfcAppChar)) + 1U) * sizeof(MfcAppChar));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

BOOL __attribute__((thiscall)) MfcAppGetProfileBinary(MfcWinApp *app, const MfcAppChar *section, const MfcAppChar *entry, BYTE **out, UINT *length) {
    if (!out || !length)
        return FALSE;
    *out = NULL;
    *length = 0;
    if (!section || !entry)
        return FALSE;
    if (app->registry_key) {
        HKEY key = app_profile_key(app, section, KEY_QUERY_VALUE, FALSE);
        if (!key)
            return FALSE;
        DWORD size = 0, type;
        LSTATUS status = MFC_APP_VARIANT(RegQueryValueEx)(key, entry, NULL, &type, NULL, &size);
        BYTE *buffer = NULL;
        if (status == ERROR_SUCCESS && type == REG_BINARY) {
            buffer = malloc(size ? size : 1);
            if (!buffer) {
                RegCloseKey(key);
                AfxThrowMemoryException();
            }
            status = MFC_APP_VARIANT(RegQueryValueEx)(key, entry, NULL, &type, buffer, &size);
        }
        RegCloseKey(key);
        if (buffer && status == ERROR_SUCCESS && type == REG_BINARY) {
            *out = buffer;
            *length = size;
            return TRUE;
        }
        free(buffer);
        return FALSE;
    }
    MfcString encoded;
    const MfcWinAppVtable *table = (const MfcWinAppVtable *)app->thread.vtable;
    (table && table->get_profile_string ? table->get_profile_string : MfcAppGetProfileString)(app, &encoded, section, entry, MFC_APP_TEXT(""));
    const MfcAppChar *text = encoded.characters;
    const unsigned count = string_data(&encoded)->length;
    BOOL valid = count && !(count % 2);
    for (unsigned index = 0; valid && index < count; ++index)
        valid = text[index] >= 'A' && text[index] <= 'P';
    if (valid) {
        BYTE *buffer = malloc(count / 2);
        if (!buffer) {
            MfcStringDestroy(&encoded);
            AfxThrowMemoryException();
        }
        for (unsigned index = 0; index < count / 2; ++index)
            buffer[index] = (BYTE)((text[2 * index] - 'A') | ((text[2 * index + 1] - 'A') << 4));
        *out = buffer;
        *length = count / 2;
    }
    MfcStringDestroy(&encoded);
    return valid;
}

BOOL __attribute__((thiscall)) MfcAppWriteProfileBinary(MfcWinApp *app, const MfcAppChar *section, const MfcAppChar *entry, BYTE *value, UINT size) {
    if (!section || !entry || (size && !value))
        return FALSE;
    if (app->registry_key) {
        HKEY key = app_profile_key(app, section, KEY_SET_VALUE, TRUE);
        if (!key)
            return FALSE;
        const LSTATUS status = MFC_APP_VARIANT(RegSetValueEx)(key, entry, 0, REG_BINARY, value, size);
        RegCloseKey(key);
        return status == ERROR_SUCCESS;
    }
    if (size >= INT_MAX / 2)
        return FALSE;
    MfcString encoded;
    MfcStringInit(&encoded);
    MfcAppChar *text = MFC_APP_VARIANT(MfcStringGetBufferSetLength)(&encoded, 2 * size);
    for (unsigned index = 0; index < size; ++index) {
        text[2 * index] = 'A' + (value[index] & 15);
        text[2 * index + 1] = 'A' + (value[index] >> 4);
    }
    const MfcWinAppVtable *table = (const MfcWinAppVtable *)app->thread.vtable;
    const BOOL result = (table && table->write_profile_string ? table->write_profile_string : MfcAppWriteProfileString)(app, section, entry, text);
    MfcStringDestroy(&encoded);
    return result;
}
