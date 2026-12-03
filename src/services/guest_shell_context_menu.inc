/* 內容選單擴充在客體執行；USER32 管理暫存選單及選單項目的預設狀態。 */
static HRESULT shell_invoke_verb(HWND owner, IContextMenu *menu, DWORD mask, PCSTR verb,
                                 BOOL verb_list)
{
    WCHAR wide[MAX_PATH];
    CMINVOKECOMMANDINFOEX info = {.cbSize = sizeof(info), .hwnd = owner, .nShow = SW_SHOWNORMAL,
                                  .fMask = mask, .lpVerb = verb};
    if (IS_INTRESOURCE(verb)) {
        if (!verb_list) info.lpVerbW = (PCWSTR)(ULONG_PTR)verb;
    } else if (verb_list) {
        /* 多候選介面只替 ASCII 命令提供寬字元副本，ANSI 指標仍保留完整原文。 */
        size_t used = 0;
        const BYTE *byte = (const BYTE *)verb;
        while (*byte && *byte < 0x80) {
            if (used + 1 < ARRAYSIZE(wide)) wide[used++] = *byte;
            ++byte;
        }
        if (!*byte) {
            wide[used] = 0;
            info.lpVerbW = wide;
            info.fMask |= CMIC_MASK_UNICODE;
        }
    } else if (MultiByteToWideChar(CP_ACP, 0, verb, -1, wide, ARRAYSIZE(wide))) {
        info.lpVerbW = wide;
        info.fMask |= CMIC_MASK_UNICODE;
    }
    return IContextMenu_InvokeCommand(menu, (CMINVOKECOMMANDINFO *)&info);
}

static HRESULT shell_invoke_single(HWND owner, IUnknown *site, IContextMenu *menu, DWORD mask,
                                   UINT flags, PCSTR verb, BOOL query_named)
{
    if (!menu) return E_INVALIDARG;
    if (site) IUnknown_SetSite((IUnknown *)menu, site);
    HCURSOR previous = SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(32514)));
    HMENU popup = NULL;
    HRESULT hr = S_OK;
    BOOL invoke = TRUE;
    if (IS_INTRESOURCE(verb) || query_named) {
        popup = CreatePopupMenu();
        if (!popup) hr = E_OUTOFMEMORY;
        else {
            if (IS_INTRESOURCE(verb)) flags |= CMF_DEFAULTONLY;
            else {
                DWORD version = GetVersion();
                if (LOBYTE(LOWORD(version)) > 6 ||
                    (LOBYTE(LOWORD(version)) == 6 && HIBYTE(LOWORD(version)) >= 1))
                    flags |= CMF_OPTIMIZEFORINVOKE;
            }
            hr = IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, flags);
            if (SUCCEEDED(hr) && IS_INTRESOURCE(verb)) {
                UINT id = GetMenuDefaultItem(popup, FALSE, 0);
                if (id != (UINT)-1) verb = MAKEINTRESOURCEA(id - 1);
                else invoke = verb != NULL;
            }
        }
    }
    SetCursor(previous);
    if (SUCCEEDED(hr) && invoke)
        hr = shell_invoke_verb(owner, menu, owner ? mask : mask | CMIC_MASK_FLAG_NO_UI, verb, FALSE);
    if (site) IUnknown_SetSite((IUnknown *)menu, NULL);
    if (popup) DestroyMenu(popup);
    return hr;
}

__declspec(dllexport) BOOL WINAPI ShellContextInvoke(IContextMenu *menu, HWND owner, PCSTR verb, UINT flags)
{
    return SUCCEEDED(shell_invoke_single(owner, NULL, menu, 0, flags, verb, FALSE));
}

__declspec(dllexport) HRESULT WINAPI ShellInvokeOnMenu(HWND owner, IUnknown *site, IContextMenu *menu,
                                                       DWORD mask, PCSTR verb)
{
    return shell_invoke_single(owner, site, menu, mask, CMF_EXTENDEDVERBS, verb, TRUE);
}

__declspec(dllexport) HRESULT WINAPI ShellInvokeFolderCommand(HWND owner, IShellFolder *folder,
                                                             PCUITEMID_CHILD item, PCSTR verb)
{
    static const IID context_menu = {0x000214e4,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    if (!folder) return E_INVALIDARG;
    IContextMenu *menu = NULL;
    HRESULT hr = IShellFolder_GetUIObjectOf(folder, owner, 1, &item, &context_menu, NULL, (void **)&menu);
    if (SUCCEEDED(hr)) {
        hr = shell_invoke_single(owner, NULL, menu, CMIC_MASK_FLAG_LOG_USAGE, 0, verb, TRUE);
        IContextMenu_Release(menu);
    }
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellInvokeFolderDefault(HWND owner, IShellFolder *folder, PCUITEMID_CHILD item)
{
    return ShellInvokeFolderCommand(owner, folder, item, NULL);
}

__declspec(dllexport) HRESULT WINAPI ShellInvokeVerbList(HWND owner, IUnknown *site, IContextMenu *menu,
                                                        DWORD mask, PCSTR const *verbs, UINT count)
{
    if (!menu || (count && !verbs)) return E_INVALIDARG;
    HMENU popup = CreatePopupMenu();
    if (!popup) return E_OUTOFMEMORY;
    if (site) IUnknown_SetSite((IUnknown *)menu, site);
    HRESULT hr = IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, count ? CMF_NORMAL : CMF_DEFAULTONLY);
    if (SUCCEEDED(hr)) {
        if (!count) {
            UINT id = GetMenuDefaultItem(popup, FALSE, 0);
            hr = id == (UINT)-1 ? E_FAIL : shell_invoke_verb(owner, menu, mask, MAKEINTRESOURCEA(id - 1), TRUE);
        } else {
            for (UINT i = 0; i < count; ++i) {
                if (!verbs[i]) { hr = E_FAIL; break; }
                hr = shell_invoke_verb(owner, menu, mask, verbs[i], TRUE);
                if (SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) break;
            }
        }
    }
    if (site) IUnknown_SetSite((IUnknown *)menu, NULL);
    DestroyMenu(popup);
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellForwardMenuMessage(IUnknown *object, UINT msg, WPARAM wparam,
                                                            LPARAM lparam, LRESULT *result, BOOL allow_v2)
{
    static const IID menu3 = {0xbcfce0a0,0xec17,0x11d0,{0x8d,0x10,0,0xa0,0xc9,0x0f,0x27,0x19}};
    static const IID menu2 = {0x000214f4,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    if (!object) return E_FAIL;
    IContextMenu3 *third = NULL;
    HRESULT hr = IUnknown_QueryInterface(object, &menu3, (void **)&third);
    if (SUCCEEDED(hr)) {
        hr = IContextMenu3_HandleMenuMsg2(third, msg, wparam, lparam, result);
        IContextMenu3_Release(third);
    } else if (allow_v2) {
        IContextMenu2 *second = NULL;
        hr = IUnknown_QueryInterface(object, &menu2, (void **)&second);
        if (SUCCEEDED(hr)) {
            hr = IContextMenu2_HandleMenuMsg(second, msg, wparam, lparam);
            IContextMenu2_Release(second);
            if (result) *result = 0;
            if (hr == S_OK) hr = S_FALSE;
        }
    }
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellPopupAtSite(IUnknown *provider, IUnknown *menu, UINT flags, POINT point)
{
    static const GUID folder_view = {0xcde725b0,0xccc9,0x4519,{0x91,0x7e,0x32,0x5d,0x72,0xfa,0xb4,0xce}};
    static const IID menu_site = {0x0811aebe,0x0b87,0x4c54,{0x9e,0x72,0x54,0x8c,0xf6,0x49,0x01,0x6b}};
    IContextMenuSite *site = NULL;
    HRESULT hr = IUnknown_QueryService(provider, &folder_view, &menu_site, (void **)&site);
    if (SUCCEEDED(hr) && site) {
        hr = IContextMenuSite_DoContextMenuPopup(site, menu, flags, point);
        IContextMenuSite_Release(site);
    }
    return hr;
}
