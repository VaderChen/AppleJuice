#include <shlobj.h>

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
