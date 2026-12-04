// Media Foundation 來源外掛共用非同步生命週期。傳輸、解多工及樣本由宿主共用服務承接。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <urlmon.h>
#include "guest_mf_com.hpp"
#include "mf_source_plugin_abi.h"
#include "mf_source_plugin_win32.h"

extern "C" HRESULT WINAPI ResolvePluginUrl(DWORD, LPCWSTR, DWORD, IBindStatusCallback *, IUnknown **);
extern "C" HRESULT WINAPI ResolvePluginByteStream(IMFByteStream *, DWORD, IUnknown **);

namespace {
using namespace guest_mf;

constexpr GUID operation_iid{0x30a203be,0x24cc,0x42cd,{0x9b,0x73,0x60,0x31,0xd2,0x74,0x55,0x63}};
constexpr DWORD resolution_flags = MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM |
    MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE |
    MF_RESOLUTION_KEEP_BYTE_STREAM_ALIVE_ON_FAIL | MF_RESOLUTION_READ | MF_RESOLUTION_WRITE;
constexpr size_t max_url_chars = 32768;

struct ResolverOperation : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Cancel(IUnknown *owner) = 0;
    virtual HRESULT STDMETHODCALLTYPE Take(IUnknown *owner, IMFAsyncResult *result,
                                            MF_OBJECT_TYPE *type, IUnknown **out) = 0;
};

class Request final : public ResolverOperation, public IMFAsyncCallback, public IBindStatusCallback {
    enum class State { Queued, Working, Done, Taken };
    Lifetime life_;
    Ref<IUnknown> owner_;
    Ref<IMFByteStream> stream_;
    Ref<IUnknown> target_;
    CRITICAL_SECTION lock_;
    WCHAR *url_{};
    const DWORD mode_, flags_;
    const bool bytestream_;
    State state_{State::Queued};
    bool cancelled_{};
    HRESULT status_{E_PENDING};
    IMFAsyncResult *result_{};
    MF_OBJECT_TYPE object_type_{MF_OBJECT_INVALID};

    bool aborted() { Lock lock(lock_); return cancelled_; }

public:
    Request(IUnknown *owner, IMFByteStream *stream, DWORD mode, DWORD flags)
        : owner_(owner), stream_(stream), mode_(mode), flags_(flags), bytestream_(stream != nullptr) {
        InitializeCriticalSection(&lock_);
    }
    ~Request() {
        if (url_) HeapFree(GetProcessHeap(), 0, url_);
        DeleteCriticalSection(&lock_);
    }
    HRESULT copy_url(LPCWSTR url) {
        if (!url) return S_OK;
        size_t length = 0;
        while (length < max_url_chars && url[length]) ++length;
        if (length == max_url_chars) return E_INVALIDARG;
        url_ = static_cast<WCHAR *>(HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR)));
        if (!url_) return E_OUTOFMEMORY;
        for (size_t i = 0; i <= length; ++i) url_[i] = url[i];
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == operation_iid) *out = static_cast<ResolverOperation *>(this);
        else if (iid == __uuidof(IMFAsyncCallback)) *out = static_cast<IMFAsyncCallback *>(this);
        else if (iid == __uuidof(IBindStatusCallback)) *out = static_cast<IBindStatusCallback *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    HRESULT STDMETHODCALLTYPE Cancel(IUnknown *owner) override {
        Lock lock(lock_);
        if (owner_.get() != owner || state_ == State::Done || state_ == State::Taken || cancelled_)
            return MF_E_INVALIDREQUEST;
        cancelled_ = true;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Take(IUnknown *owner, IMFAsyncResult *result, MF_OBJECT_TYPE *type, IUnknown **out) override {
        Lock lock(lock_);
        if (owner_.get() != owner || result_ != result || state_ != State::Done)
            return MF_E_INVALIDREQUEST;
        result_ = nullptr;
        state_ = State::Taken;
        if (FAILED(status_)) return status_;
        *out = target_.get();
        (*out)->AddRef();
        *type = object_type_;
        target_.reset();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *work) override {
        if (!work) return E_POINTER;
        Ref<IUnknown> state;
        Ref<IMFAsyncResult> completion;
        HRESULT hr = work->GetState(state.put());
        if (SUCCEEDED(hr)) hr = completion.query(state.get());
        if (FAILED(hr)) return hr;
        {
            Lock lock(lock_);
            if (state_ != State::Queued) return MF_E_INVALIDREQUEST;
            state_ = State::Working;
        }

        Ref<IUnknown> resolved;
        if (aborted()) {
            hr = E_ABORT;
        } else if (bytestream_) {
            // 保留來源游標，失敗後可由其他外掛接續比對。
            QWORD original = 0;
            const HRESULT position = stream_->GetCurrentPosition(&original);
            hr = ResolvePluginByteStream(stream_.get(), mode_, resolved.put());
            if (SUCCEEDED(position)) {
                const HRESULT restored = stream_->SetCurrentPosition(original);
                if (SUCCEEDED(hr)) hr = restored;
            }
            if (hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE) hr = MF_E_CANNOT_PARSE_BYTESTREAM;
        } else {
            hr = ResolvePluginUrl(mode_, url_, flags_, this, resolved.put());
        }

        {
            Lock lock(lock_);
            if (cancelled_) hr = E_ABORT;
            if (SUCCEEDED(hr) && !resolved) hr = E_UNEXPECTED;
            if (SUCCEEDED(hr)) {
                target_.reset(resolved.get());
                object_type_ = (flags_ & MF_RESOLUTION_MEDIASOURCE) ? MF_OBJECT_MEDIASOURCE : MF_OBJECT_BYTESTREAM;
            }
            status_ = hr;
            result_ = completion.get();
            state_ = State::Done;
        }
        const HRESULT set = completion->SetStatus(hr);
        return FAILED(set) ? set : MFInvokeCallback(completion.get());
    }

    // URLMon 透過這個回呼在實際傳輸進度檢查取消狀態，不必另建網路下載流程。
    HRESULT STDMETHODCALLTYPE OnStartBinding(DWORD, IBinding *) override { return aborted() ? E_ABORT : S_OK; }
    HRESULT STDMETHODCALLTYPE GetPriority(LONG *priority) override {
        if (!priority) return E_POINTER;
        *priority = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnLowResource(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnProgress(ULONG, ULONG, ULONG, LPCWSTR) override { return aborted() ? E_ABORT : S_OK; }
    HRESULT STDMETHODCALLTYPE OnStopBinding(HRESULT, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBindInfo(DWORD *flags, BINDINFO *info) override {
        if (!flags || !info) return E_POINTER;
        if (info->cbSize < sizeof(BINDINFO)) return E_INVALIDARG;
        *info = {};
        info->cbSize = sizeof(BINDINFO);
        *flags = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDataAvailable(DWORD, DWORD, FORMATETC *, STGMEDIUM *) override {
        return aborted() ? E_ABORT : S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnObjectAvailable(REFIID, IUnknown *) override {
        return aborted() ? E_ABORT : S_OK;
    }
};

class Plugin final : public IMFSchemeHandler, public IMFByteStreamHandler {
    Lifetime life_;
    const DWORD mode_;
    const bool bytestream_;

    IUnknown *identity() {
        if (bytestream_) return static_cast<IMFByteStreamHandler *>(this);
        return static_cast<IMFSchemeHandler *>(this);
    }

    HRESULT begin(IMFByteStream *stream, LPCWSTR url, DWORD flags, IUnknown **cookie,
                  IMFAsyncCallback *callback, IUnknown *state) {
        if (cookie) *cookie = nullptr;
        if (!callback || (bytestream_ ? !stream : !url)) return E_POINTER;
        if (!bytestream_ && !*url) return E_INVALIDARG;
        const DWORD requested = flags & (MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_BYTESTREAM);
        if ((flags & ~resolution_flags) || !requested ||
            (bytestream_ && requested != MF_RESOLUTION_MEDIASOURCE))
            return E_INVALIDARG;
        auto *request = make<Request>(identity(), stream, mode_, flags);
        if (!request) return E_OUTOFMEMORY;
        HRESULT hr = bytestream_ ? S_OK : request->copy_url(url);
        Ref<IMFAsyncResult> result;
        if (SUCCEEDED(hr))
            hr = MFCreateAsyncResult(static_cast<ResolverOperation *>(request), callback, state, result.put());
        if (SUCCEEDED(hr))
            hr = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, request, result.get());
        if (SUCCEEDED(hr) && cookie) {
            *cookie = static_cast<ResolverOperation *>(request);
            request->AddRef();
        }
        request->Release();
        return hr;
    }

public:
    Plugin(DWORD mode, bool bytestream) : mode_(mode), bytestream_(bytestream) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown) *out = identity();
        else if (bytestream_ && iid == IID_IMFByteStreamHandler) *out = static_cast<IMFByteStreamHandler *>(this);
        else if (!bytestream_ && iid == IID_IMFSchemeHandler) *out = static_cast<IMFSchemeHandler *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    HRESULT STDMETHODCALLTYPE BeginCreateObject(LPCWSTR url, DWORD flags, IPropertyStore *, IUnknown **cookie,
                                                 IMFAsyncCallback *callback, IUnknown *state) override {
        return begin(nullptr, url, flags, cookie, callback, state);
    }
    HRESULT STDMETHODCALLTYPE BeginCreateObject(IMFByteStream *stream, LPCWSTR url, DWORD flags, IPropertyStore *,
                                                 IUnknown **cookie, IMFAsyncCallback *callback, IUnknown *state) override {
        return begin(stream, url, flags, cookie, callback, state);
    }
    HRESULT STDMETHODCALLTYPE EndCreateObject(IMFAsyncResult *result, MF_OBJECT_TYPE *type, IUnknown **out) override {
        if (type) *type = MF_OBJECT_INVALID;
        if (out) *out = nullptr;
        if (!type || !out || !result) return E_POINTER;
        Ref<IUnknown> object;
        if (FAILED(result->GetObject(object.put())) || !object) return MF_E_INVALIDREQUEST;
        Ref<ResolverOperation> operation;
        const HRESULT hr = object->QueryInterface(operation_iid, reinterpret_cast<void **>(operation.put()));
        return FAILED(hr) ? MF_E_INVALIDREQUEST : operation->Take(identity(), result, type, out);
    }
    HRESULT STDMETHODCALLTYPE CancelObjectCreation(IUnknown *cookie) override {
        if (!cookie) return E_POINTER;
        Ref<ResolverOperation> operation;
        const HRESULT hr = cookie->QueryInterface(operation_iid, reinterpret_cast<void **>(operation.put()));
        return FAILED(hr) ? MF_E_INVALIDREQUEST : operation->Cancel(identity());
    }
    HRESULT STDMETHODCALLTYPE GetMaxNumberOfBytesRequiredForResolution(QWORD *bytes) override {
        if (!bytes) return E_POINTER;
        if (mode_ == MF_PLUGIN_CONTAINER_WAVE) *bytes = MF_PLUGIN_WAVE_RESOLUTION_LIMIT;
        else if (mode_ == MF_PLUGIN_CONTAINER_ASF) *bytes = MF_PLUGIN_ASF_RESOLUTION_LIMIT;
        else *bytes = MF_PLUGIN_MP3_RESOLUTION_LIMIT;
        return S_OK;
    }
};

HRESULT create_plugin(const IID *iid, void **out, DWORD mode, bool bytestream) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!iid) return E_POINTER;
    if (*iid != IID_IUnknown && *iid != (bytestream ? IID_IMFByteStreamHandler : IID_IMFSchemeHandler))
        return E_NOINTERFACE;
    auto *plugin = make<Plugin>(mode, bytestream);
    if (!plugin) return E_OUTOFMEMORY;
    const HRESULT hr = plugin->QueryInterface(*iid, out);
    plugin->Release();
    return hr;
}
}

extern "C" HRESULT WINAPI MFCreateFileSchemePlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_SCHEME_FILE, false);
}
extern "C" HRESULT WINAPI MFCreateHttpSchemePlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_SCHEME_HTTP, false);
}
extern "C" HRESULT WINAPI MFCreateSecureHttpSchemePlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_SCHEME_HTTPS, false);
}
extern "C" HRESULT WINAPI MFCreateNetSchemePlugin(REFIID iid, void **out) {
    return create_plugin(&iid, out, MF_PLUGIN_SCHEME_NETWORK, false);
}
extern "C" HRESULT WINAPI MFCreateUrlmonSchemePlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_SCHEME_URLMON, false);
}
extern "C" HRESULT WINAPI MFCreateLPCMByteStreamPlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_CONTAINER_WAVE, true);
}
extern "C" HRESULT WINAPI MFCreateASFByteStreamPlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_CONTAINER_ASF, true);
}
extern "C" HRESULT WINAPI MFCreateMP3ByteStreamPlugin(const IID *iid, void **out) {
    return create_plugin(iid, out, MF_PLUGIN_CONTAINER_MP3, true);
}
