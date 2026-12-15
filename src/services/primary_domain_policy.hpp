#pragma once
// 主要網域／工作群組：與 LSA 的 PolicyPrimaryDomainInformation（LsaQueryInformationPolicy／LsaSetInformationPolicy 類別 3，windows_lsa.inc）
// 共用沙箱登錄 HKLM\SECURITY\Policy 的 polprdmn（REG_SZ 名稱）與 polprdms（REG_BINARY 網域 SID；工作群組沒有 SID）。
// DNS 網域原則（類別 12）為 poldnddn、poldndmn、poldntrn、poldndmg、poldndms。沒有寫過時為工作群組 WORKGROUP。
// NetGetJoinInformation、DsRoleGetPrimaryDomainInformation、NetWkstaGetInfo 讀取；NetJoinDomain（工作群組）與 NetUnjoinDomain 寫入。
// HKLM\SECURITY 只有 SYSTEM 可經登錄 API 存取，所以這裡與 LSA 相同直接以登錄交易讀寫；呼叫端先核對系統管理員權限。
#include "x64arm/registry_store.hpp"
#include <string>
#include <utility>
#include <vector>

namespace x64arm::primary_domain {
struct Info {
    std::u16string name{u"WORKGROUP"};
    std::vector<std::uint8_t> sid; // 空白表示工作群組（未加入網域）
    std::u16string dns_domain,dns_forest;std::vector<std::uint8_t> guid; // DNS 網域原則（poldndmn、poldntrn、poldndmg）
    bool member() const {return !sid.empty();}
};
inline std::u16string policy_root(){return std::u16string(1,u'\2')+u"\\security\\policy";}
// 讀取目前狀態到 info；回傳登錄交易的 Win32 錯誤（失敗時 info 維持預設的工作群組 WORKGROUP）。
inline std::uint32_t read(RegistryState& registry,const std::filesystem::path& file,RegistryStoreCache* cache,Info& info){
    info=Info{};
    RegistryTransaction transaction(registry,file,cache,true);if(transaction.error)return transaction.error;
    const auto key=registry.keys.find(policy_root());if(key==registry.keys.end())return 0;
    // 與 windows_lsa.inc 的 text_value／binary_value 相同：型別不符時視為未設定。
    const auto text=[&](const char16_t* value_name,std::u16string& out){
        const auto value=key->second.find(value_name);if(value==key->second.end() || value->second.type!=1)return;
        out.clear();
        for(std::size_t i=0;i+1<value->second.bytes.size();i+=2){const auto c=static_cast<char16_t>(value->second.bytes[i]|(static_cast<unsigned>(value->second.bytes[i+1])<<8));if(!c)break;out.push_back(c);}};
    const auto binary=[&](const char16_t* value_name,std::vector<std::uint8_t>& out){
        if(const auto value=key->second.find(value_name);value!=key->second.end() && value->second.type==3)out=value->second.bytes;};
    text(u"polprdmn",info.name);binary(u"polprdms",info.sid);
    text(u"poldndmn",info.dns_domain);text(u"poldntrn",info.dns_forest);binary(u"poldndmg",info.guid);
    return 0;
}
// 改為工作群組 name：寫入 polprdmn 與 poldnddn（LSA 類別 3 與 12 的 Name 一致）、刪除 polprdms 與其餘 DNS 網域原則。
// 成功回傳 0，否則為 Win32 錯誤碼（狀態已還原）。呼叫端負責發出 PolicyNotifyDnsDomainInformation 通知。
inline std::uint32_t set_workgroup(RegistryState& registry,const std::filesystem::path& file,RegistryStoreCache* cache,const std::u16string& name){
    RegistryTransaction transaction(registry,file,cache,false);if(transaction.error)return transaction.error;
    const auto before=registry;
    try{
        for(const auto& parent:{std::u16string(1,u'\2')+u"\\security",policy_root()})registry.keys.try_emplace(parent);
        auto& values=registry.keys[policy_root()];
        const auto drop=[&](const char16_t* value_name){if(const auto old=values.find(value_name);old!=values.end()){registry.bytes-=old->second.bytes.size();--registry.values;values.erase(old);}};
        for(const auto* value_name:{u"polprdmn",u"polprdms",u"poldnddn",u"poldndmn",u"poldntrn",u"poldndmg",u"poldndms"})drop(value_name);
        std::vector<std::uint8_t> bytes;for(const auto c:name){bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(static_cast<std::uint8_t>(c>>8));}bytes.push_back(0);bytes.push_back(0);
        registry.bytes+=bytes.size()*2;registry.values+=2;
        values.insert_or_assign(u"polprdmn",RegistryValue{1,bytes,u"PolPrDmN"});
        values.insert_or_assign(u"poldnddn",RegistryValue{1,std::move(bytes),u"PolDnDDN"});
        if(const auto error=transaction.commit();error){registry=before;return error;}
    }catch(...){registry=before;throw;}
    return 0;
}
}
