#pragma once
#include "mf_asf_demux.hpp"
#include <algorithm>
#include <array>
#include <string>

namespace x64arm::wm {
// Windows Media Format SDK 由 ASF Header Object 提供的描述：屬性（IWMHeaderInfo／IWMHeaderInfo3）、標記、腳本指令、
// 編解碼器清單（IWMHeaderInfo2）、互斥群組（IWMProfile）與各串流的原始格式。只解析，不含客體 ABI；
// 結構損毀以 std::invalid_argument（asf_detail::bad）回報，個別屬性的值長度與型別不符時只略過該屬性。
using mf::asf_detail::Id;
// WMT_ATTR_DATATYPE（API 的編號）。ASF 容器的資料型別碼不同（0 字串、1 BYTE 陣列、2 BOOL、3 DWORD、4 QWORD、5 WORD、6 GUID），解析時換算。
enum class AttrType : std::uint16_t {Dword=0,String=1,Binary=2,Bool=3,Qword=4,Word=5,Guid=6};
// value 一律是 API 的表示：BOOL 4 bytes、字串為含結尾 0 的 UTF-16LE。language 是 Language List 的索引。
struct Attribute {std::uint16_t stream{},language{};std::u16string name;AttrType type{};std::vector<std::uint8_t> value;};
// offset（Data Object 內的位元組位移）、send_time（毫秒）與 flags 沿用原檔，重寫標頭時原樣寫回；AddMarker 新增的標記為 0。
struct Marker {std::u16string name;std::uint64_t time{},offset{};std::uint32_t send_time{},flags{};};          // time：100 ns，已扣除 Preroll（全部物件解析後才扣，File Properties 可在任何位置）。
struct Script {std::u16string type,command;std::uint64_t time{};};  // 同上。
struct Codec {std::uint32_t type{};std::u16string name,description;std::vector<std::uint8_t> info;}; // WMT_CODEC_INFO_TYPE：0 音訊、1 視訊、0xFFFFFFFF 未知。
struct Exclusion {Id type{};std::vector<std::uint16_t> streams;};
// Group Mutual Exclusion（Header Extension 內）：每筆記錄是一組串流，不同記錄的串流彼此互斥（IMFASFMutualExclusion 的記錄）。
struct GroupExclusion {Id type{};std::vector<std::vector<std::uint16_t>> records;};
// 資料單元延伸系統（Extended Stream Properties 的 Payload Extension System；IWMStreamConfig2）：size 為每個資料單元的延伸資料
// 位元組數（0xFFFF 為可變長度），info 為系統資訊。
struct DataUnitExtension {Id system{};std::uint16_t size{};std::vector<std::uint8_t> info;};
// Stream Properties 的原始 Type-Specific Data（WAVEFORMATEX 或含標頭的視訊格式），供壓縮媒體型別直接使用。
struct StreamFormat {
    std::uint16_t number{};Id major{};std::vector<std::uint8_t> format;bool encrypted{};
    bool reliable{};std::vector<DataUnitExtension> extensions; // Extended Stream Properties：Reliable 旗標與資料單元延伸系統
    std::uint32_t bitrate{},buffer_window{},max_object{};std::uint64_t frame_time{};
    std::uint16_t language{0xffff}; // Language List 的索引（Extended Stream Properties；沒有時為 0xffff）
};
struct Header {
    std::uint64_t file_size{},play_duration{},preroll{},packet_count{};std::uint32_t flags{},max_bitrate{};
    std::vector<StreamFormat> streams;std::vector<Attribute> attributes;std::vector<Marker> markers;std::vector<Script> scripts;
    std::vector<Codec> codecs;std::vector<Exclusion> exclusions;std::vector<GroupExclusion> groups;std::vector<std::u16string> languages;
    bool protected_content{},script_object{};
    std::vector<std::uint8_t> marker_name; // Marker Object 本身的名稱（UTF-16 原始位元組，重寫時原樣保留）
    std::uint8_t description_fields{}; // 已由 Content Description 提供的欄位（位元 n 對應 header_detail::description_names[n]）
    // File Properties 的其餘欄位（MF ASF 內容資訊的簡報描述屬性）：建立時間為 FILETIME，送出時間為 100 ns。
    Id file_id{};std::uint64_t creation{},send_duration{};std::uint32_t min_packet{},max_packet{};bool file_properties{};
    const StreamFormat* find(std::uint16_t number)const{for(const auto& s:streams)if(s.number==number)return &s;return nullptr;}
    StreamFormat* find(std::uint16_t number){for(auto& s:streams)if(s.number==number)return &s;return nullptr;}
    std::uint64_t preroll_time()const{return preroll<=UINT64_MAX/10000U?preroll*10000U:UINT64_MAX;}
};
namespace header_detail {
using namespace mf::asf_detail;
constexpr Id content_description=id(0x75b22633,0x668e,0x11cf,{0xa6,0xd9,0x00,0xaa,0x00,0x62,0xce,0x6c});
constexpr Id extended_content_description=id(0xd2d0a440,0xe307,0x11d2,{0x97,0xf0,0x00,0xa0,0xc9,0x5e,0xa8,0x50});
constexpr Id content_encryption=id(0x2211b3fb,0xbd23,0x11d2,{0xb4,0xb7,0x00,0xa0,0xc9,0x55,0xfc,0x6e});
constexpr Id extended_content_encryption=id(0x298ae614,0x2622,0x4c17,{0xb9,0x35,0xda,0xe0,0x7e,0xe9,0x28,0x9c});
constexpr Id advanced_content_encryption=id(0x43058533,0x6981,0x49e6,{0x9b,0x74,0xad,0x12,0xcb,0x86,0xd5,0x8c});
constexpr Id metadata_library=id(0x44231c94,0x9498,0x49d1,{0xa1,0x41,0x1d,0x13,0x4e,0x45,0x70,0x54});
constexpr Id marker_object=id(0xf487cd01,0xa951,0x11cf,{0x8e,0xe6,0x00,0xc0,0x0c,0x20,0x53,0x65});
constexpr Id script_command=id(0x1efb1a30,0x0b62,0x11d0,{0xa3,0x9b,0x00,0xa0,0xc9,0x03,0x48,0xf6});
constexpr Id codec_list=id(0x86d15240,0x311d,0x11d0,{0xa3,0xa4,0x00,0xa0,0xc9,0x03,0x48,0xf6});
constexpr Id bitrate_mutual_exclusion=id(0xd6e229dc,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe});
constexpr Id advanced_mutual_exclusion=id(0xa08649cf,0x4775,0x4670,{0x8a,0x16,0x6e,0x35,0x57,0xcc,0x3b,0xcc});
constexpr Id group_mutual_exclusion=id(0xd1465a40,0x5a79,0x4338,{0xb7,0x1b,0xe3,0x6b,0x8f,0xd6,0xc2,0x49});
constexpr Id language_list=id(0x7c4346a9,0xefe0,0x4bfc,{0xb2,0x29,0x39,0x3e,0xde,0x41,0x5c,0x85});
constexpr Id command_media=id(0x59dacfc0,0x59e6,0x11d0,{0xa3,0xac,0x00,0xa0,0xc9,0x03,0x48,0xf6});
constexpr Id jfif_media=id(0xb61be100,0x5b4e,0x11cf,{0xa8,0xfd,0x00,0x80,0x5f,0x5c,0x44,0x2b});
constexpr Id degradable_jpeg_media=id(0x35907de0,0xe415,0x11cf,{0xa9,0x17,0x00,0x80,0x5f,0x5c,0x44,0x2b});
constexpr Id file_transfer_media=id(0x91bd222c,0xf21c,0x497a,{0x8b,0x6d,0x5a,0xa8,0x6b,0xfc,0x01,0x85});
constexpr Id binary_media=id(0x3afb65e2,0x47ef,0x40f2,{0xac,0x2c,0x70,0xa9,0x0d,0x71,0xd3,0x43});
inline Id read_id(std::span<const std::uint8_t> bytes,std::size_t at){
    if(at>bytes.size() || 16>bytes.size()-at)bad("ASF GUID 截斷");Id out{};std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(at),16,out.begin());return out;
}
// UTF-16LE 位元組（長度以 byte 計）；遇到第一個 0 即結束。
inline std::u16string text(std::span<const std::uint8_t> bytes,std::size_t at,std::size_t size){
    if(at>bytes.size() || size>bytes.size()-at)bad("ASF 字串截斷");
    std::u16string out;for(std::size_t i=0;i+1<size;i+=2){const auto unit=static_cast<char16_t>(bytes[at+i]|(bytes[at+i+1]<<8));if(!unit)break;out.push_back(unit);}
    return out;
}
inline std::vector<std::uint8_t> string_value(const std::u16string& value){
    std::vector<std::uint8_t> out;out.reserve(value.size()*2+2);
    for(const auto unit:value){out.push_back(static_cast<std::uint8_t>(unit));out.push_back(static_cast<std::uint8_t>(unit>>8));}
    out.push_back(0);out.push_back(0);return out;
}
// 屬性值換成 API 表示；bool_size 是容器中 BOOL 的寬度（Extended Content Description 為 4、Metadata 物件為 2）。
inline std::optional<Attribute> attribute(std::uint16_t stream,std::uint16_t language,std::u16string name,std::uint16_t type,std::span<const std::uint8_t> data,std::size_t bool_size){
    // type 是 ASF 容器的資料型別碼，換成 API 的 WMT_ATTR_DATATYPE。
    constexpr AttrType from_asf[]{AttrType::String,AttrType::Binary,AttrType::Bool,AttrType::Dword,AttrType::Qword,AttrType::Word,AttrType::Guid};
    if(name.empty() || type>6)return std::nullopt;
    Attribute out{stream,language,std::move(name),from_asf[type],{}};
    const auto fixed=[&](std::size_t size){if(data.size()!=size)return false;out.value.assign(data.begin(),data.end());return true;};
    switch(out.type){
    case AttrType::String:out.value=string_value(text(data,0,data.size()));return out;
    case AttrType::Binary:out.value.assign(data.begin(),data.end());return out;
    case AttrType::Bool:{
        if(data.size()!=bool_size)return std::nullopt;bool set=false;for(const auto byte:data)set=set || byte;
        out.value={static_cast<std::uint8_t>(set),0,0,0};return out;
    }
    case AttrType::Dword:if(!fixed(4))return std::nullopt;return out;
    case AttrType::Qword:if(!fixed(8))return std::nullopt;return out;
    case AttrType::Word:if(!fixed(2))return std::nullopt;return out;
    case AttrType::Guid:if(!fixed(16))return std::nullopt;return out;
    }
    return std::nullopt;
}
// Content Description 的 5 個欄位（檔案層級、語言 0）。
constexpr std::array<std::u16string_view,5> description_names{u"Title",u"Author",u"Copyright",u"Description",u"Rating"};
inline std::optional<std::size_t> description_index(const Attribute& a){
    if(a.stream || a.language)return std::nullopt;
    const auto found=std::find(description_names.begin(),description_names.end(),std::u16string_view(a.name));
    if(found==description_names.end())return std::nullopt;return static_cast<std::size_t>(found-description_names.begin());
}
inline void add(Header& header,std::optional<Attribute> item){
    if(!item)return;
    // 同名屬性可以重複（多值的 WM/Genre、多張 WM/Picture；GetAttributeIndices 列出全部）。只有與 Content Description
    // 欄位同名的檔案層級屬性以 Content Description 為準，不論物件順序。
    if(const auto field=description_index(*item);field && (header.description_fields&(1U<<*field)))return;
    header.attributes.push_back(std::move(*item));
}
inline StreamFormat& stream_entry(Header& header,std::uint16_t number){
    if(auto* found=header.find(number))return *found;
    header.streams.push_back({});header.streams.back().number=number;return header.streams.back();
}
inline void parse_stream(std::span<const std::uint8_t> body,Header& header){
    if(body.size()<54)bad("ASF Stream Properties 截斷");
    const std::uint64_t type_size=le32(body,40),correction_size=le32(body,44);const auto flags=le16(body,48);
    if(type_size+correction_size>body.size()-54)bad("ASF Stream Properties 長度無效");
    const auto number=static_cast<std::uint16_t>(flags&0x7fU);if(!number)bad("ASF 串流編號無效");
    auto& stream=stream_entry(header,number);stream.major=read_id(body,0);stream.encrypted=flags&0x8000U;
    const auto data=body.subspan(54,static_cast<std::size_t>(type_size));stream.format.assign(data.begin(),data.end());
    if(stream.encrypted)header.protected_content=true;
}
inline void parse_extended(std::span<const std::uint8_t> body,Header& header){
    if(body.size()<64)bad("ASF Extended Stream Properties 截斷");
    const auto number=static_cast<std::uint16_t>(le16(body,48)&0x7fU);if(!number)bad("ASF 串流編號無效");
    {auto& stream=stream_entry(header,number);stream.buffer_window=le32(body,20);stream.max_object=le32(body,40);if(!stream.bitrate)stream.bitrate=le32(body,16);stream.language=le16(body,50);stream.frame_time=le(body,52,8);}
    std::size_t at=64;
    for(unsigned n=le16(body,60);n--;){const std::size_t length=le16(body,at+2);if(length>body.size()-at-4)bad("ASF 串流名稱長度無效");at+=4+length;}
    std::vector<DataUnitExtension> extensions;
    for(unsigned n=le16(body,62);n--;){
        const std::uint64_t length=le32(body,at+18);if(length>body.size()-at-22)bad("ASF payload 延伸系統長度無效");
        DataUnitExtension extension;std::copy_n(body.begin()+static_cast<std::ptrdiff_t>(at),16,extension.system.begin());extension.size=le16(body,at+16);
        extension.info.assign(body.begin()+static_cast<std::ptrdiff_t>(at+22),body.begin()+static_cast<std::ptrdiff_t>(at+22+length));
        extensions.push_back(std::move(extension));at+=22+static_cast<std::size_t>(length);
    }
    {auto& stream=stream_entry(header,number);stream.reliable=le32(body,44)&1U;stream.extensions=std::move(extensions);}
    if(body.size()-at>=24)each_object(body.subspan(at),[&](std::span<const std::uint8_t> type,std::span<const std::uint8_t> inner){if(is(type,0,stream_properties))parse_stream(inner,header);});
}
// Metadata（stream 有效、language 0）與 Metadata Library（另含 language）共用的記錄格式；BOOL 為 16-bit。
inline void metadata_records(std::span<const std::uint8_t> body,Header& header,bool library){
    std::size_t at=2;
    for(unsigned n=le16(body,0);n--;){
        const auto language=library?le16(body,at):std::uint16_t{0};const auto stream=static_cast<std::uint16_t>(le16(body,at+2)&0x7fU);
        const std::size_t name_size=le16(body,at+4);const auto type=le16(body,at+6);const std::uint64_t data_size=le32(body,at+8);at+=12;
        if(name_size>body.size()-at || data_size>body.size()-at-name_size)bad("ASF Metadata 長度無效");
        auto name=text(body,at,name_size);const auto data=body.subspan(at+name_size,static_cast<std::size_t>(data_size));at+=name_size+static_cast<std::size_t>(data_size);
        add(header,attribute(stream,language,std::move(name),type,data,2));
    }
}
inline void exclusion(std::span<const std::uint8_t> body,Header& header){
    Exclusion item;item.type=read_id(body,0);const std::size_t count=le16(body,16);
    if(count>(body.size()-18)/2)bad("ASF Mutual Exclusion 長度無效");
    for(std::size_t n=0;n<count;++n)item.streams.push_back(static_cast<std::uint16_t>(le16(body,18+n*2)&0x7fU));
    header.exclusions.push_back(std::move(item));
}
inline void group_exclusion(std::span<const std::uint8_t> body,Header& header){
    GroupExclusion item;item.type=read_id(body,0);std::size_t at=18;
    for(std::size_t n=le16(body,16);n--;){
        const std::size_t count=le16(body,at);at+=2;if(count>(body.size()-at)/2)bad("ASF Group Mutual Exclusion 長度無效");
        std::vector<std::uint16_t> record;for(std::size_t k=0;k<count;++k)record.push_back(static_cast<std::uint16_t>(le16(body,at+k*2)&0x7fU));
        at+=count*2;item.records.push_back(std::move(record));
    }
    header.groups.push_back(std::move(item));
}
inline void parse_object(std::span<const std::uint8_t> type,std::span<const std::uint8_t> body,Header& header){
    if(is(type,0,file_properties)){
        if(body.size()<80)bad("ASF File Properties 截斷");
        header.file_size=le(body,16,8);header.packet_count=le(body,32,8);header.play_duration=le(body,40,8);header.preroll=le(body,56,8);
        header.flags=le32(body,64);header.max_bitrate=le32(body,76);
        header.file_id=read_id(body,0);header.creation=le(body,24,8);header.send_duration=le(body,48,8);
        header.min_packet=le32(body,68);header.max_packet=le32(body,72);header.file_properties=true;
    }else if(is(type,0,stream_properties))parse_stream(body,header);
    else if(is(type,0,stream_bitrate_properties)){
        const std::size_t count=le16(body,0);if(count*6>body.size()-2)bad("ASF Stream Bitrate Properties 截斷");
        for(std::size_t n=0;n<count;++n)stream_entry(header,static_cast<std::uint16_t>(le16(body,2+n*6)&0x7fU)).bitrate=le32(body,4+n*6);
    }else if(is(type,0,content_description)){
        std::size_t at=10;
        for(std::size_t n=0;n<description_names.size();++n){
            const std::size_t size=le16(body,n*2);if(size>body.size()-at)bad("ASF Content Description 長度無效");
            if(size){
                // 先出現的 Extended Content Description 同名檔案層級屬性由這個欄位取代。
                Attribute field{0,0,std::u16string(description_names[n]),AttrType::String,string_value(text(body,at,size))};
                std::erase_if(header.attributes,[&](const Attribute& existing){return existing.stream==0 && existing.language==0 && existing.name==field.name;});
                header.attributes.push_back(std::move(field));header.description_fields=static_cast<std::uint8_t>(header.description_fields|(1U<<n));
            }
            at+=size;
        }
    }else if(is(type,0,extended_content_description)){
        std::size_t at=2;
        for(unsigned n=le16(body,0);n--;){
            const std::size_t name_size=le16(body,at);if(name_size>body.size()-at-2)bad("ASF Extended Content Description 長度無效");
            auto name=text(body,at+2,name_size);at+=2+name_size;
            const auto type_code=le16(body,at);const std::size_t value_size=le16(body,at+2);at+=4;
            if(value_size>body.size()-at)bad("ASF Extended Content Description 長度無效");
            add(header,attribute(0,0,std::move(name),type_code,body.subspan(at,value_size),4));at+=value_size;
        }
    }else if(is(type,0,content_encryption) || is(type,0,extended_content_encryption) || is(type,0,advanced_content_encryption))header.protected_content=true;
    else if(is(type,0,marker_object)){
        const std::uint64_t count=le32(body,16);const std::size_t name_size=le16(body,22);if(name_size>body.size()-24)bad("ASF Marker 長度無效");
        header.marker_name.assign(body.begin()+24,body.begin()+24+static_cast<std::ptrdiff_t>(name_size));
        std::size_t at=24+name_size;
        for(std::uint64_t n=0;n<count;++n){
            const auto time=le(body,at+8,8);const std::size_t entry=le16(body,at+16);if(entry>body.size()-at-18 || entry<12)bad("ASF Marker 項目長度無效");
            const std::uint64_t chars=le32(body,at+18+8);if(chars>(entry-12)/2)bad("ASF Marker 描述長度無效");
            header.markers.push_back({text(body,at+18+12,static_cast<std::size_t>(chars)*2),time,le(body,at,8),
                static_cast<std::uint32_t>(le32(body,at+18)),static_cast<std::uint32_t>(le32(body,at+22))}); // Preroll 在 parse_header 結尾扣除
            at+=18+entry;
        }
    }else if(is(type,0,script_command)){
        header.script_object=true;const std::size_t commands=le16(body,16),types=le16(body,18);std::size_t at=20;
        std::vector<std::u16string> names;
        for(std::size_t n=0;n<types;++n){const std::size_t chars=le16(body,at);if(chars>(body.size()-at-2)/2)bad("ASF Script Command 長度無效");names.push_back(text(body,at+2,chars*2));at+=2+chars*2;}
        for(std::size_t n=0;n<commands;++n){
            const auto ms=le32(body,at);const std::size_t index=le16(body,at+4),chars=le16(body,at+6);if(chars>(body.size()-at-8)/2)bad("ASF Script Command 長度無效");
            header.scripts.push_back({index<names.size()?names[index]:std::u16string{},text(body,at+8,chars*2),std::uint64_t{ms}*10000U});at+=8+chars*2;
        }
    }else if(is(type,0,codec_list)){
        const std::uint64_t count=le32(body,16);std::size_t at=20;
        for(std::uint64_t n=0;n<count;++n){
            Codec codec;const auto kind=le16(body,at);codec.type=kind==1?1U:kind==2?0U:0xffffffffU;at+=2;
            const std::size_t name_chars=le16(body,at);if(name_chars>(body.size()-at-2)/2)bad("ASF Codec List 長度無效");codec.name=text(body,at+2,name_chars*2);at+=2+name_chars*2;
            const std::size_t description_chars=le16(body,at);if(description_chars>(body.size()-at-2)/2)bad("ASF Codec List 長度無效");codec.description=text(body,at+2,description_chars*2);at+=2+description_chars*2;
            const std::size_t info=le16(body,at);if(info>body.size()-at-2)bad("ASF Codec List 長度無效");codec.info.assign(body.begin()+static_cast<std::ptrdiff_t>(at+2),body.begin()+static_cast<std::ptrdiff_t>(at+2+info));at+=2+info;
            header.codecs.push_back(std::move(codec));
        }
    }else if(is(type,0,bitrate_mutual_exclusion))exclusion(body,header);
    else if(is(type,0,header_extension)){
        if(body.size()<22)bad("ASF Header Extension 截斷");const std::uint64_t size=le32(body,18);if(size>body.size()-22)bad("ASF Header Extension 長度無效");
        each_object(body.subspan(22,static_cast<std::size_t>(size)),[&](std::span<const std::uint8_t> inner_type,std::span<const std::uint8_t> inner){
            if(is(inner_type,0,extended_stream_properties))parse_extended(inner,header);
            else if(is(inner_type,0,metadata_object))metadata_records(inner,header,false);
            else if(is(inner_type,0,metadata_library))metadata_records(inner,header,true);
            else if(is(inner_type,0,advanced_mutual_exclusion))exclusion(inner,header);
            else if(is(inner_type,0,group_mutual_exclusion))group_exclusion(inner,header);
            else if(is(inner_type,0,advanced_content_encryption))header.protected_content=true;
            else if(is(inner_type,0,language_list)){
                std::size_t at=2;
                for(unsigned n=le16(inner,0);n--;){const std::size_t size=le(inner,at,1);if(size>inner.size()-at-1)bad("ASF Language List 長度無效");header.languages.push_back(text(inner,at+1,size));at+=1+size;}
            }
        });
    }
}
}
// header：完整的 Header Object（含 24-byte 物件標頭）。
inline Header parse_header(std::span<const std::uint8_t> header){
    using namespace header_detail;
    if(header.size()<30 || !is(header,0,header_object) || le(header,16,8)!=header.size())bad("ASF Header Object 無效");
    Header out;bool file=false;
    each_object(header.subspan(30),[&](std::span<const std::uint8_t> type,std::span<const std::uint8_t> body){if(is(type,0,file_properties))file=true;parse_object(type,body,out);});
    if(!file)bad("ASF 缺少 File Properties");
    const auto preroll=out.preroll_time();
    for(auto& marker:out.markers)marker.time=marker.time>preroll?marker.time-preroll:0;
    for(auto& script:out.scripts)script.time=script.time>preroll?script.time-preroll:0;
    std::sort(out.streams.begin(),out.streams.end(),[](const StreamFormat& a,const StreamFormat& b){return a.number<b.number;});
    // 只出現在 Bitrate／Extended Stream Properties 而沒有 Stream Properties 的編號不是串流。
    std::erase_if(out.streams,[](const StreamFormat& s){return s.major==Id{};});
    return out;
}
// 讀取器提供的衍生屬性（檔案層級，列在容器內屬性之前）；名稱與型別同 wmsdkidl.h 的 g_wsz* 常數。
inline std::vector<Attribute> derived_attributes(const Header& header){
    using header_detail::string_value;
    const auto has=[&](const Id& major){for(const auto& s:header.streams)if(s.major==major)return true;return false;};
    const auto word=[](std::uint32_t v){return std::vector<std::uint8_t>{static_cast<std::uint8_t>(v),static_cast<std::uint8_t>(v>>8),static_cast<std::uint8_t>(v>>16),static_cast<std::uint8_t>(v>>24)};};
    const auto qword=[](std::uint64_t v){std::vector<std::uint8_t> out(8);for(unsigned n=0;n<8;++n)out[n]=static_cast<std::uint8_t>(v>>(n*8));return out;};
    const bool broadcast=header.flags&1U,seekable=header.flags&2U;
    const auto preroll=header.preroll_time();const auto duration=!broadcast && header.play_duration>preroll?header.play_duration-preroll:0;
    std::vector<Attribute> out;
    const auto put=[&](std::u16string_view name,AttrType type,std::vector<std::uint8_t> value){out.push_back({0,0,std::u16string(name),type,std::move(value)});};
    const auto flag=[&](std::u16string_view name,bool value){put(name,AttrType::Bool,word(value?1U:0U));};
    put(u"Duration",AttrType::Qword,qword(duration));put(u"Bitrate",AttrType::Dword,word(header.max_bitrate));
    flag(u"Seekable",seekable);flag(u"Stridable",false);flag(u"Broadcast",broadcast);flag(u"Is_Protected",header.protected_content);flag(u"Is_Trusted",false);
    put(u"Signature_Name",AttrType::String,string_value({}));
    flag(u"HasAudio",has(mf::asf_detail::audio_media));flag(u"HasImage",has(header_detail::jfif_media) || has(header_detail::degradable_jpeg_media));
    flag(u"HasScript",header.script_object || has(header_detail::command_media));flag(u"HasVideo",has(mf::asf_detail::video_media));
    put(u"CurrentBitrate",AttrType::Dword,word(header.max_bitrate));put(u"OptimalBitrate",AttrType::Dword,word(header.max_bitrate));
    flag(u"HasAttachedImages",false);flag(u"Can_Skip_Backward",seekable);flag(u"Can_Skip_Forward",seekable);
    put(u"FileSize",AttrType::Qword,qword(header.file_size));
    flag(u"HasArbitraryDataStream",has(header_detail::binary_media));flag(u"HasFileTransferStream",has(header_detail::file_transfer_media));
    put(u"WM/ContainerFormat",AttrType::Dword,word(1)); // WMT_Storage_Format_V1（ASF）
    return out;
}
// 衍生屬性的名稱（寫入器的 IWMHeaderInfo 不能設定，由寫入結果決定）。
inline bool derived_name(std::u16string_view name){
    static const auto names=[]{std::vector<std::u16string> out;for(auto& a:derived_attributes(Header{}))out.push_back(std::move(a.name));return out;}();
    return std::find(names.begin(),names.end(),name)!=names.end();
}
}
