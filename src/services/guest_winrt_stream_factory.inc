static const WCHAR buffer_class[] = L"Windows.Storage.Streams.Buffer";
static const WCHAR memory_class[] = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
INSPECT_METHODS(IActivationFactory, activation)
INSPECT_METHODS(IBufferFactory, buffer_factory)
static HRESULT WINAPI factory_buffer(IBufferFactory *self, UINT32 cap, IBuffer **out) {
    (void)self;
    return make_buffer(cap, out);
}
static HRESULT WINAPI factory_activate(IActivationFactory *self, IInspectable **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (owner(self)->name == buffer_class)
        return E_NOTIMPL; /* Buffer 的建構子需要容量。 */
    IStream *base = NULL;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &base);
    if (SUCCEEDED(hr)) {
        hr = make_stream_over(base, BSOS_DEFAULT, memory_class, &stream_inspectable, (void **)out);
        IStream_Release(base);
    }
    return hr;
}
static IActivationFactoryVtbl activation_vt = {INSPECT_SLOTS(activation), factory_activate};
static IBufferFactoryVtbl buffer_factory_vt = {INSPECT_SLOTS(buffer_factory), factory_buffer};

HRESULT WINAPI DllGetActivationFactory(HSTRING id, IActivationFactory **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    UINT32 length;
    const WCHAR *name = WindowsGetStringRawBuffer(id, &length);
    static const Binding kinds[] = {{&stream_activation, &activation_vt}, {&stream_buffer_factory, &buffer_factory_vt}};
    BOOL buffer =
        length == ARRAYSIZE(buffer_class) - 1 && !__builtin_memcmp(name, buffer_class, length * sizeof(WCHAR));
    if (!buffer &&
        !(length == ARRAYSIZE(memory_class) - 1 && !__builtin_memcmp(name, memory_class, length * sizeof(WCHAR))))
        return CLASS_E_CLASSNOTAVAILABLE;
    Object *o = alloc_zero(sizeof(*o));
    if (!o)
        return E_OUTOFMEMORY;
    init_object(o, kinds, buffer ? 2 : 1, buffer ? 2 : 1, buffer ? buffer_class : memory_class, NULL);
    *out = (IActivationFactory *)&o->view[0];
    return S_OK;
}
HRESULT WINAPI DllCanUnloadNow(void) { return InterlockedCompareExchange(&objects, 0, 0) ? S_FALSE : S_OK; }
