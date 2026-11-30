// Windows Installer 摘要欄位與 OLE 屬性集之間的轉換。未修改的區段與額外屬性保留原始位元組。
#pragma once
#include <set>
#include <bit>
#include "property_set_dictionary.hpp"
#include "x64arm/msi_database.hpp"

namespace x64arm::msi::summary {
inline constexpr char16_t stream_name[]=u"\x0005SummaryInformation";
inline constexpr property_set::Guid format{0xe0,0x85,0x9f,0xf2,0xf9,0x4f,0x68,0x10,0xab,0x91,0x08,0,0x2b,0x27,0xb3,0xd9};
using Value=std::variant<std::monostate,std::int32_t,std::u16string,std::uint64_t>;
inline unsigned type(unsigned id){
    if(id==1)return 2;
    if((id>=2 && id<=9) || id==18)return 30;
    if(id>=10 && id<=13)return 64;
    if((id>=14 && id<=16) || id==19)return 3;
    return 0;
}
inline property_set::Stream load(const compound::Document& storage){
    const auto node=storage.find(0,stream_name);
    if(!node){
        property_set::Stream stream;stream.sections.push_back({format,{}});return stream;
    }
    const auto& item=storage.nodes.at(*node);
    if(item.kind!=compound::Kind::Stream)throw Error{1627,"摘要串流節點類型無效"};
    auto stream=property_set::decode(item.data);
    if(std::none_of(stream.sections.begin(),stream.sections.end(),[](const auto& section){return section.format==format;}))
        throw Error{1627,"找不到摘要屬性集"};
    return stream;
}
inline Value get(const property_set::Section& section,unsigned id,unsigned fallback){
    const auto it=section.properties.find(id);
    if(it==section.properties.end())return {};
    const auto& bytes=it->second;
    const auto vt=property_set::read(bytes,0);
    if(!vt)return {};
    if(!type(id) || vt!=type(id))throw Error{1627,"摘要屬性型別不符"};
    if(vt==2)return static_cast<std::int32_t>(static_cast<std::int16_t>(property_set::read(bytes,4,2)));
    if(vt==3)return static_cast<std::int32_t>(property_set::read(bytes,4));
    if(vt==64)return (std::uint64_t{property_set::read(bytes,8)}<<32)|property_set::read(bytes,4);
    const auto size=property_set::read(bytes,4);
    if(!size || size>bytes.size()-8 || bytes[8+size-1])throw property_set::Invalid{};
    unsigned page=property_set::dictionary_page(section);
    auto text=windows_nls_decode({reinterpret_cast<const char*>(bytes.data()+8),size-1},page?page:fallback,true);
    if(!text)throw Error{1627,"摘要文字編碼無效"};
    return *text;
}
inline property_set::Bytes encode(unsigned id,const Value& value,unsigned page){
    const auto vt=type(id);property_set::Bytes data;
    const auto put=[&](std::uint64_t number,unsigned width){for(unsigned i=0;i<width;++i)data.push_back(static_cast<std::uint8_t>(number>>(i*8)));};
    put(vt,4);
    if(vt==2 || vt==3)put(static_cast<unsigned>(std::get<std::int32_t>(value)),vt==2?2:4);
    else if(vt==64)put(std::get<std::uint64_t>(value),8);
    else{
        const auto text=windows_crt_encode(std::get<std::u16string>(value),page);
        if(!text || text->size()>=UINT32_MAX)throw Error{1627,"無法以摘要字碼頁表示文字"};
        put(text->size()+1,4);data.insert(data.end(),text->begin(),text->end());data.push_back(0);
    }
    data.resize((data.size()+3)&~std::size_t{3});return data;
}
struct Editor{
    std::map<unsigned,Value> values,edits;
    std::set<unsigned> updated;
    unsigned limit{};
    bool operator==(const Editor&)const=default;
    static Editor read(const compound::Document& storage,unsigned updates,unsigned fallback){
        Editor editor;editor.limit=updates;auto stream=load(storage);
        const auto& section=*std::find_if(stream.sections.begin(),stream.sections.end(),[](const auto& s){return s.format==format;});
        for(const auto& [id,raw]:section.properties)if(type(id)){
            auto value=get(section,id,fallback);
            if(value.index())editor.values.emplace(id,std::move(value));
        }
        return editor;
    }
    void set(unsigned id,Value value){
        if(!type(id))throw Error{87,"不支援此摘要欄位"};
        if(!updated.contains(id) && updated.size()>=limit)throw Error{1627,"已達可修改的摘要欄位數"};
        auto [slot,fresh]=values.try_emplace(id);
        try{
            const auto [mark,new_mark]=updated.insert(id);
            try{edits.insert_or_assign(id,value);}
            catch(...){if(new_mark)updated.erase(mark);throw;}
        }catch(...){if(fresh)values.erase(slot);throw;}
        slot->second=std::move(value);
    }
    void publish(compound::Document& storage,unsigned fallback) const{
        auto stream=load(storage);
        auto& section=*std::find_if(stream.sections.begin(),stream.sections.end(),[](const auto& s){return s.format==format;});
        auto changes=edits;
        if(changes.contains(1)){
            // 先以原字碼頁讀出其他 handle 已發布的字串，再用新字碼頁寫回。
            for(const auto& [id,raw]:section.properties){
                if(type(id)!=30 || changes.contains(id))continue;
                auto value=get(section,id,fallback);
                if(value.index())changes.emplace(id,std::move(value));
            }
            const auto dictionary=property_set::decode_names(section);
            section.properties[1]=encode(1,changes.at(1),fallback);
            if(section.properties.contains(0)){
                const auto page=property_set::dictionary_page(section);
                auto raw=property_set::encode_names(dictionary,page?page:fallback,stream.version);
                if(!raw)throw Error{1627,"摘要字典無法以指定字碼頁表示"};
                section.properties[0]=std::move(*raw);
            }
        }
        const auto page=property_set::dictionary_page(section);
        for(const auto& [id,value]:changes)section.properties[id]=encode(id,value,page?page:fallback);
        auto bytes=property_set::encode(stream);
        auto node=storage.find(0,stream_name);
        if(!node)node=storage.add(0,stream_name,compound::Kind::Stream);
        storage.nodes.at(*node).data=std::move(bytes);
    }
};
// 兩份安裝資料庫提供轉換檔的原始與結果識別。使用資料表欄位名稱，避免依賴欄位順序。
inline Editor transform(const Database& updated,const Database& base,unsigned errors,unsigned validation,unsigned fallback){
    const auto property=[](const Database& db,std::u16string_view key){
        const auto table=db.tables.find(u"Property");
        if(table==db.tables.end())return std::u16string{};
        const auto& t=table->second;
        const auto col=[&](std::u16string_view name){return std::find_if(t.columns.begin(),t.columns.end(),[&](const auto& c){return c.name==name;});};
        const auto k=col(u"Property"), v=col(u"Value");
        if(k==t.columns.end() || v==t.columns.end())return std::u16string{};
        for(const auto& row:t.rows){
            const auto* name=std::get_if<std::u16string>(&row.fields.at(static_cast<std::size_t>(k-t.columns.begin())));
            if(name && *name==key)return cell_text(row.fields.at(static_cast<std::size_t>(v-t.columns.begin())));
        }
        return std::u16string{};
    };
    const auto product=[&](const Database& db){
        const auto code=property(db,u"ProductCode");
        const auto version=property(db,u"ProductVersion");
        if(code.empty() || version.empty())throw Error{1620,"轉換缺少產品識別或版本"};
        return code+version;
    };
    const auto upgrade=property(base,u"UpgradeCode");
    if((validation&0x800) && (upgrade.empty() || property(updated,u"UpgradeCode").empty()))
        throw Error{1620,"轉換驗證缺少 UpgradeCode"};
    auto old_info=Editor::read(base.storage,0,fallback);
    auto new_info=Editor::read(updated.storage,0,fallback);
    Editor result;result.limit=20;
    for(unsigned id:{1u,3u,4u,5u,6u,7u,18u}){
        const auto value=old_info.values.find(id);
        if(value!=old_info.values.end())result.set(id,value->second);
    }
    result.set(2,std::u16string(u"Transform"));
    if(const auto value=new_info.values.find(7);value!=new_info.values.end())result.set(8,value->second);
    result.set(9,product(base)+u";"+product(updated)+u";"+upgrade);
    const auto min_version=[](const Editor& info){
        const auto it=info.values.find(14);
        return it==info.values.end()?0:std::get<std::int32_t>(it->second);
    };
    result.set(14,std::max(min_version(old_info),min_version(new_info)));
    result.set(16,std::bit_cast<std::int32_t>((validation<<16)|(errors&0xffff)));
    return result;
}
}
