namespace {
constexpr GUID host_lookup_result_iid{0x91bb277f,0xec9a,0x45bb,{0x81,0x5d,0x4e,0x46,0xee,0x82,0xac,0x0a}};
constexpr DWORD max_host_addresses = 1000000;

class HostLookup final : public MFASYNCRESULT, public IMFAsyncCallback {
    Lifetime life_;
    Ref<IUnknown> state_;
    WCHAR *name_{};
    SOCKADDR_STORAGE *addresses_{};
    DWORD count_{};
    bool local_{};
    bool sockets_{};
    LONG started_{};

    void close_sockets() {
        if (sockets_) {
            sockets_ = false;
            WSACleanup();
        }
    }

    HRESULT allocate_addresses(DWORD count) {
        if (!count) return E_FAIL;
        addresses_ = static_cast<SOCKADDR_STORAGE *>(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, static_cast<SIZE_T>(count) * sizeof(*addresses_)));
        if (!addresses_) return E_OUTOFMEMORY;
        count_ = count;
        return S_OK;
    }

    // 從任一位址開始輪替，完整保留解析器產生的相對順序。
    DWORD first_address() const { return count_ == 1 ? 0 : static_cast<DWORD>(rand()) % count_; }

    HRESULT lookup_local() {
        MIB_UNICASTIPADDRESS_TABLE *table = nullptr;
        const DWORD error = GetUnicastIpAddressTable(AF_UNSPEC, &table);
        if (error) return HRESULT_FROM_WIN32(error);

        const auto is_source = [](const MIB_UNICASTIPADDRESS_ROW &row) {
            return !row.SkipAsSource && (row.Address.si_family == AF_INET || row.Address.si_family == AF_INET6);
        };
        DWORD count = 0;
        for (ULONG i = 0; i < table->NumEntries && count < max_host_addresses; ++i)
            if (is_source(table->Table[i])) ++count;
        const HRESULT status = allocate_addresses(count);
        if (SUCCEEDED(status)) {
            DWORD position = first_address();
            for (ULONG i = 0, written = 0; i < table->NumEntries && written < count; ++i) {
                const auto &row = table->Table[i];
                if (!is_source(row)) continue;
                const SIZE_T size = row.Address.si_family == AF_INET ? sizeof(SOCKADDR_IN) : sizeof(SOCKADDR_IN6);
                memcpy(&addresses_[position], &row.Address, size);
                position = (position + 1) % count;
                ++written;
            }
        }
        FreeMibTable(table);
        return status;
    }

    HRESULT lookup_name() {
        ADDRINFOW hints{};
        hints.ai_flags = AI_CANONNAME;
        ADDRINFOW *head = nullptr;
        const int error = GetAddrInfoW(name_, nullptr, &hints, &head);
        if (error) return HRESULT_FROM_WIN32(error);

        const auto address_length = [](const ADDRINFOW &item) -> SIZE_T {
            return item.ai_addr ? (std::min)(item.ai_addrlen, sizeof(SOCKADDR_STORAGE)) : 0;
        };
        DWORD count = 0;
        for (const auto *entry = head; entry && count < max_host_addresses; entry = entry->ai_next)
            if (address_length(*entry)) ++count;
        const HRESULT status = allocate_addresses(count);
        if (SUCCEEDED(status)) {
            DWORD position = first_address();
            for (const auto *entry = head; entry && count; entry = entry->ai_next) {
                const SIZE_T size = address_length(*entry);
                if (!size) continue;
                memcpy(&addresses_[position], entry->ai_addr, size);
                position = (position + 1) % count_;
                --count;
            }
        }
        FreeAddrInfoW(head);
        return status;
    }

public:
    HostLookup(IMFAsyncCallback *callback, IUnknown *state) : MFASYNCRESULT{}, state_(state) {
        pCallback = callback;
        if (pCallback) pCallback->AddRef();
        hrStatusResult = E_PENDING;
    }

    ~HostLookup() {
        close_sockets();
        if (name_) HeapFree(GetProcessHeap(), 0, name_);
        if (addresses_) HeapFree(GetProcessHeap(), 0, addresses_);
        if (pCallback) pCallback->Release();
    }

    HRESULT initialize(const WCHAR *name) {
        WSADATA data;
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error) return HRESULT_FROM_WIN32(error);
        sockets_ = true;

        WCHAR computer[256];
        DWORD length = _countof(computer);
        const BOOL have_computer = GetComputerNameExW(ComputerNameDnsHostname, computer, &length);
        if (!name && !have_computer) return HRESULT_FROM_WIN32(GetLastError());
        local_ = !name || !*name || lstrcmpiW(name, L"..localmachine") == 0 ||
                 (have_computer && lstrcmpiW(name, computer) == 0);
        if (local_) return S_OK;

        const SIZE_T chars = wcslen(name);
        if (chars >= SIZE_MAX / sizeof(WCHAR)) return E_OUTOFMEMORY;
        const SIZE_T bytes = (chars + 1) * sizeof(WCHAR);
        name_ = static_cast<WCHAR *>(HeapAlloc(GetProcessHeap(), 0, bytes));
        if (!name_) return E_OUTOFMEMORY;
        memcpy(name_, name, bytes);
        return S_OK;
    }

    HRESULT addresses(SOCKADDR_STORAGE **out, DWORD *count) {
        const HRESULT status = GetStatus();
        if (FAILED(status)) return status;
        *out = addresses_;
        *count = count_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == IID_IMFAsyncResult || iid == host_lookup_result_iid)
            *out = static_cast<IMFAsyncResult *>(this);
        else if (iid == IID_IMFAsyncCallback)
            *out = static_cast<IMFAsyncCallback *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE GetStatus() override { return InterlockedCompareExchange(&hrStatusResult, 0, 0); }
    HRESULT STDMETHODCALLTYPE SetStatus(HRESULT status) override {
        InterlockedExchange(&hrStatusResult, status);
        return S_OK;
    }
    IUnknown *STDMETHODCALLTYPE GetStateNoAddRef() override { return state_.get(); }
    HRESULT STDMETHODCALLTYPE GetState(IUnknown **state) override {
        if (!state) return E_POINTER;
        *state = state_.get();
        if (!*state) return E_POINTER;
        (*state)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetObject(IUnknown **out) override {
        if (out) *out = nullptr;
        return E_POINTER;
    }

    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *work) override {
        if (!work || work->GetStateNoAddRef() != static_cast<IMFAsyncResult *>(this) ||
            InterlockedCompareExchange(&started_, 1, 0) != 0)
            return MF_E_INVALIDREQUEST;
        const HRESULT status = local_ ? lookup_local() : lookup_name();
        close_sockets();
        SetStatus(status);
        return pCallback ? MFInvokeCallback(this) : S_OK;
    }
};
}

extern "C" HRESULT WINAPI MFBeginGetHostByName(const WCHAR *name, IMFAsyncCallback *callback, IUnknown *state) {
    const HRESULT platform = QueryNetworkPlatform();
    if (FAILED(platform)) return platform;
    auto *request = make<HostLookup>(callback, state);
    if (!request) return E_OUTOFMEMORY;
    HRESULT status = request->initialize(name);
    if (SUCCEEDED(status))
        status = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_MULTITHREADED, request, static_cast<IMFAsyncResult *>(request));
    request->Release();
    return status;
}

extern "C" HRESULT WINAPI MFEndGetHostByName(IMFAsyncResult *result, SOCKADDR_STORAGE **addresses, DWORD *count) {
    const HRESULT platform = QueryNetworkPlatform();
    if (FAILED(platform)) return platform;
    if (!result || !addresses || !count) return E_POINTER;
    Ref<IMFAsyncResult> lookup;
    if (FAILED(result->QueryInterface(host_lookup_result_iid, reinterpret_cast<void **>(lookup.put()))) || !lookup)
        return E_INVALIDARG;
    // 傳回結果物件擁有的陣列，呼叫端可保留 IMFAsyncResult 以延長有效期。
    return static_cast<HostLookup *>(static_cast<MFASYNCRESULT *>(lookup.get()))->addresses(addresses, count);
}
