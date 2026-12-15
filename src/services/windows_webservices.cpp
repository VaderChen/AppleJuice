// webservices.dll（Windows Web Services API，WWSAPI）：錯誤物件、堆積、URL、日期時間、XML 讀取器／寫入器、XML 緩衝區與節點位置。
// 入口全部是 WINAPI（被呼叫端清堆疊）。物件控制代碼是客體記憶體中 16 位元組區塊的位址，內容由宿主端的表保存；XML 模型與
// 文字／二進位編碼在 webservices_xml.hpp 與 webservices_codec.hpp。
// 設計決策（官方文件沒有規定的部分）：
// - 讀取器與寫入器的操作失敗後物件進入錯誤狀態，之後的操作回 WS_E_OBJECT_FAULTED，直到 WsSetInput／WsSetInputToBuffer
//   （寫入器為 WsSetOutput／WsSetOutputToBuffer）；參數錯誤（E_INVALIDARG）不改變狀態，屬性查詢不受錯誤狀態影響。
//   WsSetInput／WsSetOutput 以前（或寫入器的編碼為 NULL 時）讀寫操作回 WS_E_INVALID_OPERATION。
// - 建立時的屬性是預設值；WsSetInput／WsSetOutput 等傳入的屬性只套用到該次輸入（輸出）。
// - WsGetReaderNode 傳回的節點結構與字串在讀取器移動前有效（整塊配置在客體行程 heap，移動時釋放）；xmlns 屬性的 localName
//   與 value 為 NULL，預設命名空間的 prefix 是長度 0 的字串。WsGetNamespaceFromPrefix／WsGetPrefixFromNamespace 傳回的字串
//   同樣在讀取器（寫入器）移動前有效。
// - 內容讀取（WsReadChars、WsReadCharsUtf8、WsReadBytes、WsReadValue、WsReadQualifiedName）把目前位置起連續的文字與 CDATA 內容
//   收成一段（略過註解）。部分讀取時讀取器停在第一個文字節點，整段讀完才移到之後的元素、結束元素或 EOF；部分讀取期間換用另一種
//   讀取函式為 WS_E_INVALID_OPERATION。WsReadBytes 對 base64 文字（二進位位元組記錄）直接取位元組，其他文字依 base64 解碼。
// - WsReadStartAttribute 之後目前節點是屬性值的文字節點（值為空字串時直接是 EOF），WsReadNode 移到 EOF；xmlns 屬性的值是命名空間。
//   WsGetXmlAttribute 從目前元素往外層找 xml: 屬性（xml:lang、xml:space 等有繼承性）。
// - 串流輸入只在 WsFillReader 時呼叫讀取回呼：每次要求 STREAM_BUFFER_SIZE（或 minSize 需要的更多）位元組，讀到 0 位元組表示輸入
//   結束。串流輸出只在 WsFlushWriter 時呼叫寫入回呼，一次送出目前可送出的全部資料。回呼以同步方式呼叫（非同步內容為 NULL），
//   WsFillReader、WsFlushWriter、WsPullBytes 一律同步完成（不回 WS_S_ASYNC）。BUFFER_MAX_SIZE 預設不限制。
// - 二進位寫入器的動態字串回呼只對 dictionary 不是 NULL、也不是靜態字典的 WS_XML_STRING 呼叫（同一輸出期間每個字串一次），
//   對應 .NET 的 XmlDictionaryString；dictionary 為 NULL 的字串一律內嵌。
// - XML 緩衝區由建立它的 WS_HEAP 擁有，堆積重設或釋放時一併釋放；WS_XML_NODE_POSITION 的 node 是緩衝區內唯一的節點序號。
//   WsReadXmlBuffer 讀出的子樹會在最上層元素補上它使用、但宣告在子樹外的命名空間，讓緩衝區自成一份文件。
//   WsWriteXmlBuffer 保留元素原本的空元素形式；WsCopyNode 依 COMPRESS_EMPTY_ELEMENTS。寫入器在緩衝區中的位置是新節點要插在其前的
//   節點（WsSetOutputToBuffer 之後為 EOF，即附加在最後；位置為 BOF 時寫在文件開頭）。
// - WsReadStartElement／WsReadEndElement／WsReadToStartElement／WsReadArray 先略過 BOF、空白文字與註解；WsGetXmlAttribute 找不到時傳回 S_OK、NULL 與 0。
// - WsMoveReader／WsMoveWriter：元素的子節點包含它的結束元素，BOF 的子節點包含 EOF；NEXT_NODE／PREVIOUS_NODE 在同層移動，
//   CHILD_NODE 移到第一個子節點（空元素為其結束元素）。寫入器移動或設定位置時不能有未結束的元素（WS_E_INVALID_OPERATION）。
// - WS_DATETIME_FORMAT_LOCAL 的文字以目前的時區偏移換算（不依該時刻的日光節約規則）。
// - WsGetDictionary：WS_ENCODING_XML_BINARY_1 與 BINARY_SESSION_1 傳回 .NET Binary XML 的 487 個 SOAP 字串（MC-NBFS），其他編碼
//   傳回 NULL；字典配置在客體行程 heap，與行程同壽命，GUID 為本實作自訂的固定值。
// - WsCombineUrl：依 RFC 3986 第 5.2 節合併，基底必須是支援的配置（http、https、net.tcp、soap.udp、net.pipe）的絕對 URL；
//   WS_URL_FLAGS_NO_PATH_COLLAPSE 時不移除 . 與 .. 路徑段，ZERO_TERMINATE 時結果後加 NUL（不計入長度），ALLOW_HOST_WILDCARDS
//   允許主機為 + 或 *。WsDecodeUrl／WsEncodeUrl 採同樣的旗標語義；URL 的跳脫規則為一般 URI 規則的近似。
// - WsVerifyXmlNCName 依 XML 1.0 第五版的 NameStartChar／NameChar；WsTrimXmlWhitespace 去掉頭尾的空白、TAB、CR、LF。
// - WsPullBytes 立即反覆呼叫回呼直到傳回 0 位元組，內容依序寫成 base64 文字。
// - 尚未提供 MTOM 編碼（WS_E_NOT_SUPPORTED）。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "webservices_codec.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm {
namespace {
#include "webservices_dictionary.inc"
namespace wsx=wsxml;
constexpr std::uint32_t object_faulted=0x803d0001U;
using wsx::e_invalid_argument;using wsx::e_invalid_format;using wsx::e_invalid_operation;using wsx::e_quota_exceeded;
using wsx::e_out_of_memory;using wsx::e_not_supported;

// 客體結構的讀取。
struct Guest {
    GuestMemory& memory;bool x86;
    unsigned unit() const{return x86?4U:8U;}
    std::uint8_t bits() const{return x86?32:64;}
    std::uint64_t ptr(std::uint64_t at) const{return memory.load(GuestAddress{at},bits());}
    std::uint32_t u32(std::uint64_t at) const{return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));}
    std::uint64_t u64(std::uint64_t at) const{return memory.load(GuestAddress{at},64);}
    std::uint8_t u8(std::uint64_t at) const{return static_cast<std::uint8_t>(memory.load(GuestAddress{at},8));}
    std::uint16_t u16(std::uint64_t at) const{return static_cast<std::uint16_t>(memory.load(GuestAddress{at},16));}
    std::string bytes(std::uint64_t at,std::uint64_t n) const{
        if(n>(1ULL<<28) || (n && !at))wsx::fail(e_invalid_argument);
        std::string s(static_cast<std::size_t>(n),'\0');
        if(n)memory.read(GuestAddress{at},std::span(reinterpret_cast<std::uint8_t*>(s.data()),s.size()));
        return s;
    }
    void write(std::uint64_t at,std::string_view data) const{
        if(!data.empty())memory.write(GuestAddress{at},std::span(reinterpret_cast<const std::uint8_t*>(data.data()),data.size()));
    }
    // WS_XML_STRING｛length, bytes, dictionary, id｝
    std::optional<wsx::Name> name(std::uint64_t at) const{
        if(!at)return std::nullopt;
        wsx::Name n(bytes(ptr(at+unit()),u32(at)),ptr(at+2*unit()),0);
        if(n.dictionary)n.id=u32(at+3*unit());
        return n;
    }
    wsx::Name required(std::uint64_t at) const{auto n=name(at);if(!n)wsx::fail(e_invalid_argument);return std::move(*n);}
    // WS_STRING｛length, WCHAR*｝→ UTF-8
    std::u16string wide(std::uint64_t at) const{
        const auto length=u32(at);const auto chars=ptr(at+unit());
        if(length>(1U<<24) || (length && !chars))wsx::fail(e_invalid_argument);
        std::u16string s(length,u'\0');
        for(std::uint32_t i=0;i<length;++i)s[i]=static_cast<char16_t>(memory.load(GuestAddress{chars+2ULL*i},16));
        return s;
    }
    wsx::Text text(std::uint64_t at,int depth=0) const{
        using wsx::TextType;
        if(!at || depth>4)wsx::fail(e_invalid_argument);
        wsx::Text t;const auto type=u32(at);
        const auto raw16=[&](std::uint64_t from,TextType kind){t.type=kind;const auto b=bytes(from,16);std::memcpy(t.raw.data(),b.data(),16);};
        switch(type){
        case 1:t.type=TextType::utf8;t.utf8=required(at+unit());break; // WS_XML_UTF8_TEXT 內嵌 WS_XML_STRING
        case 2:{const auto n=u32(at+2*unit());if(n&1)wsx::fail(e_invalid_argument);t.type=TextType::utf16;t.bytes=bytes(ptr(at+unit()),n);break;}
        case 3:t.type=TextType::base64;t.bytes=bytes(ptr(at+unit()),u32(at+2*unit()));break;
        case 4:t.type=TextType::boolean;t.value=u32(at+4)!=0;break;
        case 5:t.type=TextType::int32;t.value=u32(at+4);break;
        case 6:t.type=TextType::int64;t.value=u64(at+8);break;
        case 7:t.type=TextType::uint64;t.value=u64(at+8);break;
        case 8:{t.type=TextType::float32;const auto v=u32(at+4);float f;std::memcpy(&f,&v,4);t.real=f;break;}
        case 9:{t.type=TextType::float64;const auto v=u64(at+8);std::memcpy(&t.real,&v,8);break;}
        case 10:raw16(at+8,TextType::decimal);break;
        case 11:raw16(at+4,TextType::guid);break;
        case 12:raw16(at+4,TextType::unique_id);break;
        case 13:t.type=TextType::datetime;t.value=u64(at+8);t.format=u32(at+16);
            if(t.value>wsx::max_datetime_ticks || t.format>2)wsx::fail(e_invalid_argument);break;
        case 14:t.type=TextType::timespan;t.value=u64(at+8);break;
        case 15:t.type=TextType::qname;t.prefix=name(ptr(at+unit())).value_or(wsx::Name{});t.local=required(ptr(at+2*unit()));
            t.ns=name(ptr(at+3*unit())).value_or(wsx::Name{});break;
        case 16:{
            t.type=TextType::list;const auto count=u32(at+4);const auto items=ptr(at+8);
            if(count>4096 || (count && !items))wsx::fail(e_invalid_argument);
            for(std::uint32_t i=0;i<count;++i)t.items.push_back(text(ptr(items+std::uint64_t{i}*unit()),depth+1));
            break;
        }
        default:wsx::fail(e_invalid_argument);
        }
        return t;
    }
    // WS_XML_NODE 與其衍生結構（WsWriteNode）
    wsx::Node node(std::uint64_t at) const{
        if(!at)wsx::fail(e_invalid_argument);
        const auto type=u32(at);wsx::Node n=wsx::Node::of(type);
        switch(type){
        case wsx::node_element:{
            n.prefix=name(ptr(at+unit())).value_or(wsx::Name{});n.local=required(ptr(at+2*unit()));
            n.ns=name(ptr(at+3*unit())).value_or(wsx::Name{});
            const auto count=u32(at+4*unit());const auto list=ptr(at+5*unit());
            if(count>65536 || (count && !list))wsx::fail(e_invalid_argument);
            for(std::uint32_t i=0;i<count;++i){
                const auto a=ptr(list+std::uint64_t{i}*unit());if(!a)wsx::fail(e_invalid_argument);
                wsx::Attribute attribute;attribute.single_quote=u8(a)!=0;attribute.xmlns=u8(a+1)!=0;
                attribute.prefix=name(ptr(a+unit())).value_or(wsx::Name{});attribute.ns=name(ptr(a+3*unit())).value_or(wsx::Name{});
                if(!attribute.xmlns){
                    attribute.local=required(ptr(a+2*unit()));
                    const auto value=ptr(a+4*unit());attribute.value=value?text(value):wsx::Text::from_utf8({});
                }
                n.attributes.push_back(std::move(attribute));
            }
            n.empty=u32(at+6*unit())!=0;
            break;
        }
        case wsx::node_text:n.text=text(ptr(at+unit()));break;
        case wsx::node_comment:n.text.type=wsx::TextType::utf8;n.text.utf8=required(at+unit());break;
        case wsx::node_end_element:case wsx::node_cdata:case wsx::node_end_cdata:case wsx::node_eof:case wsx::node_bof:break;
        default:wsx::fail(e_invalid_argument);
        }
        return n;
    }
};

// 二進位讀取器的字典：每次呼叫前更新 memory。
struct DictionaryView {
    GuestMemory* memory{};bool x86{};std::uint64_t static_dictionary{},dynamic_dictionary{},builtin{};
    std::optional<wsx::Name> lookup(bool dynamic,std::uint32_t id) const{
        const auto dictionary=dynamic?dynamic_dictionary:static_dictionary;
        if(!dictionary || !memory)return std::nullopt;
        if(dictionary==builtin){
            if(id>=std::size(binary_static_strings))return std::nullopt;
            return wsx::Name(std::string(binary_static_strings[id]),dictionary,id);
        }
        const Guest g{*memory,x86};const auto unit=g.unit();
        if(id>=g.u32(dictionary+16+unit))return std::nullopt;
        auto name=g.name(g.ptr(dictionary+16)+std::uint64_t{id}*4*unit);
        if(!name)return std::nullopt;
        name->dictionary=dictionary;name->id=id;return name;
    }
};

// 客體結構的組裝：位移與指標修正，配置後一次寫入。
struct Image {
    unsigned unit;std::vector<std::uint8_t> bytes;std::vector<std::pair<std::size_t,std::size_t>> fixups;
    std::size_t reserve(std::size_t size,std::size_t align){
        while(bytes.size()%align)bytes.push_back(0);
        const auto at=bytes.size();bytes.resize(at+std::max<std::size_t>(size,1));return at;
    }
    void put(std::size_t at,std::uint64_t v,unsigned size){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(v>>(8*i));}
    void link(std::size_t at,std::size_t target){fixups.emplace_back(at,target);}
    std::size_t data(std::string_view s){const auto at=reserve(s.size(),1);if(!s.empty())std::memcpy(bytes.data()+at,s.data(),s.size());return at;}
    void string_at(std::size_t at,const wsx::Name& n){
        put(at,n.bytes.size(),4);const auto text=data(n.bytes);link(at+unit,text);
        if(n.dictionary){put(at+2*unit,n.dictionary,unit);put(at+3*unit,n.id,4);}
    }
    std::size_t string(const wsx::Name& n){const auto at=reserve(4*unit,unit);string_at(at,n);return at;}
    std::size_t text(const wsx::Text& t){
        using wsx::TextType;
        std::size_t at=0;
        switch(t.type){
        case TextType::utf8:at=reserve(5*unit,unit);put(at,1,4);string_at(at+unit,t.utf8);break;
        case TextType::utf16:case TextType::base64:{
            at=reserve(3*unit,unit);put(at,t.type==TextType::utf16?2:3,4);const auto b=data(t.bytes);link(at+unit,b);put(at+2*unit,t.bytes.size(),4);break;
        }
        case TextType::boolean:at=reserve(8,4);put(at,4,4);put(at+4,t.value?1:0,4);break;
        case TextType::int32:at=reserve(8,4);put(at,5,4);put(at+4,t.value,4);break;
        case TextType::int64:case TextType::uint64:at=reserve(16,8);put(at,t.type==TextType::int64?6:7,4);put(at+8,t.value,8);break;
        case TextType::float32:{at=reserve(8,4);put(at,8,4);const float f=static_cast<float>(t.real);std::uint32_t v;std::memcpy(&v,&f,4);put(at+4,v,4);break;}
        case TextType::float64:{at=reserve(16,8);put(at,9,4);std::uint64_t v;std::memcpy(&v,&t.real,8);put(at+8,v,8);break;}
        case TextType::decimal:at=reserve(24,8);put(at,10,4);std::memcpy(bytes.data()+at+8,t.raw.data(),16);break;
        case TextType::guid:case TextType::unique_id:at=reserve(20,4);put(at,t.type==TextType::guid?11:12,4);std::memcpy(bytes.data()+at+4,t.raw.data(),16);break;
        case TextType::datetime:at=reserve(24,8);put(at,13,4);put(at+8,t.value,8);put(at+16,t.format,4);break;
        case TextType::timespan:at=reserve(16,8);put(at,14,4);put(at+8,t.value,8);break;
        case TextType::qname:{
            at=reserve(4*unit,unit);put(at,15,4);
            const auto p=string(t.prefix),l=string(t.local),n=string(t.ns);link(at+unit,p);link(at+2*unit,l);link(at+3*unit,n);break;
        }
        case TextType::list:{
            at=reserve(x86()?12:16,unit);put(at,16,4);put(at+4,t.items.size(),4);
            if(!t.items.empty()){
                const auto list=reserve(t.items.size()*unit,unit);link(at+8,list);
                for(std::size_t i=0;i<t.items.size();++i){const auto item=text(t.items[i]);link(list+i*unit,item);}
            }
            break;
        }
        }
        return at;
    }
    std::size_t node(const wsx::Node& n){
        std::size_t at=0;
        switch(n.type){
        case wsx::node_element:{
            at=reserve(7*unit,unit);put(at,wsx::node_element,4);
            const auto p=string(n.prefix),l=string(n.local),s=string(n.ns);link(at+unit,p);link(at+2*unit,l);link(at+3*unit,s);
            put(at+4*unit,n.attributes.size(),4);put(at+6*unit,n.empty?1:0,4);
            if(!n.attributes.empty()){
                const auto list=reserve(n.attributes.size()*unit,unit);link(at+5*unit,list);
                for(std::size_t i=0;i<n.attributes.size();++i){
                    const auto& a=n.attributes[i];const auto item=reserve(5*unit,unit);
                    put(item,a.single_quote?1:0,1);put(item+1,a.xmlns?1:0,1);
                    const auto ap=string(a.prefix);link(item+unit,ap);const auto an=string(a.ns);link(item+3*unit,an);
                    if(!a.xmlns){const auto al=string(a.local);link(item+2*unit,al);const auto av=text(a.value);link(item+4*unit,av);}
                    link(list+i*unit,item);
                }
            }
            break;
        }
        case wsx::node_text:{at=reserve(2*unit,unit);put(at,wsx::node_text,4);const auto t=text(n.text);link(at+unit,t);break;}
        case wsx::node_comment:at=reserve(5*unit,unit);put(at,wsx::node_comment,4);string_at(at+unit,n.text.utf8);break;
        default:at=reserve(4,4);put(at,n.type,4);break;
        }
        return at;
    }
    bool x86() const{return unit==4;}
};

std::uint32_t value_size(std::uint32_t type){
    static constexpr std::uint32_t sizes[]{4,1,2,4,8,1,2,4,8,4,8,16,16,8,16,36};
    if(type>=std::size(sizes))wsx::fail(e_invalid_argument);
    return sizes[type];
}
// WS_VALUE_TYPE 的值 → 文字
wsx::Text value_text(const Guest& g,std::uint32_t type,std::uint64_t at){
    using wsx::TextType;
    wsx::Text t;
    const auto sign=[&](unsigned size){const auto v=g.memory.load(GuestAddress{at},static_cast<std::uint8_t>(size*8));
        const auto shift=64-size*8;return static_cast<std::int64_t>(v<<shift)>>shift;};
    switch(type){
    case 0:t.type=TextType::boolean;t.value=g.u32(at)!=0;break;
    case 1:case 2:case 3:t.type=TextType::int32;t.value=static_cast<std::uint32_t>(sign(value_size(type)));break;
    case 4:t.type=TextType::int64;t.value=g.u64(at);break;
    case 5:case 6:case 7:case 8:t.type=TextType::uint64;t.value=g.memory.load(GuestAddress{at},static_cast<std::uint8_t>(value_size(type)*8));break;
    case 9:{t.type=TextType::float32;const auto v=g.u32(at);float f;std::memcpy(&f,&v,4);t.real=f;break;}
    case 10:{t.type=TextType::float64;const auto v=g.u64(at);std::memcpy(&t.real,&v,8);break;}
    case 11:{t.type=TextType::decimal;const auto b=g.bytes(at,16);std::memcpy(t.raw.data(),b.data(),16);break;}
    case 12:t.type=TextType::datetime;t.value=g.u64(at);t.format=g.u32(at+8);
        if(t.value>wsx::max_datetime_ticks || t.format>2)wsx::fail(e_invalid_argument);break;
    case 13:t.type=TextType::timespan;t.value=g.u64(at);break;
    case 14:{t.type=TextType::guid;const auto b=g.bytes(at,16);std::memcpy(t.raw.data(),b.data(),16);break;}
    case 15:{
        wsx::Duration v;v.negative=g.u32(at)!=0;v.years=g.u32(at+4);v.months=g.u32(at+8);v.days=g.u32(at+12);v.hours=g.u32(at+16);
        v.minutes=g.u32(at+20);v.seconds=g.u32(at+24);v.milliseconds=g.u32(at+28);v.ticks=g.u32(at+32);
        if(v.milliseconds>=1000 || v.ticks>=10000)wsx::fail(e_invalid_argument);
        t=wsx::Text::from_utf8(wsx::format_duration(v));break;
    }
    default:wsx::fail(e_invalid_argument);
    }
    return t;
}
// 文字 → WS_VALUE_TYPE 的值（依 WsReadValue 的文法）
void store_value(const Guest& g,std::uint32_t type,std::uint64_t at,std::string_view text){
    const auto put=[&](std::uint64_t v,unsigned size){g.memory.store(GuestAddress{at},static_cast<std::uint8_t>(size*8),v);};
    switch(type){
    case 0:put(wsx::parse_bool(text)?1:0,4);break;
    case 1:put(static_cast<std::uint64_t>(wsx::parse_signed(text,INT8_MIN,INT8_MAX)),1);break;
    case 2:put(static_cast<std::uint64_t>(wsx::parse_signed(text,INT16_MIN,INT16_MAX)),2);break;
    case 3:put(static_cast<std::uint64_t>(wsx::parse_signed(text,INT32_MIN,INT32_MAX)),4);break;
    case 4:put(static_cast<std::uint64_t>(wsx::parse_signed(text,INT64_MIN,INT64_MAX)),8);break;
    case 5:put(wsx::parse_unsigned(text,UINT8_MAX),1);break;
    case 6:put(wsx::parse_unsigned(text,UINT16_MAX),2);break;
    case 7:put(wsx::parse_unsigned(text,UINT32_MAX),4);break;
    case 8:put(wsx::parse_unsigned(text,UINT64_MAX),8);break;
    case 9:{const float f=static_cast<float>(wsx::parse_real(text,true));std::uint32_t v;std::memcpy(&v,&f,4);put(v,4);break;}
    case 10:{const double f=wsx::parse_real(text,false);std::uint64_t v;std::memcpy(&v,&f,8);put(v,8);break;}
    case 11:{const auto d=wsx::parse_decimal(text);g.write(at,std::string_view(reinterpret_cast<const char*>(d.data()),16));break;}
    case 12:{const auto v=wsx::parse_datetime(text);put(v.ticks,8);g.memory.store(GuestAddress{at+8},32,v.format);g.memory.store(GuestAddress{at+12},32,0);break;}
    case 13:put(static_cast<std::uint64_t>(wsx::parse_timespan(text)),8);break;
    case 14:{const auto v=wsx::parse_guid(text);if(!v)wsx::fail(e_invalid_format);g.write(at,std::string_view(reinterpret_cast<const char*>(v->data()),16));break;}
    case 15:{
        const auto v=wsx::parse_duration(text);
        const std::array<std::uint32_t,9> fields{v.negative?1U:0U,v.years,v.months,v.days,v.hours,v.minutes,v.seconds,v.milliseconds,v.ticks};
        for(std::size_t i=0;i<fields.size();++i)g.memory.store(GuestAddress{at+4*i},32,fields[i]);
        break;
    }
    default:wsx::fail(e_invalid_argument);
    }
}

// XML 1.0 第五版的 NameStartChar／NameChar（不含冒號）。
bool name_start(std::uint32_t c){
    return (c>='A' && c<='Z') || c=='_' || (c>='a' && c<='z') || (c>=0xC0 && c<=0xD6) || (c>=0xD8 && c<=0xF6) || (c>=0xF8 && c<=0x2FF) ||
           (c>=0x370 && c<=0x37D) || (c>=0x37F && c<=0x1FFF) || (c>=0x200C && c<=0x200D) || (c>=0x2070 && c<=0x218F) ||
           (c>=0x2C00 && c<=0x2FEF) || (c>=0x3001 && c<=0xD7FF) || (c>=0xF900 && c<=0xFDCF) || (c>=0xFDF0 && c<=0xFFFD) ||
           (c>=0x10000 && c<=0xEFFFF);
}
bool name_char(std::uint32_t c){
    return name_start(c) || c=='-' || c=='.' || (c>='0' && c<='9') || c==0xB7 || (c>=0x300 && c<=0x36F) || (c>=0x203F && c<=0x2040);
}

// RFC 3986 第 5.2.4 節：移除 . 與 .. 路徑段。
std::u16string remove_dots(std::u16string_view path){
    std::u16string input(path),output;
    while(!input.empty()){
        if(input.starts_with(u"../"))input.erase(0,3);
        else if(input.starts_with(u"./"))input.erase(0,2);
        else if(input.starts_with(u"/./"))input.erase(0,2);
        else if(input==u"/.")input=u"/";
        else if(input.starts_with(u"/../") || input==u"/.."){
            input=input==u"/.."?u"/":input.substr(3);
            const auto slash=output.rfind(u'/');output.erase(slash==std::u16string::npos?0:slash);
        }else if(input==u"." || input==u".."){input.clear();}
        else{
            const auto next=input.find(u'/',1);
            output+=input.substr(0,next);input.erase(0,next==std::u16string::npos?input.size():next);
        }
    }
    return output;
}
struct UrlParts {std::u16string scheme,authority,path,query,fragment;bool has_scheme{},has_authority{},has_query{},has_fragment{};};
UrlParts split_url(std::u16string_view url){
    UrlParts u;std::size_t at=0;
    const auto colon=url.find(u':');const auto stop=url.find_first_of(u"/?#");
    if(colon!=std::u16string_view::npos && colon && (stop==std::u16string_view::npos || colon<stop)){
        bool valid=true;
        for(std::size_t i=0;i<colon;++i){const auto c=url[i];if(!((c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || (i && ((c>=u'0' && c<=u'9') || c==u'+' || c==u'-' || c==u'.'))))valid=false;}
        if(valid){u.has_scheme=true;u.scheme=url.substr(0,colon);for(auto& c:u.scheme)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);at=colon+1;}
    }
    if(url.substr(at).starts_with(u"//")){
        u.has_authority=true;at+=2;const auto end=url.find_first_of(u"/?#",at);
        u.authority=url.substr(at,end==std::u16string_view::npos?std::u16string_view::npos:end-at);at=end==std::u16string_view::npos?url.size():end;
    }
    const auto path_end=url.find_first_of(u"?#",at);
    u.path=url.substr(at,path_end==std::u16string_view::npos?std::u16string_view::npos:path_end-at);at=path_end==std::u16string_view::npos?url.size():path_end;
    if(at<url.size() && url[at]==u'?'){
        u.has_query=true;const auto end=url.find(u'#',at);
        u.query=url.substr(at+1,end==std::u16string_view::npos?std::u16string_view::npos:end-at-1);at=end==std::u16string_view::npos?url.size():end;
    }
    if(at<url.size() && url[at]==u'#'){u.has_fragment=true;u.fragment=url.substr(at+1);}
    return u;
}
constexpr std::array<std::pair<std::u16string_view,std::uint16_t>,5> url_schemes{{{u"http",80},{u"https",443},{u"net.tcp",808},{u"soap.udp",3702},{u"net.pipe",0}}};

// WS_FAULT 的宿主端表示（錯誤物件的 WS_FAULT_ERROR_PROPERTY_FAULT 與型別序列化共用）。
struct FaultCode {wsx::Name local,ns;};
struct FaultData {
    std::vector<FaultCode> codes;                                  // 第一個為最外層代碼，其後依序為子代碼
    std::vector<std::pair<std::u16string,std::u16string>> reasons; // (text, lang)
    std::u16string actor,node;
    std::optional<std::vector<wsx::Node>> detail;                  // detail 緩衝區的節點（根元素為 detail 元素）
};
} // namespace

struct WebServicesState {
    struct Error {
        std::vector<std::pair<std::uint64_t,std::uint32_t>> strings;std::uint32_t code{};std::uint16_t language{0x0409};
        // WS_FAULT_ERROR_PROPERTY：FAULT／ACTION／HEADER。取回的結構由錯誤物件擁有（快取到設定變更、重設或釋放為止）。
        std::optional<FaultData> fault;std::optional<std::string> action;std::optional<std::vector<wsx::Node>> header;
        std::uint64_t fault_block{},fault_detail{},action_block{},header_buffer{};
    };
    struct Heap {std::uint64_t maximum{},trim{},used{};std::vector<std::uint64_t> blocks,buffers;};
    struct XmlBuffer {std::uint64_t heap{};std::unique_ptr<wsx::Buffer> data;};
    struct ReaderConfig {
        wsx::Limits limits{};bool read_declaration{true},invalid_references{};
        std::uint32_t utf8_trim{4096},stream_buffer{4096},mime_root{65536},mime_headers{256},mime_parts{4096};
    };
    struct WriterConfig {
        wsx::WriterSettings settings{};bool declaration{},invalid_references{};
        std::uint32_t indent{},trim{4096},max_buffer{0xFFFFFFFFU},mime_buffer{65536},initial_length{};std::uint64_t initial_bytes{};
    };
    struct Reader {
        ReaderConfig created,active;
        enum class Input {unset,empty,encoded,buffer} input{Input::unset};
        std::unique_ptr<wsx::Source> source;bool stream{};std::uint64_t read_callback{},read_state{};
        std::shared_ptr<DictionaryView> dictionaries;
        wsx::Node current=wsx::Node::of(wsx::node_bof);std::deque<wsx::Node> ahead;
        wsx::Scope scope;std::vector<std::vector<wsx::Attribute>> xml_attributes;
        std::uint64_t buffer{},position{};
        std::optional<std::uint32_t> attribute;wsx::Node attribute_node;
        std::optional<wsx::Scope> attribute_scope; // 屬性模式下 QName 的解析範圍（型別回呼；WsReadStartAttribute 為空，沿用元素位置）
        struct Content {int mode{};std::string data;std::size_t offset{},nodes{};bool partial{};} content;
        bool faulted{};std::uint64_t node_block{};std::vector<std::uint64_t> temporary;
    };
    struct Writer {
        WriterConfig created,active;
        enum class Output {unset,encoded,buffer} output{Output::unset};
        std::uint32_t encoding{};std::unique_ptr<wsx::Encoder> encoder;wsx::Writer core;
        bool stream{};std::uint64_t write_callback{},write_state{};
        std::uint64_t dynamic_callback{};std::uint64_t dynamic_state{};std::set<std::string,std::less<>> asked;
        std::uint64_t buffer{};bool faulted{};std::uint64_t bytes_block{},flushed{};std::vector<std::uint64_t> temporary;
    };
    // WS_MESSAGE（webservices_messages.inc）
    struct Message {
        std::uint32_t envelope{},addressing{},state{1},max_headers{64},protection{1},body_depth{};
        std::uint64_t heap{},header_buffer{},header_node{},reader{},writer{},done_callback{},done_state{};
        bool addressed{},fault{};
        std::set<std::uint64_t> understood;                            // 以 WsGetHeader／WsGetCustomHeader 讀過的標頭節點（mustUnderstand）
        std::map<std::uint32_t,std::string> transport;                 // TRANSPORT 定址的 Action（1）與 To（2）
        std::vector<std::pair<std::string,std::string>> mapped;       // 對應標頭（名稱、文字值）
        std::optional<std::u16string> username;std::optional<std::string> certificate;std::optional<std::vector<wsx::Node>> saml;
        ReaderConfig reader_config;WriterConfig writer_config;          // 建立時的 XML_READER／XML_WRITER_PROPERTIES
    };
    // WS_CHANNEL（webservices_channels.inc）
    struct Channel {
        std::uint32_t type{},binding{},state{},encoding{5},envelope{2},addressing{2};
        // 屬性
        std::uint32_t max_buffered{65536},max_start{16384},max_flush{65536},max_dictionary{2048},callback_model{1},ip_version{3};
        std::uint64_t max_streamed{4194304};
        std::array<std::uint32_t,6> timeouts{0xFFFFFFFFU,30000,30000,30000,30000,30000};std::uint32_t explicit_timeouts{};
        bool enable_timeouts{true};std::uint32_t transfer{},multicast_interface{},multicast_hops{1};
        bool no_delay{},keep_alives{};std::uint32_t keep_alive_time{7200000},keep_alive_interval{1000},max_connections{100},trim{65536};
        std::uint32_t cookie_mode{2},proxy_mode{1},max_header_buffer{65536},certificate_ignore{},protection{1};
        std::u16string proxy_servers,proxy_bypass;std::vector<std::string> request_headers,response_headers;
        bool redirect{},faults_as_errors{true},unsecured_faults{},disable_revocation{},ssl{};
        std::uint64_t redirect_callback{},redirect_state{};
        // CUSTOM 綁定
        std::array<std::uint64_t,14> custom{};std::uint64_t custom_instance{},custom_parameters{};std::uint32_t custom_parameters_size{};
        // 開啟後
        std::u16string url;std::optional<std::vector<wsx::Node>> address_headers;std::uint64_t remote_address_block{};
        bool shut_down{},remote_ended{},received{};std::string peer,remote_sockaddr;
        std::vector<std::string> dictionary;std::uint64_t dictionary_bytes{}; // MC-NBFS 工作階段字典（收到的動態字串）
        std::uint64_t writer{},reader{},writing{},reading{};                  // 進行中的訊息與內部讀寫器
        // HTTP（winhttp 控制代碼）
        std::uint64_t session{},connection{},request{};std::u16string connection_host,request_url;std::uint16_t connection_port{};
        bool request_pending{};std::string pending_headers,pending_body;std::uint32_t redirects{};
        // TCP／UDP（ws2_32）
        std::uint64_t socket{};bool has_socket{},winsock{};std::string inbound;
        std::uint32_t applied_send{},applied_receive{};bool applied_nodelay{};
        // 命名管道（kernel32 控制代碼；有值時取代 socket）
        std::uint64_t pipe{};
        // 接聽器接受的伺服器端通道（webservices_listeners.inc）
        bool server{},shared_socket{};std::uint64_t listener{},transport_url_block{};std::u16string transport_url;
        bool http_pending{},responded{};std::string http_body;std::vector<std::pair<std::string,std::string>> http_headers;
        std::uint32_t connection_id{};
        bool sending{},receiving{}; // 傳輸送出／接收進行中
        std::uint64_t accept_pipe{}; // 接受中等候連線的管道實例（屬於接聽器的 accepting_pipes，中止時關閉以喚醒等待）
        std::uint64_t generation{};  // WsAbortChannel／WsResetChannel 遞增：進行中的傳輸協程據此辨認通道已被中止或重設後重新開啟
    };
    // WS_LISTENER（webservices_listeners.inc）
    struct Listener {
        std::uint32_t type{},binding{},state{},backlog{0x7FFFFFFFU},ip_version{3},callback_model{1};
        std::uint32_t connect_timeout{60000},close_timeout{60000},to_matching{0x1FU|0x20U|0x80U},url_matching{0x1FU|0x20U|0x80U};
        std::vector<std::uint32_t> multicast_interfaces;bool multicast_loopback{},is_multicast{};
        std::vector<std::string> disallowed_agents;                  // 小寫
        std::array<std::uint64_t,10> custom{};std::uint64_t custom_instance{};
        std::u16string url,path,pipe;
        std::uint64_t socket{},pending_pipe{};bool has_socket{},winsock{};std::uint32_t family{},connections{};
        std::set<std::uint64_t> accepting_pipes; // 各 WsAcceptChannel 正在等候連線的管道實例（獨占，關閉接聽器時一併關閉）
    };
    // WS_SERVICE_PROXY（webservices_proxy.inc）
    struct Proxy {
        std::uint64_t channel{};std::uint32_t state{},call_timeout{30000},max_pending{100},close_timeout{5000},pending{};
        std::uint16_t max_pool{5},lang{};bool lang_set{};
        std::uint64_t message_properties{};std::uint32_t message_property_count{};std::vector<std::uint64_t> blocks;
        bool calling{};std::uint64_t call_event{}; // 進行中的 WsCall（同一代理的呼叫依序進行）與等候用的事件
        std::uint64_t generation{};                // WsAbortServiceProxy／WsResetServiceProxy 遞增（辨認被中止的開啟）
    };
    std::map<std::uint64_t,Error> errors;std::map<std::uint64_t,Heap> heaps;std::map<std::uint64_t,XmlBuffer> buffers;
    std::map<std::uint64_t,Reader> readers;std::map<std::uint64_t,Writer> writers;std::map<std::uint64_t,Message> messages;
    std::map<std::uint64_t,Channel> channels;std::map<std::uint64_t,Listener> listeners;std::map<std::uint64_t,Proxy> proxies;
    std::uint64_t dictionary{},node_counter{}; // node_counter：所有 XML 緩衝區共用的節點序號（32 位元客體不超過 32 位元）
    std::map<std::string,std::uint32_t,std::less<>> pending_session; // WsWriteXmlBufferToBytes 先以動態字串回呼取得的 ID
    std::string pending_bytes;std::uint32_t pending_failure{};       // WsPullBytes 收集的內容
    std::vector<std::uint64_t> garbage;                              // 本次呼叫結束時釋放的客體區塊
};

namespace {
using State=WebServicesState;
using Reader=WebServicesState::Reader;
using Writer=WebServicesState::Writer;
using It=wsx::Buffer::iterator;

const wsx::Node& eof_node(){static const wsx::Node n=wsx::Node::of(wsx::node_eof);return n;}
wsx::Buffer* buffer_of(State& st,std::uint64_t handle){
    const auto found=st.buffers.find(handle);
    return found==st.buffers.end()?nullptr:found->second.data.get();
}
wsx::Buffer& require_buffer(State& st,std::uint64_t handle){auto* b=buffer_of(st,handle);if(!b)wsx::fail(e_invalid_operation);return *b;}
It buffer_node(wsx::Buffer& b,std::uint64_t id){const auto it=b.find(id);if(!it)wsx::fail(e_invalid_operation);return *it;}

// ---- XML 緩衝區的節點關係 ----
It matching_start(wsx::Buffer& b,It end){
    const auto close=end->node.type;const auto open=close==wsx::node_end_element?wsx::node_element:wsx::node_cdata;
    int depth=0;
    for(auto it=end;it!=b.bof();){
        --it;
        if(it->node.type==close)++depth;
        else if(it->node.type==open){if(!depth)return it;--depth;}
    }
    return b.bof();
}
It parent_of(wsx::Buffer& b,It n){
    if(n->node.type==wsx::node_end_element || n->node.type==wsx::node_end_cdata)return matching_start(b,n);
    if(n->node.type==wsx::node_eof || n->node.type==wsx::node_bof)return b.bof();
    return b.parent(n);
}
std::optional<It> first_child(wsx::Buffer&,It p){
    if(p->node.type!=wsx::node_bof && p->node.type!=wsx::node_element && p->node.type!=wsx::node_cdata)return std::nullopt;
    return std::next(p);
}
std::optional<It> next_sibling(wsx::Buffer& b,It n){
    const auto t=n->node.type;
    if(t==wsx::node_end_element || t==wsx::node_end_cdata || t==wsx::node_eof || t==wsx::node_bof)return std::nullopt;
    return std::next(b.closing(n)); // 未結束的元素：closing 為 EOF 前的最後一個節點，結果最多到 EOF
}
std::optional<It> prev_sibling(wsx::Buffer& b,It n){
    if(n->node.type==wsx::node_bof)return std::nullopt;
    const auto parent=parent_of(b,n);
    if(n==std::next(parent))return std::nullopt;
    const auto previous=std::prev(n);
    if(previous->node.type==wsx::node_end_element || previous->node.type==wsx::node_end_cdata)return matching_start(b,previous);
    return previous;
}
// WS_MOVE_TO
std::optional<It> buffer_move(wsx::Buffer& b,It from,std::uint32_t to){
    const auto element=[&](std::optional<It> it,bool forward)->std::optional<It>{
        while(it && (*it)->node.type!=wsx::node_element)it=forward?next_sibling(b,*it):prev_sibling(b,*it);
        return it;};
    switch(to){
    case 0:return element(first_child(b,b.bof()),true);
    case 1:return element(next_sibling(b,from),true);
    case 2:return element(prev_sibling(b,from),false);
    case 3:if(from->node.type!=wsx::node_element)return std::nullopt;return element(first_child(b,from),true);
    case 4:if(from->node.type!=wsx::node_element)return std::nullopt;return b.match(from);
    case 5:{auto p=parent_of(b,from);while(p->node.type==wsx::node_cdata)p=parent_of(b,p);if(p->node.type!=wsx::node_element)return std::nullopt;return p;}
    case 6:return next_sibling(b,from);
    case 7:return prev_sibling(b,from);
    case 8:if(from->node.type==wsx::node_bof)return std::nullopt;return first_child(b,parent_of(b,from));
    case 9:return b.bof();
    case 10:return b.eof();
    case 11:return first_child(b,from);
    default:wsx::fail(e_invalid_argument);
    }
}
// 位置的命名空間範圍：祖先元素的宣告，位置本身是元素時加上它自己的宣告。
wsx::Scope buffer_scope(wsx::Buffer& b,It n,bool include_self){
    auto scope=b.scope_before(n);
    if(include_self && n->node.type==wsx::node_element){
        scope.open();
        for(const auto& a:n->node.attributes)if(a.xmlns)scope.bindings.push_back({a.prefix.bytes,a.ns});
    }
    return scope;
}
bool root_has_element(wsx::Buffer& b){
    for(auto it=std::next(b.bof());it!=b.eof();it=std::next(b.closing(it)))if(it->node.type==wsx::node_element)return true;
    return false;
}

// ---- 讀取器 ----
void retire(State& st,std::uint64_t& block){if(block){st.garbage.push_back(block);block=0;}}
void moved(State& st,Reader& r){
    retire(st,r.node_block);
    for(const auto t:r.temporary)st.garbage.push_back(t);
    r.temporary.clear();r.content={};
}
const wsx::Node& current(State& st,Reader& r){
    if(r.attribute)return r.attribute_node;
    switch(r.input){
    case Reader::Input::empty:return eof_node();
    case Reader::Input::encoded:return r.current;
    case Reader::Input::buffer:return buffer_node(require_buffer(st,r.buffer),r.position)->node;
    default:wsx::fail(e_invalid_operation);
    }
}
void enter_element(Reader& r,const wsx::Node& n){
    r.scope.open();std::vector<wsx::Attribute> xml;
    for(const auto& a:n.attributes){
        if(a.xmlns)r.scope.bindings.push_back({a.prefix.bytes,a.ns});
        else if(a.ns.bytes==wsx::xml_namespace)xml.push_back(a);
    }
    r.xml_attributes.push_back(std::move(xml));
}
void advance(State& st,Reader& r){
    moved(st,r);
    if(r.attribute){r.attribute_node=wsx::Node::of(wsx::node_eof);return;}
    switch(r.input){
    case Reader::Input::empty:return;
    case Reader::Input::encoded:
        if(r.current.type==wsx::node_eof)return;
        if(r.current.type==wsx::node_end_element){r.scope.close();if(!r.xml_attributes.empty())r.xml_attributes.pop_back();}
        if(!r.ahead.empty()){r.current=std::move(r.ahead.front());r.ahead.pop_front();}
        else r.current=r.source->next();
        if(r.current.type==wsx::node_element)enter_element(r,r.current);
        return;
    case Reader::Input::buffer:{
        auto& b=require_buffer(st,r.buffer);const auto it=buffer_node(b,r.position);
        if(it->node.type!=wsx::node_eof)r.position=std::next(it)->id;
        return;
    }
    default:wsx::fail(e_invalid_operation);
    }
}
// 目前節點之後第 i 個節點（i ≥ 1），不移動讀取器。
const wsx::Node& peek(State& st,Reader& r,std::size_t i){
    if(r.attribute)return eof_node();
    switch(r.input){
    case Reader::Input::encoded:
        if(r.current.type==wsx::node_eof)return eof_node();
        while(r.ahead.size()<i){
            if(!r.ahead.empty() && r.ahead.back().type==wsx::node_eof)return eof_node();
            r.ahead.push_back(r.source->next());
        }
        return r.ahead[i-1];
    case Reader::Input::buffer:{
        auto& b=require_buffer(st,r.buffer);auto it=buffer_node(b,r.position);
        for(std::size_t k=0;k<i && it->node.type!=wsx::node_eof;++k)++it;
        return it->node;
    }
    default:return eof_node();
    }
}
wsx::Scope reader_scope(State& st,Reader& r){
    if(r.attribute && r.attribute_scope)return *r.attribute_scope;
    switch(r.input){
    case Reader::Input::encoded:return r.scope;
    case Reader::Input::buffer:{auto& b=require_buffer(st,r.buffer);return buffer_scope(b,buffer_node(b,r.position),true);}
    default:return {};
    }
}
// partial：串流輸入尚未完整，這段內容之後的節點還沒收到（例如 RAW 串流）。
struct Run {std::vector<const wsx::Text*> pieces;std::size_t nodes{};bool partial{};};
Run content_run(State& st,Reader& r){
    Run run;
    for(std::size_t i=0;;++i){
        const wsx::Node* next=nullptr;
        if(!i)next=&current(st,r);
        else try{next=&peek(st,r,i);}
        catch(const wsxml::Failure& f){
            if(f.code!=e_quota_exceeded || run.pieces.empty() || r.input!=Reader::Input::encoded || !r.source || r.source->complete())throw;
            run.partial=true;break;
        }
        const auto& n=*next;
        if(n.type==wsx::node_text)run.pieces.push_back(&n.text);
        else if(n.type!=wsx::node_comment && n.type!=wsx::node_cdata && n.type!=wsx::node_end_cdata)break;
        run.nodes=i+1;
        if(run.nodes>(1U<<20))wsx::fail(e_quota_exceeded);
    }
    return run;
}
std::string run_text(const Run& run,std::int64_t bias){std::string s;for(const auto* t:run.pieces)s+=wsx::text_string(*t,bias);return s;}
std::string run_bytes(const Run& run,std::int64_t bias){
    if(std::all_of(run.pieces.begin(),run.pieces.end(),[](const wsx::Text* t){return t->type==wsx::TextType::base64;})){
        std::string s;for(const auto* t:run.pieces)s+=t->bytes;return s;
    }
    auto decoded=wsx::base64_decode(run_text(run,bias));if(!decoded)wsx::fail(e_invalid_format);
    return std::move(*decoded);
}
void skip(State& st,Reader& r,std::size_t nodes){for(std::size_t i=0;i<nodes;++i)advance(st,r);}
// 部分讀取：mode 1＝UTF-16LE、2＝UTF-8、3＝位元組。
std::string take(State& st,Reader& r,int mode,std::uint64_t max_bytes,std::int64_t bias){
    if(!r.content.mode){
        const auto run=content_run(st,r);
        std::string data=mode==3?run_bytes(run,bias):run_text(run,bias);
        if(mode==1)data=wsx::utf8_to_utf16le(data);
        if(run.partial && data.empty())wsx::fail(e_quota_exceeded); // 串流中還沒有可讀的內容：先呼叫 WsFillReader
        r.content.data=std::move(data);r.content.mode=mode;r.content.offset=0;r.content.nodes=run.nodes;r.content.partial=run.partial;
    }else if(r.content.mode!=mode)wsx::fail(e_invalid_operation);
    auto& c=r.content;
    auto n=static_cast<std::size_t>(std::min<std::uint64_t>(c.data.size()-c.offset,max_bytes));
    if(mode==1)n&=~std::size_t{1};
    std::string out=c.data.substr(c.offset,n);c.offset+=n;
    if(c.offset>=c.data.size() && (n || c.data.empty())){
        const auto nodes=c.nodes;const bool partial=c.partial;r.content={};
        if(!partial)skip(st,r,nodes);
        else{skip(st,r,nodes-1);moved(st,r);r.current=wsx::Node::of(wsx::node_text);} // 已讀完的部分換成空文字，後續資料接在其後
    }
    return out;
}
void skip_space(State& st,Reader& r,bool comments){
    for(;;){
        const auto& n=current(st,r);
        if(n.type==wsx::node_bof || (n.type==wsx::node_text && wsx::text_is_space(n.text)) || (comments && n.type==wsx::node_comment)){advance(st,r);continue;}
        return;
    }
}
// WsReadXmlBuffer／WsCopyNode：目前節點（元素的整個子樹、BOF 的整份文件、其他單一節點）的節點數。
std::size_t subtree_size(State& st,Reader& r){
    const auto type=current(st,r).type;
    if(type==wsx::node_bof){
        std::size_t i=1;while(peek(st,r,i).type!=wsx::node_eof)++i;
        return i;   // BOF 與其後的全部內容（不含 EOF）
    }
    if(type!=wsx::node_element)return 1;
    std::size_t depth=1,i=1;
    for(;depth;++i){
        const auto t=peek(st,r,i).type;
        if(t==wsx::node_element)++depth;else if(t==wsx::node_end_element)--depth;else if(t==wsx::node_eof)wsx::fail(e_invalid_format);
    }
    return i;
}
// 讓節點序列自成一份文件：最上層元素補上它的子樹使用、但宣告在外的命名空間。
void close_namespaces(std::vector<wsx::Node>& nodes,const wsx::Scope& outer){
    std::size_t depth=0;
    for(std::size_t i=0;i<nodes.size();++i){
        auto& n=nodes[i];
        if(n.type==wsx::node_end_element){if(depth)--depth;continue;}
        if(n.type!=wsx::node_element || depth++)continue;
        std::set<std::string> used;std::size_t inner=0;
        for(std::size_t k=i;k<nodes.size();++k){
            const auto& m=nodes[k];
            if(m.type==wsx::node_element){
                ++inner;used.insert(m.prefix.bytes);
                for(const auto& a:m.attributes){if(!a.xmlns && !a.prefix.empty())used.insert(a.prefix.bytes);if(a.value.type==wsx::TextType::qname)used.insert(a.value.prefix.bytes);}
            }else if(m.type==wsx::node_text && m.text.type==wsx::TextType::qname)used.insert(m.text.prefix.bytes);
            else if(m.type==wsx::node_end_element && !--inner)break;
        }
        for(const auto& prefix:used){
            if(prefix=="xml" || prefix=="xmlns")continue;
            if(std::any_of(n.attributes.begin(),n.attributes.end(),[&](const wsx::Attribute& a){return a.xmlns && a.prefix.bytes==prefix;}))continue;
            const auto* bound=outer.lookup(prefix);
            if(!bound || bound->empty())continue;
            wsx::Attribute a;a.xmlns=true;a.prefix=wsx::Name(prefix);a.ns=*bound;n.attributes.push_back(std::move(a));
        }
    }
}

// ---- 寫入器 ----
bool is_buffer_output(const Writer& w){return w.output==Writer::Output::buffer;}
void prepare(State& st,Writer& w){
    if(is_buffer_output(w) && w.encoder)static_cast<wsx::BufferTarget&>(*w.encoder).buffer=buffer_of(st,w.buffer);
}
void restart_at(State& st,Writer& w,std::uint64_t before){
    auto& b=require_buffer(st,w.buffer);auto it=buffer_node(b,before);
    if(it==b.bof()){it=std::next(it);before=it->id;} // 位置在 BOF：寫在文件開頭
    auto& target=static_cast<wsx::BufferTarget&>(*w.encoder);target.before=before;target.last_text=0;
    const auto parent=parent_of(b,it);
    w.core.restart(buffer_scope(b,it,false),parent->node.type==wsx::node_element,root_has_element(b));
}
void collect(const wsx::Text& t,const std::function<void(const wsx::Name&)>& add){
    if(t.type==wsx::TextType::utf8)add(t.utf8);
    else if(t.type==wsx::TextType::qname)add(t.local);
    else if(t.type==wsx::TextType::list)for(const auto& item:t.items)collect(item,add);
}
void collect(const wsx::Node& n,const std::function<void(const wsx::Name&)>& add){
    if(n.type==wsx::node_element){
        add(n.local);add(n.ns);
        for(const auto& a:n.attributes){if(a.xmlns)add(a.ns);else{add(a.local);collect(a.value,add);}}
    }else if(n.type==wsx::node_text)collect(n.text,add);
}
struct DynamicQuery {std::uint64_t writer{},callback{},state{};std::vector<wsx::Name> names;};
// 二進位寫入器在這次呼叫中需要先以動態字串回呼查詢的字串。
std::optional<DynamicQuery> dynamic_strings(State& st,const Guest& g,const WindowsCall& arg,std::string_view symbol,std::uint64_t mask){
    static constexpr std::array<std::string_view,10> writes{"WsWriteStartElement","WsWriteStartAttribute","WsWriteXmlnsAttribute","WsWriteText",
        "WsWriteNode","WsWriteQualifiedName","WsWriteArray","WsWriteXmlBuffer","WsWriteXmlBufferToBytes","WsCopyNode"};
    if(std::find(writes.begin(),writes.end(),symbol)==writes.end())return std::nullopt;
    const auto found=st.writers.find(arg(0)&mask);if(found==st.writers.end())return std::nullopt;
    auto& w=found->second;
    DynamicQuery query;std::uint64_t static_dictionary=0;const std::map<std::string,std::uint32_t,std::less<>>* session=nullptr;
    const std::set<std::string,std::less<>>* asked=&w.asked;
    if(symbol=="WsWriteXmlBufferToBytes"){
        const auto encoding=arg(2);
        if(!encoding || g.u32(encoding)!=2)return std::nullopt;
        static_dictionary=g.ptr(encoding+g.unit());query.callback=g.ptr(encoding+2*g.unit());query.state=g.ptr(encoding+3*g.unit());asked=nullptr;
    }else{
        if(w.faulted || w.output!=Writer::Output::encoded || w.encoding!=2 || !w.dynamic_callback)return std::nullopt;
        const auto& encoder=static_cast<const wsx::BinaryEncoder&>(*w.encoder);
        static_dictionary=encoder.static_dictionary();session=&encoder.session;query.callback=w.dynamic_callback;query.state=w.dynamic_state;query.writer=found->first;
    }
    if(!query.callback)return std::nullopt;
    std::set<std::string> seen;
    const std::function<void(const wsx::Name&)> add=[&](const wsx::Name& n){
        if(!n.dictionary || n.dictionary==static_dictionary)return;
        if((asked && asked->contains(n.bytes)) || (session && session->contains(n.bytes)) || !seen.insert(n.bytes).second)return;
        query.names.push_back(n);
    };
    if(symbol=="WsWriteStartElement" || symbol=="WsWriteStartAttribute" || symbol=="WsWriteQualifiedName"){
        if(const auto n=g.name(arg(2)))add(*n);
        if(const auto n=g.name(arg(3)))add(*n);
    }else if(symbol=="WsWriteXmlnsAttribute"){if(const auto n=g.name(arg(2)))add(*n);}
    else if(symbol=="WsWriteText")collect(g.text(arg(1)),add);
    else if(symbol=="WsWriteNode")collect(g.node(arg(1)),add);
    else if(symbol=="WsWriteArray"){if(const auto n=g.name(arg(1)))add(*n);if(const auto n=g.name(arg(2)))add(*n);}
    else if(symbol=="WsWriteXmlBuffer" || symbol=="WsWriteXmlBufferToBytes"){
        if(auto* b=buffer_of(st,arg(1)&mask))for(auto it=b->bof();it!=b->end();++it)collect(it->node,add);
    }else if(symbol=="WsCopyNode"){
        const auto reader=st.readers.find(arg(1)&mask);
        if(reader!=st.readers.end() && !reader->second.faulted){
            auto& r=reader->second;if(r.dictionaries)r.dictionaries->memory=&g.memory;
            const auto count=subtree_size(st,r);
            for(std::size_t i=0;i<count;++i)collect(i?peek(st,r,i):current(st,r),add);
        }
    }
    if(query.names.empty())return std::nullopt;
    return query;
}
// WS_XML_READER_PROPERTY／WS_XML_WRITER_PROPERTY 套用到設定（讀取器、寫入器與訊息建立共用）。
std::uint32_t property_ulong(const Guest& g,std::uint64_t value,std::uint32_t size){if(size!=4 || !value)wsx::fail(e_invalid_argument);return g.u32(value);}
void apply_reader_property(const Guest& g,State::ReaderConfig& c,std::uint32_t id,std::uint64_t value,std::uint32_t size){
    const auto v=property_ulong(g,value,size);
    switch(id){
    case 0:c.limits.max_depth=v;break;case 1:c.limits.allow_fragment=v!=0;break;case 2:c.limits.max_attributes=v;break;
    case 3:c.read_declaration=v!=0;break;case 7:c.utf8_trim=v;break;case 8:c.stream_buffer=v;break;
    case 10:c.mime_root=v;break;case 11:c.mime_headers=v;break;case 12:c.mime_parts=v;break;
    case 13:c.invalid_references=v!=0;break;case 14:c.limits.max_namespaces=v;break;
    default:wsx::fail(e_invalid_argument); // CHARSET、ROW、COLUMN、IN_ATTRIBUTE 唯讀
    }
}
void apply_writer_property(const Guest& g,State::WriterConfig& c,std::uint32_t id,std::uint64_t value,std::uint32_t size){
    if(id==12){
        if(size!=2*g.unit() || !value)wsx::fail(e_invalid_argument);
        c.initial_length=g.u32(value);c.initial_bytes=g.ptr(value+g.unit());return;
    }
    const auto v=property_ulong(g,value,size);
    switch(id){
    case 0:c.settings.limits.max_depth=v;break;case 1:c.settings.limits.allow_fragment=v!=0;break;case 2:c.settings.limits.max_attributes=v;break;
    case 3:c.declaration=v!=0;break;case 4:c.indent=v;break;case 5:c.trim=v;break;case 8:c.max_buffer=v;break;case 11:c.mime_buffer=v;break;
    case 13:c.invalid_references=v!=0;break;case 14:c.settings.limits.max_namespaces=v;break;
    case 17:c.settings.compress_empty=v!=0;break;case 18:c.settings.emit_full=v!=0;break;
    default:wsx::fail(e_invalid_argument); // CHARSET、BUFFERS、BYTES、IN_ATTRIBUTE、BYTES_WRITTEN、BYTES_TO_CLOSE 唯讀
    }
}
#include "webservices_types.inc"
#include "webservices_messages.inc"
#include "webservices_channels.inc"
#include "webservices_listeners.inc"
#include "webservices_proxy.inc"
} // namespace

std::span<const WindowsServiceDescriptor> webservices_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        // 錯誤物件與堆積
        {"webservices.dll","WsCreateError",3,0,0,0x2},{"webservices.dll","WsFreeError",1},{"webservices.dll","WsResetError",1},
        {"webservices.dll","WsAddErrorString",2},{"webservices.dll","WsGetErrorString",3,0,0,0x2},{"webservices.dll","WsCopyError",2},
        {"webservices.dll","WsGetErrorProperty",4,0,0,0xa},{"webservices.dll","WsSetErrorProperty",4,0,0,0xa},
        {"webservices.dll","WsCreateHeap",6,0,0,0x8},{"webservices.dll","WsFreeHeap",1},{"webservices.dll","WsResetHeap",2},
        {"webservices.dll","WsAlloc",4},{"webservices.dll","WsGetHeapProperty",5,0,0,0xa},
        // 日期時間、字串、URL、字典
        {"webservices.dll","WsDateTimeToFileTime",3},{"webservices.dll","WsFileTimeToDateTime",3},{"webservices.dll","WsXmlStringEquals",3},
        {"webservices.dll","WsDecodeUrl",5,0,0,0x2},{"webservices.dll","WsEncodeUrl",5,0,0,0x2},{"webservices.dll","WsCombineUrl",6,0,0,0x4},
        {"webservices.dll","WsGetDictionary",3,0,0,0x1},{"webservices.dll","WsTrimXmlWhitespace",5,0,0,0x2},
        {"webservices.dll","WsVerifyXmlNCName",3,0,0,0x2},
        // XML 寫入器
        {"webservices.dll","WsCreateWriter",4,0,0,0x2},{"webservices.dll","WsFreeWriter",1},{"webservices.dll","WsSetOutput",6,0,0,0x10},
        {"webservices.dll","WsSetOutputToBuffer",5,0,0,0x8},{"webservices.dll","WsFlushWriter",4,0,0,0x2},
        {"webservices.dll","WsGetWriterProperty",5,0,0,0xa},{"webservices.dll","WsWriteStartElement",5},
        {"webservices.dll","WsWriteEndStartElement",2},{"webservices.dll","WsWriteEndElement",2},
        {"webservices.dll","WsWriteXmlnsAttribute",5,0,0,0x8},{"webservices.dll","WsWriteStartAttribute",6,0,0,0x10},
        {"webservices.dll","WsWriteEndAttribute",2},{"webservices.dll","WsWriteStartCData",2},{"webservices.dll","WsWriteEndCData",2},
        {"webservices.dll","WsWriteChars",4,0,0,0x4},{"webservices.dll","WsWriteCharsUtf8",4,0,0,0x4},{"webservices.dll","WsWriteBytes",4,0,0,0x4},
        {"webservices.dll","WsWriteText",3},{"webservices.dll","WsWriteQualifiedName",5},{"webservices.dll","WsWriteValue",5,0,0,0xa},
        {"webservices.dll","WsWriteArray",9,0,0,0xe8},{"webservices.dll","WsWriteNode",3},{"webservices.dll","WsWriteXmlBuffer",3},
        {"webservices.dll","WsWriteXmlBufferToBytes",9,0,0,0x10},{"webservices.dll","WsCopyNode",3},{"webservices.dll","WsMoveWriter",4,0,0,0x2},
        {"webservices.dll","WsGetWriterPosition",3},{"webservices.dll","WsSetWriterPosition",3},
        {"webservices.dll","WsGetPrefixFromNamespace",5,0,0,0x4},{"webservices.dll","WsPullBytes",4},
        // XML 讀取器
        {"webservices.dll","WsCreateReader",4,0,0,0x2},{"webservices.dll","WsFreeReader",1},{"webservices.dll","WsSetInput",6,0,0,0x10},
        {"webservices.dll","WsSetInputToBuffer",5,0,0,0x8},{"webservices.dll","WsFillReader",4,0,0,0x2},
        {"webservices.dll","WsGetReaderProperty",5,0,0,0xa},{"webservices.dll","WsGetReaderNode",3},{"webservices.dll","WsReadNode",2},
        {"webservices.dll","WsSkipNode",2},{"webservices.dll","WsReadStartElement",2},{"webservices.dll","WsReadEndElement",2},
        {"webservices.dll","WsReadToStartElement",5},{"webservices.dll","WsReadStartAttribute",3,0,0,0x2},{"webservices.dll","WsReadEndAttribute",2},
        {"webservices.dll","WsFindAttribute",6,0,0,0x8},{"webservices.dll","WsGetXmlAttribute",6},
        {"webservices.dll","WsReadChars",5,0,0,0x4},{"webservices.dll","WsReadCharsUtf8",5,0,0,0x4},{"webservices.dll","WsReadBytes",5,0,0,0x4},
        {"webservices.dll","WsReadValue",5,0,0,0xa},{"webservices.dll","WsReadQualifiedName",6},{"webservices.dll","WsGetNamespaceFromPrefix",5,0,0,0x4},
        {"webservices.dll","WsMoveReader",4,0,0,0x2},{"webservices.dll","WsGetReaderPosition",3},{"webservices.dll","WsSetReaderPosition",3},
        {"webservices.dll","WsReadXmlBuffer",4},{"webservices.dll","WsReadXmlBufferFromBytes",9,0,0,0x28},{"webservices.dll","WsReadArray",10,0,0,0xe8},
        // XML 緩衝區
        {"webservices.dll","WsCreateXmlBuffer",5,0,0,0x4},{"webservices.dll","WsRemoveNode",2},
        // 型別序列化與錯誤物件的 fault 屬性
        {"webservices.dll","WsReadType",9,0,0,0x96},{"webservices.dll","WsWriteType",8,0,0,0x56},
        {"webservices.dll","WsReadElement",7,0,0,0x24},{"webservices.dll","WsWriteElement",6,0,0,0x14},
        {"webservices.dll","WsReadAttribute",7,0,0,0x24},{"webservices.dll","WsWriteAttribute",6,0,0,0x14},
        {"webservices.dll","WsGetFaultErrorProperty",4,0,0,0xa},{"webservices.dll","WsSetFaultErrorProperty",4,0,0,0xa},
        {"webservices.dll","WsGetFaultErrorDetail",6,0,0,0x24},
        // 訊息（webservices_messages.inc）
        {"webservices.dll","WsCreateMessage",6,0,0,0xb},{"webservices.dll","WsFreeMessage",1},{"webservices.dll","WsResetMessage",2},
        {"webservices.dll","WsInitializeMessage",4,0,0,0x2},{"webservices.dll","WsGetMessageProperty",5,0,0,0xa},
        {"webservices.dll","WsSetMessageProperty",5,0,0,0xa},{"webservices.dll","WsAddressMessage",3},
        {"webservices.dll","WsSetHeader",7,0,0,0x2e},{"webservices.dll","WsGetHeader",8,0,0,0x4e},{"webservices.dll","WsRemoveHeader",3,0,0,0x2},
        {"webservices.dll","WsAddCustomHeader",7,0,0,0x34},{"webservices.dll","WsGetCustomHeader",10,0,0,0x9c},
        {"webservices.dll","WsRemoveCustomHeader",4},{"webservices.dll","WsAddMappedHeader",7,0,0,0x2c},
        {"webservices.dll","WsGetMappedHeader",10,0,0,0x13c},{"webservices.dll","WsRemoveMappedHeader",3},
        {"webservices.dll","WsWriteEnvelopeStart",5},{"webservices.dll","WsWriteEnvelopeEnd",2},
        {"webservices.dll","WsReadEnvelopeStart",5},{"webservices.dll","WsReadEnvelopeEnd",2},
        {"webservices.dll","WsWriteBody",6,0,0,0x14},{"webservices.dll","WsReadBody",7,0,0,0x24},
        {"webservices.dll","WsFillBody",4,0,0,0x2},{"webservices.dll","WsFlushBody",4,0,0,0x2},
        // 通道（webservices_channels.inc）
        {"webservices.dll","WsCreateChannel",7,0,0,0xb},{"webservices.dll","WsOpenChannel",4},{"webservices.dll","WsCloseChannel",3},
        {"webservices.dll","WsAbortChannel",2},{"webservices.dll","WsResetChannel",2},{"webservices.dll","WsFreeChannel",1},
        {"webservices.dll","WsGetChannelProperty",5,0,0,0xa},{"webservices.dll","WsSetChannelProperty",5,0,0,0xa},
        {"webservices.dll","WsShutdownSessionChannel",3},{"webservices.dll","WsCreateMessageForChannel",5,0,0,0x4},
        {"webservices.dll","WsWriteMessageStart",4},{"webservices.dll","WsWriteMessageEnd",4},
        {"webservices.dll","WsReadMessageStart",4},{"webservices.dll","WsReadMessageEnd",4},
        {"webservices.dll","WsSendMessage",8,0,0,0x28},{"webservices.dll","WsReceiveMessage",12,0,0,0x138},
        {"webservices.dll","WsRequestReply",14,0,0,0x928},{"webservices.dll","WsSendReplyMessage",9,0,0,0x28},
        // 接聽器（webservices_listeners.inc）
        {"webservices.dll","WsCreateListener",7,0,0,0xb},{"webservices.dll","WsOpenListener",4},{"webservices.dll","WsCloseListener",3},
        {"webservices.dll","WsAbortListener",2},{"webservices.dll","WsResetListener",2},{"webservices.dll","WsFreeListener",1},
        {"webservices.dll","WsGetListenerProperty",5,0,0,0xa},{"webservices.dll","WsSetListenerProperty",5,0,0,0xa},
        {"webservices.dll","WsCreateChannelForListener",5,0,0,0x4},{"webservices.dll","WsAcceptChannel",4},
        // 服務代理（webservices_proxy.inc）
        {"webservices.dll","WsCreateServiceProxy",9,0,0,0x53},{"webservices.dll","WsCreateServiceProxyFromTemplate",10,0,0,0xad},
        {"webservices.dll","WsOpenServiceProxy",4},{"webservices.dll","WsCloseServiceProxy",3},{"webservices.dll","WsAbortServiceProxy",2},
        {"webservices.dll","WsResetServiceProxy",2},{"webservices.dll","WsFreeServiceProxy",1},
        {"webservices.dll","WsGetServiceProxyProperty",5,0,0,0xa},{"webservices.dll","WsCall",8,0,0,0x20},
    };
    return rows;
}

bool WindowsServices::webservices_async(GuestMemory& memory,const WindowsCall& arg,std::string_view symbol){
    auto& st=*webservices_;const Guest g{memory,x86_};const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
    try{
        if(type_symbol(symbol))return type_call_async(g,symbol,arg);
        if(message_symbol(symbol))return message_call_async(st,g,symbol,arg);
        if(channel_symbol(symbol))return channel_call_async(st,g,symbol,arg);
        if(listener_symbol(symbol))return listener_call_async(st,g,symbol,arg);
        if(proxy_symbol(symbol))return true;
        if(symbol=="WsFillReader"){
            const auto found=st.readers.find(arg(0)&mask);
            return found!=st.readers.end() && fill_pending(found->second,static_cast<std::uint32_t>(arg(1)));
        }
        if(symbol=="WsFlushWriter"){
            const auto found=st.writers.find(arg(0)&mask);
            return found!=st.writers.end() && flush_pending(found->second,static_cast<std::uint32_t>(arg(1)));
        }
        if(symbol=="WsPullBytes"){
            const auto found=st.writers.find(arg(0)&mask);
            return found!=st.writers.end() && !found->second.faulted && arg(1);
        }
        return dynamic_strings(st,g,arg,symbol,mask).has_value();
    }catch(const MemoryFault&){return false;}
    catch(const wsxml::Failure&){return false;} // 錯誤由同步路徑回報
}

std::optional<std::uint32_t> WindowsServices::invoke_webservices(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!webservices_)webservices_=std::make_shared<WebServicesState>();
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        const WindowsCall arg(state,memory,service);
        if(!webservices_async(memory,arg,service.symbol))return webservices_operation(state,memory,arg,service.symbol);
    }
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const std::string_view name=service.symbol;
        const Guest g{m,x86_};const unsigned unit=g.unit();const auto bits=g.bits();const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
        const auto error=call(service.arguments-1);
        auto& st=*webservices_;
        if(type_symbol(name)){
            // 型別序列化：描述中有自訂型別或比較回呼，回呼經續行呼叫。
            Ops ops{st,m,g,[this,&m](std::uint64_t n){return allocate_heap(m,n);},[this,&m]{return webservices_bias(m);},
                    [this](std::span<std::uint8_t> b){return random_bytes(b);},
                    [this](std::string_view dll,std::string_view symbol_name){return resolve(dll,symbol_name).value;}};
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<type_argument_count(name);++i)a.push_back(call(i));
            codec.error=name=="WsGetFaultErrorDetail"?0:a.back()&mask;
            const auto result=co_await type_call(codec,name,std::move(a));
            for(const auto b:codec.scratch)(void)free_heap(m,b,s);
            for(const auto b:st.garbage)(void)free_heap(m,b,s);
            st.garbage.clear();
            call.return_to(s,result);co_return std::nullopt;
        }
        if(message_symbol(name)){
            // 訊息：完成回呼、自訂型別或串流本體需要經續行呼叫客體。
            Ops ops{st,m,g,[this,&m](std::uint64_t n){return allocate_heap(m,n);},[this,&m]{return webservices_bias(m);},
                    [this](std::span<std::uint8_t> b){return random_bytes(b);},
                    [this](std::string_view dll,std::string_view symbol_name){return resolve(dll,symbol_name).value;}};
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<message_argument_count(name);++i)a.push_back(call(i));
            codec.error=name=="WsFreeMessage"?0:a.back()&mask;
            const auto result=co_await message_call(codec,name,std::move(a));
            for(const auto b:codec.scratch)(void)free_heap(m,b,s);
            for(const auto b:st.garbage)(void)free_heap(m,b,s);
            st.garbage.clear();
            call.return_to(s,result);co_return std::nullopt;
        }
        if(channel_symbol(name)){
            // 通道：傳輸經客體的 winhttp／ws2_32 匯出、自訂通道回呼，都經續行呼叫。
            Ops ops{st,m,g,[this,&m](std::uint64_t n){return allocate_heap(m,n);},[this,&m]{return webservices_bias(m);},
                    [this](std::span<std::uint8_t> b){return random_bytes(b);},
                    [this](std::string_view dll,std::string_view symbol_name){return resolve(dll,symbol_name).value;}};
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<channel_argument_count(name);++i)a.push_back(call(i));
            codec.error=name=="WsFreeChannel"?0:a.back()&mask;
            const auto result=co_await channel_call(codec,name,std::move(a));
            for(const auto b:codec.scratch)(void)free_heap(m,b,s);
            for(const auto b:st.garbage)(void)free_heap(m,b,s);
            st.garbage.clear();
            call.return_to(s,result);co_return std::nullopt;
        }
        if(listener_symbol(name) || proxy_symbol(name)){
            // 接聽器與服務代理：傳輸、自訂接聽器回呼與 WsCall 的訊息回呼都經續行呼叫。
            Ops ops{st,m,g,[this,&m](std::uint64_t n){return allocate_heap(m,n);},[this,&m]{return webservices_bias(m);},
                    [this](std::span<std::uint8_t> b){return random_bytes(b);},
                    [this](std::string_view dll,std::string_view symbol_name){return resolve(dll,symbol_name).value;}};
            TypeCodec codec{ops};
            const bool listener=listener_symbol(name);
            const auto count=listener?listener_argument_count(name):proxy_argument_count(name);
            std::vector<std::uint64_t> a;for(unsigned i=0;i<count;++i)a.push_back(call(i));
            codec.error=name=="WsFreeListener" || name=="WsFreeServiceProxy"?0:a.back()&mask;
            const auto result=listener?co_await listener_call(codec,name,std::move(a)):co_await proxy_call_entry(codec,name,std::move(a));
            for(const auto b:codec.scratch)(void)free_heap(m,b,s);
            for(const auto b:st.garbage)(void)free_heap(m,b,s);
            st.garbage.clear();
            call.return_to(s,result);co_return std::nullopt;
        }
        std::optional<std::uint32_t> failure;
        try{
            GuestScratch scratch(*this,m,s);
            const auto allocate=[&](std::uint64_t size){const auto a=scratch.allocate(size);if(!a)wsx::fail(e_out_of_memory);return a;};
            if(name=="WsFillReader"){
                const auto hr=co_await fill_reader(st,m,g,call(0)&mask,static_cast<std::uint32_t>(call(1)),error,allocate);
                call.return_to(s,hr);co_return std::nullopt;
            }
            if(name=="WsFlushWriter"){
                const auto hr=co_await flush_writer(st,m,g,call(0)&mask,error,allocate);
                call.return_to(s,hr);co_return std::nullopt;
            }
            if(name=="WsPullBytes"){
                const std::uint64_t chunk=65536;const auto buffer=allocate(chunk),actual=allocate(4);
                st.pending_bytes.clear();st.pending_failure=0;
                for(;;){
                    m.store(GuestAddress{actual},32,0);
                    const auto hr=co_await service_callback::call(call(1),{call(2),buffer,chunk,actual,0,error});
                    if(static_cast<std::int32_t>(hr)<0){st.pending_failure=hr;break;}
                    const auto got=std::min<std::uint64_t>(g.u32(actual),chunk);if(!got)break;
                    st.pending_bytes+=g.bytes(buffer,got);
                    if(st.pending_bytes.size()>(1U<<30)){st.pending_failure=e_quota_exceeded;break;}
                }
                co_return webservices_operation(s,m,call,name);
            }
            if(auto query=dynamic_strings(st,g,call,name,mask)){
                st.pending_session.clear();
                const auto out=allocate(8);
                for(const auto& n:query->names){
                    const auto string=allocate(4*unit+n.bytes.size()+1);
                    m.store(GuestAddress{string},32,n.bytes.size());m.store(GuestAddress{string+unit},bits,string+4*unit);
                    m.store(GuestAddress{string+2*unit},bits,n.dictionary);m.store(GuestAddress{string+3*unit},32,n.id);
                    g.write(string+4*unit,n.bytes);
                    m.store(GuestAddress{out},64,0);
                    const auto hr=co_await service_callback::call(query->callback,{query->state,string,out,out+4,error});
                    if(static_cast<std::int32_t>(hr)<0){failure=hr;break;}
                    const bool known=g.u32(out)!=0;const auto id=g.u32(out+4);
                    if(query->writer){
                        const auto w=st.writers.find(query->writer);
                        if(w!=st.writers.end() && w->second.encoder && w->second.encoding==2){
                            w->second.asked.insert(n.bytes);
                            if(known)static_cast<wsx::BinaryEncoder&>(*w->second.encoder).session[n.bytes]=id;
                        }
                    }else if(known)st.pending_session[n.bytes]=id;
                }
            }
        }catch(const MemoryFault&){failure=e_invalid_argument;}
        catch(const wsxml::Failure& f){failure=f.code;}
        if(failure){
            st.pending_session.clear();
            if(name=="WsFillReader"){if(const auto r=st.readers.find(call(0)&mask);r!=st.readers.end())r->second.faulted=true;}
            else if(const auto w=st.writers.find(call(0)&mask);w!=st.writers.end() && name!="WsWriteXmlBufferToBytes")w->second.faulted=true;
            call.return_to(s,*failure);co_return std::nullopt;
        }
        co_return webservices_operation(s,m,call,name);
    });
}

// UTC−本地時間（100 奈秒，KUSER_SHARED_DATA 的 TimeZoneBias）。
std::int64_t WindowsServices::webservices_bias(GuestMemory& memory){
    update_time_zone_page(memory,runtime_.system_filetime());
    const auto base=windows_address_layout::shared_user_data;
    const auto low=memory.load(GuestAddress{base+0x20},32),high=memory.load(GuestAddress{base+0x24},32);
    return static_cast<std::int64_t>(high<<32|low);
}

std::optional<std::uint32_t> WindowsServices::webservices_operation(GuestState& state,GuestMemory& memory,const WindowsCall& arg,std::string_view symbol){
    auto& st=*webservices_;
    const Guest g{memory,x86_};const unsigned unit=g.unit();const auto bits=g.bits();const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto h=[&](unsigned i){return arg(i)&mask;};
    const auto writable=[&](std::uint64_t at,std::size_t size){if(!at)wsx::fail(e_invalid_argument);memory.check(GuestAddress{at},size,Access::Write);};
    const auto bias=[&]{return webservices_bias(memory);};
    // ---- 堆積 ----
    const auto heap_of=[&](std::uint64_t handle)->State::Heap&{
        const auto found=st.heaps.find(handle&mask);if(found==st.heaps.end())wsx::fail(e_invalid_argument);return found->second;};
    const auto reserve=[&](State::Heap& heap,std::uint64_t size)->std::uint64_t{
        if(size>heap.maximum || heap.used>heap.maximum-size)wsx::fail(e_quota_exceeded);
        const auto block=allocate_heap(memory,std::max<std::uint64_t>(size,1));if(!block)wsx::fail(e_out_of_memory);
        heap.blocks.push_back(block);heap.used+=size;return block;};
    const auto release_heap=[&](State::Heap& heap){
        for(const auto block:heap.blocks)(void)free_heap(memory,block,state);
        heap.blocks.clear();heap.used=0;
        for(const auto b:heap.buffers)st.buffers.erase(b);
        heap.buffers.clear();};
    const auto heap_string=[&](State::Heap& heap,std::uint64_t out,std::string_view bytes){ // WS_XML_STRING，位元組配置在堆積
        const auto block=reserve(heap,bytes.size());g.write(block,bytes);
        memory.store(GuestAddress{out},32,bytes.size());memory.store(GuestAddress{out+unit},bits,block);
        memory.store(GuestAddress{out+2*unit},bits,0);memory.store(GuestAddress{out+3*unit},32,0);};
    const auto place=[&](Image& image)->std::uint64_t{
        const auto block=allocate_heap(memory,image.bytes.size());if(!block)wsx::fail(e_out_of_memory);
        for(const auto& [at,target]:image.fixups)image.put(at,block+target,unit);
        memory.write(GuestAddress{block},image.bytes);return block;};
    const auto new_buffer=[&](State::Heap& heap,std::uint64_t heap_handle)->std::pair<std::uint64_t,wsx::Buffer*>{
        const auto handle=reserve(heap,16);
        auto& entry=st.buffers[handle];entry.heap=heap_handle;
        entry.data=std::make_unique<wsx::Buffer>(&st.node_counter,x86_?0xFFFFFFFFULL:~0ULL);
        heap.buffers.push_back(handle);
        return {handle,entry.data.get()};};
    const auto properties=[&](std::uint64_t list,std::uint32_t count,const std::function<void(std::uint32_t,std::uint64_t,std::uint32_t)>& apply){
        if(count && !list)wsx::fail(e_invalid_argument);
        if(count>64)wsx::fail(e_invalid_argument);
        for(std::uint32_t i=0;i<count;++i){
            const auto at=list+std::uint64_t{i}*3*unit;apply(g.u32(at),g.ptr(at+unit),g.u32(at+2*unit));
        }};
    const auto apply_reader=[&](State::ReaderConfig& c,std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_reader_property(g,c,id,value,size);};
    const auto apply_writer=[&](State::WriterConfig& c,std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_writer_property(g,c,id,value,size);};
    // WS_XML_WRITER_ENCODING → 編碼器
    const auto make_encoder=[&](std::uint64_t encoding,const State::WriterConfig& c,std::uint32_t& kind,std::uint64_t& callback,std::uint64_t& callback_state)
        ->std::unique_ptr<wsx::Encoder>{
        kind=g.u32(encoding);callback=callback_state=0;
        switch(kind){
        case 1:{
            const auto charset=g.u32(encoding+4);if(charset>3)wsx::fail(e_invalid_argument);
            auto text=std::make_unique<wsx::TextEncoder>(charset,c.indent,bias(),c.invalid_references);
            if(c.declaration)text->declaration();
            return text;
        }
        case 2:callback=g.ptr(encoding+2*unit);callback_state=g.ptr(encoding+3*unit);return std::make_unique<wsx::BinaryEncoder>(g.ptr(encoding+unit));
        case 3:wsx::fail(e_not_supported);
        case 4:return std::make_unique<wsx::RawEncoder>();
        default:wsx::fail(e_invalid_argument);
        }};
    const auto ensure_dictionary=[&]()->std::uint64_t{
        if(st.dictionary)return st.dictionary;
        Image image{unit,{},{}};
        const auto header=image.reserve(16+unit+8,unit); // GUID、strings、stringCount、isConst
        static constexpr std::array<std::uint8_t,16> guid{0x1e,0x7c,0x4b,0x2c,0x7a,0x6f,0x36,0x4e,0x9b,0x55,0x31,0x7d,0x0a,0x3e,0x5c,0x48};
        std::memcpy(image.bytes.data()+header,guid.data(),16);
        const auto count=std::size(binary_static_strings);
        image.put(header+16+unit,count,4);image.put(header+16+unit+4,1,4); // isConst
        const auto strings=image.reserve(count*4*unit,unit);image.link(header+16,strings);
        for(std::size_t i=0;i<count;++i){
            const auto at=strings+i*4*unit;
            image.put(at,binary_static_strings[i].size(),4);const auto text=image.data(binary_static_strings[i]);image.link(at+unit,text);
            image.link(at+2*unit,header);image.put(at+3*unit,i,4);
        }
        st.dictionary=place(image);return st.dictionary;};
    const auto make_source=[&](std::uint64_t encoding,const State::ReaderConfig& c,std::shared_ptr<DictionaryView>& view)->std::unique_ptr<wsx::Source>{
        view.reset();
        switch(g.u32(encoding)){
        case 1:{const auto charset=g.u32(encoding+4);if(charset>3)wsx::fail(e_invalid_argument);
            return std::make_unique<wsx::TextParser>(c.limits,charset,c.read_declaration,c.invalid_references);}
        case 2:{
            view=std::make_shared<DictionaryView>();view->memory=&memory;view->x86=x86_;view->builtin=st.dictionary;
            view->static_dictionary=g.ptr(encoding+unit);view->dynamic_dictionary=g.ptr(encoding+2*unit);
            return std::make_unique<wsx::BinaryParser>(c.limits,[view](bool dynamic,std::uint32_t id){return view->lookup(dynamic,id);});
        }
        case 3:wsx::fail(e_not_supported);
        case 4:return std::make_unique<wsx::RawParser>();
        default:wsx::fail(e_invalid_argument);
        }};
    const auto set_reader_input=[&](Reader& r){
        moved(st,r);r.source.reset();r.dictionaries.reset();r.ahead.clear();r.scope.clear();r.xml_attributes.clear();
        r.attribute.reset();r.attribute_scope.reset();r.current=wsx::Node::of(wsx::node_bof);r.stream=false;r.read_callback=r.read_state=0;r.buffer=r.position=0;r.faulted=false;
        r.input=Reader::Input::unset;};
    // ---- 讀取器／寫入器呼叫的共同處理 ----
    const auto with_reader=[&](std::uint64_t handle,const std::function<std::uint32_t(Reader&)>& body)->std::uint32_t{
        const auto found=st.readers.find(handle&mask);if(found==st.readers.end())return e_invalid_argument;
        auto& r=found->second;if(r.dictionaries)r.dictionaries->memory=&memory;
        if(r.faulted)return object_faulted;
        try{return body(r);}
        catch(const wsxml::Failure& f){if(f.code!=e_invalid_argument)r.faulted=true;throw;}
    };
    const auto with_writer=[&](std::uint64_t handle,const std::function<std::uint32_t(Writer&)>& body)->std::uint32_t{
        const auto found=st.writers.find(handle&mask);if(found==st.writers.end())return e_invalid_argument;
        auto& w=found->second;
        if(w.faulted)return object_faulted;
        prepare(st,w);
        try{
            const auto code=body(w);
            if(w.output==Writer::Output::encoded && w.encoder && w.encoder->out.size()>w.active.max_buffer)wsx::fail(e_quota_exceeded);
            return code;
        }catch(const wsxml::Failure& f){if(f.code!=e_invalid_argument)w.faulted=true;throw;}
    };
    const auto writer_moved=[&](Writer& w){for(const auto t:w.temporary)st.garbage.push_back(t);w.temporary.clear();};
    const auto copy_nodes=[&](Writer& w,const std::vector<wsx::Node>& nodes,bool compress){
        writer_moved(w);
        for(const auto& n:nodes)w.core.node(n,n.type==wsx::node_element && !n.empty && !compress);
    };

    const auto run=[&]()->std::uint32_t{
        // ======== 錯誤物件 ========
        if(symbol=="WsCreateError"){
            // (WS_ERROR_PROPERTY*｛id, value, valueSize｝, count, WS_ERROR**)：建立時只能指定 WS_ERROR_PROPERTY_LANGID（2）。
            writable(arg(2),unit);
            State::Error created;
            properties(arg(0),d(1),[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){
                if(id!=2 || !value || size!=2)wsx::fail(e_invalid_argument);created.language=static_cast<std::uint16_t>(memory.load(GuestAddress{value},16));});
            const auto handle=allocate_heap(memory,16);if(!handle)return e_out_of_memory;
            st.errors.emplace(handle,std::move(created));memory.store(GuestAddress{arg(2)},bits,handle);return 0;
        }
        const auto release_strings=[&](State::Error& error){for(const auto& [address,length]:error.strings){(void)length;(void)free_heap(memory,address,state);}error.strings.clear();};
        // 取回 fault 屬性時配置的結構與緩衝區（id：0 FAULT、1 ACTION、2 HEADER；3 全部）。
        const auto release_property=[&](State::Error& error,unsigned id){
            const auto drop_buffer=[&](std::uint64_t& handle){if(handle){st.buffers.erase(handle);(void)free_heap(memory,handle,state);handle=0;}};
            const auto drop_block=[&](std::uint64_t& block){if(block){(void)free_heap(memory,block,state);block=0;}};
            if(id==0 || id==3){drop_block(error.fault_block);drop_buffer(error.fault_detail);}
            if(id==1 || id==3)drop_block(error.action_block);
            if(id==2 || id==3)drop_buffer(error.header_buffer);
        };
        const auto release_error=[&](State::Error& error){
            release_strings(error);release_property(error,3);error.fault.reset();error.action.reset();error.header.reset();};
        if(symbol=="WsCopyError"){
            // (WS_ERROR* source, WS_ERROR* destination)：複製字串、原始錯誤碼與語言。
            const auto source=st.errors.find(h(0)),target=st.errors.find(h(1));
            if(source==st.errors.end() || target==st.errors.end())return e_invalid_argument;
            if(source==target)return 0;
            release_error(target->second);
            target->second.fault=source->second.fault;target->second.action=source->second.action;target->second.header=source->second.header;
            for(const auto& [address,length]:source->second.strings){
                const auto copy=allocate_heap(memory,std::max<std::uint64_t>(std::uint64_t{length}*2,2));if(!copy)return e_out_of_memory;
                g.write(copy,g.bytes(address,std::uint64_t{length}*2));target->second.strings.emplace_back(copy,length);
            }
            target->second.code=source->second.code;target->second.language=source->second.language;return 0;
        }
        if(symbol=="WsFreeError" || symbol=="WsResetError" || symbol=="WsAddErrorString" || symbol=="WsGetErrorString" || symbol=="WsGetErrorProperty" || symbol=="WsSetErrorProperty"){
            const auto found=st.errors.find(h(0));
            if(symbol=="WsFreeError"){if(found!=st.errors.end()){release_error(found->second);st.errors.erase(found);(void)free_heap(memory,h(0),state);}return 0;}
            if(found==st.errors.end())return e_invalid_argument;
            auto& error=found->second;
            if(symbol=="WsResetError"){release_error(error);error.code=0;return 0;}
            if(symbol=="WsAddErrorString"){
                // (error, const WS_STRING*)：複製字串；最新加入的排在索引 0。
                if(!arg(1))return e_invalid_argument;
                const auto text=g.wide(arg(1));
                const auto copy=allocate_heap(memory,std::max<std::size_t>(text.size()*2,2));if(!copy)return e_out_of_memory;
                for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{copy+2*i},16,text[i]);
                error.strings.emplace_back(copy,static_cast<std::uint32_t>(text.size()));return 0;
            }
            if(symbol=="WsGetErrorString"){
                if(!arg(2) || d(1)>=error.strings.size())return e_invalid_argument;
                const auto& [address,length]=error.strings[error.strings.size()-1-d(1)];
                memory.store(GuestAddress{arg(2)},32,length);memory.store(GuestAddress{arg(2)+unit},bits,address);return 0;
            }
            // STRING_COUNT 0（ULONG，唯讀）、ORIGINAL_ERROR_CODE 1（ULONG）、LANGID 2（LANGID）
            const auto id=d(1),size=d(3);if(!arg(2) || id>2 || size!=(id==2?2U:4U))return e_invalid_argument;
            if(symbol=="WsGetErrorProperty"){
                if(id==2)memory.store(GuestAddress{arg(2)},16,error.language);
                else memory.store(GuestAddress{arg(2)},32,id==0?static_cast<std::uint32_t>(error.strings.size()):error.code);
                return 0;
            }
            if(id==0)return e_invalid_argument;
            if(id==1)error.code=g.u32(arg(2));else error.language=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(2)},16));
            return 0;
        }
        // ======== 型別序列化與 fault 屬性 ========
        Ops ops{st,memory,g,[&](std::uint64_t n){return allocate_heap(memory,n);},bias,[this](std::span<std::uint8_t> b){return random_bytes(b);},
                    [this](std::string_view dll,std::string_view symbol_name){return resolve(dll,symbol_name).value;}};
        if(type_symbol(symbol)){
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<type_argument_count(symbol);++i)a.push_back(arg(i));
            codec.error=symbol=="WsGetFaultErrorDetail"?0:a.back()&mask;
            std::uint32_t result=0;
            try{result=run_now(type_call(codec,symbol,std::move(a)));}
            catch(const HostCallFault&){result=e_invalid_operation;} // 防護：同步路徑不該遇到客體回呼（needs_callback 已保守判斷）
            for(const auto b:codec.scratch)(void)free_heap(memory,b,state);
            return result;
        }
        if(message_symbol(symbol)){
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<message_argument_count(symbol);++i)a.push_back(arg(i));
            codec.error=symbol=="WsFreeMessage"?0:a.back()&mask;
            std::uint32_t result=0;
            try{result=run_now(message_call(codec,symbol,std::move(a)));}
            catch(const HostCallFault&){result=e_invalid_operation;} // 防護：需要回呼的情況已由 message_call_async 判斷
            for(const auto b:codec.scratch)(void)free_heap(memory,b,state);
            return result;
        }
        if(channel_symbol(symbol)){
            // 只讀寫宿主狀態的通道呼叫（非自訂通道的建立、屬性、建立訊息、重設）
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<channel_argument_count(symbol);++i)a.push_back(arg(i));
            codec.error=symbol=="WsFreeChannel"?0:a.back()&mask;
            std::uint32_t result=0;
            try{result=run_now(channel_call(codec,symbol,std::move(a)));}
            catch(const HostCallFault&){result=e_invalid_operation;} // 防護：需要呼叫客體的情況已由 channel_call_async 判斷
            for(const auto b:codec.scratch)(void)free_heap(memory,b,state);
            return result;
        }
        if(listener_symbol(symbol)){
            // 只讀寫宿主狀態的接聽器呼叫（非自訂接聽器的建立、屬性、建立通道、重設）
            TypeCodec codec{ops};
            std::vector<std::uint64_t> a;for(unsigned i=0;i<listener_argument_count(symbol);++i)a.push_back(arg(i));
            codec.error=symbol=="WsFreeListener"?0:a.back()&mask;
            std::uint32_t result=0;
            try{result=run_now(listener_call(codec,symbol,std::move(a)));}
            catch(const HostCallFault&){result=e_invalid_operation;} // 防護：需要呼叫客體的情況已由 listener_call_async 判斷
            for(const auto b:codec.scratch)(void)free_heap(memory,b,state);
            return result;
        }
        if(symbol=="WsGetFaultErrorProperty" || symbol=="WsSetFaultErrorProperty"){
            // (WS_ERROR*, WS_FAULT_ERROR_PROPERTY_ID, value, valueSize)：0 FAULT（取回 WS_FAULT*、設定 WS_FAULT）、
            // 1 ACTION（WS_XML_STRING）、2 HEADER（WS_XML_BUFFER*）。設定為深複製；取回的結構由錯誤物件擁有。
            const auto found=st.errors.find(h(0));if(found==st.errors.end())return e_invalid_argument;
            auto& error=found->second;const auto id=d(1),size=d(3);const auto value=arg(2);
            if(id>2 || !value)return e_invalid_argument;
            const std::uint32_t expected=id==1?4*unit:id==0 && symbol=="WsSetFaultErrorProperty"?8*unit:unit;
            if(size!=expected)return e_invalid_argument;
            if(symbol=="WsSetFaultErrorProperty"){
                switch(id){
                case 0:{auto fault=load_fault(ops,value);release_property(error,0);error.fault=std::move(fault);break;}
                case 1:{auto action=g.required(value).bytes;release_property(error,1);error.action=std::move(action);break;}
                default:{
                    const auto buffer=g.ptr(value);
                    std::optional<std::vector<wsx::Node>> header;if(buffer)header=ops.buffer_nodes(buffer);
                    release_property(error,2);error.header=std::move(header);break;
                }
                }
                return 0;
            }
            writable(value,size);
            switch(id){
            case 0:
                if(error.fault && !error.fault_block){
                    std::uint64_t detail=0;
                    if(error.fault->detail){
                        const auto [handle,buffer]=ops.owned_buffer();detail=handle;
                        for(const auto& n:*error.fault->detail)buffer->add(buffer->eof(),n);
                    }
                    try{error.fault_block=store_fault(ops,*error.fault,detail,ops.allocate);}
                    catch(...){if(detail){st.buffers.erase(detail);(void)free_heap(memory,detail,state);}throw;}
                    error.fault_detail=detail;
                }
                memory.store(GuestAddress{value},bits,error.fault?error.fault_block:0);break;
            case 1:
                if(error.action && !error.action_block && !error.action->empty()){
                    error.action_block=allocate_heap(memory,error.action->size());if(!error.action_block)return e_out_of_memory;
                    g.write(error.action_block,*error.action);
                }
                memory.store(GuestAddress{value},32,error.action?error.action->size():0);
                memory.store(GuestAddress{value+unit},bits,error.action && !error.action->empty()?error.action_block:0);
                memory.store(GuestAddress{value+2*unit},bits,0);memory.store(GuestAddress{value+3*unit},32,0);break;
            default:
                if(error.header && !error.header_buffer){
                    const auto [handle,buffer]=ops.owned_buffer();
                    for(const auto& n:*error.header)buffer->add(buffer->eof(),n);
                    error.header_buffer=handle;
                }
                memory.store(GuestAddress{value},bits,error.header?error.header_buffer:0);break;
            }
            return 0;
        }
        // ======== 堆積 ========
        if(symbol=="WsCreateHeap"){
            // (SIZE_T maxSize, SIZE_T trimSize, properties＝NULL, propertyCount＝0, WS_HEAP**, WS_ERROR*)
            if(arg(2) || d(3))return e_invalid_argument;writable(arg(4),unit);
            const auto handle=allocate_heap(memory,16);if(!handle)return e_out_of_memory;
            st.heaps.emplace(handle,State::Heap{arg(0)&mask,arg(1)&mask,0,{},{}});memory.store(GuestAddress{arg(4)},bits,handle);return 0;
        }
        if(symbol=="WsFreeHeap" || symbol=="WsResetHeap" || symbol=="WsAlloc" || symbol=="WsGetHeapProperty"){
            const auto found=st.heaps.find(h(0));
            if(symbol=="WsFreeHeap"){if(found!=st.heaps.end()){release_heap(found->second);st.heaps.erase(found);(void)free_heap(memory,h(0),state);}return 0;}
            if(found==st.heaps.end())return e_invalid_argument;
            auto& heap=found->second;
            if(symbol=="WsResetHeap"){release_heap(heap);return 0;}
            if(symbol=="WsAlloc"){writable(arg(2),unit);memory.store(GuestAddress{arg(2)},bits,reserve(heap,arg(1)&mask));return 0;}
            // MAX_SIZE 0、TRIM_SIZE 1、REQUESTED_SIZE 2、ACTUAL_SIZE 3（SIZE_T）
            if(!arg(2) || d(1)>3 || d(3)!=unit)return e_invalid_argument;
            memory.store(GuestAddress{arg(2)},bits,d(1)==0?heap.maximum:d(1)==1?heap.trim:heap.used);return 0;
        }
        // ======== 日期時間與字串 ========
        if(symbol=="WsDateTimeToFileTime" || symbol=="WsFileTimeToDateTime"){
            constexpr std::uint64_t epoch=504911232000000000ULL;
            if(!arg(0) || !arg(1))return e_invalid_argument;
            if(symbol=="WsDateTimeToFileTime"){
                const auto ticks=g.u64(arg(0));if(ticks<epoch || ticks>wsx::max_datetime_ticks)return e_invalid_format;
                memory.store(GuestAddress{arg(1)},64,ticks-epoch);return 0;
            }
            const auto filetime=g.u64(arg(0));if(filetime>wsx::max_datetime_ticks-epoch)return e_invalid_format;
            memory.store(GuestAddress{arg(1)},64,filetime+epoch);memory.store(GuestAddress{arg(1)+8},32,0);return 0; // WS_DATETIME_FORMAT_UTC
        }
        if(symbol=="WsXmlStringEquals"){
            if(!arg(0) || !arg(1))return e_invalid_argument;
            return g.required(arg(0)).bytes==g.required(arg(1)).bytes?0U:1U;
        }
        if(symbol=="WsTrimXmlWhitespace"){
            // (WCHAR* chars, ULONG count, WCHAR** trimmed, ULONG* trimmedCount, error)：結果指向原字串內。
            if((d(1) && !arg(0)) || !arg(2) || !arg(3))return e_invalid_argument;
            writable(arg(2),unit);writable(arg(3),4);
            std::uint64_t first=0,last=d(1);
            const auto space=[&](std::uint64_t i){const auto c=memory.load(GuestAddress{arg(0)+2*i},16);return c==0x20 || c==0x09 || c==0x0d || c==0x0a;};
            while(first<last && space(first))++first;
            while(last>first && space(last-1))--last;
            memory.store(GuestAddress{arg(2)},bits,arg(0)+2*first);memory.store(GuestAddress{arg(3)},32,last-first);return 0;
        }
        if(symbol=="WsVerifyXmlNCName"){
            if(!d(1) || !arg(0))return e_invalid_argument;
            std::u16string text(d(1),u'\0');
            for(std::uint32_t i=0;i<d(1);++i)text[i]=static_cast<char16_t>(memory.load(GuestAddress{arg(0)+2ULL*i},16));
            for(std::size_t i=0;i<text.size();){
                std::uint32_t c=text[i++];
                if(c>=0xD800 && c<=0xDBFF){if(i>=text.size() || text[i]<0xDC00 || text[i]>0xDFFF)return e_invalid_format;c=0x10000+((c-0xD800)<<10)+(text[i++]-0xDC00U);}
                else if(c>=0xDC00 && c<=0xDFFF)return e_invalid_format;
                if(i==1?!name_start(c):!name_char(c))return e_invalid_format;
            }
            return 0;
        }
        if(symbol=="WsGetDictionary"){
            // (WS_ENCODING, WS_XML_DICTIONARY**, error)
            if(d(0)>8)return e_invalid_argument;writable(arg(1),unit);
            memory.store(GuestAddress{arg(1)},bits,d(0)<=1?ensure_dictionary():0);return 0;
        }
        // ======== URL ========
        if(symbol=="WsDecodeUrl" || symbol=="WsEncodeUrl" || symbol=="WsCombineUrl"){
            // WS_STRING｛ULONG length; WCHAR* chars｝；WS_HTTP_URL 等五種 URL 結構配置相同：
            // ｛scheme; WS_STRING host; USHORT port; WS_STRING portAsString, path, query, fragment｝。
            constexpr std::uint32_t allow_wildcards=1,no_path_collapse=2,zero_terminate=4;
            const auto flags=d(symbol=="WsCombineUrl"?2:1);if(flags&~7U)return e_invalid_argument;
            auto& heap=heap_of(arg(symbol=="WsCombineUrl"?3:2));
            const unsigned string_size=2*unit,host_at=unit,port_at=host_at+string_size,first_at=port_at+unit,url_size=first_at+4*string_size;
            const auto terminator=(flags&zero_terminate)?1U:0U;
            const auto store_wide=[&](std::uint64_t at,const std::u16string& text){
                const auto block=reserve(heap,(text.size()+terminator)*2);
                for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{block+2*i},16,text[i]);
                if(terminator)memory.store(GuestAddress{block+2*text.size()},16,0);
                memory.store(GuestAddress{at},32,text.size());memory.store(GuestAddress{at+unit},bits,block);};
            const auto host_ok=[&](const std::u16string& host){return !host.empty() && ((host!=u"+" && host!=u"*") || (flags&allow_wildcards));};
            if(symbol=="WsCombineUrl"){
                if(!arg(0) || !arg(1))return e_invalid_argument;writable(arg(4),string_size);
                const auto base=split_url(g.wide(arg(0))),ref=split_url(g.wide(arg(1)));
                const auto supported=[&](const std::u16string& scheme){return std::any_of(url_schemes.begin(),url_schemes.end(),[&](const auto& s){return s.first==scheme;});};
                if(!base.has_scheme || !base.has_authority || !supported(base.scheme))return e_invalid_format;
                UrlParts out;
                const auto clean=[&](const std::u16string& path){return (flags&no_path_collapse)?path:remove_dots(path);};
                if(ref.has_scheme){if(!supported(ref.scheme))return e_invalid_format;out=ref;out.path=clean(ref.path);}
                else{
                    out.scheme=base.scheme;out.has_scheme=true;
                    if(ref.has_authority){out.authority=ref.authority;out.has_authority=true;out.path=clean(ref.path);out.query=ref.query;out.has_query=ref.has_query;}
                    else{
                        out.authority=base.authority;out.has_authority=true;
                        if(ref.path.empty()){out.path=base.path;out.query=ref.has_query?ref.query:base.query;out.has_query=ref.has_query || base.has_query;}
                        else{
                            if(ref.path.front()==u'/')out.path=clean(ref.path);
                            else{
                                std::u16string merged;
                                if(base.path.empty())merged=u"/"+ref.path;
                                else{const auto slash=base.path.rfind(u'/');merged=(slash==std::u16string::npos?std::u16string{}:base.path.substr(0,slash+1))+ref.path;}
                                out.path=clean(merged);
                            }
                            out.query=ref.query;out.has_query=ref.has_query;
                        }
                    }
                    out.fragment=ref.fragment;out.has_fragment=ref.has_fragment;
                }
                if(!host_ok(out.authority.substr(0,out.authority.find(u':'))))return e_invalid_format;
                std::u16string result=out.scheme+u"://"+out.authority+out.path;
                if(out.has_query)result+=u"?"+out.query;
                if(out.has_fragment)result+=u"#"+out.fragment;
                store_wide(arg(4),result);return 0;
            }
            if(!arg(0))return e_invalid_argument;
            if(symbol=="WsDecodeUrl"){
                writable(arg(3),unit);const auto url=g.wide(arg(0));
                const auto separator=url.find(u"://");if(separator==url.npos)return e_invalid_format;
                auto scheme_name=url.substr(0,separator);for(auto& c:scheme_name)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
                const auto scheme=std::find_if(url_schemes.begin(),url_schemes.end(),[&](const auto& item){return item.first==scheme_name;});
                if(scheme==url_schemes.end())return e_invalid_format;
                std::size_t at=separator+3;std::u16string host,port_text;
                if(at<url.size() && url[at]==u'['){const auto close=url.find(u']',at);if(close==url.npos)return e_invalid_format;host=url.substr(at,close-at+1);at=close+1;}
                else{const auto end=url.find_first_of(u":/?#",at);host=url.substr(at,end==url.npos?url.npos:end-at);at=end==url.npos?url.size():end;}
                if(!host_ok(host))return e_invalid_format;
                std::uint32_t port=scheme->second;
                if(at<url.size() && url[at]==u':'){
                    const auto end=url.find_first_of(u"/?#",++at);port_text=url.substr(at,end==url.npos?url.npos:end-at);at=end==url.npos?url.size():end;
                    if(port_text.empty() || port_text.size()>5)return e_invalid_format;port=0;
                    for(const auto c:port_text){if(c<u'0' || c>u'9')return e_invalid_format;port=port*10+static_cast<std::uint32_t>(c-u'0');}
                    if(port>65535)return e_invalid_format;
                }
                const auto part=[&](std::u16string_view stops){const auto end=url.find_first_of(stops,at);auto value=url.substr(at,end==url.npos?url.npos:end-at);at=end==url.npos?url.size():end;return value;};
                bool valid=true;
                const auto unescape=[&](const std::u16string& value){
                    if(value.find(u'%')==value.npos)return value;
                    const auto hex=[](char c){return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;};
                    const auto narrow=utf16_to_utf8_lossy(value);std::string bytes;
                    for(std::size_t i=0;i<narrow.size();++i){
                        if(narrow[i]!='%'){bytes.push_back(narrow[i]);continue;}
                        if(i+2>=narrow.size() || hex(narrow[i+1])<0 || hex(narrow[i+2])<0){valid=false;return value;}
                        bytes.push_back(static_cast<char>(hex(narrow[i+1])*16+hex(narrow[i+2])));i+=2;
                    }
                    return utf8_to_utf16_lossy(bytes);};
                auto path=unescape(part(u"?#"));std::u16string query,fragment;
                if(at<url.size() && url[at]==u'?'){++at;query=unescape(part(u"#"));}
                if(at<url.size() && url[at]==u'#'){++at;fragment=unescape(url.substr(at));}
                if(!valid)return e_invalid_format;
                if(!(flags&no_path_collapse))path=remove_dots(path);
                const auto block=reserve(heap,url_size);memory.fill(GuestAddress{block},0,url_size);
                memory.store(GuestAddress{block},32,static_cast<std::uint32_t>(scheme-url_schemes.begin()));memory.store(GuestAddress{block+port_at},16,port);
                const std::array<std::pair<unsigned,const std::u16string*>,5> texts{{{host_at,&host},{first_at,&port_text},{first_at+string_size,&path},
                    {first_at+2*string_size,&query},{first_at+3*string_size,&fragment}}};
                for(const auto& [offset,text]:texts)if(!text->empty() || terminator)store_wide(block+offset,*text);
                memory.store(GuestAddress{arg(3)},bits,block);return 0;
            }
            const auto scheme_index=g.u32(arg(0));if(scheme_index>=url_schemes.size())return e_invalid_argument;
            writable(arg(3),string_size);
            const auto host=g.wide(arg(0)+host_at),port_text=g.wide(arg(0)+first_at),path=g.wide(arg(0)+first_at+string_size),
                query=g.wide(arg(0)+first_at+2*string_size),fragment=g.wide(arg(0)+first_at+3*string_size);
            const auto port=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+port_at},16));
            if(!host_ok(host))return e_invalid_format;
            const auto escape=[&](const std::u16string& value,std::string_view keep){
                std::u16string out;static constexpr char digits[]="0123456789ABCDEF";
                for(const auto byte:utf16_to_utf8_lossy(value)){
                    const auto c=static_cast<unsigned char>(byte);
                    const bool plain=(c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
                        std::string_view("-._~!$&'()*+,;=:@").find(static_cast<char>(c))!=std::string_view::npos || keep.find(static_cast<char>(c))!=keep.npos;
                    if(plain)out.push_back(static_cast<char16_t>(c));
                    else{out.push_back(u'%');out.push_back(static_cast<char16_t>(digits[c>>4]));out.push_back(static_cast<char16_t>(digits[c&15]));}
                }
                return out;};
            std::u16string url(url_schemes[scheme_index].first);url+=u"://";url+=host;
            if(!port_text.empty()){url.push_back(u':');url+=port_text;}
            else if(port!=url_schemes[scheme_index].second){url.push_back(u':');url+=utf8_to_utf16_lossy(std::to_string(port));}
            url+=escape((flags&no_path_collapse)?path:remove_dots(path),"/");
            if(!query.empty()){url.push_back(u'?');url+=escape(query,"/?");}
            if(!fragment.empty()){url.push_back(u'#');url+=escape(fragment,"/?");}
            store_wide(arg(3),url);return 0;
        }
        // ======== XML 緩衝區 ========
        if(symbol=="WsCreateXmlBuffer"){
            // (heap, properties, count, WS_XML_BUFFER**, error)：WS_XML_BUFFER_PROPERTY_ID 沒有定義任何屬性。
            auto& heap=heap_of(arg(0));if(d(2))return e_invalid_argument;writable(arg(3),unit);
            memory.store(GuestAddress{arg(3)},bits,new_buffer(heap,h(0)).first);return 0;
        }
        if(symbol=="WsRemoveNode"){
            // (const WS_XML_NODE_POSITION*｛buffer, node｝, error)
            if(!arg(0))return e_invalid_argument;
            auto* b=buffer_of(st,g.ptr(arg(0)));if(!b)return e_invalid_argument;
            const auto it=b->find(g.ptr(arg(0)+unit));if(!it)return e_invalid_argument;
            const auto type=(*it)->node.type;
            if(type==wsx::node_end_element || type==wsx::node_end_cdata || type==wsx::node_bof || type==wsx::node_eof)return e_invalid_operation;
            const auto last=b->match(*it);if(!last)return e_invalid_operation; // 還沒有結束節點的元素不能移除
            b->remove(*it,*last);return 0;
        }
        // ======== 讀取器 ========
        if(symbol=="WsCreateReader"){
            writable(arg(2),unit);
            Reader created;
            properties(arg(0),d(1),[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_reader(created.created,id,value,size);});
            created.active=created.created;
            const auto handle=allocate_heap(memory,16);if(!handle)return e_out_of_memory;
            st.readers.emplace(handle,std::move(created));memory.store(GuestAddress{arg(2)},bits,handle);return 0;
        }
        if(symbol=="WsFreeReader"){
            const auto found=st.readers.find(h(0));
            if(found!=st.readers.end()){moved(st,found->second);st.readers.erase(found);(void)free_heap(memory,h(0),state);}
            return 0;
        }
        if(symbol=="WsSetInput" || symbol=="WsSetInputToBuffer"){
            const auto found=st.readers.find(h(0));if(found==st.readers.end())return e_invalid_argument;
            auto& r=found->second;
            auto config=r.created;
            const auto list=symbol=="WsSetInput"?arg(3):arg(2);const auto count=symbol=="WsSetInput"?d(4):d(3);
            properties(list,count,[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_reader(config,id,value,size);});
            if(symbol=="WsSetInputToBuffer"){
                auto* b=buffer_of(st,h(1));if(!b)return e_invalid_argument;
                set_reader_input(r);r.active=config;r.input=Reader::Input::buffer;r.buffer=h(1);r.position=b->bof()->id;return 0;
            }
            const auto encoding=arg(1),input=arg(2);
            if(!encoding && !input){set_reader_input(r);r.active=config;r.input=Reader::Input::empty;return 0;}
            if(!encoding || !input)return e_invalid_argument;
            const auto input_type=g.u32(input);if(input_type!=1 && input_type!=2)return e_invalid_argument;
            if(g.u32(encoding)==2)(void)ensure_dictionary(); // 字典查詢的快速路徑需要已知位址
            std::shared_ptr<DictionaryView> view;auto source=make_source(encoding,config,view);
            std::string data;
            if(input_type==1)data=g.bytes(g.ptr(input+unit),g.u32(input+2*unit));
            else if(!g.ptr(input+unit))return e_invalid_argument;
            set_reader_input(r);r.active=config;r.input=Reader::Input::encoded;r.source=std::move(source);r.dictionaries=std::move(view);
            if(input_type==1){r.source->feed(data);r.source->finish();}
            else{r.stream=true;r.read_callback=g.ptr(input+unit);r.read_state=g.ptr(input+2*unit);}
            return 0;
        }
        if(symbol=="WsGetReaderProperty"){
            // (reader, id, value, valueSize, error)：ROW／COLUMN 為 ULONGLONG，其餘為 ULONG／BOOL／WS_CHARSET。
            const auto found=st.readers.find(h(0));if(found==st.readers.end())return e_invalid_argument;
            auto& r=found->second;const auto id=d(1),size=d(3);
            const bool wide=id==5 || id==6;if(!arg(2) || size!=(wide?8U:4U))return e_invalid_argument;
            const auto& c=r.active;std::uint64_t value=0;
            switch(id){
            case 0:value=c.limits.max_depth;break;case 1:value=c.limits.allow_fragment;break;case 2:value=c.limits.max_attributes;break;
            case 3:value=c.read_declaration;break;
            case 4:case 5:case 6:{
                if(r.input!=Reader::Input::encoded || !r.source->text_encoding())return e_invalid_operation;
                if(id==4)value=r.source->charset();
                else{const auto& n=current(st,r);value=id==5?n.row:n.column;}
                break;
            }
            case 7:value=c.utf8_trim;break;case 8:value=c.stream_buffer;break;case 9:value=r.attribute.has_value();break;
            case 10:value=c.mime_root;break;case 11:value=c.mime_headers;break;case 12:value=c.mime_parts;break;
            case 13:value=c.invalid_references;break;case 14:value=c.limits.max_namespaces;break;
            default:return e_invalid_argument;
            }
            memory.store(GuestAddress{arg(2)},wide?64:32,value);return 0;
        }
        if(symbol=="WsFillReader")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // 非串流輸入或資料已足夠：不需要讀取（需要讀取時由非同步路徑處理）。
            if(r.input==Reader::Input::unset)return e_invalid_operation;
            return 0;});
        if(symbol=="WsGetReaderNode")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            writable(arg(1),unit);
            if(!r.node_block){Image image{unit,{},{}};image.node(current(st,r));r.node_block=place(image);}
            memory.store(GuestAddress{arg(1)},bits,r.node_block);return 0;});
        if(symbol=="WsReadNode")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{(void)current(st,r);advance(st,r);return 0;});
        if(symbol=="WsSkipNode")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            if(r.attribute)wsx::fail(e_invalid_operation);
            const auto type=current(st,r).type;
            if(type==wsx::node_eof)wsx::fail(e_invalid_format);
            if(type!=wsx::node_element){advance(st,r);return 0;}
            std::size_t depth=0;
            do{
                const auto t=current(st,r).type;
                if(t==wsx::node_element)++depth;else if(t==wsx::node_end_element)--depth;else if(t==wsx::node_eof)wsx::fail(e_invalid_format);
                advance(st,r);
            }while(depth);
            return 0;});
        if(symbol=="WsReadStartElement" || symbol=="WsReadEndElement")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            if(r.attribute)wsx::fail(e_invalid_operation);
            skip_space(st,r,true);
            if(current(st,r).type!=(symbol=="WsReadStartElement"?wsx::node_element:wsx::node_end_element))wsx::fail(e_invalid_format);
            advance(st,r);return 0;});
        if(symbol=="WsReadToStartElement")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, localName, ns, BOOL* found, error)
            const auto local=g.name(arg(1)),ns=g.name(arg(2));
            if(arg(3))writable(arg(3),4);
            if(r.attribute)wsx::fail(e_invalid_operation);
            skip_space(st,r,true);
            const auto& n=current(st,r);
            const bool match=n.type==wsx::node_element && (!local || n.local.bytes==local->bytes) && (!ns || n.ns.bytes==ns->bytes);
            if(!match && !arg(3))wsx::fail(e_invalid_format);
            if(arg(3))memory.store(GuestAddress{arg(3)},32,match?1:0);
            return 0;});
        if(symbol=="WsReadStartAttribute")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            if(r.attribute)wsx::fail(e_invalid_operation);
            const auto& n=current(st,r);
            if(n.type!=wsx::node_element)wsx::fail(e_invalid_operation);
            if(d(1)>=n.attributes.size())return e_invalid_argument;
            const auto& a=n.attributes[d(1)];
            wsx::Node value=wsx::Node::of(wsx::node_text);value.text=a.xmlns?wsx::Text::from_utf8(a.ns.bytes):a.value;
            if(value.text.type==wsx::TextType::utf8 && value.text.utf8.bytes.empty())value=wsx::Node::of(wsx::node_eof);
            moved(st,r);r.attribute=d(1);r.attribute_node=std::move(value);r.attribute_scope.reset();return 0;});
        if(symbol=="WsReadEndAttribute")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            if(!r.attribute)wsx::fail(e_invalid_operation);
            moved(st,r);r.attribute.reset();r.attribute_scope.reset();return 0;});
        if(symbol=="WsFindAttribute")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, localName, ns, BOOL required, ULONG* index, error)
            const auto local=g.required(arg(1)),ns=g.required(arg(2));writable(arg(4),4);
            const auto& n=current(st,r);
            if(n.type!=wsx::node_element)wsx::fail(e_invalid_operation);
            for(std::size_t i=0;i<n.attributes.size();++i){
                const auto& a=n.attributes[i];
                if(!a.xmlns && a.local.bytes==local.bytes && a.ns.bytes==ns.bytes){memory.store(GuestAddress{arg(4)},32,i);return 0;}
            }
            if(d(3))wsx::fail(e_invalid_format);
            memory.store(GuestAddress{arg(4)},32,0xFFFFFFFFU); // 找不到：index 為 ULONG_MAX
            return 1;});
        if(symbol=="WsGetXmlAttribute")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, localName, heap, WCHAR** valueChars, ULONG* valueCharCount, error)
            const auto local=g.required(arg(1));auto& heap=heap_of(arg(2));writable(arg(3),unit);writable(arg(4),4);
            std::optional<wsx::Text> value;
            if(r.input==Reader::Input::encoded){
                for(auto level=r.xml_attributes.rbegin();level!=r.xml_attributes.rend() && !value;++level)
                    for(const auto& a:*level)if(a.local.bytes==local.bytes){value=a.value;break;}
            }else if(r.input==Reader::Input::buffer){
                auto& b=require_buffer(st,r.buffer);auto it=buffer_node(b,r.position);
                if(it->node.type!=wsx::node_element)it=parent_of(b,it);
                for(;it!=b.bof() && !value;it=parent_of(b,it))
                    for(const auto& a:it->node.attributes)if(!a.xmlns && a.ns.bytes==wsx::xml_namespace && a.local.bytes==local.bytes){value=a.value;break;}
            }else if(r.input==Reader::Input::unset)wsx::fail(e_invalid_operation);
            if(!value){memory.store(GuestAddress{arg(3)},bits,0);memory.store(GuestAddress{arg(4)},32,0);return 0;}
            const auto text=utf8_to_utf16_lossy(wsx::text_string(*value,bias()));
            const auto block=reserve(heap,text.size()*2);
            for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{block+2*i},16,text[i]);
            memory.store(GuestAddress{arg(3)},bits,block);memory.store(GuestAddress{arg(4)},32,text.size());return 0;});
        if(symbol=="WsReadChars" || symbol=="WsReadCharsUtf8" || symbol=="WsReadBytes")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, buffer, maxCount, ULONG* actualCount, error)：WsReadChars 的數量是 UTF-16 字元數。
            const int mode=symbol=="WsReadChars"?1:symbol=="WsReadCharsUtf8"?2:3;const std::uint64_t scale=mode==1?2:1;
            writable(arg(3),4);if(d(2) && !arg(1))return e_invalid_argument;
            if(d(2))writable(arg(1),std::uint64_t{d(2)}*scale);
            const auto data=take(st,r,mode,std::uint64_t{d(2)}*scale,bias());
            g.write(arg(1),data);memory.store(GuestAddress{arg(3)},32,data.size()/scale);return 0;});
        if(symbol=="WsReadValue")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, WS_VALUE_TYPE, value, valueSize, error)
            if(d(3)!=value_size(d(1)))return e_invalid_argument;writable(arg(2),d(3));
            if(r.content.mode)wsx::fail(e_invalid_operation);
            const auto run=content_run(st,r);const auto text=run_text(run,bias());
            store_value(g,d(1),arg(2),text);skip(st,r,run.nodes);return 0;});
        if(symbol=="WsReadQualifiedName")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, heap, WS_XML_STRING* prefix, WS_XML_STRING* localName, WS_XML_STRING* ns, error)
            auto& heap=heap_of(arg(1));if(!arg(3))return e_invalid_argument;
            writable(arg(3),4*unit);if(arg(2))writable(arg(2),4*unit);if(arg(4))writable(arg(4),4*unit);
            if(r.content.mode)wsx::fail(e_invalid_operation);
            const auto run=content_run(st,r);
            std::string prefix,local;std::optional<std::string> ns;
            if(run.pieces.size()==1 && run.pieces[0]->type==wsx::TextType::qname){
                prefix=run.pieces[0]->prefix.bytes;local=run.pieces[0]->local.bytes;ns=run.pieces[0]->ns.bytes;
            }else{
                const auto text=std::string(wsx::trim(run_text(run,bias())));
                const auto colon=text.find(':');
                if(colon==std::string::npos)local=text;else{prefix=text.substr(0,colon);local=text.substr(colon+1);}
                if(!wsx::ncname(local) || (colon!=std::string::npos && !wsx::ncname(prefix)))wsx::fail(e_invalid_format);
            }
            if(arg(4) && !ns){
                const auto scope=reader_scope(st,r);const auto* bound=scope.lookup(prefix);
                if(!bound)wsx::fail(e_invalid_format);
                ns=bound->bytes;
            }
            skip(st,r,run.nodes);
            heap_string(heap,arg(3),local);
            if(arg(2))heap_string(heap,arg(2),prefix);
            if(arg(4))heap_string(heap,arg(4),*ns);
            return 0;});
        if(symbol=="WsGetNamespaceFromPrefix")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, prefix, BOOL required, const WS_XML_STRING** ns, error)
            const auto prefix=g.required(arg(1));writable(arg(3),unit);
            if(r.input==Reader::Input::unset)wsx::fail(e_invalid_operation);
            const auto scope=reader_scope(st,r);const auto* bound=scope.lookup(prefix.bytes);
            if(!bound){if(d(2))wsx::fail(e_invalid_format);memory.store(GuestAddress{arg(3)},bits,0);return 1;}
            Image image{unit,{},{}};image.string(*bound);const auto block=place(image);r.temporary.push_back(block);
            memory.store(GuestAddress{arg(3)},bits,block);return 0;});
        if(symbol=="WsMoveReader")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, WS_MOVE_TO, BOOL* found, error)：只能用於 XML 緩衝區輸入。
            if(d(1)>11)return e_invalid_argument;if(arg(2))writable(arg(2),4);
            if(r.input!=Reader::Input::buffer || r.attribute)wsx::fail(e_invalid_operation);
            auto& b=require_buffer(st,r.buffer);
            const auto target=buffer_move(b,buffer_node(b,r.position),d(1));
            if(!target && !arg(2))wsx::fail(e_invalid_format);
            if(arg(2))memory.store(GuestAddress{arg(2)},32,target?1:0);
            if(target){moved(st,r);r.position=(*target)->id;}
            return 0;});
        if(symbol=="WsGetReaderPosition" || symbol=="WsSetReaderPosition")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // WS_XML_NODE_POSITION｛WS_XML_BUFFER* buffer; void* node｝
            if(!arg(1))return e_invalid_argument;
            if(r.input!=Reader::Input::buffer || r.attribute)wsx::fail(e_invalid_operation);
            if(symbol=="WsGetReaderPosition"){
                writable(arg(1),2*unit);(void)current(st,r);
                memory.store(GuestAddress{arg(1)},bits,r.buffer);memory.store(GuestAddress{arg(1)+unit},bits,r.position);return 0;
            }
            if(g.ptr(arg(1))!=r.buffer)return e_invalid_argument;
            auto& b=require_buffer(st,r.buffer);const auto id=g.ptr(arg(1)+unit);if(!b.find(id))return e_invalid_argument;
            moved(st,r);r.position=id;return 0;});
        if(symbol=="WsReadXmlBuffer")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, heap, WS_XML_BUFFER**, error)：讀取器必須在 BOF 或元素上。
            auto& heap=heap_of(arg(1));writable(arg(2),unit);
            if(r.attribute)wsx::fail(e_invalid_operation);
            const auto type=current(st,r).type;
            if(type!=wsx::node_bof && type!=wsx::node_element)wsx::fail(e_invalid_operation);
            const auto count=subtree_size(st,r);
            std::vector<wsx::Node> nodes;
            for(std::size_t i=type==wsx::node_bof?1:0;i<count;++i)nodes.push_back(i?peek(st,r,i):current(st,r));
            auto outer=reader_scope(st,r);if(type==wsx::node_element)outer.close();
            close_namespaces(nodes,outer);
            skip(st,r,count);
            const auto [handle,buffer]=new_buffer(heap,h(1));
            for(auto& n:nodes)buffer->add(buffer->eof(),std::move(n));
            memory.store(GuestAddress{arg(2)},bits,handle);return 0;});
        if(symbol=="WsReadXmlBufferFromBytes")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, encoding, properties, count, bytes, byteCount, heap, WS_XML_BUFFER**, error)：encoding 為 NULL 時是自動判斷字元集的文字。
            auto& heap=heap_of(arg(6));writable(arg(7),unit);
            auto config=r.created;
            properties(arg(2),d(3),[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_reader(config,id,value,size);});
            if(arg(1) && g.u32(arg(1))==2)(void)ensure_dictionary();
            std::shared_ptr<DictionaryView> view;
            std::unique_ptr<wsx::Source> source;
            if(arg(1))source=make_source(arg(1),config,view);
            else source=std::make_unique<wsx::TextParser>(config.limits,0,config.read_declaration,config.invalid_references);
            source->feed(g.bytes(arg(4),d(5)));source->finish();
            std::vector<wsx::Node> nodes;
            for(;;){auto n=source->next();if(n.type==wsx::node_eof)break;nodes.push_back(std::move(n));}
            set_reader_input(r);r.active=r.created; // 讀取器之後回到未設定輸入
            const auto [handle,buffer]=new_buffer(heap,h(6));
            for(auto& n:nodes)buffer->add(buffer->eof(),std::move(n));
            memory.store(GuestAddress{arg(7)},bits,handle);return 0;});
        if(symbol=="WsReadArray")return with_reader(arg(0),[&](Reader& r)->std::uint32_t{
            // (reader, localName, ns, valueType, array, arraySize, itemOffset, itemCount, ULONG* actualItemCount, error)
            const auto local=g.required(arg(1)),ns=g.required(arg(2));const auto size=value_size(d(3));
            if(!arg(8))return e_invalid_argument;writable(arg(8),4);
            const std::uint64_t end=std::uint64_t{d(6)}+d(7);
            if(end*size>d(5) || (d(7) && !arg(4)))return e_invalid_argument;
            if(r.attribute)wsx::fail(e_invalid_operation);
            std::uint32_t read=0;
            for(;read<d(7);++read){
                skip_space(st,r,true);
                const auto& n=current(st,r);
                if(n.type!=wsx::node_element || n.local.bytes!=local.bytes || n.ns.bytes!=ns.bytes)break;
                advance(st,r);
                const auto run=content_run(st,r);const auto text=run_text(run,bias());
                store_value(g,d(3),arg(4)+(std::uint64_t{d(6)}+read)*size,text);skip(st,r,run.nodes);
                skip_space(st,r,true);
                if(current(st,r).type!=wsx::node_end_element)wsx::fail(e_invalid_format);
                advance(st,r);
            }
            memory.store(GuestAddress{arg(8)},32,read);return 0;});
        // ======== 寫入器 ========
        if(symbol=="WsCreateWriter"){
            writable(arg(2),unit);
            Writer created;
            properties(arg(0),d(1),[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_writer(created.created,id,value,size);});
            created.active=created.created;
            const auto handle=allocate_heap(memory,16);if(!handle)return e_out_of_memory;
            st.writers.emplace(handle,std::move(created));memory.store(GuestAddress{arg(2)},bits,handle);return 0;
        }
        if(symbol=="WsFreeWriter"){
            const auto found=st.writers.find(h(0));
            if(found!=st.writers.end()){
                retire(st,found->second.bytes_block);writer_moved(found->second);
                st.writers.erase(found);(void)free_heap(memory,h(0),state);
            }
            return 0;
        }
        if(symbol=="WsSetOutput" || symbol=="WsSetOutputToBuffer"){
            const auto found=st.writers.find(h(0));if(found==st.writers.end())return e_invalid_argument;
            auto& w=found->second;
            auto config=w.created;
            const auto list=symbol=="WsSetOutput"?arg(3):arg(2);const auto count=symbol=="WsSetOutput"?d(4):d(3);
            properties(list,count,[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_writer(config,id,value,size);});
            const auto reset=[&]{
                retire(st,w.bytes_block);writer_moved(w);w.encoder.reset();w.core.reset();w.core.sink=nullptr;w.core.raw=false;
                w.output=Writer::Output::unset;w.stream=false;w.write_callback=w.write_state=0;w.dynamic_callback=w.dynamic_state=0;
                w.asked.clear();w.buffer=0;w.encoding=0;w.flushed=0;w.faulted=false;w.active=config;w.core.settings=config.settings;};
            if(symbol=="WsSetOutputToBuffer"){
                auto* b=buffer_of(st,h(1));if(!b)return e_invalid_argument;
                reset();w.output=Writer::Output::buffer;w.buffer=h(1);
                auto target=std::make_unique<wsx::BufferTarget>();target->buffer=b;w.encoder=std::move(target);w.core.sink=w.encoder.get();
                restart_at(st,w,b->eof()->id);return 0;
            }
            const auto encoding=arg(1),output=arg(2);
            if(!encoding){reset();return 0;} // 之後的寫入都會失敗
            if(!output)return e_invalid_argument;
            const auto output_type=g.u32(output);if(output_type!=1 && output_type!=2)return e_invalid_argument;
            if(output_type==2 && !g.ptr(output+unit))return e_invalid_argument;
            std::uint32_t kind=0;std::uint64_t callback=0,callback_state=0;
            auto encoder=make_encoder(encoding,config,kind,callback,callback_state);
            reset();
            w.encoding=kind;w.encoder=std::move(encoder);w.dynamic_callback=callback;w.dynamic_state=callback_state;
            w.output=Writer::Output::encoded;w.core.sink=w.encoder.get();w.core.raw=kind==4;
            if(kind==4)w.core.settings.limits.allow_fragment=true;
            if(output_type==2){w.stream=true;w.write_callback=g.ptr(output+unit);w.write_state=g.ptr(output+2*unit);}
            return 0;
        }
        if(symbol=="WsGetWriterProperty"){
            // (writer, id, value, valueSize, error)
            const auto found=st.writers.find(h(0));if(found==st.writers.end())return e_invalid_argument;
            auto& w=found->second;const auto id=d(1),size=d(3);if(!arg(2))return e_invalid_argument;
            const auto& c=w.active;
            const bool encoded=w.output==Writer::Output::encoded && w.encoder;
            if(id==7 || id==9 || id==12){
                if(size!=2*unit)return e_invalid_argument;
                if(id==12){memory.store(GuestAddress{arg(2)},32,c.initial_length);memory.store(GuestAddress{arg(2)+unit},bits,c.initial_bytes);return 0;}
                if(!encoded || w.stream)return e_invalid_operation;
                const auto out=w.encoder->snapshot(); // 查詢不改變狀態：尚未湊滿的 base64 只補在副本
                // BUFFERS：WS_BUFFERS｛count, WS_BYTES*｝＋一個 WS_BYTES；BYTES：WS_BYTES｛length, bytes｝
                const auto header=id==7?2*unit:0U;
                const auto block=allocate_heap(memory,header+out.size()+1);if(!block)return e_out_of_memory;
                retire(st,w.bytes_block);w.bytes_block=block;
                const auto data=block+header;g.write(data,out);
                if(id==7){
                    memory.store(GuestAddress{block},32,out.size());memory.store(GuestAddress{block+unit},bits,data);
                    memory.store(GuestAddress{arg(2)},32,1);memory.store(GuestAddress{arg(2)+unit},bits,block);
                }else{memory.store(GuestAddress{arg(2)},32,out.size());memory.store(GuestAddress{arg(2)+unit},bits,data);}
                return 0;
            }
            if(size!=4)return e_invalid_argument;
            std::uint64_t value=0;
            switch(id){
            case 0:value=c.settings.limits.max_depth;break;case 1:value=c.settings.limits.allow_fragment;break;case 2:value=c.settings.limits.max_attributes;break;
            case 3:value=c.declaration;break;case 4:value=c.indent;break;case 5:value=c.trim;break;
            case 6:if(!encoded || w.encoding!=1)return e_invalid_operation;value=static_cast<const wsx::TextEncoder&>(*w.encoder).charset();break;
            case 8:value=c.max_buffer;break;case 10:value=w.core.in_attribute();break;case 11:value=c.mime_buffer;break;
            case 13:value=c.invalid_references;break;case 14:value=c.settings.limits.max_namespaces;break;
            case 15:if(!encoded)return e_invalid_operation;value=w.flushed+w.encoder->out.size();break;
            case 16:if(!encoded)return e_invalid_operation;value=w.core.close_cost();break;
            case 17:value=c.settings.compress_empty;break;case 18:value=c.settings.emit_full;break;
            default:return e_invalid_argument;
            }
            memory.store(GuestAddress{arg(2)},32,value);return 0;
        }
        if(symbol=="WsFlushWriter")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            if(w.output==Writer::Output::unset)return e_invalid_operation;
            return 0;}); // 緩衝區輸出或資料不足 minSize：不需要送出（需要時由非同步路徑處理）
        if(symbol=="WsWriteStartElement")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            const auto prefix=g.name(arg(1));const auto local=g.required(arg(2)),ns=g.required(arg(3));
            writer_moved(w);w.core.start_element(prefix?&*prefix:nullptr,local,ns);return 0;});
        if(symbol=="WsWriteEndStartElement")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{writer_moved(w);w.core.end_start_element();return 0;});
        if(symbol=="WsWriteEndElement")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{writer_moved(w);w.core.end_element();return 0;});
        if(symbol=="WsWriteXmlnsAttribute")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            const auto prefix=g.name(arg(1));const auto ns=g.required(arg(2));
            w.core.xmlns_attribute(prefix?&*prefix:nullptr,ns,d(3)!=0);return 0;});
        if(symbol=="WsWriteStartAttribute")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            const auto prefix=g.name(arg(1));const auto local=g.required(arg(2)),ns=g.required(arg(3));
            w.core.start_attribute(prefix?&*prefix:nullptr,local,ns,d(4)!=0);return 0;});
        if(symbol=="WsWriteEndAttribute")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{w.core.end_attribute();return 0;});
        if(symbol=="WsWriteStartCData")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{writer_moved(w);w.core.start_cdata();return 0;});
        if(symbol=="WsWriteEndCData")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{writer_moved(w);w.core.end_cdata();return 0;});
        if(symbol=="WsWriteChars" || symbol=="WsWriteCharsUtf8" || symbol=="WsWriteBytes")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            // (writer, 資料, 數量, error)：WsWriteChars 的數量是 UTF-16 字元數。
            const std::uint64_t count=d(2);if(count && !arg(1))return e_invalid_argument;
            const auto data=g.bytes(arg(1),count*(symbol=="WsWriteChars"?2:1));
            writer_moved(w);
            if(symbol=="WsWriteBytes"){w.core.text(wsx::Text::from_bytes(data),wsx::write_bytes);return 0;}
            if(symbol=="WsWriteChars"){w.core.text(wsx::Text::from_utf8(wsx::utf16le_to_utf8(data)),wsx::write_chars);return 0;}
            if(!wsx::valid_utf8(data))wsx::fail(e_invalid_format);
            w.core.text(wsx::Text::from_utf8(data),wsx::write_utf8);return 0;});
        if(symbol=="WsWriteText")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            auto t=g.text(arg(1));
            const int kind=t.type==wsx::TextType::utf8?wsx::write_text_utf8:t.type==wsx::TextType::utf16?wsx::write_text_utf16:
                           t.type==wsx::TextType::base64?wsx::write_text_base64:wsx::write_text_other;
            if(t.type==wsx::TextType::utf8 && !wsx::valid_utf8(t.utf8.bytes))wsx::fail(e_invalid_format);
            writer_moved(w);w.core.text(std::move(t),kind);return 0;});
        if(symbol=="WsWriteQualifiedName")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            const auto prefix=g.name(arg(1));const auto local=g.required(arg(2));const auto ns=g.name(arg(3));
            writer_moved(w);w.core.qualified_name(prefix?&*prefix:nullptr,local,ns?&*ns:nullptr);return 0;});
        if(symbol=="WsWriteValue")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            if(d(3)!=value_size(d(1)) || !arg(2))return e_invalid_argument;
            auto t=value_text(g,d(1),arg(2));writer_moved(w);w.core.text(std::move(t),wsx::write_value);return 0;});
        if(symbol=="WsWriteArray")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            // (writer, localName, ns, valueType, array, arraySize, itemOffset, itemCount, error)
            const auto local=g.required(arg(1)),ns=g.required(arg(2));const auto size=value_size(d(3));
            const std::uint64_t end=std::uint64_t{d(6)}+d(7);
            if(end*size>d(5) || (d(7) && !arg(4)))return e_invalid_argument;
            std::vector<wsx::Text> values;
            for(std::uint32_t i=0;i<d(7);++i)values.push_back(value_text(g,d(3),arg(4)+(std::uint64_t{d(6)}+i)*size));
            writer_moved(w);
            for(auto& v:values){w.core.start_element(nullptr,local,ns);w.core.text(std::move(v),wsx::write_value);w.core.end_element();}
            return 0;});
        if(symbol=="WsWriteNode")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            const auto n=g.node(arg(1));writer_moved(w);w.core.node(n);return 0;});
        if(symbol=="WsWriteXmlBuffer")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            auto* b=buffer_of(st,h(1));if(!b)return e_invalid_argument;
            std::vector<wsx::Node> nodes;
            for(auto it=std::next(b->bof());it!=b->eof();++it)nodes.push_back(it->node);
            copy_nodes(w,nodes,false);return 0;});
        if(symbol=="WsCopyNode")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            const auto found=st.readers.find(h(1));if(found==st.readers.end())return e_invalid_argument;
            auto& r=found->second;if(r.dictionaries)r.dictionaries->memory=&memory;
            if(r.faulted)return object_faulted;
            std::vector<wsx::Node> nodes;std::size_t count=0;
            try{
                if(r.attribute)wsx::fail(e_invalid_operation);
                count=subtree_size(st,r);
                const bool bof=current(st,r).type==wsx::node_bof;
                for(std::size_t i=bof?1:0;i<count;++i)nodes.push_back(i?peek(st,r,i):current(st,r));
            }catch(const wsxml::Failure& f){if(f.code!=e_invalid_argument)r.faulted=true;throw;}
            copy_nodes(w,nodes,w.active.settings.compress_empty);
            try{skip(st,r,count);}catch(const wsxml::Failure& f){r.faulted=true;throw;}
            return 0;});
        if(symbol=="WsWriteXmlBufferToBytes"){
          // 先取走回呼取得的工作階段 ID，任何返回路徑都不會殘留給下一次呼叫
          auto session=std::exchange(st.pending_session,{});
          return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            // (writer, buffer, encoding, properties, count, heap, void** bytes, ULONG* byteCount, error)：encoding 為 NULL 時是 UTF-8 文字。
            auto* b=buffer_of(st,h(1));if(!b)return e_invalid_argument;
            auto& heap=heap_of(arg(5));writable(arg(6),unit);writable(arg(7),4);
            auto config=w.created;
            properties(arg(3),d(4),[&](std::uint32_t id,std::uint64_t value,std::uint32_t size){apply_writer(config,id,value,size);});
            std::uint32_t kind=1;std::uint64_t callback=0,callback_state=0;std::unique_ptr<wsx::Encoder> encoder;
            if(arg(2))encoder=make_encoder(arg(2),config,kind,callback,callback_state);
            else{auto text=std::make_unique<wsx::TextEncoder>(1,config.indent,bias(),config.invalid_references);if(config.declaration)text->declaration();encoder=std::move(text);}
            if(kind==2)static_cast<wsx::BinaryEncoder&>(*encoder).session=std::move(session);
            wsx::Writer core;core.settings=config.settings;core.sink=encoder.get();core.raw=kind==4;
            if(kind==4)core.settings.limits.allow_fragment=true;
            for(auto it=std::next(b->bof());it!=b->eof();++it)core.node(it->node,it->node.type==wsx::node_element && !it->node.empty);
            encoder->settle();
            const auto block=reserve(heap,encoder->out.size());g.write(block,encoder->out);
            // 寫入器之後的狀態未定義：回到未設定輸出
            retire(st,w.bytes_block);writer_moved(w);w.encoder.reset();w.core.reset();w.core.sink=nullptr;w.output=Writer::Output::unset;w.stream=false;
            memory.store(GuestAddress{arg(6)},bits,block);memory.store(GuestAddress{arg(7)},32,encoder->out.size());return 0;});
        }
        if(symbol=="WsMoveWriter" || symbol=="WsGetWriterPosition" || symbol=="WsSetWriterPosition")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            if(symbol=="WsMoveWriter"){if(d(1)>11)return e_invalid_argument;if(arg(2))writable(arg(2),4);}
            else if(!arg(1))return e_invalid_argument;
            if(!is_buffer_output(w))wsx::fail(e_invalid_operation);
            auto& b=require_buffer(st,w.buffer);auto& target=static_cast<wsx::BufferTarget&>(*w.encoder);
            if(symbol=="WsGetWriterPosition"){
                if(w.core.pending() || w.core.in_attribute())wsx::fail(e_invalid_operation);
                writable(arg(1),2*unit);(void)buffer_node(b,target.before);
                memory.store(GuestAddress{arg(1)},bits,w.buffer);memory.store(GuestAddress{arg(1)+unit},bits,target.before);return 0;
            }
            if(w.core.depth() || w.core.in_attribute())wsx::fail(e_invalid_operation);
            if(symbol=="WsSetWriterPosition"){
                if(g.ptr(arg(1))!=w.buffer)return e_invalid_argument;
                const auto id=g.ptr(arg(1)+unit);if(!b.find(id))return e_invalid_argument;
                writer_moved(w);restart_at(st,w,id);return 0;
            }
            const auto destination=buffer_move(b,buffer_node(b,target.before),d(1));
            if(!destination && !arg(2))wsx::fail(e_invalid_format);
            if(arg(2))memory.store(GuestAddress{arg(2)},32,destination?1:0);
            if(destination){writer_moved(w);restart_at(st,w,(*destination)->id);}
            return 0;});
        if(symbol=="WsGetPrefixFromNamespace")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            // (writer, ns, BOOL required, const WS_XML_STRING** prefix, error)
            const auto ns=g.required(arg(1));writable(arg(3),unit);
            if(w.output==Writer::Output::unset)wsx::fail(e_invalid_operation);
            const auto prefix=w.core.committed_prefix(ns.bytes);
            if(!prefix){if(d(2))wsx::fail(e_invalid_format);memory.store(GuestAddress{arg(3)},bits,0);return 1;}
            Image image{unit,{},{}};image.string(wsx::Name(*prefix));const auto block=place(image);w.temporary.push_back(block);
            memory.store(GuestAddress{arg(3)},bits,block);return 0;});
        if(symbol=="WsPullBytes")return with_writer(arg(0),[&](Writer& w)->std::uint32_t{
            // 非同步路徑已呼叫回呼收集內容；回呼失敗時傳回其 HRESULT。
            if(!arg(1))return e_invalid_argument;
            const auto failure=st.pending_failure;st.pending_failure=0;
            auto data=std::move(st.pending_bytes);st.pending_bytes.clear();
            if(failure)return failure;
            writer_moved(w);
            if(!data.empty())w.core.text(wsx::Text::from_bytes(std::move(data)),wsx::write_bytes);
            return 0;});
        return e_invalid_operation;
    };
    std::uint32_t result;
    try{result=run();}
    catch(const MemoryFault&){result=e_invalid_argument;}
    catch(const wsxml::Failure& f){result=f.code;}
    for(const auto block:st.garbage)(void)free_heap(memory,block,state);
    st.garbage.clear();
    arg.return_to(state,result);return std::nullopt;
}
} // namespace x64arm
