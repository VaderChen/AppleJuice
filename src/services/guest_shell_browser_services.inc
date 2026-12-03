/* Shell 服務轉接。介面與呼叫者的資料都留在客體，沿用 COM 查詢及參考計數。 */
#include <exdisp.h>

static const GUID shell_top_level = {0x4c96be40,0x915c,0x11cf,{0x99,0xd3,0,0xaa,0,0x4a,0xe8,0x37}};
static const GUID shell_provider = {0x6d5140c1,0x7436,0x11ce,{0x80,0x34,0,0xaa,0,0x60,9,0xfa}};
static const GUID shell_proffer = {0xcb728b20,0xf786,0x11ce,{0x92,0xad,0,0xaa,0,0xa7,0x4c,0xd0}};
static const GUID shell_browser_app = {0x0002df05,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID shell_browser2 = {0xd30c1661,0xcdaf,0x11d0,{0x8a,0x3e,0,0xc0,0x4f,0xc9,0xe2,0x6e}};
static const GUID shell_restrict_sid = {0xd12f26b2,0xd90a,0x11d0,{0x83,0x0d,0,0xaa,0,0x5b,0x43,0x83}};
static const GUID shell_restrict_iid = {0xd12f26b1,0xd90a,0x11d0,{0x83,0x0d,0,0xaa,0,0x5b,0x43,0x83}};

__declspec(dllexport) HRESULT WINAPI ShellHandleRestriction(IUnknown *root, void *a, void *b, void *c, void *d)
{
    typedef HRESULT (STDMETHODCALLTYPE *Handle)(IUnknown *, void *, void *, void *, void *);
    IUnknown *service = NULL;
    if (!root || !d) return E_INVALIDARG;
    HRESULT hr = IUnknown_QueryService(root, &shell_restrict_sid, &shell_restrict_iid, (void **)&service);
    if (SUCCEEDED(hr) && service) {
        Handle method = ((Handle *)service->lpVtbl)[3];
        hr = method(service, a, b, c, d);
        IUnknown_Release(service);
    }
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellProfferService(IUnknown *root, REFGUID sid, IServiceProvider *provider, DWORD *cookie)
{
    IProfferService *registry = NULL;
    if (!cookie) return E_POINTER;
    HRESULT hr = IUnknown_QueryService(root, &shell_proffer, &shell_proffer, (void **)&registry);
    if (hr != S_OK || !registry) return hr;
    if (provider) {
        hr = IProfferService_ProfferService(registry, sid, provider, cookie);
    } else {
        hr = IProfferService_RevokeService(registry, *cookie);
        *cookie = 0;
    }
    IProfferService_Release(registry);
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellQueryServicePropertyBag(IUnknown *root, DWORD flags, REFIID iid, void **out)
{
    typedef HRESULT (STDMETHODCALLTYPE *GetBag)(IUnknown *, DWORD, REFIID, void **);
    static const struct { GUID iid; unsigned slot; } layouts[] = {
        {{0x1307ee17,0xea83,0x49eb,{0x96,0xb2,0x3a,0x28,0xe2,0xd7,4,0x8a}}, 3},
        {{0xf5a24314,0x5b8b,0x44fa,{0xbc,0x2e,0x31,0x28,0x55,0x44,0xb5,0x20}}, 33},
        {{0xdfbc7e30,0xf9e5,0x455f,{0x88,0xf8,0xfa,0x98,0xc1,0xe4,0x94,0xca}}, 19}
    };
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    DWORD version = GetVersion();
    unsigned major = LOBYTE(LOWORD(version)), minor = HIBYTE(LOWORD(version));
    unsigned layout = major < 6 ? 0 : major == 6 && minor == 0 ? 1 : 2;
    IUnknown *browser = NULL;
    HRESULT hr = IUnknown_QueryService(root, &shell_top_level, &layouts[layout].iid, (void **)&browser);
    if (SUCCEEDED(hr) && browser) {
        GetBag method = ((GetBag *)browser->lpVtbl)[layouts[layout].slot];
        hr = method(browser, flags, iid, out);
        IUnknown_Release(browser);
    }
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellQueryWebBrowserApp(IUnknown *root, REFIID iid, void **out)
{
    IServiceProvider *top = NULL;
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    HRESULT hr = IUnknown_QueryService(root, &shell_top_level, &shell_provider, (void **)&top);
    if (SUCCEEDED(hr) && top) {
        hr = IServiceProvider_QueryService(top, &shell_browser_app, iid, out);
        IServiceProvider_Release(top);
    }
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellShowBrowserBar(IUnknown *root, REFCLSID bar, BOOL show)
{
    IWebBrowser2 *browser = NULL;
    if (!bar) return E_INVALIDARG;
    HRESULT hr = ShellQueryWebBrowserApp(root, &shell_browser2, (void **)&browser);
    if (FAILED(hr) || !browser) return hr;
    WCHAR text[39];
    VARIANT clsid = {.vt=VT_BSTR}, visible = {.vt=VT_BOOL}, size = {.vt=VT_EMPTY};
    visible.boolVal = show ? VARIANT_TRUE : VARIANT_FALSE;
    if (!StringFromGUID2(bar, text, ARRAYSIZE(text))) hr = E_FAIL;
    else if (!(clsid.bstrVal = SysAllocString(text))) hr = E_OUTOFMEMORY;
    else {
        hr = IWebBrowser2_ShowBrowserBar(browser, &clsid, &visible, &size);
        SysFreeString(clsid.bstrVal);
    }
    IWebBrowser2_Release(browser);
    return hr;
}

/* 每個繫結內容取得獨立的列舉位置。瀏覽器屬性保留擁有 FORMATETC 快照的原型。 */
static HRESULT shell_read_accept_formats(HKEY key, IEnumFORMATETC **result)
{
    DWORD count = 0, longest_name = 0, largest_data = 0;
    LONG status = RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL,
                                   &count, &longest_name, &largest_data, NULL, NULL);
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    if (count == MAXDWORD || longest_name == MAXDWORD) return E_OUTOFMEMORY;
#ifndef _WIN64
    if (count >= SIZE_MAX / sizeof(FORMATETC) || longest_name >= SIZE_MAX / sizeof(WCHAR) ||
        largest_data > SIZE_MAX - sizeof(WCHAR)) return E_OUTOFMEMORY;
#endif

    FORMATETC *formats = CoTaskMemAlloc(((SIZE_T)count + 1) * sizeof(*formats));
    WCHAR *name = CoTaskMemAlloc(((SIZE_T)longest_name + 1) * sizeof(*name));
    WCHAR *data = CoTaskMemAlloc((SIZE_T)largest_data + sizeof(*data));
    HRESULT hr = E_OUTOFMEMORY;
    if (formats && name && data) {
        UINT used = 0;
        hr = S_OK;
        for (DWORD index = 0; index < count; ++index) {
            DWORD chars = longest_name + 1, bytes = largest_data, type = 0;
            status = RegEnumValueW(key, index, name, &chars, NULL, &type, (BYTE *)data, &bytes);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status != ERROR_SUCCESS) { hr = HRESULT_FROM_WIN32(status); break; }
            if (type != REG_SZ || bytes % sizeof(WCHAR)) continue;
            data[bytes / sizeof(WCHAR)] = 0;
            if (!data[0]) continue;
            UINT id = RegisterClipboardFormatW(data);
            if (!id) { hr = E_FAIL; break; }
            formats[used++] = (FORMATETC){(CLIPFORMAT)id, NULL, DVASPECT_CONTENT, 4, (DWORD)-1};
        }
        if (SUCCEEDED(hr)) {
            formats[used++] = (FORMATETC){0, NULL, DVASPECT_CONTENT, 4, (DWORD)-1};
            hr = SHCreateStdEnumFmtEtc(used, formats, result);
        }
    }
    CoTaskMemFree(data);
    CoTaskMemFree(name);
    CoTaskMemFree(formats);
    return hr;
}

static HRESULT shell_build_accept_formats(IEnumFORMATETC **result)
{
    HKEY key;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Accepted Documents", 0, KEY_QUERY_VALUE, &key);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        const FORMATETC end = {0, NULL, DVASPECT_CONTENT, 4, (DWORD)-1};
        return SHCreateStdEnumFmtEtc(1, &end, result);
    }
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    HRESULT hr;
    /* 登錄在查大小後可能成長，重新擷取目前長度與內容。 */
    do { hr = shell_read_accept_formats(key, result); } while (hr == HRESULT_FROM_WIN32(ERROR_MORE_DATA));
    RegCloseKey(key);
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellRegisterAcceptFormats(IBindCtx *context, IUnknown *source)
{
    static const IID formats_iid = {0x00000103,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    if (!context) return E_INVALIDARG;
    IWebBrowserApp *browser = NULL;
    HRESULT hr = IUnknown_QueryService(source, &shell_browser_app, &shell_browser_app, (void **)&browser);
    if (FAILED(hr)) return hr;
    BSTR key = SysAllocString(L"{D0FCA420-D3F5-11CF-B211-00AA004AE837}");
    VARIANT value = {.vt = VT_EMPTY};
    if (!key) hr = E_OUTOFMEMORY;
    else hr = IWebBrowserApp_GetProperty(browser, key, &value);
    if (SUCCEEDED(hr) && value.vt == VT_EMPTY) {
        IEnumFORMATETC *fresh = NULL;
        hr = shell_build_accept_formats(&fresh);
        if (SUCCEEDED(hr)) {
            value.vt = VT_UNKNOWN;
            value.punkVal = (IUnknown *)fresh;
            hr = IWebBrowserApp_PutProperty(browser, key, value);
        }
    }
    if (SUCCEEDED(hr) && value.vt == VT_UNKNOWN) {
        IEnumFORMATETC *original = NULL, *copy = NULL;
        hr = value.punkVal ? IUnknown_QueryInterface(value.punkVal, &formats_iid, (void **)&original) : E_NOINTERFACE;
        if (SUCCEEDED(hr)) {
            hr = IEnumFORMATETC_Clone(original, &copy);
            if (SUCCEEDED(hr)) {
                hr = RegisterFormatEnumerator(context, copy, 0);
                IEnumFORMATETC_Release(copy);
            }
            IEnumFORMATETC_Release(original);
        }
    }
    VariantClear(&value);
    SysFreeString(key);
    IWebBrowserApp_Release(browser);
    return hr;
}
