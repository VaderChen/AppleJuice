#pragma once
// 代理略過清單（WinHTTP／WinINet 的 ProxyBypass／ProxyOverride）：以分號、逗號或空白分隔的樣式，
// "*"／"?" 萬用字元比對主機或「主機:埠」，"<local>" 代表不含句點的主機名稱。原生 HTTP 後端選擇代理與
// IsHostInProxyBypassList 共用同一套比對。
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::http_proxy_bypass {
inline std::vector<std::string> entries(std::string_view list){
    std::vector<std::string> result;for(std::size_t i=0;i<list.size();){const auto begin=list.find_first_not_of(";, \t",i);if(begin==list.npos)break;
        const auto end=list.find_first_of(";, \t",begin);result.emplace_back(list.substr(begin,end==list.npos?list.size()-begin:end-begin));if(end==list.npos)break;i=end+1;}return result;
}
inline bool wildcard(std::string_view pattern,std::string_view value){
    std::size_t p=0,v=0,star=pattern.npos,retry=0;
    while(v<value.size()){
        if(p<pattern.size() && (pattern[p]=='?' || pattern[p]==value[v])){++p;++v;}
        else if(p<pattern.size() && pattern[p]=='*'){star=p++;retry=v;}
        else if(star!=pattern.npos){p=star+1;v=++retry;}
        else return false;
    }
    while(p<pattern.size() && pattern[p]=='*')++p;return p==pattern.size();
}
// host 與 port 為小寫主機名稱與十進位埠字串。
inline bool matches(std::string_view list,std::string_view host,std::string_view port){
    const std::string with_port=std::string(host)+":"+std::string(port);
    for(auto pattern:entries(list)){
        for(auto& c:pattern)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
        if(pattern=="<local>" && host.find('.')==host.npos)return true;
        if(wildcard(pattern,host) || wildcard(pattern,with_port))return true;
    }
    return false;
}
}
