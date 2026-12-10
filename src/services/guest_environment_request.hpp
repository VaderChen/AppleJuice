#pragma once
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>
#include "x64arm/unicode.hpp"
#include "x64arm/windows_default_environment.hpp"

namespace x64arm::detail {
// 啟動端指定的客體環境變數（X64ARM_GUEST_ENVIRONMENT，每行一筆 NAME=VALUE，值為 UTF-8；同名以後面的行為準）：
// 加入程序的初始環境，用途等同在 Windows 上以指定環境啟動程式（Steam 啟動選項、批次檔的 set）。
// 個別程式相容性（cli/program_compatibility.hpp 的 guest_environment）也經此傳入，其子程序沿用。
// replace=true：由宿主直接啟動的程序，指定值取代預設值，空值代表移除該變數。
// replace=false：由客體父程序建立的子程序，父程序交付的環境優先，只補上其中沒有的變數（空值不作用）。
// 回傳是否有變動；格式不合的行（沒有等號、名稱為空、過長或非 UTF-8）略過。
inline bool add_requested_guest_environment(GuestEnvironment& environment,bool replace){
    const auto* request=std::getenv("X64ARM_GUEST_ENVIRONMENT");
    if(!request || !*request)return false;
    GuestEnvironment requested;
    for(std::string_view rest(request);!rest.empty();){
        const auto end=rest.find('\n');
        auto line=rest.substr(0,end);
        rest=end==rest.npos?std::string_view{}:rest.substr(end+1);
        if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
        const auto equals=line.find('=');
        if(equals==line.npos || !equals || line.size()>32766)continue;
        try{
            auto name=utf8_to_utf16(line.substr(0,equals));
            auto key=name;
            for(auto& c:key)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
            requested[std::move(key)]={std::move(name),utf8_to_utf16(line.substr(equals+1))};
        }catch(const std::exception&){}
    }
    bool changed=false;
    for(auto& [key,value]:requested){
        if(value.second.empty()){
            if(replace)changed=environment.erase(key)!=0 || changed;
        }else if(replace || !environment.contains(key)){
            environment[key]=std::move(value);
            changed=true;
        }
    }
    return changed;
}
}
