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
