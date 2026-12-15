#pragma once
// 電腦、工作群組與網域名稱的格式規則：SetComputerName(Ex)、NetValidateName、NetJoinDomain、NetRenameMachineInDomain、NetSetPrimaryComputerName、
// NetAdd／RemoveAlternateComputerName 與 NetWkstaUserSetInfo 共用，同一個名稱在各入口得到相同的判定（寫入 NV Hostname／ComputerName 的入口都用 dns 與 netbios）。
#include <cstddef>
#include <string_view>

namespace x64arm::computer_name {
// NetBIOS 電腦名稱：1～15 字元，英數字與 !@#$%^&')(.-_{}~。
inline bool netbios(std::u16string_view name){
    if(name.empty() || name.size()>15)return false;
    for(const auto c:name)
        if(!((c>=u'0' && c<=u'9') || (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || std::u16string_view(u"!@#$%^&')(.-_{}~").find(c)!=std::u16string_view::npos))return false;
    return true;
}
// DNS 主機名稱（domain 為 false：單一標籤，最多 63 字元）或網域／完整名稱（domain 為 true：以點分隔，總長 255、各標籤 1～63）：英數字、'-'、'_'。
// 與 DnsValidateName 的 DNS_ERROR_NUMERIC_NAME 相同：主機標籤不可全為數字，完整名稱不可每個標籤都全為數字。
inline bool dns(std::u16string_view name,bool domain){
    if(name.empty() || name.size()>(domain?255U:63U))return false;
    std::size_t label=0;bool label_numeric=true,all_numeric=true;
    for(const auto c:name){
        if(c==u'.'){if(!domain || !label)return false;all_numeric=all_numeric && label_numeric;label=0;label_numeric=true;continue;}
        if(!((c>=u'0' && c<=u'9') || (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || c==u'-' || c==u'_') || ++label>63)return false;
        if(c<u'0' || c>u'9')label_numeric=false;
    }
    return label>0 && !(all_numeric && label_numeric);
}
// NetBIOS 工作群組／網域名稱：與 I_NetNameValidate 的 NAMETYPE_DOMAIN／NAMETYPE_WORKGROUP 相同：1～15 字元，不含控制字元與 "/\\[]:|<>+=;,?*，
// 不可只有點與空白，開頭與結尾不可為空白。
inline bool netbios_domain(std::u16string_view name){
    if(name.empty() || name.size()>15 || name.front()==u' ' || name.back()==u' ')return false;
    bool visible=false;
    for(const auto c:name){
        if(c<0x20 || std::u16string_view(u"\"/\\[]:|<>+=;,?*").find(c)!=std::u16string_view::npos)return false;
        if(c!=u' ' && c!=u'.')visible=true;
    }
    return visible;
}
}
