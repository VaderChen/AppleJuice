#pragma once
#include "wm_asf_header.hpp"
#include <optional>
#include <string>
#include <vector>

namespace x64arm::wm {
// ASF Header Object 的重組（IWMMetadataEditor::Flush）：依修改的類別重建 Content Description、Extended Content Description、
// Metadata、Metadata Library（屬性）、Marker、Script Command 與 Codec List，其餘物件（File Properties、Stream Properties、
// Header Extension 的其他內容、Language List…）原樣保留，舊的 Padding Object 一律捨棄。只處理資料，不含檔案 I/O 與客體 ABI；
// 結構損毀以 std::invalid_argument 回報，名稱或值超過容器欄位上限時也以 std::invalid_argument 回報（呼叫端已先限制長度）。
// 屬性的存放依 ASF 規格各物件的欄位限制：語言索引非 0、GUID 型別、名稱或值超過 65535 位元組者放 Metadata Library；其餘的檔案
// 層級（串流 0）屬性放 Extended Content Description，串流屬性放 Metadata。Title、Author、Copyright、Description、Rating 在檔案
// 層級、語言 0 只有一個字串值時放 Content Description；有多個同名值時全部放 Extended Content Description，讀回時才不會被
// Content Description 的單一欄位取代。
struct HeaderChanges {bool attributes{},markers{},scripts{},codecs{};};
namespace write_detail {
using namespace mf::asf_detail;
using namespace header_detail;
constexpr Id padding_object=id(0x1806d474,0xcadf,0x4509,{0xa4,0xba,0x9a,0xab,0xcb,0x96,0xaa,0xe8});
constexpr Id header_extension_reserved=id(0xabd3d211,0xa9ba,0x11cf,{0x8e,0xe6,0x00,0xc0,0x0c,0x20,0x53,0x65});
constexpr Id marker_reserved=id(0x4cfedb20,0x75f6,0x11cf,{0x9c,0x0f,0x00,0xa0,0xc9,0x03,0x49,0xcb});
constexpr Id script_reserved=id(0x4b1acbe3,0x100b,0x11d0,{0xa3,0x9b,0x00,0xa0,0xc9,0x03,0x48,0xf6});
constexpr Id codec_reserved=id(0x86d15241,0x311d,0x11d0,{0xa3,0xa4,0x00,0xa0,0xc9,0x03,0x48,0xf6});
inline void put(std::vector<std::uint8_t>& out,std::uint64_t value,unsigned width){for(unsigned n=0;n<width;++n)out.push_back(static_cast<std::uint8_t>(value>>(n*8)));}
inline void put_id(std::vector<std::uint8_t>& out,const Id& value){out.insert(out.end(),value.begin(),value.end());}
inline void put_bytes(std::vector<std::uint8_t>& out,std::span<const std::uint8_t> bytes){out.insert(out.end(),bytes.begin(),bytes.end());}
// UTF-16LE 加結尾 0。
inline std::vector<std::uint8_t> utf16(std::u16string_view text){
    std::vector<std::uint8_t> out;out.reserve(text.size()*2+2);
    for(const auto unit:text){out.push_back(static_cast<std::uint8_t>(unit));out.push_back(static_cast<std::uint8_t>(unit>>8));}
    out.push_back(0);out.push_back(0);return out;
}
inline std::size_t word_size(std::size_t size){if(size>0xffff)bad("ASF 欄位超過 WORD 上限");return size;}
inline std::vector<std::uint8_t> object(const Id& type,std::span<const std::uint8_t> body){
    std::vector<std::uint8_t> out;out.reserve(24+body.size());put_id(out,type);put(out,24U+body.size(),8);put_bytes(out,body);return out;
}
// API 的 WMT_ATTR_DATATYPE → ASF 資料型別碼與容器中的值（BOOL 在 Extended Content Description 為 4 位元組、Metadata 物件為 2 位元組）。
inline std::uint16_t asf_type(AttrType type){
    switch(type){
    case AttrType::String:return 0;case AttrType::Binary:return 1;case AttrType::Bool:return 2;case AttrType::Dword:return 3;
    case AttrType::Qword:return 4;case AttrType::Word:return 5;case AttrType::Guid:return 6;
    }
    bad("ASF 屬性型別無效");
}
inline std::vector<std::uint8_t> asf_value(const Attribute& a,std::size_t bool_size){
    if(a.type!=AttrType::Bool)return a.value;
    bool set=false;for(const auto byte:a.value)set=set || byte;
    std::vector<std::uint8_t> out(bool_size,0);out[0]=set;return out;
}
enum class Place {Description,Extended,Metadata,Library};
inline std::vector<Place> places(std::span<const Attribute> attributes){
    std::vector<Place> out;out.reserve(attributes.size());
    std::array<std::size_t,description_names.size()> counts{};
    for(const auto& a:attributes)if(const auto field=description_index(a))++counts[*field];
    for(const auto& a:attributes){
        const auto name_bytes=(a.name.size()+1)*2;
        if(a.language || a.type==AttrType::Guid || a.value.size()>0xffff || name_bytes>0xffff || a.stream>127){out.push_back(Place::Library);continue;}
        if(a.stream){out.push_back(Place::Metadata);continue;}
        const auto field=description_index(a);
        out.push_back(field && counts[*field]==1 && a.type==AttrType::String?Place::Description:Place::Extended);
    }
    return out;
}
inline std::vector<std::uint8_t> description_object(std::span<const Attribute> attributes,const std::vector<Place>& place){
    std::array<std::vector<std::uint8_t>,description_names.size()> fields{};bool any=false;
    for(std::size_t n=0;n<attributes.size();++n)if(place[n]==Place::Description){
        const auto field=*description_index(attributes[n]);fields[field]=utf16(text(attributes[n].value,0,attributes[n].value.size()));any=true;
    }
    if(!any)return {};
    std::vector<std::uint8_t> body;for(const auto& field:fields)put(body,word_size(field.size()),2);for(const auto& field:fields)put_bytes(body,field);
    return object(content_description,body);
}
inline std::vector<std::uint8_t> extended_object(std::span<const Attribute> attributes,const std::vector<Place>& place){
    std::vector<std::uint8_t> body;std::size_t count=0;put(body,0,2);
    for(std::size_t n=0;n<attributes.size();++n)if(place[n]==Place::Extended){
        const auto& a=attributes[n];const auto name=utf16(a.name);const auto value=asf_value(a,4);
        put(body,word_size(name.size()),2);put_bytes(body,name);put(body,asf_type(a.type),2);put(body,word_size(value.size()),2);put_bytes(body,value);++count;
    }
    if(!count)return {};
    body[0]=static_cast<std::uint8_t>(word_size(count));body[1]=static_cast<std::uint8_t>(count>>8);
    return object(extended_content_description,body);
}
// Metadata（library=false：Reserved 0、串流、名稱長度、型別、值長度）與 Metadata Library（第一欄為語言索引）共用的記錄格式。
inline std::vector<std::uint8_t> metadata_object_bytes(std::span<const Attribute> attributes,const std::vector<Place>& place,bool library){
    std::vector<std::uint8_t> body;std::size_t count=0;put(body,0,2);
    for(std::size_t n=0;n<attributes.size();++n)if(place[n]==(library?Place::Library:Place::Metadata)){
        const auto& a=attributes[n];const auto name=utf16(a.name);const auto value=asf_value(a,2);
        if(value.size()>UINT32_MAX)bad("ASF Metadata 值過長");
        put(body,library?a.language:0,2);put(body,a.stream,2);put(body,word_size(name.size()),2);put(body,asf_type(a.type),2);put(body,value.size(),4);
        put_bytes(body,name);put_bytes(body,value);++count;
    }
    if(!count)return {};
    body[0]=static_cast<std::uint8_t>(word_size(count));body[1]=static_cast<std::uint8_t>(count>>8);
    return object(library?metadata_library:metadata_object,body);
}
// 標記與腳本的時間：API 為扣除 Preroll 的 100 奈秒，容器為含 Preroll 的時間（標記 100 奈秒、腳本毫秒）。
inline std::vector<std::uint8_t> marker_bytes(const Header& header){
    if(header.markers.empty())return {};
    // Marker Object 名稱與各標記的 Offset、Send Time、Flags 沿用原檔（新增的標記為 0，不依索引推算位移）。
    const auto name_size=header.marker_name.size()<=0xfffe?header.marker_name.size()&~std::size_t{1}:0U;
    std::vector<std::uint8_t> body;put_id(body,marker_reserved);put(body,header.markers.size(),4);put(body,0,2);put(body,name_size,2);
    body.insert(body.end(),header.marker_name.begin(),header.marker_name.begin()+static_cast<std::ptrdiff_t>(name_size));
    const auto preroll=header.preroll_time();
    for(const auto& marker:header.markers){
        const auto description=utf16(marker.name);
        if(marker.time>UINT64_MAX-preroll)bad("ASF 標記時間溢位");
        put(body,marker.offset,8);put(body,marker.time+preroll,8);put(body,word_size(12U+description.size()),2);put(body,marker.send_time,4);put(body,marker.flags,4);
        put(body,description.size()/2,4);put_bytes(body,description);
    }
    return object(marker_object,body);
}
inline std::vector<std::uint8_t> script_bytes(const Header& header){
    if(header.scripts.empty())return {};
    std::vector<std::u16string> types;
    for(const auto& script:header.scripts)if(std::find(types.begin(),types.end(),script.type)==types.end())types.push_back(script.type);
    std::vector<std::uint8_t> body;put_id(body,script_reserved);put(body,word_size(header.scripts.size()),2);put(body,word_size(types.size()),2);
    for(const auto& type:types){const auto name=utf16(type);put(body,word_size(name.size()/2),2);put_bytes(body,name);}
    const auto preroll=header.preroll_time();
    for(const auto& script:header.scripts){
        if(script.time>UINT64_MAX-preroll)bad("ASF 腳本時間溢位");
        const auto ms=(script.time+preroll)/10000U;if(ms>UINT32_MAX)bad("ASF 腳本時間溢位");
        const auto index=static_cast<std::size_t>(std::find(types.begin(),types.end(),script.type)-types.begin());
        const auto command=utf16(script.command);
        put(body,ms,4);put(body,index,2);put(body,word_size(command.size()/2),2);put_bytes(body,command);
    }
    return object(script_command,body);
}
inline std::vector<std::uint8_t> codec_bytes(const Header& header){
    if(header.codecs.empty())return {};
    std::vector<std::uint8_t> body;put_id(body,codec_reserved);put(body,header.codecs.size(),4);
    for(const auto& codec:header.codecs){
        const auto name=utf16(codec.name),description=utf16(codec.description);
        put(body,codec.type==1?1U:codec.type==0?2U:0xffffU,2); // WMT_CODECINFO_VIDEO→1、AUDIO→2、UNKNOWN→0xFFFF
        put(body,word_size(name.size()/2),2);put_bytes(body,name);put(body,word_size(description.size()/2),2);put_bytes(body,description);
        put(body,word_size(codec.info.size()),2);put_bytes(body,codec.info);
    }
    return object(codec_list,body);
}
}
// original：原本完整的 Header Object；header：目前的標記、腳本、編解碼器清單與 Preroll；stored：可寫入的屬性（不含讀取器衍生屬性）。
// target 非 0 時，若重組結果能以 Padding Object（至少 24 位元組）補到剛好 target 位元組就補上，讓資料不必搬移。
inline std::vector<std::uint8_t> rebuild_header(std::span<const std::uint8_t> original,const Header& header,std::span<const Attribute> stored,
                                                const HeaderChanges& changes,std::size_t target){
    using namespace write_detail;
    if(original.size()<30 || !is(original,0,header_object))bad("ASF Header Object 無效");
    const auto place=changes.attributes?places(stored):std::vector<Place>{};
    const auto metadata=changes.attributes?metadata_object_bytes(stored,place,false):std::vector<std::uint8_t>{};
    const auto library=changes.attributes?metadata_object_bytes(stored,place,true):std::vector<std::uint8_t>{};
    std::vector<std::vector<std::uint8_t>> objects;bool extension=false;
    each_object(original.subspan(30),[&](std::span<const std::uint8_t> type,std::span<const std::uint8_t> body){
        const std::span<const std::uint8_t> whole(type.data(),24+body.size());
        if(is(type,0,padding_object))return;
        if(changes.attributes && (is(type,0,content_description) || is(type,0,extended_content_description)))return;
        if((changes.markers && is(type,0,marker_object)) || (changes.scripts && is(type,0,script_command)) || (changes.codecs && is(type,0,codec_list)))return;
        if(is(type,0,header_extension) && !extension){
            extension=true;
            if(body.size()<22)bad("ASF Header Extension 截斷");
            const std::uint64_t size=le32(body,18);if(size>body.size()-22)bad("ASF Header Extension 長度無效");
            std::vector<std::uint8_t> inner;
            each_object(body.subspan(22,static_cast<std::size_t>(size)),[&](std::span<const std::uint8_t> inner_type,std::span<const std::uint8_t> inner_body){
                if(is(inner_type,0,padding_object))return;
                if(changes.attributes && (is(inner_type,0,metadata_object) || is(inner_type,0,metadata_library)))return;
                put_bytes(inner,std::span<const std::uint8_t>(inner_type.data(),24+inner_body.size()));
            });
            put_bytes(inner,metadata);put_bytes(inner,library);
            if(inner.size()>UINT32_MAX)bad("ASF Header Extension 過長");
            std::vector<std::uint8_t> extension_body;put_id(extension_body,read_id(body,0));put(extension_body,le16(body,16),2);put(extension_body,inner.size(),4);put_bytes(extension_body,inner);
            objects.push_back(object(header_extension,extension_body));
            return;
        }
        objects.emplace_back(whole.begin(),whole.end());
    });
    if(!extension && (!metadata.empty() || !library.empty())){
        std::vector<std::uint8_t> inner;put_bytes(inner,metadata);put_bytes(inner,library);
        std::vector<std::uint8_t> extension_body;put_id(extension_body,header_extension_reserved);put(extension_body,6,2);put(extension_body,inner.size(),4);put_bytes(extension_body,inner);
        objects.push_back(object(header_extension,extension_body));
    }
    if(changes.attributes){
        if(auto bytes=description_object(stored,place);!bytes.empty())objects.push_back(std::move(bytes));
        if(auto bytes=extended_object(stored,place);!bytes.empty())objects.push_back(std::move(bytes));
    }
    if(changes.markers)if(auto bytes=marker_bytes(header);!bytes.empty())objects.push_back(std::move(bytes));
    if(changes.scripts)if(auto bytes=script_bytes(header);!bytes.empty())objects.push_back(std::move(bytes));
    if(changes.codecs)if(auto bytes=codec_bytes(header);!bytes.empty())objects.push_back(std::move(bytes));
    std::size_t size=30;for(const auto& o:objects)size+=o.size();
    std::size_t count=objects.size();
    if(target && target>=size+24){objects.push_back(object(padding_object,std::vector<std::uint8_t>(target-size-24,0)));size=target;++count;}
    if(count>UINT32_MAX)bad("ASF 標頭物件過多");
    std::vector<std::uint8_t> out;out.reserve(size);put_id(out,header_object);put(out,size,8);put(out,count,4);
    out.push_back(original[28]);out.push_back(original[29]); // Reserved1（0x01）、Reserved2（0x02）沿用原值
    for(const auto& o:objects)put_bytes(out,o);
    return out;
}
// 更新 Header Object 中 File Properties 的 File Size；Broadcast 旗標（Flags 位元 0）設定時該欄位無效，不更新。
inline void patch_file_size(std::vector<std::uint8_t>& header,std::uint64_t size){
    using namespace write_detail;
    for(std::size_t at=30;header.size()-at>=24;){
        const auto object_size=le(header,at+16,8);if(object_size<24 || object_size>header.size()-at)bad("ASF 物件大小無效");
        if(is(header,at,file_properties)){
            if(object_size<24+80)bad("ASF File Properties 截斷");
            if(le32(header,at+24+64)&1U)return;
            for(unsigned n=0;n<8;++n)header[at+40+n]=static_cast<std::uint8_t>(size>>(n*8));
            return;
        }
        at+=static_cast<std::size_t>(object_size);
    }
    bad("ASF 缺少 File Properties");
}
}
