// 客體媒體工作階段引擎。宿主媒體工作階段（mf_session_methods.inc）的快速路徑只處理「宿主檔案來源 → 取樣器或音訊／視訊
// 渲染器啟用物件」；其他拓撲（轉換與 tee 節點、客體或自訂來源、客體接收端，例如 MFCreateTranscodeTopology、
// MFCreateAggregateSource 與 MFCreateSequencerSource）由這裡執行。宿主工作階段依命令順序呼叫引擎的 SetTopology／Start／
// Pause／Stop／Close／Shutdown／Reset，引擎以 SessionEngineEvent 把工作階段事件放回宿主事件佇列；呈現時鐘沿用宿主工作階段的
// 時鐘（IMFMediaSession::GetClock），接收端的時鐘通知由宿主送出。
// 管線：輸出節點的啟用物件先啟用成串流接收端，再由本 DLL 的拓撲載入器補上解碼器與格式轉換。樣本由接收端的
// MEStreamSinkRequestSample 拉動，每條連線最多緩衝 queue_depth 個樣本。串流結束以佇列中的結束標記往下游傳遞：轉換收到全部
// 輸入的結束後 drain，接收端放置 MFSTREAMSINK_MARKER_ENDOFSEGMENT，全部回報 MEStreamSinkMarker 後送出 MESessionEnded。
// Close 時收尾可收尾的接收端（IMFFinalizableMediaSink），再關閉由啟用物件建立且 MF_TOPONODE_NOSHUTDOWN_ON_REMOVE 為 FALSE 的
// 接收端。播放中未帶 MFSESSION_SETTOPOLOGY_IMMEDIATE 設定的拓撲先載入後排隊，目前拓撲全部接收端完成時接續播放：
// 舊拓撲回報 ENDED、新拓撲的來源從頭啟動（時鐘不重設），樣本時間加上前一段的結束時間（MESessionNotifyPresentationTime）。
// 來源送出的 MENewPresentation（序列來源的下一段）轉送給應用程式，由應用程式以 IMFMediaSourceTopologyProvider 取得拓撲後排隊。
// 限制：不支援 MF_SESSION_TOPOLOADER 等自訂元件設定；速率由宿主時鐘處理。
extern "C" __declspec(dllimport) HRESULT WINAPI SessionEngineEvent(IUnknown *session, IMFMediaEvent *event);

// mingw 的 mfidl.h 只有前置宣告的介面（定序器來源與其拓撲提供者），依 Windows SDK 的 vtable 順序宣告。
#ifndef PRESENTATION_CURRENT_POSITION
#define PRESENTATION_CURRENT_POSITION 0x7fffffffffffffffLL
#endif
MIDL_INTERFACE("0e1d6009-c9f3-442d-8c51-a42d2d49452f")
IMFMediaSourceTopologyProvider : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMediaSourceTopology(IMFPresentationDescriptor *descriptor, IMFTopology **topology) = 0;
};
__CRT_UUID_DECL(IMFMediaSourceTopologyProvider, 0x0e1d6009, 0xc9f3, 0x442d, 0x8c, 0x51, 0xa4, 0x2d, 0x2d, 0x49, 0x45, 0x2f)
MIDL_INTERFACE("197cd219-19cb-4de1-a64c-acf2edcbe59e")
IMFSequencerSource : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE AppendTopology(IMFTopology *topology, DWORD flags, MFSequencerElementId *id) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteTopology(MFSequencerElementId id) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPresentationContext(IMFPresentationDescriptor *descriptor, MFSequencerElementId *id, IMFTopology **topology) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateTopology(MFSequencerElementId id, IMFTopology *topology) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateTopologyFlags(MFSequencerElementId id, DWORD flags) = 0;
};
__CRT_UUID_DECL(IMFSequencerSource, 0x197cd219, 0x19cb, 0x4de1, 0xa6, 0x4c, 0xac, 0xf2, 0xed, 0xcb, 0xe5, 0x9e)

// 宿主工作階段以 vtable 位置呼叫（mf_session_helpers.inc 的 session_engine_slot）。
struct ISessionEngine : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetTopology(DWORD flags, IMFTopology *topology) = 0;
    virtual HRESULT STDMETHODCALLTYPE Start(DWORD has_position, LONGLONG position) = 0;
    virtual HRESULT STDMETHODCALLTYPE Pause() = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE Shutdown() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reset() = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearTopologies() = 0;
};

namespace {
constexpr GUID engine_null_guid{};
constexpr DWORD engine_links = 8, engine_listeners = 128, queue_depth = 2, engine_queued = 16;
constexpr UINT32 topology_ready = 100, topology_started = 200, topology_ended = 400;

// 樣本佇列；sample 為 NULL 的項目是串流結束標記。
class SampleQueue {
    struct Item { IMFSample *sample; Item *next; };
    Item *head_{}, *tail_{};
    DWORD size_{};
public:
    SampleQueue() = default;
    SampleQueue(const SampleQueue&) = delete;
    SampleQueue& operator=(const SampleQueue&) = delete;
    ~SampleQueue() { clear(); }
    DWORD size() const { return size_; }
    bool empty() const { return !head_; }
    IMFSample *front() const { return head_->sample; }
    bool push(IMFSample *sample) {
        auto *item = static_cast<Item *>(HeapAlloc(GetProcessHeap(), 0, sizeof(Item)));
        if (!item) return false;
        item->sample = sample;
        item->next = nullptr;
        if (sample) sample->AddRef();
        if (tail_) tail_->next = item;
        else head_ = item;
        tail_ = item;
        ++size_;
        return true;
    }
    // 取出最前項目，參照交給呼叫者。
    IMFSample *pop() {
        Item *item = head_;
        IMFSample *sample = item->sample;
        head_ = item->next;
        if (!head_) tail_ = nullptr;
        --size_;
        HeapFree(GetProcessHeap(), 0, item);
        return sample;
    }
    void clear() {
        while (head_)
            if (IMFSample *sample = pop()) sample->Release();
    }
};

struct EngineNode {
    MF_TOPOLOGY_TYPE type{};
    TOPOID id{};
    DWORD outputs{}, inputs{};
    DWORD target[engine_links]{}, target_input[engine_links]{};
    SampleQueue queue[engine_links];            // 各輸入待處理的樣本
    // 來源串流
    DWORD source{}, stream_id{};
    Ref<IMFMediaStream> stream;
    bool requested{}, ended{};
    // 轉換
    Ref<IMFTransform> transform;
    DWORD input_ids[engine_links]{}, output_ids[engine_links]{};
    bool input_ended[engine_links]{}, blocked[engine_links]{}, drained{};
    // 接收端
    Ref<IMFStreamSink> sink;
    DWORD demand{};
    bool marker{}, done{};
};

struct EngineSource {
    Ref<IMFMediaSource> source;
    Ref<IMFPresentationDescriptor> descriptor;
};

struct EngineSink {
    Ref<IMFMediaSink> sink;
    Ref<IMFActivate> activate;   // 由啟用物件建立時保留，Close 時依 MF_TOPONODE_NOSHUTDOWN_ON_REMOVE 關閉
    bool shutdown{};
};

struct Pipeline {
    Ref<IMFTopology> topology;
    Array<EngineNode> nodes;
    Array<EngineSource> sources;
    Array<EngineSink> sinks;
    DWORD node_count{}, source_count{}, sink_count{};
    LONGLONG offset{}, end{};   // 樣本時間位移（排隊接續時為前一段的結束時間）與已收到樣本的最晚結束時間
};

HRESULT same_object(IUnknown *left, IUnknown *right, bool& same) {
    same = false;
    if (!left || !right) return S_OK;
    Ref<IUnknown> a, b;
    HRESULT hr = left->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(a.put()));
    if (SUCCEEDED(hr)) hr = right->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(b.put()));
    if (SUCCEEDED(hr)) same = a.get() == b.get();
    return hr;
}

class SessionEngine;

// 事件產生器的非同步讀取；同一產生器在引擎內只有一個訂閱，事件依產生器身分對應到目前管線。
class EngineEvents final : public IMFAsyncCallback {
    Lifetime life_;
    SessionEngine *engine_;
    Ref<IMFMediaEventGenerator> generator_;
    Ref<IUnknown> identity_;
public:
    EngineEvents(SessionEngine *engine, IMFMediaEventGenerator *generator, IUnknown *identity);
    ~EngineEvents();
    IUnknown *identity() const { return identity_.get(); }
    HRESULT arm() { return generator_->BeginGetEvent(this, nullptr); }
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

// IMFFinalizableMediaSink::BeginFinalize 的完成通知。
class FinalizeDone final : public IMFAsyncCallback {
    Lifetime life_;
    SessionEngine *engine_;
    DWORD generation_, index_;
public:
    FinalizeDone(SessionEngine *engine, DWORD generation, DWORD index);
    ~FinalizeDone();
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

class SessionEngine final : public ISessionEngine {
    enum class Phase { Idle, Stopped, Starting, Running, Pausing, Paused, Stopping, Ended, Failed, Closing, Closed };
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IUnknown> session_;                     // Shutdown 時放開（工作階段也持有引擎）
    Ref<IMFPresentationClock> clock_;
    Pipeline *pipe_{};
    Phase phase_{Phase::Idle};
    DWORD generation_{1};
    MediaEventType awaited_{MEUnknown};
    DWORD pending_{}, finalizing_{};
    bool resume_{}, announced_{}, shutdown_{};
    bool upcoming_{};   // 來源已預告下一段（MENewPresentation 已轉送），應用程式尚未排入對應的拓撲
    LONGLONG position_{};
    EngineEvents *listeners_[engine_listeners]{};
    Pipeline *queued_[engine_queued]{};
    DWORD queued_count_{};

    // ---- 事件 ----
    void post(MediaEventType type, HRESULT status, IUnknown *value = nullptr, UINT32 topology_status = 0) {
        if (!session_) return;
        PROPVARIANT variant;
        PropVariantInit(&variant);
        if (value) {
            variant.vt = VT_UNKNOWN;
            variant.punkVal = value;
        }
        Ref<IMFMediaEvent> event;
        if (FAILED(MFCreateMediaEvent(type, engine_null_guid, status, &variant, event.put()))) return;
        if (topology_status) event->SetUINT32(MF_EVENT_TOPOLOGY_STATUS, topology_status);
        if (type == MESessionNotifyPresentationTime && pipe_) {
            event->SetUINT64(MF_EVENT_START_PRESENTATION_TIME, pipe_->offset);
            event->SetUINT64(MF_EVENT_PRESENTATION_TIME_OFFSET, pipe_->offset);
            event->SetUINT64(MF_EVENT_START_PRESENTATION_TIME_AT_OUTPUT, pipe_->offset);
        }
        if (type == MESessionStarted && SUCCEEDED(status)) event->SetUINT64(MF_EVENT_PRESENTATION_TIME_OFFSET, 0);
        if (type == MESessionCapabilitiesChanged) {
            event->SetUINT32(MF_EVENT_SESSIONCAPS, MFSESSIONCAP_START | MFSESSIONCAP_SEEK | MFSESSIONCAP_PAUSE | MFSESSIONCAP_RATE_FORWARD);
            event->SetUINT32(MF_EVENT_SESSIONCAPS_DELTA, MFSESSIONCAP_START | MFSESSIONCAP_SEEK | MFSESSIONCAP_PAUSE | MFSESSIONCAP_RATE_FORWARD);
        }
        SessionEngineEvent(session_.get(), event.get());
    }
    void fail(HRESULT status) {
        if (phase_ == Phase::Failed || phase_ == Phase::Closing || phase_ == Phase::Closed) return;
        phase_ = Phase::Failed;
        MFCLOCK_STATE state{};
        if (clock_ && SUCCEEDED(clock_->GetState(0, &state)) && (state == MFCLOCK_STATE_RUNNING || state == MFCLOCK_STATE_PAUSED)) clock_->Stop();
        post(MEError, status);
    }

    // ---- 訂閱 ----
    HRESULT subscribe(IUnknown *object) {
        Ref<IMFMediaEventGenerator> generator;
        Ref<IUnknown> identity;
        HRESULT hr = generator.query(object);
        if (SUCCEEDED(hr)) hr = object->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(identity.put()));
        if (FAILED(hr)) return hr;
        DWORD slot = engine_listeners;
        for (DWORD n = 0; n < engine_listeners; ++n) {
            if (listeners_[n] && listeners_[n]->identity() == identity.get()) return S_OK;  // 已訂閱，事件依身分對應
            if (!listeners_[n] && slot == engine_listeners) slot = n;
        }
        if (slot == engine_listeners) return E_OUTOFMEMORY;
        auto *listener = make<EngineEvents>(this, generator.get(), identity.get());
        if (!listener) return E_OUTOFMEMORY;
        listeners_[slot] = listener;
        hr = listener->arm();
        if (FAILED(hr)) listeners_[slot] = nullptr;
        listener->Release();   // 等候中的 BeginGetEvent 持有訂閱物件
        // 已退役（不在登記表）但仍在等候的舊訂閱：事件依身分對應，仍會送到目前管線，視為已訂閱。
        return hr == MF_E_MULTIPLE_SUBSCRIBERS ? S_OK : hr;
    }

    // ---- 管線 ----
    void release_pipeline(bool shutdown_sinks) {
        Pipeline *pipe = pipe_;
        pipe_ = nullptr;
        ++generation_;
        retire(pipe, shutdown_sinks);
    }
    // 移除排隊的拓撲（先移出佇列，接收端是否仍被使用只看目前與其餘排隊的管線）。
    void clear_queue(bool shutdown_sinks) {
        while (queued_count_) {
            Pipeline *pipe = queued_[--queued_count_];
            queued_[queued_count_] = nullptr;
            retire(pipe, shutdown_sinks);
        }
    }
    // 接收端是否仍屬於目前或排隊的管線。
    bool sink_in_use(IMFMediaSink *sink) {
        bool same = false;
        if (pipe_)
            for (DWORD n = 0; n < pipe_->sink_count && !same; ++n) same_object(pipe_->sinks[n].sink.get(), sink, same);
        for (DWORD q = 0; q < queued_count_ && !same; ++q)
            for (DWORD n = 0; n < queued_[q]->sink_count && !same; ++n) same_object(queued_[q]->sinks[n].sink.get(), sink, same);
        return same;
    }
    // 拓撲移除：不再被使用的接收端依 MF_TOPONODE_NOSHUTDOWN_ON_REMOVE 關閉，否則離開時鐘；再放開只屬於它的事件訂閱。
    void retire(Pipeline *pipe, bool shutdown_sinks) {
        if (!pipe) return;
        for (DWORD n = 0; n < pipe->sink_count; ++n) {
            auto& sink = pipe->sinks[n];
            if (!sink.sink || sink_in_use(sink.sink.get())) continue;
            if (shutdown_sinks && sink.shutdown && sink.activate) sink.activate->ShutdownObject();
            else detach(sink.sink.get());
        }
        destroy(pipe);
        prune();
    }
    // 接收端離開時鐘。執行中或暫停的接收端不接受更換時鐘，先以 IMFClockStateSink::OnClockStop 停止它。
    void detach(IMFMediaSink *sink) {
        if (!on_clock(sink)) return;   // 從未加入（排隊載入、載入中途失敗）或已離開的接收端不送時鐘通知
        MFCLOCK_STATE state{};
        if (clock_ && SUCCEEDED(clock_->GetState(0, &state)) && (state == MFCLOCK_STATE_RUNNING || state == MFCLOCK_STATE_PAUSED)) {
            Ref<IMFClockStateSink> clock_sink;
            if (SUCCEEDED(clock_sink.query(sink))) clock_sink->OnClockStop(MFGetSystemTime());
        }
        sink->SetPresentationClock(nullptr);
    }
    // 舊管線輸出節點尚未用掉的樣本要求，轉給第一個共用同一接收端的管線（目前管線優先，再依排隊順序）。
    void carry_demand(Pipeline *from) {
        for (DWORD n = 0; n < from->node_count; ++n) {
            auto& node = from->nodes[n];
            if (node.type != MF_TOPOLOGY_OUTPUT_NODE || !node.demand) continue;
            EngineNode *target = find_output(pipe_, node.sink.get());
            for (DWORD q = 0; !target && q < queued_count_; ++q) target = find_output(queued_[q], node.sink.get());
            if (target) target->demand += node.demand;
            node.demand = 0;
        }
    }
    static EngineNode *find_output(Pipeline *pipe, IUnknown *identity) {
        for (DWORD n = 0; pipe && n < pipe->node_count; ++n) {
            bool same = false;
            if (pipe->nodes[n].type == MF_TOPOLOGY_OUTPUT_NODE) same_object(pipe->nodes[n].sink.get(), identity, same);
            if (same) return &pipe->nodes[n];
        }
        return nullptr;
    }
    static void destroy(Pipeline *pipe) {
        if (!pipe) return;
        for (DWORD n = 0; n < pipe->node_count; ++n) {
            auto& node = pipe->nodes[n];
            for (auto& queue : node.queue) queue.clear();
            if (node.transform) node.transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        pipe->~Pipeline();
        HeapFree(GetProcessHeap(), 0, pipe);
    }
    // 身分是否屬於目前或排隊管線的來源、來源串流或接收端。
    static bool pipeline_owns(Pipeline *pipe, IUnknown *identity) {
        bool same = false;
        for (DWORD n = 0; pipe && n < pipe->source_count && !same; ++n) same_object(pipe->sources[n].source.get(), identity, same);
        for (DWORD n = 0; pipe && n < pipe->node_count && !same; ++n) {
            auto& node = pipe->nodes[n];
            if (node.type == MF_TOPOLOGY_SOURCESTREAM_NODE) same_object(node.stream.get(), identity, same);
            else if (node.type == MF_TOPOLOGY_OUTPUT_NODE) same_object(node.sink.get(), identity, same);
        }
        return same;
    }
    bool handled_by_current(IUnknown *identity) { return pipeline_owns(pipe_, identity); }
    bool known_identity(IUnknown *identity) {
        if (pipeline_owns(pipe_, identity)) return true;
        for (DWORD q = 0; q < queued_count_; ++q)
            if (pipeline_owns(queued_[q], identity)) return true;
        return false;
    }
    // 放開不再屬於任何管線的訂閱登記；仍在等候的回呼下次收到事件時停止重新訂閱。
    void prune() {
        for (auto& slot : listeners_)
            if (slot && !known_identity(slot->identity())) slot = nullptr;
    }
    // 停止或跳轉：清空佇列與轉換、接收端丟棄已排入的樣本、重設結束狀態。
    void flush_pipeline() {
        if (!pipe_) return;
        for (DWORD n = 0; n < pipe_->node_count; ++n) {
            auto& node = pipe_->nodes[n];
            for (auto& queue : node.queue) queue.clear();
            for (auto& ended : node.input_ended) ended = false;
            for (auto& blocked : node.blocked) blocked = false;
            node.requested = node.ended = node.drained = node.marker = node.done = false;
            node.demand = 0;
            if (node.transform) node.transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            if (node.sink) node.sink->Flush();
        }
    }
    static HRESULT find_node(Pipeline& pipe, IMFTopologyNode *node, DWORD& index) {
        TOPOID id = 0;
        const HRESULT hr = node->GetTopoNodeID(&id);
        if (FAILED(hr)) return hr;
        for (DWORD n = 0; n < pipe.node_count; ++n)
            if (pipe.nodes[n].id == id) {
                index = n;
                return S_OK;
            }
        return MF_E_TOPO_UNSUPPORTED;
    }
    // 輸出節點的啟用物件啟用成串流接收端（MF_TOPONODE_STREAMID 指定的串流，沒有時新增）。
    HRESULT bind_outputs(IMFTopology *topology, Pipeline& pipe) {
        WORD count = 0;
        HRESULT hr = topology->GetNodeCount(&count);
        if (FAILED(hr)) return hr;
        if (!pipe.sinks.allocate(count ? count : 1)) return E_OUTOFMEMORY;
        for (WORD index = 0; index < count && SUCCEEDED(hr); ++index) {
            Ref<IMFTopologyNode> node;
            MF_TOPOLOGY_TYPE type{};
            hr = topology->GetNode(index, node.put());
            if (SUCCEEDED(hr)) hr = node->GetNodeType(&type);
            if (FAILED(hr) || type != MF_TOPOLOGY_OUTPUT_NODE) continue;
            Ref<IUnknown> object;
            hr = node->GetObject(object.put());
            if (FAILED(hr)) return MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED == hr ? hr : MF_E_TOPO_UNSUPPORTED;
            Ref<IMFStreamSink> stream;
            Ref<IMFMediaSink> sink;
            Ref<IMFActivate> activate;
            if (SUCCEEDED(stream.query(object.get()))) {
                hr = stream->GetMediaSink(sink.put());
            } else if (SUCCEEDED(activate.query(object.get()))) {
                hr = activate->ActivateObject(__uuidof(IMFMediaSink), reinterpret_cast<void **>(sink.put()));
                const UINT32 id = MFGetAttributeUINT32(node.get(), MF_TOPONODE_STREAMID, 0);
                if (SUCCEEDED(hr)) {
                    hr = sink->GetStreamSinkById(id, stream.put());
                    if (FAILED(hr)) {
                        DWORD characteristics = 0;
                        hr = sink->GetCharacteristics(&characteristics);
                        if (SUCCEEDED(hr)) hr = characteristics & MEDIASINK_FIXED_STREAMS ? MF_E_STREAMSINK_REMOVED : sink->AddStreamSink(id, nullptr, stream.put());
                    }
                }
                if (SUCCEEDED(hr)) hr = node->SetObject(stream.get());
            } else hr = MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED;
            if (FAILED(hr)) return hr;
            // 同一個媒體接收端只登記一次（啟用物件可能被多個輸出節點共用）。
            bool known = false;
            for (DWORD n = 0; n < pipe.sink_count && !known && SUCCEEDED(hr); ++n) hr = same_object(pipe.sinks[n].sink.get(), sink.get(), known);
            if (FAILED(hr)) return hr;
            if (known) continue;
            auto& entry = pipe.sinks[pipe.sink_count++];
            entry.sink.reset(sink.get());
            if (activate) {
                entry.activate.reset(activate.get());
                UINT32 keep = TRUE;
                entry.shutdown = SUCCEEDED(node->GetUINT32(MF_TOPONODE_NOSHUTDOWN_ON_REMOVE, &keep)) && !keep;
            }
        }
        return hr;
    }
    // 由完整拓撲建立節點、連線與來源清單，並訂閱來源與接收端事件。
    HRESULT build(IMFTopology *full, Pipeline& pipe, bool attach) {
        WORD count = 0;
        HRESULT hr = full->GetNodeCount(&count);
        if (FAILED(hr)) return hr;
        if (!count) return MF_E_TOPO_UNSUPPORTED;
        if (!pipe.nodes.allocate(count) || !pipe.sources.allocate(count)) return E_OUTOFMEMORY;
        Array<Ref<IMFTopologyNode>> nodes;
        if (!nodes.allocate(count)) return E_OUTOFMEMORY;
        for (WORD index = 0; index < count && SUCCEEDED(hr); ++index) {
            hr = full->GetNode(index, nodes[index].put());
            auto& node = pipe.nodes[pipe.node_count++];
            if (SUCCEEDED(hr)) hr = nodes[index]->GetNodeType(&node.type);
            if (SUCCEEDED(hr)) hr = nodes[index]->GetTopoNodeID(&node.id);
        }
        for (DWORD index = 0; index < count && SUCCEEDED(hr); ++index) {
            IMFTopologyNode *topology_node = nodes[index].get();
            auto& node = pipe.nodes[index];
            DWORD outputs = 0, inputs = 0;
            hr = topology_node->GetOutputCount(&outputs);
            if (SUCCEEDED(hr)) hr = topology_node->GetInputCount(&inputs);
            if (SUCCEEDED(hr) && (outputs > engine_links || inputs > engine_links)) hr = MF_E_TOPO_UNSUPPORTED;
            node.outputs = outputs;
            node.inputs = inputs;
            for (DWORD n = 0; n < outputs && SUCCEEDED(hr); ++n) {
                Ref<IMFTopologyNode> downstream;
                DWORD input = 0;
                hr = topology_node->GetOutput(n, downstream.put(), &input);
                if (SUCCEEDED(hr)) hr = find_node(pipe, downstream.get(), node.target[n]);
                if (SUCCEEDED(hr) && input >= engine_links) hr = MF_E_TOPO_UNSUPPORTED;
                node.target_input[n] = input;
            }
            if (FAILED(hr)) break;
            switch (node.type) {
            case MF_TOPOLOGY_SOURCESTREAM_NODE: {
                Ref<IMFMediaSource> source;
                Ref<IMFPresentationDescriptor> descriptor;
                Ref<IMFStreamDescriptor> stream;
                hr = topology_node->GetUnknown(MF_TOPONODE_SOURCE, __uuidof(IMFMediaSource), reinterpret_cast<void **>(source.put()));
                if (SUCCEEDED(hr)) hr = topology_node->GetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, __uuidof(IMFPresentationDescriptor), reinterpret_cast<void **>(descriptor.put()));
                if (SUCCEEDED(hr)) hr = topology_node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, __uuidof(IMFStreamDescriptor), reinterpret_cast<void **>(stream.put()));
                if (SUCCEEDED(hr)) hr = stream->GetStreamIdentifier(&node.stream_id);
                if (SUCCEEDED(hr) && outputs != 1) hr = MF_E_TOPO_UNSUPPORTED;
                bool same = false;
                DWORD slot = 0;
                for (; slot < pipe.source_count && SUCCEEDED(hr); ++slot) {
                    hr = same_object(pipe.sources[slot].source.get(), source.get(), same);
                    if (same) break;
                }
                if (FAILED(hr)) break;
                if (!same) {
                    slot = pipe.source_count++;
                    pipe.sources[slot].source.reset(source.get());
                    pipe.sources[slot].descriptor.reset(descriptor.get());
                }
                node.source = slot;
                break;
            }
            case MF_TOPOLOGY_TRANSFORM_NODE:
                hr = node_object(topology_node, node.transform);
                if (SUCCEEDED(hr)) {
                    for (DWORD n = 0; n < inputs && SUCCEEDED(hr); ++n) hr = transform_id(node.transform.get(), n, false, node.input_ids[n]);
                    for (DWORD n = 0; n < outputs && SUCCEEDED(hr); ++n) hr = transform_id(node.transform.get(), n, true, node.output_ids[n]);
                }
                if (SUCCEEDED(hr)) hr = node.transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
                if (hr == E_NOTIMPL) hr = S_OK;
                break;
            case MF_TOPOLOGY_TEE_NODE:
                if (inputs != 1) hr = MF_E_TOPO_UNSUPPORTED;
                break;
            case MF_TOPOLOGY_OUTPUT_NODE:
                hr = node_object(topology_node, node.sink);
                if (SUCCEEDED(hr)) hr = subscribe(node.sink.get());
                break;
            default:
                hr = MF_E_TOPO_UNSUPPORTED;
            }
        }
        for (DWORD n = 0; n < pipe.source_count && SUCCEEDED(hr); ++n) {
            // 拓撲沒有用到的串流取消選取。
            DWORD streams = 0;
            auto& source = pipe.sources[n];
            hr = source.descriptor->GetStreamDescriptorCount(&streams);
            for (DWORD k = 0; k < streams && SUCCEEDED(hr); ++k) {
                BOOL selected = FALSE;
                Ref<IMFStreamDescriptor> stream;
                DWORD id = 0;
                hr = source.descriptor->GetStreamDescriptorByIndex(k, &selected, stream.put());
                if (SUCCEEDED(hr)) hr = stream->GetStreamIdentifier(&id);
                bool used = false;
                for (DWORD m = 0; m < pipe.node_count && SUCCEEDED(hr); ++m)
                    used = used || (pipe.nodes[m].type == MF_TOPOLOGY_SOURCESTREAM_NODE && pipe.nodes[m].source == n && pipe.nodes[m].stream_id == id);
                if (SUCCEEDED(hr)) hr = used ? source.descriptor->SelectStream(k) : source.descriptor->DeselectStream(k);
            }
            if (SUCCEEDED(hr)) hr = subscribe(source.source.get());
        }
        // 排隊的拓撲在接續時才加入時鐘，避免接收端在目前拓撲播放中就開始要求樣本。
        // 已屬於目前管線的接收端（共用）已在時鐘上，不重設（執行中的渲染器會拒絕）。
        for (DWORD n = 0; attach && n < pipe.sink_count && SUCCEEDED(hr); ++n)
            if (!on_clock(pipe.sinks[n].sink.get())) hr = pipe.sinks[n].sink->SetPresentationClock(clock_.get());
        return hr;
    }
    // 接收端目前是否掛在本工作階段的時鐘上（以接收端回報的時鐘為準：共用、或被排隊管線保留在時鐘上的接收端都算）。
    bool on_clock(IMFMediaSink *sink) {
        Ref<IMFPresentationClock> current;
        bool same = false;
        if (clock_ && SUCCEEDED(sink->GetPresentationClock(current.put())) && current) same_object(current.get(), clock_.get(), same);
        return same;
    }
    // 載入拓撲成新的管線（失敗時不改變目前管線）。
    HRESULT load(DWORD flags, IMFTopology *partial, Pipeline **out, bool attach) {
        *out = nullptr;
        auto *pipe = static_cast<Pipeline *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Pipeline)));
        if (!pipe) return E_OUTOFMEMORY;
        new(pipe) Pipeline{};
        Ref<IMFTopology> working;
        HRESULT hr = MFCreateTopology(working.put());
        if (SUCCEEDED(hr)) hr = working->CloneFrom(partial);
        if (SUCCEEDED(hr)) hr = bind_outputs(working.get(), *pipe);
        if (SUCCEEDED(hr)) {
            if (flags & MFSESSION_SETTOPOLOGY_NORESOLUTION) pipe->topology.reset(working.get());
            else {
                Ref<IMFTopoLoader> loader;
                hr = MFCreateTopoLoader(loader.put());
                if (SUCCEEDED(hr)) hr = loader->Load(working.get(), pipe->topology.put(), nullptr);
            }
        }
        if (SUCCEEDED(hr)) hr = build(pipe->topology.get(), *pipe, attach);
        if (FAILED(hr)) {
            for (DWORD n = 0; attach && n < pipe->sink_count; ++n)
                if (pipe->sinks[n].sink && !sink_in_use(pipe->sinks[n].sink.get())) detach(pipe->sinks[n].sink.get());
            destroy(pipe);
            prune();
            return hr;
        }
        *out = pipe;
        return S_OK;
    }

    // ---- 樣本流動 ----
    bool deliver(EngineNode& node, DWORD output, IMFSample *sample) {
        auto& target = pipe_->nodes[node.target[output]].queue[node.target_input[output]];
        if (!target.push(sample)) {
            fail(E_OUTOFMEMORY);
            return false;
        }
        return true;
    }
    bool downstream_hungry(const EngineNode& node, DWORD output) const {
        return pipe_->nodes[node.target[output]].queue[node.target_input[output]].size() < queue_depth;
    }
    // 呼叫轉換的 ProcessOutput 一次；回傳是否產生了輸出（含串流格式變更的處理）。
    bool pull_transform(EngineNode& node, bool& need_input) {
        need_input = false;
        MFT_OUTPUT_DATA_BUFFER buffers[engine_links]{};
        for (DWORD n = 0; n < node.outputs; ++n) {
            buffers[n].dwStreamID = node.output_ids[n];
            MFT_OUTPUT_STREAM_INFO info{};
            HRESULT hr = node.transform->GetOutputStreamInfo(node.output_ids[n], &info);
            if (FAILED(hr)) { fail(hr); return false; }
            if (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) continue;
            Ref<IMFSample> sample;
            Ref<IMFMediaBuffer> buffer;
            hr = MFCreateSample(sample.put());
            if (SUCCEEDED(hr)) hr = MFCreateAlignedMemoryBuffer(info.cbSize ? info.cbSize : 1, info.cbAlignment ? info.cbAlignment - 1 : 0, buffer.put());
            if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.get());
            if (FAILED(hr)) {
                for (DWORD k = 0; k < n; ++k) if (buffers[k].pSample) buffers[k].pSample->Release();
                fail(hr);
                return false;
            }
            buffers[n].pSample = sample.get();
            sample.get()->AddRef();
        }
        DWORD status = 0;
        HRESULT hr = node.transform->ProcessOutput(0, node.outputs, buffers, &status);
        bool produced = false;
        for (DWORD n = 0; n < node.outputs; ++n) {
            if (buffers[n].pEvents) buffers[n].pEvents->Release();
            IMFSample *sample = buffers[n].pSample;
            if (!sample) continue;
            if (SUCCEEDED(hr) && !(buffers[n].dwStatus & MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE)) {
                DWORD length = 0;
                if (SUCCEEDED(sample->GetTotalLength(&length)) && length) {
                    if (!deliver(node, n, sample)) hr = E_OUTOFMEMORY;
                    produced = true;
                }
            }
            sample->Release();
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            need_input = true;
            return false;
        }
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            // 依轉換的第一個可用型別重新設定輸出。
            for (DWORD n = 0; n < node.outputs && SUCCEEDED(hr = S_OK); ++n) {
                Ref<IMFMediaType> type;
                hr = node.transform->GetOutputAvailableType(node.output_ids[n], 0, type.put());
                if (SUCCEEDED(hr)) hr = node.transform->SetOutputType(node.output_ids[n], type.get(), 0);
                if (FAILED(hr)) break;
            }
            if (FAILED(hr)) { fail(hr); return false; }
            return true;
        }
        if (FAILED(hr)) { fail(hr); return false; }
        return produced || (status & MFT_PROCESS_OUTPUT_STATUS_NEW_STREAMS) != 0;
    }
    bool pump_transform(EngineNode& node) {
        bool progress = false;
        for (DWORD n = 0; n < node.inputs; ++n) {
            auto& queue = node.queue[n];
            while (!queue.empty() && !node.blocked[n] && !node.input_ended[n]) {
                IMFSample *sample = queue.front();
                if (!sample) {
                    queue.pop();
                    node.input_ended[n] = true;
                    node.transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, node.input_ids[n]);
                    bool all = true;
                    for (DWORD k = 0; k < node.inputs; ++k) all = all && node.input_ended[k];
                    if (all) node.transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
                    progress = true;
                    break;
                }
                const HRESULT hr = node.transform->ProcessInput(node.input_ids[n], sample, 0);
                if (hr == MF_E_NOTACCEPTING) {
                    node.blocked[n] = true;
                    break;
                }
                queue.pop()->Release();
                if (FAILED(hr)) { fail(hr); return false; }
                progress = true;
            }
        }
        bool all_ended = node.inputs != 0;
        for (DWORD k = 0; k < node.inputs; ++k) all_ended = all_ended && node.input_ended[k];
        for (;;) {
            if (node.drained) break;
            bool wanted = all_ended;
            for (DWORD n = 0; n < node.outputs && !wanted; ++n) wanted = downstream_hungry(node, n);
            if (!wanted) break;
            bool need_input = false;
            const bool produced = pull_transform(node, need_input);
            if (phase_ == Phase::Failed) return false;
            if (produced) {
                progress = true;
                for (auto& blocked : node.blocked) blocked = false;  // 輸出後轉換可以再接受輸入
                continue;
            }
            if (need_input) {
                for (auto& blocked : node.blocked) blocked = false;
                if (all_ended) {
                    node.drained = true;
                    for (DWORD n = 0; n < node.outputs; ++n) deliver(node, n, nullptr);
                    progress = true;
                }
            }
            break;
        }
        return progress;
    }
    bool pump_node(EngineNode& node) {
        bool progress = false;
        switch (node.type) {
        case MF_TOPOLOGY_SOURCESTREAM_NODE:
            if (node.stream && !node.requested && !node.ended && downstream_hungry(node, 0)) {
                const HRESULT hr = node.stream->RequestSample(nullptr);
                if (FAILED(hr)) { fail(hr); return false; }
                node.requested = true;
            }
            break;
        case MF_TOPOLOGY_TEE_NODE:
            while (!node.queue[0].empty()) {
                bool room = true;
                for (DWORD n = 0; n < node.outputs; ++n) room = room && downstream_hungry(node, n);
                if (!room && node.queue[0].front()) break;
                IMFSample *sample = node.queue[0].pop();
                for (DWORD n = 0; n < node.outputs; ++n) deliver(node, n, sample);
                if (sample) sample->Release();
                progress = true;
            }
            break;
        case MF_TOPOLOGY_TRANSFORM_NODE:
            progress = pump_transform(node);
            break;
        case MF_TOPOLOGY_OUTPUT_NODE:
            while (!node.queue[0].empty() && !node.marker) {
                IMFSample *sample = node.queue[0].front();
                if (!sample) {
                    node.queue[0].pop();
                    node.marker = true;
                    const HRESULT hr = node.sink->PlaceMarker(MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr, nullptr);
                    if (FAILED(hr)) node.done = true;  // 不支援標記的接收端視為已完成
                    progress = true;
                    break;
                }
                if (!node.demand) break;
                --node.demand;
                node.queue[0].pop();
                const HRESULT hr = node.sink->ProcessSample(sample);
                sample->Release();
                if (FAILED(hr)) { fail(hr); return false; }
                progress = true;
            }
            break;
        default:
            break;
        }
        return progress;
    }
    void pump() {
        if (!pipe_ || phase_ != Phase::Running) return;
        for (bool progress = true; progress && phase_ == Phase::Running;) {
            progress = false;
            for (DWORD n = 0; n < pipe_->node_count && phase_ == Phase::Running; ++n) progress = pump_node(pipe_->nodes[n]) || progress;
        }
        if (phase_ != Phase::Running) return;
        bool finished = true;
        for (DWORD n = 0; n < pipe_->node_count; ++n)
            if (pipe_->nodes[n].type == MF_TOPOLOGY_OUTPUT_NODE) finished = finished && pipe_->nodes[n].done;
        if (!finished) return;
        if (queued_count_) { advance(); return; }
        if (upcoming_) return;   // 等應用程式以 SetTopology 排入下一段，再決定接續或結束
        phase_ = Phase::Ended;
        clock_->Stop();
        post(MESessionTopologyStatus, S_OK, pipe_->topology.get(), topology_ended);
        post(MESessionEnded, S_OK);
    }

    // ---- 命令 ----
    // 對每個來源發出命令，等待對應事件（MESourceStarted／Paused／Stopped）全部到齊。
    template<class Call> HRESULT issue(MediaEventType wait, Call call) {
        pending_ = 0;
        awaited_ = wait;
        for (DWORD n = 0; n < pipe_->source_count; ++n) {
            const HRESULT hr = call(pipe_->sources[n]);
            if (FAILED(hr)) {
                awaited_ = MEUnknown;
                return hr;
            }
            ++pending_;
        }
        return S_OK;
    }
    void complete_command() {
        const MediaEventType wait = awaited_;
        awaited_ = MEUnknown;
        if (wait == MESourceStarted) {
            const HRESULT hr = clock_->Start(resume_ ? PRESENTATION_CURRENT_POSITION : position_ + pipe_->offset);
            if (FAILED(hr)) {
                phase_ = Phase::Stopped;
                post(MESessionStarted, hr);
                return;
            }
            phase_ = Phase::Running;
            if (!announced_) {
                announced_ = true;
                post(MESessionTopologyStatus, S_OK, pipe_->topology.get(), topology_started);
            }
            post(MESessionStarted, S_OK);
            pump();
        } else if (wait == MESourcePaused) {
            clock_->Pause();
            phase_ = Phase::Paused;
            post(MESessionPaused, S_OK);
        } else if (wait == MESourceStopped) {
            MFCLOCK_STATE state{};
            if (SUCCEEDED(clock_->GetState(0, &state)) && (state == MFCLOCK_STATE_RUNNING || state == MFCLOCK_STATE_PAUSED)) clock_->Stop();
            flush_pipeline();
            phase_ = Phase::Stopped;
            post(MESessionStopped, S_OK);
        }
    }
    void finish_close() {
        clear_queue(true);
        release_pipeline(true);
        phase_ = Phase::Closed;
        post(MESessionClosed, S_OK);
    }
    // 目前拓撲完成：接續排隊的下一個拓撲。與舊拓撲共用的接收端沿用尚未用掉的樣本要求；舊拓撲其餘的接收端依旗標關閉或離開時鐘，
    // 新拓撲的接收端此時才加入時鐘（時鐘執行中，宿主會送出 OnClockStart，接收端開始要求樣本）。
    // 來源從頭啟動，時鐘繼續執行；樣本時間加上前一段的結束時間。
    void advance() {
        Pipeline *next = queued_[0];
        for (DWORD n = 1; n < queued_count_; ++n) queued_[n - 1] = queued_[n];
        queued_[--queued_count_] = nullptr;
        Pipeline *old = pipe_;
        const LONGLONG offset = old->end > old->offset ? old->end : old->offset;
        post(MESessionTopologyStatus, S_OK, old->topology.get(), topology_ended);
        pipe_ = next;
        ++generation_;
        carry_demand(old);
        // 已在時鐘上的接收端（與舊管線共用、或被排隊管線保留）不重設，只有新的接收端需要加入；在放開舊管線前處理。
        HRESULT hr = S_OK;
        for (DWORD n = 0; n < pipe_->sink_count && SUCCEEDED(hr); ++n)
            if (!on_clock(pipe_->sinks[n].sink.get())) hr = pipe_->sinks[n].sink->SetPresentationClock(clock_.get());
        retire(old, true);
        pipe_->offset = pipe_->end = offset;
        post(MESessionTopologyStatus, S_OK, pipe_->topology.get(), topology_ready);
        post(MESessionNotifyPresentationTime, S_OK);
        PROPVARIANT start;
        PropVariantInit(&start);
        start.vt = VT_I8;
        for (DWORD n = 0; n < pipe_->source_count && SUCCEEDED(hr); ++n)
            hr = pipe_->sources[n].source->Start(pipe_->sources[n].descriptor.get(), &engine_null_guid, &start);
        if (FAILED(hr)) { fail(hr); return; }
        announced_ = true;
        post(MESessionTopologyStatus, S_OK, pipe_->topology.get(), topology_started);
        // 新拓撲的來源串流以 MENewStream／MEUpdatedStream 送出後開始拉取樣本（on_source_event 在執行中時呼叫 pump）。
        pump();
    }

public:
    SessionEngine() { InitializeCriticalSection(&lock_); }
    ~SessionEngine() {
        clear_queue(false);
        release_pipeline(false);
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize(IUnknown *session) {
        Ref<IMFMediaSession> media_session;
        Ref<IMFClock> clock;
        HRESULT hr = media_session.query(session);
        if (SUCCEEDED(hr)) hr = media_session->GetClock(clock.put());
        if (SUCCEEDED(hr)) hr = clock_.query(clock.get());
        if (SUCCEEDED(hr)) session_.reset(session);
        return hr;
    }
    // EngineEvents 回呼：依產生器身分找出目前管線中的角色。回傳 false 表示停止訂閱。
    bool on_event(EngineEvents *listener, IMFMediaEvent *event) {
        Lock lock(lock_);
        if (shutdown_) return false;
        MediaEventType type = MEUnknown;
        HRESULT status = S_OK;
        PROPVARIANT value;
        PropVariantInit(&value);
        event->GetType(&type);
        event->GetStatus(&status);
        event->GetValue(&value);
        IUnknown *identity = listener->identity();
        bool keep = true;
        if (pipe_) {
            bool handled = false;
            for (DWORD n = 0; n < pipe_->source_count && !handled; ++n) {
                bool same = false;
                same_object(pipe_->sources[n].source.get(), identity, same);
                if (!same) continue;
                handled = true;
                on_source_event(n, type, status, value);
            }
            for (DWORD n = 0; n < pipe_->node_count && !handled; ++n) {
                auto& node = pipe_->nodes[n];
                bool same = false;
                if (node.type == MF_TOPOLOGY_SOURCESTREAM_NODE) same_object(node.stream.get(), identity, same);
                else if (node.type == MF_TOPOLOGY_OUTPUT_NODE) same_object(node.sink.get(), identity, same);
                if (!same) continue;
                handled = true;
                if (node.type == MF_TOPOLOGY_SOURCESTREAM_NODE) on_stream_event(node, type, status, value);
                else on_sink_event(node, type, status);
            }
        }
        // 只屬於排隊管線的接收端（仍在時鐘上，等後面的拓撲）：樣本要求記在第一個使用它的排隊管線。
        if (!handled_by_current(identity) && type == MEStreamSinkRequestSample && SUCCEEDED(status))
            for (DWORD q = 0; q < queued_count_; ++q)
                if (EngineNode *node = find_output(queued_[q], identity)) { ++node->demand; break; }
        PropVariantClear(&value);
        if (!known_identity(identity)) keep = false;   // 已移除的拓撲：停止重新訂閱
        if (!keep) forget(listener);
        return keep;
    }
    void forget(EngineEvents *listener) {
        for (auto& slot : listeners_)
            if (slot == listener) slot = nullptr;
    }
    void lost(EngineEvents *listener) {
        Lock lock(lock_);
        forget(listener);
    }
    void on_source_event(DWORD index, MediaEventType type, HRESULT status, const PROPVARIANT& value) {
        if (type == MENewStream || type == MEUpdatedStream) {
            Ref<IMFMediaStream> stream;
            Ref<IMFStreamDescriptor> descriptor;
            DWORD id = 0;
            HRESULT hr = value.vt == VT_UNKNOWN && value.punkVal ? stream.query(value.punkVal) : E_INVALIDARG;
            if (SUCCEEDED(hr)) hr = stream->GetStreamDescriptor(descriptor.put());
            if (SUCCEEDED(hr)) hr = descriptor->GetStreamIdentifier(&id);
            for (DWORD n = 0; n < pipe_->node_count && SUCCEEDED(hr); ++n) {
                auto& node = pipe_->nodes[n];
                if (node.type != MF_TOPOLOGY_SOURCESTREAM_NODE || node.source != index || node.stream_id != id) continue;
                node.stream.reset(stream.get());
                node.requested = node.ended = false;
                hr = subscribe(stream.get());
            }
            if (FAILED(hr)) fail(hr);
            else if (phase_ == Phase::Running && awaited_ == MEUnknown) pump();   // 接續的拓撲：接收端的要求可能已先到
            return;
        }
        if (type == MENewPresentation) {
            // 轉送給應用程式（值為下一段的呈現描述）。
            Ref<IMFPresentationDescriptor> descriptor;
            if (value.vt == VT_UNKNOWN && value.punkVal && SUCCEEDED(descriptor.query(value.punkVal)))
                upcoming_ = true, post(MENewPresentation, status, descriptor.get());
            return;
        }
        const bool started = type == MESourceStarted || type == MESourceSeeked;
        if ((started && awaited_ == MESourceStarted) || (type == MESourcePaused && awaited_ == MESourcePaused) ||
            (type == MESourceStopped && awaited_ == MESourceStopped)) {
            if (FAILED(status)) {
                const MediaEventType wait = awaited_;
                awaited_ = MEUnknown;
                phase_ = wait == MESourcePaused ? Phase::Running : Phase::Stopped;
                post(wait == MESourceStarted ? MESessionStarted : wait == MESourcePaused ? MESessionPaused : MESessionStopped, status);
                return;
            }
            if (pending_ && !--pending_) complete_command();
            return;
        }
        if (started && awaited_ == MEUnknown && phase_ == Phase::Running) {
            if (FAILED(status)) fail(status);
            else pump();
            return;
        }
        if (type == MEError || (FAILED(status) && type != MEEndOfPresentation)) fail(FAILED(status) ? status : E_FAIL);
    }
    void on_stream_event(EngineNode& node, MediaEventType type, HRESULT status, const PROPVARIANT& value) {
        if (FAILED(status)) { fail(status); return; }
        if (type == MEMediaSample) {
            node.requested = false;
            Ref<IMFSample> sample;
            if (value.vt == VT_UNKNOWN && value.punkVal && SUCCEEDED(sample.query(value.punkVal))) {
                LONGLONG time = 0, duration = 0;
                if (SUCCEEDED(sample->GetSampleTime(&time))) {
                    if (pipe_->offset) sample->SetSampleTime(time += pipe_->offset);
                    if (FAILED(sample->GetSampleDuration(&duration))) duration = 0;
                    if (time + duration > pipe_->end) pipe_->end = time + duration;
                }
                deliver(node, 0, sample.get());
            }
            pump();
        } else if (type == MEEndOfStream) {
            node.requested = false;
            if (!node.ended) {
                node.ended = true;
                deliver(node, 0, nullptr);
            }
            pump();
        } else if (type == MEStreamTick) {
            node.requested = false;
            pump();
        } else if (type == MEError) fail(E_FAIL);
    }
    void on_sink_event(EngineNode& node, MediaEventType type, HRESULT status) {
        if (FAILED(status) && type != MEStreamSinkMarker) { fail(status); return; }
        if (type == MEStreamSinkRequestSample) {
            ++node.demand;
            pump();
        } else if (type == MEStreamSinkMarker && node.marker) {
            node.done = true;
            pump();
        } else if (type == MEError) fail(E_FAIL);
    }
    void on_finalized(DWORD generation, DWORD index, IMFAsyncResult *result) {
        Lock lock(lock_);
        if (shutdown_ || generation != generation_ || !pipe_ || index >= pipe_->sink_count || phase_ != Phase::Closing) return;
        Ref<IMFFinalizableMediaSink> sink;
        if (SUCCEEDED(sink.query(pipe_->sinks[index].sink.get()))) sink->EndFinalize(result);
        if (finalizing_ && !--finalizing_) finish_close();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown) return E_NOINTERFACE;
        *out = static_cast<IUnknown *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    HRESULT STDMETHODCALLTYPE SetTopology(DWORD flags, IMFTopology *topology) override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (!topology) return E_POINTER;
        // 播放中（含啟動、暫停中）且未要求立即取代：排在目前拓撲之後。
        const bool playing = pipe_ && (phase_ == Phase::Starting || phase_ == Phase::Running || phase_ == Phase::Pausing || phase_ == Phase::Paused);
        const bool queue = playing && !(flags & (MFSESSION_SETTOPOLOGY_IMMEDIATE | MFSESSION_SETTOPOLOGY_CLEAR_CURRENT));
        if (queue && queued_count_ == engine_queued) {
            post(MESessionTopologySet, MF_E_INVALIDREQUEST, topology);
            return S_OK;
        }
        Pipeline *next = nullptr;
        const HRESULT hr = load(flags, topology, &next, !queue);
        if (FAILED(hr)) {
            // CLEAR_CURRENT 不論載入成敗都清除排隊（宿主轉送時已同步清除它的排隊紀錄）。
            if (flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT) clear_queue(true);
            post(MESessionTopologySet, hr, topology);
            upcoming_ = false;
            pump();
            return S_OK;
        }
        upcoming_ = false;
        if (queue) {
            queued_[queued_count_++] = next;
            post(MESessionTopologySet, S_OK, next->topology.get());
            pump();   // 目前拓撲可能已播完，正在等這一段
            return S_OK;
        }
        MFCLOCK_STATE state{};
        if (SUCCEEDED(clock_->GetState(0, &state)) && (state == MFCLOCK_STATE_RUNNING || state == MFCLOCK_STATE_PAUSED)) clock_->Stop();
        // 先登錄新管線，retire／clear_queue 判斷接收端是否仍被使用時才算得到新拓撲。
        Pipeline *old = pipe_;
        pipe_ = next;
        ++generation_;
        if (flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT) clear_queue(true);
        retire(old, true);
        phase_ = Phase::Stopped;
        awaited_ = MEUnknown;
        announced_ = false;
        post(MESessionTopologySet, S_OK, pipe_->topology.get());
        post(MESessionCapabilitiesChanged, S_OK);
        post(MESessionTopologyStatus, S_OK, pipe_->topology.get(), topology_ready);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Start(DWORD has_position, LONGLONG position) override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (!pipe_ || phase_ == Phase::Closing || phase_ == Phase::Closed || awaited_ != MEUnknown) {
            post(MESessionStarted, MF_E_INVALIDREQUEST);
            return S_OK;
        }
        if (phase_ == Phase::Running && !has_position) {
            post(MESessionStarted, S_OK);
            return S_OK;
        }
        resume_ = phase_ == Phase::Paused && !has_position;
        if (!resume_) {
            flush_pipeline();
            upcoming_ = false;
        }
        position_ = has_position ? position : 0;
        const Phase previous = phase_;
        phase_ = Phase::Starting;
        PROPVARIANT start;
        PropVariantInit(&start);
        if (has_position) {
            start.vt = VT_I8;
            start.hVal.QuadPart = position;
        }
        const HRESULT hr = issue(MESourceStarted, [&](EngineSource& source) {
            return source.source->Start(source.descriptor.get(), &engine_null_guid, &start);
        });
        if (FAILED(hr)) {
            phase_ = previous == Phase::Paused ? Phase::Paused : Phase::Stopped;
            post(MESessionStarted, hr);
        } else if (!pending_) complete_command();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (!pipe_ || phase_ != Phase::Running || awaited_ != MEUnknown) {
            post(MESessionPaused, MF_E_INVALIDREQUEST);
            return S_OK;
        }
        phase_ = Phase::Pausing;
        const HRESULT hr = issue(MESourcePaused, [](EngineSource& source) { return source.source->Pause(); });
        if (FAILED(hr)) {
            phase_ = Phase::Running;
            post(MESessionPaused, hr);
        } else if (!pending_) complete_command();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (!pipe_ || phase_ == Phase::Closing || phase_ == Phase::Closed || awaited_ != MEUnknown) {
            post(MESessionStopped, pipe_ ? MF_E_INVALIDREQUEST : S_OK);
            return S_OK;
        }
        if (phase_ == Phase::Stopped || phase_ == Phase::Idle) {
            post(MESessionStopped, S_OK);
            return S_OK;
        }
        phase_ = Phase::Stopping;
        const HRESULT hr = issue(MESourceStopped, [](EngineSource& source) { return source.source->Stop(); });
        if (FAILED(hr)) {
            awaited_ = MESourceStopped;
            complete_command();
        } else if (!pending_) complete_command();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (phase_ == Phase::Closing || phase_ == Phase::Closed) return S_OK;
        if (!pipe_) {
            phase_ = Phase::Closed;
            post(MESessionClosed, S_OK);
            return S_OK;
        }
        const bool active = phase_ != Phase::Stopped && phase_ != Phase::Idle && phase_ != Phase::Ended;
        awaited_ = MEUnknown;
        phase_ = Phase::Closing;
        MFCLOCK_STATE state{};
        if (SUCCEEDED(clock_->GetState(0, &state)) && (state == MFCLOCK_STATE_RUNNING || state == MFCLOCK_STATE_PAUSED)) clock_->Stop();
        if (active)
            for (DWORD n = 0; n < pipe_->source_count; ++n) pipe_->sources[n].source->Stop();
        finalizing_ = 0;
        for (DWORD n = 0; n < pipe_->sink_count; ++n) {
            Ref<IMFFinalizableMediaSink> sink;
            if (FAILED(sink.query(pipe_->sinks[n].sink.get()))) continue;
            auto *done = make<FinalizeDone>(this, generation_, n);
            if (!done) continue;
            if (SUCCEEDED(sink->BeginFinalize(done, nullptr))) ++finalizing_;
            done->Release();
        }
        if (!finalizing_) finish_close();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Ref<IUnknown> session;
        {
            Lock lock(lock_);
            if (shutdown_) return S_OK;
            shutdown_ = true;
            clear_queue(phase_ != Phase::Closed);
            release_pipeline(phase_ != Phase::Closed);
            clock_.reset();
            session.reset(session_.get());
            session_.reset();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ClearTopologies() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        clear_queue(true);
        post(MESessionTopologiesCleared, S_OK);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Reset() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        // 宿主回到快速路徑前呼叫：停止共用的呈現時鐘，避免快速路徑接手時時鐘仍在執行。
        MFCLOCK_STATE state{};
        if (clock_ && SUCCEEDED(clock_->GetState(0, &state)) && (state == MFCLOCK_STATE_RUNNING || state == MFCLOCK_STATE_PAUSED)) clock_->Stop();
        clear_queue(true);
        release_pipeline(true);
        phase_ = Phase::Idle;
        awaited_ = MEUnknown;
        return S_OK;
    }
};

EngineEvents::EngineEvents(SessionEngine *engine, IMFMediaEventGenerator *generator, IUnknown *identity) : engine_(engine) {
    engine_->AddRef();
    generator_.reset(generator);
    identity_.reset(identity);
}
EngineEvents::~EngineEvents() { engine_->Release(); }
HRESULT STDMETHODCALLTYPE EngineEvents::Invoke(IMFAsyncResult *result) {
    Ref<IMFMediaEvent> event;
    if (FAILED(generator_->EndGetEvent(result, event.put())) || !event) {
        engine_->lost(this);
        return S_OK;
    }
    // 事件處理期間保持本物件存活（重新訂閱失敗時由引擎移除登記）。
    AddRef();
    if (engine_->on_event(this, event.get()) && FAILED(arm())) engine_->lost(this);
    Release();
    return S_OK;
}

FinalizeDone::FinalizeDone(SessionEngine *engine, DWORD generation, DWORD index) : engine_(engine), generation_(generation), index_(index) {
    engine_->AddRef();
}
FinalizeDone::~FinalizeDone() { engine_->Release(); }
HRESULT STDMETHODCALLTYPE FinalizeDone::Invoke(IMFAsyncResult *result) {
    engine_->on_finalized(generation_, index_, result);
    return S_OK;
}
}  // namespace

// 宿主媒體工作階段第一次遇到快速路徑無法處理的拓撲時呼叫（windows_media_foundation.cpp 的 MS_SetTopology 前置處理）。
extern "C" HRESULT WINAPI CreateSessionEngine(IUnknown *session, ISessionEngine **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!session) return E_POINTER;
    auto *engine = make<SessionEngine>();
    if (!engine) return E_OUTOFMEMORY;
    const HRESULT hr = engine->initialize(session);
    if (FAILED(hr)) {
        engine->Release();
        return hr;
    }
    *out = engine;
    return S_OK;
}
