#pragma once
#include "x64arm/cpu_features.hpp"
#include "x64arm/windows_default_environment.hpp"
#include <cstdio>
#include <string>

namespace x64arm::detail {
// Windows 系統環境固定存在的處理器變數。內容與 GetSystemInfo、CPUID 及登錄檔的處理器鍵一致；count 是客體可見的邏輯處理器數。
inline void add_processor_environment(GuestEnvironment& values,bool x86,unsigned count){
    const auto put=[&](const char16_t* key,const std::string& text){values[key]={key,utf8_to_utf16(text)};};
    const auto signature=virtual_cpuid(1,0,count)[0];
    unsigned family=(signature>>8)&15U,model=(signature>>4)&15U;
    if(family==6 || family==15)model|=(signature>>12)&0xf0U;
    if(family==15)family+=(signature>>20)&255U;
    const auto vendor=virtual_cpuid(0,0,count);std::string vendor_text;
    for(const unsigned i:{1U,3U,2U})for(unsigned b=0;b<4;++b)vendor_text+=static_cast<char>(vendor[i]>>(8*b));
    char identifier[128],revision[8];
    std::snprintf(identifier,sizeof(identifier),"AMD64 Family %u Model %u Stepping %u, %s",family,model,signature&15U,vendor_text.c_str());
    std::snprintf(revision,sizeof(revision),"%02x%02x",model&255U,signature&15U);
    put(u"NUMBER_OF_PROCESSORS",std::to_string(count));put(u"PROCESSOR_IDENTIFIER",identifier);
    put(u"PROCESSOR_LEVEL",std::to_string(family));put(u"PROCESSOR_REVISION",revision);
    put(u"PROCESSOR_ARCHITECTURE",x86?"x86":"AMD64");
    if(x86)put(u"PROCESSOR_ARCHITEW6432","AMD64");else values.erase(u"PROCESSOR_ARCHITEW6432");
}
// 子程序沿用父程序交付的環境：架構變數依本程序的位元數改寫（與 WOW64 建立程序時相同）；處理器數只在大於本程序可見的數目時
// 下修（父程序看到的數目可能較多），父程序刻意調低的值照常沿用。環境中沒有的變數不補。回傳是否有改動。
inline bool adjust_inherited_processor_environment(GuestEnvironment& values,bool x86,unsigned count){
    bool changed=false;
    const auto set=[&](const char16_t* key,std::u16string text){
        const auto found=values.find(key);
        if(found!=values.end() && found->second.second!=text){found->second.second=std::move(text);changed=true;}
    };
    if(values.contains(u"PROCESSOR_ARCHITECTURE")){
        set(u"PROCESSOR_ARCHITECTURE",x86?u"x86":u"AMD64");
        if(x86 && !values.contains(u"PROCESSOR_ARCHITEW6432")){values[u"PROCESSOR_ARCHITEW6432"]={u"PROCESSOR_ARCHITEW6432",u"AMD64"};changed=true;}
        else if(!x86 && values.erase(u"PROCESSOR_ARCHITEW6432"))changed=true;
    }
    if(const auto found=values.find(u"NUMBER_OF_PROCESSORS");found!=values.end()){
        unsigned number=0;bool numeric=!found->second.second.empty() && found->second.second.size()<=4;
        for(const auto c:found->second.second){if(c<u'0' || c>u'9'){numeric=false;break;}number=number*10+static_cast<unsigned>(c-u'0');}
        if(numeric && number>count)set(u"NUMBER_OF_PROCESSORS",utf8_to_utf16(std::to_string(count)));
    }
    return changed;
}
}
