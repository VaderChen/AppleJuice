// 封裝已編碼的媒體樣本，共用串流接收端、時鐘及非同步收尾。ASF 接收端以公開的 ASF 內容資訊、多工器與索引器寫出
// 標頭、資料封包與索引，串流接收端依內容資訊的設定檔建立（識別碼為 ASF 串流編號）。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <wmcontainer.h>
#include <ole2.h>
#include "guest_mf_com.hpp"
#include "mf_container_mux_abi.h"

extern "C" HRESULT WINAPI CreateMux(DWORD, BOOL, BOOL, const ULONGLONG *, IUnknown **);
extern "C" HRESULT WINAPI ConfigureMuxTrack(IUnknown *, DWORD, IMFMediaType *, BOOL);
extern "C" HRESULT WINAPI WriteMuxSample(IUnknown *, DWORD, const MfMuxPacketTime *, const BYTE *, DWORD, IMFMediaBuffer **);
extern "C" HRESULT WINAPI FinalizeMux(IUnknown *, MfMuxPatch *, IMFMediaBuffer **);
extern "C" HRESULT WINAPI FlushMuxTrack(IUnknown *, DWORD);

namespace {
using namespace guest_mf;

constexpr GUID no_extension{};
constexpr DWORD adts_header_size = 7;
constexpr DWORD mp3_header_size = 26;
constexpr UINT32 aac_rates[]{96000, 88200, 64000, 48000, 44100, 32000, 24000,
                            22050, 16000, 12000, 11025, 8000, 7350};

enum class Codec { Mp3, Aac, Ac3, Container, Asf };

// 啟用物件的私有屬性（與宿主 mf_asf_profile_exports.inc 相同，見 mf_container_mux_abi.h）。
constexpr GUID asf_sink_url{0x6c1a6f0e, 0x3b0e, 0x4c38, {0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x01}};
constexpr GUID asf_sink_content{0x6c1a6f0e, 0x3b0e, 0x4c38, {0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x02}};
constexpr GUID asf_sink_creator{0x6c1a6f0e, 0x3b0e, 0x4c38, {0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x03}};
constexpr GUID asf_sink_streaming{0x6c1a6f0e, 0x3b0e, 0x4c38, {0x9e, 0x7a, 0x1f, 0x2d, 0x5a, 0x8b, 0x3c, 0x04}};
constexpr unsigned max_streams = 127;

struct AudioFormat {
    bool add_adts{};
    UINT32 object_type{2}, rate_index{15}, channel_config{};
};

UINT32 aac_rate_index(UINT32 rate) {
    for (UINT32 index = 0; index < sizeof(aac_rates) / sizeof(aac_rates[0]); ++index)
        if (aac_rates[index] == rate) return index;
    return 15;
}

struct ConfigBits {
    const BYTE *data;
    UINT32 size, offset{};

    bool read(UINT32 count, UINT32& value) {
        if ((offset + count + 7) / 8 > size) return false;
        value = 0;
        for (UINT32 bit = 0; bit < count; ++bit, ++offset)
            value = (value << 1) | ((data[offset / 8] >> (7 - offset % 8)) & 1U);
        return true;
    }

    bool frequency(UINT32& index) {
        if (!read(4, index)) return false;
        if (index == 15) {
            UINT32 rate = 0;
            if (!read(24, rate)) return false;
            index = aac_rate_index(rate);
        }
        return index < sizeof(aac_rates) / sizeof(aac_rates[0]);
    }
};

HRESULT aac_config(IMFMediaType *type, AudioFormat& format, bool allow_partial) {
    UINT32 payload = 0;
    const HRESULT payload_status = type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &payload);
    if ((FAILED(payload_status) && payload_status != MF_E_ATTRIBUTENOTFOUND) || payload > 1)
        return MF_E_INVALIDMEDIATYPE;
    if (payload == 1) return S_OK;
    format.add_adts = true;

    BYTE *blob = nullptr;
    UINT32 size = 0;
    const HRESULT blob_status = type->GetAllocatedBlob(MF_MT_USER_DATA, &blob, &size);
    if (SUCCEEDED(blob_status)) {
        // HEAACWAVEINFO 在 WAVEFORMATEX 後有固定的 12 位元組，接著是 AudioSpecificConfig。
        constexpr UINT32 extension_size = 12;
        bool valid = size > extension_size && blob;
        if (valid) {
            ConfigBits bits{blob + extension_size, size - extension_size};
            valid = bits.read(5, format.object_type) && bits.frequency(format.rate_index) &&
                    bits.read(4, format.channel_config);
            if (valid && (format.object_type == 5 || format.object_type == 29)) {
                UINT32 extension_rate = 0;
                valid = bits.frequency(extension_rate) && bits.read(5, format.object_type);
            }
            valid = valid && format.object_type >= 1 && format.object_type <= 4 && format.channel_config <= 7;
        }
        CoTaskMemFree(blob);
        return valid ? S_OK : MF_E_INVALIDMEDIATYPE;
    }
    if (blob_status != MF_E_ATTRIBUTENOTFOUND) return blob_status;

    UINT32 rate = 0, channels = 0;
    const HRESULT rate_status = type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    const HRESULT channels_status = type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    if (allow_partial && rate_status == MF_E_ATTRIBUTENOTFOUND && channels_status == MF_E_ATTRIBUTENOTFOUND)
        return S_OK;
    format.rate_index = aac_rate_index(rate);
    format.channel_config = channels == 8 ? 7 : channels;
    if (FAILED(rate_status) || FAILED(channels_status) || format.rate_index == 15 ||
        !channels || channels == 7 || channels > 8)
        return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

const GUID& subtype_for(Codec codec, DWORD index) {
    if (codec == Codec::Mp3) return MFAudioFormat_MP3;
    if (codec == Codec::Aac) return MFAudioFormat_AAC;
    return index ? MFAudioFormat_Dolby_DDPlus : MFAudioFormat_Dolby_AC3;
}

HRESULT audio_format(Codec codec, IMFMediaType *type, AudioFormat& format, bool allow_partial) {
    GUID major{}, subtype{};
    if (FAILED(type->GetMajorType(&major)) || major != MFMediaType_Audio ||
        FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype))) return MF_E_INVALIDMEDIATYPE;
    if (subtype != subtype_for(codec, 0) && subtype != subtype_for(codec, 1))
        return MF_E_INVALIDMEDIATYPE;
    return codec == Codec::Aac ? aac_config(type, format, allow_partial) : S_OK;
}

class MediaSink final : public IMFFinalizableMediaSink, public IMFClockStateSink, public IMFMediaEventGenerator {
    struct StreamState {
        Ref<IMFMediaEventQueue> events;
        Ref<IMFMediaType> type;
        AudioFormat format;
    };
    class Stream final : public IMFStreamSink, public IMFMediaTypeHandler {
        MediaSink *owner_{};
        unsigned index_{};
        MediaSink& sink() const { return *owner_; }
        StreamState& slot() const { return owner_->slots_[index_]; }
    public:
        void bind(MediaSink *owner, unsigned index) { owner_ = owner; index_ = index; }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            if (iid == IID_IUnknown || iid == __uuidof(IMFStreamSink) || iid == __uuidof(IMFMediaEventGenerator))
                *out = static_cast<IMFStreamSink *>(this);
            else if (iid == __uuidof(IMFMediaTypeHandler))
                *out = static_cast<IMFMediaTypeHandler *>(this);
            else return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return sink().AddRef(); }
        ULONG STDMETHODCALLTYPE Release() override { return sink().Release(); }
        HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent **out) override {
            return slot().events->GetEvent(flags, out);
        }
        HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override {
            return slot().events->BeginGetEvent(callback, state);
        }
        HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **out) override {
            return slot().events->EndGetEvent(result, out);
        }
        HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType event, REFGUID extended, HRESULT status,
                                              const PROPVARIANT *value) override {
            return slot().events->QueueEventParamVar(event, extended, status, value);
        }
        HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_STREAMSINK_REMOVED;
            *out = &sink();
            sink().AddRef();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD *out) override {
            if (!out) return E_POINTER;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_STREAMSINK_REMOVED;
            *out = sink().id(index_);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_STREAMSINK_REMOVED;
            *out = this;
            AddRef();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample *sample) override { return sink().write_sample(index_, sample); }
        HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT *,
                                               const PROPVARIANT *context) override {
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_STREAMSINK_REMOVED;
            if (sink().busy_ || sink().finalized_) return MF_E_INVALIDREQUEST;
            if (type < MFSTREAMSINK_MARKER_DEFAULT || type > MFSTREAMSINK_MARKER_EVENT) return E_INVALIDARG;
            return QueueEvent(MEStreamSinkMarker, no_extension, sink().write_status_, context);
        }
        HRESULT STDMETHODCALLTYPE Flush() override {
            Lock lock(sink().lock_);
            // 只清理未寫入的封裝資料，保留目的串流上已寫入的部分。
            if (sink().closed_) return MF_E_STREAMSINK_REMOVED;
            if (sink().busy_ || sink().finalized_) return MF_E_INVALIDREQUEST;
            return sink().mux_ ? FlushMuxTrack(sink().mux_.get(), index_) : S_OK;
        }
        HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(IMFMediaType *type, IMFMediaType **closest) override {
            if (closest) *closest = nullptr;
            if (!type) return E_POINTER;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_SHUTDOWN;
            return sink().set_media_type(index_, type, true, true);
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD *out) override {
            if (!out) return E_POINTER;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_SHUTDOWN;
            *out = sink().type_count();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD index, IMFMediaType **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_SHUTDOWN;
            if (index >= sink().type_count()) return MF_E_NO_MORE_TYPES;
            if (sink().mux_ || sink().codec_ == Codec::Asf) return GetCurrentMediaType(out);
            Ref<IMFMediaType> type;
            HRESULT hr = MFCreateMediaType(type.put());
            if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, subtype_for(sink().codec_, index));
            if (SUCCEEDED(hr) && sink().codec_ == Codec::Aac) hr = type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, index);
            if (SUCCEEDED(hr)) {
                *out = type.get();
                (*out)->AddRef();
            }
            return hr;
        }
        HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType *type) override {
            return sink().set_media_type(index_, type, false, false);
        }
        HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_SHUTDOWN;
            if (!slot().type) return MF_E_NOT_INITIALIZED;
            *out = slot().type.get();
            (*out)->AddRef();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMajorType(GUID *out) override {
            if (!out) return E_POINTER;
            Lock lock(sink().lock_);
            if (sink().closed_) return MF_E_SHUTDOWN;
            if (sink().codec_ == Codec::Asf) return slot().type ? slot().type->GetMajorType(out) : MF_E_NOT_INITIALIZED;
            *out = sink().mux_ && index_ == 0 ? MFMediaType_Video : MFMediaType_Audio;
            return S_OK;
        }
    };

    class Finalizer final : public IMFAsyncCallback {
        Lifetime life_;
        Ref<MediaSink> sink_;
        Ref<IMFAsyncResult> completion_;
    public:
        Finalizer(MediaSink *sink, IMFAsyncResult *completion) : sink_(sink), completion_(completion) {}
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
        HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *) override { return sink_->finish(completion_.get()); }
    };

    Lifetime life_;
    CRITICAL_SECTION lock_;
    const Codec codec_;
    Stream streams_[max_streams];
    StreamState slots_[max_streams];
    DWORD ids_[max_streams]{};
    unsigned asf_count_{};
    bool streaming_{};
    QWORD base_{};
    DWORD header_size_{};
    Ref<IMFASFContentInfo> info_;
    Ref<IMFASFMultiplexer> asf_mux_;
    Ref<IMFASFIndexer> indexer_;
    Ref<IMFByteStream> output_;
    Ref<IMFMediaEventQueue> events_;
    Ref<IMFPresentationClock> clock_;
    Ref<IUnknown> mux_;
    IMFAsyncResult *pending_finalize_{};
    HRESULT write_status_{S_OK};
    MFCLOCK_STATE clock_state_{MFCLOCK_STATE_INVALID};
    bool busy_{}, closed_{}, finalized_{}, changing_clock_{}, wrote_header_{}, wrote_data_{};

    struct Operation {
        bool& busy;
        explicit Operation(bool& flag) : busy(flag) { busy = true; }
        ~Operation() { busy = false; }
    };

    unsigned slot_count() const { return codec_ == Codec::Asf ? asf_count_ : 2; }
    DWORD id(unsigned index) const {
        if (codec_ == Codec::Asf) return ids_[index];
        return index && slots_[0].events ? 2 : 1;
    }
    DWORD type_count() const { return mux_ || codec_ == Codec::Mp3 || codec_ == Codec::Asf ? 1 : 2; }

    // ASF：寫出開始前，依內容資訊目前的設定檔重建串流接收端（設定檔可再以 SetProfile 改變）；事件佇列保留重用。
    HRESULT sync_streams() {
        if (codec_ != Codec::Asf || wrote_header_) return S_OK;
        Ref<IMFASFProfile> profile;
        HRESULT hr = info_->GetProfile(profile.put());
        if (hr == MF_E_NOT_INITIALIZED) {
            asf_count_ = 0;
            return S_OK;
        }
        DWORD count = 0;
        if (SUCCEEDED(hr)) hr = profile->GetStreamCount(&count);
        if (SUCCEEDED(hr) && count > max_streams) hr = MF_E_INVALIDSTREAMNUMBER;
        for (DWORD index = 0; SUCCEEDED(hr) && index < count; ++index) {
            WORD number = 0;
            Ref<IMFASFStreamConfig> config;
            Ref<IMFMediaType> type;
            hr = profile->GetStream(index, &number, config.put());
            if (SUCCEEDED(hr)) hr = config->GetMediaType(type.put());
            if (SUCCEEDED(hr) && !slots_[index].events) hr = MFCreateEventQueue(slots_[index].events.put());
            if (SUCCEEDED(hr)) {
                ids_[index] = number;
                slots_[index].type.reset(type.get());
            }
        }
        if (SUCCEEDED(hr)) asf_count_ = count;
        return hr;
    }
    HRESULT set_media_type(unsigned index, IMFMediaType *type, bool allow_partial, bool validate_only) {
        if (!type) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (busy_ || (!validate_only && finalized_)) return MF_E_INVALIDREQUEST;
        auto& slot = slots_[index];
        if (!mux_ && wrote_data_) {
            DWORD flags = 0;
            const HRESULT hr = slot.type->IsEqual(type, &flags);
            return hr == S_FALSE ? MF_E_INVALIDMEDIATYPE : hr;
        }
        Operation operation(busy_);
        AudioFormat format;
        Ref<IMFMediaType> copy;
        HRESULT hr = MFCreateMediaType(copy.put());
        if (SUCCEEDED(hr)) hr = type->CopyAllItems(copy.get());
        if (SUCCEEDED(hr)) {
            if (codec_ == Codec::Asf) {
                // 串流格式由設定檔決定：只接受相同主要型別。
                GUID wanted{}, given{};
                hr = slot.type ? slot.type->GetMajorType(&wanted) : MF_E_NOT_INITIALIZED;
                if (SUCCEEDED(hr)) hr = copy->GetMajorType(&given);
                if (SUCCEEDED(hr) && wanted != given) hr = MF_E_INVALIDMEDIATYPE;
            } else {
                hr = mux_ ? ConfigureMuxTrack(mux_.get(), index, copy.get(), validate_only) :
                    audio_format(codec_, copy.get(), format, allow_partial);
            }
        }
        if (SUCCEEDED(hr) && !validate_only) {
            slot.type.reset(copy.get());
            slot.format = format;
        }
        return hr;
    }

    HRESULT write_bytes(const BYTE *data, ULONG length) {
        while (length) {
            ULONG actual = 0;
            const HRESULT hr = output_->Write(data, length, &actual);
            if (FAILED(hr)) return write_status_ = hr;
            if (!actual || actual > length) return write_status_ = STG_E_WRITEFAULT;
            data += actual;
            length -= actual;
        }
        return S_OK;
    }
    HRESULT write_mp3_header() {
        if (codec_ != Codec::Mp3 || wrote_header_) return S_OK;
        // ID3v2.3 的 TFLT 欄位描述 Layer III 音訊，無須改寫串流開頭。
        constexpr BYTE tag[mp3_header_size]{'I','D','3',3,0,0,0,0,0,16,
            'T','F','L','T',0,0,0,6,0,0,0,'M','P','G','/','3'};
        const HRESULT hr = write_bytes(tag, sizeof(tag));
        if (SUCCEEDED(hr)) wrote_header_ = true;
        return hr;
    }
    HRESULT write_packet(const AudioFormat& format, const BYTE *data, DWORD length) {
        if (!data || !length) return MF_E_INVALID_STREAM_DATA;
        if (format.add_adts) {
            if (format.rate_index == 15) return MF_E_INVALIDMEDIATYPE;
            if (length > 0x1fff - adts_header_size) return MF_E_INVALID_STREAM_DATA;
            const UINT32 size = length + adts_header_size;
            const UINT32 channels = format.channel_config;
            // MPEG-4，無 CRC，單一 raw_data_block，VBR 的緩衝區充足度為 0x7ff。
            const BYTE header[adts_header_size]{0xff, 0xf1,
                static_cast<BYTE>(((format.object_type - 1) << 6) | (format.rate_index << 2) | (channels >> 2)),
                static_cast<BYTE>((channels << 6) | (size >> 11)),
                static_cast<BYTE>(size >> 3),
                static_cast<BYTE>((size << 5) | 0x1f), 0xfc};
            const HRESULT hr = write_bytes(header, sizeof(header));
            if (FAILED(hr)) return hr;
        }
        const HRESULT hr = write_mp3_header();
        return FAILED(hr) ? hr : write_bytes(data, length);
    }
    HRESULT write_output_buffer(IMFMediaBuffer *buffer) {
        if (!buffer) return S_OK;
        BYTE *data = nullptr;
        DWORD size = 0;
        HRESULT hr = buffer->Lock(&data, nullptr, &size);
        if (FAILED(hr)) return write_status_ = hr;
        hr = write_bytes(data, size);
        const HRESULT unlocked = buffer->Unlock();
        if (FAILED(hr)) return hr;
        if (FAILED(unlocked)) write_status_ = unlocked;
        return unlocked;
    }

    HRESULT write_container_sample(unsigned index, IMFSample *sample, const BYTE *data, DWORD size) {
        MfMuxPacketTime time{};
        HRESULT hr = sample->GetSampleTime(&time.pts);
        if (FAILED(hr)) return hr;
        LONGLONG duration = 0;
        hr = sample->GetSampleDuration(&duration);
        if (FAILED(hr) && hr != MF_E_NO_SAMPLE_DURATION) return hr;
        if (duration < 0) return MF_E_INVALID_STREAM_DATA;
        time.duration = duration;
        UINT64 decode_time = static_cast<UINT64>(time.pts);
        sample->GetUINT64(MFSampleExtension_DecodeTimestamp, &decode_time);
        time.dts = static_cast<LONGLONG>(decode_time);
        UINT32 clean = 0;
        if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)))
            time.flags = MF_MUX_CLEAN_POINT_SET | (clean ? MF_MUX_CLEAN_POINT : 0);
        Ref<IMFMediaBuffer> payload;
        hr = WriteMuxSample(mux_.get(), index, &time, data, size, payload.put());
        if (hr == E_OUTOFMEMORY) write_status_ = hr;
        return FAILED(hr) ? hr : write_output_buffer(payload.get());
    }

    HRESULT finish_container() {
        MfMuxPatch patch{};
        Ref<IMFMediaBuffer> payload;
        HRESULT hr = FinalizeMux(mux_.get(), &patch, payload.put());
        if (SUCCEEDED(hr)) hr = write_output_buffer(payload.get());
        if (FAILED(hr) || !patch.size) return hr;
        QWORD end = 0;
        hr = output_->GetCurrentPosition(&end);
        if (SUCCEEDED(hr)) hr = output_->SetCurrentPosition(patch.offset);
        if (FAILED(hr)) return hr;
        BYTE size[8];
        for (unsigned index = 0; index < sizeof(size); ++index)
            size[index] = static_cast<BYTE>(patch.size >> (56 - index * 8));
        hr = write_bytes(size, sizeof(size));
        const HRESULT restored = output_->SetCurrentPosition(end);
        return FAILED(hr) ? hr : restored;
    }

    // ASF：第一次寫出時建立多工器與（檔案接收端的）索引器並寫入廣播標頭；之後每個封包寫出並交給索引器。
    HRESULT start_asf() {
        if (wrote_header_) return S_OK;
        HRESULT hr = sync_streams();  // 標頭與多工器依目前設定檔建立，串流接收端從此固定
        if (SUCCEEDED(hr)) hr = MFCreateASFMultiplexer(asf_mux_.put());
        if (SUCCEEDED(hr)) hr = asf_mux_->Initialize(info_.get());
        if (SUCCEEDED(hr) && !streaming_) {
            hr = MFCreateASFIndexer(indexer_.put());
            if (SUCCEEDED(hr)) hr = indexer_->SetFlags(MFASF_INDEXER_WRITE_NEW_INDEX);
            if (SUCCEEDED(hr)) hr = indexer_->Initialize(info_.get());
        }
        Ref<IMFMediaBuffer> header;
        DWORD size = 0;
        if (SUCCEEDED(hr)) hr = info_->GenerateHeader(nullptr, &size);
        if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer(size, header.put());
        if (SUCCEEDED(hr)) hr = info_->GenerateHeader(header.get(), &size);
        if (SUCCEEDED(hr)) hr = write_output_buffer(header.get());
        if (SUCCEEDED(hr)) {
            header_size_ = size;
            wrote_header_ = true;
        }
        return hr;
    }
    HRESULT drain_asf() {
        for (;;) {
            DWORD status = 0;
            Ref<IMFSample> packet;
            HRESULT hr = asf_mux_->GetNextPacket(&status, packet.put());
            if (FAILED(hr)) return hr;
            if (!packet) return S_OK;
            if (indexer_) {
                hr = indexer_->GenerateIndexEntries(packet.get());
                if (FAILED(hr)) return hr;
            }
            Ref<IMFMediaBuffer> bytes;
            hr = packet->ConvertToContiguousBuffer(bytes.put());
            if (SUCCEEDED(hr)) hr = write_output_buffer(bytes.get());
            if (FAILED(hr)) return hr;
        }
    }
    HRESULT write_asf_sample(unsigned index, IMFSample *sample) {
        HRESULT hr = start_asf();
        if (SUCCEEDED(hr) && index >= asf_count_) hr = MF_E_STREAMSINK_REMOVED;  // 設定檔已不含此串流
        if (SUCCEEDED(hr)) hr = asf_mux_->ProcessSample(static_cast<WORD>(ids_[index]), sample, 0);
        if (SUCCEEDED(hr)) hr = drain_asf();
        return hr;
    }
    // 收尾：送出未滿的封包、End 寫回最終標頭；檔案接收端再附加索引並回到開頭改寫標頭（檔案大小含索引）。
    HRESULT finish_asf() {
        HRESULT hr = start_asf();
        if (SUCCEEDED(hr)) hr = asf_mux_->Flush();
        if (SUCCEEDED(hr)) hr = drain_asf();
        if (SUCCEEDED(hr)) hr = asf_mux_->End(info_.get());
        if (FAILED(hr) || streaming_) return hr;
        QWORD index_size = 0;
        hr = indexer_->CommitIndex(info_.get());
        if (SUCCEEDED(hr)) hr = indexer_->GetIndexWriteSpace(&index_size);
        if (SUCCEEDED(hr) && index_size) {
            Ref<IMFMediaBuffer> index;
            hr = index_size > 0x7fffffff ? E_OUTOFMEMORY : MFCreateMemoryBuffer(static_cast<DWORD>(index_size), index.put());
            if (SUCCEEDED(hr)) hr = indexer_->GetCompletedIndex(index.get(), 0);
            if (SUCCEEDED(hr)) hr = write_output_buffer(index.get());
        }
        Ref<IMFMediaBuffer> header;
        DWORD size = 0;
        QWORD end = 0;
        if (SUCCEEDED(hr)) hr = info_->GenerateHeader(nullptr, &size);
        if (SUCCEEDED(hr) && size != header_size_) hr = E_UNEXPECTED;
        if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer(size, header.put());
        if (SUCCEEDED(hr)) hr = info_->GenerateHeader(header.get(), &size);
        if (SUCCEEDED(hr)) hr = output_->GetCurrentPosition(&end);
        if (SUCCEEDED(hr)) hr = patch_file_size(header.get(), end - base_);
        if (SUCCEEDED(hr)) hr = output_->SetCurrentPosition(base_);
        if (SUCCEEDED(hr)) hr = write_output_buffer(header.get());
        const HRESULT restored = SUCCEEDED(hr) ? output_->SetCurrentPosition(end) : S_OK;
        return FAILED(hr) ? hr : restored;
    }
    // File Properties（8CABDCA1-A947-11CF-8EE4-00C00C205365）的 File Size 欄位（物件開頭起 40）改成實際檔案大小。
    static HRESULT patch_file_size(IMFMediaBuffer *header, QWORD total) {
        static constexpr BYTE file_properties[16]{0xa1, 0xdc, 0xab, 0x8c, 0x47, 0xa9, 0xcf, 0x11,
                                                  0x8e, 0xe4, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65};
        BYTE *data = nullptr;
        DWORD length = 0;
        HRESULT hr = header->Lock(&data, nullptr, &length);
        if (FAILED(hr)) return hr;
        hr = MF_E_ASF_INVALIDDATA;
        for (DWORD at = 30; length >= 24 && at <= length - 24;) {
            QWORD size = 0;
            for (unsigned n = 0; n < 8; ++n) size |= QWORD{data[at + 16 + n]} << (8 * n);
            if (size < 24 || size > length - at) break;
            bool match = true;
            for (unsigned n = 0; n < 16; ++n) match = match && data[at + n] == file_properties[n];
            if (match && size >= 48) {
                for (unsigned n = 0; n < 8; ++n) data[at + 40 + n] = static_cast<BYTE>(total >> (8 * n));
                hr = S_OK;
                break;
            }
            at += static_cast<DWORD>(size);
        }
        const HRESULT unlocked = header->Unlock();
        return FAILED(hr) ? hr : unlocked;
    }

    HRESULT write_sample(unsigned index, IMFSample *sample) {
        if (!sample) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_STREAMSINK_REMOVED;
        if (finalized_ || busy_) return MF_E_INVALIDREQUEST;
        if (FAILED(write_status_)) return write_status_;
        auto& slot = slots_[index];
        if (!slot.type) return MF_E_NOT_INITIALIZED;
        if (clock_state_ == MFCLOCK_STATE_PAUSED || clock_state_ == MFCLOCK_STATE_STOPPED)
            return MF_E_NOTACCEPTING;
        Operation operation(busy_);
        if (codec_ == Codec::Asf) {
            // 多工器自行取用樣本內容；寫出失敗後之後的寫入都回報同一個錯誤。
            const HRESULT written = write_asf_sample(index, sample);
            if (FAILED(written)) {
                if (written != MF_E_INVALIDSTREAMNUMBER && written != E_INVALIDARG && written != MF_E_NO_SAMPLE_TIMESTAMP)
                    write_status_ = written;
                return written;
            }
            wrote_data_ = true;
            if (clock_state_ == MFCLOCK_STATE_RUNNING)
                streams_[index].QueueEvent(MEStreamSinkRequestSample, no_extension, S_OK, nullptr);
            return S_OK;
        }
        Ref<IMFMediaBuffer> buffer;
        HRESULT hr = sample->ConvertToContiguousBuffer(buffer.put());
        if (FAILED(hr)) return hr;
        if (!buffer) return E_UNEXPECTED;
        BYTE *data = nullptr;
        DWORD length = 0, capacity = 0;
        hr = buffer->Lock(&data, &capacity, &length);
        if (FAILED(hr)) return hr;
        if (length > capacity || !data || !length) hr = MF_E_INVALID_STREAM_DATA;
        else if (mux_) hr = write_container_sample(index, sample, data, length);
        else hr = write_packet(slot.format, data, length);
        const HRESULT unlocked = buffer->Unlock();
        if (FAILED(hr)) return hr;
        wrote_data_ = true;
        if (FAILED(unlocked)) return write_status_ = unlocked;
        if (clock_state_ == MFCLOCK_STATE_RUNNING)
            streams_[index].QueueEvent(MEStreamSinkRequestSample, no_extension, S_OK, nullptr);
        return S_OK;
    }

    HRESULT clock_event(MFCLOCK_STATE state, MediaEventType event) {
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (changing_clock_ || finalized_) return S_OK;
        clock_state_ = state;
        HRESULT status = sync_streams();
        for (unsigned index = 0; index < slot_count(); ++index) {
            if (!slots_[index].events) continue;
            auto& stream = streams_[index];
            HRESULT hr = mux_ && state == MFCLOCK_STATE_STOPPED ? FlushMuxTrack(mux_.get(), index) : S_OK;
            if (SUCCEEDED(hr)) hr = stream.QueueEvent(event, no_extension, S_OK, nullptr);
            if (SUCCEEDED(hr) && state == MFCLOCK_STATE_RUNNING)
                hr = stream.QueueEvent(MEStreamSinkRequestSample, no_extension, S_OK, nullptr);
            if (FAILED(hr) && SUCCEEDED(status)) status = hr;
        }
        return status;
    }

    HRESULT finish(IMFAsyncResult *result) {
        HRESULT status;
        {
            Lock lock(lock_);
            Operation operation(busy_);
            status = closed_ ? MF_E_SHUTDOWN : write_status_;
            if (SUCCEEDED(status))
                status = codec_ == Codec::Asf ? finish_asf() : mux_ ? finish_container() : write_mp3_header();
            if (SUCCEEDED(status)) status = output_->Flush();
        }
        const HRESULT hr = result->SetStatus(status);
        return FAILED(hr) ? hr : MFInvokeCallback(result);
    }

public:
    MediaSink(Codec codec, IMFByteStream *output) : codec_(codec), output_(output) {
        for (unsigned index = 0; index < max_streams; ++index) streams_[index].bind(this, index);
        InitializeCriticalSection(&lock_);
    }
    ~MediaSink() {
        if (!closed_) stop_queues();
        DeleteCriticalSection(&lock_);
    }
    HRESULT stop_queues() {
        HRESULT hr = events_ ? events_->Shutdown() : S_OK;
        for (auto& slot : slots_) {
            if (!slot.events) continue;
            const HRESULT stopped = slot.events->Shutdown();
            if (SUCCEEDED(hr)) hr = stopped;
        }
        return hr;
    }
    // ASF：沿用給定的內容資訊（啟用物件），否則建立新的，由應用程式以 QueryInterface 取得後設定。
    HRESULT initialize_asf(IMFASFContentInfo *info, bool streaming) {
        streaming_ = streaming;
        HRESULT hr = output_->GetCurrentPosition(&base_);
        if (SUCCEEDED(hr)) {
            if (info) info_.reset(info);
            else hr = MFCreateASFContentInfo(info_.put());
        }
        if (SUCCEEDED(hr)) hr = MFCreateEventQueue(events_.put());
        if (SUCCEEDED(hr)) {
            Lock lock(lock_);
            hr = sync_streams();
        }
        return hr;
    }
    HRESULT initialize(IMFMediaType *primary, IMFMediaType *secondary, DWORD packaging) {
        HRESULT hr = S_OK;
        if (codec_ == Codec::Container) {
            QWORD base = 0;
            hr = output_->GetCurrentPosition(&base);
            if (SUCCEEDED(hr)) hr = CreateMux(packaging, primary != nullptr, secondary != nullptr, &base, mux_.put());
            if (SUCCEEDED(hr)) hr = MFCreateEventQueue(events_.put());
        }
        IMFMediaType *types[]{primary, secondary};
        for (unsigned index = 0; SUCCEEDED(hr) && index < 2; ++index) {
            if (!types[index] && !(codec_ == Codec::Mp3 && index == 0)) continue;
            hr = MFCreateEventQueue(slots_[index].events.put());
            if (SUCCEEDED(hr) && types[index]) hr = set_media_type(index, types[index], true, false);
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFMediaSink) || iid == __uuidof(IMFFinalizableMediaSink))
            *out = static_cast<IMFFinalizableMediaSink *>(this);
        else if (iid == __uuidof(IMFClockStateSink))
            *out = static_cast<IMFClockStateSink *>(this);
        else if (iid == __uuidof(IMFMediaEventGenerator) && events_)
            *out = static_cast<IMFMediaEventGenerator *>(this);
        else if (iid == __uuidof(IMFASFContentInfo) && info_)
            return info_->QueryInterface(iid, out);  // 接收端的內容資訊（設定檔與編碼屬性）
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent **out) override {
        return events_ ? events_->GetEvent(flags, out) : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override {
        return events_ ? events_->BeginGetEvent(callback, state) : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **out) override {
        return events_ ? events_->EndGetEvent(result, out) : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType event, REFGUID extended, HRESULT status,
                                         const PROPVARIANT *value) override {
        return events_ ? events_->QueueEventParamVar(event, extended, status, value) : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        *out = MEDIASINK_FIXED_STREAMS | MEDIASINK_RATELESS;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD, IMFMediaType *, IMFStreamSink **out) override {
        if (out) *out = nullptr;
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD *out) override {
        if (!out) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        const HRESULT hr = sync_streams();
        if (FAILED(hr)) return hr;
        unsigned count = 0;
        for (unsigned slot = 0; slot < slot_count(); ++slot) count += unsigned(bool(slots_[slot].events));
        *out = count;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(DWORD index, IMFStreamSink **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        const HRESULT hr = sync_streams();
        if (FAILED(hr)) return hr;
        for (unsigned slot = 0; slot < slot_count(); ++slot) {
            if (!slots_[slot].events) continue;
            if (index--) continue;
            *out = &streams_[slot];
            (*out)->AddRef();
            return S_OK;
        }
        return MF_E_INVALIDINDEX;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(DWORD id, IMFStreamSink **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        const HRESULT hr = sync_streams();
        if (FAILED(hr)) return hr;
        for (unsigned slot = 0; slot < slot_count(); ++slot) {
            if (!slots_[slot].events || id != this->id(slot)) continue;
            *out = &streams_[slot];
            (*out)->AddRef();
            return S_OK;
        }
        return MF_E_INVALIDSTREAMNUMBER;
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock *clock) override {
        Ref<IMFPresentationClock> previous;
        {
            Lock lock(lock_);
            if (closed_) return MF_E_SHUTDOWN;
            if (busy_ || changing_clock_) return MF_E_INVALIDREQUEST;
            if (clock == clock_.get()) return S_OK;
            changing_clock_ = true;
            previous.reset(clock_.get());
        }
        HRESULT hr = clock ? clock->AddClockStateSink(this) : S_OK;
        if (SUCCEEDED(hr) && previous) {
            hr = previous->RemoveClockStateSink(this);
            if (FAILED(hr) && clock) clock->RemoveClockStateSink(this);
        }
        Lock lock(lock_);
        if (SUCCEEDED(hr)) {
            clock_.reset(clock);
            clock_state_ = MFCLOCK_STATE_INVALID;
        }
        changing_clock_ = false;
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
        Ref<IMFPresentationClock> previous;
        Ref<IMFByteStream> output;
        {
            Lock lock(lock_);
            if (closed_) return MF_E_SHUTDOWN;
            if (busy_ || changing_clock_) return MF_E_INVALIDREQUEST;
            closed_ = true;
            previous.reset(clock_.get());
            clock_.reset();
            for (auto& slot : slots_) slot.type.reset();
            mux_.reset();
            asf_mux_.reset();
            indexer_.reset();
            info_.reset();
            output.reset(output_.get());
            output_.reset();
        }
        if (previous) previous->RemoveClockStateSink(this);
        return stop_queues();
    }
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME, LONGLONG) override {
        return clock_event(MFCLOCK_STATE_RUNNING, MEStreamSinkStarted);
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME) override {
        return clock_event(MFCLOCK_STATE_RUNNING, MEStreamSinkStarted);
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME) override {
        return clock_event(MFCLOCK_STATE_PAUSED, MEStreamSinkPaused);
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME) override {
        return clock_event(MFCLOCK_STATE_STOPPED, MEStreamSinkStopped);
    }
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME, float) override {
        Lock lock(lock_);
        return closed_ ? MF_E_SHUTDOWN : S_OK;
    }
    HRESULT STDMETHODCALLTYPE BeginFinalize(IMFAsyncCallback *callback, IUnknown *state) override {
        if (!callback) return E_POINTER;
        Ref<IMFAsyncResult> result;
        Finalizer *worker;
        {
            Lock lock(lock_);
            if (closed_) return MF_E_SHUTDOWN;
            if (busy_ || finalized_ || changing_clock_) return MF_E_INVALIDREQUEST;
            Operation operation(busy_);
            const HRESULT hr = MFCreateAsyncResult(nullptr, callback, state, result.put());
            if (FAILED(hr)) return hr;
            worker = make<Finalizer>(this, result.get());
            if (!worker) return E_OUTOFMEMORY;
            finalized_ = true;
            pending_finalize_ = result.get();
        }
        const HRESULT hr = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, worker, nullptr);
        worker->Release();
        if (FAILED(hr)) {
            Lock lock(lock_);
            pending_finalize_ = nullptr;
            finalized_ = false;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EndFinalize(IMFAsyncResult *result) override {
        if (!result) return E_POINTER;
        Lock lock(lock_);
        if (closed_) return MF_E_SHUTDOWN;
        if (pending_finalize_ != result) return MF_E_INVALIDREQUEST;
        pending_finalize_ = nullptr;
        return result->GetStatus();
    }
};

HRESULT create_sink(Codec codec, IMFByteStream *output, IMFMediaType *primary, IMFMediaType *secondary,
                    DWORD packaging, IMFMediaSink **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!output) return E_POINTER;
    if (!primary && !secondary && codec != Codec::Mp3) return codec == Codec::Container ? E_INVALIDARG : E_POINTER;
    DWORD flags = 0;
    HRESULT hr = output->GetCapabilities(&flags);
    if (FAILED(hr)) return hr;
    DWORD required = MFBYTESTREAM_IS_WRITABLE;
    if (codec == Codec::Container) required |= MFBYTESTREAM_IS_SEEKABLE;
    if ((flags & required) != required) return E_INVALIDARG;
    auto *sink = make<MediaSink>(codec, output);
    if (!sink) return E_OUTOFMEMORY;
    hr = sink->initialize(primary, secondary, packaging);
    if (SUCCEEDED(hr)) *out = sink;
    else sink->Release();
    return hr;
}
}

// ASF 檔案接收端要能寫入與搜尋（收尾時改寫標頭）；串流接收端只需可寫入。
static HRESULT create_asf_sink(IMFByteStream *output, IMFASFContentInfo *info, bool streaming, IMFMediaSink **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!output) return E_POINTER;
    DWORD flags = 0;
    HRESULT hr = output->GetCapabilities(&flags);
    if (FAILED(hr)) return hr;
    const DWORD required = MFBYTESTREAM_IS_WRITABLE | (streaming ? 0 : MFBYTESTREAM_IS_SEEKABLE);
    if ((flags & required) != required) return E_FAIL;
    auto *sink = make<MediaSink>(Codec::Asf, output);
    if (!sink) return E_OUTOFMEMORY;
    hr = sink->initialize_asf(info, streaming);
    if (SUCCEEDED(hr)) *out = sink;
    else sink->Release();
    return hr;
}

extern "C" HRESULT WINAPI MFCreateASFMediaSink(IMFByteStream *output, IMFMediaSink **out) {
    return create_asf_sink(output, nullptr, false, out);
}

extern "C" HRESULT WINAPI MFCreateASFStreamingMediaSink(IMFByteStream *output, IMFMediaSink **out) {
    return create_asf_sink(output, nullptr, true, out);
}

// MFCreateASFMediaSinkActivate／MFCreateASFStreamingMediaSinkActivate 的 ActivateObject：讀回宿主放在啟用物件上的
// 內容資訊與輸出（檔名或建立 byte stream 的啟用物件）。
extern "C" HRESULT WINAPI CreateASFSinkFromActivate(IMFActivate *activation, IMFMediaSink **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!activation) return E_POINTER;
    Ref<IMFASFContentInfo> info;
    Ref<IMFByteStream> output;
    UINT32 streaming = 0;
    HRESULT hr = activation->GetUnknown(asf_sink_content, __uuidof(IMFASFContentInfo), reinterpret_cast<void **>(info.put()));
    if (SUCCEEDED(hr) && FAILED(activation->GetUINT32(asf_sink_streaming, &streaming))) streaming = 0;
    if (SUCCEEDED(hr) && streaming) {
        Ref<IMFActivate> creator;
        hr = activation->GetUnknown(asf_sink_creator, __uuidof(IMFActivate), reinterpret_cast<void **>(creator.put()));
        if (SUCCEEDED(hr)) hr = creator->ActivateObject(__uuidof(IMFByteStream), reinterpret_cast<void **>(output.put()));
    } else if (SUCCEEDED(hr)) {
        LPWSTR url = nullptr;
        UINT32 length = 0;
        hr = activation->GetAllocatedString(asf_sink_url, &url, &length);
        if (SUCCEEDED(hr)) hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, url, output.put());
        CoTaskMemFree(url);
    }
    return SUCCEEDED(hr) ? create_asf_sink(output.get(), info.get(), streaming != 0, out) : hr;
}

extern "C" HRESULT WINAPI MFCreateMP3MediaSink(IMFByteStream *output, IMFMediaSink **out) {
    return create_sink(Codec::Mp3, output, nullptr, nullptr, 0, out);
}

extern "C" HRESULT WINAPI MFCreateADTSMediaSink(IMFByteStream *output, IMFMediaType *type, IMFMediaSink **out) {
    return create_sink(Codec::Aac, output, type, nullptr, 0, out);
}

extern "C" HRESULT WINAPI MFCreateAC3MediaSink(IMFByteStream *output, IMFMediaType *type, IMFMediaSink **out) {
    return create_sink(Codec::Ac3, output, type, nullptr, 0, out);
}

extern "C" HRESULT WINAPI MFCreateMPEG4MediaSink(IMFByteStream *output, IMFMediaType *video,
                                       IMFMediaType *audio, IMFMediaSink **out) {
    return create_sink(Codec::Container, output, video, audio, MF_MUX_MP4, out);
}

extern "C" HRESULT WINAPI MFCreateFMPEG4MediaSink(IMFByteStream *output, IMFMediaType *video,
                                       IMFMediaType *audio, IMFMediaSink **out) {
    return create_sink(Codec::Container, output, video, audio, MF_MUX_FRAGMENTED, out);
}

extern "C" HRESULT WINAPI MFCreate3GPMediaSink(IMFByteStream *output, IMFMediaType *video,
                                       IMFMediaType *audio, IMFMediaSink **out) {
    return create_sink(Codec::Container, output, video, audio, MF_MUX_3GP, out);
}

#include "guest_mf_encoder.inc"
#include "guest_mf_transcode.inc"
#include "guest_mf_sample_grabber.inc"
