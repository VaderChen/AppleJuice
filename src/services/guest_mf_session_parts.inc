// Media Foundation 工作階段周邊物件（mf.dll）：
// - MFRequireProtectedEnvironment：任一串流描述帶 MF_SD_PROTECTED 時需要受保護環境（S_OK），否則 S_FALSE。
// - MFCreateStandardQualityManager：依呈現時鐘與送進接收端的樣本時間判斷延遲，逐級調高上游元件（IMFQualityAdvise）的
//   丟棄模式與降低品質，準時一段時間後逐級恢復；IMFQualityAdvise2 的品質事件與 MF_QUALITY_CANNOT_KEEP_UP 也會升級。
//   限制：本引擎的媒體工作階段使用自己的排程與丟格，不會呼叫 MF_SESSION_QUALITY_MANAGER 指定的品質管理員；
//   這個物件供應用程式或自訂管線直接驅動。
// - MFCreatePMPMediaSession／MFCreatePMPServer：本引擎沒有受保護媒體路徑程序，一律在程序內執行（等同
//   MFPMPSESSION_IN_PROCESS）；沒有需要內容啟用器的受保護內容，*ppEnablerActivate 為 NULL。PMP 伺服器以
//   CoCreateInstance 在程序內建立物件。
// - MFCreateProxyLocator：依 MFNETSOURCE_PROXYSETTINGS（無／手動／自動偵測／瀏覽器設定）與例外清單，透過 WinHTTP
//   解析代理伺服器清單，逐一嘗試；清單用盡或不使用代理時為直接連線（空字串）。
// - MFCreateRemoteDesktopPlugin：不在遠端桌面工作階段時拓撲不需變更；遠端工作階段也在本機呈現。
// - MFCreateAggregateSource：合併多個媒體來源的串流成單一來源；Start／Pause／Stop 轉給各來源，各來源都完成後才送出
//   一次 MESourceStarted 等狀態事件，MENewStream 等串流事件直接轉送。
#include <winhttp.h>

struct IMFQualityManager : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE NotifyTopology(IMFTopology *topology) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyPresentationClock(IMFPresentationClock *clock) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyProcessInput(IMFTopologyNode *node, LONG input, IMFSample *sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyProcessOutput(IMFTopologyNode *node, LONG output, IMFSample *sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyQualityEvent(IUnknown *object, IMFMediaEvent *event) = 0;
    virtual HRESULT STDMETHODCALLTYPE Shutdown() = 0;
};
__CRT_UUID_DECL(IMFQualityManager,0x8d009d86,0x5b9f,0x4115,0xb1,0xfc,0x9f,0x80,0xd5,0x2a,0xb8,0xab)
struct IMFQualityAdvise : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetDropMode(MF_QUALITY_DROP_MODE mode) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetQualityLevel(MF_QUALITY_LEVEL level) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDropMode(MF_QUALITY_DROP_MODE *mode) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQualityLevel(MF_QUALITY_LEVEL *level) = 0;
    virtual HRESULT STDMETHODCALLTYPE DropTime(LONGLONG amount) = 0;
};
__CRT_UUID_DECL(IMFQualityAdvise,0xec15e2e9,0xe36b,0x4f7c,0x87,0x58,0x77,0xd4,0x52,0xef,0x4c,0xe7)
struct IMFQualityAdvise2 : public IMFQualityAdvise {
    virtual HRESULT STDMETHODCALLTYPE NotifyQualityEvent(IMFMediaEvent *event, DWORD *flags) = 0;
};
__CRT_UUID_DECL(IMFQualityAdvise2,0xf3706f0d,0x8ea2,0x4886,0x80,0x00,0x71,0x55,0xe9,0xec,0x2e,0xae)
struct IMFQualityAdviseLimits : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMaximumDropMode(MF_QUALITY_DROP_MODE *mode) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMinimumQualityLevel(MF_QUALITY_LEVEL *level) = 0;
};
__CRT_UUID_DECL(IMFQualityAdviseLimits,0xdfcd8e4d,0x30b5,0x4567,0xac,0xaa,0x8e,0xb5,0xb7,0x85,0x3d,0xc9)
struct IMFPMPServer : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE LockProcess() = 0;
    virtual HRESULT STDMETHODCALLTYPE UnlockProcess() = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateObjectByCLSID(REFCLSID clsid, REFIID iid, void **out) = 0;
};
__CRT_UUID_DECL(IMFPMPServer,0x994e23af,0x1cc2,0x493c,0xb9,0xfa,0x46,0xf1,0xcb,0x04,0x0f,0xa4)
struct IMFNetProxyLocator : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE FindFirstProxy(LPCWSTR host, LPCWSTR url, BOOL reserved) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindNextProxy() = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterProxyResult(HRESULT result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentProxy(LPWSTR text, DWORD *length) = 0;
    virtual HRESULT STDMETHODCALLTYPE Clone(IMFNetProxyLocator **out) = 0;
};
__CRT_UUID_DECL(IMFNetProxyLocator,0xe9cd0383,0xa268,0x4bb4,0x82,0xde,0x65,0x8d,0x53,0x57,0x4d,0x41)
struct IMFRemoteDesktopPlugin : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE UpdateTopology(IMFTopology *topology) = 0;
};
__CRT_UUID_DECL(IMFRemoteDesktopPlugin,0x1cde6309,0xcae0,0x4940,0x90,0x7e,0xc1,0xec,0x9c,0x3d,0x1d,0x4a)

namespace {
constexpr GUID quality_notify_sample_lag{0x30d15206,0xed2a,0x4760,{0xbe,0x17,0xeb,0x4a,0x9f,0x12,0x29,0x5c}};
constexpr GUID net_proxy_settings{0x3cb1f287,0x0505,0x4c5d,{0xae,0x71,0x0a,0x55,0x63,0x44,0xef,0xa1}};
constexpr GUID net_proxy_hostname{0x3cb1f284,0x0505,0x4c5d,{0xae,0x71,0x0a,0x55,0x63,0x44,0xef,0xa1}};
constexpr GUID net_proxy_port{0x3cb1f288,0x0505,0x4c5d,{0xae,0x71,0x0a,0x55,0x63,0x44,0xef,0xa1}};
constexpr GUID net_proxy_exceptions{0x3cb1f285,0x0505,0x4c5d,{0xae,0x71,0x0a,0x55,0x63,0x44,0xef,0xa1}};
constexpr GUID net_proxy_bypass_local{0x3cb1f286,0x0505,0x4c5d,{0xae,0x71,0x0a,0x55,0x63,0x44,0xef,0xa1}};
constexpr DWORD quality_cannot_keep_up=0x1;
constexpr GUID no_guid{};

// 堆積上的 UTF-16 字串（不使用 CRT 容器）。
class Text {
    WCHAR *text_{};
public:
    Text() = default;
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;
    ~Text() { if (text_) HeapFree(GetProcessHeap(), 0, text_); }
    const WCHAR *get() const { return text_ ? text_ : L""; }
    bool empty() const { return !text_ || !*text_; }
    bool assign(const WCHAR *value, size_t length) {
        if (length > 0x7ffffffe) return false;
        auto *copy = static_cast<WCHAR *>(HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR)));
        if (!copy) return false;
        if (length) CopyMemory(copy, value, length * sizeof(WCHAR));
        copy[length] = 0;
        if (text_) HeapFree(GetProcessHeap(), 0, text_);
        text_ = copy;
        return true;
    }
    bool assign(const WCHAR *value) { return assign(value ? value : L"", value ? lstrlenW(value) : 0); }
};

// ---- MFRequireProtectedEnvironment ----
}

extern "C" HRESULT WINAPI MFRequireProtectedEnvironment(IMFPresentationDescriptor *descriptor) {
    if (!descriptor) return E_POINTER;
    DWORD count = 0;
    HRESULT hr = descriptor->GetStreamDescriptorCount(&count);
    if (FAILED(hr)) return hr;
    for (DWORD i = 0; i < count; ++i) {
        BOOL selected = FALSE;
        Ref<IMFStreamDescriptor> stream;
        hr = descriptor->GetStreamDescriptorByIndex(i, &selected, stream.put());
        if (FAILED(hr)) return hr;
        if (MFGetAttributeUINT32(stream.get(), MF_SD_PROTECTED, 0)) return S_OK;
    }
    return S_FALSE;
}

namespace {
// ---- 標準品質管理員 ----
class QualityManager final : public IMFQualityManager {
    struct Advice {
        Ref<IMFQualityAdvise> advise;
        UINT32 max_drop{MF_DROP_MODE_5}, min_level{MF_QUALITY_NORMAL_MINUS_5};
    };
    static constexpr UINT32 max_steps = 10;
    static constexpr LONGLONG late_threshold = 200000;   // 20 ms
    static constexpr LONG late_needed = 2, early_needed = 30;
    Lifetime life_;
    CRITICAL_SECTION lock_;
    bool shutdown_{};
    Ref<IMFPresentationClock> clock_;
    Advice *advice_{};
    UINT32 count_{}, level_{};
    LONG late_{}, early_{};

    void clear_advice() {
        for (UINT32 i = 0; i < count_; ++i) advice_[i].~Advice();
        if (advice_) HeapFree(GetProcessHeap(), 0, advice_);
        advice_ = nullptr;
        count_ = 0;
    }
    void apply() {
        for (UINT32 i = 0; i < count_; ++i) {
            auto& a = advice_[i];
            const UINT32 drop = level_ < a.max_drop ? level_ : a.max_drop;
            const UINT32 quality = level_ > drop ? level_ - drop : 0;
            (void)a.advise->SetDropMode(static_cast<MF_QUALITY_DROP_MODE>(drop));
            (void)a.advise->SetQualityLevel(static_cast<MF_QUALITY_LEVEL>(quality < a.min_level ? quality : a.min_level));
        }
    }
    void escalate() { if (level_ < max_steps) { ++level_; apply(); } late_ = early_ = 0; }
    void observe(LONGLONG lag) {
        if (lag > late_threshold) {
            early_ = 0;
            if (++late_ >= late_needed) escalate();
        } else if (lag < 0) {
            late_ = 0;
            if (++early_ >= early_needed) { early_ = 0; if (level_) { --level_; apply(); } }
        } else late_ = early_ = 0;
    }
public:
    QualityManager() { InitializeCriticalSection(&lock_); }
    ~QualityManager() { clear_advice(); DeleteCriticalSection(&lock_); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFQualityManager)) return E_NOINTERFACE;
        *out = static_cast<IMFQualityManager *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE NotifyTopology(IMFTopology *topology) override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        clear_advice();
        level_ = 0;
        late_ = early_ = 0;
        if (!topology) return S_OK;
        WORD nodes = 0;
        HRESULT hr = topology->GetNodeCount(&nodes);
        if (FAILED(hr)) return hr;
        if (!nodes) return S_OK;
        advice_ = static_cast<Advice *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, nodes * sizeof(Advice)));
        if (!advice_) return E_OUTOFMEMORY;
        for (WORD i = 0; i < nodes; ++i) {
            Ref<IMFTopologyNode> node;
            Ref<IUnknown> object;
            if (FAILED(topology->GetNode(i, node.put())) || FAILED(node->GetObject(object.put())) || !object) continue;
            Ref<IMFQualityAdvise> advise;
            if (FAILED(advise.query(object.get()))) continue;
            auto *entry = new(advice_ + count_++) Advice{};
            entry->advise.reset(advise.get());
            Ref<IMFQualityAdviseLimits> limits;
            if (SUCCEEDED(limits.query(object.get()))) {
                MF_QUALITY_DROP_MODE drop{};
                MF_QUALITY_LEVEL quality{};
                if (SUCCEEDED(limits->GetMaximumDropMode(&drop)) && drop < MF_NUM_DROP_MODES) entry->max_drop = drop;
                if (SUCCEEDED(limits->GetMinimumQualityLevel(&quality)) && quality < MF_NUM_QUALITY_LEVELS) entry->min_level = quality;
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyPresentationClock(IMFPresentationClock *clock) override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        clock_.reset(clock);
        return S_OK;
    }
    // 送進輸出節點（接收端）的樣本：呈現時間落後時鐘即為延遲。
    HRESULT STDMETHODCALLTYPE NotifyProcessInput(IMFTopologyNode *node, LONG, IMFSample *sample) override {
        if (!node || !sample) return E_POINTER;
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        MF_TOPOLOGY_TYPE kind{};
        LONGLONG time = 0;
        MFTIME now = 0;
        if (!clock_ || FAILED(node->GetNodeType(&kind)) || kind != MF_TOPOLOGY_OUTPUT_NODE ||
            FAILED(sample->GetSampleTime(&time)) || FAILED(clock_->GetTime(&now))) return S_OK;
        observe(now - time);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyProcessOutput(IMFTopologyNode *node, LONG, IMFSample *sample) override {
        if (!node || !sample) return E_POINTER;
        Lock lock(lock_);
        return shutdown_ ? MF_E_SHUTDOWN : S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyQualityEvent(IUnknown *object, IMFMediaEvent *event) override {
        if (!object || !event) return E_POINTER;
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        MediaEventType type = MEUnknown;
        if (FAILED(event->GetType(&type)) || type != MEQualityNotify) return S_OK;
        Ref<IMFQualityAdvise2> advise;
        DWORD flags = 0;
        if (SUCCEEDED(advise.query(object)) && SUCCEEDED(advise->NotifyQualityEvent(event, &flags)) &&
            (flags & quality_cannot_keep_up)) { escalate(); return S_OK; }
        UINT64 lag = 0;
        if (SUCCEEDED(event->GetUINT64(quality_notify_sample_lag, &lag))) observe(static_cast<LONGLONG>(lag));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Lock lock(lock_);
        if (shutdown_) return MF_E_SHUTDOWN;
        shutdown_ = true;
        clock_.reset();
        clear_advice();
        return S_OK;
    }
};

// ---- PMP 伺服器（程序內）----
class PmpServer final : public IMFPMPServer {
    Lifetime life_;
    LONG locks_{};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFPMPServer)) return E_NOINTERFACE;
        *out = static_cast<IMFPMPServer *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE LockProcess() override { InterlockedIncrement(&locks_); return S_OK; }
    HRESULT STDMETHODCALLTYPE UnlockProcess() override {
        for (;;) {
            const LONG value = locks_;
            if (value <= 0) return MF_E_INVALIDREQUEST;
            if (InterlockedCompareExchange(&locks_, value - 1, value) == value) return S_OK;
        }
    }
    HRESULT STDMETHODCALLTYPE CreateObjectByCLSID(REFCLSID clsid, REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, iid, out);
    }
};

// ---- 遠端桌面外掛 ----
class RemoteDesktopPlugin final : public IMFRemoteDesktopPlugin {
    Lifetime life_;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFRemoteDesktopPlugin)) return E_NOINTERFACE;
        *out = static_cast<IMFRemoteDesktopPlugin *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    // 不在遠端桌面工作階段，或遠端工作階段也在本機呈現：拓撲維持原樣。
    HRESULT STDMETHODCALLTYPE UpdateTopology(IMFTopology *topology) override { return topology ? S_OK : E_POINTER; }
};

// ---- 代理伺服器定位器 ----
struct ProxyConfig {
    DWORD mode{MFNET_PROXYSETTING_AUTO};
    bool bypass_local{};
    Text host, exceptions, protocol;
    DWORD port{};
};

HRESULT read_text(IPropertyStore *store, REFGUID key, Text& out) {
    PROPERTYKEY id{key, 0};
    PROPVARIANT value;
    PropVariantInit(&value);
    HRESULT hr = store->GetValue(id, &value);
    if (FAILED(hr)) return hr;
    if (value.vt == VT_BSTR || value.vt == VT_LPWSTR) {
        const WCHAR *text = value.vt == VT_BSTR ? value.bstrVal : value.pwszVal;
        if (!out.assign(text)) hr = E_OUTOFMEMORY;
    } else if (value.vt != VT_EMPTY) hr = E_INVALIDARG;
    PropVariantClear(&value);
    return hr;
}

HRESULT read_number(IPropertyStore *store, REFGUID key, DWORD& out, bool& present) {
    PROPERTYKEY id{key, 0};
    PROPVARIANT value;
    PropVariantInit(&value);
    present = false;
    HRESULT hr = store->GetValue(id, &value);
    if (FAILED(hr)) return hr;
    switch (value.vt) {
    case VT_EMPTY: break;
    case VT_I4: case VT_UI4: case VT_INT: case VT_UINT: out = value.ulVal; present = true; break;
    case VT_BOOL: out = value.boolVal != VARIANT_FALSE; present = true; break;
    default: hr = E_INVALIDARG;
    }
    PropVariantClear(&value);
    return hr;
}

bool equal_nocase(const WCHAR *a, size_t length, const WCHAR *b) {
    return lstrlenW(b) == static_cast<int>(length) &&
           CompareStringOrdinal(a, static_cast<int>(length), b, static_cast<int>(length), TRUE) == CSTR_EQUAL;
}

// 萬用字元（*）比對，不分大小寫。
bool wildcard(const WCHAR *pattern, size_t plength, const WCHAR *text, size_t tlength) {
    size_t p = 0, t = 0, star = SIZE_MAX, mark = 0;
    const auto lower = [](WCHAR c) { return c >= L'A' && c <= L'Z' ? static_cast<WCHAR>(c + 32) : c; };
    while (t < tlength) {
        if (p < plength && pattern[p] == L'*') { star = p++; mark = t; }
        else if (p < plength && lower(pattern[p]) == lower(text[t])) { ++p; ++t; }
        else if (star != SIZE_MAX) { p = star + 1; t = ++mark; }
        else return false;
    }
    while (p < plength && pattern[p] == L'*') ++p;
    return p == plength;
}

// 例外清單（以分號、逗號或空白分隔）；<local> 表示不含句點的主機名稱。
bool bypassed(const ProxyConfig& config, const WCHAR *exceptions, const WCHAR *host) {
    const size_t hlength = lstrlenW(host);
    bool local = true;
    for (size_t i = 0; i < hlength; ++i) if (host[i] == L'.') local = false;
    if (config.bypass_local && local) return true;
    for (const WCHAR *at = exceptions; at && *at;) {
        while (*at == L';' || *at == L',' || *at == L' ' || *at == L'\t') ++at;
        const WCHAR *end = at;
        while (*end && *end != L';' && *end != L',' && *end != L' ' && *end != L'\t') ++end;
        const size_t length = end - at;
        if (length) {
            if (equal_nocase(at, length, L"<local>")) { if (local) return true; }
            else if (wildcard(at, length, host, hlength)) return true;
        }
        at = end;
    }
    return false;
}

class ProxyLocator final : public IMFNetProxyLocator {
    Lifetime life_;
    CRITICAL_SECTION lock_;
    ProxyConfig config_;
    WCHAR **entries_{};   // 空字串代表直接連線
    DWORD count_{}, current_{};
    bool found_{};

    void clear() {
        for (DWORD i = 0; i < count_; ++i) HeapFree(GetProcessHeap(), 0, entries_[i]);
        if (entries_) HeapFree(GetProcessHeap(), 0, entries_);
        entries_ = nullptr;
        count_ = current_ = 0;
    }
    bool add(const WCHAR *text, size_t length) {
        for (DWORD i = 0; i < count_; ++i)
            if (static_cast<size_t>(lstrlenW(entries_[i])) == length &&
                (!length || CompareStringOrdinal(entries_[i], static_cast<int>(length), text, static_cast<int>(length), TRUE) == CSTR_EQUAL))
                return true;
        void *grown = entries_ ? HeapReAlloc(GetProcessHeap(), 0, entries_, (count_ + 1) * sizeof(WCHAR *))
                               : HeapAlloc(GetProcessHeap(), 0, sizeof(WCHAR *));
        if (!grown) return false;
        entries_ = static_cast<WCHAR **>(grown);
        auto *copy = static_cast<WCHAR *>(HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR)));
        if (!copy) return false;
        if (length) CopyMemory(copy, text, length * sizeof(WCHAR));
        copy[length] = 0;
        entries_[count_++] = copy;
        return true;
    }
    // WinHTTP 代理字串：「[通訊協定=][scheme://]主機[:連接埠]」以分號或空白分隔；只取符合本定位器通訊協定或未指定者。
    // 「DIRECT」表示直接連線。
    bool parse(const WCHAR *list) {
        for (const WCHAR *at = list; at && *at;) {
            while (*at == L';' || *at == L' ' || *at == L'\t') ++at;
            const WCHAR *end = at;
            while (*end && *end != L';' && *end != L' ' && *end != L'\t') ++end;
            const WCHAR *entry = at;
            size_t length = end - at;
            at = end;
            if (!length) continue;
            for (size_t i = 0; i < length; ++i) if (entry[i] == L'=') {
                if (!equal_nocase(entry, i, config_.protocol.get())) { length = 0; break; }
                entry += i + 1;
                length -= i + 1;
                break;
            }
            if (!length) continue;
            for (size_t i = 0; i + 2 < length; ++i) if (entry[i] == L':' && entry[i + 1] == L'/' && entry[i + 2] == L'/') {
                entry += i + 3;
                length -= i + 3;
                break;
            }
            if (equal_nocase(entry, length, L"DIRECT")) length = 0;
            if (!add(entry, length)) return false;
        }
        return true;
    }
    bool resolve(HINTERNET session, const WCHAR *host, const WCHAR *url, DWORD flags, const WCHAR *script, bool& resolved) {
        resolved = false;
        if (!session || !url || !*url) return true;
        WINHTTP_AUTOPROXY_OPTIONS options{};
        options.dwFlags = flags;
        options.dwAutoDetectFlags = flags & WINHTTP_AUTOPROXY_AUTO_DETECT ? WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A : 0;
        options.lpszAutoConfigUrl = script;
        options.fAutoLogonIfChallenged = TRUE;
        WINHTTP_PROXY_INFO info{};
        if (!WinHttpGetProxyForUrl(session, url, &options, &info)) return true;
        resolved = true;
        bool ok = true;
        if (info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY && info.lpszProxy &&
            !bypassed(config_, info.lpszProxyBypass, host)) ok = parse(info.lpszProxy);
        if (info.lpszProxy) GlobalFree(info.lpszProxy);
        if (info.lpszProxyBypass) GlobalFree(info.lpszProxyBypass);
        return ok;
    }
    HRESULT build(const WCHAR *host, const WCHAR *url) {
        clear();
        bool ok = true;
        switch (config_.mode) {
        case MFNET_PROXYSETTING_NONE: break;
        case MFNET_PROXYSETTING_MANUAL:
            if (!config_.host.empty() && !bypassed(config_, config_.exceptions.get(), host)) {
                const size_t length = lstrlenW(config_.host.get());
                // ":埠號"（埠號不超過 65535；不依賴 user32 的 wsprintfW）。
                WCHAR port[8];
                int digits = 0;
                if (config_.port) {
                    WCHAR reversed[6];
                    int n = 0;
                    for (DWORD value = config_.port; value && n < 5; value /= 10) reversed[n++] = static_cast<WCHAR>(L'0' + value % 10);
                    port[digits++] = L':';
                    while (n) port[digits++] = reversed[--n];
                }
                auto *entry = static_cast<WCHAR *>(HeapAlloc(GetProcessHeap(), 0, (length + 8) * sizeof(WCHAR)));
                ok = entry != nullptr;
                if (ok) {
                    CopyMemory(entry, config_.host.get(), length * sizeof(WCHAR));
                    if (digits > 0) CopyMemory(entry + length, port, digits * sizeof(WCHAR));
                    ok = add(entry, length + (digits > 0 ? digits : 0));
                    HeapFree(GetProcessHeap(), 0, entry);
                }
            }
            break;
        default: {
            const HINTERNET session = WinHttpOpen(L"Windows-Media-Player", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            bool resolved = false;
            if (config_.mode == MFNET_PROXYSETTING_AUTO) {
                ok = resolve(session, host, url, WINHTTP_AUTOPROXY_AUTO_DETECT, nullptr, resolved);
            } else { // 瀏覽器（目前使用者的網際網路選項）
                WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie{};
                if (WinHttpGetIEProxyConfigForCurrentUser(&ie)) {
                    const DWORD flags = (ie.fAutoDetect ? WINHTTP_AUTOPROXY_AUTO_DETECT : 0) |
                                        (ie.lpszAutoConfigUrl ? WINHTTP_AUTOPROXY_CONFIG_URL : 0);
                    if (flags) ok = resolve(session, host, url, flags, ie.lpszAutoConfigUrl, resolved);
                    if (ok && !resolved && ie.lpszProxy) {
                        const WCHAR *exceptions = ie.lpszProxyBypass ? ie.lpszProxyBypass : config_.exceptions.get();
                        if (!bypassed(config_, exceptions, host)) ok = parse(ie.lpszProxy);
                    }
                    if (ie.lpszAutoConfigUrl) GlobalFree(ie.lpszAutoConfigUrl);
                    if (ie.lpszProxy) GlobalFree(ie.lpszProxy);
                    if (ie.lpszProxyBypass) GlobalFree(ie.lpszProxyBypass);
                }
            }
            if (session) WinHttpCloseHandle(session);
        }
        }
        if (ok && !count_) ok = add(L"", 0); // 沒有代理伺服器：直接連線
        return ok ? S_OK : E_OUTOFMEMORY;
    }
public:
    ProxyLocator() { InitializeCriticalSection(&lock_); }
    ~ProxyLocator() { clear(); DeleteCriticalSection(&lock_); }
    HRESULT initialize(const WCHAR *protocol, IPropertyStore *store) {
        if (!config_.protocol.assign(protocol && *protocol ? protocol : L"http")) return E_OUTOFMEMORY;
        if (!store) return S_OK;
        DWORD value = 0;
        bool present = false;
        HRESULT hr = read_number(store, net_proxy_settings, value, present);
        if (FAILED(hr)) return hr;
        if (present) {
            if (value > MFNET_PROXYSETTING_BROWSER) return E_INVALIDARG;
            config_.mode = value;
        }
        hr = read_number(store, net_proxy_bypass_local, value, present);
        if (FAILED(hr)) return hr;
        config_.bypass_local = present && value;
        hr = read_number(store, net_proxy_port, value, present);
        if (FAILED(hr)) return hr;
        if (present) {
            if (value > 65535) return E_INVALIDARG;
            config_.port = value;
        }
        hr = read_text(store, net_proxy_hostname, config_.host);
        if (SUCCEEDED(hr)) hr = read_text(store, net_proxy_exceptions, config_.exceptions);
        return hr;
    }
    HRESULT copy_from(const ProxyLocator& other) {
        config_.mode = other.config_.mode;
        config_.bypass_local = other.config_.bypass_local;
        config_.port = other.config_.port;
        return config_.host.assign(other.config_.host.get()) && config_.exceptions.assign(other.config_.exceptions.get()) &&
               config_.protocol.assign(other.config_.protocol.get()) ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFNetProxyLocator)) return E_NOINTERFACE;
        *out = static_cast<IMFNetProxyLocator *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE FindFirstProxy(LPCWSTR host, LPCWSTR url, BOOL) override {
        if (!host) return E_POINTER;
        Lock lock(lock_);
        const HRESULT hr = build(host, url);
        found_ = SUCCEEDED(hr);
        return hr;
    }
    // 清單用盡時回傳 S_FALSE，目前項目維持最後一個。
    HRESULT STDMETHODCALLTYPE FindNextProxy() override {
        Lock lock(lock_);
        if (!found_) return MF_E_INVALIDREQUEST;
        if (current_ + 1 >= count_) return S_FALSE;
        ++current_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RegisterProxyResult(HRESULT) override {
        Lock lock(lock_);
        return found_ ? S_OK : MF_E_INVALIDREQUEST;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentProxy(LPWSTR text, DWORD *length) override {
        if (!length) return E_POINTER;
        Lock lock(lock_);
        if (!found_) return MF_E_INVALIDREQUEST;
        const WCHAR *entry = entries_[current_];
        const DWORD needed = lstrlenW(entry) + 1;
        if (!text || *length < needed) { *length = needed; return MF_E_BUFFERTOOSMALL; }
        CopyMemory(text, entry, needed * sizeof(WCHAR));
        *length = needed;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IMFNetProxyLocator **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        auto *copy = make<ProxyLocator>();
        if (!copy) return E_OUTOFMEMORY;
        HRESULT hr;
        {
            Lock lock(lock_);
            hr = copy->copy_from(*this);
        }
        if (FAILED(hr)) { copy->Release(); return hr; }
        *out = copy;
        return S_OK;
    }
};

// ---- 合併來源 ----
class AggregateSource;
// 各子來源的事件回呼（持有合併來源的參照，直到子來源停止送出事件）。
class SourceEvents final : public IMFAsyncCallback {
    Lifetime life_;
    AggregateSource *owner_;
    DWORD index_;
    Ref<IMFMediaSource> source_;
public:
    SourceEvents(AggregateSource *owner, DWORD index, IMFMediaSource *source);
    ~SourceEvents();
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

// 子來源事件的處置：繼續訂閱、停止訂閱，或（建立失敗後放棄的訂閱）把事件放回子來源的佇列後停止。
enum class Delivery { Keep, Stop, Return };

class AggregateSource final : public IMFMediaSource {
    // 每個 Start／Pause／Stop 命令各自彙總各子來源的回應；子來源依命令順序回應，所以每個子來源記錄尚待回應的命令序號（先進先出）。
    // silent：命令失敗（或為了回復而發出）時不送出合併事件，只吸收子來源的回應。
    static constexpr DWORD command_limit = 32, queue_limit = 16;
    struct Command {
        DWORD serial{};
        MediaEventType wait{MEUnknown};
        DWORD pending{};
        HRESULT status{S_OK};
        bool started{}, silent{}, used{};
        PROPVARIANT value{};
    };
    struct Part {
        Ref<IMFMediaSource> source;
        Ref<IMFPresentationDescriptor> descriptor; // 子來源自己的呈現描述（選取狀態由合併來源設定）
        Ref<SourceEvents> events;                  // 建立期間：先配置全部訂閱物件，訂閱完成後放開
        DWORD first{}, count{};                    // 在合併呈現描述中的串流範圍
        DWORD queue[queue_limit]{};                // 尚待回應的命令序號
        DWORD head{}, size{};
        bool ended{};                              // 本輪已送出 MEEndOfPresentation
    };
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Ref<IMFMediaEventQueue> queue_;
    Ref<IMFPresentationDescriptor> descriptor_;
    Part *parts_{};
    DWORD count_{};
    bool shutdown_{}, abandoned_{};
    Command commands_[command_limit]{};
    DWORD serial_{};

    HRESULT check() const { return shutdown_ ? MF_E_SHUTDOWN : S_OK; }
    Command *find(DWORD serial) {
        for (auto& command : commands_) if (command.used && command.serial == serial) return &command;
        return nullptr;
    }
    Command *open(MediaEventType wait, bool silent) {
        for (auto& command : commands_)
            if (!command.used) {
                command.used = true;
                command.serial = ++serial_;
                command.wait = wait;
                command.pending = 0;
                command.status = S_OK;
                command.started = false;
                command.silent = silent;
                PropVariantInit(&command.value);
                return &command;
            }
        return nullptr;
    }
    static void close(Command& command) { PropVariantClear(&command.value); command.used = false; }
    // 新命令（含失敗時的回復命令）需要的空間：兩個命令位置、每個子來源的佇列各兩格。
    bool room() const {
        DWORD free = 0;
        for (const auto& command : commands_) if (!command.used) ++free;
        if (free < 2) return false;
        for (DWORD i = 0; i < count_; ++i) if (parts_[i].size + 2 > queue_limit) return false;
        return true;
    }
    static void push(Part& part, DWORD serial) { part.queue[(part.head + part.size++) % queue_limit] = serial; }
    bool start_pending(const Part& part) {
        for (DWORD n = 0; n < part.size; ++n) {
            const Command *command = find(part.queue[(part.head + n) % queue_limit]);
            if (command && command->wait == MESourceStarted) return true;
        }
        return false;
    }
    // 對 0..done-1 個已成功的子來源發出回復命令（silent）；無法回復時只吸收原命令的回應。
    template<class Call> void rollback(DWORD done, MediaEventType wait, Call call) {
        Command *command = done ? open(wait, true) : nullptr;
        if (!command) return;
        for (DWORD i = 0; i < done; ++i)
            if (SUCCEEDED(call(parts_[i]))) { push(parts_[i], command->serial); ++command->pending; }
        if (!command->pending) close(*command);
    }
    // 對每個子來源發出命令。第 i 個失敗時原命令改為 silent，已成功者依 undo 回復（undo 為 MEUnknown 表示不回復）。
    template<class Call, class Undo> HRESULT issue(MediaEventType wait, Call call, MediaEventType undo, Undo revert) {
        if (!room()) return MF_E_INVALIDREQUEST;
        Command *command = open(wait, false);
        HRESULT hr = S_OK;
        DWORD done = 0;
        for (; done < count_; ++done) {
            hr = call(parts_[done]);
            if (FAILED(hr)) break;
            push(parts_[done], command->serial);
            ++command->pending;
        }
        if (SUCCEEDED(hr)) return S_OK;
        command->silent = true;
        if (!command->pending) close(*command);
        if (undo != MEUnknown) rollback(done, undo, revert);
        return hr;
    }
public:
    AggregateSource() { InitializeCriticalSection(&lock_); }
    ~AggregateSource() {
        for (auto& command : commands_) if (command.used) close(command);
        for (DWORD i = 0; i < count_; ++i) parts_[i].~Part();
        if (parts_) HeapFree(GetProcessHeap(), 0, parts_);
        DeleteCriticalSection(&lock_);
    }
    HRESULT initialize(IMFCollection *collection) {
        DWORD count = 0;
        HRESULT hr = collection->GetElementCount(&count);
        if (FAILED(hr)) return hr;
        if (!count) return E_INVALIDARG;
        parts_ = static_cast<Part *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(Part)));
        if (!parts_) return E_OUTOFMEMORY;
        DWORD streams = 0;
        for (DWORD i = 0; i < count; ++i) {
            auto& part = *new(parts_ + count_++) Part{};
            Ref<IUnknown> element;
            hr = collection->GetElement(i, element.put());
            if (SUCCEEDED(hr) && !element) hr = E_INVALIDARG;
            if (SUCCEEDED(hr)) hr = part.source.query(element.get());
            if (hr == E_NOINTERFACE) hr = E_INVALIDARG;
            if (FAILED(hr)) return hr;
            // 同一個來源出現兩次時第二次訂閱必定失敗：在訂閱任何子來源之前以 IUnknown 身分比對。
            Ref<IUnknown> identity;
            hr = part.source.get()->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(identity.put()));
            for (DWORD k = 0; k < i && SUCCEEDED(hr); ++k) {
                Ref<IUnknown> other;
                hr = parts_[k].source.get()->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(other.put()));
                if (SUCCEEDED(hr) && other.get() == identity.get()) hr = E_INVALIDARG;
            }
            if (SUCCEEDED(hr)) hr = part.source->CreatePresentationDescriptor(part.descriptor.put());
            if (SUCCEEDED(hr)) hr = part.descriptor->GetStreamDescriptorCount(&part.count);
            if (FAILED(hr)) return hr;
            part.first = streams;
            if (part.count > 0xffff - streams) return E_INVALIDARG;
            streams += part.count;
        }
        auto **list = static_cast<IMFStreamDescriptor **>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                                     (streams ? streams : 1) * sizeof(IMFStreamDescriptor *)));
        if (!list) return E_OUTOFMEMORY;
        BOOL *selected = static_cast<BOOL *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (streams ? streams : 1) * sizeof(BOOL)));
        if (!selected) { HeapFree(GetProcessHeap(), 0, list); return E_OUTOFMEMORY; }
        for (DWORD i = 0; i < count_ && SUCCEEDED(hr); ++i)
            for (DWORD j = 0; j < parts_[i].count && SUCCEEDED(hr); ++j)
                hr = parts_[i].descriptor->GetStreamDescriptorByIndex(j, &selected[parts_[i].first + j], &list[parts_[i].first + j]);
        if (SUCCEEDED(hr)) hr = MFCreatePresentationDescriptor(streams, list, descriptor_.put());
        for (DWORD i = 0; i < streams && SUCCEEDED(hr); ++i)
            hr = selected[i] ? descriptor_->SelectStream(i) : descriptor_->DeselectStream(i);
        // 呈現長度取最長者。
        UINT64 duration = 0, longest = 0;
        bool timed = false;
        for (DWORD i = 0; i < count_ && SUCCEEDED(hr); ++i)
            if (SUCCEEDED(parts_[i].descriptor->GetUINT64(MF_PD_DURATION, &duration))) {
                timed = true;
                if (duration > longest) longest = duration;
            }
        if (SUCCEEDED(hr) && timed) hr = descriptor_->SetUINT64(MF_PD_DURATION, longest);
        for (DWORD i = 0; i < streams; ++i) if (list[i]) list[i]->Release();
        HeapFree(GetProcessHeap(), 0, list);
        HeapFree(GetProcessHeap(), 0, selected);
        if (SUCCEEDED(hr)) hr = MFCreateEventQueue(queue_.put());
        // 先配置全部訂閱物件，再開始訂閱：配置失敗時不留下任何訂閱。
        for (DWORD i = 0; i < count_ && SUCCEEDED(hr); ++i) {
            auto *events = make<SourceEvents>(this, i, parts_[i].source.get());
            parts_[i].events.reset(events);
            if (events) events->Release(); else hr = E_OUTOFMEMORY;
        }
        for (DWORD i = 0; i < count_ && SUCCEEDED(hr); ++i) hr = parts_[i].source->BeginGetEvent(parts_[i].events.get(), nullptr);
        // 訂閱期間由子來源的事件佇列持有訂閱物件；本物件不再持有，避免與訂閱物件互相持有。
        for (DWORD i = 0; i < count_; ++i) parts_[i].events.reset(nullptr);
        return hr;
    }
    // 子來源事件：命令的狀態事件等各來源都回應才送出一次，結尾事件等所有子來源都結束才送出一次，其他事件直接轉送。
    Delivery deliver(DWORD index, IMFMediaEvent *event) {
        MediaEventType type = MEUnknown;
        HRESULT status = S_OK;
        if (FAILED(event->GetType(&type)) || FAILED(event->GetStatus(&status))) return Delivery::Keep;
        Ref<IMFMediaEventQueue> queue;
        MediaEventType send = MEUnknown;
        HRESULT send_status = S_OK;
        PROPVARIANT value;
        PropVariantInit(&value);
        {
            Lock lock(lock_);
            if (abandoned_) return Delivery::Return;
            if (shutdown_ || index >= count_) return Delivery::Stop;
            auto& part = parts_[index];
            queue.reset(queue_.get());
            switch (type) {
            case MESourceStarted: case MESourceSeeked: case MESourceStopped: case MESourcePaused: {
                if (!part.size) break; // 不是回應合併來源的命令：直接轉送
                Command *command = find(part.queue[part.head]);
                part.head = (part.head + 1) % queue_limit;
                --part.size;
                if (!command) break;
                if (FAILED(status) && SUCCEEDED(command->status)) command->status = status;
                if (type == MESourceStarted) command->started = true;
                if (command->value.vt == VT_EMPTY) (void)event->GetValue(&command->value);
                if (--command->pending) return Delivery::Keep;
                if (!command->silent) {
                    const bool start = command->wait == MESourceStarted;
                    send = start ? static_cast<MediaEventType>(command->started ? MESourceStarted : MESourceSeeked) : command->wait;
                    send_status = command->status;
                    (void)PropVariantCopy(&value, &command->value);
                }
                close(*command);
                if (send == MEUnknown) return Delivery::Keep;
                break;
            }
            case MEEndOfPresentation: {
                // 子來源還欠合併來源 Start 的回應時，這是上一輪的結尾。
                if (start_pending(part)) return Delivery::Keep;
                part.ended = true;
                for (DWORD i = 0; i < count_; ++i) if (!parts_[i].ended) return Delivery::Keep;
                for (DWORD i = 0; i < count_; ++i) parts_[i].ended = false;
                send = type;
                break;
            }
            default:
                break;
            }
        }
        HRESULT hr;
        if (send == MEUnknown) hr = queue->QueueEvent(event);
        else hr = queue->QueueEventParamVar(send, no_guid, send_status, &value);
        PropVariantClear(&value);
        return SUCCEEDED(hr) || hr != MF_E_SHUTDOWN ? Delivery::Keep : Delivery::Stop;
    }
    // 建立失敗：不關閉呼叫端的子來源；已送出的訂閱收到事件時把事件放回子來源的佇列，並放開本物件。
    void abandon() { Lock lock(lock_); shutdown_ = abandoned_ = true; }
    // 子來源 source 的串流 stream_id 在合併呈現描述中的位置（序列來源把片段拓撲的來源節點改指向合併後的串流）。
    HRESULT locate(IUnknown *source, DWORD stream_id, DWORD& index) {
        Ref<IUnknown> wanted;
        HRESULT hr = source ? source->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(wanted.put())) : E_POINTER;
        if (FAILED(hr)) return hr;
        Lock lock(lock_);
        for (DWORD i = 0; i < count_; ++i) {
            Ref<IUnknown> identity;
            hr = parts_[i].source.get()->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(identity.put()));
            if (FAILED(hr)) return hr;
            if (identity.get() != wanted.get()) continue;
            for (DWORD j = 0; j < parts_[i].count; ++j) {
                BOOL selected = FALSE;
                Ref<IMFStreamDescriptor> stream;
                DWORD id = 0;
                hr = parts_[i].descriptor->GetStreamDescriptorByIndex(j, &selected, stream.put());
                if (SUCCEEDED(hr)) hr = stream->GetStreamIdentifier(&id);
                if (FAILED(hr)) return hr;
                if (id == stream_id) { index = parts_[i].first + j; return S_OK; }
            }
            return MF_E_INVALIDSTREAMNUMBER;
        }
        return MF_E_TOPO_MISSING_SOURCE;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IMFMediaEventGenerator && iid != IID_IMFMediaSource) return E_NOINTERFACE;
        *out = static_cast<IMFMediaSource *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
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
    // 能力：可搜尋、可暫停等須全部來源都支援；即時、慢速搜尋、多重呈現任一來源有就成立。
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *characteristics) override {
        if (!characteristics) return E_POINTER;
        Lock lock(lock_);
        HRESULT hr = check();
        if (FAILED(hr)) return hr;
        constexpr DWORD any = MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_HAS_SLOW_SEEK | MFMEDIASOURCE_HAS_MULTIPLE_PRESENTATIONS;
        DWORD all = ~0U & ~any, some = 0;
        for (DWORD i = 0; i < count_; ++i) {
            DWORD value = 0;
            hr = parts_[i].source->GetCharacteristics(&value);
            if (FAILED(hr)) return hr;
            all &= value;
            some |= value & any;
        }
        *characteristics = (all & ~any) | some;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Lock lock(lock_);
        const HRESULT hr = check();
        return FAILED(hr) ? hr : descriptor_->Clone(out);
    }
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor *descriptor, const GUID *format, const PROPVARIANT *start) override {
        if (!descriptor || !start) return E_INVALIDARG;
        if (format && *format != no_guid) return MF_E_UNSUPPORTED_TIME_FORMAT;
        Lock lock(lock_);
        HRESULT hr = check();
        if (FAILED(hr)) return hr;
        DWORD streams = 0;
        hr = descriptor->GetStreamDescriptorCount(&streams);
        if (FAILED(hr)) return hr;
        if (!count_ || streams != parts_[count_ - 1].first + parts_[count_ - 1].count) return E_INVALIDARG;
        // 依合併呈現描述的選取狀態設定各子來源的呈現描述。
        for (DWORD i = 0; i < count_; ++i)
            for (DWORD j = 0; j < parts_[i].count; ++j) {
                BOOL selected = FALSE;
                Ref<IMFStreamDescriptor> stream;
                hr = descriptor->GetStreamDescriptorByIndex(parts_[i].first + j, &selected, stream.put());
                if (SUCCEEDED(hr)) hr = selected ? parts_[i].descriptor->SelectStream(j) : parts_[i].descriptor->DeselectStream(j);
                if (FAILED(hr)) return hr;
            }
        if (!room()) return MF_E_INVALIDREQUEST;
        // 新一輪：各子來源的結尾重新計算（之前在途的結尾事件因 Start 尚待回應而丟棄）。
        for (DWORD i = 0; i < count_; ++i) parts_[i].ended = false;
        return issue(MESourceStarted, [&](Part& part) { return part.source->Start(part.descriptor.get(), format, start); },
                     MESourceStopped, [](Part& part) { return part.source->Stop(); });
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        Lock lock(lock_);
        const HRESULT hr = check();
        if (FAILED(hr)) return hr;
        return issue(MESourceStopped, [](Part& part) { return part.source->Stop(); }, MEUnknown, [](Part&) { return S_OK; });
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        Lock lock(lock_);
        const HRESULT hr = check();
        if (FAILED(hr)) return hr;
        // 暫停失敗：已暫停的子來源從目前位置繼續（VT_EMPTY）。
        return issue(MESourcePaused, [](Part& part) { return part.source->Pause(); }, MESourceStarted, [](Part& part) {
            PROPVARIANT current;
            PropVariantInit(&current);
            return part.source->Start(part.descriptor.get(), nullptr, &current);
        });
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Ref<IMFMediaEventQueue> queue;
        {
            Lock lock(lock_);
            if (shutdown_) return MF_E_SHUTDOWN;
            shutdown_ = true;
            queue.reset(queue_.get());
        }
        for (DWORD i = 0; i < count_; ++i) (void)parts_[i].source->Shutdown();
        return queue ? queue->Shutdown() : S_OK;
    }
};

SourceEvents::SourceEvents(AggregateSource *owner, DWORD index, IMFMediaSource *source) : owner_(owner), index_(index), source_(source) {
    owner_->AddRef();
}
SourceEvents::~SourceEvents() { owner_->Release(); }
HRESULT STDMETHODCALLTYPE SourceEvents::Invoke(IMFAsyncResult *result) {
    Ref<IMFMediaEvent> event;
    if (FAILED(source_->EndGetEvent(result, event.put())) || !event) return S_OK;
    switch (owner_->deliver(index_, event.get())) {
    case Delivery::Keep: (void)source_->BeginGetEvent(this, nullptr); break;
    case Delivery::Return: {
        // 放棄的訂閱取走了呼叫端的事件：原樣放回子來源的佇列。
        MediaEventType type = MEUnknown;
        GUID extended = no_guid;
        HRESULT status = S_OK;
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(event->GetType(&type)) && SUCCEEDED(event->GetStatus(&status))) {
            (void)event->GetExtendedType(&extended);
            (void)event->GetValue(&value);
            (void)source_->QueueEvent(type, extended, status, &value);
        }
        PropVariantClear(&value);
        break;
    }
    case Delivery::Stop: break;
    }
    return S_OK;
}
}

extern "C" HRESULT WINAPI MFCreateStandardQualityManager(IMFQualityManager **out) {
    if (!out) return E_POINTER;
    *out = make<QualityManager>();
    return *out ? S_OK : E_OUTOFMEMORY;
}

extern "C" HRESULT WINAPI MFCreatePMPServer(DWORD, IMFPMPServer **out) {
    if (!out) return E_POINTER;
    *out = make<PmpServer>();
    return *out ? S_OK : E_OUTOFMEMORY;
}

extern "C" HRESULT WINAPI MFCreatePMPMediaSession(DWORD, IMFAttributes *configuration, IMFMediaSession **session,
                                                  IMFActivate **enabler) {
    if (enabler) *enabler = nullptr;
    if (!session) return E_POINTER;
    *session = nullptr;
    return MFCreateMediaSession(configuration, session);
}

extern "C" HRESULT WINAPI MFCreateRemoteDesktopPlugin(IMFRemoteDesktopPlugin **out) {
    if (!out) return E_POINTER;
    *out = make<RemoteDesktopPlugin>();
    return *out ? S_OK : E_OUTOFMEMORY;
}

extern "C" HRESULT WINAPI MFCreateProxyLocator(LPCWSTR protocol, IPropertyStore *configuration, IMFNetProxyLocator **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto *locator = make<ProxyLocator>();
    if (!locator) return E_OUTOFMEMORY;
    const HRESULT hr = locator->initialize(protocol, configuration);
    if (FAILED(hr)) { locator->Release(); return hr; }
    *out = locator;
    return S_OK;
}

extern "C" HRESULT WINAPI MFCreateAggregateSource(IMFCollection *collection, IMFMediaSource **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!collection) return E_POINTER;
    auto *source = make<AggregateSource>();
    if (!source) return E_OUTOFMEMORY;
    const HRESULT hr = source->initialize(collection);
    if (FAILED(hr)) { source->abandon(); source->Release(); return hr; }
    *out = source;
    return S_OK;
}
