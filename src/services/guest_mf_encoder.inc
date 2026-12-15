// 編碼器 MFT（同步 IMFTransform）：AAC、WMA、WMV（WMV8／WMV7）與 H.264，編碼由宿主服務完成（mf_media_encoder_exports.inc：
// AudioToolbox、內建 FFmpeg、VideoToolbox 硬體編碼器）。MFTEnumEx 的編碼器、MFCreateWMAEncoderActivate／MFCreateWMVEncoderActivate
// 與轉碼拓撲都經由 CreateEncoderFromActivate／create_encoder 建立同一個類別。輸入與輸出型別可依任一順序設定，兩者都設定後才建立
// 宿主編碼後端；輸出樣本由 MFT 配置（MFT_OUTPUT_STREAM_PROVIDES_SAMPLES）。
extern "C" HRESULT WINAPI EncoderOutputType(const GUID *, DWORD, IMFMediaType **);
extern "C" HRESULT WINAPI EncoderInputType(IMFMediaType *, DWORD, IMFMediaType **);
extern "C" HRESULT WINAPI CreateMediaEncoder(IMFMediaType *, IMFMediaType *, IUnknown **, IMFMediaType **);
extern "C" HRESULT WINAPI EncodeMediaSample(IUnknown *, IMFSample *);
extern "C" HRESULT WINAPI TakeEncodedSample(IUnknown *, IMFSample **, IMFMediaType *);
extern "C" HRESULT WINAPI FlushMediaEncoder(IUnknown *);

namespace {
constexpr GUID encoder_clsid_aac{0x93af0c51, 0x2275, 0x45d2, {0xa3, 0x5b, 0xf2, 0xba, 0x21, 0xca, 0xed, 0x00}};
constexpr GUID encoder_clsid_wma{0x70f598e9, 0xf4ab, 0x495a, {0x99, 0xe2, 0xa7, 0xc4, 0xd3, 0xd8, 0x9a, 0xbf}};
constexpr GUID encoder_clsid_wmv{0x7e320092, 0x596a, 0x41b2, {0xbb, 0xeb, 0x17, 0x5d, 0x10, 0x50, 0x4e, 0xb6}};
constexpr GUID encoder_clsid_h264{0x6ca50344, 0x051a, 0x4ded, {0x97, 0x79, 0xa4, 0x33, 0x05, 0x16, 0x5e, 0x35}};
constexpr GUID encoder_output_key{0x6c1a6f0e, 0x3b0e, 0x4c38, {0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x05}};
constexpr GUID subtype_wma8{0x00000161, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID subtype_wmv1{0x31564d57, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID subtype_wmv2{0x32564d57, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID subtype_aac{0x00001610, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID subtype_h264{0x34363248, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

// 編碼器種類：可輸出的子型別（WMV 先列 WMV8）。
struct EncoderFamily {
    GUID clsid;
    bool video;
    GUID outputs[2];
    unsigned count;
};
constexpr EncoderFamily encoder_families[]{
    {encoder_clsid_aac, false, {subtype_aac, subtype_aac}, 1},
    {encoder_clsid_wma, false, {subtype_wma8, subtype_wma8}, 1},
    {encoder_clsid_wmv, true, {subtype_wmv2, subtype_wmv1}, 2},
    {encoder_clsid_h264, true, {subtype_h264, subtype_h264}, 1},
};
const EncoderFamily *encoder_family(REFGUID clsid) {
    for (const auto& family : encoder_families)
        if (family.clsid == clsid) return &family;
    return nullptr;
}
const EncoderFamily *encoder_family_for_output(REFGUID subtype) {
    for (const auto& family : encoder_families)
        for (unsigned n = 0; n < family.count; ++n)
            if (family.outputs[n] == subtype) return &family;
    return nullptr;
}

class Encoder final : public IMFTransform {
    Lifetime life_;
    CRITICAL_SECTION lock_;
    const EncoderFamily *family_;  // 指向靜態 encoder_families（make 以值傳遞參數，不能存參考）
    Ref<IMFAttributes> attributes_;
    Ref<IMFMediaType> input_, output_;
    Ref<IUnknown> backend_;
    bool pending_{};

    static HRESULT stream(DWORD id) { return id ? MF_E_INVALIDSTREAMNUMBER : S_OK; }
    // 兩個型別都設定後建立宿主編碼後端。
    HRESULT rebuild() {
        backend_.reset();
        pending_ = false;
        if (!input_ || !output_) return S_OK;
        return CreateMediaEncoder(output_.get(), input_.get(), backend_.put(), nullptr);
    }
    bool accepts_input(IMFMediaType *type) const {
        GUID major{}, subtype{};
        if (FAILED(type->GetMajorType(&major)) || FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype))) return false;
        if (family_->video) return major == MFMediaType_Video && (subtype == MFVideoFormat_NV12 || subtype == MFVideoFormat_IYUV || subtype == MFVideoFormat_I420);
        return major == MFMediaType_Audio && (subtype == MFAudioFormat_PCM || subtype == MFAudioFormat_Float);
    }
    bool produces(IMFMediaType *type) const {
        GUID subtype{};
        if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype))) return false;
        for (unsigned n = 0; n < family_->count; ++n)
            if (family_->outputs[n] == subtype) return true;
        return false;
    }
    // 呼叫端自備輸出樣本時，把封包複製到它的第一個緩衝區。
    static HRESULT copy_into(IMFSample *source, IMFSample *target) {
        Ref<IMFMediaBuffer> from, to;
        HRESULT hr = source->ConvertToContiguousBuffer(from.put());
        if (SUCCEEDED(hr)) hr = target->ConvertToContiguousBuffer(to.put());
        BYTE *src = nullptr, *dst = nullptr;
        DWORD length = 0, capacity = 0;
        if (SUCCEEDED(hr)) hr = from->Lock(&src, nullptr, &length);
        if (FAILED(hr)) return hr;
        hr = to->Lock(&dst, &capacity, nullptr);
        if (SUCCEEDED(hr)) {
            if (capacity < length) hr = MF_E_BUFFERTOOSMALL;
            else CopyMemory(dst, src, length);
            to->Unlock();
        }
        from->Unlock();
        if (SUCCEEDED(hr)) hr = to->SetCurrentLength(length);
        LONGLONG value = 0;
        if (SUCCEEDED(hr) && SUCCEEDED(source->GetSampleTime(&value))) hr = target->SetSampleTime(value);
        if (SUCCEEDED(hr) && SUCCEEDED(source->GetSampleDuration(&value))) hr = target->SetSampleDuration(value);
        UINT32 clean = 0;
        if (SUCCEEDED(hr) && SUCCEEDED(source->GetUINT32(MFSampleExtension_CleanPoint, &clean))) hr = target->SetUINT32(MFSampleExtension_CleanPoint, clean);
        return hr;
    }

public:
    explicit Encoder(const EncoderFamily *family) : family_(family) { InitializeCriticalSection(&lock_); }
    ~Encoder() { DeleteCriticalSection(&lock_); }
    HRESULT initialize() { return MFCreateAttributes(attributes_.put(), 2); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFTransform)) return E_NOINTERFACE;
        *out = static_cast<IMFTransform *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD *input_min, DWORD *input_max, DWORD *output_min, DWORD *output_max) override {
        if (!input_min || !input_max || !output_min || !output_max) return E_POINTER;
        *input_min = *input_max = *output_min = *output_max = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD *inputs, DWORD *outputs) override {
        if (!inputs || !outputs) return E_POINTER;
        *inputs = *outputs = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD, DWORD *, DWORD, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO *info) override {
        if (!info) return E_POINTER;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if (!input_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        ZeroMemory(info, sizeof(*info));
        info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES;
        if (family_->video) {
            UINT32 width = 0, height = 0;
            MFGetAttributeSize(input_.get(), MF_MT_FRAME_SIZE, &width, &height);
            info->dwFlags |= MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER | MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE;
            info->cbSize = width * height * 3 / 2;
        } else {
            UINT32 align = 0;
            input_->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &align);
            info->cbSize = align;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO *info) override {
        if (!info) return E_POINTER;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if (!output_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        ZeroMemory(info, sizeof(*info));
        info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes **out) override {
        if (!out) return E_POINTER;
        *out = attributes_.get();
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD, IMFAttributes **) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD, IMFAttributes **) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD id, DWORD index, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        // 輸入格式取決於輸出型別（取樣率、聲道、畫面大小）。
        if (!output_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        return EncoderInputType(output_.get(), index, out);
    }
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        // 音訊種類只有一個子型別，列出完整型別清單；視訊每個子型別一個部分型別。
        if (!family_->video) return EncoderOutputType(&family_->outputs[0], index, out);
        if (index >= family_->count) return MF_E_NO_MORE_TYPES;
        return EncoderOutputType(&family_->outputs[index], 0, out);
    }
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD id, IMFMediaType *type, DWORD flags) override {
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        if (flags & ~DWORD{MFT_SET_TYPE_TEST_ONLY}) return E_INVALIDARG;
        const bool test = (flags & MFT_SET_TYPE_TEST_ONLY) != 0;
        Lock lock(lock_);
        if (pending_) return MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
        if (!type) {
            if (test) return S_OK;
            input_.reset();
            return rebuild();
        }
        if (!accepts_input(type)) return MF_E_INVALIDMEDIATYPE;
        if (output_) {
            // 已有輸出型別：由宿主確認組合（取樣率、聲道、畫面大小須一致）。
            Ref<IUnknown> probe;
            const HRESULT hr = CreateMediaEncoder(output_.get(), type, probe.put(), nullptr);
            if (FAILED(hr) || test) return hr;
            input_.reset(type);
            backend_.reset(probe.get());
            pending_ = false;
            return S_OK;
        }
        if (test) return S_OK;
        input_.reset(type);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD id, IMFMediaType *type, DWORD flags) override {
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        if (flags & ~DWORD{MFT_SET_TYPE_TEST_ONLY}) return E_INVALIDARG;
        const bool test = (flags & MFT_SET_TYPE_TEST_ONLY) != 0;
        Lock lock(lock_);
        if (pending_) return MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
        if (!type) {
            if (test) return S_OK;
            output_.reset();
            return rebuild();
        }
        if (!produces(type)) return MF_E_INVALIDMEDIATYPE;
        Ref<IMFMediaType> completed;
        Ref<IUnknown> probe;
        // 先驗證並補齊輸出；已有輸入時再確認組合（取樣率、聲道、畫面大小須一致）並建立後端。
        HRESULT hr = CreateMediaEncoder(type, nullptr, nullptr, completed.put());
        if (SUCCEEDED(hr) && input_) hr = CreateMediaEncoder(completed.get(), input_.get(), probe.put(), nullptr);
        if (FAILED(hr) || test) return hr;
        output_.reset(completed.get());
        backend_.reset(probe.get());
        pending_ = false;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD id, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if (!input_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *out = input_.get();
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD id, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if (!output_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *out = output_.get();
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD id, DWORD *flags) override {
        if (!flags) return E_POINTER;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if (!backend_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *flags = pending_ ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD, IMFMediaEvent *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR) override {
        Lock lock(lock_);
        switch (message) {
        case MFT_MESSAGE_COMMAND_FLUSH:
            pending_ = false;
            return backend_ ? FlushMediaEncoder(backend_.get()) : S_OK;
        case MFT_MESSAGE_COMMAND_DRAIN: {
            if (!backend_) return MF_E_TRANSFORM_TYPE_NOT_SET;
            const HRESULT hr = EncodeMediaSample(backend_.get(), nullptr);
            if (SUCCEEDED(hr)) pending_ = true;  // 交出延遲中的封包，ProcessOutput 取完後回到可接受輸入
            return hr;
        }
        case MFT_MESSAGE_SET_D3D_MANAGER: return E_NOTIMPL;
        default: return S_OK;
        }
    }
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD id, IMFSample *sample, DWORD flags) override {
        if (!sample) return E_POINTER;
        if (flags) return E_INVALIDARG;
        if (FAILED(stream(id))) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if (!backend_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (pending_) return MF_E_NOTACCEPTING;
        const HRESULT hr = EncodeMediaSample(backend_.get(), sample);
        if (SUCCEEDED(hr)) pending_ = true;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER *buffers, DWORD *status) override {
        if (!buffers || !status) return E_POINTER;
        if (flags) return E_INVALIDARG;
        if (count != 1 || buffers[0].dwStreamID) return MF_E_INVALIDSTREAMNUMBER;
        *status = 0;
        buffers[0].dwStatus = 0;
        buffers[0].pEvents = nullptr;
        Lock lock(lock_);
        if (!backend_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        Ref<IMFSample> encoded;
        HRESULT hr = TakeEncodedSample(backend_.get(), encoded.put(), output_.get());
        if (FAILED(hr)) return hr;
        if (hr == S_FALSE) {
            pending_ = false;
            return MF_E_TRANSFORM_NEED_MORE_INPUT;
        }
        if (buffers[0].pSample) return copy_into(encoded.get(), buffers[0].pSample);
        buffers[0].pSample = encoded.get();
        encoded.get()->AddRef();
        return S_OK;
    }
};

HRESULT create_encoder(REFGUID clsid, IMFMediaType *output, IMFTransform **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    const auto *family = encoder_family(clsid);
    if (!family) return MF_E_TOPO_CODEC_NOT_FOUND;
    auto *encoder = make<Encoder>(family);
    if (!encoder) return E_OUTOFMEMORY;
    HRESULT hr = encoder->initialize();
    if (SUCCEEDED(hr) && output) hr = encoder->SetOutputType(0, output, 0);
    if (SUCCEEDED(hr)) *out = encoder;
    else encoder->Release();
    return hr;
}
}  // namespace

namespace {
LONG encoder_server_locks{};

// Windows 編碼器 CLSID 的類別工廠（mfaacenc.dll、mfh264enc.dll、wmadmoe.dll、wmvencod.dll 的 DllGetClassObject 轉送到這裡），
// 讓 CoCreateInstance 與舊式 MFTEnum／MFTGetInfo 取得的 CLSID 建立同一個 Encoder。
class EncoderFactory final : public IClassFactory {
    Lifetime life_;
    GUID clsid_;
public:
    explicit EncoderFactory(GUID clsid) : clsid_(clsid) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IClassFactory) return E_NOINTERFACE;
        *out = static_cast<IClassFactory *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        Ref<IMFTransform> encoder;
        const HRESULT hr = create_encoder(clsid_, nullptr, encoder.put());
        return FAILED(hr) ? hr : encoder->QueryInterface(iid, out);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&encoder_server_locks);
        else InterlockedDecrement(&encoder_server_locks);
        return S_OK;
    }
};
}  // namespace

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!encoder_family(clsid)) return CLASS_E_CLASSNOTAVAILABLE;
    auto *factory = make<EncoderFactory>(clsid);
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(iid, out);
    factory->Release();
    return hr;
}

extern "C" HRESULT WINAPI DllCanUnloadNow() {
    return InterlockedCompareExchange(&live_objects, 0, 0) || InterlockedCompareExchange(&encoder_server_locks, 0, 0) ? S_FALSE : S_OK;
}

// MFTEnumEx 與 MFCreateWMAEncoderActivate／MFCreateWMVEncoderActivate 的 ActivateObject：種類取自 MFT_TRANSFORM_CLSID_Attribute，
// 預先設定的輸出型別（若有）立即套用。
extern "C" HRESULT WINAPI CreateEncoderFromActivate(IMFActivate *activation, IMFTransform **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!activation) return E_POINTER;
    GUID clsid{};
    HRESULT hr = activation->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &clsid);
    if (FAILED(hr)) return hr;
    Ref<IMFMediaType> output;
    if (FAILED(activation->GetUnknown(encoder_output_key, __uuidof(IMFMediaType), reinterpret_cast<void **>(output.put())))) output.reset();
    return create_encoder(clsid, output.get(), out);
}
