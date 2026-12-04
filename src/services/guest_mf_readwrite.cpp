// 客體 IMFMediaSink 與自訂串流全部經 Windows COM 呼叫，樣本沿用既有媒體緩衝區與編解碼資源。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include "guest_mf_com.hpp"
#include "mf_readwrite_registration.h"

namespace {
using namespace guest_mf;
LONG server_locks;
constexpr GUID empty_guid{};
constexpr DWORD maximum_streams = 65536;

DWORD host_state() {
    const HMODULE host = LoadLibraryW(L"applejuice-mf-readwrite-host.dll");
    if (!host) return 0;
    using Query = DWORD (WINAPI *)();
    const auto query = reinterpret_cast<Query>(reinterpret_cast<void *>(GetProcAddress(host, "QueryReadWriteState")));
    const DWORD flags = query ? query() : 0;
    FreeLibrary(host);
    return flags;
}

class MarkerNotifications final : public IMFAsyncCallback {
    struct Pending { Pending *next{}; UINT64 token{}; void *context{}; };
    Lifetime life_;
    Ref<IMFStreamSink> sink_;
    Ref<IMFSinkWriterCallback> callback_;
    CRITICAL_SECTION lock_;
    Pending *head_{};
    UINT64 next_token_{1};
    DWORD index_;
    bool listening_{};

    void discard() {
        while (head_) {
            auto *pending = head_;
            head_ = pending->next;
            HeapFree(GetProcessHeap(), 0, pending);
        }
    }
    HRESULT listen() {
        listening_ = true;
        const HRESULT result = sink_->BeginGetEvent(this, nullptr);
        if (FAILED(result)) { listening_ = false; discard(); }
        return result;
    }
public:
    MarkerNotifications(IMFStreamSink *sink, IMFSinkWriterCallback *callback, DWORD index)
        : sink_(sink), callback_(callback), index_(index) { InitializeCriticalSection(&lock_); }
    ~MarkerNotifications() { discard(); DeleteCriticalSection(&lock_); }
    HRESULT place(void *context) {
        auto *pending = make<Pending>();
        if (!pending) return E_OUTOFMEMORY;
        Lock lock(lock_);
        pending->context = context;
        pending->token = next_token_++;
        PROPVARIANT value{};
        value.vt = VT_UI8;
        value.uhVal.QuadPart = pending->token;
        const HRESULT result = sink_->PlaceMarker(MFSTREAMSINK_MARKER_DEFAULT, nullptr, &value);
        if (FAILED(result)) { HeapFree(GetProcessHeap(), 0, pending); return result; }
        pending->next = head_;
        head_ = pending;
        return listening_ ? S_OK : listen();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFAsyncCallback)) return E_NOINTERFACE;
        *out = static_cast<IMFAsyncCallback *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *result) override {
        Ref<IMFMediaEvent> event;
        HRESULT status = sink_->EndGetEvent(result, event.put());
        Pending *completed = nullptr;
        {
            Lock lock(lock_);
            listening_ = false;
            if (FAILED(status)) { discard(); return status; }
            MediaEventType type{};
            PROPVARIANT value{};
            if (SUCCEEDED(event->GetType(&type)) && type == MEStreamSinkMarker &&
                SUCCEEDED(event->GetValue(&value))) {
                if (value.vt == VT_UI8) {
                    auto **link = &head_;
                    while (*link && (*link)->token != value.uhVal.QuadPart) link = &(*link)->next;
                    completed = *link;
                    if (completed) *link = completed->next;
                }
                PropVariantClear(&value);
            }
        }
        if (completed) {
            void *context = completed->context;
            HeapFree(GetProcessHeap(), 0, completed);
            callback_->OnMarker(index_, context);
        }
        {
            Lock lock(lock_);
            if (head_ && !listening_) status = listen();
        }
        return status;
    }
};

struct Stream {
    Stream *next{};
    Ref<IMFStreamSink> sink;
    Ref<MarkerNotifications> markers;
    DWORD index{};
    bool configured{};
    MF_SINK_WRITER_STATISTICS stats{};
    explicit Stream(DWORD value) : index(value) { stats.cb = sizeof(stats); }
};

// 將媒體接收端的 BeginFinalize／EndFinalize 配對，完成後才喚醒同步呼叫或通知寫入器回呼。
class Finalization final : public IMFAsyncCallback {
    Lifetime life_;
    Ref<IMFFinalizableMediaSink> sink_;
    Ref<IMFSinkWriterCallback> callback_;
    Ref<IMFSinkWriterEx> writer_;
public:
    HANDLE completed{};
    HRESULT status{E_UNEXPECTED};
    Finalization(IMFFinalizableMediaSink *sink, IMFSinkWriterCallback *callback, IMFSinkWriterEx *writer)
        : sink_(sink), callback_(callback), writer_(writer) {}
    ~Finalization() { if (completed) CloseHandle(completed); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFAsyncCallback)) return E_NOINTERFACE;
        *out = static_cast<IMFAsyncCallback *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *result) override {
        status = sink_->EndFinalize(result);
        if (callback_) callback_->OnFinalize(status);
        if (completed) SetEvent(completed);
        Release();
        return S_OK;
    }
};

class SinkWriter final : public IMFSinkWriterEx {
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IMFMediaSink> sink_;
    Ref<IMFSinkWriterCallback> callback_;
    Ref<IMFPresentationClock> clock_;
    Stream *streams_{}, *last_{};
    DWORD count_{}, characteristics_{};
    bool started_{}, finalized_{}, started_clock_{}, owns_clock_{};

    void detach_clock() {
        if (started_clock_) { clock_->Stop(); started_clock_ = false; }
        if (!owns_clock_) return;
        Ref<IMFPresentationClock> active;
        if (SUCCEEDED(sink_->GetPresentationClock(active.put())) && active.get() == clock_.get())
            sink_->SetPresentationClock(nullptr);
        Ref<IMFShutdown> shutdown;
        if (SUCCEEDED(shutdown.query(clock_.get()))) shutdown->Shutdown();
        owns_clock_ = false;
        clock_.reset();
    }

    void append(Stream *stream) {
        if (last_) last_->next = stream;
        else streams_ = stream;
        last_ = stream;
        ++count_;
    }
    Stream *find(DWORD index) const {
        for (auto *stream = streams_; stream; stream = stream->next)
            if (stream->index == index) return stream;
        return nullptr;
    }
    static void destroy(Stream *stream) {
        stream->~Stream();
        HeapFree(GetProcessHeap(), 0, stream);
    }
    HRESULT marker(DWORD index, MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT *value) {
        auto *stream = find(index);
        if (!stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!started_ || finalized_) return MF_E_INVALIDREQUEST;
        return stream->sink->PlaceMarker(type, value, nullptr);
    }
public:
    explicit SinkWriter(IMFMediaSink *sink) : sink_(sink) { InitializeCriticalSection(&lock_); }
    ~SinkWriter() {
        detach_clock();
        while (streams_) {
            auto *stream = streams_;
            streams_ = stream->next;
            destroy(stream);
        }
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize(IMFAttributes *attributes) {
        if (attributes) {
            const HRESULT result = attributes->GetUnknown(MF_SINK_WRITER_ASYNC_CALLBACK,
                    __uuidof(IMFSinkWriterCallback), reinterpret_cast<void **>(callback_.put()));
            if (FAILED(result) && result != MF_E_ATTRIBUTENOTFOUND) return result;
        }
        HRESULT result = sink_->GetCharacteristics(&characteristics_);
        if (FAILED(result)) return result;
        DWORD count = 0;
        result = sink_->GetStreamSinkCount(&count);
        if (FAILED(result)) return result;
        if (count > maximum_streams) return E_INVALIDARG;
        for (DWORD index = 0; index < count; ++index) {
            auto *stream = make<Stream>(index);
            if (!stream) return E_OUTOFMEMORY;
            result = sink_->GetStreamSinkByIndex(index, stream->sink.put());
            if (FAILED(result) || !stream->sink) {
                destroy(stream);
                return FAILED(result) ? result : E_UNEXPECTED;
            }
            append(stream);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFSinkWriter) && iid != __uuidof(IMFSinkWriterEx))
            return E_NOINTERFACE;
        *out = static_cast<IMFSinkWriterEx *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE AddStream(IMFMediaType *type, DWORD *index) override {
        if (!type || !index) return E_POINTER;
        *index = MF_SINK_WRITER_INVALID_STREAM_INDEX;
        Lock lock(lock_);
        if (started_ || finalized_) return MF_E_INVALIDREQUEST;
        if (characteristics_ & MEDIASINK_FIXED_STREAMS) return MF_E_STREAMSINKS_FIXED;
        if (count_ >= maximum_streams) return E_OUTOFMEMORY;
        auto *stream = make<Stream>(count_);
        if (!stream) return E_OUTOFMEMORY;
        HRESULT result = MF_E_STREAMSINK_EXISTS;
        for (DWORD identifier = count_; identifier < maximum_streams; ++identifier) {
            result = sink_->AddStreamSink(identifier, type, stream->sink.put());
            if (result != MF_E_STREAMSINK_EXISTS || stream->sink) break;
        }
        if (FAILED(result) || !stream->sink) {
            destroy(stream);
            return FAILED(result) ? result : E_UNEXPECTED;
        }
        *index = stream->index;
        append(stream);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetInputMediaType(DWORD index, IMFMediaType *type, IMFAttributes *) override {
        if (!type) return E_POINTER;
        Lock lock(lock_);
        auto *stream = find(index);
        if (!stream) return MF_E_INVALIDSTREAMNUMBER;
        if (finalized_) return MF_E_INVALIDREQUEST;
        Ref<IMFMediaTypeHandler> handler;
        HRESULT result = stream->sink->GetMediaTypeHandler(handler.put());
        if (FAILED(result)) return result;
        Ref<IMFMediaType> output;
        result = handler->GetCurrentMediaType(output.put());
        if (SUCCEEDED(result) && output) {
            DWORD flags = 0;
            result = output->IsEqual(type, &flags);
            if (result == S_FALSE) return MF_E_INVALIDMEDIATYPE;
        } else if (result == MF_E_NOT_INITIALIZED || result == MF_E_TRANSFORM_TYPE_NOT_SET) {
            result = handler->SetCurrentMediaType(type);
        }
        if (SUCCEEDED(result)) stream->configured = true;
        return result;
    }
    HRESULT STDMETHODCALLTYPE BeginWriting() override {
        Lock lock(lock_);
        if (started_ || finalized_ || !count_) return MF_E_INVALIDREQUEST;
        HRESULT result = sink_->GetPresentationClock(clock_.put());
        if (FAILED(result) && result != MF_E_NO_CLOCK) return result;
        if ((characteristics_ & MEDIASINK_CLOCK_REQUIRED) && !clock_) {
            Ref<IMFPresentationTimeSource> source;
            result = MFCreateSystemTimeSource(source.put());
            if (SUCCEEDED(result)) result = MFCreatePresentationClock(clock_.put());
            if (SUCCEEDED(result)) result = clock_->SetTimeSource(source.get());
            if (SUCCEEDED(result)) result = sink_->SetPresentationClock(clock_.get());
            if (FAILED(result)) { clock_.reset(); return result; }
            owns_clock_ = true;
        }
        if (clock_) {
            MFCLOCK_STATE state = MFCLOCK_STATE_INVALID;
            result = clock_->GetState(0, &state);
            if (FAILED(result)) { detach_clock(); return result; }
            if (state != MFCLOCK_STATE_RUNNING) {
                result = clock_->Start(0);
                if (FAILED(result)) { detach_clock(); return result; }
                started_clock_ = true;
            }
        }
        started_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE WriteSample(DWORD index, IMFSample *sample) override {
        if (!sample) return E_POINTER;
        Lock lock(lock_);
        auto *stream = find(index);
        if (!stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!started_ || finalized_ || !stream->configured) return MF_E_INVALIDREQUEST;
        LONGLONG timestamp = 0;
        HRESULT result = sample->GetSampleTime(&timestamp);
        if (FAILED(result)) return result;
        DWORD length = 0;
        result = sample->GetTotalLength(&length);
        if (FAILED(result)) return result;
        result = stream->sink->ProcessSample(sample);
        if (SUCCEEDED(result)) {
            auto& stats = stream->stats;
            stats.llLastTimestampReceived = stats.llLastTimestampProcessed = timestamp;
            ++stats.qwNumSamplesReceived;
            ++stats.qwNumSamplesProcessed;
            stats.qwByteCountProcessed += length;
        }
        return result;
    }
    HRESULT STDMETHODCALLTYPE SendStreamTick(DWORD index, LONGLONG timestamp) override {
        Lock lock(lock_);
        PROPVARIANT value{};
        value.vt = VT_I8;
        value.hVal.QuadPart = timestamp;
        const HRESULT result = marker(index, MFSTREAMSINK_MARKER_TICK, &value);
        if (SUCCEEDED(result)) {
            auto& stats = find(index)->stats;
            stats.llLastStreamTickReceived = timestamp;
            ++stats.qwNumStreamTicksReceived;
        }
        return result;
    }
    HRESULT STDMETHODCALLTYPE PlaceMarker(DWORD index, void *context) override {
        Lock lock(lock_);
        auto *stream = find(index);
        if (!stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!started_ || finalized_ || !callback_) return MF_E_INVALIDREQUEST;
        if (!stream->markers) {
            auto *markers = make<MarkerNotifications>(stream->sink.get(), callback_.get(), index);
            if (!markers) return E_OUTOFMEMORY;
            *stream->markers.put() = markers;
        }
        return stream->markers->place(context);
    }
    HRESULT STDMETHODCALLTYPE NotifyEndOfSegment(DWORD index) override {
        Lock lock(lock_);
        if (index != MF_SINK_WRITER_ALL_STREAMS) return marker(index, MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr);
        for (auto *stream = streams_; stream; stream = stream->next) {
            const HRESULT result = marker(stream->index, MFSTREAMSINK_MARKER_ENDOFSEGMENT, nullptr);
            if (FAILED(result)) return result;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Flush(DWORD index) override {
        Lock lock(lock_);
        if (!started_ || finalized_) return MF_E_INVALIDREQUEST;
        if (index != MF_SINK_WRITER_ALL_STREAMS) {
            auto *stream = find(index);
            return stream ? stream->sink->Flush() : MF_E_INVALIDSTREAMNUMBER;
        }
        for (auto *stream = streams_; stream; stream = stream->next) {
            const HRESULT result = stream->sink->Flush();
            if (FAILED(result)) return result;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Finalize() override {
        {
            Lock lock(lock_);
            if (!started_ || finalized_) return MF_E_INVALIDREQUEST;
            finalized_ = true;
        }
        Ref<IMFFinalizableMediaSink> sink;
        HRESULT result = sink.query(sink_.get());
        if (result == E_NOINTERFACE) {
            if (callback_) callback_->OnFinalize(S_OK);
            return S_OK;
        }
        if (FAILED(result)) return result;
        auto *completion = make<Finalization>(sink.get(), callback_.get(), callback_ ? this : nullptr);
        if (!completion) return E_OUTOFMEMORY;
        if (!callback_) {
            completion->completed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!completion->completed) {
                result = HRESULT_FROM_WIN32(GetLastError());
                completion->Release();
                return result;
            }
        }
        completion->AddRef();
        result = sink->BeginFinalize(completion, nullptr);
        if (FAILED(result)) completion->Release();
        else if (completion->completed) {
            if (WaitForSingleObject(completion->completed, INFINITE) == WAIT_OBJECT_0) result = completion->status;
            else result = HRESULT_FROM_WIN32(GetLastError());
        }
        completion->Release();
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD index, REFGUID service, REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        auto *stream = find(index);
        if (!stream && index != MF_SINK_WRITER_MEDIASINK) return MF_E_INVALIDSTREAMNUMBER;
        IUnknown *source = stream ? static_cast<IUnknown *>(stream->sink.get()) : static_cast<IUnknown *>(sink_.get());
        if (service == empty_guid) return source->QueryInterface(iid, out);
        Ref<IMFGetService> provider;
        const HRESULT result = provider.query(source);
        return FAILED(result) ? result : provider->GetService(service, iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetStatistics(DWORD index, MF_SINK_WRITER_STATISTICS *stats) override {
        if (!stats) return E_POINTER;
        if (stats->cb != sizeof(*stats)) return E_INVALIDARG;
        Lock lock(lock_);
        auto *stream = find(index);
        if (!stream) return MF_E_INVALIDSTREAMNUMBER;
        *stats = stream->stats;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTransformForStream(DWORD index, DWORD, GUID *category, IMFTransform **out) override {
        if (!category || !out) return E_POINTER;
        *category = {};
        *out = nullptr;
        Lock lock(lock_);
        return find(index) ? MF_E_INVALIDINDEX : MF_E_INVALIDSTREAMNUMBER;
    }
};

HRESULT writer_from_sink(IMFMediaSink *sink, IMFAttributes *attributes, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!sink) return E_INVALIDARG;
    if (!(host_state() & 1)) return MF_E_NOT_INITIALIZED;
    auto *writer = make<SinkWriter>(sink);
    if (!writer) return E_OUTOFMEMORY;
    HRESULT result = writer->initialize(attributes);
    if (SUCCEEDED(result)) result = writer->QueryInterface(iid, out);
    writer->Release();
    return result;
}

class ReadWriteFactory final : public IMFReadWriteClassFactory {
    Lifetime life_;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFReadWriteClassFactory)) return E_NOINTERFACE;
        *out = static_cast<IMFReadWriteClassFactory *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE CreateInstanceFromURL(REFCLSID clsid, LPCWSTR url, IMFAttributes *attributes,
                                                     REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (clsid == CLSID_MFSourceReader) {
            Ref<IMFSourceReader> reader;
            const HRESULT result = MFCreateSourceReaderFromURL(url, attributes, reader.put());
            return FAILED(result) ? result : reader->QueryInterface(iid, out);
        }
        if (clsid == CLSID_MFSinkWriter) {
            Ref<IMFSinkWriter> writer;
            const HRESULT result = MFCreateSinkWriterFromURL(url, nullptr, attributes, writer.put());
            return FAILED(result) ? result : writer->QueryInterface(iid, out);
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE CreateInstanceFromObject(REFCLSID clsid, IUnknown *object, IMFAttributes *attributes,
                                                        REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!object) return E_INVALIDARG;
        Ref<IMFByteStream> stream;
        if (clsid == CLSID_MFSourceReader) {
            Ref<IMFSourceReader> reader;
            HRESULT result = stream.query(object);
            if (SUCCEEDED(result)) result = MFCreateSourceReaderFromByteStream(stream.get(), attributes, reader.put());
            else {
                Ref<IMFMediaSource> source;
                result = source.query(object);
                if (SUCCEEDED(result)) result = MFCreateSourceReaderFromMediaSource(source.get(), attributes, reader.put());
            }
            return FAILED(result) ? result : reader->QueryInterface(iid, out);
        }
        if (clsid == CLSID_MFSinkWriter) {
            if (SUCCEEDED(stream.query(object))) {
                Ref<IMFSinkWriter> writer;
                const HRESULT result = MFCreateSinkWriterFromURL(nullptr, stream.get(), attributes, writer.put());
                return FAILED(result) ? result : writer->QueryInterface(iid, out);
            }
            Ref<IMFMediaSink> sink;
            const HRESULT result = sink.query(object);
            return FAILED(result) ? result : writer_from_sink(sink.get(), attributes, iid, out);
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    }
};

class ClassFactory final : public IClassFactory {
    Lifetime life_;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IClassFactory)) return E_NOINTERFACE;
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
        auto *factory = make<ReadWriteFactory>();
        if (!factory) return E_OUTOFMEMORY;
        const HRESULT result = factory->QueryInterface(iid, out);
        factory->Release();
        return result;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&server_locks);
        else {
            LONG count = InterlockedCompareExchange(&server_locks, 0, 0);
            while (count > 0) {
                const LONG observed = InterlockedCompareExchange(&server_locks, count - 1, count);
                if (observed == count) break;
                count = observed;
            }
        }
        return S_OK;
    }
};

constexpr WCHAR class_key[] = L"CLSID\\" MF_READWRITE_CLASS_TEXT;
constexpr WCHAR server_key[] = L"CLSID\\" MF_READWRITE_CLASS_TEXT L"\\InprocServer32";
constexpr WCHAR server_name[] = L"" MF_READWRITE_SERVER;
}

extern "C" HRESULT WINAPI MFCreateSinkWriterFromMediaSink(IMFMediaSink *sink, IMFAttributes *attributes,
                                                            IMFSinkWriter **out) {
    return writer_from_sink(sink, attributes, __uuidof(IMFSinkWriter), reinterpret_cast<void **>(out));
}

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (clsid != CLSID_MFReadWriteClassFactory) return CLASS_E_CLASSNOTAVAILABLE;
    auto *factory = make<ClassFactory>();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT result = factory->QueryInterface(iid, out);
    factory->Release();
    return result;
}

extern "C" HRESULT WINAPI DllCanUnloadNow() {
    return InterlockedCompareExchange(&live_objects, 0, 0) || InterlockedCompareExchange(&server_locks, 0, 0) ||
        (host_state() & 2)
        ? S_FALSE : S_OK;
}

extern "C" HRESULT WINAPI DllRegisterServer() {
    constexpr WCHAR class_name[] = L"" MF_READWRITE_CLASS_NAME;
    constexpr WCHAR model[] = L"Both";
    LONG result = RegSetKeyValueW(HKEY_CLASSES_ROOT, class_key, nullptr, REG_SZ, class_name, sizeof(class_name));
    if (!result) result = RegSetKeyValueW(HKEY_CLASSES_ROOT, server_key, L"ThreadingModel", REG_SZ, model, sizeof(model));
    if (!result) result = RegSetKeyValueW(HKEY_CLASSES_ROOT, server_key, nullptr, REG_SZ, server_name, sizeof(server_name));
    return HRESULT_FROM_WIN32(result);
}

extern "C" HRESULT WINAPI DllUnregisterServer() {
    WCHAR registered[64]{};
    DWORD size = sizeof(registered);
    LONG result = RegGetValueW(HKEY_CLASSES_ROOT, server_key, nullptr, RRF_RT_REG_SZ, nullptr, registered, &size);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND || result == ERROR_MORE_DATA) return S_OK;
    if (!result && lstrcmpiW(registered, server_name) == 0) result = RegDeleteTreeW(HKEY_CLASSES_ROOT, class_key);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return S_OK;
    return HRESULT_FROM_WIN32(result);
}

extern "C" void __cxa_pure_virtual() { TerminateProcess(GetCurrentProcess(), static_cast<UINT>(E_UNEXPECTED)); }
