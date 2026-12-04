// Media Foundation 的獨立音訊接收端共用 MMDevice 與 WASAPI，宿主回呼只讀取其自有的 PCM 佇列。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <propidl.h>
#include "guest_mf_com.hpp"

#ifndef __IMFAudioPolicy_INTERFACE_DEFINED__
struct IMFAudioPolicy : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetGroupingParam(REFGUID) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGroupingParam(GUID *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDisplayName(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDisplayName(LPWSTR *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetIconPath(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetIconPath(LPWSTR *) = 0;
};
__CRT_UUID_DECL(IMFAudioPolicy, 0xa0638c2b,0x6465,0x4395,0x9a,0xe7,0xa3,0x21,0xa9,0xfd,0x28,0x56)
#endif

namespace {
using namespace guest_mf;
constexpr GUID null_guid{};
constexpr LONGLONG current_position = 0x7fffffffffffffffLL;
constexpr DWORD max_packet_bytes = 8U * 1024U * 1024U;
constexpr DWORD max_packets = 64;
constexpr UINT32 max_channels = 18;
constexpr GUID flags_key{0xede4b5e0,0xf805,0x4d6c,{0x99,0xb3,0xdb,0x01,0xbf,0x95,0xdf,0xab}};

class AudioRenderer final : public IMFMediaSink, public IMFMediaSinkPreroll, public IMFClockStateSink, public IMFShutdown,
                            public IMFGetService, public IMFAudioStreamVolume, public IMFSimpleAudioVolume,
                            public IMFAudioPolicy, public IMFAsyncCallback {
    struct Packet {
        Packet *next{};
        BYTE *data{};
        LONGLONG time{};
        UINT32 frames{}, offset{};
        UINT64 marker_position{};
        PROPVARIANT context{};
        bool marker{}, placed{};

        ~Packet() {
            if (data) HeapFree(GetProcessHeap(), 0, data);
            if (marker) PropVariantClear(&context);
        }
    };

    class Stream final : public IMFStreamSink, public IMFMediaTypeHandler {
        AudioRenderer& sink_;
    public:
        explicit Stream(AudioRenderer& sink) : sink_(sink) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            if (iid == IID_IUnknown || iid == __uuidof(IMFStreamSink) || iid == __uuidof(IMFMediaEventGenerator))
                *out = static_cast<IMFStreamSink *>(this);
            else if (iid == __uuidof(IMFMediaTypeHandler)) *out = static_cast<IMFMediaTypeHandler *>(this);
            else return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return sink_.AddRef(); }
        ULONG STDMETHODCALLTYPE Release() override { return sink_.Release(); }
        HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent **out) override {
            return sink_.events_->GetEvent(flags, out);
        }
        HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override {
            return sink_.events_->BeginGetEvent(callback, state);
        }
        HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **out) override {
            return sink_.events_->EndGetEvent(result, out);
        }
        HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended, HRESULT status,
                                              const PROPVARIANT *value) override {
            return sink_.events_->QueueEventParamVar(type, extended, status, value);
        }
        HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            *out = &sink_;
            sink_.AddRef();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD *out) override {
            if (!out) return E_POINTER;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            *out = 0;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            *out = this;
            AddRef();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample *sample) override { return sink_.submit(sample); }
        HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT *,
                                               const PROPVARIANT *context) override {
            if (type < MFSTREAMSINK_MARKER_DEFAULT || type > MFSTREAMSINK_MARKER_EVENT) return E_INVALIDARG;
            return sink_.marker(context);
        }
        HRESULT STDMETHODCALLTYPE Flush() override {
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            if (sink_.busy_) return MF_E_INVALIDREQUEST;
            return sink_.flush(true);
        }
        HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(IMFMediaType *type, IMFMediaType **closest) override {
            if (closest) *closest = nullptr;
            return sink_.media_type(type, true, closest);
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD *out) override {
            if (!out) return E_POINTER;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            *out = 1;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD index, IMFMediaType **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            if (index) return MF_E_NO_MORE_TYPES;
            return sink_.copy_type(sink_.preferred_.get(), out);
        }
        HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType *type) override {
            return sink_.media_type(type, false, nullptr);
        }
        HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            if (!sink_.type_) return MF_E_NOT_INITIALIZED;
            return sink_.copy_type(sink_.type_.get(), out);
        }
        HRESULT STDMETHODCALLTYPE GetMajorType(GUID *out) override {
            if (!out) return E_POINTER;
            Lock lock(sink_.lock_);
            if (sink_.closed_) return MF_E_STREAMSINK_REMOVED;
            *out = MFMediaType_Audio;
            return S_OK;
        }
    };

    Lifetime life_;
    Stream stream_{*this};
    CRITICAL_SECTION lock_;
    Ref<IMFMediaEventQueue> events_;
    Ref<IMFMediaType> preferred_, type_;
    Ref<IMFPresentationClock> clock_;
    Ref<IMMDevice> endpoint_;
    Ref<IAudioClient> client_;
    Ref<IAudioRenderClient> render_;
    Ref<IAudioStreamVolume> volume_;
    Ref<ISimpleAudioVolume> master_volume_;
    Ref<IAudioSessionControl> policy_;
    HANDLE ready_{};
    IMFAsyncResult *pending_{};
    MFWORKITEM_KEY work_key_{};
    Packet *head_{}, *tail_{};
    GUID session_{};
    UINT32 category_{}, frames_{}, rate_{}, align_{}, channels_{2}, queued_{}, queued_bytes_{};
    LONGLONG origin_{};
    UINT64 submitted_{}, next_frame_{};
    float levels_[max_channels]{}, master_{1};
    MFCLOCK_STATE state_{MFCLOCK_STATE_STOPPED};
    bool low_latency_{}, fixed_format_{}, closed_{}, busy_{}, muted_{}, requested_{}, preroll_{}, preroll_sent_{}, running_{};
    bool pending_master_{}, pending_mute_{};

    struct Operation {
        bool& busy;
        explicit Operation(bool& flag) : busy(flag) { busy = true; }
        ~Operation() { busy = false; }
    };

    HRESULT post(MediaEventType event, HRESULT status = S_OK, const PROPVARIANT *value = nullptr) {
        return events_->QueueEventParamVar(event, null_guid, status, value);
    }
    HRESULT request() {
        if (requested_ || !type_ || (state_ != MFCLOCK_STATE_RUNNING && (!preroll_ || preroll_sent_))) return S_OK;
        if (queued_ >= max_packets || queued_bytes_ >= max_packet_bytes) return S_OK;
        requested_ = true;
        const HRESULT hr = post(MEStreamSinkRequestSample);
        if (FAILED(hr)) requested_ = false;
        return hr;
    }
    HRESULT copy_type(IMFMediaType *source, IMFMediaType **out) {
        Ref<IMFMediaType> copy;
        HRESULT hr = MFCreateMediaType(copy.put());
        if (SUCCEEDED(hr)) hr = source->CopyAllItems(copy.get());
        if (SUCCEEDED(hr)) { *out = copy.get(); (*out)->AddRef(); }
        return hr;
    }
    HRESULT activate_client(IAudioClient **out) {
        return endpoint_->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void **>(out));
    }
    HRESULT update_volume() {
        return volume_ ? volume_->SetAllVolumes(channels_, levels_) : S_OK;
    }
    static bool valid_volume(float value) { return value >= 0 && value <= 1; }

    void append(Packet *item) {
        if (tail_) tail_->next = item;
        else head_ = item;
        tail_ = item;
        ++queued_;
        queued_bytes_ += item->frames * align_;
    }
    void pop() {
        auto *item = head_;
        head_ = item->next;
        if (!head_) tail_ = nullptr;
        --queued_;
        queued_bytes_ -= item->frames * align_;
        item->~Packet();
        HeapFree(GetProcessHeap(), 0, item);
    }
    void cancel_wait() {
        if (!pending_) return;
        pending_ = nullptr;
        MFCancelWorkItem(work_key_);
    }
    HRESULT arm_wait() {
        if (!running_ || !head_ || pending_) return S_OK;
        Ref<IMFAsyncResult> result;
        HRESULT hr = MFCreateAsyncResult(nullptr, this, nullptr, result.put());
        if (SUCCEEDED(hr)) hr = MFPutWaitingWorkItem(ready_, 0, result.get(), &work_key_);
        if (SUCCEEDED(hr)) pending_ = result.get();
        return hr;
    }
    HRESULT play(bool running) {
        if (!client_ || running == running_) return S_OK;
        const HRESULT hr = running ? client_->Start() : client_->Stop();
        if (SUCCEEDED(hr)) running_ = running;
        return hr;
    }
    HRESULT flush(bool resume) {
        cancel_wait();
        HRESULT status = play(false);
        if (SUCCEEDED(status) && client_) status = client_->Reset();
        while (head_) {
            if (head_->marker) post(MEStreamSinkMarker, E_ABORT, &head_->context);
            pop();
        }
        submitted_ = next_frame_ = 0;
        requested_ = preroll_ = preroll_sent_ = false;
        if (SUCCEEDED(status) && resume && state_ == MFCLOCK_STATE_RUNNING) {
            status = clock_->GetTime(&origin_);
            if (SUCCEEDED(status)) status = play(true);
            if (SUCCEEDED(status)) status = request();
        }
        return status;
    }
    // 將時間轉成以本次 Start 為基準的 frame；先除再乘，避免長時間戳溢位。
    UINT64 frames_between(LONGLONG first, LONGLONG last) const {
        const UINT64 ticks = static_cast<UINT64>(last) - static_cast<UINT64>(first);
        return ticks / 10000000 * rate_ + ((ticks % 10000000) * rate_ + 5000000) / 10000000;
    }
    HRESULT upload(UINT32 count, const BYTE *data) {
        if (!count) return S_OK;
        BYTE *target = nullptr;
        HRESULT hr = render_->GetBuffer(count, &target);
        if (FAILED(hr)) return hr;
        if (data) for (UINT32 i = 0; i < count * align_; ++i) target[i] = data[i];
        hr = render_->ReleaseBuffer(count, data ? 0U : static_cast<DWORD>(AUDCLNT_BUFFERFLAGS_SILENT));
        if (SUCCEEDED(hr)) { submitted_ += count; next_frame_ += count; }
        return hr;
    }
    HRESULT pump() {
        if (!client_ || (state_ != MFCLOCK_STATE_RUNNING && !preroll_)) return S_OK;
        UINT32 padding = 0;
        HRESULT hr = client_->GetCurrentPadding(&padding);
        if (FAILED(hr)) return hr;
        if (padding > frames_ || padding > submitted_) return E_UNEXPECTED;
        UINT32 available = frames_ - padding;
        // 發生聲卡欠載時，將播放位置前移到時鐘進度，捨棄已過時的樣本區段。
        if (running_ && !padding && submitted_) {
            LONGLONG now = origin_;
            if (SUCCEEDED(clock_->GetTime(&now))) {
                const auto position = now > origin_ ? frames_between(origin_, now) : 0;
                if (position > next_frame_) next_frame_ = position;
            }
        }
        while (head_) {
            auto& item = *head_;
            if (item.marker) {
                if (!item.placed) { item.marker_position = submitted_; item.placed = true; }
                if (submitted_ - padding < item.marker_position) break;
                hr = post(MEStreamSinkMarker, S_OK, &item.context);
                if (FAILED(hr)) return hr;
                pop();
                continue;
            }
            if (!available) break;
            UINT64 start = item.offset;
            if (item.time < origin_) {
                const auto trim = frames_between(item.time, origin_);
                if (trim >= item.frames) { pop(); continue; }
                if (item.offset < trim) item.offset = static_cast<UINT32>(trim);
                start = item.offset - trim;
            } else {
                start += frames_between(origin_, item.time);
            }
            if (start > next_frame_) {
                const auto count = static_cast<UINT32>(start - next_frame_ < available ? start - next_frame_ : available);
                hr = upload(count, nullptr);
                if (FAILED(hr)) return hr;
                available -= count;
                padding += count;
                continue;
            }
            const auto remaining = item.frames - item.offset;
            const auto missed = next_frame_ - start;
            item.offset += static_cast<UINT32>(missed < remaining ? missed : remaining);
            const auto left = item.frames - item.offset;
            const UINT32 count = left < available ? left : available;
            hr = upload(count, item.data + item.offset * align_);
            if (FAILED(hr)) return hr;
            item.offset += count;
            available -= count;
            padding += count;
            if (item.offset == item.frames) pop();
        }
        if (preroll_ && !preroll_sent_ && (padding || (head_ && head_->marker))) {
            hr = post(MEStreamSinkPrerolled);
            if (FAILED(hr)) return hr;
            preroll_sent_ = true;
        }
        hr = request();
        return FAILED(hr) ? hr : arm_wait();
    }
    HRESULT submit(IMFSample *sample) {
        if (!sample) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_STREAMSINK_REMOVED;
        if (!clock_) return MF_E_NO_CLOCK;
        if (!type_) return MF_E_NOT_INITIALIZED;
        if (busy_ || (state_ != MFCLOCK_STATE_RUNNING && (!preroll_ || preroll_sent_))) return MF_E_NOTACCEPTING;
        if (queued_ >= max_packets || queued_bytes_ >= max_packet_bytes) return MF_E_NOTACCEPTING;
        Operation operation(busy_);
        LONGLONG time = 0;
        HRESULT hr = sample->GetSampleTime(&time);
        if (FAILED(hr)) return hr;
        if (time < 0) return MF_E_INVALID_TIMESTAMP;
        Ref<IMFMediaBuffer> buffer;
        hr = sample->ConvertToContiguousBuffer(buffer.put());
        if (FAILED(hr)) return hr;
        BYTE *bytes = nullptr;
        DWORD size = 0, capacity = 0;
        hr = buffer->Lock(&bytes, &capacity, &size);
        if (FAILED(hr)) return hr;
        Packet *packet = nullptr;
        if (!bytes || !size || size > capacity || size % align_ || size > max_packet_bytes) hr = MF_E_INVALID_STREAM_DATA;
        else if (size > max_packet_bytes - queued_bytes_) hr = MF_E_NOTACCEPTING;
        else {
            auto *storage = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Packet));
            if (storage) packet = new(storage) Packet;
            if (packet) packet->data = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, size));
            if (!packet || !packet->data) hr = E_OUTOFMEMORY;
            else {
                for (DWORD i = 0; i < size; ++i) packet->data[i] = bytes[i];
                packet->time = time;
                packet->frames = size / align_;
            }
        }
        const HRESULT unlocked = buffer->Unlock();
        if (SUCCEEDED(hr)) hr = unlocked;
        if (FAILED(hr)) {
            if (packet) { packet->~Packet(); HeapFree(GetProcessHeap(), 0, packet); }
            return hr;
        }
        requested_ = false;
        append(packet);
        return pump();
    }
    HRESULT marker(const PROPVARIANT *context) {
        Lock lock(lock_);
        if (closed_) return MF_E_STREAMSINK_REMOVED;
        if (busy_ || queued_ >= max_packets) return MF_E_NOTACCEPTING;
        auto *storage = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Packet));
        if (!storage) return E_OUTOFMEMORY;
        auto *packet = new(storage) Packet;
        packet->marker = true;
        const HRESULT hr = context ? PropVariantCopy(&packet->context, context) : S_OK;
        if (FAILED(hr)) { packet->~Packet(); HeapFree(GetProcessHeap(), 0, packet); return hr; }
        append(packet);
        return pump();
    }

    HRESULT media_type(IMFMediaType *type, bool validate, IMFMediaType **closest) {
        if (!type) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_STREAMSINK_REMOVED;
        if (busy_ || (!validate && (state_ != MFCLOCK_STATE_STOPPED || preroll_))) return MF_E_INVALIDREQUEST;
        Operation operation(busy_);
        Ref<IMFMediaType> copy;
        HRESULT hr = copy_type(type, copy.put());
        if (FAILED(hr)) return hr;
        WAVEFORMATEX *format = nullptr;
        UINT32 size = 0;
        hr = MFCreateWaveFormatExFromMFMediaType(copy.get(), &format, &size, 0);
        Ref<IAudioClient> client;
        if (SUCCEEDED(hr)) hr = activate_client(client.put());
        if (SUCCEEDED(hr)) {
            WAVEFORMATEX *nearest = nullptr;
            hr = client->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED, format, &nearest);
            if (hr == S_FALSE) {
                hr = MF_E_INVALIDMEDIATYPE;
                if (closest && nearest) {
                    Ref<IMFMediaType> alternative;
                    if (SUCCEEDED(MFCreateMediaType(alternative.put())) &&
                        SUCCEEDED(MFInitMediaTypeFromWaveFormatEx(alternative.get(), nearest, sizeof(*nearest) + nearest->cbSize))) {
                        *closest = alternative.get();
                        (*closest)->AddRef();
                    }
                }
            }
            CoTaskMemFree(nearest);
        }
        if (SUCCEEDED(hr) && !validate && fixed_format_ && type_) {
            DWORD flags = 0;
            hr = type_->IsEqual(copy.get(), &flags);
            if (hr == S_FALSE) hr = MF_E_INVALIDMEDIATYPE;
        }
        if (SUCCEEDED(hr) && !validate) hr = configure(client.get(), format, copy.get());
        CoTaskMemFree(format);
        return hr;
    }
    HRESULT configure(IAudioClient *client, WAVEFORMATEX *format, IMFMediaType *type) {
        if (!format->nChannels || format->nChannels > max_channels || !format->nBlockAlign) return MF_E_INVALIDMEDIATYPE;
        Ref<IAudioClient2> client2;
        HRESULT hr = client2.query(client);
        if (SUCCEEDED(hr)) {
            AudioClientProperties props{sizeof(props), FALSE, static_cast<AUDIO_STREAM_CATEGORY>(category_), AUDCLNT_STREAMOPTIONS_NONE};
            hr = client2->SetClientProperties(&props);
            if (FAILED(hr)) return hr;
        }
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                low_latency_ ? 300000 : 1000000, 0, format, &session_);
        Ref<IAudioRenderClient> render;
        Ref<IAudioStreamVolume> volume;
        Ref<ISimpleAudioVolume> master;
        Ref<IAudioSessionControl> policy;
        UINT32 frames = 0;
        if (SUCCEEDED(hr)) hr = client->SetEventHandle(ready_);
        if (SUCCEEDED(hr)) hr = client->GetBufferSize(&frames);
        if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(render.put()));
        if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioStreamVolume), reinterpret_cast<void **>(volume.put()));
        if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(ISimpleAudioVolume), reinterpret_cast<void **>(master.put()));
        if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioSessionControl), reinterpret_cast<void **>(policy.put()));
        if (SUCCEEDED(hr)) hr = volume->SetAllVolumes(format->nChannels, levels_);
        if (SUCCEEDED(hr) && pending_master_) hr = master->SetMasterVolume(master_, nullptr);
        if (SUCCEEDED(hr) && pending_mute_) hr = master->SetMute(muted_, nullptr);
        if (FAILED(hr)) return hr;
        client_.reset(client);
        render_.reset(render.get());
        volume_.reset(volume.get());
        master_volume_.reset(master.get());
        pending_master_ = pending_mute_ = false;
        policy_.reset(policy.get());
        type_.reset(type);
        frames_ = frames;
        rate_ = format->nSamplesPerSec;
        align_ = format->nBlockAlign;
        channels_ = format->nChannels;
        return S_OK;
    }

public:
    AudioRenderer() { InitializeCriticalSection(&lock_); for (auto& level : levels_) level = 1; }
    ~AudioRenderer() {
        while (head_) pop();
        if (events_ && !closed_) events_->Shutdown();
        policy_.reset(); master_volume_.reset(); volume_.reset(); render_.reset(); client_.reset();
        if (ready_) CloseHandle(ready_);
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize(IMFAttributes *attributes) {
        UINT32 role = eConsole, flags = 0, latency = 0;
        WCHAR *endpoint = nullptr;
        UINT32 length = 0;
        bool role_specified = false;
        HRESULT hr = S_OK;
        if (attributes) {
            const auto number = [&](REFGUID key, UINT32& value) {
                const HRESULT result = attributes->GetUINT32(key, &value);
                return result == MF_E_ATTRIBUTENOTFOUND ? S_OK : result;
            };
            hr = attributes->GetUINT32(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ROLE, &role);
            role_specified = SUCCEEDED(hr);
            if (hr == MF_E_ATTRIBUTENOTFOUND) hr = S_OK;
            if (SUCCEEDED(hr)) hr = number(MF_AUDIO_RENDERER_ATTRIBUTE_STREAM_CATEGORY, category_);
            if (SUCCEEDED(hr)) hr = number(MF_LOW_LATENCY, latency);
            if (SUCCEEDED(hr)) hr = number(flags_key, flags);
            if (SUCCEEDED(hr)) {
                hr = attributes->GetGUID(MF_AUDIO_RENDERER_ATTRIBUTE_SESSION_ID, &session_);
                if (hr == MF_E_ATTRIBUTENOTFOUND) hr = S_OK;
            }
            if (SUCCEEDED(hr)) {
                hr = attributes->GetAllocatedString(MF_AUDIO_RENDERER_ATTRIBUTE_ENDPOINT_ID, &endpoint, &length);
                if (hr == MF_E_ATTRIBUTENOTFOUND) hr = S_OK;
            }
        }
        if (SUCCEEDED(hr) && (role > eCommunications || category_ > 14 || (flags & ~7U) || (role_specified && endpoint))) hr = E_INVALIDARG;
        if (SUCCEEDED(hr) && (flags & 1U)) hr = MF_E_UNSUPPORTED_SERVICE;
        Ref<IMMDeviceEnumerator> enumerator;
        if (SUCCEEDED(hr)) hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(enumerator.put()));
        if (SUCCEEDED(hr)) hr = endpoint ? enumerator->GetDevice(endpoint, endpoint_.put()) :
            enumerator->GetDefaultAudioEndpoint(eRender, static_cast<ERole>(role), endpoint_.put());
        CoTaskMemFree(endpoint);
        if (FAILED(hr)) return hr;
        low_latency_ = latency != 0;
        fixed_format_ = (flags & 4U) != 0; // WASAPI 現有 session 為程序內暫存，符合 NOPERSIST。
        Ref<IAudioClient> client;
        WAVEFORMATEX *format = nullptr;
        hr = activate_client(client.put());
        if (SUCCEEDED(hr)) hr = client->GetMixFormat(&format);
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(preferred_.put());
        if (SUCCEEDED(hr)) hr = MFInitMediaTypeFromWaveFormatEx(preferred_.get(), format, sizeof(*format) + format->cbSize);
        if (SUCCEEDED(hr)) channels_ = format->nChannels;
        CoTaskMemFree(format);
        if (SUCCEEDED(hr)) hr = MFCreateEventQueue(events_.put());
        if (FAILED(hr)) return hr;
        ready_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return ready_ ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFMediaSink)) *out = static_cast<IMFMediaSink *>(this);
        else if (iid == __uuidof(IMFMediaSinkPreroll)) *out = static_cast<IMFMediaSinkPreroll *>(this);
        else if (iid == __uuidof(IMFClockStateSink)) *out = static_cast<IMFClockStateSink *>(this);
        else if (iid == __uuidof(IMFShutdown)) *out = static_cast<IMFShutdown *>(this);
        else if (iid == __uuidof(IMFGetService)) *out = static_cast<IMFGetService *>(this);
        else if (iid == __uuidof(IMFAsyncCallback)) *out = static_cast<IMFAsyncCallback *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        *out = MEDIASINK_FIXED_STREAMS | MEDIASINK_CAN_PREROLL;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD, IMFMediaType *, IMFStreamSink **out) override {
        if (out) *out = nullptr;
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD) override { return AddStreamSink(0, nullptr, nullptr); }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        *out = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(DWORD index, IMFStreamSink **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (index) return MF_E_INVALIDINDEX;
        *out = &stream_;
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(DWORD id, IMFStreamSink **out) override {
        const HRESULT hr = GetStreamSinkByIndex(id, out);
        return hr == MF_E_INVALIDINDEX ? MF_E_INVALIDSTREAMNUMBER : hr;
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock *clock) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (busy_ || state_ != MFCLOCK_STATE_STOPPED || preroll_) return MF_E_INVALIDREQUEST;
        if (clock == clock_.get()) return S_OK;
        Operation operation(busy_);
        HRESULT hr = clock ? clock->AddClockStateSink(this) : S_OK;
        if (SUCCEEDED(hr) && clock_) {
            hr = clock_->RemoveClockStateSink(this);
            if (FAILED(hr) && clock) clock->RemoveClockStateSink(this);
        }
        if (SUCCEEDED(hr)) clock_.reset(clock);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPresentationClock(IMFPresentationClock **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (!clock_) return MF_E_NO_CLOCK;
        *out = clock_.get();
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (busy_) return MF_E_INVALIDREQUEST;
        closed_ = true;
        flush(false);
        if (clock_) clock_->RemoveClockStateSink(this);
        clock_.reset();
        policy_.reset(); master_volume_.reset(); volume_.reset(); render_.reset(); client_.reset(); endpoint_.reset();
        return events_->Shutdown();
    }
    HRESULT STDMETHODCALLTYPE GetShutdownStatus(MFSHUTDOWN_STATUS *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (!closed_) return MF_E_INVALIDREQUEST;
        *out = MFSHUTDOWN_COMPLETED;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyPreroll(MFTIME start) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (busy_ || state_ != MFCLOCK_STATE_STOPPED || preroll_) return MF_E_INVALIDREQUEST;
        if (!clock_) return MF_E_NO_CLOCK;
        if (!type_) return MF_E_NOT_INITIALIZED;
        origin_ = start;
        preroll_ = true;
        return request();
    }
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME, LONGLONG start) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (!type_) return MF_E_NOT_INITIALIZED;
        HRESULT hr = S_OK;
        if (start != current_position && !(preroll_ && start == origin_)) {
            hr = flush(false);
            origin_ = start;
        } else if (!preroll_ && state_ == MFCLOCK_STATE_STOPPED) {
            hr = clock_ ? clock_->GetTime(&origin_) : MF_E_NO_CLOCK;
        }
        preroll_ = preroll_sent_ = false;
        if (SUCCEEDED(hr)) hr = play(true);
        if (SUCCEEDED(hr)) state_ = MFCLOCK_STATE_RUNNING;
        if (SUCCEEDED(hr)) hr = post(MEStreamSinkStarted);
        return FAILED(hr) ? hr : pump();
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        state_ = MFCLOCK_STATE_STOPPED;
        const HRESULT hr = flush(false);
        return FAILED(hr) ? hr : post(MEStreamSinkStopped);
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        cancel_wait();
        const HRESULT hr = play(false);
        if (FAILED(hr)) return hr;
        state_ = MFCLOCK_STATE_PAUSED;
        requested_ = false;
        return post(MEStreamSinkPaused);
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME system) override { return OnClockStart(system, current_position); }
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME, float rate) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        return rate == 1 ? S_OK : MF_E_UNSUPPORTED_RATE;
    }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *result) override {
        Lock lock(lock_);
        if (pending_ != result || closed_) return S_OK;
        pending_ = nullptr;
        const HRESULT hr = pump();
        if (FAILED(hr)) post(MEError, hr);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service, REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (service == MR_STREAM_VOLUME_SERVICE) {
            if (iid == __uuidof(IMFAudioStreamVolume)) *out = static_cast<IMFAudioStreamVolume *>(this);
        } else if (service == MR_POLICY_VOLUME_SERVICE) {
            if (iid == __uuidof(IMFSimpleAudioVolume)) *out = static_cast<IMFSimpleAudioVolume *>(this);
        } else if (service == MR_AUDIO_POLICY_SERVICE) {
            if (iid == __uuidof(IMFAudioPolicy)) *out = static_cast<IMFAudioPolicy *>(this);
        } else return MF_E_UNSUPPORTED_SERVICE;
        if (!*out) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetChannelCount(UINT32 *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        *out = channels_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetChannelVolume(UINT32 index, float value) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (index >= channels_ || !valid_volume(value)) return E_INVALIDARG;
        levels_[index] = value;
        return update_volume();
    }
    HRESULT STDMETHODCALLTYPE GetChannelVolume(UINT32 index, float *value) override {
        if (!value) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (index >= channels_) return E_INVALIDARG;
        *value = levels_[index];
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetAllVolumes(UINT32 count, const float *values) override {
        if (!values) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (count != channels_) return E_INVALIDARG;
        for (UINT32 i = 0; i < count; ++i) if (!valid_volume(values[i])) return E_INVALIDARG;
        for (UINT32 i = 0; i < count; ++i) levels_[i] = values[i];
        return update_volume();
    }
    HRESULT STDMETHODCALLTYPE GetAllVolumes(UINT32 count, float *values) override {
        if (!values) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (count != channels_) return E_INVALIDARG;
        for (UINT32 i = 0; i < count; ++i) values[i] = levels_[i];
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMasterVolume(float value) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (!valid_volume(value)) return E_INVALIDARG;
        if (master_volume_) return master_volume_->SetMasterVolume(value, nullptr);
        master_ = value;
        pending_master_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMasterVolume(float *value) override {
        if (!value) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (master_volume_) return master_volume_->GetMasterVolume(value);
        *value = master_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMute(BOOL mute) override {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (master_volume_) return master_volume_->SetMute(mute, nullptr);
        muted_ = mute != FALSE;
        pending_mute_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMute(BOOL *mute) override {
        if (!mute) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (master_volume_) return master_volume_->GetMute(mute);
        *mute = muted_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetGroupingParam(REFGUID group) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : policy_ ? policy_->SetGroupingParam(&group, nullptr) : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE GetGroupingParam(GUID *group) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : policy_ ? policy_->GetGroupingParam(group) : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE SetDisplayName(LPCWSTR name) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : policy_ ? policy_->SetDisplayName(name, nullptr) : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayName(LPWSTR *name) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : policy_ ? policy_->GetDisplayName(name) : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE SetIconPath(LPCWSTR path) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : policy_ ? policy_->SetIconPath(path, nullptr) : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE GetIconPath(LPWSTR *path) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : policy_ ? policy_->GetIconPath(path) : MF_E_NOT_INITIALIZED;
    }
};
}

extern "C" HRESULT WINAPI MFCreateAudioRenderer(IMFAttributes *attributes, IMFMediaSink **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto *sink = make<AudioRenderer>();
    if (!sink) return E_OUTOFMEMORY;
    const HRESULT hr = sink->initialize(attributes);
    if (SUCCEEDED(hr)) *out = sink;
    else sink->Release();
    return hr;
}
