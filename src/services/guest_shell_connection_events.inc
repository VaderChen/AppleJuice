/* Shell 連線點廣播。列舉器、來源介面及各接收端都由客體 COM 物件提供。 */
static const GUID event_container = {0xb196b284,0xbab4,0x101a,{0xb6,0x9c,0,0xaa,0,0x34,0x1d,7}};
static const GUID event_notify = {0x9bfbbc02,0xeff1,0x101a,{0x84,0xed,0,0xaa,0,0x34,0x1d,7}};
static const GUID event_dispatch = {0x00020400,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID event_null = {0};

static HRESULT find_event_point(IUnknown *source, REFIID outgoing, IConnectionPoint **point)
{
    IConnectionPointContainer *container = NULL;
    *point = NULL;
    if (!source) return E_NOINTERFACE;
    HRESULT hr = IUnknown_QueryInterface(source, &event_container, (void **)&container);
    if (FAILED(hr)) return hr;
    hr = IConnectionPointContainer_FindConnectionPoint(container, outgoing, point);
    IConnectionPointContainer_Release(container);
    return hr;
}

static HRESULT broadcast_event(IConnectionPoint *point, REFIID outgoing, DISPID member,
                               DISPPARAMS *args, BOOL notify)
{
    if (!point) return E_NOINTERFACE;
    IEnumConnections *connections = NULL;
    HRESULT hr = IConnectionPoint_EnumConnections(point, &connections);
    if (FAILED(hr)) return hr;
    if (!connections) return E_UNEXPECTED;

    DISPPARAMS empty = {0};
    CONNECTDATA item;
    ULONG fetched;
    while (IEnumConnections_Next(connections, 1, &item, &fetched) == S_OK) {
        if (notify) {
            IPropertyNotifySink *sink = NULL;
            if (SUCCEEDED(IUnknown_QueryInterface(item.pUnk, &event_notify, (void **)&sink))) {
                IPropertyNotifySink_OnChanged(sink, member);
                IPropertyNotifySink_Release(sink);
            }
        } else {
            IDispatch *sink = NULL;
            HRESULT queried = outgoing ? IUnknown_QueryInterface(item.pUnk, outgoing, (void **)&sink) : E_NOINTERFACE;
            if (FAILED(queried))
                queried = IUnknown_QueryInterface(item.pUnk, &event_dispatch, (void **)&sink);
            if (SUCCEEDED(queried)) {
                IDispatch_Invoke(sink, member, &event_null, 0, DISPATCH_METHOD, args ? args : &empty, NULL, NULL, NULL);
                IDispatch_Release(sink);
            }
        }
        IUnknown_Release(item.pUnk);
    }
    IEnumConnections_Release(connections);
    return notify ? hr : S_OK;
}

__declspec(dllexport) HRESULT WINAPI ShellPointInvoke(IConnectionPoint *point, DISPID member, DISPPARAMS *args)
{
    IID outgoing;
    if (!point) return E_NOINTERFACE;
    HRESULT hr = IConnectionPoint_GetConnectionInterface(point, &outgoing);
    return broadcast_event(point, SUCCEEDED(hr) ? &outgoing : NULL, member, args, FALSE);
}

__declspec(dllexport) HRESULT WINAPI ShellPointChanged(IConnectionPoint *point, DISPID member)
{
    return broadcast_event(point, NULL, member, NULL, TRUE);
}

__declspec(dllexport) HRESULT __cdecl ShellContainerInvokeParam(IUnknown *source, REFIID outgoing, DISPID member,
                                                                VARIANTARG *buffer, DWORD count, ...)
{
    IConnectionPoint *point;
    HRESULT hr = find_event_point(source, outgoing, &point);
    if (FAILED(hr)) return hr;
    typedef HRESULT (WINAPI *PackParams)(DISPPARAMS *, VARIANTARG *, UINT, va_list);
    PackParams pack = (PackParams)GetProcAddress(GetModuleHandleW(L"shlwapi.dll"), MAKEINTRESOURCEA(281));
    if (pack) {
        DISPPARAMS args;
        va_list values;
        va_start(values, count);
        hr = pack(&args, buffer, count, values);
        va_end(values);
        if (SUCCEEDED(hr)) hr = broadcast_event(point, outgoing, member, &args, FALSE);
    } else hr = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    IConnectionPoint_Release(point);
    return hr;
}

__declspec(dllexport) HRESULT WINAPI ShellContainerChanged(IUnknown *source, DISPID member)
{
    IConnectionPoint *point;
    HRESULT hr = find_event_point(source, &event_notify, &point);
    if (SUCCEEDED(hr)) {
        hr = ShellPointChanged(point, member);
        IConnectionPoint_Release(point);
    }
    return hr;
}
