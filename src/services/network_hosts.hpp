#pragma once
#include <arpa/inet.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>

namespace x64arm::network_hosts {
// 正查和反查共用同一個 hosts 格式，保留同一列多個名稱的順序。
template<class Visitor>
bool visit(std::istream& input,int family,Visitor&& visitor){
    std::string line;
    while(std::getline(input,line)){
        if(const auto comment=line.find('#');comment!=std::string::npos)line.resize(comment);
        std::istringstream words(line);
        std::string text;
        std::array<std::uint8_t,16> bytes{};
        if(!(words>>text) || ::inet_pton(family,text.c_str(),bytes.data())!=1)continue;
        if(!visitor(std::span<const std::uint8_t>(bytes.data(),family==AF_INET?4u:16u),words))return false;
    }
    return input.eof() && !input.bad();
}
inline bool loopback(std::span<const std::uint8_t> address){
    return (address.size()==4 && address[0]==127) ||
           (address.size()==16 && address.back()==1 && std::all_of(address.begin(),address.end()-1,[](auto b){return !b;}));
}
inline std::optional<std::string> unique_name(std::istream& input,std::span<const std::uint8_t> address){
    std::optional<std::string> name;
    const auto complete=visit(input,address.size()==4?AF_INET:AF_INET6,[&](auto bytes,auto& words){
        if(!std::equal(bytes.begin(),bytes.end(),address.begin(),address.end()))return true;
        std::string canonical,alias;
        // 重複、別名、需做網域縮寫或字元轉換時，交回宿主保留完整語義。
        if(name || !(words>>canonical) || (words>>alias) || canonical.size()>63 ||
           canonical.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=std::string::npos)return false;
        name=std::move(canonical);
        return true;
    });
    return complete?name:std::nullopt;
}
inline std::optional<std::string> local_name(std::span<const std::uint8_t> address){
    if(!loopback(address))return {};
    // 只查詢小型本機對應表，不快取名稱。檔案不存在或太大時仍走原生解析。
    std::ifstream hosts("/etc/hosts",std::ios::ate);
    if(!hosts || hosts.tellg()>256*1024 || !hosts.seekg(0))return {};
    return unique_name(hosts,address);
}
}
