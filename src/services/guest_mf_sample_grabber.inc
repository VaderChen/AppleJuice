// 取樣器接收端（MFCreateSampleGrabberSinkActivate 的 ActivateObject）。宿主工作階段的快速路徑直接呼叫取樣器回呼，
// 由客體工作階段引擎執行的拓撲（含轉換節點、客體來源等）則需要真正的媒體接收端：宿主的 V_ActivateObject 以啟用物件、
// 媒體型別與回呼呼叫 CreateSampleGrabberFromActivate。單一串流（識別碼 0），樣本依呈現時鐘送交
// IMFSampleGrabberSinkCallback::OnProcessSample（MF_SAMPLEGRABBERSINK_IGNORE_CLOCK 為非零時收到即送交）；
// 標記排在樣本之後依序回報。
// 限制：不支援 MF_SAMPLEGRABBERSINK_SAMPLE_TIME_OFFSET 與 IMFSampleGrabberSinkCallback2（GUID 未經核對）；不支援預先載入。
#ifndef PRESENTATION_CURRENT_POSITION
#define PRESENTATION_CURRENT_POSITION 0x7fffffffffffffffLL
#endif
namespace {
constexpr DWORD grabber_requests = 4;      // 開始時要求的樣本數（每送交一個再要求一個）
constexpr LONGLONG grabber_early = 50000;  // 提早 5 ms 內的樣本直接送交

class SampleGrabberSink final : public IMFMediaSink, public IMFClockStateSink, public IMFStreamSink, public IMFMediaTypeHandler {
    // 待送交項目：sample 為 NULL 時是標記（context 為標記內容）。
    struct Item {
        IMFSample *sample;
        PROPVARIANT context;
        Item *next;
    };
    class Timer final : public IMFAsyncCallback {
        Lifetime life_;
        Ref<SampleGrabberSink> sink_;
    public:
        explicit Timer(SampleGrabberSink *sink) : sink_(sink) {}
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
        HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *) override {
            sink_->timer_fired();
            return S_OK;
        }
    };

    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IMFSampleGrabberSinkCallback> callback_;
    Ref<IMFMediaType> type_;
    Ref<IMFMediaEventQueue> events_;
    Ref<IMFPresentationClock> clock_;
    GUID major_{};
    Item *head_{}, *tail_{};
    MFCLOCK_STATE state_{MFCLOCK_STATE_INVALID};
    MFWORKITEM_KEY timer_key_{};
    DWORD outstanding_{};   // 已送出、尚未收到樣本的要求數
    float rate_{1.0f};
    bool ignore_clock_{}, scheduled_{}, shutdown_{}, delivering_{};

    HRESULT check() const { return shutdown_ ? MF_E_SHUTDOWN : S_OK; }
    void request(DWORD count) {
        for (DWORD n = 0; n < count; ++n)
            if (SUCCEEDED(events_->QueueEventParamVar(MEStreamSinkRequestSample, no_extension, S_OK, nullptr))) ++outstanding_;
    }
    // 佇列清空後（開始、跳轉、Flush 之後）把要求補到固定額度。
    void top_up() {
        if (!head_ && outstanding_ < grabber_requests) request(grabber_requests - outstanding_);
    }
    bool push(IMFSample *sample, const PROPVARIANT *context) {
        auto *item = static_cast<Item *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Item)));
        if (!item) return false;
        PropVariantInit(&item->context);
        if (context && FAILED(PropVariantCopy(&item->context, context))) {
            HeapFree(GetProcessHeap(), 0, item);
            return false;
        }
        item->sample = sample;
        if (sample) sample->AddRef();
        if (tail_) tail_->next = item; else head_ = item;
        tail_ = item;
        return true;
    }
    Item *pop() {
        Item *item = head_;
        if (item) {
            head_ = item->next;
            if (!head_) tail_ = nullptr;
        }
        return item;
    }
    static void free_item(Item *item) {
        if (item->sample) item->sample->Release();
        PropVariantClear(&item->context);
        HeapFree(GetProcessHeap(), 0, item);
    }
    // 丟棄待送交的樣本；標記以 E_ABORT 回報。
    void discard() {
        while (Item *item = pop()) {
            if (!item->sample) events_->QueueEventParamVar(MEStreamSinkMarker, no_extension, E_ABORT, &item->context);
            free_item(item);
        }
    }
    void cancel_timer() {
        if (scheduled_) {
            MFCancelWorkItem(timer_key_);
            scheduled_ = false;
        }
    }
    HRESULT deliver(IMFSample *sample) {
        Ref<IMFMediaBuffer> buffer;
        LONGLONG time = 0, duration = 0;
        DWORD flags = 0, length = 0;
        BYTE *data = nullptr;
        HRESULT hr = sample->ConvertToContiguousBuffer(buffer.put());
        if (FAILED(sample->GetSampleTime(&time))) time = 0;
        if (FAILED(sample->GetSampleDuration(&duration))) duration = 0;
        if (FAILED(sample->GetSampleFlags(&flags))) flags = 0;
        if (SUCCEEDED(hr)) hr = buffer->Lock(&data, nullptr, &length);
        if (FAILED(hr)) return hr;
        hr = callback_->OnProcessSample(major_, flags, time, duration, data, length);
        buffer->Unlock();
        return hr;
    }
    // 依呈現時鐘送交到期的樣本與其後的標記；未到期時排定計時器。同一時間只有一個送交迴圈。
    void drain() {
        for (;;) {
            Ref<IMFSample> sample;
            {
                Lock lock(lock_);
                if (shutdown_ || delivering_ || state_ != MFCLOCK_STATE_RUNNING || !head_) return;
                if (!head_->sample) {
                    Item *item = pop();
                    events_->QueueEventParamVar(MEStreamSinkMarker, no_extension, S_OK, &item->context);
                    free_item(item);
                    continue;
                }
                if (!ignore_clock_) {
                    LONGLONG due = 0;
                    MFTIME now = 0;
                    const float speed = rate_ < 0 ? -rate_ : rate_;
                    if (speed > 0 && SUCCEEDED(head_->sample->GetSampleTime(&due)) && clock_ && SUCCEEDED(clock_->GetTime(&now)) &&
                        due > now + grabber_early) {
                        if (scheduled_) return;
                        auto *timer = make<Timer>(this);
                        if (!timer) return;
                        // 呈現時間差依時鐘速率換算成實際等待的毫秒數。
                        const LONGLONG wait = static_cast<LONGLONG>(static_cast<double>(due - now) / (10000.0 * speed));
                        Ref<IMFAsyncResult> result;
                        HRESULT hr = MFCreateAsyncResult(nullptr, timer, nullptr, result.put());
                        if (SUCCEEDED(hr)) hr = MFScheduleWorkItemEx(result.get(), -(wait > 0 ? wait : 1), &timer_key_);
                        timer->Release();
                        if (SUCCEEDED(hr)) scheduled_ = true;
                        return;
                    }
                }
                Item *item = pop();
                sample.reset(item->sample);
                free_item(item);
                delivering_ = true;
            }
            const HRESULT hr = deliver(sample.get());
            Lock lock(lock_);
            delivering_ = false;
            if (shutdown_) return;
            if (FAILED(hr)) events_->QueueEventParamVar(MEError, no_extension, hr, nullptr);
            else request(1);
        }
    }
    void timer_fired() {
        {
            Lock lock(lock_);
            scheduled_ = false;
        }
        drain();
    }
    HRESULT media_type_matches(IMFMediaType *type) const {
        GUID major{}, subtype{}, wanted{};
        if (FAILED(type->GetMajorType(&major)) || major != major_) return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(type_->GetGUID(MF_MT_SUBTYPE, &wanted)) && (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != wanted))
            return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }

public:
    SampleGrabberSink() { InitializeCriticalSection(&lock_); }
    ~SampleGrabberSink() {
        while (Item *item = pop()) free_item(item);
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize(IMFActivate *activate, IMFMediaType *type, IMFSampleGrabberSinkCallback *callback) {
        if (!type || !callback) return E_POINTER;
        callback_.reset(callback);
        HRESULT hr = MFCreateMediaType(type_.put());
        if (SUCCEEDED(hr)) hr = type->CopyAllItems(type_.get());
        if (SUCCEEDED(hr)) hr = type_->GetMajorType(&major_);
        if (SUCCEEDED(hr)) hr = MFCreateEventQueue(events_.put());
        UINT32 ignore = 0;
        if (SUCCEEDED(hr) && activate && SUCCEEDED(activate->GetUINT32(MF_SAMPLEGRABBERSINK_IGNORE_CLOCK, &ignore))) ignore_clock_ = ignore != 0;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFMediaSink)) *out = static_cast<IMFMediaSink *>(this);
        else if (iid == __uuidof(IMFClockStateSink)) *out = static_cast<IMFClockStateSink *>(this);
        else if (iid == __uuidof(IMFStreamSink) || iid == __uuidof(IMFMediaEventGenerator)) *out = static_cast<IMFStreamSink *>(this);
        else if (iid == __uuidof(IMFMediaTypeHandler)) *out = static_cast<IMFMediaTypeHandler *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    // ---- IMFMediaSink ----
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        const HRESULT hr = check();
        if (SUCCEEDED(hr)) *out = MEDIASINK_FIXED_STREAMS;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD, IMFMediaType *, IMFStreamSink **) override {
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : MF_E_STREAMSINKS_FIXED;
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD) override {
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : MF_E_STREAMSINKS_FIXED;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        const HRESULT hr = check();
        if (SUCCEEDED(hr)) *out = 1;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(DWORD index, IMFStreamSink **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        HRESULT hr = check();
        if (SUCCEEDED(hr) && index) hr = MF_E_INVALIDINDEX;
        if (SUCCEEDED(hr)) *out = static_cast<IMFStreamSink *>(this), AddRef();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(DWORD id, IMFStreamSink **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        HRESULT hr = check();
        if (SUCCEEDED(hr) && id) hr = MF_E_INVALIDSTREAMNUMBER;
        if (SUCCEEDED(hr)) *out = static_cast<IMFStreamSink *>(this), AddRef();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock *clock) override {
        Ref<IMFPresentationClock> previous;
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            if (clock == clock_.get()) return S_OK;
            previous.reset(clock_.get());
            if (clock) {
                const HRESULT added = clock->AddClockStateSink(static_cast<IMFClockStateSink *>(this));
                if (FAILED(added)) return added;
            }
            clock_.reset(clock);
        }
        if (previous) previous->RemoveClockStateSink(static_cast<IMFClockStateSink *>(this));
        return callback_->OnSetPresentationClock(clock);
    }
    HRESULT STDMETHODCALLTYPE GetPresentationClock(IMFPresentationClock **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        HRESULT hr = check();
        if (SUCCEEDED(hr) && !clock_) hr = MF_E_NO_CLOCK;
        if (SUCCEEDED(hr)) *out = clock_.get(), clock_.get()->AddRef();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Ref<IMFPresentationClock> clock;
        {
            Lock lock(lock_);
            if (shutdown_) return MF_E_SHUTDOWN;
            shutdown_ = true;
            cancel_timer();
            while (Item *item = pop()) free_item(item);
            clock.reset(clock_.get());
            clock_.reset();
            events_->Shutdown();
        }
        if (clock) clock->RemoveClockStateSink(static_cast<IMFClockStateSink *>(this));
        return callback_->OnShutdown();
    }

    // ---- IMFClockStateSink ----
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME system, LONGLONG offset) override {
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            // 從停止或新位置開始：之前排入的樣本作廢，要求補回固定額度。
            if (offset != PRESENTATION_CURRENT_POSITION) { cancel_timer(); discard(); }
            state_ = MFCLOCK_STATE_RUNNING;
            events_->QueueEventParamVar(MEStreamSinkStarted, no_extension, S_OK, nullptr);
            top_up();
        }
        const HRESULT hr = callback_->OnClockStart(system, offset);
        drain();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME system) override {
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            cancel_timer();
            discard();
            outstanding_ = 0;   // 停止後先前的要求作廢，下次開始時由 top_up 重新要求（與 Flush 相同）
            state_ = MFCLOCK_STATE_STOPPED;
            events_->QueueEventParamVar(MEStreamSinkStopped, no_extension, S_OK, nullptr);
        }
        return callback_->OnClockStop(system);
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME system) override {
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            cancel_timer();
            state_ = MFCLOCK_STATE_PAUSED;
            events_->QueueEventParamVar(MEStreamSinkPaused, no_extension, S_OK, nullptr);
        }
        return callback_->OnClockPause(system);
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME system) override {
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            state_ = MFCLOCK_STATE_RUNNING;
            events_->QueueEventParamVar(MEStreamSinkStarted, no_extension, S_OK, nullptr);
            top_up();
        }
        const HRESULT hr = callback_->OnClockRestart(system);
        drain();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME system, float rate) override {
        {
            Lock lock(lock_);
            const HRESULT hr = check();
            if (FAILED(hr)) return hr;
            PROPVARIANT value;
            PropVariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = rate;
            events_->QueueEventParamVar(MEStreamSinkRateChanged, no_extension, S_OK, &value);
            rate_ = rate;
            cancel_timer();   // 依新速率重新排定
        }
        const HRESULT hr = callback_->OnClockSetRate(system, rate);
        drain();
        return hr;
    }

    // ---- IMFMediaEventGenerator（串流接收端） ----
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent **out) override {
        Ref<IMFMediaEventQueue> events;
        { Lock lock(lock_); events.reset(events_.get()); }
        return events->GetEvent(flags, out);
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override {
        return events_->BeginGetEvent(callback, state);
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **out) override {
        return events_->EndGetEvent(result, out);
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT *value) override {
        return events_->QueueEventParamVar(type, extended, status, value);
    }

    // ---- IMFStreamSink ----
    HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (shutdown_) return MF_E_STREAMSINK_REMOVED;
        *out = static_cast<IMFMediaSink *>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (shutdown_) return MF_E_STREAMSINK_REMOVED;
        *out = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (shutdown_) return MF_E_STREAMSINK_REMOVED;
        *out = static_cast<IMFMediaTypeHandler *>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample *sample) override {
        if (!sample) return E_POINTER;
        {
            Lock lock(lock_);
            if (shutdown_) return MF_E_STREAMSINK_REMOVED;
            if (state_ != MFCLOCK_STATE_RUNNING && state_ != MFCLOCK_STATE_PAUSED) return MF_E_INVALIDREQUEST;
            if (!push(sample, nullptr)) return E_OUTOFMEMORY;
            if (outstanding_) --outstanding_;
        }
        drain();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT *, const PROPVARIANT *context) override {
        if (type < MFSTREAMSINK_MARKER_DEFAULT || type > MFSTREAMSINK_MARKER_EVENT) return E_INVALIDARG;
        {
            Lock lock(lock_);
            if (shutdown_) return MF_E_STREAMSINK_REMOVED;
            if (!push(nullptr, context)) return E_OUTOFMEMORY;
        }
        drain();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Flush() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_STREAMSINK_REMOVED;
        cancel_timer();
        discard();
        outstanding_ = 0;   // 工作階段 Flush 後也放棄先前的要求，下次開始時重新要求
        return S_OK;
    }

    // ---- IMFMediaTypeHandler ----
    HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(IMFMediaType *type, IMFMediaType **closest) override {
        if (closest) *closest = nullptr;
        if (!type) return E_POINTER;
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : media_type_matches(type);
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        const HRESULT hr = check();
        if (SUCCEEDED(hr)) *out = 1;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD index, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        HRESULT hr = check();
        if (SUCCEEDED(hr) && index) hr = MF_E_NO_MORE_TYPES;
        if (SUCCEEDED(hr)) *out = type_.get(), type_.get()->AddRef();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType *type) override {
        if (!type) return E_POINTER;
        Lock lock(lock_);
        HRESULT hr = check();
        if (SUCCEEDED(hr)) hr = media_type_matches(type);
        if (SUCCEEDED(hr)) {
            Ref<IMFMediaType> copy;
            hr = MFCreateMediaType(copy.put());
            if (SUCCEEDED(hr)) hr = type->CopyAllItems(copy.get());
            if (SUCCEEDED(hr)) type_.reset(copy.get());
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        const HRESULT hr = check();
        if (SUCCEEDED(hr)) *out = type_.get(), type_.get()->AddRef();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetMajorType(GUID *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        const HRESULT hr = check();
        if (SUCCEEDED(hr)) *out = major_;
        return hr;
    }
};
}  // namespace

// 宿主 V_ActivateObject（取樣器啟用物件，identifier 4）呼叫：activate 為啟用物件本身（讀取 MF_SAMPLEGRABBERSINK_IGNORE_CLOCK）。
extern "C" HRESULT WINAPI CreateSampleGrabberFromActivate(IMFActivate *activate, IMFMediaType *type,
                                                          IMFSampleGrabberSinkCallback *callback, IMFMediaSink **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto *sink = make<SampleGrabberSink>();
    if (!sink) return E_OUTOFMEMORY;
    const HRESULT hr = sink->initialize(activate, type, callback);
    if (FAILED(hr)) { sink->Release(); return hr; }
    *out = sink;
    return S_OK;
}
