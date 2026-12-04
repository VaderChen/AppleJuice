// 向呼叫端提供的樣本複製資料與中繼資料。相容的 DXGI 子資源交由既有 D3D11 命令串流複製。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <string.h>
#include "guest_mf_com.hpp"

namespace {
using namespace guest_mf;

struct MediaLayout {
    GUID major{}, subtype{};
    UINT32 bytes{}, width{}, height{}, channels{}, sample_rate{}, bits_per_channel{}, block_align{};

    bool agrees(const MediaLayout& other) const {
        const auto match = [](UINT32 a, UINT32 b) { return !a || !b || a == b; };
        return major == other.major && subtype == other.subtype && width == other.width && height == other.height &&
               match(channels, other.channels) && match(sample_rate, other.sample_rate) &&
               match(bits_per_channel, other.bits_per_channel) && match(block_align, other.block_align);
    }
};

HRESULT media_layout(IMFMediaType *type, MediaLayout& layout) {
    HRESULT hr = type->GetMajorType(&layout.major);
    if (FAILED(hr)) return hr;
    if (layout.major != MFMediaType_Video && layout.major != MFMediaType_Audio) return MF_E_INVALIDMEDIATYPE;
    hr = type->GetGUID(MF_MT_SUBTYPE, &layout.subtype);
    if (FAILED(hr)) return hr;
    type->GetUINT32(MF_MT_SAMPLE_SIZE, &layout.bytes);
    if (layout.major == MFMediaType_Video) {
        UINT64 frame = 0;
        hr = type->GetUINT64(MF_MT_FRAME_SIZE, &frame);
        if (FAILED(hr)) return hr;
        layout.width = static_cast<UINT32>(frame >> 32);
        layout.height = static_cast<UINT32>(frame);
        if (!layout.width || !layout.height) return MF_E_INVALIDMEDIATYPE;
        UINT32 image_bytes = 0;
        if (SUCCEEDED(MFCalculateImageSize(layout.subtype, layout.width, layout.height, &image_bytes))) {
            if (layout.bytes < image_bytes) layout.bytes = image_bytes;
        } else if (!layout.bytes) {
            UINT32 compressed = FALSE;
            if (FAILED(type->GetUINT32(MF_MT_COMPRESSED, &compressed)) || !compressed) return MF_E_INVALIDMEDIATYPE;
        }
    } else {
        type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &layout.channels);
        type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &layout.sample_rate);
        type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &layout.bits_per_channel);
        type->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &layout.block_align);
        if (!layout.bytes) layout.bytes = layout.block_align;
    }
    return S_OK;
}

HRESULT clone_type(IMFMediaType *source, IMFMediaType **out) {
    Ref<IMFMediaType> type;
    HRESULT hr = MFCreateMediaType(type.put());
    if (SUCCEEDED(hr)) hr = source->CopyAllItems(type.get());
    if (SUCCEEDED(hr)) {
        *out = type.get();
        (*out)->AddRef();
    }
    return hr;
}

struct TextureSlice {
    Ref<ID3D11Texture2D> texture;
    Ref<ID3D11Device> device;
    D3D11_TEXTURE2D_DESC desc{};
    UINT index{}, width{}, height{};

    bool read(IMFMediaBuffer *buffer) {
        Ref<IMFDXGIBuffer> dxgi;
        if (FAILED(dxgi.query(buffer))) return false;
        if (FAILED(dxgi->GetSubresourceIndex(&index)) ||
            FAILED(dxgi->GetResource(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(texture.put()))) || !texture)
            return false;
        texture->GetDesc(&desc);
        if (!desc.MipLevels || desc.SampleDesc.Count != 1 || index/desc.MipLevels >= desc.ArraySize) return false;
        const UINT mip = index%desc.MipLevels;
        if (mip >= 32) return false;
        width = desc.Width >> mip;
        height = desc.Height >> mip;
        if (!width) width = 1;
        if (!height) height = 1;
        texture->GetDevice(device.put());
        return bool(device);
    }
};

HRESULT copy_texture(IMFMediaBuffer *source, IMFMediaBuffer *destination) {
    DWORD used = 0, capacity = 0, source_length = 0, destination_length = 0;
    Ref<IMF2DBuffer> input, output;
    if (FAILED(input.query(source)) || FAILED(output.query(destination)) ||
        FAILED(source->GetCurrentLength(&used)) || FAILED(destination->GetMaxLength(&capacity)) ||
        FAILED(input->GetContiguousLength(&source_length)) || FAILED(output->GetContiguousLength(&destination_length)) ||
        !used || used != source_length || used != destination_length || used > capacity)
        return S_FALSE;

    TextureSlice src, dst;
    if (!src.read(source) || !dst.read(destination) || src.device.get() != dst.device.get() ||
        src.width != dst.width || src.height != dst.height || src.desc.Format != dst.desc.Format ||
        dst.desc.Usage == D3D11_USAGE_IMMUTABLE || src.desc.Format == DXGI_FORMAT_NV12 ||
        src.desc.Format == DXGI_FORMAT_P010 || src.desc.Format == DXGI_FORMAT_P016)
        return S_FALSE;

    if (src.texture.get() != dst.texture.get() || src.index != dst.index) {
        Ref<ID3D11DeviceContext> context;
        dst.device->GetImmediateContext(context.put());
        if (!context) return E_FAIL;
        context->CopySubresourceRegion(dst.texture.get(), dst.index, 0, 0, 0, src.texture.get(), src.index, nullptr);
        const HRESULT hr = dst.device->GetDeviceRemovedReason();
        if (FAILED(hr)) return hr;
    }
    return destination->SetCurrentLength(used);
}

HRESULT copy_media_bytes(IMFSample *input, IMFMediaBuffer *target) {
    HRESULT hr = input->CopyToBuffer(target);
    if (hr != E_NOINTERFACE) return hr;

    // 部分樣本只認得自己的緩衝區。先複製到共用 MF 緩衝區，再填入外部提供的目的區塊。
    DWORD length = 0, capacity = 0;
    hr = input->GetTotalLength(&length);
    if (SUCCEEDED(hr)) hr = target->GetMaxLength(&capacity);
    if (FAILED(hr)) return hr;
    if (length > capacity) return MF_E_BUFFERTOOSMALL;
    Ref<IMFMediaBuffer> staging;
    hr = MFCreateMemoryBuffer(length ? length : 1, staging.put());
    if (SUCCEEDED(hr)) hr = input->CopyToBuffer(staging.get());
    if (FAILED(hr)) return hr;

    BYTE *source = nullptr, *destination = nullptr;
    DWORD used = 0;
    hr = staging->Lock(&source, nullptr, &used);
    if (FAILED(hr)) return hr;
    hr = target->Lock(&destination, &capacity, nullptr);
    if (SUCCEEDED(hr)) {
        if (used > capacity) hr = MF_E_BUFFERTOOSMALL;
        else if (used) memcpy(destination, source, used);
        const HRESULT unlocked = target->Unlock();
        if (SUCCEEDED(hr)) hr = unlocked;
    }
    const HRESULT unlocked = staging->Unlock();
    if (SUCCEEDED(hr)) hr = unlocked;
    return FAILED(hr) ? hr : target->SetCurrentLength(used);
}

HRESULT copy_attributes(IMFAttributes *input, IMFAttributes *output) {
    HRESULT hr = input->CopyAllItems(output);
    if (hr != E_NOINTERFACE) return hr;
    UINT32 count = 0;
    hr = input->GetCount(&count);
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); ++i) {
        GUID key{};
        PROPVARIANT value{};
        hr = input->GetItemByIndex(i, &key, &value);
        if (SUCCEEDED(hr)) hr = output->SetItem(key, value);
        PropVariantClear(&value);
    }
    return hr;
}

HRESULT copy_sample(IMFSample *input, IMFSample *output) {
    if (input == output) return S_OK;
    Ref<IMFMediaBuffer> target;
    HRESULT hr = output->GetBufferByIndex(0, target.put());
    if (FAILED(hr)) return hr;
    if (!target) return E_UNEXPECTED;

    DWORD count = 0;
    hr = input->GetBufferCount(&count);
    if (FAILED(hr)) return hr;
    HRESULT copied = S_FALSE;
    if (count == 1) {
        Ref<IMFMediaBuffer> source;
        hr = input->GetBufferByIndex(0, source.put());
        if (FAILED(hr)) return hr;
        if (!source) return E_UNEXPECTED;
        copied = source.get() == target.get() ? S_OK : copy_texture(source.get(), target.get());
    }
    hr = copied == S_FALSE ? copy_media_bytes(input, target.get()) : copied;
    if (FAILED(hr)) return hr;

    hr = copy_attributes(input, output);
    if (FAILED(hr)) return hr;
    DWORD flags = 0;
    hr = input->GetSampleFlags(&flags);
    if (SUCCEEDED(hr)) hr = output->SetSampleFlags(flags);
    if (FAILED(hr)) return hr;

    LONGLONG time = 0;
    hr = input->GetSampleTime(&time);
    if (SUCCEEDED(hr)) hr = output->SetSampleTime(time);
    else if (hr == MF_E_NO_SAMPLE_TIMESTAMP) hr = S_OK;
    if (FAILED(hr)) return hr;

    hr = input->GetSampleDuration(&time);
    if (SUCCEEDED(hr)) return output->SetSampleDuration(time);
    return hr == MF_E_NO_SAMPLE_DURATION ? S_OK : hr;
}

class SampleCopier final : public IMFTransform {
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IMFAttributes> attributes_;
    Ref<IMFMediaType> input_, output_;
    Ref<IMFSample> pending_;
    MediaLayout input_layout_, output_layout_;
    bool draining_{}, in_output_{};

    HRESULT set_type(bool input, IMFMediaType *type, DWORD flags) {
        if (flags & ~MFT_SET_TYPE_TEST_ONLY) return E_INVALIDARG;
        Lock lock(lock_);
        const bool first_output = !input && type && !output_;
        if (!(flags & MFT_SET_TYPE_TEST_ONLY) && (in_output_ || (pending_ && !first_output)))
            return MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;

        MediaLayout layout{};
        if (type) {
            const HRESULT hr = media_layout(type, layout);
            if (FAILED(hr)) return hr;
            if (!input && input_ && !input_layout_.agrees(layout)) return MF_E_INVALIDMEDIATYPE;
        }
        if (flags & MFT_SET_TYPE_TEST_ONLY) return S_OK;

        Ref<IMFMediaType> copy;
        if (type) {
            const HRESULT hr = clone_type(type, copy.put());
            if (FAILED(hr)) return hr;
        }
        if (input) {
            input_.reset(copy.get());
            input_layout_ = layout;
            output_.reset();
            output_layout_ = {};
        } else {
            output_.reset(copy.get());
            output_layout_ = layout;
        }
        return S_OK;
    }

    HRESULT current_type(bool input, DWORD stream, IMFMediaType **out) {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        const auto& type = input ? input_ : output_;
        return type ? clone_type(type.get(), out) : MF_E_TRANSFORM_TYPE_NOT_SET;
    }
public:
    SampleCopier() { InitializeCriticalSection(&lock_); }
    ~SampleCopier() { DeleteCriticalSection(&lock_); }
    HRESULT initialize() {
        const HRESULT hr = MFCreateAttributes(attributes_.put(), 1);
        return FAILED(hr) ? hr : attributes_->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, TRUE);
    }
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
    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD *min_input, DWORD *max_input, DWORD *min_output,
                                              DWORD *max_output) override {
        if (!min_input || !max_input || !min_output || !max_output) return E_POINTER;
        *min_input = *max_input = *min_output = *max_output = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD *input, DWORD *output) override {
        if (!input || !output) return E_POINTER;
        *input = *output = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD, DWORD *, DWORD, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD stream, MFT_INPUT_STREAM_INFO *out) override {
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!out) return E_POINTER;
        Lock lock(lock_);
        *out = {};
        out->cbSize = input_layout_.bytes;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD stream, MFT_OUTPUT_STREAM_INFO *out) override {
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!out) return E_POINTER;
        Lock lock(lock_);
        *out = {};
        out->cbSize = output_ ? output_layout_.bytes : input_layout_.bytes;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes **out) override {
        if (!out) return E_POINTER;
        *out = attributes_.get();
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD stream, IMFAttributes **out) override {
        if (out) *out = nullptr;
        return stream ? MF_E_INVALIDSTREAMNUMBER : E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD stream, IMFAttributes **out) override {
        return GetInputStreamAttributes(stream, out);
    }
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD stream, DWORD index, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        if (index > 1) return MF_E_NO_MORE_TYPES;
        Ref<IMFMediaType> type;
        HRESULT hr = MFCreateMediaType(type.put());
        if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_MAJOR_TYPE, index ? MFMediaType_Audio : MFMediaType_Video);
        if (SUCCEEDED(hr)) { *out = type.get(); (*out)->AddRef(); }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD stream, DWORD index, IMFMediaType **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        const auto& available = input_ ? input_ : output_;
        return !available || index ? MF_E_NO_MORE_TYPES : clone_type(available.get(), out);
    }
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD stream, IMFMediaType *type, DWORD flags) override {
        return stream ? MF_E_INVALIDSTREAMNUMBER : set_type(true, type, flags);
    }
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD stream, IMFMediaType *type, DWORD flags) override {
        return stream ? MF_E_INVALIDSTREAMNUMBER : set_type(false, type, flags);
    }
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD stream, IMFMediaType **out) override {
        return current_type(true, stream, out);
    }
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD stream, IMFMediaType **out) override {
        return current_type(false, stream, out);
    }
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD stream, DWORD *flags) override {
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!flags) return E_POINTER;
        Lock lock(lock_);
        if (!input_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *flags = pending_ || draining_ || in_output_ ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD *flags) override {
        if (!flags) return E_POINTER;
        Lock lock(lock_);
        if (!output_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *flags = pending_ && !in_output_ ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD stream, IMFMediaEvent *) override {
        return stream ? MF_E_INVALIDSTREAMNUMBER : E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR) override {
        Lock lock(lock_);
        if (in_output_) return MF_E_INVALIDREQUEST;
        switch (message) {
        case MFT_MESSAGE_COMMAND_FLUSH:
        case MFT_MESSAGE_NOTIFY_END_STREAMING:
            pending_.reset();
            draining_ = false;
            return S_OK;
        case MFT_MESSAGE_COMMAND_DRAIN:
        case MFT_MESSAGE_NOTIFY_END_OF_STREAM:
            draining_ = true;
            return S_OK;
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
            draining_ = false;
            return S_OK;
        default:
            return E_NOTIMPL;
        }
    }
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD stream, IMFSample *sample, DWORD flags) override {
        if (stream) return MF_E_INVALIDSTREAMNUMBER;
        if (!sample) return E_POINTER;
        if (flags) return E_INVALIDARG;
        Lock lock(lock_);
        if (!input_ && !output_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (pending_ || in_output_ || draining_) return MF_E_NOTACCEPTING;
        pending_.reset(sample);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER *out, DWORD *status) override {
        if (!out || !status) return E_POINTER;
        if (count != 1 || flags) return E_INVALIDARG;
        if (out->dwStreamID) return MF_E_INVALIDSTREAMNUMBER;
        *status = out->dwStatus = 0;
        out->pEvents = nullptr;
        Lock lock(lock_);
        if (!output_) return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (in_output_) return MF_E_INVALIDREQUEST;
        if (!pending_) return MF_E_TRANSFORM_NEED_MORE_INPUT;
        if (!out->pSample) return E_INVALIDARG;

        in_output_ = true;
        const HRESULT hr = copy_sample(pending_.get(), out->pSample);
        if (SUCCEEDED(hr)) pending_.reset();
        in_output_ = false;
        return hr;
    }
};
}

extern "C" HRESULT WINAPI MFCreateSampleCopierMFT(IMFTransform **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto *copier = make<SampleCopier>();
    if (!copier) return E_OUTOFMEMORY;
    const HRESULT hr = copier->initialize();
    if (FAILED(hr)) { copier->Release(); return hr; }
    *out = copier;
    return S_OK;
}

extern "C" void __cxa_pure_virtual() { TerminateProcess(GetCurrentProcess(), static_cast<UINT>(E_UNEXPECTED)); }
