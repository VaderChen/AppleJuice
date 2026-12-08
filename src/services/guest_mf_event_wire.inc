#include "mf_event_variant_layout.h"

extern "C" HRESULT WINAPI PropVariantToStream(IStream *, const PROPVARIANT *);
extern "C" HRESULT WINAPI PropVariantFromStream(IStream *, PROPVARIANT *);

namespace {

struct EventValue {
    PROPVARIANT value{};
    ~EventValue() { PropVariantClear(&value); }
};

HRESULT write_event_unknown(const MediaWire& wire, IUnknown *object, MarshaledReference& packet) {
    HRESULT hr = wire.write(DWORD{object != nullptr});
    if (FAILED(hr) || !object) return hr;
    Ref<IMFMediaType> media_type;
    const bool marshal = FAILED(media_type.query(object));
    hr = wire.write(DWORD{marshal});
    if (FAILED(hr)) return hr;
    return marshal ? packet.write(wire, object) : MFSerializeMediaTypeToStream(media_type.get(), wire.stream);
}

HRESULT read_event_unknown(const MediaWire& wire, PROPVARIANT& value) {
    DWORD present = 0, marshal = 0;
    HRESULT hr = wire.read(present);
    if (SUCCEEDED(hr) && present) hr = wire.read(marshal);
    if (FAILED(hr)) return hr;
    value.vt = VT_UNKNOWN;
    if (!present) return S_OK;
    if (marshal) {
        Ref<IStream> packet;
        hr = read_marshaled_packet(wire, packet);
        return FAILED(hr) ? hr : CoUnmarshalInterface(packet.get(), IID_IUnknown, reinterpret_cast<void **>(&value.punkVal));
    }
    IMFMediaType *media_type = nullptr;
    hr = MFDeserializeMediaTypeFromStream(&media_type, wire.stream);
    value.punkVal = media_type;
    return hr;
}

HRESULT write_event_value(const MediaWire& wire, const PROPVARIANT& value, MarshaledReference& packet, unsigned depth = 0) {
    if (depth == 32) return MF_E_INVALID_FILE_FORMAT;
    if (value.vt == VT_BSTR || value.vt == VT_LPSTR || value.vt == VT_LPWSTR ||
        value.vt == VT_BLOB || value.vt == VT_CLSID)
        return PropVariantToStream(wire.stream, &value);
    HRESULT hr = wire.write(value.vt);
    if (FAILED(hr)) return hr;
    if (const auto size = mf_event_scalar_size(value.vt)) return wire.write(&value.uhVal, size);
    if (const auto size = mf_event_vector_size(value.vt)) {
        const auto count = value.caub.cElems;
        if (count > MAXDWORD / size || (count && !value.caub.pElems)) return E_INVALIDARG;
        hr = wire.write(count);
        return SUCCEEDED(hr) && count ? wire.write(value.caub.pElems, count * size) : hr;
    }
    switch (value.vt) {
    case VT_EMPTY: case VT_NULL: return S_OK;
    case VT_UNKNOWN:
        return depth ? MF_E_INVALIDTYPE : write_event_unknown(wire, value.punkVal, packet);
    case VT_VECTOR | VT_LPWSTR:
        if (value.calpwstr.cElems && !value.calpwstr.pElems) return E_INVALIDARG;
        hr = wire.write(value.calpwstr.cElems);
        for (ULONG i = 0; SUCCEEDED(hr) && i < value.calpwstr.cElems; ++i) {
            const auto text = value.calpwstr.pElems[i];
            const size_t length = text ? wcslen(text) : 0;
            if (length >= MAXDWORD / sizeof(WCHAR)) return E_INVALIDARG;
            const ULONG bytes = static_cast<ULONG>((length + 1) * sizeof(WCHAR));
            hr = wire.write(bytes);
            if (SUCCEEDED(hr)) hr = wire.write(text ? text : L"", bytes);
        }
        return hr;
    case VT_VECTOR | VT_VARIANT:
        if (value.capropvar.cElems && !value.capropvar.pElems) return E_INVALIDARG;
        hr = wire.write(value.capropvar.cElems);
        for (ULONG i = 0; SUCCEEDED(hr) && i < value.capropvar.cElems; ++i)
            hr = write_event_value(wire, value.capropvar.pElems[i], packet, depth + 1);
        return hr;
    case VT_VECTOR | VT_BLOB: {
        const auto *const blobs = reinterpret_cast<const BLOB *>(value.caub.pElems);
        if (value.caub.cElems && !blobs) return E_INVALIDARG;
        hr = wire.write(value.caub.cElems);
        for (ULONG i = 0; SUCCEEDED(hr) && i < value.caub.cElems; ++i) {
            const auto& blob = blobs[i];
            if (blob.cbSize && !blob.pBlobData) return E_INVALIDARG;
            hr = wire.write(blob.cbSize);
            if (SUCCEEDED(hr) && blob.cbSize) hr = wire.write(blob.pBlobData, blob.cbSize);
        }
        return hr;
    }
    default: return MF_E_INVALIDTYPE;
    }
}

HRESULT fit_event_data(const MediaWire& wire, ULONG count, unsigned size) {
    ULONG left = 0;
    const HRESULT hr = wire.remaining(left);
    return FAILED(hr) ? hr : count <= left / size ? S_OK : STG_E_READFAULT;
}

HRESULT read_event_blob(const MediaWire& wire, BLOB& blob) {
    ULONG bytes = 0;
    HRESULT hr = wire.read(bytes);
    if (SUCCEEDED(hr)) hr = fit_event_data(wire, bytes, 1);
    if (FAILED(hr) || !bytes) return hr;
    blob.pBlobData = static_cast<BYTE *>(CoTaskMemAlloc(bytes));
    if (!blob.pBlobData) return E_OUTOFMEMORY;
    blob.cbSize = bytes;
    return wire.read(blob.pBlobData, bytes);
}

HRESULT read_event_value(const MediaWire& wire, PROPVARIANT& value, unsigned depth = 0) {
    if (depth == 32) return MF_E_INVALID_FILE_FORMAT;
    ULARGE_INTEGER start{};
    HRESULT hr = wire.seek(STREAM_SEEK_CUR, &start);
    VARTYPE type = VT_EMPTY;
    if (SUCCEEDED(hr)) hr = wire.read(type);
    if (FAILED(hr)) return hr;
    if (type == VT_BSTR || type == VT_LPSTR || type == VT_LPWSTR || type == VT_BLOB || type == VT_CLSID) {
        if (type != VT_CLSID) {
            ULONG bytes = 0;
            hr = wire.read(bytes);
            if (SUCCEEDED(hr)) hr = fit_event_data(wire, bytes, 1);
            if (FAILED(hr)) return hr;
        }
        LARGE_INTEGER offset{};
        offset.QuadPart = start.QuadPart;
        hr = wire.stream->Seek(offset, STREAM_SEEK_SET, nullptr);
        return FAILED(hr) ? hr : PropVariantFromStream(wire.stream, &value);
    }
    value.vt = type;
    if (const auto size = mf_event_scalar_size(type)) return wire.read(&value.uhVal, size);
    if (const auto size = mf_event_vector_size(type)) {
        ULONG count = 0;
        hr = wire.read(count);
        if (SUCCEEDED(hr)) hr = fit_event_data(wire, count, size);
        if (FAILED(hr) || !count) return hr;
        value.caub.pElems = static_cast<BYTE *>(CoTaskMemAlloc(count * size));
        if (!value.caub.pElems) return E_OUTOFMEMORY;
        value.caub.cElems = count;
        return wire.read(value.caub.pElems, count * size);
    }
    switch (type) {
    case VT_EMPTY: case VT_NULL: return S_OK;
    case VT_UNKNOWN: return depth ? MF_E_INVALIDTYPE : read_event_unknown(wire, value);
    case VT_VECTOR | VT_LPWSTR:
    case VT_VECTOR | VT_BLOB:
    case VT_VECTOR | VT_VARIANT: {
        ULONG count = 0;
        hr = wire.read(count);
        const bool strings = type == (VT_VECTOR | VT_LPWSTR);
        const bool blobs = type == (VT_VECTOR | VT_BLOB);
        if (SUCCEEDED(hr)) hr = fit_event_data(wire, count, strings || blobs ? sizeof(ULONG) : sizeof(VARTYPE));
        if (FAILED(hr) || !count) return hr;
        const size_t stride = strings ? sizeof(LPWSTR) : blobs ? sizeof(BLOB) : sizeof(PROPVARIANT);
        if (count > SIZE_MAX / stride) return E_OUTOFMEMORY;
        auto *items = CoTaskMemAlloc(count * stride);
        if (!items) return E_OUTOFMEMORY;
        ZeroMemory(items, count * stride);
        value.caub.pElems = static_cast<BYTE *>(items);
        value.caub.cElems = count;
        for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
            if (blobs) {
                hr = read_event_blob(wire, static_cast<BLOB *>(items)[i]);
                continue;
            }
            if (!strings) {
                hr = read_event_value(wire, value.capropvar.pElems[i], depth + 1);
                continue;
            }
            ULONG bytes = 0;
            hr = wire.read(bytes);
            if (SUCCEEDED(hr)) hr = fit_event_data(wire, bytes, 1);
            if (FAILED(hr)) break;
            if (!bytes || bytes % sizeof(WCHAR)) return MF_E_INVALID_FILE_FORMAT;
            auto *text = static_cast<WCHAR *>(CoTaskMemAlloc(bytes));
            if (!text) return E_OUTOFMEMORY;
            value.calpwstr.pElems[i] = text;
            hr = wire.read(text, bytes);
            if (SUCCEEDED(hr) && text[bytes / sizeof(WCHAR) - 1]) return MF_E_INVALID_FILE_FORMAT;
        }
        return hr;
    }
    default:
        value.vt = VT_EMPTY;
        return MF_E_INVALIDTYPE;
    }
}

}

extern "C" HRESULT WINAPI MFSerializeEvent(IMFMediaEvent *event, DWORD *size, BYTE **output) {
    if (!size || !output) return E_POINTER;
    *size = 0;
    *output = nullptr;
    if (!event) return E_POINTER;

    MediaEventType type = 0;
    GUID extended{};
    HRESULT status = S_OK;
    EventValue payload;
    HRESULT hr = event->GetType(&type);
    if (SUCCEEDED(hr)) hr = event->GetExtendedType(&extended);
    if (SUCCEEDED(hr)) hr = event->GetStatus(&status);
    if (SUCCEEDED(hr)) hr = event->GetValue(&payload.value);
    Ref<IMFAttributes> attributes;
    if (SUCCEEDED(hr)) hr = snapshot_attributes(event, attributes);
    Ref<IStream> stream;
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(nullptr, TRUE, stream.put());
    if (FAILED(hr)) return hr;
    const MediaWire wire{stream.get()};
    MarshaledReference packet;
    hr = wire.write(type);
    if (SUCCEEDED(hr)) hr = wire.write(extended);
    if (SUCCEEDED(hr)) hr = wire.write(status);
    if (SUCCEEDED(hr)) hr = MFSerializeAttributesToStream(attributes.get(), 0, stream.get());
    if (SUCCEEDED(hr)) hr = wire.write(DWORD{0});
    if (SUCCEEDED(hr)) hr = write_event_value(wire, payload.value, packet);
    if (SUCCEEDED(hr)) hr = publish_wire(wire, size, output);
    if (SUCCEEDED(hr)) packet.publish();
    return hr;
}

extern "C" HRESULT WINAPI MFDeserializeEvent(const BYTE *input, DWORD size, IMFMediaEvent **output) {
    if (!output) return E_POINTER;
    *output = nullptr;
    if (!input) return E_POINTER;

    Ref<IStream> stream;
    HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, stream.put());
    if (SUCCEEDED(hr)) hr = input_wire(stream.get(), input, size);
    if (FAILED(hr)) return hr;
    const MediaWire wire{stream.get()};
    MediaEventType type = 0;
    GUID extended{};
    HRESULT status = S_OK;
    DWORD reserved = 0;
    hr = wire.read(type);
    if (SUCCEEDED(hr)) hr = wire.read(extended);
    if (SUCCEEDED(hr)) hr = wire.read(status);
    Ref<IMFAttributes> attributes;
    if (SUCCEEDED(hr)) hr = MFCreateAttributes(attributes.put(), 0);
    if (SUCCEEDED(hr)) hr = MFDeserializeAttributesFromStream(attributes.get(), 0, stream.get());
    if (SUCCEEDED(hr)) hr = wire.read(reserved);
    if (FAILED(hr)) return hr;
    if (reserved) return E_INVALIDARG;

    EventValue payload;
    hr = read_event_value(wire, payload.value);
    Ref<IMFMediaEvent> event;
    if (SUCCEEDED(hr)) hr = MFCreateMediaEvent(type, extended, status, &payload.value, event.put());
    if (SUCCEEDED(hr)) hr = attributes->CopyAllItems(event.get());
    if (SUCCEEDED(hr)) {
        *output = event.get();
        (*output)->AddRef();
    }
    return hr;
}
