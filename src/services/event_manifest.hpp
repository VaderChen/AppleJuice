#pragma once
// WEVT_TEMPLATE 資源（訊息編譯器產生的事件資訊清單二進位格式，"CRIM" 開頭）的唯讀剖析，wevtapi 的發行者／事件中繼資料與
// tdh 的事件資訊共用。內容：發行者的通道、層級、工作、作業碼、關鍵字、事件定義，以及事件範本的欄位（名稱、輸入／輸出型別、
// 個數與長度）。所有位移都相對於資源開頭並以資源大小檢查；格式錯誤擲出 std::invalid_argument。
// 版面（全部 little-endian）：
//   CRIM：簽章、大小、版本（2＋2）、發行者數；每個發行者 GUID（16）＋WEVT 位移。
//   WEVT：簽章、大小、發行者訊息識別碼、描述元數、附加表數；描述元（位移＋保留）各 8 位元組。
//   CHAN 項目 16：旗標、名稱位移、通道值（事件引用的值）、訊息識別碼。LEVL／OPCO 項目 12：值、訊息識別碼、名稱位移。
//   TASK 項目 28：值、訊息識別碼、事件 GUID、名稱位移。KEYW 項目 16：64 位元值、訊息識別碼、名稱位移。
//   EVNT（表頭多 4 位元組）項目 48：識別碼 2、版本、通道、層級、作業碼各 1、工作 2、關鍵字 8、訊息識別碼、範本位移、……
//   TEMP：簽章、大小、頂層欄位數、全部欄位數、欄位表位移、事件數、GUID；欄位表先列頂層欄位，結構成員接在後面。
//   欄位 20：旗標、輸入型別 1＋輸出型別 1（結構改為第一個成員的索引 2）、保留（結構為成員數 2）、對應表位移、個數 2、長度 2、名稱位移。
//   欄位旗標（與 TDH 的 PROPERTY_FLAGS 編碼不同）：1 結構、4 長度為欄位索引、8 固定個數、0x10 個數為欄位索引。
//   VMAP／BMAP（值／位元對應表）：簽章、大小、名稱位移、保留、項目數；項目 8：值、訊息識別碼。MAPS：簽章、大小、對應表數、各對應表位移。
//   名稱：大小（含本身 4 位元組）＋UTF-16LE 文字。
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm::event_manifest {
struct Item {
    std::u16string name;
    std::uint64_t value{};
    std::uint32_t message{0xffffffffU}, flags{};
    std::array<std::uint8_t,16> guid{};
};
// WEVT 欄位旗標。
inline constexpr std::uint32_t field_struct=1, field_length_reference=4, field_fixed_count=8, field_count_reference=0x10;
struct Field {
    std::u16string name;
    std::uint8_t in_type{}, out_type{};
    std::uint16_t count{}, length{};                // 參照旗標設定時為被參照欄位的索引
    std::uint32_t flags{};
    std::uint16_t struct_start{}, struct_members{}; // 結構：成員為 [struct_start, struct_start+struct_members)
    std::u16string map;                             // 對應表名稱（沒有時為空）
};
struct Map {
    std::u16string name;
    bool bitmap{};
    std::vector<std::pair<std::uint32_t,std::uint32_t>> entries; // （值, 訊息識別碼）
};
struct Event {
    std::uint16_t id{};
    std::uint8_t version{}, channel{}, level{}, opcode{};
    std::uint16_t task{};
    std::uint64_t keywords{};
    std::uint32_t message{0xffffffffU};
    bool has_template{};
    std::uint32_t top_fields{};                     // fields 的前 top_fields 個是頂層欄位
    std::vector<Field> fields;
};
struct Provider {
    std::array<std::uint8_t,16> guid{};
    std::uint32_t message{0xffffffffU};
    std::vector<Item> channels, levels, tasks, opcodes, keywords;
    std::vector<Event> events;
    std::vector<Map> maps;
};

inline std::vector<Provider> parse(std::span<const std::uint8_t> data){
    const auto fail=[]()->void{throw std::invalid_argument("WEVT_TEMPLATE 格式錯誤");};
    const auto need=[&](std::size_t at,std::size_t size){if(at>data.size() || data.size()-at<size)fail();};
    const auto u8=[&](std::size_t at){need(at,1);return data[at];};
    const auto u16=[&](std::size_t at){need(at,2);return static_cast<std::uint16_t>(data[at]|(data[at+1]<<8));};
    const auto u32=[&](std::size_t at){need(at,4);return std::uint32_t{data[at]}|(std::uint32_t{data[at+1]}<<8)|(std::uint32_t{data[at+2]}<<16)|(std::uint32_t{data[at+3]}<<24);};
    const auto u64=[&](std::size_t at){return std::uint64_t{u32(at)}|(std::uint64_t{u32(at+4)}<<32);};
    const auto signature=[&](std::size_t at,std::string_view expected){need(at,4);return std::equal(expected.begin(),expected.end(),data.begin()+static_cast<std::ptrdiff_t>(at));};
    const auto guid=[&](std::size_t at){need(at,16);std::array<std::uint8_t,16> value{};std::copy_n(data.begin()+static_cast<std::ptrdiff_t>(at),16,value.begin());return value;};
    const auto name=[&](std::uint32_t at)->std::u16string{
        if(!at)return {};const auto size=u32(at);if(size<4 || size%2)fail();need(at,size);
        std::u16string text;for(std::size_t i=at+4;i+1<std::size_t{at}+size;i+=2){const auto c=static_cast<char16_t>(u16(i));if(!c)break;text.push_back(c);}
        return text;
    };
    // 表格的項目數（位於 at）；項目從 start 開始、每個 entry 位元組，超過剩餘大小即為損毀。
    const auto count_of=[&](std::size_t at,std::size_t start,std::size_t entry){const auto count=u32(at);if(start>data.size() || count>(data.size()-start)/entry)fail();return count;};
    // 對應表：簽章為 VMAP／BMAP 且項目數符合大小時才採用，否則回空值（不視為整份資源損毀）。
    const auto map_at=[&](std::size_t at)->std::optional<Map>{
        if(!at || at>data.size() || data.size()-at<20)return std::nullopt;
        const bool value_map=signature(at,"VMAP"),bit_map=signature(at,"BMAP");if(!value_map && !bit_map)return std::nullopt;
        const auto count=u32(at+16);if(count>(data.size()-at-20)/8)return std::nullopt;
        Map map;map.bitmap=bit_map;map.name=name(u32(at+8));
        for(std::uint32_t i=0;i<count;++i)map.entries.emplace_back(u32(at+20+std::size_t{i}*8),u32(at+24+std::size_t{i}*8));
        return map;
    };
    if(!signature(0,"CRIM"))fail();
    const auto providers=count_of(12,16,20);need(0,16);
    std::vector<Provider> result;
    for(std::uint32_t p=0;p<providers;++p){
        const auto entry=16+std::size_t{p}*20;Provider provider;provider.guid=guid(entry);
        const auto base=u32(entry+16);if(!signature(base,"WEVT"))fail();
        provider.message=u32(std::size_t{base}+8);
        const auto descriptors=count_of(std::size_t{base}+12,std::size_t{base}+20,8);
        const auto add_map=[&](Map map){for(const auto& known:provider.maps)if(known.name==map.name)return;provider.maps.push_back(std::move(map));};
        for(std::uint32_t d=0;d<descriptors;++d){
            const auto at=u32(std::size_t{base}+20+std::size_t{d}*8);
            const auto items=[&](std::size_t size,auto&& read){const auto count=count_of(std::size_t{at}+8,std::size_t{at}+12,size);for(std::uint32_t i=0;i<count;++i)read(std::size_t{at}+12+std::size_t{i}*size);};
            if(signature(at,"CHAN"))items(16,[&](std::size_t e){provider.channels.push_back({name(u32(e+4)),u32(e+8),u32(e+12),u32(e),{}});});
            else if(signature(at,"LEVL"))items(12,[&](std::size_t e){provider.levels.push_back({name(u32(e+8)),u32(e),u32(e+4),0,{}});});
            else if(signature(at,"OPCO"))items(12,[&](std::size_t e){provider.opcodes.push_back({name(u32(e+8)),u32(e),u32(e+4),0,{}});});
            else if(signature(at,"TASK"))items(28,[&](std::size_t e){provider.tasks.push_back({name(u32(e+24)),u32(e),u32(e+4),0,guid(e+8)});});
            else if(signature(at,"KEYW"))items(16,[&](std::size_t e){provider.keywords.push_back({name(u32(e+12)),u64(e),u32(e+8),0,{}});});
            else if(signature(at,"MAPS")){
                const auto count=count_of(std::size_t{at}+8,std::size_t{at}+12,4);
                for(std::uint32_t i=0;i<count;++i)if(auto map=map_at(u32(std::size_t{at}+12+std::size_t{i}*4)))add_map(std::move(*map));
            }
            else if(signature(at,"EVNT")){
                const auto count=count_of(std::size_t{at}+8,std::size_t{at}+16,48);
                for(std::uint32_t i=0;i<count;++i){
                    const auto e=std::size_t{at}+16+std::size_t{i}*48;Event event;
                    event.id=u16(e);event.version=u8(e+2);event.channel=u8(e+3);event.level=u8(e+4);event.opcode=u8(e+5);event.task=u16(e+6);
                    event.keywords=u64(e+8);event.message=u32(e+16);
                    if(const auto temp=u32(e+20)){
                        if(!signature(temp,"TEMP"))fail();event.has_template=true;
                        need(temp,40);const auto table=u32(std::size_t{temp}+16);const auto fields=count_of(std::size_t{temp}+12,table,20);
                        event.top_fields=u32(std::size_t{temp}+8);if(event.top_fields>fields)fail();
                        for(std::uint32_t f=0;f<fields;++f){
                            const auto x=std::size_t{table}+std::size_t{f}*20;Field field;
                            field.name=name(u32(x+16));field.count=u16(x+12);field.length=u16(x+14);field.flags=u32(x);
                            if(field.flags&field_struct){
                                // 結構：成員是同一表格中的非結構欄位（結構不可巢狀），範圍不可包含結構本身。
                                field.struct_start=u16(x+4);field.struct_members=u16(x+6);
                                if(std::size_t{field.struct_start}+field.struct_members>fields || (f>=field.struct_start && f<std::size_t{field.struct_start}+field.struct_members))fail();
                            }else{
                                field.in_type=u8(x+4);field.out_type=u8(x+5);
                                if(auto map=map_at(u32(x+8))){field.map=map->name;add_map(std::move(*map));}
                            }
                            event.fields.push_back(std::move(field));
                        }
                        for(const auto& field:event.fields){
                            if((field.flags&field_count_reference) && field.count>=fields)fail();
                            if((field.flags&field_length_reference) && field.length>=fields)fail();
                            if(field.flags&field_struct)for(std::size_t m=0;m<field.struct_members;++m)if(event.fields[field.struct_start+m].flags&field_struct)fail();
                        }
                    }
                    provider.events.push_back(std::move(event));
                }
            }
            // TTBL（由事件的範本位移直接讀取）與其他區塊不需要。
        }
        result.push_back(std::move(provider));
    }
    return result;
}

// TDH_INTYPE／TDH_OUTTYPE 對應的資訊清單型別名稱（win: 與 xs: 前綴）；未知值回空字串。
inline std::u16string_view in_type_name(std::uint8_t type){
    constexpr std::u16string_view names[]{u"",u"win:UnicodeString",u"win:AnsiString",u"win:Int8",u"win:UInt8",u"win:Int16",u"win:UInt16",u"win:Int32",
        u"win:UInt32",u"win:Int64",u"win:UInt64",u"win:Float",u"win:Double",u"win:Boolean",u"win:Binary",u"win:GUID",u"win:Pointer",u"win:FILETIME",
        u"win:SYSTEMTIME",u"win:SID",u"win:HexInt32",u"win:HexInt64",u"win:CountedUnicodeString",u"win:CountedAnsiString",u"",u"win:CountedBinary"};
    return type<std::size(names)?names[type]:std::u16string_view{};
}
inline std::u16string_view out_type_name(std::uint8_t type){
    constexpr std::u16string_view names[]{u"",u"xs:string",u"xs:dateTime",u"xs:byte",u"xs:unsignedByte",u"xs:short",u"xs:unsignedShort",u"xs:int",
        u"xs:unsignedInt",u"xs:long",u"xs:unsignedLong",u"xs:float",u"xs:double",u"xs:boolean",u"xs:GUID",u"xs:hexBinary",u"win:HexInt8",u"win:HexInt16",
        u"win:HexInt32",u"win:HexInt64",u"win:PID",u"win:TID",u"win:Port",u"win:IPv4",u"win:IPv6",u"win:SocketAddress",u"win:CIMDateTime",u"win:ETWTIME",
        u"win:Xml",u"win:ErrorCode",u"win:Win32Error",u"win:NTSTATUS",u"win:HResult",u"win:DateTimeCultureInsensitive",u"win:Json",u"win:Utf8",
        u"win:Pkcs7WithTypeInfo",u"win:CodePointer",u"win:DateTimeUtc"};
    return type<std::size(names)?names[type]:std::u16string_view{};
}
// TDH 的 EVENT_PROPERTY_INFO.Flags（PROPERTY_FLAGS）：PropertyStruct 1、PropertyParamLength 2、PropertyParamCount 4、
// PropertyParamFixedLength 0x10（長度為非 0 的固定值）、PropertyParamFixedCount 0x20（資訊清單指定了固定個數）。
inline std::uint32_t property_flags(const Field& field){
    std::uint32_t flags=0;
    if(field.flags&field_struct)flags|=1U;
    if(field.flags&field_length_reference)flags|=2U;else if(field.length && !(field.flags&field_struct))flags|=0x10U;
    if(field.flags&field_count_reference)flags|=4U;else if(field.flags&field_fixed_count)flags|=0x20U;
    return flags;
}
// 事件範本的 XML（EventMetadataEventTemplate）：頂層欄位依序輸出，結構為 struct 元素（成員在其中），其餘為 data 元素；個數或長度參照
// 其他欄位時輸出該欄位名稱，固定個數（或大於 1 的個數）與非 0 的固定長度輸出數字；有對應表時加上 map。
inline std::u16string template_xml(const Event& event){
    if(!event.has_template)return {};
    const auto escape=[](std::u16string_view text){std::u16string out;for(const auto c:text){if(c==u'&')out+=u"&amp;";else if(c==u'<')out+=u"&lt;";else if(c==u'>')out+=u"&gt;";else if(c==u'"')out+=u"&quot;";else out.push_back(c);}return out;};
    const auto number=[](unsigned value){std::u16string text;do{text.insert(text.begin(),static_cast<char16_t>(u'0'+value%10));value/=10;}while(value);return text;};
    const auto& fields=event.fields;
    const auto reference=[&](std::uint16_t index){return index<fields.size()?escape(fields[index].name):number(index);};
    const auto attributes=[&](const Field& field){
        std::u16string text;
        if(field.flags&field_count_reference)text+=u" count=\""+reference(field.count)+u"\"";
        else if((field.flags&field_fixed_count) || field.count>1)text+=u" count=\""+number(field.count)+u"\"";
        if(field.flags&field_length_reference)text+=u" length=\""+reference(field.length)+u"\"";
        else if(field.length>0 && !(field.flags&field_struct))text+=u" length=\""+number(field.length)+u"\"";
        return text;
    };
    const auto data=[&](const Field& field,std::u16string_view indent){
        std::u16string text=std::u16string(indent)+u"<data name=\""+escape(field.name)+u"\" inType=\""+std::u16string(in_type_name(field.in_type))+u"\"";
        if(const auto out=out_type_name(field.out_type);!out.empty())text+=u" outType=\""+std::u16string(out)+u"\"";
        if(!field.map.empty())text+=u" map=\""+escape(field.map)+u"\"";
        return text+attributes(field)+u"/>\r\n";
    };
    std::u16string xml=u"<template xmlns=\"http://schemas.microsoft.com/win/2004/08/events\">\r\n";
    for(std::size_t i=0;i<std::min<std::size_t>(event.top_fields,fields.size());++i){
        const auto& field=fields[i];
        if(!(field.flags&field_struct)){xml+=data(field,u"  ");continue;}
        xml+=u"  <struct name=\""+escape(field.name)+u"\""+attributes(field)+u">\r\n";
        for(std::size_t m=0;m<field.struct_members;++m)if(std::size_t{field.struct_start}+m<fields.size())xml+=data(fields[field.struct_start+m],u"    ");
        xml+=u"  </struct>\r\n";
    }
    return xml+u"</template>";
}
}
