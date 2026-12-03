#include <shlobj.h>

/* 這些序號直接呼叫客體擴充物件，依 Windows ABI 傳遞 POINTL 與 PIDL。 */
__declspec(dllexport) HRESULT WINAPI ShellSimulateDrop(IDropTarget *target, IDataObject *data,
                                                       DWORD keys, const POINTL *point, DWORD *effect)
{
    const POINTL origin = {0, 0};
    DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
    if (!point) point = &origin;
    if (!effect) effect = &allowed;
    IDropTarget_DragEnter(target, data, keys, *point, effect);
    if (*effect) return IDropTarget_Drop(target, data, keys, *point, effect);
    IDropTarget_DragLeave(target);
    return S_FALSE;
}

__declspec(dllexport) HRESULT WINAPI ShellIsExpandableFolder(IShellFolder *folder, PCUITEMID_CHILD item)
{
    static const IID query_info = {0x00021500,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    if (!folder || !item) return E_INVALIDARG;
    /* MinGW 的 C 宣告僅列 IQueryInfo 新增的方法，實際 vtable 前三槽屬於 IUnknown。 */
    struct QueryInfoMethods {
        IUnknownVtbl base;
        HRESULT (STDMETHODCALLTYPE *get_tip)(IUnknown *, DWORD, LPWSTR *);
        HRESULT (STDMETHODCALLTYPE *get_flags)(IUnknown *, DWORD *);
    };
    IUnknown *info = NULL;
    HRESULT hr = IShellFolder_GetUIObjectOf(folder, NULL, 1, &item, &query_info, NULL, (void **)&info);
    if (FAILED(hr)) return S_FALSE;
    DWORD flags = 0;
    hr = ((const struct QueryInfoMethods *)info->lpVtbl)->get_flags(info, &flags);
    IUnknown_Release(info);
    return FAILED(hr) ? hr : (flags & 2 ? S_OK : S_FALSE);
}

static HRESULT shell_persist_class(IUnknown *object, CLSID *clsid)
{
    static const IID persist_iid = {0x0000010c,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    static const IID persist_folder = {0x000214ea,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    IPersist *persist = NULL;
    HRESULT hr = IUnknown_QueryInterface(object, &persist_iid, (void **)&persist);
    if (FAILED(hr))
        hr = IUnknown_QueryInterface(object, &persist_folder, (void **)&persist);
    if (FAILED(hr)) return hr;
    if (!persist) return E_NOINTERFACE;
    hr = IPersist_GetClassID(persist, clsid);
    IPersist_Release(persist);
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellFolderEnumObjects(IShellFolder *folder, HWND owner,
                                                            SHCONTF flags, IEnumIDList **items)
{
    CLSID clsid;
    shell_persist_class((IUnknown *)folder, &clsid);
    return IShellFolder_EnumObjects(folder, owner, flags, items);
}

/* 透過資料夾的實際 COM 介面繫結，讓自訂命名空間自行解讀 PIDL 內容。 */
#define SHELL_BIND(name) __declspec(dllexport) __typeof__(name) Guest##name; \
                         __declspec(dllexport) HRESULT WINAPI Guest##name

SHELL_BIND(SHBindToObject)(IShellFolder *root, PCUIDLIST_RELATIVE pidl, IBindCtx *context,
                           REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    IShellFolder *desktop = NULL;
    if (!root) {
        HRESULT status = SHGetDesktopFolder(&desktop);
        if (FAILED(status)) return status;
        root = desktop;
    }
    HRESULT status = !pidl || !pidl->mkid.cb
        ? IShellFolder_QueryInterface(root, iid, out)
        : IShellFolder_BindToObject(root, pidl, context, iid, out);
    if (desktop) IShellFolder_Release(desktop);
    if (FAILED(status)) *out = NULL;
    return status;
}

SHELL_BIND(SHBindToFolderIDListParentEx)(IShellFolder *root, PCUIDLIST_RELATIVE pidl,
                                        IBindCtx *context, REFIID iid, void **out,
                                        PCUITEMID_CHILD *child)
{
    if (child) *child = NULL;
    if (!out) return E_POINTER;
    *out = NULL;
    if (!pidl || !pidl->mkid.cb || !iid) return E_INVALIDARG;
    PCUITEMID_CHILD last = ILFindLastID(pidl);
    if (!last) return E_INVALIDARG;
    const BYTE *first = (const BYTE *)pidl;
    SIZE_T length = (const BYTE *)last - first;
    BYTE *prefix = NULL;
    if (length) {
        prefix = CoTaskMemAlloc(length + sizeof(USHORT));
        if (!prefix) return E_OUTOFMEMORY;
        for (SIZE_T i = 0; i < length; ++i) prefix[i] = first[i];
        prefix[length] = prefix[length + 1] = 0;
    }
    HRESULT status = GuestSHBindToObject(root, (PCUIDLIST_RELATIVE)prefix, context, iid, out);
    if (prefix) CoTaskMemFree(prefix);
    if (SUCCEEDED(status) && child) *child = last;
    return status;
}

SHELL_BIND(SHBindToFolderIDListParent)(IShellFolder *root, PCUIDLIST_RELATIVE pidl,
                                      REFIID iid, void **out, PCUITEMID_CHILD *child)
{
    return GuestSHBindToFolderIDListParentEx(root, pidl, NULL, iid, out, child);
}

SHELL_BIND(SHBindToParent)(PCIDLIST_ABSOLUTE pidl, REFIID iid, void **out, PCUITEMID_CHILD *child)
{
    return GuestSHBindToFolderIDListParentEx(NULL, pidl, NULL, iid, out, child);
}
#undef SHELL_BIND
