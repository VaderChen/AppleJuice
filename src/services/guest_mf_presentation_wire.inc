// MFPlat 呈現描述元由媒體型別記錄、IMFA 屬性及可選的 COM 介面記錄組成。
extern "C" HRESULT WINAPI MFSerializeMediaTypeToStream(IMFMediaType *, IStream *);
extern "C" HRESULT WINAPI MFDeserializeMediaTypeFromStream(IMFMediaType **, IStream *);

namespace {

struct MediaWire {
    IStream *stream;

    HRESULT read(void *bytes, ULONG size) const {
        ULONG done = 0;
        const auto hr = stream->Read(bytes, size, &done);
        return FAILED(hr) ? hr : done == size ? S_OK : STG_E_READFAULT;
    }
    HRESULT write(const void *bytes, ULONG size) const {
        ULONG done = 0;
        const auto hr = stream->Write(bytes, size, &done);
        return FAILED(hr) ? hr : done == size ? S_OK : STG_E_WRITEFAULT;
    }
    template<class T> HRESULT read(T& value) const { return read(&value, sizeof(value)); }
    template<class T> HRESULT write(const T& value) const { return write(&value, sizeof(value)); }

    HRESULT seek(DWORD origin, ULARGE_INTEGER *position = nullptr) const {
        LARGE_INTEGER zero{};
        return stream->Seek(zero, origin, position);
    }
    HRESULT size(ULONG& bytes) const {
        STATSTG stat{};
        const HRESULT hr = stream->Stat(&stat, STATFLAG_NONAME);
        if (FAILED(hr)) return hr;
        if (stat.cbSize.HighPart) return STG_E_MEDIUMFULL;
        bytes = stat.cbSize.LowPart;
        return S_OK;
    }
    HRESULT remaining(ULONG& bytes) const {
        HRESULT hr = size(bytes);
        ULARGE_INTEGER position{};
        if (SUCCEEDED(hr)) hr = seek(STREAM_SEEK_CUR, &position);
        if (FAILED(hr)) return hr;
        if (position.QuadPart > bytes) return STG_E_READFAULT;
        bytes -= position.LowPart;
        return S_OK;
    }
    HRESULT copy_to(IStream *target, ULONGLONG bytes) const {
        ULARGE_INTEGER request{}, received{}, written{};
        request.QuadPart = bytes;
        const HRESULT hr = stream->CopyTo(target, request, &received, &written);
        if (FAILED(hr)) return hr;
        if (received.QuadPart != bytes) return STG_E_READFAULT;
        return written.QuadPart == bytes ? S_OK : STG_E_WRITEFAULT;
    }
};

HRESULT snapshot_attributes(IMFAttributes *attributes, Ref<IMFAttributes>& snapshot) {
    const HRESULT hr = MFCreateAttributes(snapshot.put(), 0);
    return FAILED(hr) ? hr : attributes->CopyAllItems(snapshot.get());
}

HRESULT input_wire(IStream *stream, const BYTE *input, DWORD size) {
    const MediaWire wire{stream};
    const HRESULT hr = wire.write(input, size);
    return FAILED(hr) ? hr : wire.seek(STREAM_SEEK_SET);
}

HRESULT publish_wire(const MediaWire& wire, DWORD *size, BYTE **output) {
    ULONG bytes = 0;
    HRESULT hr = wire.size(bytes);
    if (SUCCEEDED(hr)) hr = wire.seek(STREAM_SEEK_SET);
    if (FAILED(hr)) return hr;
    auto *buffer = static_cast<BYTE *>(CoTaskMemAlloc(bytes));
    if (!buffer) return E_OUTOFMEMORY;
    hr = wire.read(buffer, bytes);
    if (FAILED(hr)) {
        CoTaskMemFree(buffer);
        return hr;
    }
    *output = buffer;
    *size = bytes;
    return S_OK;
}

class MarshaledReference {
    Ref<IStream> packet_;
    bool transferred_{};
public:
    ~MarshaledReference() {
        if (transferred_ || !packet_) return;
        if (SUCCEEDED(MediaWire{packet_.get()}.seek(STREAM_SEEK_SET))) CoReleaseMarshalData(packet_.get());
    }

    HRESULT write(const MediaWire& wire, IUnknown *object) {
        Ref<IStream> packet;
        HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, packet.put());
        if (SUCCEEDED(hr)) hr = CoMarshalInterface(packet.get(), IID_IUnknown, object, MSHCTX_LOCAL, nullptr, MSHLFLAGS_NORMAL);
        if (FAILED(hr)) return hr;
        packet_.reset(packet.get());
        const MediaWire body{packet.get()};
        ULONG size = 0;
        hr = body.size(size);
        if (SUCCEEDED(hr)) hr = body.seek(STREAM_SEEK_SET);
        if (SUCCEEDED(hr)) hr = wire.write(static_cast<ULONGLONG>(size));
        if (SUCCEEDED(hr)) hr = body.copy_to(wire.stream, size);
        return hr;
    }

    void publish() { transferred_ = true; }
};

// 封送完成後，成功交付的記錄由接收方解封送。中途失敗時回收已封送的參照。
class PresentationReferences {
    Array<MarshaledReference> packets_;
public:
    HRESULT write(const MediaWire& wire, IMFAttributes *attributes) {
        UINT32 count = 0;
        HRESULT hr = attributes->GetCount(&count);
        if (FAILED(hr)) return hr;
        Array<GUID> keys;
        if (!keys.allocate(count)) return E_OUTOFMEMORY;
        DWORD references = 0;
        for (UINT32 i = 0; i < count; ++i) {
            GUID key;
            MF_ATTRIBUTE_TYPE type;
            hr = attributes->GetItemByIndex(i, &key, nullptr);
            if (SUCCEEDED(hr)) hr = attributes->GetItemType(key, &type);
            if (FAILED(hr)) return hr;
            if (type == MF_ATTRIBUTE_IUNKNOWN) keys[references++] = key;
        }
        if (!packets_.allocate(references)) return E_OUTOFMEMORY;
        hr = wire.write(references);
        for (DWORD i = 0; SUCCEEDED(hr) && i < references; ++i) {
            Ref<IUnknown> item;
            hr = attributes->GetUnknown(keys[i], IID_IUnknown, reinterpret_cast<void **>(item.put()));
            if (SUCCEEDED(hr)) hr = wire.write(keys[i]);
            if (SUCCEEDED(hr)) hr = packets_[i].write(wire, item.get());
        }
        return hr;
    }

    void publish() { for (auto& packet : packets_) packet.publish(); }
};

HRESULT read_marshaled_packet(const MediaWire& wire, Ref<IStream>& packet) {
    ULONGLONG size = 0;
    ULONG remaining = 0;
    HRESULT hr = wire.read(size);
    if (SUCCEEDED(hr)) hr = wire.remaining(remaining);
    if (FAILED(hr)) return hr;
    if (!size || size > remaining) return STG_E_READFAULT;
    hr = CreateStreamOnHGlobal(nullptr, TRUE, packet.put());
    if (SUCCEEDED(hr)) hr = wire.copy_to(packet.get(), size);
    if (SUCCEEDED(hr)) hr = MediaWire{packet.get()}.seek(STREAM_SEEK_SET);
    return hr;
}

HRESULT read_presentation_references(const MediaWire& wire, IMFAttributes *attributes) {
    DWORD count = 0;
    ULONG left = 0;
    HRESULT hr = wire.read(count);
    if (SUCCEEDED(hr)) hr = wire.remaining(left);
    if (FAILED(hr)) return hr;
    if (count > left / (sizeof(GUID) + sizeof(ULONGLONG) + 1)) return STG_E_READFAULT;
    struct Record { GUID key{}; Ref<IStream> packet; };
    Array<Record> records;
    if (!records.allocate(count)) return E_OUTOFMEMORY;
    for (auto& entry : records) {
        hr = wire.read(entry.key);
        if (SUCCEEDED(hr)) hr = read_marshaled_packet(wire, entry.packet);
        if (FAILED(hr)) return hr;
    }
    for (auto& entry : records) {
        Ref<IUnknown> item;
        hr = CoUnmarshalInterface(entry.packet.get(), IID_IUnknown, reinterpret_cast<void **>(item.put()));
        if (SUCCEEDED(hr)) hr = attributes->SetUnknown(entry.key, item.get());
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

HRESULT write_presentation_stream(const MediaWire& wire, IMFStreamDescriptor *descriptor) {
    DWORD identifier = 0, count = 0;
    Ref<IMFMediaTypeHandler> handler;
    Ref<IMFMediaType> current;
    HRESULT hr = descriptor->GetStreamIdentifier(&identifier);
    if (SUCCEEDED(hr)) hr = descriptor->GetMediaTypeHandler(handler.put());
    if (SUCCEEDED(hr)) {
        hr = handler->GetCurrentMediaType(current.put());
        if (hr == MF_E_NOT_INITIALIZED || hr == MF_E_TRANSFORM_TYPE_NOT_SET) hr = S_OK;
    }
    if (SUCCEEDED(hr)) hr = handler->GetMediaTypeCount(&count);
    if (SUCCEEDED(hr)) hr = wire.write(identifier);
    if (SUCCEEDED(hr)) hr = MFSerializeMediaTypeToStream(current.get(), wire.stream);
    if (SUCCEEDED(hr)) hr = wire.write(count);
    for (DWORD i = 0; SUCCEEDED(hr) && i < count; ++i) {
        Ref<IMFMediaType> type;
        hr = handler->GetMediaTypeByIndex(i, type.put());
        if (SUCCEEDED(hr)) hr = MFSerializeMediaTypeToStream(type.get(), wire.stream);
    }
    Ref<IMFAttributes> attributes;
    if (SUCCEEDED(hr)) hr = snapshot_attributes(descriptor, attributes);
    if (SUCCEEDED(hr)) hr = MFSerializeAttributesToStream(attributes.get(), 0, wire.stream);
    return hr;
}

HRESULT read_presentation_stream(const MediaWire& wire, IMFStreamDescriptor **output) {
    DWORD identifier = 0, count = 0;
    Ref<IMFMediaType> current;
    HRESULT hr = wire.read(identifier);
    if (SUCCEEDED(hr)) hr = MFDeserializeMediaTypeFromStream(current.put(), wire.stream);
    if (SUCCEEDED(hr)) hr = wire.read(count);
    ULONG remaining = 0;
    if (SUCCEEDED(hr)) hr = wire.remaining(remaining);
    if (FAILED(hr)) return hr;
    if (!count || count > remaining / sizeof(DWORD)) return MF_E_INVALID_FILE_FORMAT;
    Array<Ref<IMFMediaType>> types;
    Array<IMFMediaType *> pointers;
    if (!types.allocate(count) || !pointers.allocate(count)) return E_OUTOFMEMORY;
    for (DWORD i = 0; i < count; ++i) {
        hr = MFDeserializeMediaTypeFromStream(types[i].put(), wire.stream);
        if (FAILED(hr)) return hr;
        if (!types[i]) return MF_E_INVALID_FILE_FORMAT;
        pointers[i] = types[i].get();
    }
    Ref<IMFStreamDescriptor> descriptor;
    hr = MFCreateStreamDescriptor(identifier, count, pointers.begin(), descriptor.put());
    if (SUCCEEDED(hr)) hr = MFDeserializeAttributesFromStream(descriptor.get(), 0, wire.stream);
    if (SUCCEEDED(hr) && current) {
        Ref<IMFMediaTypeHandler> handler;
        hr = descriptor->GetMediaTypeHandler(handler.put());
        if (SUCCEEDED(hr)) hr = handler->SetCurrentMediaType(current.get());
    }
    if (SUCCEEDED(hr)) {
        *output = descriptor.get();
        (*output)->AddRef();
    }
    return hr;
}

HRESULT read_presentation(const MediaWire& wire, IMFPresentationDescriptor **output) {
    DWORD present = 0, marshaled = 0, count = 0;
    HRESULT hr = wire.read(present);
    if (FAILED(hr)) return hr;
    if (!present) return E_FAIL;
    hr = wire.read(marshaled);
    if (FAILED(hr)) return hr;
    if (marshaled) {
        Ref<IStream> packet;
        hr = read_marshaled_packet(wire, packet);
        return FAILED(hr) ? hr : CoUnmarshalInterface(packet.get(), __uuidof(IMFPresentationDescriptor), reinterpret_cast<void **>(output));
    }

    ULONG remaining = 0;
    hr = wire.read(count);
    if (SUCCEEDED(hr)) hr = wire.remaining(remaining);
    if (FAILED(hr)) return hr;
    if (!count || count > remaining / (4 * sizeof(DWORD))) return MF_E_INVALID_FILE_FORMAT;
    Array<Ref<IMFStreamDescriptor>> streams;
    Array<IMFStreamDescriptor *> descriptors;
    Array<DWORD> selected;
    if (!streams.allocate(count) || !descriptors.allocate(count) || !selected.allocate(count)) return E_OUTOFMEMORY;
    for (DWORD i = 0; i < count; ++i) {
        hr = wire.read(selected[i]);
        if (SUCCEEDED(hr)) hr = read_presentation_stream(wire, streams[i].put());
        if (FAILED(hr)) return hr;
        if (!streams[i]) return MF_E_INVALID_FILE_FORMAT;
        descriptors[i] = streams[i].get();
    }
    Ref<IMFPresentationDescriptor> presentation;
    hr = MFCreatePresentationDescriptor(count, descriptors.begin(), presentation.put());
    if (SUCCEEDED(hr)) hr = MFDeserializeAttributesFromStream(presentation.get(), 0, wire.stream);
    if (SUCCEEDED(hr)) hr = read_presentation_references(wire, presentation.get());
    for (DWORD i = 0; SUCCEEDED(hr) && i < count; ++i)
        hr = selected[i] ? presentation->SelectStream(i) : presentation->DeselectStream(i);
    if (SUCCEEDED(hr)) {
        *output = presentation.get();
        (*output)->AddRef();
    }
    return hr;
}

}

extern "C" HRESULT WINAPI MFSerializePresentationDescriptor(IMFPresentationDescriptor *presentation, DWORD *size, BYTE **output) {
    if (!size || !output) return E_POINTER;
    *size = 0;
    *output = nullptr;
    Ref<IStream> stream;
    HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, stream.put());
    if (FAILED(hr)) return hr;
    const MediaWire wire{stream.get()};
    PresentationReferences references;
    hr = wire.write(static_cast<DWORD>(presentation != nullptr));
    if (SUCCEEDED(hr) && presentation) {
        DWORD count = 0;
        hr = presentation->GetStreamDescriptorCount(&count);
        if (SUCCEEDED(hr)) hr = wire.write(DWORD{0});
        if (SUCCEEDED(hr)) hr = wire.write(count);
        for (DWORD i = 0; SUCCEEDED(hr) && i < count; ++i) {
            BOOL selected = FALSE;
            Ref<IMFStreamDescriptor> descriptor;
            hr = presentation->GetStreamDescriptorByIndex(i, &selected, descriptor.put());
            if (SUCCEEDED(hr) && !descriptor) hr = E_UNEXPECTED;
            if (SUCCEEDED(hr)) hr = wire.write(selected);
            if (SUCCEEDED(hr)) hr = write_presentation_stream(wire, descriptor.get());
        }
        Ref<IMFAttributes> attributes;
        if (SUCCEEDED(hr)) hr = snapshot_attributes(presentation, attributes);
        if (SUCCEEDED(hr)) hr = MFSerializeAttributesToStream(attributes.get(), 0, wire.stream);
        if (SUCCEEDED(hr)) hr = references.write(wire, attributes.get());
    }
    if (SUCCEEDED(hr)) hr = publish_wire(wire, size, output);
    if (SUCCEEDED(hr)) references.publish();
    return hr;
}

extern "C" HRESULT WINAPI MFDeserializePresentationDescriptor(DWORD size, BYTE *input, IMFPresentationDescriptor **output) {
    if (!output) return E_POINTER;
    *output = nullptr;
    if (!input) return E_POINTER;
    Ref<IStream> stream;
    HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, stream.put());
    if (FAILED(hr)) return hr;
    hr = input_wire(stream.get(), input, size);
    return FAILED(hr) ? hr : read_presentation(MediaWire{stream.get()}, output);
}

#include "guest_mf_event_wire.inc"
