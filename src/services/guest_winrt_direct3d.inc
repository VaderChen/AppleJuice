/* ---- d3d11.dll 的 CreateDirect3D11DeviceFromDXGIDevice／CreateDirect3D11SurfaceFromDXGISurface ----
   把 DXGI 裝置／表面包成 Windows.Graphics.DirectX.Direct3D11 的 IDirect3DDevice／IDirect3DSurface：
   - 兩者都提供 IClosable 與 IDirect3DDxgiInterfaceAccess（GetInterface 轉到原本的 DXGI 物件，因此也能取回 ID3D11Device、ID3D11Texture2D）；
     後者繼承 IUnknown，不列入 GetIids。
   - IDirect3DDevice.Trim 轉到 IDXGIDevice3::Trim；IDirect3DSurface.Description 取自 IDXGISurface::GetDesc（DirectXPixelFormat 與
     DXGI_FORMAT 數值相同）。
   - Close 釋放對 DXGI 物件的引用，之後的呼叫傳回 RO_E_CLOSED；重複 Close 成功。Close 與其他方法可由不同執行緒呼叫。 */
static const GUID iid_d3d_device = {0xa37624ab, 0x8d5f, 0x4650, {0x9d, 0x3e, 0x9e, 0xae, 0x3d, 0x9b, 0xc6, 0x70}};
static const GUID iid_d3d_surface = {0x0bf4a146, 0x13c1, 0x4694, {0xbe, 0xe3, 0x7a, 0xbf, 0x15, 0xea, 0xf5, 0x86}};
static const GUID iid_d3d_access = {0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}};
static const GUID iid_d3d_dxgi_device = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
static const GUID iid_d3d_dxgi_device3 = {0x6007896c, 0x3244, 0x4afd, {0xbf, 0x18, 0xa6, 0xd3, 0xbe, 0xda, 0x50, 0x23}};
static const GUID iid_d3d_dxgi_surface = {0xcafcb56c, 0x6ac3, 0x4889, {0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec}};

typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice D3dDevice;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DSurface D3dSurface;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CDirect3DSurfaceDescription D3dDescription;
/* windows.graphics.directx.direct3d11.interop.h 的 IDirect3DDxgiInterfaceAccess */
typedef struct D3dAccess D3dAccess;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(D3dAccess *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(D3dAccess *);
    ULONG(STDMETHODCALLTYPE *Release)(D3dAccess *);
    HRESULT(STDMETHODCALLTYPE *GetInterface)(D3dAccess *, REFIID, void **);
} D3dAccessVtbl;
struct D3dAccess {
    const D3dAccessVtbl *lpVtbl;
};
typedef struct {
    Object base;
    SRWLOCK lock;
    IUnknown *dxgi; /* IDXGIDevice 或 IDXGISurface；Close 之後為 NULL */
} D3dWrapper;

/* 取得 DXGI 物件的引用；已關閉時傳回 NULL。 */
static IUnknown *d3d_open(void *view) {
    D3dWrapper *w = (D3dWrapper *)owner(view);
    AcquireSRWLockShared(&w->lock);
    IUnknown *dxgi = w->dxgi;
    if (dxgi)
        IUnknown_AddRef(dxgi);
    ReleaseSRWLockShared(&w->lock);
    return dxgi;
}
static void d3d_close(D3dWrapper *w) {
    AcquireSRWLockExclusive(&w->lock);
    IUnknown *dxgi = w->dxgi;
    w->dxgi = NULL;
    ReleaseSRWLockExclusive(&w->lock);
    if (dxgi)
        IUnknown_Release(dxgi);
}
static void destroy_d3d(Object *o) { d3d_close((D3dWrapper *)o); }

UNKNOWN_METHODS(D3dAccess, d3da)
static HRESULT STDMETHODCALLTYPE d3da_get(D3dAccess *s, REFIID id, void **out) {
    CHECK_OUT(out);
    *out = NULL;
    IUnknown *dxgi = d3d_open(s);
    if (!dxgi)
        return RO_E_CLOSED;
    HRESULT hr = IUnknown_QueryInterface(dxgi, id, out);
    IUnknown_Release(dxgi);
    return hr;
}
/* IDirect3DDxgiInterfaceAccess 不是 WinRT 介面，GetIids 只列出前兩個。 */
static HRESULT d3d_iids(Object *o, ULONG *count, IID **out) {
    CHECK_OUT(count);
    CHECK_OUT(out);
    *count = 0;
    *out = CoTaskMemAlloc(2 * sizeof(IID));
    if (!*out)
        return E_OUTOFMEMORY;
    (*out)[0] = *o->bindings[0].iid;
    (*out)[1] = *o->bindings[1].iid;
    *count = 2;
    return S_OK;
}
#define D3D_INSPECT_METHODS(T, p)                                                                                      \
    UNKNOWN_METHODS(T, p)                                                                                              \
    static HRESULT STDMETHODCALLTYPE p##_iids(T *s, ULONG *n, IID **v) { return d3d_iids(owner(s), n, v); }            \
    static HRESULT STDMETHODCALLTYPE p##_name(T *s, HSTRING *v) { return make_string(owner(s)->name, v); }             \
    static HRESULT STDMETHODCALLTYPE p##_trust(T *s, TrustLevel *v) { return generic_trust(s, v); }
D3D_INSPECT_METHODS(DqClosable, d3dc)
static HRESULT STDMETHODCALLTYPE d3dc_close(DqClosable *s) {
    d3d_close((D3dWrapper *)owner(s));
    return S_OK;
}
D3D_INSPECT_METHODS(D3dDevice, d3dd)
static HRESULT STDMETHODCALLTYPE d3dd_trim(D3dDevice *s) {
    IUnknown *dxgi = d3d_open(s);
    if (!dxgi)
        return RO_E_CLOSED;
    IDXGIDevice3 *device = NULL;
    HRESULT hr = IUnknown_QueryInterface(dxgi, &iid_d3d_dxgi_device3, (void **)&device);
    IUnknown_Release(dxgi);
    if (SUCCEEDED(hr)) {
        IDXGIDevice3_Trim(device);
        IDXGIDevice3_Release(device);
    }
    return hr;
}
D3D_INSPECT_METHODS(D3dSurface, d3ds)
static HRESULT STDMETHODCALLTYPE d3ds_description(D3dSurface *s, D3dDescription *out) {
    CHECK_OUT(out);
    *out = (D3dDescription){0};
    IDXGISurface *surface = (IDXGISurface *)d3d_open(s);
    if (!surface)
        return RO_E_CLOSED;
    DXGI_SURFACE_DESC desc;
    HRESULT hr = IDXGISurface_GetDesc(surface, &desc);
    IDXGISurface_Release(surface);
    if (FAILED(hr))
        return hr;
    out->Width = (INT32)desc.Width;
    out->Height = (INT32)desc.Height;
    out->Format = (__x_ABI_CWindows_CGraphics_CDirectX_CDirectXPixelFormat)desc.Format;
    out->MultisampleDescription.Count = (INT32)desc.SampleDesc.Count;
    out->MultisampleDescription.Quality = (INT32)desc.SampleDesc.Quality;
    return S_OK;
}
static const D3dAccessVtbl d3da_vt = {d3da_query, d3da_add, d3da_release, d3da_get};
static const __x_ABI_CWindows_CFoundation_CIClosableVtbl d3dc_vt = {INSPECT_SLOTS(d3dc), d3dc_close};
static const __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDeviceVtbl d3dd_vt = {INSPECT_SLOTS(d3dd), d3dd_trim};
static const __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DSurfaceVtbl d3ds_vt = {INSPECT_SLOTS(d3ds), d3ds_description};
static const Binding d3d_device_bindings[] = {{&iid_d3d_device, &d3dd_vt}, {&iid_dq_closable, &d3dc_vt}, {&iid_d3d_access, &d3da_vt}};
static const Binding d3d_surface_bindings[] = {{&iid_d3d_surface, &d3ds_vt}, {&iid_dq_closable, &d3dc_vt}, {&iid_d3d_access, &d3da_vt}};

static HRESULT d3d_wrap(void *object, const GUID *dxgi_iid, const Binding *bindings, const WCHAR *name, IInspectable **out) {
    CHECK_OUT(out);
    *out = NULL;
    if (!object)
        return E_INVALIDARG;
    IUnknown *dxgi = NULL;
    HRESULT hr = IUnknown_QueryInterface((IUnknown *)object, dxgi_iid, (void **)&dxgi);
    if (FAILED(hr))
        return hr;
    D3dWrapper *w = make_object(sizeof(D3dWrapper), bindings, 3, name, destroy_d3d);
    if (!w) {
        IUnknown_Release(dxgi);
        return E_OUTOFMEMORY;
    }
    w->dxgi = dxgi;
    return publish(&w->base, &iid_inspectable, (void **)out);
}
HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice *device, IInspectable **out) {
    return d3d_wrap(device, &iid_d3d_dxgi_device, d3d_device_bindings, L"Windows.Graphics.DirectX.Direct3D11.IDirect3DDevice", out);
}
HRESULT WINAPI CreateDirect3D11SurfaceFromDXGISurface(IDXGISurface *surface, IInspectable **out) {
    return d3d_wrap(surface, &iid_d3d_dxgi_surface, d3d_surface_bindings, L"Windows.Graphics.DirectX.Direct3D11.IDirect3DSurface", out);
}
