namespace {
constexpr GUID mf_socket_result_iid{0x49e95895,0x5841,0x4cd9,{0x9d,0xe3,0xcf,0xb8,0x69,0x9c,0xf4,0xb6}};
constexpr GUID mf_socket_iid{0xa990f0fa,0x60bb,0x454b,{0xa3,0xbc,0xb4,0xfb,0x11,0x05,0x46,0x97}};
constexpr HRESULT socket_not_supported = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
constexpr HRESULT socket_reservation_failed = static_cast<HRESULT>(0xc00d2ef9);

struct MfNetBuffer {
    BYTE *data;
    ULONG length;
};

struct MfSocket : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE BeginSend(BYTE *, ULONG, IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndSend(IMFAsyncResult *) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginMultipleSend(MfNetBuffer *, ULONG, IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndMultipleSend(IMFAsyncResult *) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginReceive(BYTE *, ULONG, IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndReceive(IMFAsyncResult *, ULONG *) = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOptions(ULONG, BYTE *, ULONG *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOptions(ULONG, BYTE *, ULONG) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginConnect(const SOCKADDR_STORAGE *, IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndConnect(IMFAsyncResult *) = 0;
    virtual HRESULT STDMETHODCALLTYPE Join(const SOCKADDR_STORAGE *, const SOCKADDR_STORAGE *) = 0;
    virtual HRESULT STDMETHODCALLTYPE Leave(const SOCKADDR_STORAGE *) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginMultipleSendTo(MfNetBuffer *, ULONG, const SOCKADDR_STORAGE *,
                                                          IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndMultipleSendTo(IMFAsyncResult *) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginReceiveFrom(BYTE *, ULONG, SOCKADDR_STORAGE *,
                                                       IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndReceiveFrom(IMFAsyncResult *, ULONG *) = 0;
    virtual SOCKET STDMETHODCALLTYPE GetSocket() = 0;
};

struct MfSocketListener : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Listen(ULONG) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginAccept(IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndAccept(IMFAsyncResult *, MfSocket **) = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOptions(ULONG, BYTE *, ULONG *) = 0;
};

HRESULT socket_failure(int error = WSAGetLastError()) {
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

int mf_socket_address_size(const SOCKADDR_STORAGE *address) {
    if (!address) return 0;
    if (address->ss_family == AF_INET) return sizeof(SOCKADDR_IN);
    if (address->ss_family == AF_INET6) return sizeof(SOCKADDR_IN6);
    return 0;
}

class MfSocketHandle {
    bool started_{};
public:
    CRITICAL_SECTION section{};
    SOCKET value{INVALID_SOCKET};
    int family{}, protocol{};

    MfSocketHandle() { InitializeCriticalSection(&section); }
    ~MfSocketHandle() {
        close();
        if (started_) WSACleanup();
        DeleteCriticalSection(&section);
    }

    HRESULT open(int address_family, int socket_type, int socket_protocol) {
        WSADATA data;
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error) return socket_failure(error);
        started_ = true;
        family = address_family;
        protocol = socket_protocol;
        value = WSASocketW(family, socket_type, protocol, nullptr, 0, WSA_FLAG_OVERLAPPED);
        return value == INVALID_SOCKET ? socket_failure() : S_OK;
    }

    HRESULT bind_local(const SOCKADDR_STORAGE *address, BOOL reuse) const {
        if (setsockopt(value, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse))
            == SOCKET_ERROR) return socket_failure();
        if (family == AF_INET6) {
            const DWORD disabled = 0;
            setsockopt(value, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char *>(&disabled), sizeof(disabled));
        }
        return bind(value, reinterpret_cast<const SOCKADDR *>(address), mf_socket_address_size(address))
            == SOCKET_ERROR ? socket_failure() : S_OK;
    }

    HRESULT close() {
        Lock lock(section);
        if (value == INVALID_SOCKET) return S_OK;
        if (closesocket(value) == SOCKET_ERROR) return socket_failure();
        value = INVALID_SOCKET;
        return S_OK;
    }

    HRESULT endpoint(bool peer, BYTE *out) const {
        SOCKADDR_STORAGE address{};
        int size = sizeof(address);
        auto *socket_address = reinterpret_cast<SOCKADDR *>(&address);
        const int result = peer ? getpeername(value, socket_address, &size) : getsockname(value, socket_address, &size);
        if (result == SOCKET_ERROR) return socket_failure();
        memcpy(out, &address, sizeof(address));
        return S_OK;
    }
};

enum class MfSocketAction { send, receive, receive_from, connect, accept };

class MfSocketRequest final : public MFASYNCRESULT, public IMFAsyncCallback {
    Lifetime life_;
    Ref<IUnknown> owner_, state_;
    MfSocketHandle& socket_;
    LONG started_{};
    bool submitted_{};
    bool accepted_request_{};
public:
    const MfSocketAction action;
    Ref<MfSocket> accepted;
    SOCKET accepted_handle{INVALID_SOCKET};
    SOCKADDR_STORAGE *address_out{};
    SOCKADDR_STORAGE sender{};
    int sender_size{sizeof(sender)};
    DWORD flags{};
    DWORD transferred{};
    static constexpr DWORD accept_address_size = sizeof(SOCKADDR_IN6) + 16;
    BYTE accept_addresses[accept_address_size * 2]{};

    MfSocketRequest(IUnknown *owner, MfSocketHandle *socket, MfSocketAction verb,
                    IMFAsyncCallback *callback, IUnknown *state)
        : MFASYNCRESULT{}, owner_(owner), state_(state), socket_(*socket), action(verb) {
        pCallback = callback;
        pCallback->AddRef();
        hrStatusResult = E_PENDING;
    }

    ~MfSocketRequest() {
        if (submitted_) {
            Lock lock(socket_.section);
            if (socket_.value != INVALID_SOCKET)
                CancelIoEx(reinterpret_cast<HANDLE>(socket_.value), &overlapped);
        }
        if (hEvent) CloseHandle(hEvent);
        pCallback->Release();
    }

    template<class Start> HRESULT submit(Start start) {
        Lock lock(socket_.section);
        if (socket_.value == INVALID_SOCKET) return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!hEvent) return HRESULT_FROM_WIN32(GetLastError());
        overlapped.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(hEvent) | 1);
        Ref<IMFAsyncResult> waiter;
        HRESULT status = MFCreateAsyncResult(nullptr, static_cast<IMFAsyncCallback *>(this), nullptr, waiter.put());
        if (FAILED(status)) return status;
        MFWORKITEM_KEY key{};
        status = MFPutWaitingWorkItem(hEvent, 0, waiter.get(), &key);
        if (FAILED(status)) return status;
        const int error = start(*this, socket_.value);
        submitted_ = error == WSA_IO_PENDING;
        accepted_request_ = !error || submitted_;
        if (!error) {
            // Winsock 可同步完成；同一事件的等待登錄只派送一次。
            SetEvent(hEvent);
        } else if (!submitted_) {
            MFCancelWorkItem(key);
            return socket_failure(error);
        }
        return S_OK;
    }

    static HRESULT finish(IMFAsyncResult *result, IUnknown *owner, MfSocketAction expected,
                          ULONG *bytes = nullptr, MfSocket **accepted = nullptr) {
        if (!result) return E_INVALIDARG;
        Ref<IMFAsyncResult> identity;
        if (FAILED(result->QueryInterface(mf_socket_result_iid, reinterpret_cast<void **>(identity.put()))) || !identity)
            return E_INVALIDARG;
        auto *request = static_cast<MfSocketRequest *>(static_cast<MFASYNCRESULT *>(identity.get()));
        if (request->owner_.get() != owner || request->action != expected) return E_INVALIDARG;
        const HRESULT status = request->GetStatus();
        if (FAILED(status)) return status;
        if (bytes) *bytes = request->dwBytesTransferred;
        if (accepted) {
            *accepted = request->accepted.get();
            (*accepted)->AddRef();
        }
        return status;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == IID_IMFAsyncResult || iid == mf_socket_result_iid)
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
    HRESULT STDMETHODCALLTYPE GetState(IUnknown **out) override {
        if (!out) return E_POINTER;
        *out = state_.get();
        if (!*out) return E_POINTER;
        (*out)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetObject(IUnknown **out) override {
        if (out) *out = nullptr;
        return E_POINTER;
    }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *) override {
        if (InterlockedCompareExchange(&started_, 1, 0)) return MF_E_INVALIDREQUEST;
        HRESULT status = S_OK;
        {
            Lock lock(socket_.section);
            if (!accepted_request_) return S_OK;
            const SOCKET handle = socket_.value;
            if (submitted_) {
                if (handle == INVALID_SOCKET) {
                    // closesocket 已完成取消。保留在關閉前就成功完成的 I/O 結果。
                    if (overlapped.Internal == 0) transferred = static_cast<DWORD>(overlapped.InternalHigh);
                    else status = HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
                } else if (!WSAGetOverlappedResult(handle, &overlapped, &transferred, FALSE, &flags)) {
                    status = socket_failure();
                }
            }
            submitted_ = false;
            if (SUCCEEDED(status) && (action == MfSocketAction::accept ||
                                     (action == MfSocketAction::connect && socket_.protocol == IPPROTO_TCP))) {
                if (handle == INVALID_SOCKET) status = HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
                else if (action == MfSocketAction::accept) {
                    if (setsockopt(accepted_handle, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT,
                                   reinterpret_cast<const char *>(&handle), sizeof(handle)) == SOCKET_ERROR)
                        status = socket_failure();
                } else if (setsockopt(handle, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, nullptr, 0) == SOCKET_ERROR) {
                    status = socket_failure();
                }
            }
        }
        if (SUCCEEDED(status) && address_out) *address_out = sender;
        dwBytesTransferred = transferred;
        SetStatus(status);
        return MFInvokeCallback(this);
    }
};

template<class Start>
HRESULT start_mf_socket(IUnknown *owner, MfSocketHandle& handle, MfSocketAction action,
                        IMFAsyncCallback *callback, IUnknown *state, Start start) {
    if (!callback) return E_INVALIDARG;
    auto *request = make<MfSocketRequest>(owner, &handle, action, callback, state);
    if (!request) return E_OUTOFMEMORY;
    const HRESULT status = request->submit(start);
    request->Release();
    return status;
}

class MfSocketImpl final : public MfSocket {
    Lifetime life_;
    MfSocketHandle socket_;

    HRESULT send(MfNetBuffer *buffers, ULONG count, const SOCKADDR_STORAGE *target,
                 IMFAsyncCallback *callback, IUnknown *state) {
        if (!buffers || !count) return E_INVALIDARG;
        const int size = mf_socket_address_size(target);
        if (target && !size) return E_INVALIDARG;
        WSABUF local[16];
        Array<WSABUF> dynamic;
        if (count > _countof(local) && !dynamic.allocate(count)) return E_OUTOFMEMORY;
        auto *items = count > _countof(local) ? dynamic.begin() : local;
        for (ULONG i = 0; i < count; ++i) {
            if (!buffers[i].data && buffers[i].length) return E_INVALIDARG;
            items[i] = {buffers[i].length, reinterpret_cast<char *>(buffers[i].data)};
        }
        return start_mf_socket(this, socket_, MfSocketAction::send, callback, state,
            [&](MfSocketRequest& request, SOCKET handle) {
                const int result = target
                    ? WSASendTo(handle, items, count, &request.transferred, 0,
                                reinterpret_cast<const SOCKADDR *>(target), size, &request.overlapped, nullptr)
                    : WSASend(handle, items, count, &request.transferred, 0, &request.overlapped, nullptr);
                return result == SOCKET_ERROR ? WSAGetLastError() : 0;
            });
    }

    HRESULT receive(BYTE *buffer, ULONG length, SOCKADDR_STORAGE *sender, IMFAsyncCallback *callback, IUnknown *state) {
        if (!buffer && length) return E_INVALIDARG;
        WSABUF item{length, reinterpret_cast<char *>(buffer)};
        return start_mf_socket(this, socket_, sender ? MfSocketAction::receive_from : MfSocketAction::receive,
            callback, state, [&](MfSocketRequest& request, SOCKET handle) {
                request.address_out = sender;
                const int result = sender
                    ? WSARecvFrom(handle, &item, 1, &request.transferred, &request.flags,
                                  reinterpret_cast<SOCKADDR *>(&request.sender), &request.sender_size,
                                  &request.overlapped, nullptr)
                    : WSARecv(handle, &item, 1, &request.transferred, &request.flags, &request.overlapped, nullptr);
                return result == SOCKET_ERROR ? WSAGetLastError() : 0;
            });
    }

    struct Membership {
        Membership *next;
        SOCKADDR_STORAGE group;
        SOCKADDR_STORAGE local;
    };
    Membership *memberships_{};

    HRESULT multicast(const SOCKADDR_STORAGE& group, const SOCKADDR_STORAGE& local, bool add) {
        const SOCKET handle = socket_.value;
        int result;
        if (group.ss_family == AF_INET) {
            const auto& address = reinterpret_cast<const SOCKADDR_IN&>(group);
            const auto& adapter = reinterpret_cast<const SOCKADDR_IN&>(local);
            const ip_mreq request{address.sin_addr, adapter.sin_addr};
            result = setsockopt(handle, IPPROTO_IP, add ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP,
                                reinterpret_cast<const char *>(&request), sizeof(request));
        } else {
            const auto& address = reinterpret_cast<const SOCKADDR_IN6&>(group);
            const auto& adapter = reinterpret_cast<const SOCKADDR_IN6&>(local);
            const ipv6_mreq request{address.sin6_addr, adapter.sin6_scope_id ? adapter.sin6_scope_id :
                                                                              address.sin6_scope_id};
            result = setsockopt(handle, IPPROTO_IPV6, add ? IPV6_JOIN_GROUP : IPV6_LEAVE_GROUP,
                                reinterpret_cast<const char *>(&request), sizeof(request));
        }
        return result == SOCKET_ERROR ? socket_failure() : S_OK;
    }

public:
    ~MfSocketImpl() {
        while (memberships_) {
            auto *current = memberships_;
            memberships_ = current->next;
            HeapFree(GetProcessHeap(), 0, current);
        }
    }

    HRESULT initialize(int protocol, const SOCKADDR_STORAGE& local, DWORD options) {
        if (options & 0x10) return socket_failure(WSAEOPNOTSUPP); // Winsock Registered I/O。
        HRESULT status = socket_.open(local.ss_family, protocol == IPPROTO_TCP ? SOCK_STREAM : SOCK_DGRAM, protocol);
        if (FAILED(status)) return status;
        if (protocol == IPPROTO_UDP && (options & 4)) {
            const BOOL enabled = TRUE;
            setsockopt(socket_.value, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&enabled), sizeof(enabled));
        }
        return socket_.bind_local(&local, !(options & 2));
    }

    HRESULT prepare_accept(MfSocketHandle& listener) {
        return socket_.open(listener.family, SOCK_STREAM, listener.protocol);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != mf_socket_iid) return E_NOINTERFACE;
        *out = static_cast<MfSocket *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE BeginSend(BYTE *data, ULONG size, IMFAsyncCallback *cb, IUnknown *state) override {
        MfNetBuffer buffer{data, size};
        return send(&buffer, 1, nullptr, cb, state);
    }
    HRESULT STDMETHODCALLTYPE EndSend(IMFAsyncResult *result) override {
        return MfSocketRequest::finish(result, this, MfSocketAction::send);
    }
    HRESULT STDMETHODCALLTYPE BeginMultipleSend(MfNetBuffer *buffers, ULONG count, IMFAsyncCallback *cb,
                                                 IUnknown *state) override {
        return send(buffers, count, nullptr, cb, state);
    }
    HRESULT STDMETHODCALLTYPE EndMultipleSend(IMFAsyncResult *result) override { return EndSend(result); }
    HRESULT STDMETHODCALLTYPE BeginReceive(BYTE *data, ULONG size, IMFAsyncCallback *cb, IUnknown *state) override {
        return receive(data, size, nullptr, cb, state);
    }
    HRESULT STDMETHODCALLTYPE EndReceive(IMFAsyncResult *result, ULONG *bytes) override {
        return bytes ? MfSocketRequest::finish(result, this, MfSocketAction::receive, bytes) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE Close() override { return socket_.close(); }

    HRESULT STDMETHODCALLTYPE GetOptions(ULONG option, BYTE *out, ULONG *size) override {
        if (!out || !size) return E_INVALIDARG;
        const ULONG requested = *size;
        ULONG needed = sizeof(DWORD);
        int level = SOL_SOCKET, name = 0;
        switch (option) {
        case 0: break;
        case 1: level = IPPROTO_IP; name = IP_TOS; break;
        case 0x34: name = SO_MAX_MSG_SIZE; break;
        case 0x36: name = SO_SNDBUF; break;
        case 0x65: case 0x66: needed = sizeof(SOCKADDR_STORAGE); break;
        default: return socket_not_supported;
        }
        if (requested < needed) {
            *size = needed;
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }
        Lock lock(socket_.section);
        if (socket_.value == INVALID_SOCKET) return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        if (option == 0x65 || option == 0x66) return socket_.endpoint(option == 0x66, out);
        DWORD value = socket_.protocol == IPPROTO_TCP;
        int length = sizeof(value);
        if (name && getsockopt(socket_.value, level, name, reinterpret_cast<char *>(&value), &length) == SOCKET_ERROR)
            return socket_failure();
        memcpy(out, &value, sizeof(value));
        if (option != 0) *size = needed;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetOptions(ULONG option, BYTE *data, ULONG size) override {
        if (!data) return E_INVALIDARG;
        Lock lock(socket_.section);
        if (socket_.value == INVALID_SOCKET) return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        if (option == 0x64) {
            if (size != 2 * sizeof(DWORD)) return E_INVALIDARG;
            DWORD times[2];
            memcpy(times, data, sizeof(times));
            tcp_keepalive value{times[0] != 0, times[0], times[1]};
            DWORD result{};
            if (WSAIoctl(socket_.value, SIO_KEEPALIVE_VALS, &value, sizeof(value), nullptr, 0, &result, nullptr, nullptr)
                != SOCKET_ERROR) return S_OK;
            const BOOL enabled = value.onoff != 0;
            return setsockopt(socket_.value, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char *>(&enabled),
                              sizeof(enabled)) == SOCKET_ERROR ? socket_failure() : S_OK;
        }
        if (option == 0x67) {
            if (size != sizeof(TCP_INITIAL_RTO_PARAMETERS)) return E_INVALIDARG;
            TCP_INITIAL_RTO_PARAMETERS parameters{};
            memcpy(&parameters, data, 3);
            DWORD used{};
            return WSAIoctl(socket_.value, SIO_TCP_INITIAL_RTO, &parameters, sizeof(parameters), nullptr,
                            0, &used, nullptr, nullptr)
                == SOCKET_ERROR ? socket_failure() : S_OK;
        }
        if (size != sizeof(DWORD)) return E_INVALIDARG;
        DWORD value{};
        memcpy(&value, data, sizeof(value));
        int level = SOL_SOCKET, name;
        switch (option) {
        case 1: level = IPPROTO_IP; name = IP_TOS; break;
        case 0x32: {
            u_long nonblocking = !value;
            return ioctlsocket(socket_.value, FIONBIO, &nonblocking) == SOCKET_ERROR ? socket_failure() : S_OK;
        }
        case 0x33: name = SO_RCVBUF; break;
        case 0x34: return socket_not_supported;
        case 0x35: level = IPPROTO_TCP; name = TCP_NODELAY; break;
        case 0x36: name = SO_SNDBUF; break;
        case 0x37: level = IPPROTO_TCP; name = TCP_NOSYNRETRIES; break;
        default: return E_INVALIDARG;
        }
        return setsockopt(socket_.value, level, name, reinterpret_cast<const char *>(&value), sizeof(value))
            == SOCKET_ERROR ? socket_failure() : S_OK;
    }

    HRESULT STDMETHODCALLTYPE BeginConnect(const SOCKADDR_STORAGE *target, IMFAsyncCallback *cb,
                                            IUnknown *state) override {
        const int size = mf_socket_address_size(target);
        if (!size) return E_INVALIDARG;
        LPFN_CONNECTEX connect_ex{};
        if (socket_.protocol == IPPROTO_TCP) {
            Lock lock(socket_.section);
            if (socket_.value == INVALID_SOCKET) return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
            GUID guid = WSAID_CONNECTEX;
            DWORD used{};
            if (WSAIoctl(socket_.value, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid),
                         &connect_ex, sizeof(connect_ex), &used, nullptr, nullptr) == SOCKET_ERROR)
                return socket_failure();
        }
        return start_mf_socket(this, socket_, MfSocketAction::connect, cb, state,
            [&](MfSocketRequest& request, SOCKET handle) {
                const auto *address = reinterpret_cast<const SOCKADDR *>(target);
                const bool success = connect_ex ? connect_ex(handle, address, size, nullptr, 0, nullptr,
                                                              &request.overlapped)
                                                : connect(handle, address, size) == 0;
                return success ? 0 : WSAGetLastError();
            });
    }
    HRESULT STDMETHODCALLTYPE EndConnect(IMFAsyncResult *result) override {
        return MfSocketRequest::finish(result, this, MfSocketAction::connect);
    }

    HRESULT STDMETHODCALLTYPE Join(const SOCKADDR_STORAGE *group, const SOCKADDR_STORAGE *local) override {
        if (!mf_socket_address_size(group) || (local && local->ss_family != group->ss_family)) return E_INVALIDARG;
        Lock lock(socket_.section);
        auto *item = static_cast<Membership *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Membership)));
        if (!item) return E_OUTOFMEMORY;
        item->group = *group;
        if (local) item->local = *local;
        const HRESULT status = multicast(item->group, item->local, true);
        if (FAILED(status)) HeapFree(GetProcessHeap(), 0, item);
        else {
            item->next = memberships_;
            memberships_ = item;
        }
        return status;
    }

    HRESULT STDMETHODCALLTYPE Leave(const SOCKADDR_STORAGE *group) override {
        if (!mf_socket_address_size(group)) return E_INVALIDARG;
        Lock lock(socket_.section);
        for (auto **entry = &memberships_; *entry; entry = &(*entry)->next) {
            auto *item = *entry;
            if (MFCompareSockaddrAddresses(reinterpret_cast<const SOCKADDR *>(&item->group),
                                           reinterpret_cast<const SOCKADDR *>(group)) != S_OK) continue;
            const HRESULT status = multicast(item->group, item->local, false);
            if (SUCCEEDED(status)) {
                *entry = item->next;
                HeapFree(GetProcessHeap(), 0, item);
            }
            return status;
        }
        SOCKADDR_STORAGE local{};
        return multicast(*group, local, false);
    }

    HRESULT STDMETHODCALLTYPE BeginMultipleSendTo(MfNetBuffer *buffers, ULONG count, const SOCKADDR_STORAGE *target,
                                                   IMFAsyncCallback *cb, IUnknown *state) override {
        return target ? send(buffers, count, target, cb, state) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE EndMultipleSendTo(IMFAsyncResult *result) override { return EndSend(result); }
    HRESULT STDMETHODCALLTYPE BeginReceiveFrom(BYTE *data, ULONG size, SOCKADDR_STORAGE *sender,
                                                IMFAsyncCallback *cb, IUnknown *state) override {
        return sender ? receive(data, size, sender, cb, state) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE EndReceiveFrom(IMFAsyncResult *result, ULONG *bytes) override {
        return bytes ? MfSocketRequest::finish(result, this, MfSocketAction::receive_from, bytes) : E_INVALIDARG;
    }
    SOCKET STDMETHODCALLTYPE GetSocket() override {
        Lock lock(socket_.section);
        return socket_.value;
    }
};

class MfSocketListenerImpl final : public MfSocketListener {
    Lifetime life_;
    MfSocketHandle socket_;
    LPFN_ACCEPTEX accept_{};
public:
    HRESULT initialize(int protocol, const SOCKADDR_STORAGE *local) {
        const HRESULT status = socket_.open(local->ss_family, SOCK_STREAM, protocol);
        if (FAILED(status)) return status;
        const HRESULT bound = socket_.bind_local(local, TRUE);
        if (FAILED(bound)) return bound;
        GUID guid = WSAID_ACCEPTEX;
        DWORD used{};
        return WSAIoctl(socket_.value, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid),
                        &accept_, sizeof(accept_), &used, nullptr, nullptr)
            == SOCKET_ERROR ? socket_failure() : S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }

    HRESULT STDMETHODCALLTYPE Listen(ULONG backlog) override {
        Lock lock(socket_.section);
        if (socket_.value == INVALID_SOCKET) return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        return listen(socket_.value, static_cast<int>(backlog)) == SOCKET_ERROR ? socket_failure() : S_OK;
    }
    HRESULT STDMETHODCALLTYPE BeginAccept(IMFAsyncCallback *cb, IUnknown *state) override {
        return start_mf_socket(this, socket_, MfSocketAction::accept, cb, state,
            [&](MfSocketRequest& request, SOCKET handle) {
                auto *accepted = make<MfSocketImpl>();
                if (!accepted) return static_cast<int>(WSAENOBUFS);
                const HRESULT status = accepted->prepare_accept(socket_);
                if (FAILED(status)) {
                    accepted->Release();
                    return static_cast<int>(HRESULT_CODE(status));
                }
                request.accepted.reset(accepted);
                request.accepted_handle = accepted->GetSocket();
                accepted->Release();
                const DWORD size = request.accept_address_size;
                return accept_(handle, request.accepted_handle, request.accept_addresses, 0, size, size,
                               &request.transferred, &request.overlapped) ? 0 : WSAGetLastError();
            });
    }
    HRESULT STDMETHODCALLTYPE EndAccept(IMFAsyncResult *result, MfSocket **out) override {
        if (!out) return E_INVALIDARG;
        return MfSocketRequest::finish(result, this, MfSocketAction::accept, nullptr, out);
    }
    HRESULT STDMETHODCALLTYPE Close() override { return socket_.close(); }
    HRESULT STDMETHODCALLTYPE GetOptions(ULONG option, BYTE *out, ULONG *size) override {
        if (!out || !size) return E_INVALIDARG;
        if (option != 0) {
            *size = 0;
            return socket_not_supported;
        }
        const ULONG requested = *size;
        *size = sizeof(SOCKADDR_STORAGE);
        if (requested < *size) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        Lock lock(socket_.section);
        if (socket_.value == INVALID_SOCKET) return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        return socket_.endpoint(false, out);
    }
};
}

extern "C" HRESULT WINAPI MFCreateSocket(int protocol, const SOCKADDR_STORAGE *local, DWORD options, MfSocket **out) {
    if (!out || !mf_socket_address_size(local)) return E_INVALIDARG;
    const HRESULT platform = QueryNetworkPlatform();
    if (FAILED(platform)) return platform;
    auto *socket = make<MfSocketImpl>();
    if (!socket) return E_OUTOFMEMORY;
    const HRESULT status = socket->initialize(protocol, *local, options);
    if (SUCCEEDED(status)) *out = socket;
    else socket->Release();
    return status;
}

extern "C" HRESULT WINAPI MFCreateSocketListener(int protocol, const SOCKADDR_STORAGE *local, MfSocketListener **out) {
    if (!out || !mf_socket_address_size(local)) return E_INVALIDARG;
    const HRESULT platform = QueryNetworkPlatform();
    if (FAILED(platform)) return platform;
    auto *listener = make<MfSocketListenerImpl>();
    if (!listener) return E_OUTOFMEMORY;
    const HRESULT status = listener->initialize(protocol, local);
    if (SUCCEEDED(status)) *out = listener;
    else listener->Release();
    return status;
}

namespace {
struct MfUdpPortRange {
    DWORD first, last;
};

struct MfUdpPortReservations {
    struct Methods {
        BOOL (STDMETHODCALLTYPE *is_active)(MfUdpPortReservations *);
        HRESULT (STDMETHODCALLTYPE *reserve)(MfUdpPortReservations *, const SOCKADDR_STORAGE *,
                                             DWORD, DWORD, const void *, void **);
        HRESULT (STDMETHODCALLTYPE *free)(MfUdpPortReservations *, void *);
    };
    const Methods *methods;
};

USHORT& mf_socket_port(SOCKADDR_STORAGE& address) {
    return address.ss_family == AF_INET
        ? reinterpret_cast<SOCKADDR_IN&>(address).sin_port
        : reinterpret_cast<SOCKADDR_IN6&>(address).sin6_port;
}

struct UdpSocketAttempt {
    MfSocket *sockets[2]{};
    MfUdpPortReservations *reservations;
    const SOCKADDR_STORAGE *reservation_data;
    void **leases;
    DWORD count;

    ~UdpSocketAttempt() { reset(); }

    void reset() {
        for (DWORD i = 0; i < count; ++i) {
            if (reservations && leases[i]) {
                reservations->methods->free(reservations, leases[i]);
                leases[i] = nullptr;
            }
            if (sockets[i]) {
                sockets[i]->Release();
                sockets[i] = nullptr;
            }
        }
    }

    HRESULT reserve(DWORD slot, const SOCKADDR_STORAGE& address) const {
        if (reservations &&
            FAILED(reservations->methods->reserve(reservations, &address, 0, 0, reservation_data + slot, leases + slot)))
            return socket_reservation_failed;
        return S_OK;
    }

    void transfer(MfSocket **out) {
        for (DWORD i = 0; i < count; ++i) {
            out[i] = sockets[i];
            sockets[i] = nullptr;
        }
        reservations = nullptr;
    }
};
}

extern "C" HRESULT WINAPI MFCreateUdpSockets(const MfUdpPortRange *ranges, DWORD range_count, SOCKADDR_STORAGE *local,
                                              const DWORD *options, MfSocket **out, DWORD count,
                                              MfUdpPortReservations *reservations,
                                              const SOCKADDR_STORAGE *reservation_data, void **leases) {
    const HRESULT platform = QueryNetworkPlatform();
    if (FAILED(platform)) return platform;
    if (count < 1 || count > 2 || !mf_socket_address_size(local) || !options || !out ||
        (range_count && !ranges) || (reservations && (!reservation_data || !leases)))
        return E_INVALIDARG;
    if (reservations && !reservations->methods->is_active(reservations)) reservations = nullptr;
    UdpSocketAttempt attempt{{}, reservations, reservation_data, leases, count};
    attempt.reset();

    constexpr HRESULT unavailable = MF_E_NETWORK_RESOURCE_FAILURE;
    constexpr HRESULT occupied = HRESULT_FROM_WIN32(WSAEADDRINUSE);
    MfUdpPortRange automatic{};
    SOCKADDR_STORAGE bound{};
    if (!range_count) {
        mf_socket_port(*local) = 0;
        HRESULT status = MFCreateSocket(IPPROTO_UDP, local, options[0], &attempt.sockets[0]);
        if (FAILED(status)) return status;
        ULONG bytes = sizeof(bound);
        status = attempt.sockets[0]->GetOptions(0x65, reinterpret_cast<BYTE *>(&bound), &bytes);
        if (FAILED(status)) return status;
        const DWORD port = ntohs(mf_socket_port(bound));
        if (count == 1) {
            status = attempt.reserve(0, bound);
            if (SUCCEEDED(status)) attempt.transfer(out);
            return status;
        }
        if (port & 1) attempt.reset();
        automatic = {(port + 1) & ~DWORD{1}, 65535};
        ranges = &automatic;
        range_count = 1;
    }

    for (DWORD i = 0; i < range_count; ++i) {
        const DWORD last = (std::min)(ranges[i].last, DWORD{65535});
        for (DWORD port = ranges[i].first; port < last; port += 2) {
            HRESULT status = S_OK;
            for (DWORD slot = 0; slot < count && SUCCEEDED(status); ++slot) {
                if (attempt.sockets[slot]) continue;
                mf_socket_port(*local) = htons(static_cast<USHORT>(port + slot));
                status = attempt.reserve(slot, *local);
                if (SUCCEEDED(status))
                    status = MFCreateSocket(IPPROTO_UDP, local, options[slot] & (slot ? ~DWORD{8} : ~DWORD{0}),
                                            &attempt.sockets[slot]);
            }
            if (SUCCEEDED(status) && reservations && !leases[0]) {
                ULONG bytes = sizeof(bound);
                status = attempt.sockets[0]->GetOptions(0x65, reinterpret_cast<BYTE *>(&bound), &bytes);
                if (SUCCEEDED(status)) status = attempt.reserve(0, bound);
            }
            if (SUCCEEDED(status)) {
                attempt.transfer(out);
                return S_OK;
            }
            if (status != occupied) return status == socket_reservation_failed ? status : unavailable;
            attempt.reset();
        }
    }
    return unavailable;
}
