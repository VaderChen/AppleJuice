// wsdapi 裝置主機／代理的 WSDXML 型別表（位元組碼）直譯；由 windows_wsd_discovery.cpp 引入，共用 Ops、XNode、QName 與連結記憶體輔助。
//
// 依官方文件「WSDAPI XML Type Bytecodes」與 wsdxml.h 的巨集：
// - 型別表是一串運算，以 OpEndOfTable 結束；運算元為 4 位元組小端數。名稱編碼 WSDXML_NAME_ENCODING(名稱索引, 命名空間編碼)，
//   命名空間編碼 WSDXML_NAMESPACE_ENCODING(索引, 層)，型別編碼 WSDXML_TYPE_ENCODING(索引, 層)。第 0 層為內建命名空間與內建型別，
//   其餘層為 IWSDXMLContext::SetNamespaces／SetTypes 登錄的表（命名空間以 Encoding 相符者優先，其次以陣列索引）。
// - OpBeginElement／OpBeginAnyElement…OpEndElement、OpBegin{Choice,Sequence,All}…OpEnd* 為括號子句；OpAttribute、
//   OpQualifiedAttribute、OpOptional／OpAnyNumber／OpOneOrMore、OpFormatStruct、OpFormatListInsertTail、OpFormatDom 套用到下一個子句；
//   其餘為單一運算。Choice 依序比對第一個符合的分支；All 不限順序；ListInsertTail 每次出現配置一個節點（Next 為第一個欄位）接到串列尾。
// - 格式：UnicodeString／Uri／Name／DateTime／Duration 欄位存指標；Bool、整數、UuidUri、Float、Double 的 isptr 不為 0 時欄位存指向值的
//   指標（值另外配置），否則值直接放在欄位。Dom 存下一個子句所比對 XML 的第一個 WSDXML_NODE。Type 以欄位位置為被引用表的內容；
//   LookupType 以內容中某欄位的 URI 字串尋找 WSDXML_TYPE.Uri 相同的表（內建 ThisModel／ThisDevice／Relationship 與登錄的型別）。
// 自訂（文件未規定）：
// - 根內容：表以 OpFormatPointerToStruct（Struct(大小, 0)）開頭時，內容是存放本體指標的位置（本體指標即結構指標）；否則本體就是內容。
// - 序列化時 Optional／Choice 依「欄位是否有資料」決定（指標欄位非 NULL、串列非空；非指標的數值一律視為有資料）；Choice 取第一個有資料的
//   分支。Optional 的元素沒有任何有資料的欄位時不輸出。Repeat 直接套在「欄位是單一格式的 ListInsertTail」時是以空白分隔的清單
//   （xs:list，例如 Types、Scopes）。OpAttribute 比對沒有命名空間的屬性，OpQualifiedAttribute 比對含命名空間的屬性。
// - OpDynamicType 解析時改以登錄型別表中第一個元素名稱與目前元素相同的表比對；序列化不輸出。OpProcess／OpFormatXMLDeclaration 不做事。
// - 內建型別（第 0 層）以同一直譯器的子句樹實作：0 RELATIONSHIP、1 HOST、2 SERVICE、3 THIS_DEVICE、4 THIS_MODEL、5～8 SOAP 錯誤、
//   9 APP_SEQUENCE、20 SCOPES、22／23 REFERENCE_PARAMETERS／PROPERTIES、24 ENDPOINT_REFERENCE、25 METADATA_SECTION、26～30 事件、
//   31 LOCALIZED_STRING；ThisModel／ThisDevice／Relationship／SOAP_FAULT／METADATA_SECTION／APP_SEQUENCE／SCOPES 含元素本身，
//   其餘只描述內容。探索訊息與 SOAP 標頭／訊息（10～19、21、32～39）為 E_NOTIMPL。內建型別的元素順序依 DPWS 2006/02 與 SOAP 1.2。

namespace wsdb {
enum : std::uint8_t {
    none=0,end_of_table=1,begin_element=2,begin_any_element=3,end_element=4,element=5,any_element=6,any_elements=7,any_text=8,
    attribute=9,begin_choice=10,end_choice=11,begin_sequence=12,end_sequence=13,begin_all=14,end_all=15,anything=16,any_number=17,
    one_or_more=18,optional=19,f_bool=20,f_int8=21,f_int16=22,f_int32=23,f_int64=24,f_uint8=25,f_uint16=26,f_uint32=27,f_uint64=28,
    f_string=29,f_dom=30,f_struct=31,f_uri=32,f_uuid_uri=33,f_name=34,f_list=35,f_type=36,f_dynamic=37,f_lookup=38,f_duration=39,
    f_datetime=40,f_float=41,f_double=42,process=43,qualified_attribute=44,xml_declaration=45};
}
constexpr std::uint32_t unbounded=0xFFFFFFFFU;
constexpr std::uint64_t table_limit=1U<<16;
constexpr std::string_view ns_wsa04="http://schemas.xmlsoap.org/ws/2004/08/addressing",ns_wse="http://schemas.xmlsoap.org/ws/2004/08/eventing",
    ns_mex="http://schemas.xmlsoap.org/ws/2004/09/mex",ns_dpws="http://schemas.xmlsoap.org/ws/2006/02/devprof",
    ns_xml="http://www.w3.org/XML/1998/namespace";
constexpr std::string_view dialect_model="http://schemas.xmlsoap.org/ws/2006/02/devprof/ThisModel",
    dialect_device="http://schemas.xmlsoap.org/ws/2006/02/devprof/ThisDevice",
    dialect_relationship="http://schemas.xmlsoap.org/ws/2006/02/devprof/Relationship",
    relationship_host="http://schemas.xmlsoap.org/ws/2006/02/devprof/host";

struct Clause {
    enum class K : std::uint8_t {Nothing,Element,AnyElement,SkipElement,SkipAny,AnyElements,AnyText,Anything,Attribute,Choice,Sequence,All,
        Repeat,Format,Struct,List,Dom,Type,Dynamic,Lookup};
    K kind{K::Nothing};std::uint8_t op{};QName name;
    std::uint32_t a{},b{};              // Format：isptr／位移；Struct／List：大小／位移；Type：編碼／位移；Lookup：URI 欄位／位移；Attribute：a＝含命名空間
    std::uint32_t min{1},max{1};std::vector<Clause> kids;
};
using ClauseRef=std::shared_ptr<const Clause>;
struct Schema {
    WsdContextTables t;
    std::map<std::uint64_t,ClauseRef> parsed;   // 客體 WSDXML_TYPE.Table → 子句樹
    std::map<std::uint32_t,ClauseRef> builtin;
};

// ======== 子句建構（內建型別） ========
QName qn(std::string_view ns,std::string_view local){return {std::string(ns),std::string(local),{}};}
Clause c_make(Clause::K k,std::vector<Clause> kids={}){Clause c;c.kind=k;c.kids=std::move(kids);return c;}
Clause c_el(QName n,std::vector<Clause> body){auto c=c_make(Clause::K::Element,std::move(body));c.name=std::move(n);return c;}
Clause c_attr(QName n,Clause v,bool qualified=false){auto c=c_make(Clause::K::Attribute,{std::move(v)});c.name=std::move(n);c.a=qualified;return c;}
Clause c_fmt(std::uint8_t op,std::uint64_t offset,std::uint32_t isptr=0){auto c=c_make(Clause::K::Format);c.op=op;c.a=isptr;c.b=static_cast<std::uint32_t>(offset);return c;}
Clause c_repeat(std::uint32_t min,std::uint32_t max,Clause k){auto c=c_make(Clause::K::Repeat,{std::move(k)});c.min=min;c.max=max;return c;}
Clause c_opt(Clause k){return c_repeat(0,1,std::move(k));}
Clause c_some(Clause k){return c_repeat(1,unbounded,std::move(k));}
Clause c_many(Clause k){return c_repeat(0,unbounded,std::move(k));}
Clause c_sized(Clause::K k,std::uint64_t size,std::uint64_t offset,Clause next){
    auto c=c_make(k,{std::move(next)});c.a=static_cast<std::uint32_t>(size);c.b=static_cast<std::uint32_t>(offset);return c;}
Clause c_struct(std::uint64_t size,Clause next){return c_sized(Clause::K::Struct,size,0,std::move(next));}
Clause c_list(std::uint64_t size,std::uint64_t offset,Clause next){return c_sized(Clause::K::List,size,offset,std::move(next));}
Clause c_dom(std::uint64_t offset,Clause next){auto c=c_make(Clause::K::Dom,{std::move(next)});c.b=static_cast<std::uint32_t>(offset);return c;}
Clause c_rest(std::uint64_t offset){return c_dom(offset,c_make(Clause::K::AnyElements));}
Clause c_type(std::uint32_t index,std::uint64_t offset){auto c=c_make(Clause::K::Type);c.a=index;c.b=static_cast<std::uint32_t>(offset);return c;}
Clause c_skip(QName n){auto c=c_make(Clause::K::SkipElement);c.name=std::move(n);return c;}

// 內建型別（第 0 層）。u 為指標大小。
Clause builtin_clause(unsigned u,std::uint32_t index){
    using wsdb::f_string;using wsdb::f_uri;using wsdb::f_name;using wsdb::f_uint64;
    const auto dp=[](std::string_view l){return qn(ns_dpws,l);};
    const auto sp=[](std::string_view l){return qn(soap_ns,l);};
    const auto strings=[&](std::string_view element,std::uint64_t offset){return c_some(c_list(2ULL*u,offset,c_el(dp(element),{c_type(31,u)})));};
    switch(index){
    case 0:return c_struct(3ULL*u,c_el(dp("Relationship"),{c_attr(qn("","Type"),c_fmt(f_uri,0)),c_type(1,u),c_rest(2ULL*u)}));
    case 1:return c_struct(2ULL*u,c_make(Clause::K::Sequence,{c_opt(c_el(dp("Host"),{c_type(2,0)})),
                                                              c_many(c_list(2ULL*u,u,c_el(dp("Hosted"),{c_type(2,u)})))}));
    case 2:return c_struct(4ULL*u,c_make(Clause::K::Sequence,{c_some(c_list(2ULL*u,0,c_el(qn(ns_wsa04,"EndpointReference"),{c_type(24,u)}))),
        c_opt(c_el(dp("Types"),{c_many(c_list(2ULL*u,u,c_fmt(f_name,u)))})),c_opt(c_el(dp("ServiceId"),{c_fmt(f_uri,2ULL*u)})),c_rest(3ULL*u)}));
    case 3:return c_struct(4ULL*u,c_el(dp("ThisDevice"),{strings("FriendlyName",0),c_opt(c_el(dp("FirmwareVersion"),{c_fmt(f_string,u)})),
        c_opt(c_el(dp("SerialNumber"),{c_fmt(f_string,2ULL*u)})),c_rest(3ULL*u)}));
    case 4:return c_struct(7ULL*u,c_el(dp("ThisModel"),{strings("Manufacturer",0),c_opt(c_el(dp("ManufacturerUrl"),{c_fmt(f_uri,u)})),
        strings("ModelName",2ULL*u),c_opt(c_el(dp("ModelNumber"),{c_fmt(f_string,3ULL*u)})),c_opt(c_el(dp("ModelUrl"),{c_fmt(f_uri,4ULL*u)})),
        c_opt(c_el(dp("PresentationUrl"),{c_fmt(f_uri,5ULL*u)})),c_rest(6ULL*u)}));
    case 5:return c_struct(u,c_make(Clause::K::Sequence,{c_some(c_list(2ULL*u,0,c_el(sp("Text"),{c_type(31,u)})))}));
    case 6:case 7:return c_struct(2ULL*u,c_make(Clause::K::Sequence,{c_el(sp("Value"),{c_fmt(f_name,0)}),c_opt(c_el(sp("Subcode"),{c_type(6,u)}))}));
    case 8:return c_struct(5ULL*u,c_el(sp("Fault"),{c_el(sp("Code"),{c_type(7,0)}),c_el(sp("Reason"),{c_type(5,u)}),
        c_opt(c_el(sp("Node"),{c_fmt(f_uri,2ULL*u)})),c_opt(c_el(sp("Role"),{c_fmt(f_uri,3ULL*u)})),c_opt(c_dom(4ULL*u,c_skip(sp("Detail"))))}));
    case 9:return c_struct(24,c_el(qn(v2005.wsd,"AppSequence"),{c_attr(qn("","InstanceId"),c_fmt(f_uint64,0)),
        c_opt(c_attr(qn("","SequenceId"),c_fmt(f_uri,8))),c_attr(qn("","MessageNumber"),c_fmt(f_uint64,16))}));
    case 20:return c_struct(2ULL*u,c_el(qn(v2005.wsd,"Scopes"),{c_opt(c_attr(qn("","MatchBy"),c_fmt(f_uri,0))),c_many(c_list(2ULL*u,u,c_fmt(f_uri,u)))}));
    case 22:case 23:return c_rest(0);
    case 24:return c_struct(6ULL*u,c_make(Clause::K::Sequence,{c_el(qn(ns_wsa04,"Address"),{c_fmt(f_uri,0)}),
        c_opt(c_el(qn(ns_wsa04,"ReferenceProperties"),{c_type(23,u)})),c_opt(c_el(qn(ns_wsa04,"ReferenceParameters"),{c_type(22,2ULL*u)})),
        c_opt(c_el(qn(ns_wsa04,"PortType"),{c_fmt(f_name,3ULL*u)})),c_opt(c_el(qn(ns_wsa04,"ServiceName"),{c_fmt(f_name,4ULL*u)})),c_rest(5ULL*u)}));
    case 25:{
        auto lookup=c_make(Clause::K::Lookup);lookup.a=0;lookup.b=2*u;
        return c_struct(6ULL*u,c_el(qn(ns_mex,"MetadataSection"),{c_attr(qn("","Dialect"),c_fmt(f_uri,0)),c_opt(c_attr(qn("","Identifier"),c_fmt(f_uri,u))),
            c_opt(c_make(Clause::K::Choice,{std::move(lookup),c_el(qn(ns_mex,"MetadataReference"),{c_type(24,3ULL*u)}),
                                            c_el(qn(ns_mex,"Location"),{c_fmt(f_uri,4ULL*u)})})),c_rest(5ULL*u)}));
    }
    case 26:return c_struct(u,c_many(c_list(2ULL*u,0,c_fmt(f_uri,u))));
    case 27:return c_struct(3ULL*u,c_make(Clause::K::Sequence,{c_opt(c_attr(qn("","Dialect"),c_fmt(f_uri,0))),c_type(26,u)}));
    case 28:return c_struct(2ULL*u,c_make(Clause::K::Choice,{c_fmt(wsdb::f_duration,0),c_fmt(wsdb::f_datetime,u)}));
    case 29:return c_struct(u,c_el(qn(ns_wse,"NotifyTo"),{c_type(24,0)}));
    case 30:return c_struct(3ULL*u,c_make(Clause::K::Sequence,{c_opt(c_attr(qn("","Mode"),c_fmt(f_uri,0))),c_type(29,u)}));
    case 31:return c_struct(2ULL*u,c_make(Clause::K::Sequence,{c_opt(c_attr(qn(ns_xml,"lang"),c_fmt(f_string,0),true)),c_fmt(f_string,u)}));
    default:fail(index<40?e_notimpl:e_invalidarg);
    }
}
// mex:Metadata 本體（GetMetadata／WS-Transfer Get 的回應）：本體區塊的第一個欄位為 WSD_METADATA_SECTION_LIST 的串列首。
Clause metadata_table(unsigned u){return c_make(Clause::K::Sequence,{c_el(qn(ns_mex,"Metadata"),{c_many(c_list(2ULL*u,0,c_type(25,u)))})});}

// ======== 客體型別表 ========
QName encoded_name(Ops& o,const WsdContextTables& t,std::uint32_t code){
    const auto index=code&0xFFFFU,space_code=code>>16,space_index=space_code&0xFFFU,layer=space_code>>12;
    if(layer==0){
        if(space_index>=t.builtin.size() || index>=t.builtin[space_index].names.size())fail(e_invalidarg);
        const auto& s=t.builtin[space_index];return {to8(s.uri),to8(s.names[index]),to8(s.prefix)};
    }
    const auto u=o.u();const auto& table=t.namespaces[layer];
    std::uint64_t ns=0;
    for(const auto p:table)if(o.m.load(GuestAddress{p+3ULL*u+2},16)==space_code){ns=p;break;}
    if(!ns){if(space_index>=table.size())fail(e_invalidarg);ns=table[space_index];}
    const auto count=o.m.load(GuestAddress{ns+3ULL*u},16);const auto names=o.ptr(ns+2ULL*u);
    if(index>=count || !names)fail(e_invalidarg);
    auto q=read_name(o,names+index*2ULL*u);
    if(q.ns.empty())if(const auto uri=o.text(o.ptr(ns)))q.ns=to8(*uri);
    return q;
}
struct TableParser {
    Ops& o;const WsdContextTables& t;std::uint64_t at,end;unsigned depth{};
    std::uint8_t byte(){if(at>=end)fail(e_invalidarg);return static_cast<std::uint8_t>(o.m.load(GuestAddress{at++},8));}
    std::uint32_t word(){std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=static_cast<std::uint32_t>(byte())<<(8*i);return v;}
    std::vector<Clause> until(std::uint8_t closing){
        std::vector<Clause> out;
        for(;;){const auto op=byte();if(op==closing)return out;if(out.size()>=element_limit)fail(e_invalidarg);out.push_back(clause(op));}
    }
    Clause clause(std::uint8_t op){
        using K=Clause::K;namespace b=wsdb;
        if(++depth>depth_limit*4)fail(e_invalidarg);
        struct Leave {unsigned& d;~Leave(){--d;}} leave{depth};
        Clause c;
        switch(op){
        case b::none:break;
        case b::begin_element:c.kind=K::Element;c.name=encoded_name(o,t,word());c.kids=until(b::end_element);break;
        case b::begin_any_element:c.kind=K::AnyElement;c.kids=until(b::end_element);break;
        case b::element:c.kind=K::SkipElement;c.name=encoded_name(o,t,word());break;
        case b::any_element:c.kind=K::SkipAny;break;
        case b::any_elements:c.kind=K::AnyElements;break;
        case b::any_text:c.kind=K::AnyText;break;
        case b::anything:c.kind=K::Anything;break;
        case b::attribute:case b::qualified_attribute:
            c.kind=K::Attribute;c.name=encoded_name(o,t,word());c.a=op==b::qualified_attribute;c.kids.push_back(clause(byte()));break;
        case b::begin_choice:c.kind=K::Choice;c.kids=until(b::end_choice);break;
        case b::begin_sequence:c.kind=K::Sequence;c.kids=until(b::end_sequence);break;
        case b::begin_all:c.kind=K::All;c.kids=until(b::end_all);break;
        case b::any_number:case b::one_or_more:case b::optional:
            c.kind=K::Repeat;c.min=op==b::one_or_more?1U:0U;c.max=op==b::optional?1U:unbounded;c.kids.push_back(clause(byte()));break;
        case b::f_bool:case b::f_int8:case b::f_int16:case b::f_int32:case b::f_int64:case b::f_uint8:case b::f_uint16:case b::f_uint32:
        case b::f_uint64:case b::f_uuid_uri:case b::f_float:case b::f_double:
            c.kind=K::Format;c.op=op;c.a=word();c.b=word();break;
        case b::f_string:case b::f_uri:case b::f_name:case b::f_duration:case b::f_datetime:c.kind=K::Format;c.op=op;c.b=word();break;
        case b::f_dom:c.kind=K::Dom;c.b=word();c.kids.push_back(clause(byte()));break;
        case b::f_struct:case b::f_list:c.kind=op==b::f_struct?K::Struct:K::List;c.a=word();c.b=word();c.kids.push_back(clause(byte()));break;
        case b::f_type:c.kind=K::Type;c.a=word();c.b=word();break;
        case b::f_dynamic:c.kind=K::Dynamic;c.a=word();c.b=word();break;
        case b::f_lookup:c.kind=K::Lookup;c.a=word();c.b=word();break;
        case b::process:case b::xml_declaration:(void)word();break;
        default:fail(e_invalidarg);
        }
        if((c.kind==K::Struct || c.kind==K::List) && (c.a==0 || c.a>0x100000U))fail(e_invalidarg);
        return c;
    }
};
ClauseRef guest_table(Ops& o,Schema& s,std::uint64_t table){
    if(!table)fail(e_invalidarg);
    if(const auto found=s.parsed.find(table);found!=s.parsed.end())return found->second;
    TableParser p{o,s.t,table,table+table_limit};
    auto c=std::make_shared<Clause>();c->kind=Clause::K::Sequence;c->kids=p.until(wsdb::end_of_table);
    s.parsed.emplace(table,c);
    return c;
}
ClauseRef builtin_type(Ops& o,Schema& s,std::uint32_t index){
    if(const auto found=s.builtin.find(index);found!=s.builtin.end())return found->second;
    // 與客體表相同包成序列（根內容規則依第一個子句判斷）
    auto c=std::make_shared<Clause>(c_make(Clause::K::Sequence,{builtin_clause(o.u(),index)}));s.builtin.emplace(index,c);return c;
}
ClauseRef type_clause(Ops& o,Schema& s,std::uint32_t code){
    const auto index=code&0x0FFFFFFFU,layer=code>>28;
    if(layer==0)return builtin_type(o,s,index);
    const auto& list=s.t.types[layer];if(index>=list.size())fail(e_invalidarg);
    return guest_table(o,s,o.ptr(list[index]+o.u()));
}
// WSDXML_TYPE 指標 → 子句（作業的 RequestType／ResponseType）。
ClauseRef xml_type(Ops& o,Schema& s,std::uint64_t type){if(!type)fail(e_invalidarg);return guest_table(o,s,o.ptr(type+o.u()));}
std::optional<std::string> type_uri(Ops& o,std::uint64_t type){
    if(!type)return std::nullopt;const auto t=o.text(o.ptr(type));if(!t || t->empty())return std::nullopt;return to8(*t);
}
ClauseRef uri_clause(Ops& o,Schema& s,std::string_view uri){
    if(uri==dialect_model)return builtin_type(o,s,4);
    if(uri==dialect_device)return builtin_type(o,s,3);
    if(uri==dialect_relationship)return builtin_type(o,s,0);
    for(unsigned layer=1;layer<s.t.types.size();++layer)
        for(const auto type:s.t.types[layer])if(type_uri(o,type)==uri)return guest_table(o,s,o.ptr(type+o.u()));
    return nullptr;
}
bool pointer_root(const Clause& table){
    for(const auto& k:table.kids){if(k.kind==Clause::K::Nothing)continue;return k.kind==Clause::K::Struct && k.b==0;}
    return false;
}
const QName* first_element(const Clause& c,unsigned depth=0){
    if(depth>8)return nullptr;
    if(c.kind==Clause::K::Element)return &c.name;
    if((c.kind==Clause::K::Struct || c.kind==Clause::K::Sequence) && !c.kids.empty())return first_element(c.kids.front(),depth+1);
    return nullptr;
}

// ======== 值的文字形式 ========
std::optional<std::int64_t> signed_text(std::string_view s){
    bool negative=false;
    if(!s.empty() && (s[0]=='-' || s[0]=='+')){negative=s[0]=='-';s.remove_prefix(1);}
    const auto v=decimal(s);if(!v)return std::nullopt;
    if(negative){if(*v>0x8000000000000000ULL)return std::nullopt;return static_cast<std::int64_t>(0-*v);}
    if(*v>0x7FFFFFFFFFFFFFFFULL)return std::nullopt;
    return static_cast<std::int64_t>(*v);
}
std::optional<double> real_value(std::string_view s){
    if(s=="INF")return HUGE_VAL;
    if(s=="-INF")return -HUGE_VAL;
    if(s=="NaN")return std::nan("");
    if(s.empty() || s.size()>64)return std::nullopt;
    for(const char c:s)if(!((c>='0' && c<='9') || c=='+' || c=='-' || c=='.' || c=='e' || c=='E'))return std::nullopt;
    const std::string text(s);char* end=nullptr;const double v=std::strtod(text.c_str(),&end);
    if(end!=text.c_str()+text.size())return std::nullopt;
    return v;
}
std::string real_text(double v,int digits){
    if(std::isnan(v))return "NaN";
    if(std::isinf(v))return v<0?"-INF":"INF";
    char buffer[64];std::snprintf(buffer,sizeof buffer,"%.*g",digits,v);return buffer;
}
std::optional<Bytes> guid_value(std::string_view s){
    if(s.size()<9 || lower(s.substr(0,9))!="urn:uuid:")return std::nullopt;
    s.remove_prefix(9);
    if(s.size()!=36 || s[8]!='-' || s[13]!='-' || s[18]!='-' || s[23]!='-')return std::nullopt;
    std::string hex;for(const char c:s)if(c!='-')hex+=c;
    std::array<std::uint8_t,16> raw{};
    for(std::size_t i=0;i<16;++i){
        unsigned v=0;
        for(std::size_t j=0;j<2;++j){
            const char c=hex[i*2+j];unsigned d;
            if(c>='0' && c<='9')d=static_cast<unsigned>(c-'0');else if(c>='a' && c<='f')d=static_cast<unsigned>(c-'a'+10);
            else if(c>='A' && c<='F')d=static_cast<unsigned>(c-'A'+10);else return std::nullopt;
            v=v*16+d;
        }
        raw[i]=static_cast<std::uint8_t>(v);
    }
    // 文字順序 → GUID 記憶體配置（Data1／Data2／Data3 為小端）
    return Bytes{raw[3],raw[2],raw[1],raw[0],raw[5],raw[4],raw[7],raw[6],raw[8],raw[9],raw[10],raw[11],raw[12],raw[13],raw[14],raw[15]};
}
std::string guid_text(const Bytes& b){
    static constexpr char hex[]="0123456789abcdef";
    static constexpr std::array<std::size_t,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    std::string s="urn:uuid:";
    for(std::size_t i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)s+='-';const auto v=b[order[i]];s+=hex[v>>4];s+=hex[v&15];}
    return s;
}
// xs:dateTime ⇄ WSD_DATETIME｛isPositive, year, month, day, hour, minute, second, millisecond(16), TZIsLocal(20), TZIsPositive(24),
// TZHour(28), TZMinute(29)｝。沒有時區時 TZIsLocal 為 TRUE。
std::optional<Bytes> datetime_value(std::string_view s){
    Bytes b(32,0);bool positive=true;
    if(!s.empty() && s[0]=='-'){positive=false;s.remove_prefix(1);}
    const auto dash=s.find('-');if(dash==std::string_view::npos || dash<4)return std::nullopt;
    const auto year=decimal(s.substr(0,dash));if(!year || *year>0xFFFFFFFFULL)return std::nullopt;
    s.remove_prefix(dash+1);
    const auto two=[&](char after)->std::optional<unsigned>{
        if(s.size()<2)return std::nullopt;const auto v=decimal(s.substr(0,2));if(!v)return std::nullopt;
        s.remove_prefix(2);if(after){if(s.empty() || s[0]!=after)return std::nullopt;s.remove_prefix(1);}
        return static_cast<unsigned>(*v);};
    const auto month=two('-'),day=two('T'),hour=two(':'),minute=two(':'),second=two(0);
    if(!month || !day || !hour || !minute || !second || *month<1 || *month>12 || *day<1 || *day>31 || *hour>24 || *minute>59 || *second>60)return std::nullopt;
    unsigned ms=0;
    if(!s.empty() && s[0]=='.'){
        s.remove_prefix(1);std::size_t n=0;unsigned scale=100;
        while(n<s.size() && s[n]>='0' && s[n]<='9'){if(scale){ms+=static_cast<unsigned>(s[n]-'0')*scale;scale/=10;}++n;}
        if(!n)return std::nullopt;
        s.remove_prefix(n);
    }
    bool local=true,tz_positive=true;unsigned tz_hour=0,tz_minute=0;
    if(s=="Z"){local=false;s={};}
    else if(!s.empty() && (s[0]=='+' || s[0]=='-')){
        tz_positive=s[0]=='+';s.remove_prefix(1);local=false;
        const auto h=two(':'),m=two(0);if(!h || !m || *h>14 || *m>59)return std::nullopt;tz_hour=*h;tz_minute=*m;
    }
    if(!s.empty())return std::nullopt;
    const auto put32=[&](std::size_t at,std::uint32_t v){for(unsigned i=0;i<4;++i)b[at+i]=static_cast<std::uint8_t>(v>>(8*i));};
    put32(0,positive);put32(4,static_cast<std::uint32_t>(*year));
    b[8]=static_cast<std::uint8_t>(*month);b[9]=static_cast<std::uint8_t>(*day);b[10]=static_cast<std::uint8_t>(*hour);
    b[11]=static_cast<std::uint8_t>(*minute);b[12]=static_cast<std::uint8_t>(*second);
    put32(16,ms);put32(20,local);put32(24,tz_positive);b[28]=static_cast<std::uint8_t>(tz_hour);b[29]=static_cast<std::uint8_t>(tz_minute);
    return b;
}
std::uint32_t le32(const Bytes& b,std::size_t at){
    return std::uint32_t{b[at]}|std::uint32_t{b[at+1]}<<8|std::uint32_t{b[at+2]}<<16|std::uint32_t{b[at+3]}<<24;
}
std::string datetime_text(const Bytes& b){
    char buffer[96];
    std::snprintf(buffer,sizeof buffer,"%s%04u-%02u-%02uT%02u:%02u:%02u",le32(b,0)?"":"-",le32(b,4),b[8],b[9],b[10],b[11],b[12]);
    std::string s=buffer;
    if(const auto ms=le32(b,16)%1000){std::snprintf(buffer,sizeof buffer,".%03u",ms);s+=buffer;}
    if(!le32(b,20)){
        if(!b[28] && !b[29])s+='Z';
        else{std::snprintf(buffer,sizeof buffer,"%c%02u:%02u",le32(b,24)?'+':'-',b[28],b[29]);s+=buffer;}
    }
    return s;
}
// xs:duration ⇄ WSD_DURATION｛isPositive, year, month, day, hour, minute, second, millisecond｝（各 ULONG）。
std::optional<Bytes> duration_value(std::string_view s){
    std::array<std::uint32_t,8> f{1,0,0,0,0,0,0,0};
    if(!s.empty() && s[0]=='-'){f[0]=0;s.remove_prefix(1);}
    if(s.empty() || s[0]!='P')return std::nullopt;
    s.remove_prefix(1);
    bool time=false,any=false;
    while(!s.empty()){
        if(s[0]=='T'){if(time)return std::nullopt;time=true;s.remove_prefix(1);if(s.empty())return std::nullopt;continue;}
        std::size_t n=0;while(n<s.size() && s[n]>='0' && s[n]<='9')++n;
        if(!n || n>10)return std::nullopt;
        const auto v=decimal(s.substr(0,n));if(!v || *v>0xFFFFFFFFULL)return std::nullopt;
        s.remove_prefix(n);
        if(s.empty())return std::nullopt;
        std::uint32_t fraction=0;
        if(s[0]=='.'){
            if(!time)return std::nullopt;
            s.remove_prefix(1);std::size_t m=0;unsigned scale=100;
            while(m<s.size() && s[m]>='0' && s[m]<='9'){if(scale){fraction+=static_cast<unsigned>(s[m]-'0')*scale;scale/=10;}++m;}
            if(!m || s.size()==m || s[m]!='S')return std::nullopt;
            s.remove_prefix(m);
        }
        const char unit=s[0];s.remove_prefix(1);
        const auto value=static_cast<std::uint32_t>(*v);
        if(!time && unit=='Y')f[1]=value;else if(!time && unit=='M')f[2]=value;else if(!time && unit=='D')f[3]=value;
        else if(time && unit=='H')f[4]=value;else if(time && unit=='M')f[5]=value;else if(time && unit=='S'){f[6]=value;f[7]=fraction;}
        else return std::nullopt;
        any=true;
    }
    if(!any)return std::nullopt;
    Bytes b(32,0);
    for(std::size_t i=0;i<8;++i)for(unsigned j=0;j<4;++j)b[i*4+j]=static_cast<std::uint8_t>(f[i]>>(8*j));
    return b;
}
std::string duration_text(const Bytes& b){
    std::string s=le32(b,0)?"P":"-P";
    static constexpr char date_units[]="YMD";
    for(unsigned i=0;i<3;++i)if(const auto v=le32(b,4+4*i))s+=std::to_string(v)+date_units[i];
    const auto h=le32(b,16),m=le32(b,20),sec=le32(b,24),ms=le32(b,28);
    if(h || m || sec || ms){
        s+='T';
        if(h)s+=std::to_string(h)+"H";
        if(m)s+=std::to_string(m)+"M";
        if(sec || ms){
            s+=std::to_string(sec);
            if(ms%1000){char buffer[8];std::snprintf(buffer,sizeof buffer,".%03u",ms%1000);s+=buffer;}
            s+='S';
        }
    }
    if(s=="P" || s=="-P")s+="T0S";
    return s;
}
bool pointer_format(std::uint8_t op){
    return op==wsdb::f_string || op==wsdb::f_uri || op==wsdb::f_name || op==wsdb::f_datetime || op==wsdb::f_duration;
}
unsigned format_bits(std::uint8_t op){
    switch(op){
    case wsdb::f_int8:case wsdb::f_uint8:return 8;
    case wsdb::f_int16:case wsdb::f_uint16:return 16;
    case wsdb::f_int64:case wsdb::f_uint64:case wsdb::f_double:return 64;
    default:return 32;
    }
}

// ======== XML → 結構（解析） ========
// owner 為連結記憶體的根區塊；為 0 時第一個配置成為根區塊（呼叫端以它釋放全部，失敗時亦同）。
struct Reader {
    Ops& o;Schema& s;std::uint64_t& owner;std::size_t budget{element_limit};unsigned depth{};
    struct Cursor {const XNode* element;std::size_t index;};
    std::uint64_t alloc(std::uint64_t size){
        if(!budget--)fail(e_outofmemory);
        if(!owner){owner=o.alloc(0,size);return owner;}
        return o.alloc(owner,size);
    }
    std::uint64_t root(){if(!owner)owner=o.alloc(0,8);return owner;}
    static void skip_space(Cursor& c){
        const auto& kids=c.element->kids;
        while(c.index<kids.size() && kids[c.index].text && trim(kids[c.index].value).empty())++c.index;
    }
    void append(std::uint64_t head,std::uint64_t node){
        std::size_t guard=0;
        for(auto at=head;;){const auto next=o.ptr(at);if(!next){o.put(at,node);return;}if(++guard>element_limit*4)fail(e_invalidarg);at=next;}
    }
    // 單一格式的值；isptr 的值另外配置。
    bool value(const Clause& c,std::uint64_t ctx,std::string_view raw,const XNode& scope){
        namespace b=wsdb;
        const auto at=ctx+c.b;const auto t=trim(raw);
        const auto place=[&](std::uint64_t size)->std::uint64_t{if(!c.a)return at;const auto p=alloc(size);o.put(at,p);return p;};
        switch(c.op){
        case b::f_bool:{
            std::uint32_t v;if(t=="true" || t=="1")v=1;else if(t=="false" || t=="0")v=0;else return false;
            o.put32(place(4),v);return true;
        }
        case b::f_int8:case b::f_int16:case b::f_int32:case b::f_int64:{
            const auto v=signed_text(t);const auto bits=format_bits(c.op);if(!v)return false;
            if(bits<64){const auto limit=std::int64_t{1}<<(bits-1);if(*v<-limit || *v>=limit)return false;}
            o.m.store(GuestAddress{place(bits/8)},static_cast<std::uint8_t>(bits),static_cast<std::uint64_t>(*v));return true;
        }
        case b::f_uint8:case b::f_uint16:case b::f_uint32:case b::f_uint64:{
            auto digits=std::string_view(t);if(!digits.empty() && digits[0]=='+')digits.remove_prefix(1);
            const auto v=decimal(digits);const auto bits=format_bits(c.op);if(!v)return false;
            if(bits<64 && *v>=(std::uint64_t{1}<<bits))return false;
            o.m.store(GuestAddress{place(bits/8)},static_cast<std::uint8_t>(bits),*v);return true;
        }
        case b::f_float:{const auto v=real_value(t);if(!v)return false;o.put32(place(4),std::bit_cast<std::uint32_t>(static_cast<float>(*v)));return true;}
        case b::f_double:{const auto v=real_value(t);if(!v)return false;o.put64(place(8),std::bit_cast<std::uint64_t>(*v));return true;}
        case b::f_string:o.put(at,o.string(root(),to16(raw)));return true;
        case b::f_uri:o.put(at,o.string(root(),to16(t)));return true;
        case b::f_uuid_uri:{const auto g=guid_value(t);if(!g)return false;o.write(place(16),*g);return true;}
        case b::f_name:{const auto q=qnames(scope,t);if(q.size()!=1)return false;o.put(at,name_block(o,root(),q.front()));return true;}
        case b::f_datetime:case b::f_duration:{
            const auto v=c.op==b::f_datetime?datetime_value(t):duration_value(t);if(!v)return false;
            const auto p=alloc(32);o.write(p,*v);o.put(at,p);return true;
        }
        default:return false;
        }
    }
    // 屬性值或元素文字：單一格式，或以空白分隔的清單。
    bool text_value(const Clause& c,std::uint64_t ctx,std::string_view text,const XNode& scope){
        if(c.kind==Clause::K::Format)return value(c,ctx,text,scope);
        if(c.kind==Clause::K::Repeat && c.kids.front().kind==Clause::K::List && c.kids.front().kids.front().kind==Clause::K::Format){
            const auto& list=c.kids.front();const auto items=tokens(text);
            if(items.size()<c.min || items.size()>c.max)return false;
            for(const auto& item:items){const auto node=alloc(list.a);if(!value(list.kids.front(),node,item,scope))return false;append(ctx+list.b,node);}
            return true;
        }
        return false;
    }
    bool match(const Clause& c,std::uint64_t ctx,Cursor& cur){
        using K=Clause::K;
        if(++depth>depth_limit*8)fail(e_invalidarg);
        struct Leave {unsigned& d;~Leave(){--d;}} leave{depth};
        const auto& kids=cur.element->kids;
        switch(c.kind){
        case K::Nothing:return true;
        case K::Element:case K::AnyElement:case K::SkipElement:case K::SkipAny:{
            skip_space(cur);
            if(cur.index>=kids.size() || kids[cur.index].text)return false;
            const auto& e=kids[cur.index];
            if((c.kind==K::Element || c.kind==K::SkipElement) && (e.ns!=c.name.ns || e.local!=c.name.local))return false;
            if(c.kind==K::Element || c.kind==K::AnyElement){
                Cursor inner{&e,0};
                for(const auto& k:c.kids)if(!match(k,ctx,inner))return false;
            }
            ++cur.index;return true;
        }
        case K::AnyElements:case K::Anything:cur.index=kids.size();return true;
        case K::AnyText:if(cur.index<kids.size() && kids[cur.index].text)++cur.index;return true;
        case K::Attribute:{
            for(const auto& a:cur.element->attrs){
                if(a.local!=c.name.local || (c.a?a.ns!=c.name.ns:!a.ns.empty()))continue;
                return text_value(c.kids.front(),ctx,a.value,*cur.element);
            }
            return false;
        }
        case K::Choice:
            for(const auto& k:c.kids){const auto mark=cur.index;if(match(k,ctx,cur))return true;cur.index=mark;}
            return false;
        case K::Sequence:
            for(const auto& k:c.kids)if(!match(k,ctx,cur))return false;
            return true;
        case K::All:{
            std::vector<bool> done(c.kids.size());
            for(bool progress=true;progress;){
                progress=false;
                for(std::size_t i=0;i<c.kids.size();++i){
                    if(done[i])continue;
                    const auto mark=cur.index;
                    if(match(c.kids[i],ctx,cur) && cur.index>mark){done[i]=true;progress=true;}else cur.index=mark;
                }
            }
            for(std::size_t i=0;i<c.kids.size();++i)if(!done[i] && !match(c.kids[i],ctx,cur))return false;
            return true;
        }
        case K::Repeat:{
            const auto& k=c.kids.front();
            if(k.kind==K::List && k.kids.front().kind==K::Format){
                std::string text;
                if(cur.index<kids.size() && kids[cur.index].text){text=kids[cur.index].value;++cur.index;}
                return text_value(c,ctx,text,*cur.element);
            }
            std::uint32_t count=0;
            while(count<c.max){
                const auto mark=cur.index;
                if(!match(k,ctx,cur)){cur.index=mark;break;}
                ++count;
                if(cur.index==mark)break;   // 沒有消耗內容時不再重複
            }
            return count>=c.min;
        }
        case K::Format:{
            std::string text;
            if(cur.index<kids.size() && kids[cur.index].text){text=kids[cur.index].value;++cur.index;}
            return value(c,ctx,text,*cur.element);
        }
        case K::Struct:{
            const auto block=alloc(c.a);o.put(ctx+c.b,block);
            if(match(c.kids.front(),block,cur))return true;
            o.put(ctx+c.b,0);return false;
        }
        case K::List:{
            const auto node=alloc(c.a);
            if(!match(c.kids.front(),node,cur))return false;
            append(ctx+c.b,node);return true;
        }
        case K::Dom:{
            const auto mark=cur.index;
            if(!match(c.kids.front(),ctx,cur))return false;
            const std::vector<XNode> nodes(kids.begin()+static_cast<std::ptrdiff_t>(mark),kids.begin()+static_cast<std::ptrdiff_t>(cur.index));
            if(!nodes.empty())(void)root();
            o.put(ctx+c.b,nodes.empty()?0:elements(o,owner,0,nodes,budget));
            return true;
        }
        case K::Type:return match(*type_clause(o,s,c.a),ctx+c.b,cur);
        case K::Lookup:{
            const auto uri=o.text(o.ptr(ctx+c.a));if(!uri)return false;
            const auto t=uri_clause(o,s,to8(*uri));
            return t && match(*t,ctx+c.b,cur);
        }
        case K::Dynamic:{
            skip_space(cur);
            if(cur.index>=kids.size() || kids[cur.index].text)return false;
            const auto& e=kids[cur.index];
            for(unsigned layer=1;layer<s.t.types.size();++layer)for(const auto type:s.t.types[layer]){
                const auto t=guest_table(o,s,o.ptr(type+o.u()));
                const auto* name=t->kids.empty()?nullptr:first_element(t->kids.front());
                if(!name || name->ns!=e.ns || name->local!=e.local)continue;
                const auto mark=cur.index;
                if(match(*t,ctx+c.b,cur))return true;
                cur.index=mark;
            }
            return false;
        }
        }
        return false;
    }
};
// XML（parent 的子節點）→ 本體，配置在 owner 的連結記憶體（owner 為 0 時本體或第一個配置成為根區塊）；不符合型別表時
// E_INVALIDARG（已配置者留在 owner，由呼叫端釋放）。表不以 OpFormatPointerToStruct 開頭時本體為 256 位元組的區塊。
std::uint64_t read_body(Ops& o,Schema& s,const Clause& table,const XNode& parent,std::uint64_t& owner){
    Reader r{o,s,owner};Reader::Cursor cur{&parent,0};
    if(pointer_root(table)){
        Scratch slot(o,8);
        if(!r.match(table,slot.at,cur))fail(e_invalidarg);
        return o.ptr(slot.at);
    }
    const auto body=r.alloc(256);
    if(!r.match(table,body,cur))fail(e_invalidarg);
    return body;
}

// ======== 結構 → XML（序列化） ========
struct Writer {
    Ops& o;Schema& s;unsigned depth{};
    std::vector<std::pair<std::string,std::string>> spaces;   // 命名空間 → 前綴（宣告在 Envelope）
    struct Out {std::string attributes,content;};
    Writer(Ops& ops,Schema& schema,std::string_view wsa):o(ops),s(schema){spaces.emplace_back(soap_ns,"soap");spaces.emplace_back(wsa,"wsa");}
    std::string prefix_of(const std::string& uri){
        if(uri==ns_xml)return "xml";
        for(const auto& [u,p]:spaces)if(u==uri)return p;
        std::string preferred;
        for(const auto& space:s.t.spaces)if(to8(space.uri)==uri){preferred=to8(space.prefix);break;}
        const auto taken=[&](const std::string& p){
            return p=="xml" || lower(p).starts_with("xml") || std::any_of(spaces.begin(),spaces.end(),[&](const auto& x){return x.second==p;});};
        if(preferred.empty() || !wsxml::ncname(preferred) || taken(preferred))
            for(unsigned i=0;;++i){preferred="n"+std::to_string(i);if(!taken(preferred))break;}
        spaces.emplace_back(uri,preferred);
        return preferred;
    }
    std::string qname(const QName& q){return q.ns.empty()?q.local:prefix_of(q.ns)+":"+q.local;}
    std::string declarations() const{
        std::string d;
        for(std::size_t i=2;i<spaces.size();++i)d+=" xmlns:"+spaces[i].second+"=\""+escape(spaces[i].first,true)+"\"";
        return d;
    }
    std::optional<std::string> format_text(const Clause& c,std::uint64_t ctx){
        namespace b=wsdb;
        auto at=ctx+c.b;
        if(c.a && !pointer_format(c.op)){at=o.ptr(at);if(!at)return std::nullopt;}
        switch(c.op){
        case b::f_bool:return std::string(o.u32(at)?"true":"false");
        case b::f_int8:case b::f_int16:case b::f_int32:case b::f_int64:{
            const auto bits=format_bits(c.op);auto v=o.m.load(GuestAddress{at},static_cast<std::uint8_t>(bits));
            if(bits<64 && (v>>(bits-1)&1))v|=~0ULL<<bits;
            return std::to_string(static_cast<std::int64_t>(v));
        }
        case b::f_uint8:case b::f_uint16:case b::f_uint32:case b::f_uint64:
            return std::to_string(o.m.load(GuestAddress{at},static_cast<std::uint8_t>(format_bits(c.op))));
        case b::f_float:return real_text(std::bit_cast<float>(o.u32(at)),9);
        case b::f_double:return real_text(std::bit_cast<double>(o.u64(at)),17);
        case b::f_string:case b::f_uri:{const auto t=o.text(o.ptr(at),long_text_limit);if(!t)return std::nullopt;return to8(*t);}
        case b::f_uuid_uri:return guid_text(o.read(at,16));
        case b::f_name:{const auto n=o.ptr(at);if(!n)return std::nullopt;return qname(read_name(o,n));}
        case b::f_datetime:{const auto p=o.ptr(at);if(!p)return std::nullopt;return datetime_text(o.read(p,32));}
        case b::f_duration:{const auto p=o.ptr(at);if(!p)return std::nullopt;return duration_text(o.read(p,32));}
        default:return std::nullopt;
        }
    }
    std::optional<std::string> text_of(const Clause& c,std::uint64_t ctx){
        if(c.kind==Clause::K::Format)return format_text(c,ctx);
        if(c.kind==Clause::K::Repeat && c.kids.front().kind==Clause::K::List && c.kids.front().kids.front().kind==Clause::K::Format){
            const auto& list=c.kids.front();std::string joined;std::size_t guard=0;
            for(auto node=o.ptr(ctx+list.b);node;node=o.ptr(node)){
                if(++guard>element_limit*4)fail(e_invalidarg);
                if(const auto t=format_text(list.kids.front(),node)){if(!joined.empty())joined+=' ';joined+=*t;}
            }
            return joined;
        }
        return std::nullopt;
    }
    bool present(const Clause& c,std::uint64_t ctx){
        using K=Clause::K;
        if(++depth>depth_limit*8)fail(e_invalidarg);
        struct Leave {unsigned& d;~Leave(){--d;}} leave{depth};
        switch(c.kind){
        case K::Element:case K::AnyElement:case K::Sequence:case K::All:case K::Choice:
            return std::any_of(c.kids.begin(),c.kids.end(),[&](const Clause& k){return present(k,ctx);});
        case K::Attribute:case K::Repeat:return present(c.kids.front(),ctx);
        case K::Format:return !(pointer_format(c.op) || c.a) || o.ptr(ctx+c.b)!=0;
        case K::Struct:case K::List:case K::Dom:case K::Dynamic:case K::Lookup:return o.ptr(ctx+c.b)!=0;
        case K::Type:return present(*type_clause(o,s,c.a),ctx+c.b);
        default:return false;
        }
    }
    void emit(const Clause& c,std::uint64_t ctx,Out& out){
        using K=Clause::K;
        if(++depth>depth_limit*8)fail(e_invalidarg);
        struct Leave {unsigned& d;~Leave(){--d;}} leave{depth};
        switch(c.kind){
        case K::Element:{
            Out inner;for(const auto& k:c.kids)emit(k,ctx,inner);
            const auto tag=qname(c.name);
            out.content+="<"+tag+inner.attributes;
            out.content+=inner.content.empty()?std::string("/>"):">"+inner.content+"</"+tag+">";
            return;
        }
        case K::Attribute:{
            if(!present(c.kids.front(),ctx))return;
            const auto text=text_of(c.kids.front(),ctx);if(!text)return;
            out.attributes+=" "+(c.a?qname(c.name):c.name.local)+"=\""+escape(*text,true)+"\"";
            return;
        }
        case K::Choice:for(const auto& k:c.kids)if(present(k,ctx)){emit(k,ctx,out);return;}return;
        case K::Sequence:case K::All:for(const auto& k:c.kids)emit(k,ctx,out);return;
        case K::Repeat:{
            const auto& k=c.kids.front();
            if(k.kind==K::List && k.kids.front().kind==K::Format){if(const auto t=text_of(c,ctx))out.content+=escape(*t);return;}
            if(c.min>0 || present(k,ctx))emit(k,ctx,out);
            return;
        }
        case K::Format:if(const auto t=format_text(c,ctx))out.content+=escape(*t);return;
        case K::Struct:if(const auto p=o.ptr(ctx+c.b))emit(c.kids.front(),p,out);return;
        case K::List:{
            std::size_t guard=0;
            for(auto node=o.ptr(ctx+c.b);node;node=o.ptr(node)){if(++guard>element_limit*4)fail(e_invalidarg);emit(c.kids.front(),node,out);}
            return;
        }
        case K::Dom:out.content+=any_xml(o,o.ptr(ctx+c.b));return;
        case K::Type:emit(*type_clause(o,s,c.a),ctx+c.b,out);return;
        case K::Lookup:{
            const auto uri=o.text(o.ptr(ctx+c.a));if(!uri)return;
            if(const auto t=uri_clause(o,s,to8(*uri)))emit(*t,ctx+c.b,out);
            return;
        }
        default:return;   // AnyElement（沒有名稱）、略過的萬用字元、Dynamic、Nothing
        }
    }
    // 本體 → XML。
    std::string body(const Clause& table,std::uint64_t value){
        Out out;
        if(pointer_root(table)){Scratch slot(o,8);o.put(slot.at,value);emit(table,slot.at,out);}
        else emit(table,value,out);
        return out.content;
    }
};
