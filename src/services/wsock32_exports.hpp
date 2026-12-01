#pragma once
#include "builtin_forwarder_table.hpp"
#include <array>

namespace x64arm::detail::wsock32_exports {
enum class Provider {Local,Winsock2,Mswsock};
using enum Provider;
struct Export {unsigned ordinal;std::string_view name;Provider provider=Local;};

// Winsock 1 的固定序號、名稱與 PE 轉送目標。載入器只發布已有實作的項目。
inline constexpr Export entries[]{
    {1,"accept",Winsock2},{2,"bind",Winsock2},{3,"closesocket",Winsock2},{4,"connect",Winsock2},
    {5,"getpeername",Winsock2},{6,"getsockname",Winsock2},{7,"getsockopt"},{8,"htonl",Winsock2},
    {9,"htons",Winsock2},{10,"inet_addr",Winsock2},{11,"inet_ntoa",Winsock2},{12,"ioctlsocket",Winsock2},
    {13,"listen",Winsock2},{14,"ntohl",Winsock2},{15,"ntohs",Winsock2},{16,"recv",Winsock2},
    {17,"recvfrom",Winsock2},{18,"select",Winsock2},{19,"send",Winsock2},{20,"sendto",Winsock2},
    {21,"setsockopt"},{22,"shutdown",Winsock2},{23,"socket",Winsock2},
    {51,"gethostbyaddr",Winsock2},{52,"gethostbyname",Winsock2},{53,"getprotobyname",Winsock2},
    {54,"getprotobynumber",Winsock2},{55,"getservbyname",Winsock2},{56,"getservbyport",Winsock2},
    {57,"gethostname",Winsock2},
    {101,"WSAAsyncSelect",Winsock2},{102,"WSAAsyncGetHostByAddr",Winsock2},
    {103,"WSAAsyncGetHostByName",Winsock2},{104,"WSAAsyncGetProtoByNumber",Winsock2},
    {105,"WSAAsyncGetProtoByName",Winsock2},{106,"WSAAsyncGetServByPort",Winsock2},
    {107,"WSAAsyncGetServByName",Winsock2},{108,"WSACancelAsyncRequest",Winsock2},
    {109,"WSASetBlockingHook",Winsock2},{110,"WSAUnhookBlockingHook",Winsock2},
    {111,"WSAGetLastError",Winsock2},{112,"WSASetLastError",Winsock2},{113,"WSACancelBlockingCall",Winsock2},
    {114,"WSAIsBlocking",Winsock2},{115,"WSAStartup",Winsock2},{116,"WSACleanup",Winsock2},
    {151,"__WSAFDIsSet",Winsock2},{500,"WEP",Winsock2},{1001,"WsControl"},
    {1100,"inet_network"},{1101,"getnetbyname"},{1107,"WSARecvEx"},{1108,"s_perror"},
    {1109,"GetAddressByNameA"},{1110,"GetAddressByNameW"},{1111,"EnumProtocolsA"},{1112,"EnumProtocolsW"},
    {1113,"GetTypeByNameA",Mswsock},{1114,"GetTypeByNameW",Mswsock},{1117,"SetServiceA"},{1118,"SetServiceW"},
    {1119,"GetServiceA"},{1120,"GetServiceW"},{1140,"TransmitFile",Mswsock},
    {1141,"AcceptEx",Mswsock},{1142,"GetAcceptExSockaddrs",Mswsock}
};
inline constexpr auto ordinals=[]{
    std::array<std::string_view,entries[std::size(entries)-1].ordinal+1> result{};
    for(const auto& entry:entries)result.at(entry.ordinal)=entry.name;
    return result;
}();
template<Provider target> constexpr auto forwarded_names(){
    std::array<ForwardedExportName,std::ranges::count(entries,target,&Export::provider)> result{};
    auto out=result.begin();
    for(const auto& entry:entries)if(entry.provider==target)*out++={entry.name,3};
    std::ranges::sort(result,{},&ForwardedExportName::name);
    return result;
}
inline constexpr auto winsock2_names=forwarded_names<Winsock2>();
inline constexpr auto mswsock_names=forwarded_names<Mswsock>();
inline constexpr ForwardedExports forwarders[]{
    {"wsock32.dll","ws2_32.dll",winsock2_names},{"wsock32.dll","mswsock.dll",mswsock_names}
};
}
