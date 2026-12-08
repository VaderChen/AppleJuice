extern "C" __declspec(dllimport) HRESULT WINAPI QueryNetworkPlatform();

namespace {
constexpr DWORD numeric_host_capacity = 128;
constexpr DWORD numeric_service_capacity = 20;
constexpr INT obsolete_ip_family = 22;

DWORD write_numeric_port(WCHAR *service, const SOCKADDR *address) {
    const auto *bytes = reinterpret_cast<const BYTE *>(address);
    UINT port = (static_cast<UINT>(bytes[2]) << 8) | bytes[3];
    WCHAR digits[5];
    DWORD length = 0;
    do {
        digits[length++] = static_cast<WCHAR>(L'0' + port % 10);
        port /= 10;
    } while (port);
    for (DWORD i = 0; i < length; ++i) service[i] = digits[length - i - 1];
    service[length] = 0;
    return length + 1;
}
}

extern "C" HRESULT WINAPI MFCompareSockaddrAddresses(const SOCKADDR *left, const SOCKADDR *right) {
    const HRESULT status = QueryNetworkPlatform();
    if (FAILED(status)) return status;
    if (!left || !right || left->sa_family != right->sa_family) return S_FALSE;

    // 原始位址為網路位元組順序。埠號、流量資訊與範圍識別碼不參與比較。
    if (left->sa_family == AF_INET) {
        const auto *a = reinterpret_cast<const SOCKADDR_IN *>(left);
        const auto *b = reinterpret_cast<const SOCKADDR_IN *>(right);
        return a->sin_addr.s_addr == b->sin_addr.s_addr ? S_OK : S_FALSE;
    }
    if (left->sa_family == AF_INET6) {
        const auto *a = reinterpret_cast<const SOCKADDR_IN6 *>(left);
        const auto *b = reinterpret_cast<const SOCKADDR_IN6 *>(right);
        for (unsigned i = 0; i < sizeof(IN6_ADDR); ++i)
            if (a->sin6_addr.u.Byte[i] != b->sin6_addr.u.Byte[i]) return S_FALSE;
        return S_OK;
    }
    return S_FALSE;
}

extern "C" HRESULT WINAPI MFSetSockaddrAny(INT family, SOCKADDR_STORAGE *out) {
    const HRESULT status = QueryNetworkPlatform();
    if (FAILED(status)) return status;
    if (!out || family == AF_UNSPEC) return E_INVALIDARG;

    if (family == AF_INET) {
        auto *address = reinterpret_cast<SOCKADDR_IN *>(out);
        address->sin_family = AF_INET;
        address->sin_port = 0;
        address->sin_addr.s_addr = 0;
        return S_OK;
    }
    if (family == AF_INET6) {
        SOCKADDR_IN6 address{};
        address.sin6_family = AF_INET6;
        memcpy(out, &address, sizeof(address));
        return S_OK;
    }
    return HRESULT_FROM_WIN32(WSAEAFNOSUPPORT);
}

extern "C" HRESULT WINAPI MFGetNumericNameFromSockaddr(const SOCKADDR *address, WCHAR *host, DWORD *host_size,
                                                        WCHAR *service, DWORD *service_size) {
    const HRESULT status = QueryNetworkPlatform();
    if (FAILED(status)) return status;
    if (!address || !host_size || (service && !service_size)) return E_INVALIDARG;

    if (!host) {
        *host_size = numeric_host_capacity;
        if (!service && service_size) *service_size = numeric_service_capacity;
        return S_OK;
    }
    if (*host_size < numeric_host_capacity) {
        *host_size = numeric_host_capacity;
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    if (service_size && *service_size < numeric_service_capacity) {
        *service_size = numeric_service_capacity;
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }

    if (address->sa_family == AF_INET) {
        const auto *ipv4 = reinterpret_cast<const SOCKADDR_IN *>(address);
        const WCHAR *end = RtlIpv4AddressToStringW(&ipv4->sin_addr, host);
        *host_size = static_cast<DWORD>(end - host + 1);
        if (service) *service_size = write_numeric_port(service, address);
        return S_OK;
    }
    if (address->sa_family == obsolete_ip_family) return E_INVALIDARG;
    if (address->sa_family == AF_INET6) {
        const auto *ipv6 = reinterpret_cast<const SOCKADDR_IN6 *>(address);
        ULONG length = numeric_host_capacity;
        if (RtlIpv6AddressToStringExW(&ipv6->sin6_addr, ipv6->sin6_scope_id, 0, host, &length) == 0) {
            if (service) write_numeric_port(service, address);
            return S_OK;
        }
    }

    *host = 0;
    if (service) *service = 0;
    return HRESULT_FROM_WIN32(WSAEAFNOSUPPORT);
}

extern "C" HRESULT WINAPI MFGetSockaddrFromNumericName(INT family, const WCHAR *name, SOCKADDR_STORAGE *out) {
    const HRESULT status = QueryNetworkPlatform();
    if (FAILED(status)) return status;
    if (!name || !out || family == obsolete_ip_family) return E_INVALIDARG;
    if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)
        return HRESULT_FROM_WIN32(WSAEAFNOSUPPORT);

    // 與 Rtl 的客體字串讀取上限一致，並在解析前去除 MF 的括號包裝。
    WCHAR unwrapped[256];
    const int length = lstrlenW(name);
    if (name[0] == L'[' && length > 2) {
        const auto inner_length = static_cast<unsigned>(length - 2);
        if (inner_length >= _countof(unwrapped)) return HRESULT_FROM_WIN32(WSAHOST_NOT_FOUND);
        memcpy(unwrapped, name + 1, inner_length * sizeof(WCHAR));
        unwrapped[inner_length] = 0;
        name = unwrapped;
    } else if (length >= static_cast<int>(_countof(unwrapped))) {
        return HRESULT_FROM_WIN32(WSAHOST_NOT_FOUND);
    }

    if (family != AF_INET6) {
        SOCKADDR_IN address{};
        WCHAR *end = nullptr;
        if (RtlIpv4StringToAddressW(name, FALSE, &end, &address.sin_addr) == 0 && !*end) {
            address.sin_family = AF_INET;
            memcpy(out, &address, sizeof(address));
            return S_OK;
        }
    }
    if (family != AF_INET && name[0] != L'[') {
        SOCKADDR_IN6 address{};
        if (RtlIpv6StringToAddressExW(name, &address.sin6_addr, &address.sin6_scope_id, &address.sin6_port) == 0) {
            address.sin6_family = AF_INET6;
            memcpy(out, &address, sizeof(address));
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(WSAHOST_NOT_FOUND);
}

extern "C" HRESULT WINAPI MFGetAdaptersAddresses(ULONG family, IP_ADAPTER_ADDRESSES **out) {
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    const HANDLE heap = GetProcessHeap();
    ULONG size = 0;
    ULONG capacity = 0;
    IP_ADAPTER_ADDRESSES *addresses = nullptr;
    for (;;) {
        const ULONG error = GetAdaptersAddresses(family, flags, nullptr, addresses, &size);
        if (error == NO_ERROR) {
            *out = addresses;
            return S_OK;
        }
        if (addresses) HeapFree(heap, 0, addresses);
        if ((error != ERROR_BUFFER_OVERFLOW && error != ERROR_INSUFFICIENT_BUFFER) || size <= capacity)
            return HRESULT_FROM_WIN32(error);
        capacity = size;
        addresses = static_cast<IP_ADAPTER_ADDRESSES *>(HeapAlloc(heap, 0, capacity));
        if (!addresses) return E_OUTOFMEMORY;
    }
}

extern "C" HRESULT WINAPI MFFreeAdaptersAddresses(IP_ADAPTER_ADDRESSES *addresses) {
    if (addresses) HeapFree(GetProcessHeap(), 0, addresses);
    return S_OK;
}
