// 序列來源（MFCreateSequencerSource）與片段位移（MFCreateSequencerSegmentOffset／MFReadSequencerSegmentOffset）。
// 每個片段是一個拓撲；片段內的來源以合併來源（AggregateSource，guest_mf_session_parts.inc）組成一個呈現，呈現描述帶有片段識別碼。
// IMFMediaSourceTopologyProvider::GetMediaSourceTopology 複製片段拓撲，把來源節點改指向序列來源本身與合併後的串流描述；
// 工作階段（客體工作階段引擎）執行這種拓撲。目前片段開始後以 MENewPresentation 通知下一段的呈現描述，應用程式取得下一段拓撲後
// 排入工作階段；工作階段以下一段的呈現描述呼叫 Start 時切換片段。
// DeleteTopology 刪除已建立合併來源的片段時關閉該合併來源（連同片段的來源），結束它對子來源與序列來源的事件訂閱；
// 未建立合併來源的片段不動其來源。刪除後若下一段改變，重新通知 MENewPresentation。
// 限制：同一個來源物件只能屬於一個片段（各片段的合併來源各自訂閱子來源事件）；
// 工作階段的 Start 不接受片段位移時間格式，片段位移只能直接傳給序列來源的 Start。
namespace {
constexpr DWORD sequencer_limit = 4096;
// 呈現描述上的片段識別碼（私有屬性）。
constexpr GUID sequencer_element_key{0x6c1a6f0e, 0x3b0e, 0x4c38, {0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x20}};
}  // namespace

// 片段位移值物件（PROPVARIANT 的 VT_UNKNOWN）。
MIDL_INTERFACE("6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c21")
ISequencerSegmentOffset : public IUnknown {
    virtual void STDMETHODCALLTYPE Read(MFSequencerElementId *id, MFTIME *offset) = 0;
};
__CRT_UUID_DECL(ISequencerSegmentOffset, 0x6c1a6f0e, 0x3b0e, 0x4c38, 0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x21)

namespace {
class SegmentOffset final : public ISequencerSegmentOffset {
    Lifetime life_;
    MFSequencerElementId id_;
    MFTIME offset_;
public:
    SegmentOffset(MFSequencerElementId id, MFTIME offset) : id_(id), offset_(offset) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(ISequencerSegmentOffset)) return E_NOINTERFACE;
        *out = static_cast<ISequencerSegmentOffset *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    void STDMETHODCALLTYPE Read(MFSequencerElementId *id, MFTIME *offset) override {
        *id = id_;
        *offset = offset_;
    }
};

HRESULT read_segment_offset(const PROPVARIANT *value, MFSequencerElementId& id, MFTIME& offset) {
    if (!value) return E_POINTER;
    if (value->vt != VT_UNKNOWN || !value->punkVal) return E_INVALIDARG;
    Ref<ISequencerSegmentOffset> reader;
    if (FAILED(reader.query(value->punkVal))) return E_INVALIDARG;
    reader->Read(&id, &offset);
    return S_OK;
}

HRESULT descriptor_element(IMFPresentationDescriptor *descriptor, MFSequencerElementId& id) {
    if (!descriptor) return E_POINTER;
    UINT32 value = 0;
    if (FAILED(descriptor->GetUINT32(sequencer_element_key, &value))) return MF_E_INVALIDREQUEST;
    id = value;
    return S_OK;
}

class SequencerSource;
// 目前片段的合併來源事件（持有序列來源的參照，直到合併來源停止送出事件）。
class SegmentEvents final : public IMFAsyncCallback {
    Lifetime life_;
    SequencerSource *owner_;
    MFSequencerElementId id_;
    Ref<IMFMediaSource> source_;
public:
    SegmentEvents(SequencerSource *owner, MFSequencerElementId id, IMFMediaSource *source);
    ~SegmentEvents();
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IMFAsyncCallback) return E_NOINTERFACE;
        *out = static_cast<IMFAsyncCallback *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *result) override;
};

struct Segment {
    MFSequencerElementId id{};
    DWORD flags{};
    Ref<IMFTopology> topology;
    Ref<IMFCollection> sources;                  // 片段拓撲用到的來源（不重複）
    Ref<AggregateSource> aggregate;              // 第一次需要呈現描述時建立
    Ref<IMFPresentationDescriptor> descriptor;   // 合併來源的呈現描述，帶片段識別碼
    bool subscribed{}, announced{};
};

// 拓撲的來源節點：MF_TOPONODE_SOURCE 指定的來源（不重複）；沒有來源節點或缺少來源、描述時回報錯誤。
HRESULT topology_sources(IMFTopology *topology, IMFCollection **out) {
    *out = nullptr;
    Ref<IMFCollection> list;
    WORD count = 0;
    HRESULT hr = MFCreateCollection(list.put());
    if (SUCCEEDED(hr)) hr = topology->GetNodeCount(&count);
    DWORD found = 0;
    for (WORD n = 0; n < count && SUCCEEDED(hr); ++n) {
        Ref<IMFTopologyNode> node;
        MF_TOPOLOGY_TYPE type{};
        hr = topology->GetNode(n, node.put());
        if (SUCCEEDED(hr)) hr = node->GetNodeType(&type);
        if (FAILED(hr) || type != MF_TOPOLOGY_SOURCESTREAM_NODE) continue;
        Ref<IMFMediaSource> source;
        Ref<IUnknown> descriptor, stream;
        hr = node->GetUnknown(MF_TOPONODE_SOURCE, __uuidof(IMFMediaSource), reinterpret_cast<void **>(source.put()));
        if (SUCCEEDED(hr)) hr = node->GetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, IID_IUnknown, reinterpret_cast<void **>(descriptor.put()));
        if (SUCCEEDED(hr)) hr = node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, IID_IUnknown, reinterpret_cast<void **>(stream.put()));
        if (FAILED(hr)) return MF_E_TOPO_MISSING_SOURCE;
        DWORD listed = 0;
        hr = list->GetElementCount(&listed);
        bool known = false;
        for (DWORD k = 0; k < listed && SUCCEEDED(hr) && !known; ++k) {
            Ref<IUnknown> element;
            hr = list->GetElement(k, element.put());
            if (SUCCEEDED(hr)) hr = same_object(element.get(), source.get(), known);
        }
        if (SUCCEEDED(hr) && !known) hr = list->AddElement(source.get());
        ++found;
    }
    if (SUCCEEDED(hr) && !found) hr = MF_E_TOPO_MISSING_SOURCE;
    if (SUCCEEDED(hr)) *out = list.get(), list.get()->AddRef();
    return hr;
}

class SequencerSource final : public IMFSequencerSource, public IMFMediaSource, public IMFMediaSourceTopologyProvider {
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IMFMediaEventQueue> queue_;
    Segment **segments_{};
    DWORD count_{}, capacity_{};
    MFSequencerElementId next_id_{1};
    Segment *current_{};
    bool started_{}, stopping_{}, shutdown_{};

    HRESULT check() const { return shutdown_ ? MF_E_SHUTDOWN : S_OK; }
    Segment *find(MFSequencerElementId id) {
        for (DWORD n = 0; n < count_; ++n) if (segments_[n]->id == id) return segments_[n];
        return nullptr;
    }
    DWORD index_of(const Segment *segment) const {
        for (DWORD n = 0; n < count_; ++n) if (segments_[n] == segment) return n;
        return count_;
    }
    Segment *following(const Segment *segment) {
        const DWORD index = index_of(segment);
        return index + 1 < count_ ? segments_[index + 1] : nullptr;
    }
    // 新拓撲的來源不得已屬於其他片段（except 為要更新的片段本身）。
    HRESULT exclusive(IMFCollection *sources, const Segment *except) {
        DWORD count = 0;
        HRESULT hr = sources->GetElementCount(&count);
        for (DWORD i = 0; i < count && SUCCEEDED(hr); ++i) {
            Ref<IUnknown> source;
            hr = sources->GetElement(i, source.put());
            for (DWORD n = 0; n < count_ && SUCCEEDED(hr); ++n) {
                if (segments_[n] == except) continue;
                DWORD listed = 0;
                hr = segments_[n]->sources->GetElementCount(&listed);
                for (DWORD k = 0; k < listed && SUCCEEDED(hr); ++k) {
                    Ref<IUnknown> other;
                    bool same = false;
                    hr = segments_[n]->sources->GetElement(k, other.put());
                    if (SUCCEEDED(hr)) hr = same_object(other.get(), source.get(), same);
                    if (SUCCEEDED(hr) && same) hr = E_INVALIDARG;
                }
            }
        }
        return hr;
    }
    // 建立片段的合併來源與呈現描述。
    HRESULT prepare(Segment& segment) {
        if (segment.aggregate) return S_OK;
        auto *aggregate = make<AggregateSource>();
        if (!aggregate) return E_OUTOFMEMORY;
        HRESULT hr = aggregate->initialize(segment.sources.get());
        Ref<IMFPresentationDescriptor> descriptor;
        if (SUCCEEDED(hr)) hr = aggregate->CreatePresentationDescriptor(descriptor.put());
        if (SUCCEEDED(hr)) hr = descriptor->SetUINT32(sequencer_element_key, segment.id);
        if (FAILED(hr)) {
            aggregate->abandon();
            aggregate->Release();
            return hr;
        }
        segment.aggregate.reset(aggregate);
        aggregate->Release();
        segment.descriptor.reset(descriptor.get());
        return S_OK;
    }
    HRESULT subscribe(Segment& segment) {
        if (segment.subscribed) return S_OK;
        auto *events = make<SegmentEvents>(this, segment.id, segment.aggregate.get());
        if (!events) return E_OUTOFMEMORY;
        const HRESULT hr = segment.aggregate->BeginGetEvent(events, nullptr);
        events->Release();   // 等候中的 BeginGetEvent 持有訂閱物件
        if (SUCCEEDED(hr)) segment.subscribed = true;
        return hr;
    }
    // 目前片段開始後通知下一段（每段一次）。
    void announce() {
        Segment *next = current_ && started_ ? following(current_) : nullptr;
        if (!next || next->announced || FAILED(prepare(*next))) return;
        Ref<IMFPresentationDescriptor> copy;
        if (FAILED(next->descriptor->Clone(copy.put()))) return;
        PROPVARIANT value;
        PropVariantInit(&value);
        value.vt = VT_UNKNOWN;
        value.punkVal = copy.get();
        if (SUCCEEDED(queue_->QueueEventParamVar(MENewPresentation, no_guid, S_OK, &value))) next->announced = true;
    }
public:
    SequencerSource() { InitializeCriticalSection(&lock_); }
    ~SequencerSource() {
        for (DWORD n = 0; n < count_; ++n) {
            segments_[n]->~Segment();
            HeapFree(GetProcessHeap(), 0, segments_[n]);
        }
        if (segments_) HeapFree(GetProcessHeap(), 0, segments_);
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize() { return MFCreateEventQueue(queue_.put()); }
    // 合併來源的事件：只轉送目前片段的事件；目前片段開始時通知下一段。回傳 false 表示停止訂閱。
    bool deliver(MFSequencerElementId id, IMFMediaEvent *event) {
        Lock lock(lock_);
        if (shutdown_) return false;
        Segment *segment = find(id);
        if (!segment) return false;
        if (segment != current_) return true;
        MediaEventType type = MEUnknown;
        HRESULT status = S_OK;
        event->GetType(&type);
        event->GetStatus(&status);
        if (type == MESourceStopped) stopping_ = false;
        if (FAILED(queue_->QueueEvent(event))) return false;
        if ((type == MESourceStarted || type == MESourceSeeked) && SUCCEEDED(status)) announce();
        return true;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFSequencerSource)) *out = static_cast<IMFSequencerSource *>(this);
        else if (iid == IID_IMFMediaEventGenerator || iid == IID_IMFMediaSource) *out = static_cast<IMFMediaSource *>(this);
        else if (iid == __uuidof(IMFMediaSourceTopologyProvider)) *out = static_cast<IMFMediaSourceTopologyProvider *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    // ---- IMFSequencerSource ----
    HRESULT STDMETHODCALLTYPE AppendTopology(IMFTopology *topology, DWORD flags, MFSequencerElementId *id) override {
        if (!topology) return E_INVALIDARG;
        if (flags & ~static_cast<DWORD>(SequencerTopologyFlags_Last)) return E_INVALIDARG;
        Ref<IMFCollection> sources;
        HRESULT hr = topology_sources(topology, sources.put());
        if (FAILED(hr)) return hr;
        Lock lock(lock_);
        hr = check();
        if (SUCCEEDED(hr) && count_ >= sequencer_limit) hr = MF_E_INVALIDREQUEST;
        if (SUCCEEDED(hr)) hr = exclusive(sources.get(), nullptr);
        if (FAILED(hr)) return hr;
        if (count_ == capacity_) {
            const DWORD capacity = capacity_ ? capacity_ * 2 : 8;
            void *grown = segments_ ? HeapReAlloc(GetProcessHeap(), 0, segments_, capacity * sizeof(Segment *))
                                    : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(Segment *));
            if (!grown) return E_OUTOFMEMORY;
            segments_ = static_cast<Segment **>(grown);
            capacity_ = capacity;
        }
        void *memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Segment));
        if (!memory) return E_OUTOFMEMORY;
        auto *segment = new(memory) Segment{};
        segment->id = next_id_++;
        segment->flags = flags;
        segment->topology.reset(topology);
        segment->sources.reset(sources.get());
        segments_[count_++] = segment;
        if (id) *id = segment->id;
        announce();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DeleteTopology(MFSequencerElementId id) override {
        Ref<AggregateSource> aggregate;
        {
            Lock lock(lock_);
            HRESULT hr = check();
            if (FAILED(hr)) return hr;
            Segment *segment = find(id);
            if (!segment) return MF_E_INVALIDREQUEST;
            if (segment == current_ && (started_ || stopping_)) return MF_E_INVALIDREQUEST;
            if (segment == current_) current_ = nullptr;
            aggregate.reset(segment->aggregate.get());
            const DWORD index = index_of(segment);
            for (DWORD n = index + 1; n < count_; ++n) segments_[n - 1] = segments_[n];
            --count_;
            segment->~Segment();
            HeapFree(GetProcessHeap(), 0, segment);
            announce();   // 刪掉已通知的下一段時，通知新的下一段
        }
        // 放鎖後關閉：合併來源的事件佇列關閉時釋放等候中的 SegmentEvents（它持有本物件）。
        if (aggregate) aggregate->Shutdown();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPresentationContext(IMFPresentationDescriptor *descriptor, MFSequencerElementId *id, IMFTopology **topology) override {
        if (topology) *topology = nullptr;
        MFSequencerElementId element = 0;
        HRESULT hr = descriptor_element(descriptor, element);
        if (FAILED(hr)) return hr;
        Lock lock(lock_);
        hr = check();
        if (FAILED(hr)) return hr;
        Segment *segment = find(element);
        if (!segment) return MF_E_INVALIDREQUEST;
        if (id) *id = element;
        if (topology) *topology = segment->topology.get(), segment->topology.get()->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateTopology(MFSequencerElementId id, IMFTopology *topology) override {
        if (!topology) return E_INVALIDARG;
        Ref<IMFCollection> sources;
        HRESULT hr = topology_sources(topology, sources.put());
        if (FAILED(hr)) return hr;
        Lock lock(lock_);
        hr = check();
        if (FAILED(hr)) return hr;
        Segment *segment = find(id);
        if (!segment) return MF_E_INVALIDREQUEST;
        // 已建立合併來源（已開始或已通知）的片段不能更換來源。
        if (segment->aggregate) return MF_E_INVALIDREQUEST;
        hr = exclusive(sources.get(), segment);
        if (FAILED(hr)) return hr;
        segment->topology.reset(topology);
        segment->sources.reset(sources.get());
        segment->descriptor.reset();
        segment->announced = false;
        announce();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateTopologyFlags(MFSequencerElementId id, DWORD flags) override {
        if (flags & ~static_cast<DWORD>(SequencerTopologyFlags_Last)) return E_INVALIDARG;
        Lock lock(lock_);
        const HRESULT hr = check();
        if (FAILED(hr)) return hr;
        Segment *segment = find(id);
        if (!segment) return MF_E_INVALIDREQUEST;
        segment->flags = flags;
        return S_OK;
    }

    // ---- IMFMediaSourceTopologyProvider ----
    HRESULT STDMETHODCALLTYPE GetMediaSourceTopology(IMFPresentationDescriptor *descriptor, IMFTopology **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        MFSequencerElementId element = 0;
        HRESULT hr = descriptor_element(descriptor, element);
        if (FAILED(hr)) return hr;
        Ref<IMFTopology> original;
        Ref<AggregateSource> aggregate;
        {
            Lock lock(lock_);
            hr = check();
            if (FAILED(hr)) return hr;
            Segment *segment = find(element);
            if (!segment) return MF_E_INVALIDREQUEST;
            hr = prepare(*segment);
            if (FAILED(hr)) return hr;
            original.reset(segment->topology.get());
            aggregate.reset(segment->aggregate.get());
        }
        // 複製片段拓撲，來源節點改指向序列來源與合併呈現描述中的對應串流。
        Ref<IMFTopology> copy;
        hr = MFCreateTopology(copy.put());
        if (SUCCEEDED(hr)) hr = copy->CloneFrom(original.get());
        WORD count = 0;
        if (SUCCEEDED(hr)) hr = copy->GetNodeCount(&count);
        for (WORD n = 0; n < count && SUCCEEDED(hr); ++n) {
            Ref<IMFTopologyNode> node;
            MF_TOPOLOGY_TYPE type{};
            hr = copy->GetNode(n, node.put());
            if (SUCCEEDED(hr)) hr = node->GetNodeType(&type);
            if (FAILED(hr) || type != MF_TOPOLOGY_SOURCESTREAM_NODE) continue;
            Ref<IUnknown> source;
            Ref<IMFStreamDescriptor> stream, mapped;
            DWORD id = 0, index = 0;
            BOOL selected = FALSE;
            hr = node->GetUnknown(MF_TOPONODE_SOURCE, IID_IUnknown, reinterpret_cast<void **>(source.put()));
            if (SUCCEEDED(hr)) hr = node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, __uuidof(IMFStreamDescriptor), reinterpret_cast<void **>(stream.put()));
            if (SUCCEEDED(hr)) hr = stream->GetStreamIdentifier(&id);
            if (SUCCEEDED(hr)) hr = aggregate->locate(source.get(), id, index);
            if (SUCCEEDED(hr)) hr = descriptor->GetStreamDescriptorByIndex(index, &selected, mapped.put());
            if (SUCCEEDED(hr)) hr = node->SetUnknown(MF_TOPONODE_SOURCE, static_cast<IMFMediaSource *>(this));
            if (SUCCEEDED(hr)) hr = node->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, descriptor);
            if (SUCCEEDED(hr)) hr = node->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, mapped.get());
        }
        if (SUCCEEDED(hr)) *out = copy.get(), copy.get()->AddRef();
        return hr;
    }

    // ---- IMFMediaEventGenerator ----
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent **event) override {
        Ref<IMFMediaEventQueue> queue;
        { Lock lock(lock_); const HRESULT hr = check(); if (FAILED(hr)) return hr; queue.reset(queue_.get()); }
        return queue->GetEvent(flags, event);
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override {
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : queue_->BeginGetEvent(callback, state);
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **event) override {
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : queue_->EndGetEvent(result, event);
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT *value) override {
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : queue_->QueueEventParamVar(type, extended, status, value);
    }

    // ---- IMFMediaSource ----
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *characteristics) override {
        if (!characteristics) return E_POINTER;
        Ref<AggregateSource> aggregate;
        {
            Lock lock(lock_);
            HRESULT hr = check();
            if (FAILED(hr)) return hr;
            Segment *segment = current_ ? current_ : count_ ? segments_[0] : nullptr;
            if (!segment) return MF_E_NOT_INITIALIZED;
            hr = prepare(*segment);
            if (FAILED(hr)) return hr;
            aggregate.reset(segment->aggregate.get());
        }
        const HRESULT hr = aggregate->GetCharacteristics(characteristics);
        if (SUCCEEDED(hr)) *characteristics |= MFMEDIASOURCE_HAS_MULTIPLE_PRESENTATIONS;
        return hr;
    }
    // 目前片段（尚未開始時為第一段）的呈現描述。
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        HRESULT hr = check();
        if (FAILED(hr)) return hr;
        Segment *segment = current_ ? current_ : count_ ? segments_[0] : nullptr;
        if (!segment) return MF_E_NOT_INITIALIZED;
        hr = prepare(*segment);
        return FAILED(hr) ? hr : segment->descriptor->Clone(out);
    }
    // 依呈現描述的片段識別碼（或片段位移值）開始；切換片段時停止前一段的合併來源，之後只轉送新片段的事件。
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor *descriptor, const GUID *format, const PROPVARIANT *start) override {
        if (!descriptor || !start) return E_INVALIDARG;
        MFSequencerElementId element = 0, offset_element = 0;
        MFTIME offset = 0;
        const bool segment_offset = SUCCEEDED(read_segment_offset(start, offset_element, offset));
        if (!segment_offset && format && *format != no_guid) return MF_E_UNSUPPORTED_TIME_FORMAT;
        // 片段位移指定要開始的片段；否則以呈現描述的片段識別碼為準。
        HRESULT hr = segment_offset ? S_OK : descriptor_element(descriptor, element);
        if (FAILED(hr)) return hr;
        if (segment_offset) element = offset_element;
        Ref<AggregateSource> aggregate, previous;
        Ref<IMFPresentationDescriptor> selection;
        PROPVARIANT position;
        PropVariantInit(&position);
        {
            Lock lock(lock_);
            hr = check();
            if (FAILED(hr)) return hr;
            Segment *segment = find(element);
            if (!segment) return MF_E_INVALIDREQUEST;
            hr = prepare(*segment);
            if (SUCCEEDED(hr)) hr = subscribe(*segment);
            if (FAILED(hr)) return hr;
            // 片段位移跳到其他片段時使用該片段自己的呈現描述（串流選取為預設）。
            selection.reset(descriptor);
            if (segment_offset) {
                MFSequencerElementId own = 0;
                if (FAILED(descriptor_element(descriptor, own)) || own != offset_element) selection.reset(segment->descriptor.get());
                position.vt = VT_I8;
                position.hVal.QuadPart = offset;
            } else (void)PropVariantCopy(&position, start);
            if (current_ && current_ != segment && current_->aggregate) previous.reset(current_->aggregate.get());
            current_ = segment;
            started_ = true;
            aggregate.reset(segment->aggregate.get());
        }
        if (previous) (void)previous->Stop();
        hr = aggregate->Start(selection.get(), nullptr, &position);
        PropVariantClear(&position);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        Ref<AggregateSource> aggregate;
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            if (!current_ || !current_->aggregate) return MF_E_INVALIDREQUEST;
            started_ = false;
            stopping_ = true;   // 合併來源的 MESourceStopped 轉送前，目前片段不能刪除
            aggregate.reset(current_->aggregate.get());
        }
        const HRESULT hr = aggregate->Stop();
        if (FAILED(hr)) {
            Lock lock(lock_);
            stopping_ = false;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        Ref<AggregateSource> aggregate;
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            if (!current_ || !current_->aggregate || !started_) return MF_E_INVALIDREQUEST;
            aggregate.reset(current_->aggregate.get());
        }
        return aggregate->Pause();
    }
    // 關閉全部片段的來源（已建立合併來源者由合併來源關閉）與事件佇列。
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Ref<IMFMediaEventQueue> queue;
        Segment **segments = nullptr;
        DWORD count = 0;
        {
            Lock lock(lock_);
            if (shutdown_) return MF_E_SHUTDOWN;
            shutdown_ = true;
            queue.reset(queue_.get());
            segments = segments_;
            count = count_;
        }
        // shutdown_ 之後片段清單不再變動。
        for (DWORD n = 0; n < count; ++n) {
            Segment& segment = *segments[n];
            if (segment.aggregate) { (void)segment.aggregate->Shutdown(); continue; }
            DWORD listed = 0;
            if (FAILED(segment.sources->GetElementCount(&listed))) continue;
            for (DWORD k = 0; k < listed; ++k) {
                Ref<IUnknown> element;
                Ref<IMFMediaSource> source;
                if (SUCCEEDED(segment.sources->GetElement(k, element.put())) && SUCCEEDED(source.query(element.get()))) (void)source->Shutdown();
            }
        }
        return queue ? queue->Shutdown() : S_OK;
    }
};

SegmentEvents::SegmentEvents(SequencerSource *owner, MFSequencerElementId id, IMFMediaSource *source) : owner_(owner), id_(id), source_(source) {
    owner_->AddRef();
}
SegmentEvents::~SegmentEvents() { owner_->Release(); }
HRESULT STDMETHODCALLTYPE SegmentEvents::Invoke(IMFAsyncResult *result) {
    Ref<IMFMediaEvent> event;
    if (FAILED(source_->EndGetEvent(result, event.put())) || !event) return S_OK;
    if (owner_->deliver(id_, event.get())) (void)source_->BeginGetEvent(this, nullptr);
    return S_OK;
}
}  // namespace

extern "C" HRESULT WINAPI MFCreateSequencerSource(IUnknown *, IMFSequencerSource **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto *source = make<SequencerSource>();
    if (!source) return E_OUTOFMEMORY;
    const HRESULT hr = source->initialize();
    if (FAILED(hr)) { source->Release(); return hr; }
    *out = source;
    return S_OK;
}

extern "C" HRESULT WINAPI MFCreateSequencerSegmentOffset(MFSequencerElementId id, MFTIME offset, PROPVARIANT *value) {
    if (!value) return E_POINTER;
    auto *object = make<SegmentOffset>(id, offset);
    if (!object) return E_OUTOFMEMORY;
    PropVariantInit(value);
    value->vt = VT_UNKNOWN;
    value->punkVal = object;
    return S_OK;
}

extern "C" HRESULT WINAPI MFReadSequencerSegmentOffset(const PROPVARIANT *value, MFSequencerElementId *id, MFTIME *offset) {
    if (!value || !id || !offset) return E_POINTER;
    MFSequencerElementId element = 0;
    MFTIME position = 0;
    const HRESULT hr = read_segment_offset(value, element, position);
    if (FAILED(hr)) return hr;
    *id = element;
    *offset = position;
    return S_OK;
}
