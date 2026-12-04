// 呈現時鐘由 IMFPresentationTimeSource 驅動，轉態通知與期限使用既有 MF 工作佇列。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <float.h>
#include <stdint.h>
#include "guest_mf_com.hpp"

namespace {
using namespace guest_mf;

constexpr LONGLONG current_position = INT64_MAX;
constexpr double ticks_per_millisecond = 10000.0;
constexpr LONGLONG external_clock_refresh_ms = 25;

enum class Event { Start, Stop, Pause, Restart, Rate };

struct Change {
    Event event;
    MFTIME system;
    LONGLONG offset{};
    float rate{1.0f};

    HRESULT deliver(IMFClockStateSink *sink) const {
        switch (event) {
        case Event::Start: return sink->OnClockStart(system, offset);
        case Event::Stop: return sink->OnClockStop(system);
        case Event::Pause: return sink->OnClockPause(system);
        case Event::Restart: return sink->OnClockRestart(system);
        case Event::Rate: return sink->OnClockSetRate(system, rate);
        }
        return E_UNEXPECTED;
    }
};

template<class T> class WorkCallback : public IMFAsyncCallback {
    Lifetime life_;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) final {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFAsyncCallback)) return E_NOINTERFACE;
        *out = static_cast<IMFAsyncCallback *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() final { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() final { return life_.release(static_cast<T *>(this)); }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) final { return E_NOTIMPL; }
};

class Notice final : public WorkCallback<Notice> {
    Ref<IMFClockStateSink> sink_;
    Change change_;
public:
    Notice(IMFClockStateSink *sink, Change change) : sink_(sink), change_(change) {}
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *) override { return change_.deliver(sink_.get()); }
};

class Deadline final : public IUnknown {
    Lifetime life_;
public:
    Ref<IMFAsyncResult> result;
    Deadline *next{};
    LONGLONG time{};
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
};

struct Observer {
    Ref<IMFClockStateSink> sink;
    Observer *next{};
    explicit Observer(IMFClockStateSink *value) : sink(value) {}
    void destroy() { this->~Observer(); HeapFree(GetProcessHeap(), 0, this); }
};

class ClockCore {
    Lifetime life_;
    MFWORKITEM_KEY wake_{};
    UINT64 generation_{};
    Deadline *deadlines_{};
    Observer *observers_{};

    void disarm() {
        ++generation_;
        const auto previous = wake_;
        wake_ = 0;
        if (previous) MFCancelWorkItem(previous);
    }
    double until(LONGLONG now, LONGLONG target) const {
        const double delta = target >= now ? static_cast<double>(static_cast<UINT64>(target)-static_cast<UINT64>(now))
                                          : -static_cast<double>(static_cast<UINT64>(now)-static_cast<UINT64>(target));
        return rate < 0 ? -delta : delta;
    }
    HRESULT arm(LONGLONG now);
public:
    CRITICAL_SECTION lock;
    Ref<IMFPresentationTimeSource> source;
    Ref<IMFClockStateSink> source_sink;
    MFCLOCK_STATE state{MFCLOCK_STATE_INVALID};
    float rate{1.0f};
    bool system_clock{}, changing{}, closed{};

    ClockCore() { InitializeCriticalSection(&lock); }
    ~ClockCore() {
        while (observers_) {
            auto *observer = observers_;
            observers_ = observer->next;
            observer->destroy();
        }
        DeleteCriticalSection(&lock);
    }
    ULONG AddRef() { return life_.add(); }
    ULONG Release() { return life_.release(this); }
    HRESULT correlated(DWORD reserved, LONGLONG *clock, MFTIME *system) const {
        return source ? source->GetCorrelatedTime(reserved, clock, system) : MF_E_CLOCK_NO_TIME_SOURCE;
    }
    HRESULT rearm() {
        disarm();
        if (!deadlines_ || closed || state != MFCLOCK_STATE_RUNNING) return S_OK;
        LONGLONG now = 0;
        MFTIME system = 0;
        const HRESULT hr = correlated(0, &now, &system);
        return FAILED(hr) ? hr : arm(now);
    }
    HRESULT poll(UINT64 generation) {
        Deadline *ready = nullptr;
        Deadline **tail = &ready;
        HRESULT hr = S_OK;
        {
            Lock held(lock);
            if (generation != generation_ || state != MFCLOCK_STATE_RUNNING || closed) return S_OK;
            wake_ = 0;
            LONGLONG now = 0;
            MFTIME system = 0;
            hr = correlated(0, &now, &system);
            if (FAILED(hr)) return hr;
            for (auto **at = &deadlines_; *at;) {
                auto *item = *at;
                if (until(now, item->time) > 0.0) { at = &item->next; continue; }
                *at = item->next;
                if (rate < 0.0f) { item->next = ready; ready = item; }
                else { item->next = nullptr; *tail = item; tail = &item->next; }
            }
            if (deadlines_) hr = arm(now);
        }
        while (ready) {
            auto *item = ready;
            ready = item->next;
            Ref<IMFAsyncResult> result(item->result.get());
            item->result.reset();
            MFInvokeCallback(result.get());
            item->Release();
        }
        return hr;
    }
    HRESULT add_timer(Deadline *item, DWORD flags, LONGLONG time, IUnknown **key) {
        if (closed) return MF_E_SHUTDOWN;
        if (flags & MFTIMER_RELATIVE) {
            LONGLONG now = 0;
            MFTIME system = 0;
            const HRESULT hr = correlated(0, &now, &system);
            if (FAILED(hr)) return hr;
            if ((time > 0 && now > INT64_MAX - time) || (time < 0 && now < INT64_MIN - time)) return E_INVALIDARG;
            time += now;
        }
        item->time = time;
        auto **at = &deadlines_;
        while (*at && (*at)->time <= time) at = &(*at)->next;
        item->next = *at;
        *at = item;
        item->AddRef();
        const HRESULT hr = rearm();
        if (FAILED(hr)) {
            *at = item->next;
            item->Release();
            rearm();
            return hr;
        }
        if (key) { *key = item; item->AddRef(); }
        return state == MFCLOCK_STATE_STOPPED ? MF_S_CLOCK_STOPPED : S_OK;
    }
    HRESULT cancel_timer(IUnknown *key) {
        if (closed) return MF_E_SHUTDOWN;
        for (auto **at = &deadlines_; *at; at = &(*at)->next) {
            auto *item = *at;
            if (static_cast<IUnknown *>(item) != key) continue;
            *at = item->next;
            item->result.reset();
            item->Release();
            if (!deadlines_) disarm();
            return S_OK;
        }
        return S_OK;
    }
    void close_timers() {
        closed = true;
        disarm();
        while (deadlines_) {
            auto *item = deadlines_;
            deadlines_ = item->next;
            item->result.reset();
            item->Release();
        }
    }
    static HRESULT queue(IMFClockStateSink *sink, Change change) {
        auto *notice = make<Notice>(sink, change);
        if (!notice) return E_OUTOFMEMORY;
        const HRESULT hr = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, notice, nullptr);
        notice->Release();
        return hr;
    }
    void notify(Change change) const {
        for (auto *item = observers_; item; item = item->next)
            if (item->sink.get() != source_sink.get()) queue(item->sink.get(), change);
    }
    HRESULT add_observer(IMFClockStateSink *sink) {
        auto **at = &observers_;
        for (; *at; at = &(*at)->next)
            if ((*at)->sink.get() == sink) return E_INVALIDARG;
        auto *observer = make<Observer>(sink);
        if (!observer) return E_OUTOFMEMORY;
        if (source_sink.get() != sink && state != MFCLOCK_STATE_INVALID) {
            const auto event = state == MFCLOCK_STATE_RUNNING ? Event::Start : state == MFCLOCK_STATE_PAUSED ? Event::Pause : Event::Stop;
            const HRESULT hr = queue(sink, {event, MFGetSystemTime(), current_position});
            if (FAILED(hr)) { observer->destroy(); return hr; }
        }
        *at = observer;
        return S_OK;
    }
    void remove_observer(IMFClockStateSink *sink) {
        for (auto **at = &observers_; *at; at = &(*at)->next) {
            auto *observer = *at;
            if (observer->sink.get() != sink) continue;
            *at = observer->next;
            observer->destroy();
            break;
        }
    }
};

class Wake final : public WorkCallback<Wake> {
    Ref<ClockCore> clock_;
    UINT64 generation_;
public:
    Wake(ClockCore *clock, UINT64 generation) : clock_(clock), generation_(generation) {}
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *) override { return clock_->poll(generation_); }
};

HRESULT ClockCore::arm(LONGLONG now) {
    auto *first = deadlines_;
    if (rate < 0) while (first->next) first = first->next;
    const double delta = until(now, first->time);
    if (delta > 0.0 && rate == 0.0f) return S_OK;
    LONGLONG delay = 1;
    if (delta > 0.0) {
        const double speed = rate < 0 ? -static_cast<double>(rate) : rate;
        const double interval = delta / (ticks_per_millisecond * speed);
        const LONGLONG limit = system_clock ? INT32_MAX : external_clock_refresh_ms;
        if (interval >= static_cast<double>(limit)) delay = limit;
        else {
            delay = static_cast<LONGLONG>(interval);
            if (static_cast<double>(delay) < interval) ++delay;
        }
    }
    auto *callback = make<Wake>(this, ++generation_);
    if (!callback) return E_OUTOFMEMORY;
    const HRESULT hr = MFScheduleWorkItem(callback, nullptr, -delay, &wake_);
    callback->Release();
    return hr;
}

class Transition {
    bool& changing_;
public:
    explicit Transition(bool& flag) : changing_(flag) { changing_ = true; }
    ~Transition() { changing_ = false; }
};

class PresentationClock final : public IMFPresentationClock, public IMFRateControl, public IMFTimer, public IMFShutdown {
    Lifetime life_;
    Ref<ClockCore> core_;

    HRESULT transition(Event event, LONGLONG offset = 0, float rate = 1.0f) {
        Lock held(core_->lock);
        if (!core_->source_sink) return MF_E_CLOCK_NO_TIME_SOURCE;
        if (core_->changing) return MF_E_INVALIDREQUEST;
        auto state = core_->state;
        if (event == Event::Pause) {
            if (state == MFCLOCK_STATE_PAUSED) return MF_E_CLOCK_STATE_ALREADY_SET;
            if (state != MFCLOCK_STATE_RUNNING) return MF_E_INVALIDREQUEST;
            state = MFCLOCK_STATE_PAUSED;
        } else if (event == Event::Stop) {
            if (state == MFCLOCK_STATE_STOPPED) return MF_E_CLOCK_STATE_ALREADY_SET;
            state = MFCLOCK_STATE_STOPPED;
        } else if (event == Event::Start) {
            if (state == MFCLOCK_STATE_PAUSED && offset == current_position) event = Event::Restart;
            state = MFCLOCK_STATE_RUNNING;
        }
        Transition pending(core_->changing);
        const Change change{event, MFGetSystemTime(), offset, rate};
        const HRESULT hr = change.deliver(core_->source_sink.get());
        if (FAILED(hr)) return hr;
        core_->state = state;
        if (event == Event::Rate) core_->rate = rate;
        core_->notify(change);
        core_->rearm();
        return S_OK;
    }
public:
    explicit PresentationClock(ClockCore *core) : core_(core) {}
    ~PresentationClock() { Lock held(core_->lock); core_->close_timers(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFClock) || iid == __uuidof(IMFPresentationClock))
            *out = static_cast<IMFPresentationClock *>(this);
        else if (iid == __uuidof(IMFRateControl)) *out = static_cast<IMFRateControl *>(this);
        else if (iid == __uuidof(IMFTimer)) *out = static_cast<IMFTimer *>(this);
        else if (iid == __uuidof(IMFShutdown)) *out = static_cast<IMFShutdown *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetClockCharacteristics(DWORD *flags) override {
        Lock held(core_->lock);
        return core_->source ? core_->source->GetClockCharacteristics(flags) : MF_E_CLOCK_NO_TIME_SOURCE;
    }
    HRESULT STDMETHODCALLTYPE GetCorrelatedTime(DWORD reserved, LONGLONG *clock, MFTIME *system) override {
        Lock held(core_->lock);
        return core_->correlated(reserved, clock, system);
    }
    HRESULT STDMETHODCALLTYPE GetContinuityKey(DWORD *key) override {
        if (!key) return E_POINTER;
        // Media Foundation 保留這項 ABI，連續性鍵固定為零。
        *key = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetState(DWORD, MFCLOCK_STATE *state) override {
        if (!state) return E_POINTER;
        Lock held(core_->lock);
        *state = core_->state;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetProperties(MFCLOCK_PROPERTIES *properties) override {
        Lock held(core_->lock);
        return core_->source ? core_->source->GetProperties(properties) : MF_E_CLOCK_NO_TIME_SOURCE;
    }
    HRESULT STDMETHODCALLTYPE GetTimeSource(IMFPresentationTimeSource **out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        Lock held(core_->lock);
        if (!core_->source) return MF_E_CLOCK_NO_TIME_SOURCE;
        *out = core_->source.get();
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTimeSource(IMFPresentationTimeSource *source) override {
        if (!source) return E_INVALIDARG;
        Lock held(core_->lock);
        if (core_->changing) return MF_E_INVALIDREQUEST;
        if (source == core_->source.get()) return S_OK;
        Transition pending(core_->changing);
        DWORD flags = 0;
        HRESULT hr = source->GetClockCharacteristics(&flags);
        if (SUCCEEDED(hr) && !(flags & MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ)) return MF_E_CLOCK_NOT_SIMPLE;
        if (FAILED(hr) && hr != E_NOTIMPL) return hr;
        Ref<IMFClockStateSink> sink;
        hr = sink.query(source);
        if (FAILED(hr)) return hr;
        if (core_->state == MFCLOCK_STATE_RUNNING || core_->state == MFCLOCK_STATE_PAUSED) {
            MFTIME now = 0, system = 0;
            hr = core_->correlated(0, &now, &system);
            if (FAILED(hr)) return hr;
            if (core_->rate != 1.0f) {
                hr = sink->OnClockSetRate(system, core_->rate);
                if (FAILED(hr)) return hr;
            }
            hr = sink->OnClockStart(system, now);
            if (FAILED(hr)) return hr;
            if (core_->state == MFCLOCK_STATE_PAUSED) {
                hr = sink->OnClockPause(system);
                if (FAILED(hr)) { sink->OnClockStop(system); return hr; }
            }
        } else if (core_->rate != 1.0f) {
            hr = sink->OnClockSetRate(MFGetSystemTime(), core_->rate);
            if (FAILED(hr)) return hr;
        }
        core_->source.reset(source);
        core_->source_sink.reset(sink.get());
        core_->system_clock = (flags & MFCLOCK_CHARACTERISTICS_FLAG_IS_SYSTEM_CLOCK) != 0;
        core_->rearm();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTime(MFTIME *time) override {
        if (!time) return E_POINTER;
        MFTIME system = 0;
        return GetCorrelatedTime(0, time, &system);
    }
    HRESULT STDMETHODCALLTYPE AddClockStateSink(IMFClockStateSink *sink) override {
        if (!sink) return E_INVALIDARG;
        Lock held(core_->lock);
        return core_->add_observer(sink);
    }
    HRESULT STDMETHODCALLTYPE RemoveClockStateSink(IMFClockStateSink *sink) override {
        if (!sink) return E_INVALIDARG;
        Lock held(core_->lock);
        core_->remove_observer(sink);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Start(LONGLONG offset) override { return transition(Event::Start, offset); }
    HRESULT STDMETHODCALLTYPE Stop() override { return transition(Event::Stop); }
    HRESULT STDMETHODCALLTYPE Pause() override { return transition(Event::Pause); }
    HRESULT STDMETHODCALLTYPE SetRate(BOOL thinning, float rate) override {
        if (thinning) return MF_E_THINNING_UNSUPPORTED;
        if (!(rate >= -FLT_MAX && rate <= FLT_MAX)) return MF_E_UNSUPPORTED_RATE;
        return transition(Event::Rate, 0, rate);
    }
    HRESULT STDMETHODCALLTYPE GetRate(BOOL *thinning, float *rate) override {
        if (!rate) return E_INVALIDARG;
        Lock held(core_->lock);
        if (thinning) *thinning = FALSE;
        *rate = core_->rate;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTimer(DWORD flags, LONGLONG time, IMFAsyncCallback *callback, IUnknown *state,
                                       IUnknown **key) override {
        if (key) *key = nullptr;
        if (!callback || (flags & ~MFTIMER_RELATIVE)) return E_INVALIDARG;
        Lock held(core_->lock);
        if (core_->closed) return MF_E_SHUTDOWN;
        auto *item = make<Deadline>();
        if (!item) return E_OUTOFMEMORY;
        HRESULT hr = MFCreateAsyncResult(nullptr, callback, state, item->result.put());
        if (SUCCEEDED(hr)) hr = core_->add_timer(item, flags, time, key);
        item->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CancelTimer(IUnknown *key) override {
        if (!key) return E_INVALIDARG;
        Lock held(core_->lock);
        return core_->cancel_timer(key);
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Lock held(core_->lock);
        core_->close_timers();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetShutdownStatus(MFSHUTDOWN_STATUS *status) override {
        if (!status) return E_INVALIDARG;
        Lock held(core_->lock);
        if (!core_->closed) return MF_E_INVALIDREQUEST;
        *status = MFSHUTDOWN_COMPLETED;
        return S_OK;
    }
};
}

extern "C" HRESULT WINAPI MFCreatePresentationClock(IMFPresentationClock **out) {
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    auto *core = make<ClockCore>();
    if (!core) return E_OUTOFMEMORY;
    auto *clock = make<PresentationClock>(core);
    core->Release();
    if (!clock) return E_OUTOFMEMORY;
    *out = clock;
    return S_OK;
}

extern "C" void __cxa_pure_virtual() { TerminateProcess(GetCurrentProcess(), static_cast<UINT>(E_UNEXPECTED)); }
