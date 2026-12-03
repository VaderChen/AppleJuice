#pragma once
#include "x64arm/windows_api_sets.hpp"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace x64arm::detail {
// PEB.ApiSetMap 的 v6 表使用相對位移。客體可直接在常駐程式碼中查同一組合約、雜湊與匯入者例外。
inline const std::vector<std::uint8_t>& api_set_namespace(){
    static const auto image=[]{
        constexpr std::uint32_t count=std::size(windows_api_set_contracts),factor=31;
        constexpr std::uint32_t entries=28,hashes=entries+count*24,values=hashes+count*8;
        const auto alternatives=std::count_if(std::begin(windows_api_set_contracts),std::end(windows_api_set_contracts),
            [](const auto& item){return !item.importer.empty();});
        std::vector<std::uint8_t> data(values+(count+alternatives)*20);
        const auto word=[&](std::uint32_t at,std::uint32_t value){
            for(unsigned i=0;i<4;++i)data[at+i]=static_cast<std::uint8_t>(value>>(8*i));
        };
        const auto text=[&](std::string_view ascii){
            const auto offset=static_cast<std::uint32_t>(data.size());
            for(const auto c:ascii){data.push_back(static_cast<std::uint8_t>(c));data.push_back(0);}
            return offset;
        };
        std::map<std::string_view,std::uint32_t> strings;
        const auto field=[&](std::uint32_t at,std::string_view value){
            if(!value.empty()){
                const auto [slot,inserted]=strings.try_emplace(value);
                if(inserted)slot->second=text(value);
                word(at,slot->second);
                word(at+4,static_cast<std::uint32_t>(2*value.size()));
            }
        };
        word(0,6);word(12,count);word(16,entries);word(20,hashes);word(24,factor);
        std::vector<std::pair<std::uint32_t,std::uint32_t>> index;
        index.reserve(count);
        std::uint32_t next=values;
        for(std::uint32_t i=0;i<count;++i){
            const auto& item=windows_api_set_contracts[i];
            const auto entry=entries+24*i;
            const auto full=std::string(item.key)+'-'+std::to_string(item.revision);
            word(entry,item.flags);word(entry+4,text(full));word(entry+8,static_cast<std::uint32_t>(2*full.size()));
            word(entry+12,static_cast<std::uint32_t>(2*item.key.size()));word(entry+16,next);
            word(entry+20,item.importer.empty()?1:2);
            field(next+12,windows_api_set_provider(item));next+=20;
            if(!item.importer.empty()){
                field(next+4,item.importer);field(next+12,windows_api_set_provider(item,item.importer));next+=20;
            }
            std::uint32_t hash=0;
            for(const auto c:item.key)hash=hash*factor+static_cast<std::uint8_t>(c);
            index.emplace_back(hash,i);
        }
        std::sort(index.begin(),index.end());
        for(std::uint32_t i=0;i<count;++i){word(hashes+8*i,index[i].first);word(hashes+8*i+4,index[i].second);}
        word(4,static_cast<std::uint32_t>(data.size()));
        return data;
    }();
    return image;
}
}
