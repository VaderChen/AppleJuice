// propsys.dll 的屬性系統：IPropertySystem、IPropertyDescription（含清單與列舉型別）及 .propdesc 結構描述登錄。
// 系統屬性的名稱與鍵沿用 windows_property_keys 的公開目錄；目錄尚無型別資料，系統屬性的型別回報為 VT_NULL（Any），
// 格式化依值本身的型別（與未登錄屬性鍵的官方行為相同）。第三方結構描述以 PSRegisterPropertySchema 登錄於沙箱
// HKLM，跨程序共用；檔案依路徑與中繼資料快取解析結果。
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_property_keys.hpp"
#include "x64arm/windows_guid.hpp"
#include "x64arm/unicode.hpp"
#include "registry_direct_write.hpp"
#include "shell_size_text.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <functional>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace x64arm {
namespace {
constexpr std::uint32_t s_ok=0,s_false=1,inplace_truncated=0x000401a0U,e_invalid=0x80070057U,e_pointer=0x80004003U,
    e_nointerface=0x80004002U,e_outofmemory=0x8007000eU,e_fail=0x80004005U,e_notimpl=0x80004001U,
    not_found=0x8002802bU,insufficient_buffer=0x8007007aU,file_not_found=0x80070002U;
constexpr std::uint16_t vt_empty=0,vt_null=1,vt_i2=2,vt_i4=3,vt_r8=5,vt_bstr=8,vt_bool=11,vt_i1=16,vt_ui1=17,vt_ui2=18,
    vt_ui4=19,vt_i8=20,vt_ui8=21,vt_int=22,vt_uint=23,vt_lpwstr=31,vt_filetime=64,vt_blob=65,vt_stream=66,vt_cf=71,
    vt_clsid=72,vt_unknown=13,vt_vector=0x1000;
constexpr std::uint32_t pdtf_system=0x80000000U,pdtf_viewable=0x80,pdtf_queryable=0x100,pdtf_fulltext=0x40;
constexpr std::uint32_t pdvf_hidden=0x800;
constexpr std::u16string_view schema_list=u"\x02\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertySchema";
constexpr std::u16string_view handler_root=u"\x02\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers";

struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}

constexpr WindowsGuid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    WindowsGuid g{};for(unsigned i=0;i<4;++i)g[i]=static_cast<std::uint8_t>(a>>(8*i));
    g[4]=static_cast<std::uint8_t>(b);g[5]=static_cast<std::uint8_t>(b>>8);g[6]=static_cast<std::uint8_t>(c);g[7]=static_cast<std::uint8_t>(c>>8);
    for(unsigned i=0;i<8;++i)g[8+i]=d[i];return g;
}
constexpr auto iid_unknown=make_guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr auto iid_system=make_guid(0xca724e8a,0xc3e6,0x442b,{0x88,0xa4,0x6f,0xb0,0xdb,0x80,0x35,0xa3});
constexpr auto iid_description=make_guid(0x6f79d558,0x3e96,0x4549,{0xa1,0xd1,0x7d,0x75,0xd2,0x28,0x88,0x14});
constexpr auto iid_list=make_guid(0x1f9fc1d0,0xc39b,0x4b26,{0x81,0x7f,0x01,0x19,0x67,0xd3,0x44,0x0e});
constexpr auto iid_enum_list=make_guid(0xa99400f4,0x3d84,0x4557,{0x94,0xba,0x12,0x42,0xfb,0x2c,0xc9,0xa6});
constexpr auto iid_enum_type=make_guid(0x11e1fbf9,0x2d56,0x4a6b,{0x8d,0xb3,0x7c,0xd1,0x93,0xa4,0x71,0xf2});

// PROPENUMTYPE：PET_DISCRETEVALUE 0、PET_RANGEDVALUE 1。
struct EnumEntry {std::uint32_t kind{};std::u16string value;std::int64_t minimum{};std::optional<std::int64_t> set;std::u16string text;};
struct PropDef {
    WindowsPropertyKey key{};std::u16string name;std::uint16_t type=vt_null;bool system=false;
    std::u16string label,invitation;
    std::uint32_t type_flags=0,view_flags=0,width=20,display=0,grouping=0,relative=0,sort=0,aggregation=0,condition=1,operation=1;
    std::u16string boolean_format=u"YesNo";
    std::uint32_t number_format=0,duration_format=1; // numberFormat formatAs（General…Duration）、formatDurationAs（hh:mm、hh:mm:ss、hh:mm:ss.fff）
    std::vector<EnumEntry> enums;std::u16string default_text;bool value_for_default=false;
};
using Def=std::shared_ptr<const PropDef>;
struct ListItem {Def def;std::uint32_t view_flags{};};
struct Object {
    enum class Kind {System,Description,List,EnumList,EnumType} kind{};
    std::uint32_t references=1;Def def;std::uint32_t view_flags{};std::vector<ListItem> items;std::size_t index{};
};
struct SchemaFile {FileMetadata metadata;std::vector<Def> defs;};
}

struct PropertySystemState {
    std::map<std::uint64_t,Object> objects;
    std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::map<std::u16string,SchemaFile> files;   // 展開後的完整路徑 → 解析結果
    std::uint64_t system_object=0;
};

namespace {
std::u16string lower(std::u16string_view s){std::u16string out(s);for(auto& c:out)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return out;}
bool blank(std::u16string_view s){return std::all_of(s.begin(),s.end(),[](char16_t c){return c==u' ' || c==u'\t' || c==u'\r' || c==u'\n';});}
std::u16string trim(std::u16string_view s){
    std::size_t a=0,b=s.size();while(a<b && (s[a]==u' ' || s[a]==u'\t'))++a;while(b>a && (s[b-1]==u' ' || s[b-1]==u'\t'))--b;
    return std::u16string(s.substr(a,b-a));
}
std::optional<std::int64_t> integer_text(std::u16string_view s){
    const auto t=trim(s);if(t.empty())return std::nullopt;std::size_t i=0;bool negative=false;
    if(t[0]==u'-' || t[0]==u'+'){negative=t[0]==u'-';i=1;}if(i>=t.size())return std::nullopt;
    std::uint64_t v=0;
    for(;i<t.size();++i){if(t[i]<u'0' || t[i]>u'9')return std::nullopt;const auto d=static_cast<std::uint64_t>(t[i]-u'0');
        if(v>(UINT64_MAX-d)/10)return std::nullopt;v=v*10+d;}
    if(negative){if(v>static_cast<std::uint64_t>(INT64_MAX)+1)return std::nullopt;return static_cast<std::int64_t>(0-v);}
    if(v>static_cast<std::uint64_t>(INT64_MAX))return std::nullopt;return static_cast<std::int64_t>(v);
}
bool integer_type(std::uint16_t t){return t==vt_i1 || t==vt_ui1 || t==vt_i2 || t==vt_ui2 || t==vt_i4 || t==vt_ui4 || t==vt_i8 || t==vt_ui8 || t==vt_int || t==vt_uint;}
unsigned integer_bytes(std::uint16_t t){return t==vt_i1 || t==vt_ui1?1U:t==vt_i2 || t==vt_ui2?2U:t==vt_i8 || t==vt_ui8?8U:4U;}
bool integer_signed(std::uint16_t t){return t==vt_i1 || t==vt_i2 || t==vt_i4 || t==vt_i8 || t==vt_int;}
bool fits(std::uint16_t t,std::int64_t v){
    const auto bytes=integer_bytes(t);if(bytes==8)return integer_signed(t) || v>=0;
    const auto bits=bytes*8;
    if(integer_signed(t))return v>=-(std::int64_t{1}<<(bits-1)) && v<(std::int64_t{1}<<(bits-1));
    return v>=0 && v<(std::int64_t{1}<<bits);
}
// 列舉值以屬性的基本型別存放；Any／字串型別以字串比對。
bool valid_enum_value(std::uint16_t base,std::u16string_view text){
    if(integer_type(base)){const auto v=integer_text(text);return v && fits(base,*v);}
    if(base==vt_bool){const auto t=lower(trim(text));return t==u"true" || t==u"false" || t==u"0" || t==u"1" || t==u"-1";}
    if(base==vt_r8){try{(void)std::stod(utf16_to_utf8(trim(text)));return true;}catch(...){return false;}}
    return base==vt_lpwstr || base==vt_null || base==vt_bstr;
}

std::u16string attribute(xmlNode* node,const char* name){
    xmlChar* value=xmlGetProp(node,reinterpret_cast<const xmlChar*>(name));if(!value)return {};
    std::u16string out;try{out=utf8_to_utf16(reinterpret_cast<const char*>(value));}catch(...){xmlFree(value);throw;}
    xmlFree(value);return out;
}
bool has_attribute(xmlNode* node,const char* name){return xmlHasProp(node,reinterpret_cast<const xmlChar*>(name))!=nullptr;}
bool named(xmlNode* node,const char* name){return node && node->type==XML_ELEMENT_NODE && xmlStrcmp(node->name,reinterpret_cast<const xmlChar*>(name))==0;}
xmlNode* child(xmlNode* node,const char* name){
    xmlNode* last=nullptr;for(auto* c=node?node->children:nullptr;c;c=c->next)if(named(c,name))last=c; // 重複時以最後一個為準
    return last;
}
std::optional<bool> boolean(xmlNode* node,const char* name){
    if(!node || !has_attribute(node,name))return std::nullopt;const auto t=trim(attribute(node,name));
    if(t==u"true" || t==u"1")return true;if(t==u"false" || t==u"0")return false;fail(e_fail);
}
template<std::size_t N> std::optional<std::uint32_t> choice(xmlNode* node,const char* name,const std::array<std::u16string_view,N>& values){
    if(!node || !has_attribute(node,name))return std::nullopt;const auto t=trim(attribute(node,name));
    for(std::size_t i=0;i<N;++i)if(t==values[i])return static_cast<std::uint32_t>(i);
    fail(e_fail);
}

std::uint16_t type_of(std::u16string_view name){
    static constexpr std::pair<std::u16string_view,std::uint16_t> table[]{
        {u"Any",vt_null},{u"Null",vt_null},{u"String",vt_lpwstr},{u"Boolean",vt_bool},{u"Byte",vt_ui1},{u"Buffer",vt_ui1|vt_vector},
        {u"Int16",vt_i2},{u"UInt16",vt_ui2},{u"Int32",vt_i4},{u"UInt32",vt_ui4},{u"Int64",vt_i8},{u"UInt64",vt_ui8},{u"Double",vt_r8},
        {u"DateTime",vt_filetime},{u"Guid",vt_clsid},{u"Blob",vt_blob},{u"Stream",vt_stream},{u"Clipboard",vt_cf},{u"Object",vt_unknown}};
    for(const auto& [n,t]:table)if(n==name)return t;
    fail(e_fail);
}

// 一筆 <propertyDescription>；格式錯誤時拋出，由呼叫者略過該筆（登錄結果為 INPLACE_S_TRUNCATED）。
PropDef parse_description(xmlNode* node){
    PropDef d;d.name=trim(attribute(node,"name"));
    if(d.name.empty() || d.name.size()>64)fail(e_fail);
    const auto format=parse_windows_guid(trim(attribute(node,"formatID")),true);if(!format)fail(e_fail);
    const auto id=integer_text(attribute(node,"propID"));if(!id || *id<2 || *id>UINT32_MAX)fail(e_fail);
    std::copy(format->begin(),format->end(),d.key.begin());for(unsigned i=0;i<4;++i)d.key[16+i]=static_cast<std::uint8_t>(static_cast<std::uint64_t>(*id)>>(8*i));
    auto* type=child(node,"typeInfo");auto* label=child(node,"labelInfo");auto* display=child(node,"displayInfo");
    std::u16string type_name=u"Any";if(type && has_attribute(type,"type"))type_name=trim(attribute(type,"type"));
    d.type=type_of(type_name);
    const auto flag=[&](const char* name,std::uint32_t bit,bool fallback){if(boolean(type,name).value_or(fallback))d.type_flags|=bit;};
    const bool multiple=boolean(type,"multipleValues").value_or(false),innate=boolean(type,"isInnate").value_or(false);
    if(multiple){d.type_flags|=0x1;if(d.type!=vt_null && !(d.type&vt_vector))d.type|=vt_vector;}
    if(innate)d.type_flags|=0x2;
    flag("isGroup",0x4,false);flag("canGroupBy",0x8,false);flag("canStackBy",0x10,false);flag("isTreeProperty",0x20,false);
    flag("includeInFullTextQuery",0x40,false);flag("isViewable",0x80,false);flag("isQueryable",0x100,false);
    flag("canBePurged",0x200,!innate);flag("searchRawValue",0x400,false);
    static constexpr std::array<std::u16string_view,8> grouping{u"Discrete",u"Alphanumeric",u"Size",u"Dynamic",u"Date",u"Percent",u"Enumerated",u"TimeRelative"};
    if(const auto g=choice(type,"groupingRange",grouping)){if(*g==7)fail(e_fail);d.grouping=*g;} // TimeRelative 沒有對應的 PDGR 值
    static constexpr std::array<std::u16string_view,8> aggregation{u"Default",u"First",u"Sum",u"Average",u"DateRange",u"Union",u"Maximum",u"Minimum"};
    d.aggregation=choice(type,"aggregationType",aggregation).value_or(0);
    static constexpr std::array<std::u16string_view,6> condition{u"None",u"String",u"Size",u"DateTime",u"Boolean",u"Number"};
    d.condition=choice(type,"conditionType",condition).value_or(1);
    static constexpr std::array<std::u16string_view,5> operation{u"Equal",u"NotEqual",u"LessThan",u"GreaterThan",u"Contains"};
    static constexpr std::uint32_t operations[]{1,2,3,4,9}; // CONDITION_OPERATION：COP_EQUAL…COP_VALUE_CONTAINS
    d.operation=operations[choice(type,"defaultOperation",operation).value_or(0)];
    if(label){
        d.label=attribute(label,"label");d.invitation=attribute(label,"invitationText");
        // labelInfo 文件寫 SmallestLargest，PROPDESC_SORTDESCRIPTION 名為 PDSD_SMALLEST_BIGGEST；兩種寫法都接受。
        static constexpr std::array<std::u16string_view,6> sort{u"General",u"AToZ",u"LowestHighest",u"SmallestLargest",u"OldestNewest",u"SmallestBiggest"};
        const auto sorted=choice(label,"sortDescription",sort).value_or(0);d.sort=sorted==5?3U:sorted;
        if(boolean(label,"hideLabel").value_or(false))d.view_flags|=0x200;
    }
    // displayType 預設依型別：數值為 Number、Boolean、DateTime，其餘為 String。
    const auto base=static_cast<std::uint16_t>(d.type&0xfff);
    d.display=integer_type(base) || base==vt_r8?1U:base==vt_bool?2U:base==vt_filetime?3U:0U;
    d.relative=base==vt_filetime?1U:0U;
    if(display){
        if(has_attribute(display,"defaultColumnWidth")){const auto w=integer_text(attribute(display,"defaultColumnWidth"));if(!w || *w<0 || *w>UINT32_MAX)fail(e_fail);d.width=static_cast<std::uint32_t>(*w);}
        static constexpr std::array<std::u16string_view,6> types{u"String",u"Number",u"Boolean",u"DateTime",u"Enumerated",u"Enumeration"};
        if(const auto t=choice(display,"displayType",types))d.display=*t==5?4U:*t;
        static constexpr std::array<std::u16string_view,3> alignment{u"Left",u"Center",u"Right"};
        if(const auto a=choice(display,"alignment",alignment))d.view_flags|=*a==1?0x1U:*a==2?0x2U:0U;
        static constexpr std::array<std::u16string_view,11> relative{u"General",u"Date",u"Size",u"Count",u"Revision",u"Length",u"Duration",u"Speed",u"Rate",u"Rating",u"Priority"};
        if(const auto r=choice(display,"relativeDescriptionType",relative))d.relative=*r;
        static constexpr std::array<std::u16string_view,2> direction{u"Ascending",u"Descending"};
        if(choice(display,"defaultSortDirection",direction).value_or(0)==1)d.view_flags|=0x10;
        // numberFormat 只在 displayType="Number" 時套用；有多個時以最後一個為準。
        for(auto* n=display->children;n;n=n->next){
            if(!named(n,"numberFormat"))continue;
            static constexpr std::array<std::u16string_view,12> number{u"General",u"Percentage",u"ByteSize",u"KBSize",u"SampleSize",u"BitRate",u"SampleRate",u"FrameRate",u"Pixels",u"DPI",u"Duration",u"Bitrate"};
            const auto f=choice(n,"formatAs",number).value_or(0);d.number_format=f==11?5U:f; // 文件語法區塊寫 Bitrate，表格寫 BitRate
            static constexpr std::array<std::u16string_view,3> duration{u"hh:mm",u"hh:mm:ss",u"hh:mm:ss.fff"};
            d.duration_format=choice(n,"formatDurationAs",duration).value_or(1);
        }
        if(auto* b=child(display,"booleanFormat");b && has_attribute(b,"formatAs")){
            const auto f=trim(attribute(b,"formatAs"));if(f!=u"YesNo" && f!=u"OnOff" && f!=u"TrueFalse")fail(e_fail);d.boolean_format=f;
        }
        if(auto* list=child(display,"enumeratedList")){
            d.default_text=attribute(list,"defaultText");d.value_for_default=boolean(list,"useValueForDefault").value_or(false);
            for(auto* e=list->children;e;e=e->next){
                if(named(e,"enum")){
                    if(!has_attribute(e,"value") || !has_attribute(e,"text"))fail(e_fail);
                    EnumEntry entry{0,attribute(e,"value"),0,std::nullopt,attribute(e,"text")};
                    if(!valid_enum_value(base,entry.value))fail(e_fail);d.enums.push_back(std::move(entry));
                }else if(named(e,"enumRange")){
                    if(!integer_type(base))fail(e_fail); // 範圍只適用整數屬性
                    const auto minimum=integer_text(attribute(e,"minValue"));if(!minimum || !fits(base,*minimum))fail(e_fail);
                    EnumEntry entry{1,{},*minimum,std::nullopt,attribute(e,"text")};
                    if(has_attribute(e,"setValue")){const auto set=integer_text(attribute(e,"setValue"));if(!set || !fits(base,*set))fail(e_fail);entry.set=*set;}
                    d.enums.push_back(std::move(entry));
                }
            }
        }
    }
    return d;
}

struct ParsedSchema {std::vector<Def> defs;bool truncated=false;};
ParsedSchema parse_schema(const std::vector<std::uint8_t>& bytes){
    if(bytes.size()>16U*1024*1024 || bytes.size()>INT_MAX)fail(e_fail);
    // 不展開外部實體、不連網，避免結構描述讀取主機或網路上的其他資源。
    xmlDoc* doc=xmlReadMemory(reinterpret_cast<const char*>(bytes.data()),static_cast<int>(bytes.size()),nullptr,nullptr,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!doc)fail(e_fail);
    std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> owner(doc,&xmlFreeDoc);
    auto* root=xmlDocGetRootElement(doc);if(!named(root,"schema"))fail(e_fail);
    ParsedSchema out;
    for(auto* list=root->children;list;list=list->next){
        if(!named(list,"propertyDescriptionList"))continue;
        for(auto* node=list->children;node;node=node->next){
            if(!named(node,"propertyDescription"))continue;
            try{out.defs.push_back(std::make_shared<PropDef>(parse_description(node)));}
            catch(const Failure&){out.truncated=true;}
        }
    }
    return out;
}

bool full_path(std::u16string_view p){
    return (p.size()>=3 && ((p[0]>=u'A' && p[0]<=u'Z') || (p[0]>=u'a' && p[0]<=u'z')) && p[1]==u':' && (p[2]==u'\\' || p[2]==u'/')) ||
           (p.size()>=3 && (p[0]==u'\\' || p[0]==u'/') && (p[1]==u'\\' || p[1]==u'/'));
}

std::u16string relative_word(std::uint32_t type,int side){ // side：-1 較小、0 相同、1 較大
    static constexpr std::array<std::array<std::u16string_view,2>,11> words{{
        {u"Different",u"Different"},{u"Earlier",u"Later"},{u"Smaller",u"Larger"},{u"Smaller",u"Larger"},{u"Earlier",u"Later"},
        {u"Shorter",u"Longer"},{u"Shorter",u"Longer"},{u"Slower",u"Faster"},{u"Slower",u"Faster"},{u"Lower",u"Higher"},{u"Lower",u"Higher"}}};
    if(!side)return u"Same";
    return std::u16string(words[std::min<std::size_t>(type,10)][side<0?0:1]);
}
std::u16string sort_label(std::uint32_t sort,bool descending){
    static constexpr std::array<std::array<std::u16string_view,2>,5> labels{{
        {u"Sort going up",u"Sort going down"},{u"A on top",u"Z on top"},{u"Lowest on top",u"Highest on top"},
        {u"Smallest on top",u"Largest on top"},{u"Oldest on top",u"Newest on top"}}};
    return std::u16string(labels[std::min<std::size_t>(sort,4)][descending?1:0]);
}
}

std::span<const WindowsServiceDescriptor> property_system_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"propsys.dll","PSGetPropertySystem",2},{"propsys.dll","PSGetPropertyDescription",3},{"propsys.dll","PSGetPropertyDescriptionByName",3},
        {"propsys.dll","PSGetPropertyDescriptionListFromString",3},{"propsys.dll","PSEnumeratePropertyDescriptions",3},
        {"propsys.dll","PSFormatForDisplay",5},{"propsys.dll","PSFormatForDisplayAlloc",4},{"propsys.dll","PSCoerceToCanonicalValue",2},
        {"propsys.dll","PSRegisterPropertySchema",1},{"propsys.dll","PSUnregisterPropertySchema",1},{"propsys.dll","PSRefreshPropertySchema",0},
        {"propsys.dll","PSLookupPropertyHandlerCLSID",2},
        {"internal-property-system","QueryInterface",3},{"internal-property-system","AddRef",1},{"internal-property-system","Release",1},
        {"internal-property-system","GetPropertyDescription",4},{"internal-property-system","GetPropertyDescriptionByName",4},
        {"internal-property-system","GetPropertyDescriptionListFromString",4},{"internal-property-system","EnumeratePropertyDescriptions",4},
        {"internal-property-system","FormatForDisplay",6},{"internal-property-system","FormatForDisplayAlloc",5},
        {"internal-property-system","RegisterPropertySchema",2},{"internal-property-system","UnregisterPropertySchema",2},
        {"internal-property-system","RefreshPropertySchema",1},
        {"internal-property-description","QueryInterface",3},{"internal-property-description","AddRef",1},{"internal-property-description","Release",1},
        {"internal-property-description","GetPropertyKey",2},{"internal-property-description","GetCanonicalName",2},
        {"internal-property-description","GetPropertyType",2},{"internal-property-description","GetDisplayName",2},
        {"internal-property-description","GetEditInvitation",2},{"internal-property-description","GetTypeFlags",3},
        {"internal-property-description","GetViewFlags",2},{"internal-property-description","GetDefaultColumnWidth",2},
        {"internal-property-description","GetDisplayType",2},{"internal-property-description","GetColumnState",2},
        {"internal-property-description","GetGroupingRange",2},{"internal-property-description","GetRelativeDescriptionType",2},
        {"internal-property-description","GetRelativeDescription",5},{"internal-property-description","GetSortDescription",2},
        {"internal-property-description","GetSortDescriptionLabel",3},{"internal-property-description","GetAggregationType",2},
        {"internal-property-description","GetConditionType",3},{"internal-property-description","GetEnumTypeList",3},
        {"internal-property-description","CoerceToCanonicalValue",2},{"internal-property-description","FormatForDisplay",4},
        {"internal-property-description","IsValueCanonical",2},
        {"internal-property-description-list","QueryInterface",3},{"internal-property-description-list","AddRef",1},
        {"internal-property-description-list","Release",1},{"internal-property-description-list","GetCount",2},
        {"internal-property-description-list","GetAt",4},
        {"internal-property-enum-list","QueryInterface",3},{"internal-property-enum-list","AddRef",1},{"internal-property-enum-list","Release",1},
        {"internal-property-enum-list","GetCount",2},{"internal-property-enum-list","GetAt",4},{"internal-property-enum-list","GetConditionAt",4},
        {"internal-property-enum-list","FindMatchingIndex",3},
        {"internal-property-enum-type","QueryInterface",3},{"internal-property-enum-type","AddRef",1},{"internal-property-enum-type","Release",1},
        {"internal-property-enum-type","GetEnumType",2},{"internal-property-enum-type","GetValue",2},{"internal-property-enum-type","GetRangeMinValue",2},
        {"internal-property-enum-type","GetRangeSetValue",2},{"internal-property-enum-type","GetDisplayText",2},
    };
    return rows;
}

std::uint64_t WindowsServices::property_system_vtable(GuestMemory& memory,std::string_view family){
    if(!property_system_)property_system_=std::make_shared<PropertySystemState>();
    auto& s=*property_system_;
    if(const auto found=s.vtables.find(family);found!=s.vtables.end())return found->second;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    std::vector<std::string_view> methods;for(const auto& row:property_system_service_descriptors())if(row.family==family)methods.push_back(row.symbol);
    const auto table=runtime_allocate(memory,std::vector<std::uint8_t>(methods.size()*unit,0));if(!table)return 0;
    for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve(family,methods[i]).value);
    s.vtables.emplace(std::string(family),table);
    return table;
}

std::optional<std::uint32_t> WindowsServices::invoke_property_system(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!property_system_)property_system_=std::make_shared<PropertySystemState>();
    auto& s=*property_system_;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto host=[&](std::string_view dll,std::string_view symbol,std::initializer_list<std::uint64_t> args){return nested_service(state,memory,dll,symbol,args);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto read_guid=[&](std::uint64_t p){WindowsGuid g{};memory.read(GuestAddress{p},g);return g;};
    const auto pointer_out=[&](std::uint64_t p){if(!p)return false;put_pointer(p,0);return true;};
    const auto co_text=[&](std::u16string_view text)->std::uint64_t{
        const auto bytes=utf16_bytes(text);const auto block=allocate_heap(memory,bytes.size());if(!block)fail(e_outofmemory);
        try{gui_.task_allocations.insert(block);memory.write(GuestAddress{block},bytes);}
        catch(...){gui_.task_allocations.erase(block);(void)free_heap(memory,block,state);throw;}
        return block;
    };
    try{
        // ---- 結構描述 ----
        const auto expand=[&](std::u16string_view path)->std::u16string{
            if(path.find(u'%')==std::u16string_view::npos)return std::u16string(path);
            GuestScratch scratch(*this,memory,state);const auto source=scratch.text(path);const auto buffer=scratch.allocate(32768*2);
            if(!source || !buffer)fail(e_outofmemory);
            const auto count=static_cast<std::uint32_t>(host("kernel32.dll","ExpandEnvironmentStringsW",{source,buffer,32768}));
            if(!count || count>32768)fail(e_invalid);
            return read_utf16(memory,GuestAddress{buffer},32768);
        };
        const auto registered_paths=[&]()->std::vector<std::u16string>{
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return {};
            std::vector<std::u16string> out;
            const auto key=runtime_.registry.keys.find(registry_direct::folded(schema_list));
            if(key==runtime_.registry.keys.end())return out;
            for(const auto& [folded,value]:key->second){
                (void)folded;if(value.type!=1 && value.type!=2)continue;
                std::u16string text;for(std::size_t i=0;i+1<value.bytes.size();i+=2){const auto c=static_cast<char16_t>(value.bytes[i]|(value.bytes[i+1]<<8));if(!c)break;text.push_back(c);}
                if(!text.empty())out.push_back(text);
            }
            return out;
        };
        const auto load_file=[&](const std::u16string& path,std::uint32_t& error)->const SchemaFile*{
            error=0;const auto opened=filesystem_.open_reader(utf16_to_utf8(path));
            if(opened.error || !opened.file){error=opened.error?opened.error:2U;s.files.erase(path);return nullptr;}
            // 只比內容相關欄位：讀檔會更新存取時間，不能讓它使快取失效。
            const auto unchanged=[](const FileMetadata& a,const FileMetadata& b){return a.size==b.size && a.modified==b.modified && a.changed==b.changed && a.id==b.id && a.device==b.device;};
            if(const auto cached=s.files.find(path);cached!=s.files.end() && unchanged(cached->second.metadata,opened.metadata))return &cached->second;
            if(opened.metadata.size>16U*1024*1024){error=8;return nullptr;}
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(opened.metadata.size));
            if(!bytes.empty()){const auto io=opened.file->read(bytes,0);if(io.error || io.bytes!=bytes.size()){error=io.error?io.error:38U;return nullptr;}}
            auto parsed=parse_schema(bytes);
            auto& slot=s.files[path];slot.metadata=opened.metadata;slot.defs=std::move(parsed.defs);
            return &slot;
        };
        // 已登錄結構描述的屬性：依登錄值名稱（路徑，不分大小寫）的順序合併，鍵或名稱重複者以先出現者為準，與系統目錄衝突者略過。
        const auto schema_defs=[&]()->std::vector<Def>{
            std::vector<Def> out;std::map<WindowsPropertyKey,bool> keys;std::map<std::u16string,bool> names;
            for(const auto& raw:registered_paths()){
                std::u16string path;try{path=expand(raw);}catch(const Failure&){continue;}
                std::uint32_t error=0;const SchemaFile* file=nullptr;
                try{file=load_file(path,error);}catch(const Failure&){continue;}
                if(!file)continue;
                for(const auto& def:file->defs){
                    const auto name_key=lower(def->name);
                    if(keys.contains(def->key) || names.contains(name_key) || !windows_property_key_name(def->key).empty() || windows_property_key_from_name(def->name))continue;
                    keys[def->key]=true;names[name_key]=true;out.push_back(def);
                }
            }
            return out;
        };
        const auto system_def=[&](std::u16string_view canonical,const WindowsPropertyKey& key)->Def{
            auto d=std::make_shared<PropDef>();d->key=key;d->name=std::u16string(canonical);d->system=true;d->type_flags=pdtf_system;
            d->type_flags|=0x200; // 系統屬性目錄沒有 isInnate 資料，沿用 canBePurged 的預設
            return d;
        };
        const auto find_key=[&](const WindowsPropertyKey& key)->Def{
            const auto canonical=windows_property_key_name(key);if(!canonical.empty())return system_def(canonical,key);
            for(const auto& def:schema_defs())if(def->key==key)return def;
            return nullptr;
        };
        const auto find_name=[&](std::u16string_view text)->Def{
            if(const auto key=windows_property_key_from_name(text))return system_def(windows_property_key_name(*key),*key);
            const auto wanted=lower(text);
            for(const auto& def:schema_defs())if(lower(def->name)==wanted)return def;
            return nullptr;
        };
        const auto read_key=[&](std::uint64_t p){WindowsPropertyKey key{};memory.read(GuestAddress{p},key);return key;};

        // ---- 物件 ----
        const auto create=[&](Object object,std::string_view f)->std::uint64_t{
            if(s.objects.size()>=262144)fail(e_outofmemory);
            const auto table=property_system_vtable(memory,f);if(!table)fail(e_outofmemory);
            const auto block=allocate_heap(memory,unit);if(!block)fail(e_outofmemory);
            put_pointer(block,table);s.objects.emplace(block,std::move(object));return block;
        };
        const auto family_of=[](Object::Kind k)->std::string_view{
            switch(k){case Object::Kind::System:return "internal-property-system";case Object::Kind::Description:return "internal-property-description";
                case Object::Kind::List:return "internal-property-description-list";case Object::Kind::EnumList:return "internal-property-enum-list";
                default:return "internal-property-enum-type";}
        };
        const auto iid_of=[](Object::Kind k){
            switch(k){case Object::Kind::System:return iid_system;case Object::Kind::Description:return iid_description;
                case Object::Kind::List:return iid_list;case Object::Kind::EnumList:return iid_enum_list;default:return iid_enum_type;}
        };
        // 新物件依 riid 交出；不支援的介面釋放並傳回 E_NOINTERFACE。
        const auto hand_out=[&](Object object,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
            if(!pointer_out(out))return e_invalid;if(!riid)return e_invalid;
            const auto iid=read_guid(riid);const auto kind=object.kind;
            if(iid!=iid_unknown && iid!=iid_of(kind))return e_nointerface;
            put_pointer(out,create(std::move(object),family_of(kind)));return s_ok;
        };
        const auto description=[&](const Def& def,std::uint32_t view,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
            Object o;o.kind=Object::Kind::Description;o.def=def;o.view_flags=def->view_flags|view;return hand_out(std::move(o),riid,out);
        };
        const auto system_object=[&]()->std::uint64_t{
            if(!s.system_object){Object o;o.kind=Object::Kind::System;s.system_object=create(std::move(o),"internal-property-system");}
            return s.system_object;
        };

        // ---- PROPVARIANT ----
        struct Scalar {std::uint16_t type{};std::optional<std::int64_t> integer;std::optional<std::u16string> text;std::optional<double> real;std::uint64_t filetime{};};
        const auto read_value=[&](std::uint64_t p)->Scalar{
            Scalar v;v.type=static_cast<std::uint16_t>(memory.load(GuestAddress{p},16));const auto at=p+8;
            if(integer_type(v.type)){
                const auto n=integer_bytes(v.type);auto raw=memory.load(GuestAddress{at},static_cast<std::uint8_t>(n*8));
                if(integer_signed(v.type) && n<8 && (raw>>(n*8-1)&1))raw|=~std::uint64_t{0}<<(n*8);
                v.integer=static_cast<std::int64_t>(raw);
            }else if(v.type==vt_bool)v.integer=static_cast<std::int16_t>(memory.load(GuestAddress{at},16))?1:0;
            else if(v.type==vt_r8){const auto raw=memory.load(GuestAddress{at},64);double d;std::memcpy(&d,&raw,8);v.real=d;}
            else if(v.type==vt_lpwstr || v.type==vt_bstr){const auto text=memory.load(GuestAddress{at},bits);v.text=text?read_utf16(memory,GuestAddress{text},1U<<20):std::u16string{};}
            else if(v.type==vt_filetime)v.filetime=memory.load(GuestAddress{at},64);
            return v;
        };
        const auto clear_value=[&](std::uint64_t p){(void)host("ole32.dll","PropVariantClear",{p});memory.write(GuestAddress{p},std::vector<std::uint8_t>(unit==4?16:24,0));};
        // 列舉值依屬性的基本型別寫入（字串為 CoTaskMem 配置的 VT_LPWSTR）。
        const auto write_typed=[&](std::uint64_t p,std::uint16_t base,const std::u16string& text,std::optional<std::int64_t> integer){
            std::vector<std::uint8_t> data(unit==4?16:24,0);std::uint64_t payload=0;std::uint16_t type=base;
            memory.check(GuestAddress{p},data.size(),Access::Write); // 先確認可寫，避免配置字串後才失敗
            if(integer_type(base)){const auto v=integer?*integer:*integer_text(text);payload=static_cast<std::uint64_t>(v);}
            else if(base==vt_bool){const auto t=lower(trim(text));payload=(t==u"true" || t==u"1" || t==u"-1")?0xffffU:0U;}
            else if(base==vt_r8){const double d=std::stod(utf16_to_utf8(trim(text)));std::memcpy(&payload,&d,8);}
            else{type=vt_lpwstr;payload=co_text(text);}
            data[0]=static_cast<std::uint8_t>(type);data[1]=static_cast<std::uint8_t>(type>>8);
            const auto n=type==vt_lpwstr?unit:integer_type(type)?integer_bytes(type):type==vt_bool?2U:8U;
            for(unsigned i=0;i<n;++i)data[8+i]=static_cast<std::uint8_t>(payload>>(8*i));
            memory.write(GuestAddress{p},data);
        };
        const auto write_empty=[&](std::uint64_t p){memory.write(GuestAddress{p},std::vector<std::uint8_t>(unit==4?16:24,0));};
        // 列舉清單中符合的索引（離散值：字串不分大小寫、數值相等；範圍：介於本筆下限與下一筆範圍下限之間）。
        const auto match_enum=[&](const PropDef& def,const Scalar& v)->std::optional<std::size_t>{
            const auto base=static_cast<std::uint16_t>(def.type&0xfff);
            for(std::size_t i=0;i<def.enums.size();++i){
                const auto& e=def.enums[i];if(e.kind!=0)continue;
                if(v.text && !integer_type(base) && lower(*v.text)==lower(e.value))return i;
                if(v.integer && (integer_type(base) || base==vt_bool)){
                    if(base==vt_bool){const auto t=lower(trim(e.value));if((t==u"true" || t==u"1" || t==u"-1")==(*v.integer!=0))return i;}
                    else if(const auto n=integer_text(e.value);n && *n==*v.integer)return i;
                }
            }
            if(v.integer && integer_type(base)){
                std::optional<std::size_t> best;
                for(std::size_t i=0;i<def.enums.size();++i){const auto& e=def.enums[i];if(e.kind!=1 || *v.integer<e.minimum)continue;
                    if(!best || e.minimum>=def.enums[*best].minimum)best=i;}
                return best;
            }
            return std::nullopt;
        };
        const auto generic_text=[&](std::uint64_t value,std::uint32_t flags)->std::u16string{
            const auto v=read_value(value);
            if(v.type==vt_filetime){
                GuestScratch scratch(*this,memory,state);const auto utc=scratch.allocate(8),local=scratch.allocate(8),fields=scratch.allocate(16),buffer=scratch.allocate(512);
                if(!utc || !local || !fields || !buffer)fail(e_outofmemory);
                memory.store(GuestAddress{utc},64,v.filetime);
                if(!(host("kernel32.dll","FileTimeToLocalFileTime",{utc,local})&UINT32_MAX) || !(host("kernel32.dll","FileTimeToSystemTime",{local,fields})&UINT32_MAX))fail(e_invalid);
                std::u16string text;
                if(!(flags&0x200)){ // PDFF_HIDEDATE
                    if(!(host("kernel32.dll","GetDateFormatW",{0x400,(flags&0x100)?2U:1U,fields,0,buffer,256})&UINT32_MAX))fail(e_fail);
                    text=read_utf16(memory,GuestAddress{buffer},256);
                }
                if(!(flags&0x40)){ // PDFF_HIDETIME；PDFF_LONGTIME 顯示秒
                    if(!(host("kernel32.dll","GetTimeFormatW",{0x400,(flags&0x20)?0U:2U,fields,0,buffer,256})&UINT32_MAX))fail(e_fail);
                    if(!text.empty())text+=u' ';text+=read_utf16(memory,GuestAddress{buffer},256);
                }
                return text;
            }
            GuestScratch scratch(*this,memory,state);const auto out=scratch.allocate(unit);if(!out)fail(e_outofmemory);
            const auto status=static_cast<std::uint32_t>(host("propsys.dll","PropVariantToStringAlloc",{value,out}));
            if(status>=0x80000000U)fail(status);
            const auto text_address=memory.load(GuestAddress{out},bits);
            std::u16string text=text_address?read_utf16(memory,GuestAddress{text_address},1U<<20):std::u16string{};
            if(text_address)(void)host("ole32.dll","CoTaskMemFree",{text_address});
            for(auto& c:text)if(c==u'\r' || c==u'\n' || c==u'\t')c=u' ';
            return text;
        };
        // numberFormat 的單位格式（displayType="Number" 的整數值）；PDFF_ALWAYSKB 讓位元組大小（ByteSize／KBSize）一律以 KB 顯示。
        // 單位字樣依 numberFormat 文件（Kbps、KHz、frames/second…）；文件沒有輸出範例，空白與小數位數未與實機對照。
        const auto number_text=[&](const PropDef& def,const Scalar& v,std::uint32_t flags)->std::u16string{
            const bool negative=integer_signed(v.type) && *v.integer<0;
            const auto n=negative?0ULL:static_cast<std::uint64_t>(*v.integer);
            const auto ascii=[](const std::string& t){return std::u16string(t.begin(),t.end());};
            // 千分之一單位的數值：去掉多餘的 0，最多 decimals 位小數。
            const auto thousandths=[&](std::uint64_t value,unsigned decimals){
                auto t=std::to_string(value/1000);std::string fraction=std::to_string(value%1000);fraction.insert(0,3-fraction.size(),'0');
                fraction.resize(decimals);while(!fraction.empty() && fraction.back()=='0')fraction.pop_back();
                if(!fraction.empty())t+="."+fraction;return t;
            };
            if(negative)return ascii(std::to_string(*v.integer)); // 單位格式只適用非負值
            if((flags&0x4) && (def.number_format==2 || def.number_format==3))return kilobyte_size_text(n);
            switch(def.number_format){
            case 1:return ascii(std::to_string(n)+"%");
            case 2:return byte_size_text(n,true);
            case 3:return kilobyte_size_text(n);
            case 4:return ascii(std::to_string(n)+" bit");
            case 5:return ascii(std::to_string(n/1000)+" Kbps");     // 以 bits-per-second 儲存
            case 6:return ascii(thousandths(n,3)+" KHz");            // 以 Hertz 儲存
            case 7:return ascii(thousandths(n,2)+" frames/second");  // 以 kilo-frames-per-second（每千秒幀數）儲存
            case 8:return ascii(std::to_string(n)+" pixels");
            case 9:return ascii(std::to_string(n)+" dpi");
            case 10:{ // 時間長度：System.Media.Duration 等以 100 奈秒為單位
                const auto milliseconds=n/10000,seconds=milliseconds/1000;
                char buffer[64];
                if(def.duration_format==0)std::snprintf(buffer,sizeof buffer,"%02llu:%02llu",static_cast<unsigned long long>(seconds/3600),static_cast<unsigned long long>(seconds/60%60));
                else if(def.duration_format==1)std::snprintf(buffer,sizeof buffer,"%02llu:%02llu:%02llu",static_cast<unsigned long long>(seconds/3600),static_cast<unsigned long long>(seconds/60%60),static_cast<unsigned long long>(seconds%60));
                else std::snprintf(buffer,sizeof buffer,"%02llu:%02llu:%02llu.%03llu",static_cast<unsigned long long>(seconds/3600),static_cast<unsigned long long>(seconds/60%60),static_cast<unsigned long long>(seconds%60),static_cast<unsigned long long>(milliseconds%1000));
                return ascii(buffer);
            }
            default:return ascii(std::to_string(n));
            }
        };
        // 顯示文字；S_FALSE 表示 VT_EMPTY 產生的空字串。
        const auto format=[&](const PropDef* def,std::uint64_t value,std::uint32_t flags,std::u16string& text)->std::uint32_t{
            if(!value)return e_invalid;
            const auto v=read_value(value);
            std::uint32_t status=s_ok;
            if(v.type==vt_empty){
                text.clear();status=s_false;
                if(def && (flags&0x800) && !def->invitation.empty()){text=def->invitation;status=s_ok;}
            }else if(def && !def->enums.empty() && def->display==4){
                if(const auto index=match_enum(*def,v))text=def->enums[*index].text;
                else if(!def->default_text.empty() && !def->value_for_default)text=def->default_text;
                else text=generic_text(value,flags);
            }else if(def && def->display==1 && v.integer && v.type!=vt_bool && def->number_format){
                text=number_text(*def,v,flags);
            }else if(def && v.type==vt_bool && def->display==0){ // booleanFormat 只在 displayType="String" 時套用
                const bool on=v.integer && *v.integer;
                text=def->boolean_format==u"OnOff"?(on?u"On":u"Off"):def->boolean_format==u"TrueFalse"?(on?u"True":u"False"):(on?u"Yes":u"No");
            }else text=generic_text(value,flags);
            if(def && (flags&0x1) && !def->label.empty())text=def->label+u": "+text; // PDFF_PREFIXNAME
            return status;
        };
        // 依屬性描述轉為正規值；回傳 S_OK 或失敗碼（失敗時已清除）。
        const auto coerce=[&](const PropDef& def,std::uint64_t value,bool apply)->std::uint32_t{
            auto v=read_value(value);
            const bool empty_like=v.type==vt_null || (v.text && blank(*v.text)) || (v.type==vt_filetime && v.filetime<864000000000ULL);
            if(empty_like){if(!apply)return s_false;clear_value(value);return s_ok;}
            if(v.type==vt_empty)return s_ok;
            if(def.type!=vt_null && v.type!=def.type){
                if(!apply)return s_false;
                GuestScratch scratch(*this,memory,state);const auto tmp=scratch.allocate(unit==4?16:24);if(!tmp)fail(e_outofmemory);
                const auto status=static_cast<std::uint32_t>(host("propsys.dll","PropVariantChangeType",{tmp,value,0,def.type}));
                if(status>=0x80000000U){clear_value(value);return status;}
                (void)host("ole32.dll","PropVariantClear",{value});
                std::vector<std::uint8_t> moved(unit==4?16:24);memory.read(GuestAddress{tmp},moved);memory.write(GuestAddress{value},moved);
                v=read_value(value);
            }
            if(!def.enums.empty() && def.display==4){
                const auto index=match_enum(def,v);
                if(!index){if(!apply)return s_false;clear_value(value);return s_ok;}
                const auto& e=def.enums[*index];
                // 離散字串值不分大小寫比對，正規形式是結構描述中的寫法。
                if(e.kind==0 && v.text && *v.text!=e.value){if(!apply)return s_false;(void)host("ole32.dll","PropVariantClear",{value});write_typed(value,vt_lpwstr,e.value,std::nullopt);}
            }
            return s_ok;
        };
        const auto list_from_string=[&](std::u16string_view text,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
            if(!pointer_out(out))return e_invalid;
            constexpr std::u16string_view prefix=u"prop:";
            if(text.size()<prefix.size() || lower(text.substr(0,prefix.size()))!=prefix)return e_invalid;
            Object list;list.kind=Object::Kind::List;
            auto rest=text.substr(prefix.size());
            while(!rest.empty()){
                const auto end=rest.find(u';');auto entry=trim(rest.substr(0,end));rest=end==rest.npos?std::u16string_view{}:rest.substr(end+1);
                std::uint32_t view=0;std::size_t at=0;
                for(;at<entry.size();++at){
                    const auto c=entry[at];
                    if(c==u'-')view|=0x10;else if(c==u'^')view|=0x4;else if(c==u'~')view|=0x200;else if(c==u'?')view|=0x20;else if(c==u'<')continue;
                    else break;
                }
                auto name_part=entry.substr(at);while(!name_part.empty() && name_part.back()==u']')name_part.pop_back();
                if(name_part.empty())continue;
                if(const auto def=find_name(name_part))list.items.push_back({def,view});
            }
            return hand_out(std::move(list),riid,out);
        };
        const auto enumerate=[&](std::uint32_t filter,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
            if(!pointer_out(out))return e_invalid;if(filter>6)return e_invalid;
            Object list;list.kind=Object::Kind::List;
            if(filter==0 || filter==1)for(const auto& entry:windows_property_key_catalog())list.items.push_back({system_def(entry.name,entry.key),0});
            for(const auto& def:schema_defs()){
                const auto f=def->type_flags;bool take=false;
                switch(filter){case 0:case 2:take=true;break;case 3:take=(f&pdtf_viewable)!=0;break;case 4:take=(f&pdtf_queryable)!=0;break;
                    case 5:take=(f&pdtf_fulltext)!=0;break;case 6:take=(f&pdtf_viewable) && !(def->view_flags&pdvf_hidden);break;default:break;}
                if(take)list.items.push_back({def,0});
            }
            return hand_out(std::move(list),riid,out);
        };
        const auto write_registry=[&](const std::function<bool()>& change)->std::uint32_t{
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);
            if(transaction.error)return e_fail;
            const auto before=runtime_.registry;
            if(!change()){transaction.unchanged();return s_ok;}
            if(runtime_.registry.keys.size()>65536 || runtime_.registry.bytes>64*1024*1024){runtime_.registry=before;transaction.unchanged();return e_outofmemory;}
            if(transaction.commit()){runtime_.registry=before;return e_fail;}
            poll_registry_notifications(true,registry_direct::folded(schema_list),5);
            return s_ok;
        };
        const auto register_schema=[&](std::uint64_t path_address,bool add)->std::uint32_t{
            if(!path_address)return e_invalid;
            const auto raw=read_utf16(memory,GuestAddress{path_address},32767);
            const auto path=expand(raw);if(!full_path(path))return e_invalid;
            bool truncated=false;
            if(add){
                const auto opened=filesystem_.open_reader(utf16_to_utf8(path));
                if(opened.error || !opened.file)return 0x80070000U|(opened.error?opened.error:2U);
                if(opened.metadata.size>16U*1024*1024)return e_outofmemory;
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(opened.metadata.size));
                if(!bytes.empty()){const auto io=opened.file->read(bytes,0);if(io.error || io.bytes!=bytes.size())return 0x80070000U|(io.error?io.error:38U);}
                const auto parsed=parse_schema(bytes);truncated=parsed.truncated;
                s.files[path]=SchemaFile{opened.metadata,parsed.defs};
            }else s.files.erase(path);
            const auto now=runtime_.system_filetime();const std::u16string display(schema_list);
            const auto status=write_registry([&]{
                bool changed=false;
                // 以展開後的路徑判斷是否為同一份結構描述（登錄值名稱沿用呼叫者傳入的寫法）。
                if(auto key=runtime_.registry.keys.find(registry_direct::folded(display));key!=runtime_.registry.keys.end()){
                    for(auto it=key->second.begin();it!=key->second.end();){
                        std::u16string text;for(std::size_t i=0;i+1<it->second.bytes.size();i+=2){const auto c=static_cast<char16_t>(it->second.bytes[i]|(it->second.bytes[i+1]<<8));if(!c)break;text.push_back(c);}
                        std::u16string expanded;try{expanded=expand(text);}catch(const Failure&){expanded=text;}
                        if(lower(expanded)==lower(path) && (!add || it->second.display_name!=raw)){runtime_.registry.bytes-=it->second.bytes.size();--runtime_.registry.values;it=key->second.erase(it);changed=true;}
                        else ++it;
                    }
                }
                if(add){
                    const auto existing=registry_direct::find_value(runtime_.registry,registry_direct::folded(display),raw);
                    if(!existing){registry_direct::put_value(runtime_.registry,display,raw,raw.find(u'%')!=raw.npos?2U:1U,registry_direct::string_bytes(raw),now);changed=true;}
                }
                return changed;
            });
            if(status)return status;
            return truncated?inplace_truncated:s_ok;
        };

        if(family=="propsys.dll"){
            if(name=="PSGetPropertySystem"){
                if(!pointer_out(arg(1)))return done(e_invalid);if(!arg(0))return done(e_invalid);
                const auto iid=read_guid(arg(0));if(iid!=iid_unknown && iid!=iid_system)return done(e_nointerface);
                put_pointer(arg(1),system_object());return done(s_ok);
            }
            if(name=="PSGetPropertyDescription"){
                if(!pointer_out(arg(2)))return done(e_invalid);if(!arg(0) || !arg(1))return done(e_invalid);
                const auto def=find_key(read_key(arg(0)));if(!def)return done(not_found);
                return done(description(def,0,arg(1),arg(2)));
            }
            if(name=="PSGetPropertyDescriptionByName"){
                if(!pointer_out(arg(2)))return done(e_invalid);if(!arg(0) || !arg(1))return done(e_invalid);
                const auto def=find_name(read_utf16(memory,GuestAddress{arg(0)},1024));if(!def)return done(not_found);
                return done(description(def,0,arg(1),arg(2)));
            }
            if(name=="PSGetPropertyDescriptionListFromString"){
                if(!arg(0)){pointer_out(arg(2));return done(e_invalid);}
                return done(list_from_string(read_utf16(memory,GuestAddress{arg(0)},1U<<16),arg(1),arg(2)));
            }
            if(name=="PSEnumeratePropertyDescriptions")return done(enumerate(static_cast<std::uint32_t>(arg(0)),arg(1),arg(2)));
            if(name=="PSFormatForDisplay" || name=="PSFormatForDisplayAlloc"){
                const bool alloc=name=="PSFormatForDisplayAlloc";
                if(alloc){if(!pointer_out(arg(3)))return done(e_invalid);}
                else if(!arg(3) || !static_cast<std::uint32_t>(arg(4)))return done(e_invalid);
                if(!arg(0) || !arg(1))return done(e_invalid);
                const auto def=find_key(read_key(arg(0)));
                std::u16string text;const auto status=format(def && !def->system?def.get():nullptr,arg(1),static_cast<std::uint32_t>(arg(2)),text);
                if(status>=0x80000000U)return done(status);
                if(alloc){put_pointer(arg(3),co_text(text));return done(status);}
                const auto capacity=static_cast<std::uint32_t>(arg(4));
                if(text.size()+1>capacity){text.resize(capacity-1);memory.write(GuestAddress{arg(3)},utf16_bytes(text));return done(insufficient_buffer);}
                memory.write(GuestAddress{arg(3)},utf16_bytes(text));return done(status);
            }
            if(name=="PSCoerceToCanonicalValue"){
                if(!arg(1))return done(e_invalid);if(!arg(0)){clear_value(arg(1));return done(e_invalid);}
                const auto def=find_key(read_key(arg(0)));if(!def){clear_value(arg(1));return done(not_found);}
                return done(coerce(*def,arg(1),true));
            }
            if(name=="PSRegisterPropertySchema")return done(register_schema(arg(0),true));
            if(name=="PSUnregisterPropertySchema")return done(register_schema(arg(0),false));
            if(name=="PSRefreshPropertySchema"){s.files.clear();return done(s_ok);}
            if(name=="PSLookupPropertyHandlerCLSID"){
                if(!arg(1))return done(e_invalid);memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(16,0));if(!arg(0))return done(e_invalid);
                const auto path=read_utf16(memory,GuestAddress{arg(0)},32767);
                const auto slash=path.find_last_of(u"\\/");const auto dot=path.rfind(u'.');
                if(dot==path.npos || (slash!=path.npos && dot<slash))return done(file_not_found);
                const auto key=registry_view_path(std::u16string(handler_root)+u"\\"+path.substr(dot),registry_view(0,x86_));
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                if(transaction.error)return done(e_fail);
                const auto* value=registry_direct::find_value(runtime_.registry,registry_direct::folded(key),u"");
                if(!value || (value->type!=1 && value->type!=2))return done(file_not_found);
                std::u16string text;for(std::size_t i=0;i+1<value->bytes.size();i+=2){const auto c=static_cast<char16_t>(value->bytes[i]|(value->bytes[i+1]<<8));if(!c)break;text.push_back(c);}
                const auto clsid=parse_windows_guid(trim(text),true);if(!clsid)return done(0x800401f3U); // CO_E_CLASSSTRING
                memory.write(GuestAddress{arg(1)},*clsid);return done(s_ok);
            }
            return done(e_notimpl);
        }

        const auto found=s.objects.find(arg(0));if(found==s.objects.end())return done(e_invalid);
        auto& object=found->second;
        if(family_of(object.kind)!=family)return done(e_invalid); // 方法套到其他種類的物件
        if(name=="QueryInterface"){
            if(!pointer_out(arg(2)))return done(e_pointer);if(!arg(1))return done(e_invalid);
            const auto iid=read_guid(arg(1));if(iid!=iid_unknown && iid!=iid_of(object.kind))return done(e_nointerface);
            ++object.references;put_pointer(arg(2),arg(0));return done(s_ok);
        }
        if(name=="AddRef")return done(++object.references);
        if(name=="Release"){
            if(object.kind==Object::Kind::System)return done(1); // 程序內單一物件
            if(--object.references)return done(object.references);
            s.objects.erase(found);(void)free_heap(memory,arg(0),state);return done(0);
        }

        if(family=="internal-property-system"){
            if(name=="GetPropertyDescription"){
                if(!pointer_out(arg(3)))return done(e_invalid);if(!arg(1) || !arg(2))return done(e_invalid);
                const auto def=find_key(read_key(arg(1)));if(!def)return done(not_found);return done(description(def,0,arg(2),arg(3)));
            }
            if(name=="GetPropertyDescriptionByName"){
                if(!pointer_out(arg(3)))return done(e_invalid);if(!arg(1) || !arg(2))return done(e_invalid);
                const auto def=find_name(read_utf16(memory,GuestAddress{arg(1)},1024));if(!def)return done(not_found);return done(description(def,0,arg(2),arg(3)));
            }
            if(name=="GetPropertyDescriptionListFromString"){
                if(!arg(1)){pointer_out(arg(3));return done(e_invalid);}
                return done(list_from_string(read_utf16(memory,GuestAddress{arg(1)},1U<<16),arg(2),arg(3)));
            }
            if(name=="EnumeratePropertyDescriptions")return done(enumerate(static_cast<std::uint32_t>(arg(1)),arg(2),arg(3)));
            if(name=="FormatForDisplay" || name=="FormatForDisplayAlloc"){
                const bool alloc=name=="FormatForDisplayAlloc";
                if(alloc){if(!pointer_out(arg(4)))return done(e_invalid);}else if(!arg(4) || !static_cast<std::uint32_t>(arg(5)))return done(e_invalid);
                if(!arg(1) || !arg(2))return done(e_invalid);
                const auto def=find_key(read_key(arg(1)));
                std::u16string text;const auto status=format(def && !def->system?def.get():nullptr,arg(2),static_cast<std::uint32_t>(arg(3)),text);
                if(status>=0x80000000U)return done(status);
                if(alloc){put_pointer(arg(4),co_text(text));return done(status);}
                const auto capacity=static_cast<std::uint32_t>(arg(5));
                if(text.size()+1>capacity){text.resize(capacity-1);memory.write(GuestAddress{arg(4)},utf16_bytes(text));return done(insufficient_buffer);}
                memory.write(GuestAddress{arg(4)},utf16_bytes(text));return done(status);
            }
            if(name=="RegisterPropertySchema")return done(register_schema(arg(1),true));
            if(name=="UnregisterPropertySchema")return done(register_schema(arg(1),false));
            if(name=="RefreshPropertySchema"){s.files.clear();return done(s_ok);}
            return done(e_notimpl);
        }

        if(family=="internal-property-description"){
            const auto& d=*object.def;
            const auto out32=[&](std::uint64_t p,std::uint32_t v)->std::uint32_t{if(!p)return e_invalid;memory.store(GuestAddress{p},32,v);return s_ok;};
            if(name=="GetPropertyKey"){if(!arg(1))return done(e_invalid);memory.write(GuestAddress{arg(1)},d.key);return done(s_ok);}
            if(name=="GetCanonicalName"){if(!pointer_out(arg(1)))return done(e_invalid);put_pointer(arg(1),co_text(d.name));return done(s_ok);}
            if(name=="GetPropertyType"){if(!arg(1))return done(e_invalid);memory.store(GuestAddress{arg(1)},16,d.type);return done(s_ok);}
            if(name=="GetDisplayName" || name=="GetEditInvitation"){
                if(!pointer_out(arg(1)))return done(e_invalid);const auto& text=name=="GetDisplayName"?d.label:d.invitation;
                if(text.empty())return done(e_fail);put_pointer(arg(1),co_text(text));return done(s_ok);
            }
            if(name=="GetTypeFlags"){if(!arg(2))return done(e_invalid);return done(out32(arg(2),d.type_flags&static_cast<std::uint32_t>(arg(1))));}
            if(name=="GetViewFlags")return done(out32(arg(1),object.view_flags));
            if(name=="GetDefaultColumnWidth")return done(out32(arg(1),d.width));
            if(name=="GetDisplayType")return done(out32(arg(1),d.display));
            if(name=="GetColumnState"){ // SHCOLSTATE_TYPE_STR／INT／DATE 依 displayType
                const std::uint32_t state_flags=d.display==1 || d.display==2?2U:d.display==3?3U:1U;return done(out32(arg(1),state_flags));
            }
            if(name=="GetGroupingRange")return done(out32(arg(1),d.grouping));
            if(name=="GetRelativeDescriptionType")return done(out32(arg(1),d.relative));
            if(name=="GetSortDescription")return done(out32(arg(1),d.sort));
            if(name=="GetAggregationType")return done(out32(arg(1),d.aggregation));
            if(name=="GetConditionType"){
                if(!arg(1) || !arg(2))return done(e_invalid);memory.store(GuestAddress{arg(1)},32,d.condition);memory.store(GuestAddress{arg(2)},32,d.operation);return done(s_ok);
            }
            if(name=="GetSortDescriptionLabel"){
                if(!pointer_out(arg(2)))return done(e_invalid);put_pointer(arg(2),co_text(sort_label(d.sort,static_cast<std::uint32_t>(arg(1))!=0)));return done(s_ok);
            }
            if(name=="GetRelativeDescription"){
                {const bool a=pointer_out(arg(3)),b=pointer_out(arg(4));if(!a || !b)return done(e_invalid);}if(!arg(1) || !arg(2))return done(e_invalid);
                const auto order=static_cast<std::int32_t>(host("propsys.dll","PropVariantCompareEx",{arg(1),arg(2),0,0}));
                const int side=order<0?-1:order>0?1:0;
                const auto first=co_text(relative_word(d.relative,side));
                std::uint64_t second=0;try{second=co_text(relative_word(d.relative,-side));}catch(...){gui_.task_allocations.erase(first);(void)free_heap(memory,first,state);throw;}
                put_pointer(arg(3),first);put_pointer(arg(4),second);return done(s_ok);
            }
            if(name=="GetEnumTypeList"){
                if(!pointer_out(arg(2)))return done(e_invalid);if(!arg(1))return done(e_invalid);
                Object list;list.kind=Object::Kind::EnumList;list.def=object.def;return done(hand_out(std::move(list),arg(1),arg(2)));
            }
            if(name=="CoerceToCanonicalValue"){if(!arg(1))return done(e_invalid);return done(coerce(d,arg(1),true));}
            if(name=="IsValueCanonical"){if(!arg(1))return done(e_invalid);return done(coerce(d,arg(1),false));}
            if(name=="FormatForDisplay"){
                if(!pointer_out(arg(3)))return done(e_invalid);
                std::u16string text;const auto status=format(d.system?nullptr:&d,arg(1),static_cast<std::uint32_t>(arg(2)),text);
                if(status>=0x80000000U)return done(status);put_pointer(arg(3),co_text(text));return done(status);
            }
            return done(e_notimpl);
        }

        if(family=="internal-property-description-list"){
            if(name=="GetCount"){if(!arg(1))return done(e_invalid);memory.store(GuestAddress{arg(1)},32,object.items.size());return done(s_ok);}
            if(name=="GetAt"){
                if(!pointer_out(arg(3)))return done(e_invalid);const auto index=static_cast<std::uint32_t>(arg(1));
                if(index>=object.items.size())return done(e_invalid);
                const auto item=object.items[index];return done(description(item.def,item.view_flags,arg(2),arg(3)));
            }
            return done(e_notimpl);
        }

        if(family=="internal-property-enum-list"){
            const auto& d=*object.def;
            if(name=="GetCount"){if(!arg(1))return done(e_invalid);memory.store(GuestAddress{arg(1)},32,d.enums.size());return done(s_ok);}
            if(name=="GetAt"){
                if(!pointer_out(arg(3)))return done(e_invalid);const auto index=static_cast<std::uint32_t>(arg(1));
                if(index>=d.enums.size())return done(e_invalid);
                Object type;type.kind=Object::Kind::EnumType;type.def=object.def;type.index=index;return done(hand_out(std::move(type),arg(2),arg(3)));
            }
            if(name=="GetConditionAt"){pointer_out(arg(3));return done(e_notimpl);} // 文件：不支援
            if(name=="FindMatchingIndex"){
                if(!arg(1) || !arg(2))return done(e_invalid);
                const auto index=match_enum(d,read_value(arg(1)));if(!index)return done(not_found);
                memory.store(GuestAddress{arg(2)},32,*index);return done(s_ok);
            }
            return done(e_notimpl);
        }

        if(family=="internal-property-enum-type"){
            const auto& d=*object.def;const auto& e=d.enums[object.index];const auto base=static_cast<std::uint16_t>(d.type&0xfff);
            if(name=="GetEnumType"){if(!arg(1))return done(e_invalid);memory.store(GuestAddress{arg(1)},32,e.kind);return done(s_ok);}
            if(name=="GetValue"){if(!arg(1))return done(e_invalid);if(e.kind==0)write_typed(arg(1),base,e.value,std::nullopt);else write_empty(arg(1));return done(s_ok);}
            if(name=="GetRangeMinValue"){if(!arg(1))return done(e_invalid);if(e.kind==1)write_typed(arg(1),base,{},e.minimum);else write_empty(arg(1));return done(s_ok);}
            if(name=="GetRangeSetValue"){if(!arg(1))return done(e_invalid);if(e.kind==1 && e.set)write_typed(arg(1),base,{},*e.set);else write_empty(arg(1));return done(s_ok);}
            if(name=="GetDisplayText"){if(!pointer_out(arg(1)))return done(e_invalid);put_pointer(arg(1),co_text(e.text));return done(s_ok);}
            return done(e_notimpl);
        }
        return done(e_notimpl);
    }
    catch(const Failure& f){return done(f.code);}
    catch(const MemoryFault&){return done(e_invalid);}
    catch(const HostCallFault&){return done(e_invalid);}
    catch(const std::bad_alloc&){return done(e_outofmemory);}
    catch(const std::invalid_argument&){return done(e_invalid);}
    catch(const std::out_of_range&){return done(e_invalid);}
    catch(const std::exception&){return done(e_fail);}
}
}
