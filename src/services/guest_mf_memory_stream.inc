#include <shobjidl.h>
#include <cstring>

namespace {

// 這個工廠的 IStream 為固定長度。可變長資料先寫入獨立的目的串流，再一次提交。
class MfFixedStreamMethods : public IStream {
public:
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IStream **) override { return E_NOTIMPL; }
};

class MfMemoryStream final : public MfFixedStreamMethods, public IDestinationStreamFactory {
    Lifetime lifetime_;
    BYTE *owned_{};
    const BYTE *data_{};
    ULONG size_{};
    ULONG position_{};
public:
    ~MfMemoryStream() { if (owned_) HeapFree(GetProcessHeap(), 0, owned_); }

    HRESULT initialize(const BYTE *data, ULONG size, BOOL copy) {
        if (!copy) {
            data_ = data;
            size_ = size;
            return S_OK;
        }
        auto *owned = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, size ? size : 1));
        if (!owned) return E_OUTOFMEMORY;
        if (size) std::memcpy(owned, data, size);
        replace(owned, size);
        return S_OK;
    }

    void replace(BYTE *owned, ULONG size) {
        if (owned_) HeapFree(GetProcessHeap(), 0, owned_);
        data_ = owned_ = owned;
        size_ = size;
        position_ = 0;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == IID_ISequentialStream || iid == IID_IStream)
            *out = static_cast<IStream *>(this);
        else if (iid == __uuidof(IDestinationStreamFactory))
            *out = static_cast<IDestinationStreamFactory *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return lifetime_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return lifetime_.release(this); }

    HRESULT STDMETHODCALLTYPE Read(void *out, ULONG requested, ULONG *received) override {
        const ULONG count = std::min(requested, size_ - position_);
        if (received) *received = 0;
        if (count && !out) return E_POINTER;
        if (count) std::memmove(out, data_ + position_, count);
        position_ += count;
        if (received) *received = count;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Write(const void *input, ULONG count, ULONG *written) override {
        if (!owned_) return E_NOTIMPL;
        if (written) *written = 0;
        if (count > size_ - position_) return STG_E_MEDIUMFULL;
        if (count && !input) return E_POINTER;
        // 原生固定長度串流將 Seek 設定的位置當成覆寫起點，原地覆寫後維持此位置。
        if (count) std::memmove(owned_ + position_, input, count);
        if (written) *written = count;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER distance, DWORD origin, ULARGE_INTEGER *result) override {
        LONGLONG base = 0;
        switch (origin) {
        case STREAM_SEEK_SET: break;
        case STREAM_SEEK_CUR: base = position_; break;
        case STREAM_SEEK_END: base = size_; break;
        default: return E_INVALIDARG;
        }
        if (distance.QuadPart < -base || distance.QuadPart > size_ - base) return E_INVALIDARG;
        position_ = static_cast<ULONG>(base + distance.QuadPart);
        if (result) result->QuadPart = position_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CopyTo(IStream *target, ULARGE_INTEGER requested, ULARGE_INTEGER *read, ULARGE_INTEGER *written) override {
        if (read) read->QuadPart = 0;
        if (written) written->QuadPart = 0;
        if (!target) return E_INVALIDARG;
        auto remaining = static_cast<ULONG>(std::min<ULONGLONG>(requested.QuadPart, size_ - position_));
        BYTE buffer[1024];
        while (remaining) {
            ULONG received = 0, sent = 0;
            HRESULT hr = Read(buffer, std::min<ULONG>(remaining, sizeof buffer), &received);
            if (FAILED(hr)) return hr;
            if (!received) break;
            hr = target->Write(buffer, received, &sent);
            if (read) read->QuadPart += received;
            if (written) written->QuadPart += sent;
            if (FAILED(hr)) return hr;
            if (sent != received) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            remaining -= received;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD) override {
        if (!stat) return E_POINTER;
        *stat = {};
        stat->cbSize.QuadPart = size_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDestinationStream(IStream **out) override;
};

class MfDestinationStream final : public MfFixedStreamMethods {
    Lifetime lifetime_;
    Ref<MfMemoryStream> owner_;
    Ref<IStream> staging_;
public:
    MfDestinationStream(MfMemoryStream *owner, IStream *staging) : owner_(owner), staging_(staging) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ISequentialStream && iid != IID_IStream) return E_NOINTERFACE;
        *out = static_cast<IStream *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return lifetime_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return lifetime_.release(this); }
    HRESULT STDMETHODCALLTYPE Read(void *, ULONG, ULONG *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Write(const void *input, ULONG count, ULONG *written) override {
        return staging_->Write(input, count, written);
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER distance, DWORD origin, ULARGE_INTEGER *result) override {
        return staging_->Seek(distance, origin, result);
    }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream *, ULARGE_INTEGER, ULARGE_INTEGER *, ULARGE_INTEGER *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *, DWORD) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE Commit(DWORD) override {
        const MediaWire wire{staging_.get()};
        ULONG size = 0;
        HRESULT hr = wire.size(size);
        if (FAILED(hr)) return hr;
        if (size > 100U * 1024U * 1024U) return STG_E_MEDIUMFULL;
        auto *bytes = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, size ? size : 1));
        if (!bytes) return E_OUTOFMEMORY;
        hr = wire.seek(STREAM_SEEK_SET);
        if (SUCCEEDED(hr) && size) hr = wire.read(bytes, size);
        if (SUCCEEDED(hr)) owner_->replace(bytes, size);
        else HeapFree(GetProcessHeap(), 0, bytes);
        return hr;
    }
};

HRESULT MfMemoryStream::GetDestinationStream(IStream **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!owned_) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
    Ref<IStream> staging;
    const HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, staging.put());
    if (FAILED(hr)) return hr;
    auto *result = make<MfDestinationStream>(this, staging.get());
    if (!result) return E_OUTOFMEMORY;
    *out = result;
    return S_OK;
}

}

extern "C" HRESULT WINAPI MFCreateMemoryStream(const BYTE *data, DWORD size, BOOL copy, IStream **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (size && !data) return E_POINTER;
    auto *stream = make<MfMemoryStream>();
    if (!stream) return E_OUTOFMEMORY;
    const HRESULT hr = stream->initialize(data, size, copy);
    if (FAILED(hr)) stream->Release();
    else *out = stream;
    return hr;
}
