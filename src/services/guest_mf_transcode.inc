// 轉碼：MFCreateTranscodeSinkActivate 與 MFCreateTranscodeTopology。轉碼接收端依設定檔的容器種類沿用本 DLL 既有的接收端
// （MP4／FMP4／3GP 容器、ASF、MP3、ADTS、AC3）；拓撲為「來源串流 → 編碼器 MFT（guest_mf_encoder.inc）→ 轉碼接收端」，
// 解碼器與格式轉換由拓撲載入器補上。限制：沒有 WAVE、AVI、FLAC、AMR、MPEG2 容器；一律重新編碼，不做直接複製。

// mingw 的 mfidl.h 只有前置宣告，依 Windows SDK 的 vtable 順序補上。
MIDL_INTERFACE("4adfdba3-7ab0-4953-a62b-461e7ff3da1e")
IMFTranscodeProfile : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetAudioAttributes(IMFAttributes *attributes) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAudioAttributes(IMFAttributes **attributes) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetVideoAttributes(IMFAttributes *attributes) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVideoAttributes(IMFAttributes **attributes) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetContainerAttributes(IMFAttributes *attributes) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetContainerAttributes(IMFAttributes **attributes) = 0;
};
__CRT_UUID_DECL(IMFTranscodeProfile, 0x4adfdba3, 0x7ab0, 0x4953, 0xa6, 0x2b, 0x46, 0x1e, 0x7f, 0xf3, 0xda, 0x1e)

typedef struct MF_TRANSCODE_SINK_INFO {
    DWORD dwVideoStreamID;
    IMFMediaType *pVideoMediaType;
    DWORD dwAudioStreamID;
    IMFMediaType *pAudioMediaType;
} MF_TRANSCODE_SINK_INFO;

MIDL_INTERFACE("8cffcd2e-5a03-4a3a-aff7-edcd107c620e")
IMFTranscodeSinkInfoProvider : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetOutputFile(LPCWSTR file) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOutputByteStream(IMFActivate *activation) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProfile(IMFTranscodeProfile *profile) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSinkInfo(MF_TRANSCODE_SINK_INFO *info) = 0;
};
__CRT_UUID_DECL(IMFTranscodeSinkInfoProvider, 0x8cffcd2e, 0x5a03, 0x4a3a, 0xaf, 0xf7, 0xed, 0xcd, 0x10, 0x7c, 0x62, 0x0e)

namespace {
// IMFAttributes 委派給內部屬性儲存區（客體實作的 IMFActivate 共用）。
template<class Base> class AttributesForward : public Base {
protected:
    Ref<IMFAttributes> attributes_;
public:
    HRESULT STDMETHODCALLTYPE GetItem(REFGUID key, PROPVARIANT *value) override { return attributes_->GetItem(key, value); }
    HRESULT STDMETHODCALLTYPE GetItemType(REFGUID key, MF_ATTRIBUTE_TYPE *type) override { return attributes_->GetItemType(key, type); }
    HRESULT STDMETHODCALLTYPE CompareItem(REFGUID key, REFPROPVARIANT value, BOOL *result) override { return attributes_->CompareItem(key, value, result); }
    HRESULT STDMETHODCALLTYPE Compare(IMFAttributes *other, MF_ATTRIBUTES_MATCH_TYPE type, BOOL *result) override { return attributes_->Compare(other, type, result); }
    HRESULT STDMETHODCALLTYPE GetUINT32(REFGUID key, UINT32 *value) override { return attributes_->GetUINT32(key, value); }
    HRESULT STDMETHODCALLTYPE GetUINT64(REFGUID key, UINT64 *value) override { return attributes_->GetUINT64(key, value); }
    HRESULT STDMETHODCALLTYPE GetDouble(REFGUID key, double *value) override { return attributes_->GetDouble(key, value); }
    HRESULT STDMETHODCALLTYPE GetGUID(REFGUID key, GUID *value) override { return attributes_->GetGUID(key, value); }
    HRESULT STDMETHODCALLTYPE GetStringLength(REFGUID key, UINT32 *length) override { return attributes_->GetStringLength(key, length); }
    HRESULT STDMETHODCALLTYPE GetString(REFGUID key, LPWSTR value, UINT32 size, UINT32 *length) override { return attributes_->GetString(key, value, size, length); }
    HRESULT STDMETHODCALLTYPE GetAllocatedString(REFGUID key, LPWSTR *value, UINT32 *length) override { return attributes_->GetAllocatedString(key, value, length); }
    HRESULT STDMETHODCALLTYPE GetBlobSize(REFGUID key, UINT32 *size) override { return attributes_->GetBlobSize(key, size); }
    HRESULT STDMETHODCALLTYPE GetBlob(REFGUID key, UINT8 *buffer, UINT32 size, UINT32 *written) override { return attributes_->GetBlob(key, buffer, size, written); }
    HRESULT STDMETHODCALLTYPE GetAllocatedBlob(REFGUID key, UINT8 **buffer, UINT32 *size) override { return attributes_->GetAllocatedBlob(key, buffer, size); }
    HRESULT STDMETHODCALLTYPE GetUnknown(REFGUID key, REFIID iid, LPVOID *out) override { return attributes_->GetUnknown(key, iid, out); }
    HRESULT STDMETHODCALLTYPE SetItem(REFGUID key, REFPROPVARIANT value) override { return attributes_->SetItem(key, value); }
    HRESULT STDMETHODCALLTYPE DeleteItem(REFGUID key) override { return attributes_->DeleteItem(key); }
    HRESULT STDMETHODCALLTYPE DeleteAllItems() override { return attributes_->DeleteAllItems(); }
    HRESULT STDMETHODCALLTYPE SetUINT32(REFGUID key, UINT32 value) override { return attributes_->SetUINT32(key, value); }
    HRESULT STDMETHODCALLTYPE SetUINT64(REFGUID key, UINT64 value) override { return attributes_->SetUINT64(key, value); }
    HRESULT STDMETHODCALLTYPE SetDouble(REFGUID key, double value) override { return attributes_->SetDouble(key, value); }
    HRESULT STDMETHODCALLTYPE SetGUID(REFGUID key, REFGUID value) override { return attributes_->SetGUID(key, value); }
    HRESULT STDMETHODCALLTYPE SetString(REFGUID key, LPCWSTR value) override { return attributes_->SetString(key, value); }
    HRESULT STDMETHODCALLTYPE SetBlob(REFGUID key, const UINT8 *buffer, UINT32 size) override { return attributes_->SetBlob(key, buffer, size); }
    HRESULT STDMETHODCALLTYPE SetUnknown(REFGUID key, IUnknown *value) override { return attributes_->SetUnknown(key, value); }
    HRESULT STDMETHODCALLTYPE LockStore() override { return attributes_->LockStore(); }
    HRESULT STDMETHODCALLTYPE UnlockStore() override { return attributes_->UnlockStore(); }
    HRESULT STDMETHODCALLTYPE GetCount(UINT32 *count) override { return attributes_->GetCount(count); }
    HRESULT STDMETHODCALLTYPE GetItemByIndex(UINT32 index, GUID *key, PROPVARIANT *value) override { return attributes_->GetItemByIndex(index, key, value); }
    HRESULT STDMETHODCALLTYPE CopyAllItems(IMFAttributes *destination) override { return attributes_->CopyAllItems(destination); }
};

constexpr DWORD no_stream = 0xffffffffU;

// 設定檔的串流屬性通常沒有主要型別：依串流種類補上（視訊另補逐行掃描）。
HRESULT media_type_from(IMFAttributes *attributes, bool video, IMFMediaType **out) {
    *out = nullptr;
    Ref<IMFMediaType> type;
    HRESULT hr = MFCreateMediaType(type.put());
    if (SUCCEEDED(hr)) hr = attributes->CopyAllItems(type.get());
    GUID major{};
    if (SUCCEEDED(hr) && FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major))) hr = type->SetGUID(MF_MT_MAJOR_TYPE, video ? MFMediaType_Video : MFMediaType_Audio);
    UINT32 interlace = 0;
    if (SUCCEEDED(hr) && video && FAILED(type->GetUINT32(MF_MT_INTERLACE_MODE, &interlace))) hr = type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) {
        *out = type.get();
        type.get()->AddRef();
    }
    return hr;
}

class TranscodeSinkActivate final : public AttributesForward<IMFActivate>, public IMFTranscodeSinkInfoProvider {
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IMFTranscodeProfile> profile_;
    Ref<IMFActivate> creator_;
    LPWSTR file_{};
    Ref<IMFMediaSink> sink_;

    // 設定檔的容器種類、音訊與視訊型別；缺少的串流型別為 NULL。
    HRESULT read_profile(GUID& container, IMFMediaType **video, IMFMediaType **audio) const {
        *video = *audio = nullptr;
        if (!profile_) return MF_E_NOT_INITIALIZED;
        Ref<IMFAttributes> attributes;
        HRESULT hr = profile_->GetContainerAttributes(attributes.put());
        if (FAILED(hr) || !attributes || FAILED(attributes->GetGUID(MF_TRANSCODE_CONTAINERTYPE, &container))) return MF_E_TRANSCODE_NO_CONTAINERTYPE;
        Ref<IMFAttributes> stream;
        if (SUCCEEDED(profile_->GetVideoAttributes(stream.put())) && stream) {
            hr = media_type_from(stream.get(), true, video);
            if (FAILED(hr)) return hr;
        }
        stream.reset();
        if (SUCCEEDED(profile_->GetAudioAttributes(stream.put())) && stream) {
            hr = media_type_from(stream.get(), false, audio);
            if (FAILED(hr)) {
                if (*video) (*video)->Release();
                *video = nullptr;
                return hr;
            }
        }
        if (!*video && !*audio) return MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS;
        return S_OK;
    }
    static bool fixed_container(REFGUID container) {
        return container == MFTranscodeContainerType_MPEG4 || container == MFTranscodeContainerType_FMPEG4 || container == MFTranscodeContainerType_3GP;
    }
    // 串流識別碼：MP4 類容器與 ASF 依視訊、音訊排序（1、2），只有一種時為 1；單一音訊容器為 1。
    static void stream_ids(REFGUID container, bool video, bool audio, DWORD& video_id, DWORD& audio_id) {
        video_id = audio_id = no_stream;
        if (fixed_container(container) || container == MFTranscodeContainerType_ASF) {
            if (video) video_id = 1;
            if (audio) audio_id = video ? 2 : 1;
        } else if (audio) audio_id = 1;
    }
    HRESULT create_sink(IMFMediaSink **out) {
        GUID container{};
        Ref<IMFMediaType> video, audio;
        HRESULT hr = read_profile(container, video.put(), audio.put());
        if (FAILED(hr)) return hr;
        const bool supported = fixed_container(container) || container == MFTranscodeContainerType_ASF ||
            container == MFTranscodeContainerType_MP3 || container == MFTranscodeContainerType_ADTS || container == MFTranscodeContainerType_AC3;
        if (!supported) return MF_E_TRANSCODE_NO_CONTAINERTYPE;
        if (!fixed_container(container) && container != MFTranscodeContainerType_ASF && (video || !audio))
            return MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS;  // 單一音訊容器
        Ref<IMFByteStream> output;
        if (creator_) hr = creator_->ActivateObject(__uuidof(IMFByteStream), reinterpret_cast<void **>(output.put()));
        else if (file_) hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, file_, output.put());
        else hr = MF_E_NOT_INITIALIZED;
        if (FAILED(hr)) return hr;
        if (container == MFTranscodeContainerType_MPEG4) return ::create_sink(Codec::Container, output.get(), video.get(), audio.get(), MF_MUX_MP4, out);
        if (container == MFTranscodeContainerType_FMPEG4) return ::create_sink(Codec::Container, output.get(), video.get(), audio.get(), MF_MUX_FRAGMENTED, out);
        if (container == MFTranscodeContainerType_3GP) return ::create_sink(Codec::Container, output.get(), video.get(), audio.get(), MF_MUX_3GP, out);
        if (container == MFTranscodeContainerType_MP3) return ::create_sink(Codec::Mp3, output.get(), nullptr, nullptr, 0, out);
        if (container == MFTranscodeContainerType_ADTS) return ::create_sink(Codec::Aac, output.get(), audio.get(), nullptr, 0, out);
        if (container == MFTranscodeContainerType_AC3) return ::create_sink(Codec::Ac3, output.get(), audio.get(), nullptr, 0, out);
        // ASF：依串流型別建立設定檔（視訊 1、音訊 2）與內容資訊。
        Ref<IMFASFProfile> profile;
        Ref<IMFASFContentInfo> info;
        hr = MFCreateASFProfile(profile.put());
        DWORD video_id = 0, audio_id = 0;
        stream_ids(container, bool(video), bool(audio), video_id, audio_id);
        const struct { IMFMediaType *type; DWORD number; } streams[]{{video.get(), video_id}, {audio.get(), audio_id}};
        for (const auto& stream : streams) {
            if (!stream.type || FAILED(hr)) continue;
            Ref<IMFASFStreamConfig> config;
            hr = profile->CreateStream(stream.type, config.put());
            if (SUCCEEDED(hr)) hr = config->SetStreamNumber(static_cast<WORD>(stream.number));
            if (SUCCEEDED(hr)) hr = profile->SetStream(config.get());
        }
        if (SUCCEEDED(hr)) hr = MFCreateASFContentInfo(info.put());
        if (SUCCEEDED(hr)) hr = info->SetProfile(profile.get());
        return SUCCEEDED(hr) ? create_asf_sink(output.get(), info.get(), false, out) : hr;
    }

public:
    TranscodeSinkActivate() { InitializeCriticalSection(&lock_); }
    ~TranscodeSinkActivate() {
        CoTaskMemFree(file_);
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize() { return MFCreateAttributes(attributes_.put(), 2); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFAttributes) || iid == __uuidof(IMFActivate)) *out = static_cast<IMFActivate *>(this);
        else if (iid == __uuidof(IMFTranscodeSinkInfoProvider)) *out = static_cast<IMFTranscodeSinkInfoProvider *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE ActivateObject(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (!sink_) {
            const HRESULT hr = create_sink(sink_.put());
            if (FAILED(hr)) {
                sink_.reset();
                return hr;
            }
        }
        return sink_->QueryInterface(iid, out);
    }
    HRESULT STDMETHODCALLTYPE ShutdownObject() override {
        Ref<IMFMediaSink> sink;
        {
            Lock lock(lock_);
            sink.reset(sink_.get());
            sink_.reset();
        }
        if (sink) sink->Shutdown();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DetachObject() override {
        Lock lock(lock_);
        sink_.reset();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputFile(LPCWSTR file) override {
        if (!file || !*file) return E_INVALIDARG;
        const size_t length = lstrlenW(file);
        auto *copy = static_cast<LPWSTR>(CoTaskMemAlloc((length + 1) * sizeof(WCHAR)));
        if (!copy) return E_OUTOFMEMORY;
        CopyMemory(copy, file, (length + 1) * sizeof(WCHAR));
        Lock lock(lock_);
        CoTaskMemFree(file_);
        file_ = copy;
        creator_.reset();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputByteStream(IMFActivate *activation) override {
        if (!activation) return E_INVALIDARG;
        Lock lock(lock_);
        creator_.reset(activation);
        CoTaskMemFree(file_);
        file_ = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetProfile(IMFTranscodeProfile *profile) override {
        if (!profile) return E_INVALIDARG;
        Lock lock(lock_);
        profile_.reset(profile);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSinkInfo(MF_TRANSCODE_SINK_INFO *info) override {
        if (!info) return E_POINTER;
        ZeroMemory(info, sizeof(*info));
        Lock lock(lock_);
        GUID container{};
        HRESULT hr = read_profile(container, &info->pVideoMediaType, &info->pAudioMediaType);
        if (FAILED(hr)) return hr;
        stream_ids(container, info->pVideoMediaType != nullptr, info->pAudioMediaType != nullptr, info->dwVideoStreamID, info->dwAudioStreamID);
        return S_OK;
    }
};

HRESULT create_transcode_sink(TranscodeSinkActivate **out) {
    *out = nullptr;
    auto *activate = make<TranscodeSinkActivate>();
    if (!activate) return E_OUTOFMEMORY;
    const HRESULT hr = activate->initialize();
    if (SUCCEEDED(hr)) *out = activate;
    else activate->Release();
    return hr;
}

// 依來源串流目前的型別補上設定檔缺少的基本屬性（MF_TRANSCODE_ADJUST_PROFILE 預設行為）。
HRESULT adjusted_attributes(IMFAttributes *requested, IMFMediaType *source, bool video, IMFAttributes **out) {
    *out = nullptr;
    Ref<IMFAttributes> adjusted;
    HRESULT hr = MFCreateAttributes(adjusted.put(), 8);
    if (SUCCEEDED(hr)) hr = requested->CopyAllItems(adjusted.get());
    static const GUID *const audio_keys[]{&MF_MT_AUDIO_SAMPLES_PER_SECOND, &MF_MT_AUDIO_NUM_CHANNELS};
    static const GUID *const video_keys[]{&MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE, &MF_MT_PIXEL_ASPECT_RATIO};
    const auto keys = video ? video_keys : audio_keys;
    const unsigned count = video ? 3U : 2U;
    for (unsigned n = 0; SUCCEEDED(hr) && source && n < count; ++n) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (FAILED(adjusted->GetItem(*keys[n], nullptr)) && SUCCEEDED(source->GetItem(*keys[n], &value))) hr = adjusted->SetItem(*keys[n], value);
        PropVariantClear(&value);
    }
    if (SUCCEEDED(hr) && video && FAILED(adjusted->GetItem(MF_MT_INTERLACE_MODE, nullptr)))
        hr = adjusted->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) {
        GUID major{};
        if (FAILED(adjusted->GetGUID(MF_MT_MAJOR_TYPE, &major))) hr = adjusted->SetGUID(MF_MT_MAJOR_TYPE, video ? MFMediaType_Video : MFMediaType_Audio);
    }
    if (SUCCEEDED(hr)) {
        *out = adjusted.get();
        adjusted.get()->AddRef();
    }
    return hr;
}
}  // namespace

extern "C" HRESULT WINAPI MFCreateTranscodeSinkActivate(IMFActivate **out) {
    if (!out) return E_POINTER;
    TranscodeSinkActivate *activate = nullptr;
    const HRESULT hr = create_transcode_sink(&activate);
    *out = activate ? static_cast<IMFActivate *>(activate) : nullptr;
    return hr;
}

extern "C" HRESULT WINAPI MFCreateTranscodeTopology(IMFMediaSource *source, LPCWSTR file, IMFTranscodeProfile *profile, IMFTopology **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!source || !file || !profile) return E_INVALIDARG;
    Ref<IMFAttributes> container, audio_request, video_request;
    if (FAILED(profile->GetContainerAttributes(container.put())) || !container) return MF_E_TRANSCODE_NO_CONTAINERTYPE;
    GUID container_type{};
    if (FAILED(container->GetGUID(MF_TRANSCODE_CONTAINERTYPE, &container_type))) return MF_E_TRANSCODE_NO_CONTAINERTYPE;
    if (FAILED(profile->GetAudioAttributes(audio_request.put()))) audio_request.reset();
    if (FAILED(profile->GetVideoAttributes(video_request.put()))) video_request.reset();
    if (!audio_request && !video_request) return MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS;

    Ref<IMFPresentationDescriptor> presentation;
    HRESULT hr = source->CreatePresentationDescriptor(presentation.put());
    DWORD count = 0;
    if (SUCCEEDED(hr)) hr = presentation->GetStreamDescriptorCount(&count);
    if (FAILED(hr)) return hr;
    // 每種媒體取第一條串流，其餘取消選取；設定檔要求的媒體來源沒有時失敗。
    DWORD chosen[2]{no_stream, no_stream};  // 0 視訊、1 音訊
    Ref<IMFMediaType> native[2];
    for (DWORD index = 0; index < count && SUCCEEDED(hr); ++index) {
        BOOL selected = FALSE;
        Ref<IMFStreamDescriptor> descriptor;
        Ref<IMFMediaTypeHandler> handler;
        GUID major{};
        hr = presentation->GetStreamDescriptorByIndex(index, &selected, descriptor.put());
        if (SUCCEEDED(hr)) hr = descriptor->GetMediaTypeHandler(handler.put());
        if (SUCCEEDED(hr)) hr = handler->GetMajorType(&major);
        if (FAILED(hr)) break;
        const int slot = major == MFMediaType_Video && video_request ? 0 : major == MFMediaType_Audio && audio_request ? 1 : -1;
        if (slot >= 0 && chosen[slot] == no_stream) {
            chosen[slot] = index;
            if (FAILED(handler->GetCurrentMediaType(native[slot].put()))) native[slot].reset();
            hr = presentation->SelectStream(index);
        } else hr = presentation->DeselectStream(index);
    }
    if (FAILED(hr)) return hr;
    if ((video_request && chosen[0] == no_stream) || (audio_request && chosen[1] == no_stream)) return MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS;

    // 轉碼接收端使用補齊屬性後的設定檔，與拓撲中編碼器的輸出型別一致。
    Ref<IMFTranscodeProfile> adjusted;
    Ref<IMFAttributes> adjusted_streams[2];
    hr = MFCreateTranscodeProfile(adjusted.put());
    if (SUCCEEDED(hr)) hr = adjusted->SetContainerAttributes(container.get());
    if (SUCCEEDED(hr) && video_request) hr = adjusted_attributes(video_request.get(), native[0].get(), true, adjusted_streams[0].put());
    if (SUCCEEDED(hr) && video_request) hr = adjusted->SetVideoAttributes(adjusted_streams[0].get());
    if (SUCCEEDED(hr) && audio_request) hr = adjusted_attributes(audio_request.get(), native[1].get(), false, adjusted_streams[1].put());
    if (SUCCEEDED(hr) && audio_request) hr = adjusted->SetAudioAttributes(adjusted_streams[1].get());

    TranscodeSinkActivate *raw = nullptr;
    if (SUCCEEDED(hr)) hr = create_transcode_sink(&raw);
    Ref<IMFActivate> sink;
    sink.reset(raw);
    if (raw) raw->Release();
    MF_TRANSCODE_SINK_INFO info{};
    if (SUCCEEDED(hr)) hr = raw->SetOutputFile(file);
    if (SUCCEEDED(hr)) hr = raw->SetProfile(adjusted.get());
    if (SUCCEEDED(hr)) hr = raw->GetSinkInfo(&info);
    Ref<IMFMediaType> outputs[2];
    outputs[0].reset(info.pVideoMediaType);
    outputs[1].reset(info.pAudioMediaType);
    if (info.pVideoMediaType) info.pVideoMediaType->Release();
    if (info.pAudioMediaType) info.pAudioMediaType->Release();

    Ref<IMFTopology> topology;
    if (SUCCEEDED(hr)) hr = MFCreateTopology(topology.put());
    const DWORD ids[2]{info.dwVideoStreamID, info.dwAudioStreamID};
    for (int slot = 0; slot < 2 && SUCCEEDED(hr); ++slot) {
        if (chosen[slot] == no_stream) continue;
        BOOL selected = FALSE;
        Ref<IMFStreamDescriptor> descriptor;
        Ref<IMFTopologyNode> source_node, encoder_node, output_node;
        Ref<IMFTransform> encoder;
        GUID subtype{};
        hr = presentation->GetStreamDescriptorByIndex(chosen[slot], &selected, descriptor.put());
        if (SUCCEEDED(hr) && FAILED(outputs[slot]->GetGUID(MF_MT_SUBTYPE, &subtype))) hr = MF_E_TRANSCODE_INVALID_PROFILE;
        if (SUCCEEDED(hr)) {
            const auto *family = encoder_family_for_output(subtype);
            hr = family ? create_encoder(family->clsid, outputs[slot].get(), encoder.put()) : MF_E_TRANSCODE_NO_MATCHING_ENCODER;
        }
        if (SUCCEEDED(hr)) hr = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, source_node.put());
        if (SUCCEEDED(hr)) hr = source_node->SetUnknown(MF_TOPONODE_SOURCE, source);
        if (SUCCEEDED(hr)) hr = source_node->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, presentation.get());
        if (SUCCEEDED(hr)) hr = source_node->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, descriptor.get());
        if (SUCCEEDED(hr)) hr = MFCreateTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE, encoder_node.put());
        if (SUCCEEDED(hr)) hr = encoder_node->SetObject(encoder.get());
        if (SUCCEEDED(hr)) hr = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, output_node.put());
        if (SUCCEEDED(hr)) hr = output_node->SetObject(sink.get());
        if (SUCCEEDED(hr)) hr = output_node->SetUINT32(MF_TOPONODE_STREAMID, ids[slot]);
        if (SUCCEEDED(hr)) hr = output_node->SetUINT32(MF_TOPONODE_NOSHUTDOWN_ON_REMOVE, FALSE);
        if (SUCCEEDED(hr)) hr = topology->AddNode(source_node.get());
        if (SUCCEEDED(hr)) hr = topology->AddNode(encoder_node.get());
        if (SUCCEEDED(hr)) hr = topology->AddNode(output_node.get());
        if (SUCCEEDED(hr)) hr = source_node->ConnectOutput(0, encoder_node.get(), 0);
        if (SUCCEEDED(hr)) hr = encoder_node->ConnectOutput(0, output_node.get(), 0);
    }
    if (FAILED(hr)) return hr;
    *out = topology.get();
    topology.get()->AddRef();
    return S_OK;
}
