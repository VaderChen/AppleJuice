#include <propvarutil.h>

namespace {

HRESULT clear_mf_variant(PROPVARIANT *value) {
    if (value->vt == (VT_VECTOR | VT_UNKNOWN)) {
        auto **items = reinterpret_cast<IUnknown **>(value->caub.pElems);
        const ULONG count = value->caub.cElems;
        if (!items && count) return E_POINTER;
        *value = {};
        for (ULONG i = 0; i < count; ++i) if (items[i]) items[i]->Release();
        CoTaskMemFree(items);
        return S_OK;
    }
    if (value->vt != (VT_VECTOR | VT_VARIANT)) return PropVariantClear(value);
    auto *items = value->capropvar.pElems;
    const ULONG count = value->capropvar.cElems;
    if (!items && count) return E_POINTER;
    *value = {};
    HRESULT result = S_OK;
    for (ULONG i = 0; i < count; ++i) {
        const HRESULT hr = clear_mf_variant(&items[i]);
        if (FAILED(hr) && SUCCEEDED(result)) result = hr;
    }
    CoTaskMemFree(items);
    return result;
}

HRESULT copy_mf_variant(PROPVARIANT *out, const PROPVARIANT& source, unsigned depth = 0) {
    if (depth == 32) return E_INVALIDARG;
    const bool interfaces = source.vt == (VT_VECTOR | VT_UNKNOWN);
    if (!interfaces && source.vt != (VT_VECTOR | VT_VARIANT)) return PropVariantCopy(out, &source);
    const ULONG count = source.caub.cElems;
    const size_t stride = interfaces ? sizeof(IUnknown *) : sizeof(PROPVARIANT);
    if (count && !source.caub.pElems) return E_POINTER;
    if (count > SIZE_MAX / stride) return E_OUTOFMEMORY;
    auto *items = count ? CoTaskMemAlloc(count * stride) : nullptr;
    if (count && !items) return E_OUTOFMEMORY;
    if (count) ZeroMemory(items, count * stride);
    out->vt = source.vt;
    out->caub.cElems = count;
    out->caub.pElems = static_cast<BYTE *>(items);
    for (ULONG i = 0; i < count; ++i) {
        if (interfaces) {
            auto *object = reinterpret_cast<IUnknown **>(source.caub.pElems)[i];
            if (object) object->AddRef();
            static_cast<IUnknown **>(items)[i] = object;
        } else {
            const HRESULT hr = copy_mf_variant(&static_cast<PROPVARIANT *>(items)[i], source.capropvar.pElems[i], depth + 1);
            if (FAILED(hr)) {
                clear_mf_variant(out);
                return hr;
            }
        }
    }
    return S_OK;
}

HRESULT mf_variant_text(PROPVARIANT& value, const void *bytes, ULONG size, bool narrow) {
    if (narrow) {
        if (size > INT_MAX || size > SIZE_MAX / sizeof(WCHAR)) return E_INVALIDARG;
        auto *text = static_cast<WCHAR *>(CoTaskMemAlloc(static_cast<size_t>(size) * sizeof(WCHAR)));
        if (!text) return E_OUTOFMEMORY;
        const int written = MultiByteToWideChar(CP_ACP, 0, static_cast<const char *>(bytes),
                                                static_cast<int>(size), text, static_cast<int>(size));
        if (written <= 0) {
            const DWORD error = GetLastError();
            CoTaskMemFree(text);
            return error ? HRESULT_FROM_WIN32(error) : E_UNEXPECTED;
        }
        text[written < static_cast<int>(size) ? written : written - 1] = L'\0';
        value.vt = VT_LPWSTR;
        value.pwszVal = text;
        return S_OK;
    }
    if (size < sizeof(WCHAR) || size % sizeof(WCHAR)) return E_INVALIDARG;
    const auto *source = static_cast<const WCHAR *>(bytes);
    size_t length = 0;
    while (length < size / sizeof(WCHAR) && source[length]) ++length;
    if (length == size / sizeof(WCHAR)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    const size_t copied = (length + 1) * sizeof(WCHAR);
    auto *text = static_cast<WCHAR *>(CoTaskMemAlloc(copied));
    if (!text) return E_OUTOFMEMORY;
    std::memcpy(text, bytes, copied);
    value.vt = VT_LPWSTR;
    value.pwszVal = text;
    return S_OK;
}

HRESULT create_mf_variant(PROPVARIANT& value, VARTYPE type, const void *data, ULONG bytes) {
    if (type & VT_VECTOR) return MF_E_PROPERTY_VECTOR_NOT_ALLOWED;
    if ((bytes && !data) || (!bytes && type != VT_EMPTY && type != VT_BLOB)) return E_INVALIDARG;
    value.vt = type;
    switch (type) {
    case VT_EMPTY: return bytes ? E_INVALIDARG : S_OK;
    case VT_BOOL: {
        const auto *raw = static_cast<const BYTE *>(data);
        for (ULONG i = 0; i < bytes; ++i) if (raw[i]) { value.boolVal = VARIANT_TRUE; break; }
        return S_OK;
    }
    case VT_LPSTR: return mf_variant_text(value, data, bytes, true);
    case VT_BSTR: case VT_LPWSTR: return mf_variant_text(value, data, bytes, false);
    case VT_BLOB:
        if (bytes) {
            value.blob.pBlobData = static_cast<BYTE *>(CoTaskMemAlloc(bytes));
            if (!value.blob.pBlobData) return E_OUTOFMEMORY;
            std::memcpy(value.blob.pBlobData, data, bytes);
        }
        value.blob.cbSize = bytes;
        return S_OK;
    case VT_CLSID:
        if (bytes != sizeof(CLSID)) return E_INVALIDARG;
        value.puuid = static_cast<CLSID *>(CoTaskMemAlloc(bytes));
        if (!value.puuid) return E_OUTOFMEMORY;
        std::memcpy(value.puuid, data, bytes);
        return S_OK;
    case VT_DECIMAL:
        if (bytes != sizeof(DECIMAL)) return E_INVALIDARG;
        std::memcpy(&value.decVal, data, bytes);
        value.vt = VT_DECIMAL;
        return S_OK;
    case VT_DISPATCH: case VT_UNKNOWN: {
        if (bytes > sizeof(IUnknown *)) return E_INVALIDARG;
        IUnknown *object = nullptr;
        std::memcpy(&object, data, bytes);
        if (object) object->AddRef();
        if (type == VT_UNKNOWN) value.punkVal = object;
        else value.pdispVal = static_cast<IDispatch *>(object);
        return S_OK;
    }
    case VT_I1: case VT_UI1: case VT_I2: case VT_UI2: case VT_I4: case VT_UI4:
    case VT_I8: case VT_UI8: case VT_INT: case VT_UINT: case VT_FILETIME:
        if (bytes > sizeof(value.uhVal)) return E_INVALIDARG;
        std::memcpy(&value.uhVal, data, bytes);
        return S_OK;
    default: return E_INVALIDARG;
    }
}

}

extern "C" HRESULT WINAPI CreatePropVariant(PROPVARIANT *out, VARTYPE type, const void *data, DWORD bytes) {
    if (!out) return E_POINTER;
    *out = {};
    PROPVARIANT next{};
    const HRESULT hr = create_mf_variant(next, type, data, bytes);
    if (SUCCEEDED(hr)) *out = next;
    return hr;
}

extern "C" HRESULT WINAPI CopyPropVariant(PROPVARIANT *out, const PROPVARIANT *source, VARTYPE type) {
    if (!out || !source) return E_INVALIDARG;
    if (out == source) return E_POINTER;
    *out = {};
    HRESULT hr = copy_mf_variant(out, *source);
    if (FAILED(hr) || source->vt == type) return hr;
    if ((type & ~VT_TYPEMASK) || (source->vt & VT_VECTOR)) return MF_E_PROPERTY_VECTOR_NOT_ALLOWED;
    PROPVARIANT converted{};
    hr = PropVariantChangeType(&converted, *out, PVCHF_ALPHABOOL, type);
    if (SUCCEEDED(hr)) {
        clear_mf_variant(out);
        *out = converted;
    } else {
        PropVariantClear(&converted);
        if (hr == DISP_E_TYPEMISMATCH || hr == E_INVALIDARG) hr = MF_E_PROPERTY_TYPE_NOT_SUPPORTED;
    }
    return hr;
}

extern "C" HRESULT WINAPI DestroyPropVariant(PROPVARIANT *value) {
    if (!value) return E_POINTER;
    return clear_mf_variant(value);
}
