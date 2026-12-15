// webservices.dll 第二批（WS2）：型別序列化（WsReadType／WsWriteType／WsReadElement／WsWriteElement／WsReadAttribute／
// WsWriteAttribute／WsGetFaultErrorDetail）。由 windows_webservices.cpp 在第二個匿名命名空間的結尾引入。
//
// 設計決策（官方文件沒有規定的部分）：
// - 描述結構直接讀客體記憶體；位移依 x86／x64 實測（WS_FIELD_DESCRIPTION 88／48、WS_STRUCT_DESCRIPTION 64／40 等）。
//   mingw 標頭沒有的 WS_CUSTOM_TYPE_DESCRIPTION、WS_ANY_ATTRIBUTES、WS_VOID_DESCRIPTION、WS_DURATION_DESCRIPTION、
//   WS_ENDPOINT_ADDRESS_DESCRIPTION 依官方 SDK 文件的成員順序。
// - 讀寫流程是 service_callback::Task 協程；只有 WS_CUSTOM_TYPE 的回呼、WS_IS_DEFAULT_VALUE_CALLBACK 與
//   WS_DURATION_DESCRIPTION 的比較回呼會真的暫停。描述中沒有這些回呼時由同步路徑直接跑完（run_now）。
//   每次 co_await 之後重新查找讀取器／寫入器（回呼可能在同一個物件上呼叫其他 API）。
// - 範圍檢查（各型別描述的 min／max、固定值、長度）不符時讀寫都回 WS_E_INVALID_FORMAT。
// - 結構：讀取時未處理的屬性（xmlns、xsi:type、xsi:nil 除外）與欄位之後剩下的內容，沒有對應的 IGNORE 旗標時為 WS_E_INVALID_FORMAT。
//   xsi:type 依宣告型別與 subTypes（遞迴）的 typeLocalName／typeNs 選擇；值存在 inline（非指標）時衍生型別必須放得下。
//   寫入時 TYPE_ATTRIBUTE 欄位指向的描述與宣告型別不同（必須是其 parentType 鏈上的衍生型別）才寫出 xsi:type。
// - OPTIONAL 欄位：讀取時不存在就填預設值（沒有預設值為 0）；寫入時值等於預設值（沒有預設值為全 0；指標欄位為 NULL；
//   自訂型別有 isDefaultValueCallback 時由回呼判斷）就省略。
// - 重複元素：有外層名稱時外層元素不存在只在 OPTIONAL 時視為 0 個；個數為 0 時 OPTIONAL 省略外層元素，否則寫出空的外層元素。
// - WS_DURATION_DESCRIPTION 沒有比較回呼時，以（總月數，總 100 奈秒）依序比較（XML Schema 的 duration 只有部分順序，此為自訂規則）。
// - WS_ENDPOINT_ADDRESS：Address 為空字串對應定址版本的 anonymous URI；ReferenceParameters／ReferenceProperties 元素
//   放在 headers 緩衝區，其他元素放在 extensions；Identity 元素讀取時略過（identity 為 NULL），寫入非 NULL 的 identity 回
//   WS_E_NOT_SUPPORTED。
// - WS_FAULT：SOAP 1.2 寫 Code（Value／Subcode 鏈）、Reason、Node、Role、Detail；SOAP 1.1 只寫第一個代碼（命名空間為空或
//   SOAP 命名空間時 Sender→Client、Receiver→Server）、第一個原因、faultactor、detail；讀取時保留文件中的實際代碼。
//   detail 緩衝區的根元素名稱在寫入時換成 Detail／detail，讀取時緩衝區保存整個 Detail 元素。
//   SOAP 1.2 的代碼命名空間為空時使用信封命名空間。
// - 二進位寫入器：型別序列化寫出的字串不經 WS_DYNAMIC_STRING_CALLBACK 查詢（只使用靜態字典與已建立的工作階段字串，其餘寫成字串本身）。

namespace wst {
constexpr std::uint32_t t_bool=0,t_int8=1,t_int16=2,t_int32=3,t_int64=4,t_uint8=5,t_uint16=6,t_uint32=7,t_uint64=8,t_float=9,t_double=10,
    t_decimal=11,t_datetime=12,t_timespan=13,t_guid=14,t_unique_id=15,t_string=16,t_wsz=17,t_bytes=18,t_xml_string=19,t_xml_qname=20,
    t_xml_buffer=21,t_char_array=22,t_utf8_array=23,t_byte_array=24,t_description=25,t_struct=26,t_custom=27,t_endpoint=28,t_fault=29,
    t_void=30,t_enum=31,t_duration=32,t_union=33,t_any_attributes=34;
constexpr std::uint32_t m_element=1,m_attribute=2,m_content=3,m_any_element=4;
constexpr std::uint32_t f_type_attribute=0,f_attribute=1,f_element=2,f_repeating=3,f_text=4,f_none=5,f_xml_attribute=6,f_choice=7,
    f_repeating_choice=8,f_any_element=9,f_repeating_any=10,f_any_content=11,f_any_attributes=12;
constexpr std::uint32_t o_pointer=1,o_optional=2,o_nillable=4,o_nillable_item=8,o_other_namespace=0x10;
constexpr std::uint32_t s_abstract=1,s_ignore_trailing=2,s_ignore_attributes=4;
constexpr std::uint32_t r_value=1,r_pointer=2,r_optional=3,r_nillable_pointer=4,r_nillable_value=5;
constexpr std::uint32_t w_value=1,w_pointer=2,w_nillable_value=3,w_nillable_pointer=4;
constexpr std::string_view xsi="http://www.w3.org/2001/XMLSchema-instance";
constexpr std::string_view soap11="http://schemas.xmlsoap.org/soap/envelope/",soap12="http://www.w3.org/2003/05/soap-envelope";
constexpr std::string_view wsa09="http://schemas.xmlsoap.org/ws/2004/08/addressing",wsa10="http://www.w3.org/2005/08/addressing";
constexpr std::string_view identity_ns="http://schemas.xmlsoap.org/ws/2006/02/addressingidentity";
}

// WS_FIELD_DESCRIPTION
struct FieldDesc {
    std::uint32_t mapping{},type{},offset{},options{},count_offset{};
    std::optional<wsx::Name> local,ns,item_local,item_ns;
    std::uint64_t description{},default_value{},range{};
};
FieldDesc field_desc(const Guest& g,std::uint64_t at){
    if(!at)wsx::fail(e_invalid_argument);
    const auto o=[&](unsigned x64,unsigned x86){return at+(g.x86?x86:x64);};
    FieldDesc f;
    f.mapping=g.u32(at);f.local=g.name(g.ptr(o(8,4)));f.ns=g.name(g.ptr(o(16,8)));f.type=g.u32(o(24,12));f.description=g.ptr(o(32,16));
    f.offset=g.u32(o(40,20));f.options=g.u32(o(44,24));f.default_value=g.ptr(o(48,28));f.count_offset=g.u32(o(56,32));
    f.item_local=g.name(g.ptr(o(64,36)));f.item_ns=g.name(g.ptr(o(72,40)));f.range=g.ptr(o(80,44));
    if(f.mapping>wst::f_any_attributes || f.type>wst::t_any_attributes)wsx::fail(e_invalid_argument);
    return f;
}
// WS_STRUCT_DESCRIPTION
struct StructDesc {
    std::uint64_t at{},fields{},parent{},subtypes{};std::uint32_t size{},alignment{},count{},subtype_count{},options{};
    std::optional<wsx::Name> type_local,type_ns;
};
StructDesc struct_desc(const Guest& g,std::uint64_t at){
    if(!at)wsx::fail(e_invalid_argument);
    const auto o=[&](unsigned x64,unsigned x86){return at+(g.x86?x86:x64);};
    StructDesc s;s.at=at;s.size=g.u32(at);s.alignment=g.u32(at+4);s.fields=g.ptr(at+8);s.count=g.u32(o(16,12));
    s.type_local=g.name(g.ptr(o(24,16)));s.type_ns=g.name(g.ptr(o(32,20)));s.parent=g.ptr(o(40,24));
    s.subtypes=g.ptr(o(48,28));s.subtype_count=g.u32(o(56,32));s.options=g.u32(o(60,36));
    if(s.count>4096 || (s.count && !s.fields) || s.subtype_count>4096 || (s.subtype_count && !s.subtypes))wsx::fail(e_invalid_argument);
    return s;
}
FieldDesc struct_field(const Guest& g,const StructDesc& s,std::uint32_t i){return field_desc(g,g.ptr(s.fields+std::uint64_t{i}*g.unit()));}
// WS_UNION_DESCRIPTION／WS_UNION_FIELD_DESCRIPTION
struct UnionDesc {std::uint32_t size{},count{},enum_offset{};std::int32_t none{};std::uint64_t fields{};};
UnionDesc union_desc(const Guest& g,std::uint64_t at){
    if(!at)wsx::fail(e_invalid_argument);
    UnionDesc u;u.size=g.u32(at);u.fields=g.ptr(at+8);u.count=g.u32(at+(g.x86?12:16));u.enum_offset=g.u32(at+(g.x86?16:20));
    u.none=static_cast<std::int32_t>(g.u32(at+(g.x86?20:24)));
    if(u.count>4096 || (u.count && !u.fields))wsx::fail(e_invalid_argument);
    return u;
}
std::pair<std::int32_t,FieldDesc> union_field(const Guest& g,const UnionDesc& u,std::uint32_t i){
    const auto at=g.ptr(u.fields+std::uint64_t{i}*g.unit());if(!at)wsx::fail(e_invalid_argument);
    auto f=field_desc(g,at+g.unit());
    if(f.mapping!=wst::f_element && f.mapping!=wst::f_any_element)wsx::fail(e_invalid_argument); // 聯集欄位只能用 ELEMENT／ANY_ELEMENT 對應
    return {static_cast<std::int32_t>(g.u32(at)),std::move(f)};
}

// 型別的 C 表示大小；指標型別（WSZ、XML_BUFFER、DESCRIPTION）本身就是指標。
std::uint32_t type_size(const Guest& g,std::uint32_t type,std::uint64_t desc){
    const auto u=g.unit();
    switch(type){
    case wst::t_bool:case wst::t_int32:case wst::t_uint32:case wst::t_float:case wst::t_enum:return 4;
    case wst::t_int8:case wst::t_uint8:return 1;
    case wst::t_int16:case wst::t_uint16:return 2;
    case wst::t_int64:case wst::t_uint64:case wst::t_double:case wst::t_timespan:return 8;
    case wst::t_decimal:case wst::t_datetime:case wst::t_guid:return 16;
    case wst::t_unique_id:return 2*u+16;
    case wst::t_string:case wst::t_bytes:case wst::t_any_attributes:return 2*u;
    case wst::t_wsz:case wst::t_xml_buffer:case wst::t_description:return u;
    case wst::t_xml_string:return 4*u;
    case wst::t_xml_qname:case wst::t_fault:return 8*u;
    case wst::t_struct:case wst::t_custom:case wst::t_union:if(!desc)wsx::fail(e_invalid_argument);return g.u32(desc);
    case wst::t_endpoint:return 5*u;
    case wst::t_void:return desc?g.u32(desc):0;
    case wst::t_duration:return 36;
    default:wsx::fail(e_invalid_argument); // CHAR／UTF8／BYTE_ARRAY 只能用於欄位
    }
}
bool pointer_type(std::uint32_t type){return type==wst::t_wsz || type==wst::t_xml_buffer || type==wst::t_description;}
bool text_type(std::uint32_t type){return type<=wst::t_xml_qname || type==wst::t_enum || type==wst::t_duration;}
// WS_TYPE → WS_VALUE_TYPE（WsReadValue／WsWriteValue 的文法）
std::optional<std::uint32_t> value_type(std::uint32_t type){
    if(type<=wst::t_guid)return type;
    if(type==wst::t_duration)return 15;
    return std::nullopt;
}

// 描述中是否有需要呼叫客體的回呼（決定同步或協程路徑）。
bool needs_callback(const Guest& g,std::uint32_t type,std::uint64_t desc,std::set<std::uint64_t>& seen,int depth=0){
    if(depth>256)return true; // 太深：保守地走協程路徑（協程路徑沒有回呼時也會直接完成）
    if(!desc)return type==wst::t_custom;
    if(type==wst::t_custom)return true;
    if(type==wst::t_duration)return g.ptr(desc+72)!=0;
    if(!seen.insert(desc).second)return false;
    if(type==wst::t_struct){
        const auto s=struct_desc(g,desc);
        for(std::uint32_t i=0;i<s.count;++i){
            const auto f=struct_field(g,s,i);
            if(f.mapping==wst::f_type_attribute)return true; // 寫入時實際型別來自值（可不在 subTypes 中）：保守地走協程路徑
            if(needs_callback(g,f.type,f.description,seen,depth+1))return true;
        }
        for(std::uint32_t i=0;i<s.subtype_count;++i)if(needs_callback(g,wst::t_struct,g.ptr(s.subtypes+std::uint64_t{i}*g.unit()),seen,depth+1))return true;
    }else if(type==wst::t_union){
        const auto u=union_desc(g,desc);
        for(std::uint32_t i=0;i<u.count;++i){const auto f=union_field(g,u,i).second;if(needs_callback(g,f.type,f.description,seen,depth+1))return true;}
    }
    return false;
}

// 讀寫共用的配置與緩衝區操作（webservices_operation 的 lambda 也轉呼叫這裡）。
struct Ops {
    State& st;GuestMemory& memory;Guest g;
    std::function<std::uint64_t(std::uint64_t)> allocate; // 客體行程 heap（失敗為 0）
    std::function<std::int64_t()> bias;                   // UTC−本地（100 奈秒）
    std::function<bool(std::span<std::uint8_t>)> random; // 密碼學亂數（MessageID 等）
    std::function<std::uint64_t(std::string_view,std::string_view)> resolve; // 內建 DLL 匯出的客體位址（通道呼叫 winhttp／ws2_32）
    std::uint64_t mask() const{return g.x86?0xffffffffULL:~0ULL;}
    State::Heap& heap_of(std::uint64_t handle) const{
        const auto found=st.heaps.find(handle&mask());if(found==st.heaps.end())wsx::fail(e_invalid_argument);return found->second;}
    std::uint64_t reserve(State::Heap& heap,std::uint64_t size) const{
        if(size>heap.maximum || heap.used>heap.maximum-size)wsx::fail(e_quota_exceeded);
        const auto block=allocate(std::max<std::uint64_t>(size,1));if(!block)wsx::fail(e_out_of_memory);
        heap.blocks.push_back(block);heap.used+=size;return block;}
    void heap_string(State::Heap& heap,std::uint64_t out,std::string_view bytes) const{ // WS_XML_STRING，位元組配置在堆積
        const auto u=g.unit();const auto block=reserve(heap,bytes.size());g.write(block,bytes);
        memory.store(GuestAddress{out},32,bytes.size());memory.store(GuestAddress{out+u},g.bits(),block);
        memory.store(GuestAddress{out+2*u},g.bits(),0);memory.store(GuestAddress{out+3*u},32,0);}
    // Image 放到 alloc 配置的一塊記憶體並修正指標。
    std::uint64_t place_with(Image& image,const std::function<std::uint64_t(std::uint64_t)>& alloc) const{
        const auto block=alloc(image.bytes.size());if(!block)wsx::fail(e_out_of_memory);
        for(const auto& [at,target]:image.fixups)image.put(at,block+target,g.unit());
        memory.write(GuestAddress{block},image.bytes);return block;}
    std::uint64_t place(Image& image) const{return place_with(image,allocate);}
    std::pair<std::uint64_t,wsx::Buffer*> new_buffer(State::Heap& heap,std::uint64_t heap_handle) const{
        const auto handle=reserve(heap,16);
        auto& entry=st.buffers[handle];entry.heap=heap_handle;
        entry.data=std::make_unique<wsx::Buffer>(&st.node_counter,g.x86?0xFFFFFFFFULL:~0ULL);
        heap.buffers.push_back(handle);
        return {handle,entry.data.get()};}
    // 不屬於任何堆積的緩衝區（錯誤物件的錯誤屬性）；handle 由呼叫端記錄並釋放。
    std::pair<std::uint64_t,wsx::Buffer*> owned_buffer() const{
        const auto handle=allocate(16);if(!handle)wsx::fail(e_out_of_memory);
        auto& entry=st.buffers[handle];entry.heap=0;
        entry.data=std::make_unique<wsx::Buffer>(&st.node_counter,g.x86?0xFFFFFFFFULL:~0ULL);
        return {handle,entry.data.get()};}
    std::vector<wsx::Node> buffer_nodes(std::uint64_t handle) const{
        auto* b=buffer_of(st,handle&mask());if(!b)wsx::fail(e_invalid_argument);
        std::vector<wsx::Node> nodes;for(auto it=std::next(b->bof());it!=b->eof();++it)nodes.push_back(it->node);
        return nodes;}
};

// WS_FAULT 與客體結構的轉換。
FaultData load_fault(const Ops& ops,std::uint64_t at){
    const auto& g=ops.g;const auto u=g.unit();
    if(!at)wsx::fail(e_invalid_argument);
    FaultData f;
    for(auto code=g.ptr(at);code;code=g.ptr(code+8*u)){
        if(f.codes.size()>=32)wsx::fail(e_invalid_argument);
        f.codes.push_back({g.required(code),g.name(code+4*u).value_or(wsx::Name{})});
    }
    const auto reasons=g.ptr(at+u);const auto count=g.u32(at+2*u);
    if(count>256 || (count && !reasons))wsx::fail(e_invalid_argument);
    for(std::uint32_t i=0;i<count;++i){const auto r=reasons+std::uint64_t{i}*4*u;f.reasons.emplace_back(g.wide(r),g.wide(r+2*u));}
    f.actor=g.wide(at+3*u);f.node=g.wide(at+5*u);
    if(const auto detail=g.ptr(at+7*u))f.detail=ops.buffer_nodes(detail);
    return f;
}
void image_wide(Image& image,std::size_t at,const std::u16string& s){
    image.put(at,s.size(),4);if(s.empty())return; // 空字串：chars 為 NULL
    const auto chars=image.reserve(s.size()*2,2); // WCHAR 對齊
    for(std::size_t i=0;i<s.size();++i)image.put(chars+2*i,s[i],2);
    image.link(at+image.unit,chars);
}
// detail_handle：已建立的 detail 緩衝區（沒有 detail 時為 0）。
std::uint64_t store_fault(const Ops& ops,const FaultData& f,std::uint64_t detail_handle,const std::function<std::uint64_t(std::uint64_t)>& alloc){
    const auto u=ops.g.unit();
    Image image{u,{},{}};
    const auto root=image.reserve(8*u,u);
    std::size_t previous=root,slot=0;
    for(const auto& code:f.codes){
        const auto c=image.reserve(9*u,u);image.string_at(c,code.local);image.string_at(c+4*u,code.ns);
        image.link(previous+slot,c);previous=c;slot=8*u;
    }
    if(!f.reasons.empty()){
        const auto list=image.reserve(f.reasons.size()*4*u,u);image.link(root+u,list);
        for(std::size_t i=0;i<f.reasons.size();++i){image_wide(image,list+i*4*u,f.reasons[i].first);image_wide(image,list+i*4*u+2*u,f.reasons[i].second);}
    }
    image.put(root+2*u,f.reasons.size(),4);image_wide(image,root+3*u,f.actor);image_wide(image,root+5*u,f.node);
    image.put(root+7*u,detail_handle,u);
    return ops.place_with(image,alloc);
}

// 讀取器內容（文字片段）。
struct Content {std::vector<wsx::Text> pieces;};
std::string content_string(const Content& c,std::int64_t bias){std::string s;for(const auto& t:c.pieces)s+=wsx::text_string(t,bias);return s;}
std::string content_bytes(const Content& c,std::int64_t bias){
    if(std::all_of(c.pieces.begin(),c.pieces.end(),[](const wsx::Text& t){return t.type==wsx::TextType::base64;})){
        std::string s;for(const auto& t:c.pieces)s+=t.bytes;return s;
    }
    auto decoded=wsx::base64_decode(content_string(c,bias));if(!decoded)wsx::fail(e_invalid_format);
    return std::move(*decoded);
}

// DECIMAL｛wReserved, scale, sign, Hi32, Lo64｝的比較。
int compare_decimal(const std::array<std::uint8_t,16>& a,const std::array<std::uint8_t,16>& b){
    struct Parts {bool negative;unsigned scale;std::array<std::uint32_t,7> words{};};
    const auto parts=[](const std::array<std::uint8_t,16>& d){
        Parts p{(d[3]&0x80)!=0,d[2],{}};
        const auto word=[&](unsigned at){return static_cast<std::uint32_t>(d[at])|static_cast<std::uint32_t>(d[at+1])<<8|
                                                static_cast<std::uint32_t>(d[at+2])<<16|static_cast<std::uint32_t>(d[at+3])<<24;};
        p.words[0]=word(8);p.words[1]=word(12);p.words[2]=word(4);
        if(p.scale>28)wsx::fail(e_invalid_format);
        return p;};
    auto x=parts(a),y=parts(b);
    const auto zero=[](const Parts& p){return std::all_of(p.words.begin(),p.words.end(),[](std::uint32_t w){return w==0;});};
    const bool zx=zero(x),zy=zero(y);
    if(zx && zy)return 0;
    const auto sign=[&](const Parts& p,bool z){return z?0:p.negative?-1:1;};
    if(sign(x,zx)!=sign(y,zy))return sign(x,zx)<sign(y,zy)?-1:1;
    const auto times10=[](Parts& p){std::uint64_t carry=0;for(auto& w:p.words){const auto v=std::uint64_t{w}*10+carry;w=static_cast<std::uint32_t>(v);carry=v>>32;}};
    while(x.scale<y.scale){times10(x);++x.scale;}
    while(y.scale<x.scale){times10(y);++y.scale;}
    int magnitude=0;
    for(std::size_t i=x.words.size();i-- && !magnitude;)if(x.words[i]!=y.words[i])magnitude=x.words[i]<y.words[i]?-1:1;
    return x.negative?-magnitude:magnitude;
}
// WS_DURATION 的預設比較（自訂規則，見檔頭）。
int compare_duration(const Guest& g,std::uint64_t a,std::uint64_t b){
    // （總月數，總秒數，秒以下的 100 奈秒）：各欄位最多 32 位元，總秒數不超過 2^49，不會溢位。
    const auto key=[&](std::uint64_t at){
        const bool negative=g.u32(at)!=0;
        const auto months=static_cast<std::int64_t>(g.u32(at+4))*12+g.u32(at+8);
        const auto fraction=static_cast<std::int64_t>(g.u32(at+28))*10000+g.u32(at+32);
        const auto seconds=((static_cast<std::int64_t>(g.u32(at+12))*24+g.u32(at+16))*60+g.u32(at+20))*60+g.u32(at+24)+fraction/10000000;
        const auto rest=fraction%10000000;
        return negative?std::array<std::int64_t,3>{-months,-seconds,-rest}:std::array<std::int64_t,3>{months,seconds,rest};};
    const auto x=key(a),y=key(b);
    return x<y?-1:x>y?1:0;
}

using service_callback::Task;
template<class T> T run_now(Task<T> task){
    task.address().resume();
    if(!task.done())throw HostCallFault("webservices 型別序列化在同步路徑需要客體回呼");
    return task.take();
}

// 型別序列化。reader／writer 是客體控制代碼；heap 為 0 時需要配置的值回 E_INVALIDARG。
struct TypeCodec {
    Ops& ops;std::uint64_t error{},reader{},writer{},heap{};int nesting{};
    explicit TypeCodec(Ops& o):ops(o){}
    std::vector<std::uint64_t> scratch; // 呼叫客體回呼用的暫存區塊，由呼叫端釋放
    std::optional<wsx::Text> attribute_value; // WsReadAttribute：要讀的屬性值（讀取器停在元素上，不移動）
    bool started{};                            // 參數檢查已通過、開始讀寫：之後的任何失敗都讓讀取器／寫入器進入錯誤狀態
    const wsx::Scope* qname_scope{};           // 屬性值的 QName（含 xsi:type）以所屬元素的命名空間範圍解析（讀取器已在內容中）
    struct ScopeGuard {const wsx::Scope*& slot;const wsx::Scope* saved;~ScopeGuard(){slot=saved;}};
    // 自訂型別的屬性值：讀取器暫時切到屬性模式（如同 WsReadStartAttribute），結束時不論成敗都還原。
    // 讀取器暫時進入屬性模式（自訂型別回呼以 WsReadChars 等讀屬性內容）。元素先前取得的節點區塊與暫存字串保留（客體可能仍持有指標），
    // 結束時只退休屬性模式期間產生的區塊再還原；QName 以 scope（所屬元素的範圍）解析。
    struct AttributeMode {
        TypeCodec& c;std::uint64_t saved_block{};std::vector<std::uint64_t> saved_temporary;Reader::Content saved_content;
        AttributeMode(TypeCodec& codec,std::uint32_t index,const wsx::Text& text,const wsx::Scope& scope):c(codec){
            auto& r=c.rd();
            wsx::Node value=wsx::Node::of(wsx::node_text);value.text=text;
            if(value.text.type==wsx::TextType::utf8 && value.text.utf8.bytes.empty())value=wsx::Node::of(wsx::node_eof);
            saved_block=std::exchange(r.node_block,0);saved_temporary=std::exchange(r.temporary,{});saved_content=std::exchange(r.content,{});
            r.attribute=index;r.attribute_node=std::move(value);r.attribute_scope=scope;
        }
        AttributeMode(const AttributeMode&)=delete;AttributeMode& operator=(const AttributeMode&)=delete;
        ~AttributeMode(){
            auto& st=c.ops.st;
            if(const auto r=st.readers.find(c.reader);r!=st.readers.end()){
                auto& rr=r->second;moved(st,rr);rr.attribute.reset();rr.attribute_scope.reset();
                rr.node_block=saved_block;rr.temporary=std::move(saved_temporary);rr.content=std::move(saved_content);
            }else{
                retire(st,saved_block);for(const auto t:saved_temporary)st.garbage.push_back(t);
            }
        }
    };

    const Guest& g() const{return ops.g;}
    unsigned unit() const{return ops.g.unit();}
    std::int64_t bias() const{return ops.bias();}
    Reader& rd(){
        const auto found=ops.st.readers.find(reader);if(found==ops.st.readers.end())wsx::fail(e_invalid_operation);
        auto& r=found->second;if(r.dictionaries)r.dictionaries->memory=&ops.memory;
        if(r.faulted)wsx::fail(object_faulted);
        return r;
    }
    Writer& wr(){
        const auto found=ops.st.writers.find(writer);if(found==ops.st.writers.end())wsx::fail(e_invalid_operation);
        auto& w=found->second;if(w.faulted)wsx::fail(object_faulted);
        prepare(ops.st,w);
        for(const auto t:w.temporary)ops.st.garbage.push_back(t);
        w.temporary.clear();
        return w;
    }
    State::Heap& hp(){return ops.heap_of(heap);}
    std::uint64_t alloc(std::uint64_t size){return ops.reserve(hp(),size);}
    std::uint64_t scratch_block(std::uint64_t size){const auto b=ops.allocate(size);if(!b)wsx::fail(e_out_of_memory);scratch.push_back(b);return b;}
    void enter(){if(++nesting>64){--nesting;wsx::fail(e_quota_exceeded);}}
    struct Leave {int& level;~Leave(){--level;}};
    void zero(std::uint64_t at,std::uint64_t size){if(size)ops.memory.fill(GuestAddress{at},0,size);}
    void copy(std::uint64_t to,std::uint64_t from,std::uint64_t size){if(size)g().write(to,g().bytes(from,size));}
    void store_ptr(std::uint64_t at,std::uint64_t value){ops.memory.store(GuestAddress{at},g().bits(),value);}
    static wsx::Name name_or_empty(const std::optional<wsx::Name>& n){return n.value_or(wsx::Name{});}
    static bool same(const wsx::Name& a,const std::optional<wsx::Name>& b){return a.bytes==(b?b->bytes:std::string());}

    // ======== 範圍檢查（值已在客體記憶體） ========
    Task<int> check_range(std::uint32_t type,std::uint64_t desc,std::uint64_t at){
        const auto& G=g();const auto bad=[]{wsx::fail(e_invalid_format);};
        if(!desc)co_return 0;
        const auto sload=[&](std::uint64_t a,unsigned bits){const auto v=G.memory.load(GuestAddress{a},static_cast<std::uint8_t>(bits));
            const auto shift=64-bits;return static_cast<std::int64_t>(v<<shift)>>shift;};
        const auto uload=[&](std::uint64_t a,unsigned bits){return G.memory.load(GuestAddress{a},static_cast<std::uint8_t>(bits));};
        switch(type){
        case wst::t_bool:if((G.u32(at)!=0)!=(G.u32(desc)!=0))bad();break;
        case wst::t_int8:case wst::t_int16:case wst::t_int32:case wst::t_int64:{
            const unsigned bits=type==wst::t_int8?8:type==wst::t_int16?16:type==wst::t_int32?32:64;const auto step=bits/8;
            const auto v=sload(at,bits);if(v<sload(desc,bits) || v>sload(desc+step,bits))bad();break;
        }
        case wst::t_uint8:case wst::t_uint16:case wst::t_uint32:case wst::t_uint64:{
            const unsigned bits=type==wst::t_uint8?8:type==wst::t_uint16?16:type==wst::t_uint32?32:64;const auto step=bits/8;
            const auto v=uload(at,bits);if(v<uload(desc,bits) || v>uload(desc+step,bits))bad();break;
        }
        case wst::t_float:{
            const auto f=[&](std::uint64_t a){const auto v=G.u32(a);float x;std::memcpy(&x,&v,4);return x;};
            const auto v=f(at);if(!(v>=f(desc) && v<=f(desc+4)))bad();break;
        }
        case wst::t_double:{
            const auto f=[&](std::uint64_t a){const auto v=G.u64(a);double x;std::memcpy(&x,&v,8);return x;};
            const auto v=f(at);if(!(v>=f(desc) && v<=f(desc+8)))bad();break;
        }
        case wst::t_decimal:{
            const auto d=[&](std::uint64_t a){std::array<std::uint8_t,16> x{};const auto b=G.bytes(a,16);std::memcpy(x.data(),b.data(),16);return x;};
            const auto v=d(at);if(compare_decimal(v,d(desc))<0 || compare_decimal(v,d(desc+16))>0)bad();break;
        }
        case wst::t_datetime:{const auto v=G.u64(at);if(v<G.u64(desc) || v>G.u64(desc+16))bad();break;}
        case wst::t_timespan:{const auto v=sload(at,64);if(v<sload(desc,64) || v>sload(desc+8,64))bad();break;}
        case wst::t_guid:if(G.bytes(at,16)!=G.bytes(desc,16))bad();break;
        case wst::t_unique_id:{const auto n=G.u32(at)?G.u32(at):45U;if(n<G.u32(desc) || n>G.u32(desc+4))bad();break;}
        case wst::t_string:case wst::t_bytes:case wst::t_xml_string:{const auto n=G.u32(at);if(n<G.u32(desc) || n>G.u32(desc+4))bad();break;}
        case wst::t_wsz:{
            const auto p=G.ptr(at);std::uint32_t n=0;
            if(p)while(G.memory.load(GuestAddress{p+2ULL*n},16)){if(++n>(1U<<24))bad();}
            if(n<G.u32(desc) || n>G.u32(desc+4))bad();break;
        }
        case wst::t_xml_qname:{
            const auto l=G.u32(at),n=G.u32(at+4*unit());
            if(l<G.u32(desc) || l>G.u32(desc+4) || n<G.u32(desc+8) || n>G.u32(desc+12))bad();break;
        }
        case wst::t_duration:{
            const auto comparer=G.ptr(desc+72);
            for(int side=0;side<2;++side){
                const auto bound=desc+(side?36:0);
                int result=0;
                if(comparer){
                    const auto out=scratch_block(4);G.memory.store(GuestAddress{out},32,0);
                    const auto hr=co_await service_callback::call(comparer,{at,bound,out,error});
                    if(static_cast<std::int32_t>(hr)<0)wsx::fail(hr);
                    result=static_cast<std::int32_t>(G.u32(out));
                }else result=compare_duration(G,at,bound);
                if(side?result>0:result<0)bad();
            }
            break;
        }
        default:break;
        }
        co_return 0;
    }
    // CHAR_ARRAY／UTF8_ARRAY／BYTE_ARRAY 與字串描述共用｛min, max｝。
    static void check_count(const Guest& G,std::uint64_t desc,std::uint64_t n){if(desc && (n<G.u32(desc) || n>G.u32(desc+4)))wsx::fail(e_invalid_format);}

    // ======== 文字 ↔ 值 ========
    std::u16string wsz(std::uint64_t p) const{
        std::u16string s;if(!p)return s;
        for(std::uint64_t i=0;;++i){const auto c=static_cast<char16_t>(g().memory.load(GuestAddress{p+2*i},16));if(!c)break;s.push_back(c);if(s.size()>(1U<<24))wsx::fail(e_invalid_argument);}
        return s;
    }
    static std::string utf16_bytes(const std::u16string& s){std::string b;for(const auto c:s){b.push_back(static_cast<char>(c&0xFF));b.push_back(static_cast<char>(c>>8));}return b;}
    static std::string to_utf8(const std::u16string& s){return wsx::utf16le_to_utf8(utf16_bytes(s));}
    static std::u16string to_wide(std::string_view utf8){
        const auto b=wsx::utf8_to_utf16le(utf8);std::u16string s(b.size()/2,u'\0');
        for(std::size_t i=0;i<s.size();++i)s[i]=static_cast<char16_t>(static_cast<std::uint8_t>(b[2*i])|static_cast<std::uint8_t>(b[2*i+1])<<8);
        return s;
    }
    // 值 → 文字（寫入）；QName 另以 qualified_name 寫出。
    wsx::Text text_of(std::uint32_t type,std::uint64_t desc,std::uint64_t at){
        const auto& G=g();
        if(const auto vt=value_type(type))return value_text(G,*vt,at);
        switch(type){
        case wst::t_unique_id:{
            if(G.u32(at))return wsx::Text::from_utf8(wsx::utf16le_to_utf8(utf16_bytes(G.wide(at))));
            wsx::Text t;t.type=wsx::TextType::unique_id;const auto b=G.bytes(at+2*unit(),16);std::memcpy(t.raw.data(),b.data(),16);return t;
        }
        case wst::t_string:return wsx::Text::from_utf8(wsx::utf16le_to_utf8(utf16_bytes(G.wide(at))));
        case wst::t_wsz:{const auto p=G.ptr(at);if(!p)wsx::fail(e_invalid_argument);return wsx::Text::from_utf8(wsx::utf16le_to_utf8(utf16_bytes(wsz(p))));}
        case wst::t_bytes:return wsx::Text::from_bytes(G.bytes(G.ptr(at+unit()),G.u32(at)));
        case wst::t_xml_string:{wsx::Text t;t.type=wsx::TextType::utf8;t.utf8=G.required(at);if(!wsx::valid_utf8(t.utf8.bytes))wsx::fail(e_invalid_format);return t;}
        case wst::t_enum:{
            if(!desc)wsx::fail(e_invalid_argument);
            const auto values=G.ptr(desc);const auto count=G.u32(desc+unit());const auto v=static_cast<std::int32_t>(G.u32(at));
            for(std::uint32_t i=0;i<count;++i){
                const auto e=values+std::uint64_t{i}*2*unit();
                if(static_cast<std::int32_t>(G.u32(e))==v){wsx::Text t;t.type=wsx::TextType::utf8;t.utf8=G.required(G.ptr(e+unit()));return t;}
            }
            wsx::fail(e_invalid_format);
        }
        default:wsx::fail(e_invalid_argument);
        }
    }
    // 文字 → 值（讀取）。
    std::pair<wsx::Name,wsx::Name> resolve_qname(const Content& c){
        if(c.pieces.size()==1 && c.pieces[0].type==wsx::TextType::qname)return {c.pieces[0].local,c.pieces[0].ns};
        const auto text=std::string(wsx::trim(content_string(c,bias())));
        const auto colon=text.find(':');
        const std::string prefix=colon==std::string::npos?std::string():text.substr(0,colon);
        const std::string local=colon==std::string::npos?text:text.substr(colon+1);
        if(!wsx::ncname(local) || (colon!=std::string::npos && !wsx::ncname(prefix)))wsx::fail(e_invalid_format);
        const auto here_scope=qname_scope?wsx::Scope{}:reader_scope(ops.st,rd());
        const auto* bound=(qname_scope?*qname_scope:here_scope).lookup(prefix);
        if(!bound){if(!prefix.empty())wsx::fail(e_invalid_format);return {wsx::Name(local),wsx::Name{}};}
        return {wsx::Name(local),*bound};
    }
    void store_wide(std::uint64_t at,const std::string& utf8){ // WS_STRING｛length, chars｝
        const auto units=wsx::utf8_to_utf16le(utf8);const auto block=alloc(units.size());g().write(block,units);
        ops.memory.store(GuestAddress{at},32,units.size()/2);store_ptr(at+unit(),block);
    }
    Task<int> store_text(std::uint32_t type,std::uint64_t desc,std::uint64_t at,Content c){
        const auto& G=g();
        if(const auto vt=value_type(type)){store_value(G,*vt,at,content_string(c,bias()));}
        else switch(type){
        case wst::t_unique_id:{
            zero(at,type_size(G,type,desc));
            if(c.pieces.size()==1 && c.pieces[0].type==wsx::TextType::unique_id){G.write(at+2*unit(),std::string_view(reinterpret_cast<const char*>(c.pieces[0].raw.data()),16));break;}
            const auto text=std::string(wsx::trim(content_string(c,bias())));
            if(text.size()==45 && text.starts_with("urn:uuid:")){
                if(const auto guid=wsx::parse_guid(std::string_view(text).substr(9))){G.write(at+2*unit(),std::string_view(reinterpret_cast<const char*>(guid->data()),16));break;}
            }
            if(text.empty())wsx::fail(e_invalid_format);
            store_wide(at,text);break;
        }
        case wst::t_string:store_wide(at,content_string(c,bias()));break;
        case wst::t_wsz:{
            const auto units=wsx::utf8_to_utf16le(content_string(c,bias()));
            for(std::size_t i=0;i+1<units.size();i+=2)if(!units[i] && !units[i+1])wsx::fail(e_invalid_format);
            const auto block=alloc(units.size()+2);G.write(block,units);ops.memory.store(GuestAddress{block+units.size()},16,0);
            store_ptr(at,block);break;
        }
        case wst::t_bytes:{
            const auto bytes=content_bytes(c,bias());const auto block=alloc(bytes.size());G.write(block,bytes);
            ops.memory.store(GuestAddress{at},32,bytes.size());store_ptr(at+unit(),block);break;
        }
        case wst::t_xml_string:ops.heap_string(hp(),at,content_string(c,bias()));break;
        case wst::t_xml_qname:{
            const auto [local,ns]=resolve_qname(c);
            ops.heap_string(hp(),at,local.bytes);ops.heap_string(hp(),at+4*unit(),ns.bytes);break;
        }
        case wst::t_enum:{
            if(!desc)wsx::fail(e_invalid_argument);
            const auto text=std::string(wsx::trim(content_string(c,bias())));
            const auto values=G.ptr(desc);const auto count=G.u32(desc+unit());bool found=false;
            for(std::uint32_t i=0;i<count && !found;++i){
                const auto e=values+std::uint64_t{i}*2*unit();const auto n=G.required(G.ptr(e+unit()));
                if(n.bytes==text){ops.memory.store(GuestAddress{at},32,G.u32(e));found=true;}
            }
            if(!found)wsx::fail(e_invalid_format);
            break;
        }
        default:wsx::fail(e_invalid_argument);
        }
        co_await check_range(type,desc,at);
        co_return 0;
    }

    // ======== 讀取：節點操作 ========
    const wsx::Node& here(){auto& r=rd();skip_space(ops.st,r,true);return current(ops.st,r);}
    bool at_element(const std::optional<wsx::Name>& local,const std::optional<wsx::Name>& ns){
        const auto& n=here();return n.type==wsx::node_element && same(n.local,local) && same(n.ns,ns);}
    void expect_end(){const auto& n=here();if(n.type!=wsx::node_end_element)wsx::fail(e_invalid_format);advance(ops.st,rd());}
    void skip_subtree(){auto& r=rd();skip(ops.st,r,subtree_size(ops.st,r));}
    Content read_content_text(){
        auto& r=rd();if(r.content.mode)wsx::fail(e_invalid_operation);
        const auto run=content_run(ops.st,r);Content c;for(const auto* p:run.pieces)c.pieces.push_back(*p);
        skip(ops.st,r,run.nodes);return c;
    }
    static const wsx::Attribute* find_attribute(const wsx::Node& n,std::string_view local,std::string_view ns){
        for(const auto& a:n.attributes)if(!a.xmlns && a.local.bytes==local && a.ns.bytes==ns)return &a;
        return nullptr;
    }
    static bool is_nil(const wsx::Node& n){
        const auto* a=find_attribute(n,"nil",wst::xsi);if(!a)return false;
        const auto v=std::string(wsx::trim(wsx::text_string(a->value)));
        return v=="true" || v=="1";
    }
    // 目前元素整個子樹 → 新的 XML 緩衝區。
    std::uint64_t subtree_buffer(){
        auto& r=rd();const auto count=subtree_size(ops.st,r);
        std::vector<wsx::Node> nodes;for(std::size_t i=0;i<count;++i)nodes.push_back(i?peek(ops.st,r,i):current(ops.st,r));
        auto outer=reader_scope(ops.st,r);outer.close();close_namespaces(nodes,outer);
        skip(ops.st,r,count);
        return nodes_buffer(std::move(nodes));
    }
    // 目前位置到所在元素結束（不含）的全部內容 → 節點序列。
    std::vector<wsx::Node> rest_nodes(){
        auto& r=rd();std::vector<wsx::Node> nodes;std::size_t depth=0,i=0;
        for(;;++i){
            const auto& n=i?peek(ops.st,r,i):current(ops.st,r);
            if(n.type==wsx::node_eof || (n.type==wsx::node_end_element && !depth))break;
            if(n.type==wsx::node_element)++depth;else if(n.type==wsx::node_end_element)--depth;
            if(n.type!=wsx::node_bof)nodes.push_back(n);
            if(nodes.size()>(1U<<20))wsx::fail(e_quota_exceeded);
        }
        auto outer=reader_scope(ops.st,r);
        if(current(ops.st,r).type==wsx::node_element)outer.close();
        close_namespaces(nodes,outer);
        skip(ops.st,r,i);
        return nodes;
    }
    std::uint64_t nodes_buffer(std::vector<wsx::Node> nodes){
        const auto [handle,buffer]=ops.new_buffer(hp(),heap);
        for(auto& n:nodes)buffer->add(buffer->eof(),std::move(n));
        return handle;
    }
    // 宣告型別與 xsi:type 決定實際的結構描述。
    std::uint64_t subtype_named(std::uint64_t desc,const wsx::Name& local,const wsx::Name& ns,int level=0){
        if(level>32)wsx::fail(e_invalid_format);
        const auto s=struct_desc(g(),desc);
        if(s.type_local && s.type_local->bytes==local.bytes && same(ns,s.type_ns))return desc;
        for(std::uint32_t i=0;i<s.subtype_count;++i)
            if(const auto found=subtype_named(g().ptr(s.subtypes+std::uint64_t{i}*unit()),local,ns,level+1))return found;
        return 0;
    }
    std::uint64_t actual_struct(std::uint64_t desc,const wsx::Node* element){
        auto actual=desc;
        if(element)if(const auto* a=find_attribute(*element,"type",wst::xsi)){
            Content c;c.pieces.push_back(a->value);
            const auto [local,ns]=resolve_qname(c);
            actual=subtype_named(desc,local,ns);
            if(!actual)wsx::fail(e_invalid_format);
        }
        if(struct_desc(g(),actual).options&wst::s_abstract)wsx::fail(e_invalid_format);
        return actual;
    }

    // ======== 讀取：WsReadType 的語義 ========
    // mapping 決定讀取器的位置：ELEMENT／ANY_ELEMENT 在元素上（整個元素被讀走），ELEMENT_CONTENT 在內容中，ATTRIBUTE 在屬性中。
    // capacity：at 可用的大小（結構的衍生型別必須放得下）。
    Task<int> read_value(std::uint32_t mapping,std::uint32_t type,std::uint64_t desc,std::uint64_t at,std::uint64_t capacity){
        enter();Leave leave{nesting};
        if(type==wst::t_custom){co_await read_custom(mapping,desc,at);co_return 0;}
        if(mapping==wst::m_attribute){
            if(!text_type(type))wsx::fail(e_invalid_argument);
            Content c;
            if(attribute_value)c.pieces.push_back(*attribute_value);
            else{if(!rd().attribute)wsx::fail(e_invalid_operation);c=read_content_text();}
            co_await store_text(type,desc,at,std::move(c));co_return 0;
        }
        if(mapping==wst::m_content){co_await read_content(type,desc,at,capacity,nullptr,nullptr);co_return 0;}
        if(mapping!=wst::m_element && mapping!=wst::m_any_element)wsx::fail(e_invalid_argument);
        if(here().type!=wsx::node_element)wsx::fail(e_invalid_format);
        if(type==wst::t_xml_buffer){store_ptr(at,subtree_buffer());co_return 0;}
        if(type==wst::t_void){skip_subtree();co_return 0;}
        if(mapping==wst::m_any_element)wsx::fail(e_invalid_argument);
        const wsx::Node element=here();const auto element_scope=reader_scope(ops.st,rd());
        advance(ops.st,rd());
        co_await read_content(type,desc,at,capacity,&element,&element_scope);
        expect_end();
        co_return 0;
    }
    Task<int> read_custom(std::uint32_t mapping,std::uint64_t desc,std::uint64_t at){
        if(!desc)wsx::fail(e_invalid_argument);
        const auto& G=g();const auto callback=G.ptr(desc+8);if(!callback)wsx::fail(e_invalid_argument);
        (void)rd();
        const auto hr=co_await service_callback::call(callback,{reader,mapping,G.ptr(desc+(G.x86?16:24)),heap,at,G.u32(desc),error});
        if(static_cast<std::int32_t>(hr)<0)wsx::fail(hr);
        co_return 0;
    }
    // 元素內容（開始元素已讀過；element 為該開始元素，提供屬性；scope 為它的命名空間範圍）。
    Task<int> read_content(std::uint32_t type,std::uint64_t desc,std::uint64_t at,std::uint64_t capacity,const wsx::Node* element,
                           const wsx::Scope* scope){
        switch(type){
        case wst::t_struct:co_await read_struct(desc,at,capacity,element,scope);break;
        case wst::t_union:co_await read_union(desc,at,false);break;
        case wst::t_endpoint:read_endpoint(desc,at);break;
        case wst::t_fault:read_fault(desc,at);break;
        case wst::t_custom:co_await read_custom(wst::m_content,desc,at);break;
        case wst::t_void:(void)rest_nodes();break;
        default:
            if(!text_type(type))wsx::fail(e_invalid_argument);
            co_await store_text(type,desc,at,read_content_text());
            if(here().type==wsx::node_element)wsx::fail(e_invalid_format);
        }
        co_return 0;
    }
    Task<int> read_struct(std::uint64_t declared,std::uint64_t at,std::uint64_t capacity,const wsx::Node* element,const wsx::Scope* scope){
        const ScopeGuard guard{qname_scope,qname_scope};
        qname_scope=scope;
        const auto desc=actual_struct(declared,element);const auto s=struct_desc(g(),desc);
        if(s.size>capacity)wsx::fail(e_invalid_format);
        zero(at,s.size);
        std::vector<const wsx::Attribute*> handled;
        // 屬性欄位
        for(std::uint32_t i=0;i<s.count;++i){
            const auto f=struct_field(g(),s,i);const auto fa=at+f.offset;
            if(f.mapping==wst::f_type_attribute){store_ptr(fa,desc);continue;}
            if(f.mapping!=wst::f_attribute && f.mapping!=wst::f_xml_attribute)continue;
            const auto ns=f.mapping==wst::f_xml_attribute?std::string(wsx::xml_namespace):name_or_empty(f.ns).bytes;
            const auto* a=element?find_attribute(*element,name_or_empty(f.local).bytes,ns):nullptr;
            if(!a){co_await missing(f,fa);continue;}
            handled.push_back(a);
            if(f.type==wst::t_custom){
                AttributeMode mode(*this,static_cast<std::uint32_t>(a-element->attributes.data()),a->value,
                                   qname_scope?*qname_scope:reader_scope(ops.st,rd()));
                co_await read_custom(wst::m_attribute,f.description,field_storage(f,fa,type_size(g(),f.type,f.description)));
                continue;
            }
            Content c;c.pieces.push_back(a->value);
            co_await read_field_text(f,at,std::move(c));
        }
        qname_scope=guard.saved; // 內容欄位以讀取器目前的範圍解析
        // 未對應的屬性
        if(element){
            std::optional<FieldDesc> any;
            for(std::uint32_t i=0;i<s.count;++i){const auto f=struct_field(g(),s,i);if(f.mapping==wst::f_any_attributes)any=f;}
            std::vector<const wsx::Attribute*> rest;
            for(const auto& a:element->attributes){
                if(a.xmlns || (a.ns.bytes==wst::xsi && (a.local.bytes=="type" || a.local.bytes=="nil")))continue;
                if(std::find(handled.begin(),handled.end(),&a)!=handled.end())continue;
                if(any){
                    const bool other=(any->options&wst::o_other_namespace)!=0;
                    const bool ok=!any->ns || (other?a.ns.bytes!=any->ns->bytes:a.ns.bytes==any->ns->bytes);
                    if(ok){rest.push_back(&a);continue;}
                }
                if(!(s.options&wst::s_ignore_attributes))wsx::fail(e_invalid_format);
            }
            if(any && any->type==wst::t_any_attributes)store_any_attributes(at+any->offset,rest);
        }
        // 內容欄位（依序貪婪比對）
        for(std::uint32_t i=0;i<s.count;++i){
            const auto f=struct_field(g(),s,i);
            if(f.mapping==wst::f_type_attribute || f.mapping==wst::f_attribute || f.mapping==wst::f_xml_attribute || f.mapping==wst::f_any_attributes)continue;
            co_await read_field(f,at);
        }
        // 剩下的內容
        if(const auto& n=here();n.type!=wsx::node_end_element && n.type!=wsx::node_eof){
            if(!(s.options&wst::s_ignore_trailing))wsx::fail(e_invalid_format);
            (void)rest_nodes();
        }
        co_return 0;
    }
    void store_any_attributes(std::uint64_t at,const std::vector<const wsx::Attribute*>& list){
        const auto u=unit();
        ops.memory.store(GuestAddress{at+u},32,list.size());store_ptr(at,0);
        if(list.empty())return;
        const auto block=alloc(list.size()*9*u);
        for(std::size_t i=0;i<list.size();++i){
            const auto item=block+i*9*u;
            ops.heap_string(hp(),item,list[i]->local.bytes);ops.heap_string(hp(),item+4*u,list[i]->ns.bytes);
            Image image{u,{},{}};image.text(list[i]->value);
            store_ptr(item+8*u,ops.place_with(image,[&](std::uint64_t n){return alloc(n);}));
        }
        store_ptr(at,block);
    }
    // 欄位不存在：OPTIONAL 填預設值，否則格式錯誤。
    Task<int> missing(const FieldDesc& f,std::uint64_t fa){
        if(!(f.options&wst::o_optional))wsx::fail(e_invalid_format);
        if(f.default_value && !(f.options&wst::o_pointer)){
            const auto value=g().ptr(f.default_value);const auto size=g().u32(f.default_value+unit());
            if(value)copy(fa,value,size);
        }
        co_return 0;
    }
    // 欄位的值存放位置：指標欄位配置一塊並存入指標。
    std::uint64_t field_storage(const FieldDesc& f,std::uint64_t fa,std::uint64_t size){
        if(!(f.options&wst::o_pointer) || pointer_type(f.type))return fa;
        const auto block=alloc(size);store_ptr(fa,block);return block;
    }
    Task<int> read_field_text(const FieldDesc& f,std::uint64_t base,Content c){
        const auto fa=base+f.offset;
        if(f.type==wst::t_char_array || f.type==wst::t_utf8_array || f.type==wst::t_byte_array){
            std::string data;std::uint64_t count=0;
            if(f.type==wst::t_byte_array){data=content_bytes(c,bias());count=data.size();}
            else if(f.type==wst::t_utf8_array){data=content_string(c,bias());count=data.size();}
            else{data=wsx::utf8_to_utf16le(content_string(c,bias()));count=data.size()/2;}
            check_count(g(),f.description,count);
            const auto block=alloc(data.size());g().write(block,data);
            store_ptr(fa,block);store_count(f,base,count);co_return 0;
        }
        if(!text_type(f.type))wsx::fail(e_invalid_argument);
        const auto at=field_storage(f,fa,type_size(g(),f.type,f.description));
        co_await store_text(f.type,f.description,at,std::move(c));
        co_return 0;
    }
    // 讀 CHAR／UTF8／BYTE_ARRAY 的個數（欄位的 countOffset）。
    void store_count(const FieldDesc& f,std::uint64_t base,std::uint64_t count){ops.memory.store(GuestAddress{base+f.count_offset},32,count);}
    // 一個元素（目前位置）讀進欄位型別的值；nil 依 nillable 選項。
    Task<int> read_element_value(std::uint32_t type,std::uint64_t desc,std::uint64_t slot,bool pointer,bool nillable){
        const wsx::Node element=here();
        if(is_nil(element)){
            if(!nillable)wsx::fail(e_invalid_format);
            skip_subtree();
            if(pointer || pointer_type(type))store_ptr(slot,0);else zero(slot,type_size(g(),type,desc));
            co_return 0;
        }
        if(pointer && !pointer_type(type)){
            std::uint64_t size=type_size(g(),type,desc);
            if(type==wst::t_struct)size=struct_desc(g(),actual_struct(desc,&element)).size;
            const auto block=alloc(size);store_ptr(slot,block);
            co_await read_value(wst::m_element,type,desc,block,size);
        }else co_await read_value(wst::m_element,type,desc,slot,type_size(g(),type,desc));
        co_return 0;
    }
    Task<int> read_field(const FieldDesc& f,std::uint64_t base){
        const auto fa=base+f.offset;const bool pointer=(f.options&wst::o_pointer)!=0;
        switch(f.mapping){
        case wst::f_none:{auto optional=f;optional.options|=wst::o_optional;co_await missing(optional,fa);break;}
        case wst::f_text:{
            if(f.type==wst::t_custom){co_await read_custom(wst::m_content,f.description,field_storage(f,fa,type_size(g(),f.type,f.description)));break;}
            auto c=read_content_text();
            if(here().type==wsx::node_element)wsx::fail(e_invalid_format);
            co_await read_field_text(f,base,std::move(c));
            break;
        }
        case wst::f_element:{
            if(!at_element(f.local,f.ns)){co_await missing(f,fa);break;}
            if(f.type==wst::t_char_array || f.type==wst::t_utf8_array || f.type==wst::t_byte_array){
                advance(ops.st,rd());auto c=read_content_text();expect_end();
                co_await read_field_text(f,base,std::move(c));break;
            }
            co_await read_element_value(f.type,f.description,fa,pointer,(f.options&wst::o_nillable)!=0);
            break;
        }
        case wst::f_choice:co_await read_union(f.description,fa,(f.options&wst::o_optional)!=0);break;
        case wst::f_any_element:{
            if(here().type!=wsx::node_element){co_await missing(f,fa);break;}
            if(f.type==wst::t_void){skip_subtree();break;}
            if(f.type==wst::t_custom){co_await read_custom(wst::m_any_element,f.description,field_storage(f,fa,type_size(g(),f.type,f.description)));break;}
            if(f.type!=wst::t_xml_buffer)wsx::fail(e_invalid_argument);
            store_ptr(fa,subtree_buffer());break;
        }
        case wst::f_any_content:{
            if(f.type==wst::t_void){(void)rest_nodes();break;}
            if(f.type!=wst::t_xml_buffer)wsx::fail(e_invalid_argument);
            store_ptr(fa,nodes_buffer(rest_nodes()));break;
        }
        case wst::f_repeating:case wst::f_repeating_choice:case wst::f_repeating_any:co_await read_repeating(f,base);break;
        default:wsx::fail(e_invalid_argument);
        }
        co_return 0;
    }
    Task<int> read_repeating(const FieldDesc& f,std::uint64_t base){
        const auto fa=base+f.offset;
        const bool pointer=(f.options&wst::o_pointer)!=0 && f.mapping==wst::f_repeating;
        const std::uint64_t item=f.mapping==wst::f_repeating_any?unit():pointer?unit():type_size(g(),f.type,f.description);
        const bool wrapper=f.local.has_value();
        if(f.mapping!=wst::f_repeating_any && f.mapping!=wst::f_repeating_choice && !f.item_local)wsx::fail(e_invalid_argument);
        store_ptr(fa,0);store_count(f,base,0);
        if(wrapper){
            if(!at_element(f.local,f.ns)){if(!(f.options&wst::o_optional))wsx::fail(e_invalid_format);co_return 0;}
            advance(ops.st,rd());
        }
        std::uint64_t array=0,capacity=0,count=0;
        for(;;){
            const auto& n=here();
            if(n.type!=wsx::node_element)break;
            if(f.mapping==wst::f_repeating && !same(n.local,f.item_local))break;
            if(f.mapping==wst::f_repeating && !same(n.ns,f.item_ns))break;
            if(f.mapping==wst::f_repeating_choice && !union_match(f.description,n))break;
            if(count==capacity){
                capacity=capacity?capacity*2:4;if(capacity*item>(1ULL<<30))wsx::fail(e_quota_exceeded);
                const auto grown=alloc(capacity*item);copy(grown,array,count*item);array=grown;
            }
            const auto slot=array+count*item;
            if(f.mapping==wst::f_repeating_any){
                if(f.type==wst::t_void)skip_subtree();else if(f.type==wst::t_xml_buffer)store_ptr(slot,subtree_buffer());else wsx::fail(e_invalid_argument);
            }else if(f.mapping==wst::f_repeating_choice)co_await read_union(f.description,slot,false);
            else co_await read_element_value(f.type,f.description,slot,pointer,(f.options&wst::o_nillable_item)!=0);
            ++count;
        }
        if(wrapper)expect_end();
        const auto low=f.range?g().u32(f.range):0U,high=f.range?g().u32(f.range+4):0xFFFFFFFFU;
        if(count<low || count>high)wsx::fail(e_invalid_format);
        store_ptr(fa,count?array:0);store_count(f,base,count);
        co_return 0;
    }
    // 聯集：目前元素符合哪一個欄位。
    bool union_match(std::uint64_t desc,const wsx::Node& n){
        const auto u=union_desc(g(),desc);
        for(std::uint32_t i=0;i<u.count;++i){
            const auto f=union_field(g(),u,i).second;
            if(f.mapping==wst::f_any_element)return true;
            if(same(n.local,f.local) && same(n.ns,f.ns))return true;
        }
        return false;
    }
    Task<int> read_union(std::uint64_t desc,std::uint64_t at,bool optional){
        enter();Leave leave{nesting};
        const auto u=union_desc(g(),desc);
        zero(at,u.size);
        const auto& n=here();
        std::optional<std::pair<std::int32_t,FieldDesc>> chosen,any;
        if(n.type==wsx::node_element)
            for(std::uint32_t i=0;i<u.count && !chosen;++i){
                auto entry=union_field(g(),u,i);
                if(entry.second.mapping==wst::f_any_element){any=entry;continue;}
                if(same(n.local,entry.second.local) && same(n.ns,entry.second.ns))chosen=entry;
            }
        if(!chosen && n.type==wsx::node_element)chosen=any;
        if(!chosen){
            if(!optional)wsx::fail(e_invalid_format);
            ops.memory.store(GuestAddress{at+u.enum_offset},32,static_cast<std::uint32_t>(u.none));co_return 0;
        }
        ops.memory.store(GuestAddress{at+u.enum_offset},32,static_cast<std::uint32_t>(chosen->first));
        co_await read_field(chosen->second,at);
        co_return 0;
    }
    // ---- WS_ENDPOINT_ADDRESS ----
    static std::string_view addressing_ns(std::uint32_t version){
        if(version==1)return wst::wsa09;
        if(version==2)return wst::wsa10;
        wsx::fail(e_invalid_argument);
    }
    static std::string anonymous_uri(std::uint32_t version){return version==1?std::string(wst::wsa09)+"/role/anonymous":std::string(wst::wsa10)+"/anonymous";}
    void read_endpoint(std::uint64_t desc,std::uint64_t at){
        if(!desc)wsx::fail(e_invalid_argument);
        const auto version=g().u32(desc);const wsx::Name ns{std::string(addressing_ns(version))};
        zero(at,5*unit());
        if(!at_element(wsx::Name("Address"),ns))wsx::fail(e_invalid_format);
        advance(ops.st,rd());auto url=std::string(wsx::trim(content_string(read_content_text(),bias())));expect_end();
        if(url==anonymous_uri(version))url.clear();
        store_wide(at,url);
        std::vector<wsx::Node> headers,extensions;
        for(;;){
            const auto& n=here();if(n.type!=wsx::node_element)break;
            const bool header=n.ns.bytes==ns.bytes && (n.local.bytes=="ReferenceParameters" || n.local.bytes=="ReferenceProperties");
            if(n.local.bytes=="Identity" && n.ns.bytes==wst::identity_ns){skip_subtree();continue;}
            auto& r=rd();const auto count=subtree_size(ops.st,r);
            std::vector<wsx::Node> nodes;for(std::size_t i=0;i<count;++i)nodes.push_back(i?peek(ops.st,r,i):current(ops.st,r));
            auto outer=reader_scope(ops.st,r);outer.close();close_namespaces(nodes,outer);skip(ops.st,r,count);
            auto& target=header?headers:extensions;target.insert(target.end(),nodes.begin(),nodes.end());
        }
        if(!headers.empty())store_ptr(at+2*unit(),nodes_buffer(std::move(headers)));
        if(!extensions.empty())store_ptr(at+3*unit(),nodes_buffer(std::move(extensions)));
    }
    // ---- WS_FAULT ----
    static std::string_view envelope_ns(std::uint32_t version){
        if(version==1)return wst::soap11;
        if(version==2)return wst::soap12;
        wsx::fail(e_invalid_argument);
    }
    std::u16string wide_text(){return to_wide(content_string(read_content_text(),bias()));}
    void read_fault(std::uint64_t desc,std::uint64_t at){
        if(!desc)wsx::fail(e_invalid_argument);
        const auto version=g().u32(desc);const auto env=std::string(envelope_ns(version));
        FaultData f;std::optional<std::uint64_t> detail;
        const auto lang_of=[&](const wsx::Node& n){const auto* a=find_attribute(n,"lang",wsx::xml_namespace);
            return a?to_wide(wsx::text_string(a->value)):std::u16string();};
        if(version==2){
            const wsx::Name ns(env);
            if(!at_element(wsx::Name("Code"),ns))wsx::fail(e_invalid_format);
            advance(ops.st,rd());
            std::size_t levels=0;
            for(;;){
                if(!at_element(wsx::Name("Value"),ns))wsx::fail(e_invalid_format);
                advance(ops.st,rd());const auto [local,qns]=resolve_qname(read_content_text());expect_end();
                f.codes.push_back({local,qns});
                if(!at_element(wsx::Name("Subcode"),ns) || f.codes.size()>=32)break;
                advance(ops.st,rd());++levels;
            }
            for(std::size_t i=0;i<levels;++i)expect_end();
            expect_end();
            if(!at_element(wsx::Name("Reason"),ns))wsx::fail(e_invalid_format);
            advance(ops.st,rd());
            while(at_element(wsx::Name("Text"),ns)){
                const wsx::Node n=here();advance(ops.st,rd());const auto text=wide_text();expect_end();
                f.reasons.emplace_back(text,lang_of(n));
            }
            if(f.reasons.empty())wsx::fail(e_invalid_format);
            expect_end();
            if(at_element(wsx::Name("Node"),ns)){advance(ops.st,rd());f.node=wide_text();expect_end();}
            if(at_element(wsx::Name("Role"),ns)){advance(ops.st,rd());f.actor=wide_text();expect_end();}
            if(at_element(wsx::Name("Detail"),ns))detail=subtree_buffer();
        }else{
            const wsx::Name none;
            if(!at_element(wsx::Name("faultcode"),none))wsx::fail(e_invalid_format);
            advance(ops.st,rd());const auto [local,qns]=resolve_qname(read_content_text());expect_end();f.codes.push_back({local,qns});
            if(!at_element(wsx::Name("faultstring"),none))wsx::fail(e_invalid_format);
            const wsx::Node n=here();advance(ops.st,rd());const auto text=wide_text();expect_end();f.reasons.emplace_back(text,lang_of(n));
            if(at_element(wsx::Name("faultactor"),none)){advance(ops.st,rd());f.actor=wide_text();expect_end();}
            if(at_element(wsx::Name("detail"),none))detail=subtree_buffer();
        }
        if(here().type!=wsx::node_end_element && here().type!=wsx::node_eof)wsx::fail(e_invalid_format);
        const auto block=store_fault(ops,f,detail.value_or(0),[&](std::uint64_t n){return alloc(n);});
        copy(at,block,8*unit());
    }

    // ======== 寫入 ========
    void nil_attribute(){
        auto& w=wr();w.core.start_attribute(nullptr,wsx::Name("nil"),wsx::Name(std::string(wst::xsi)),false);
        w.core.text(wsx::Text::from_utf8("true"),wsx::write_value);w.core.end_attribute();
    }
    void write_text_value(std::uint32_t type,std::uint64_t desc,std::uint64_t at){
        if(type==wst::t_xml_qname){
            const auto local=g().required(at);const auto ns=g().name(at+4*unit()).value_or(wsx::Name{});
            wr().core.qualified_name(nullptr,local,&ns);return;
        }
        auto t=text_of(type,desc,at);wr().core.text(std::move(t),wsx::write_value);
    }
    void write_nodes(const std::vector<wsx::Node>& nodes){
        auto& w=wr();for(const auto& n:nodes)w.core.node(n,n.type==wsx::node_element && !n.empty);
    }
    void write_buffer_inner(std::uint64_t handle){
        const auto nodes=ops.buffer_nodes(handle);
        if(std::none_of(nodes.begin(),nodes.end(),[](const wsx::Node& n){return n.type==wsx::node_element;}))wsx::fail(e_invalid_format);
        write_inner(nodes);
    }
    Task<int> write_custom(std::uint32_t mapping,std::uint64_t desc,std::uint64_t at){
        if(!desc)wsx::fail(e_invalid_argument);
        const auto& G=g();const auto callback=G.ptr(desc+(G.x86?12:16));if(!callback)wsx::fail(e_invalid_argument);
        (void)wr();
        const auto hr=co_await service_callback::call(callback,{writer,mapping,G.ptr(desc+(G.x86?16:24)),at,G.u32(desc),error});
        if(static_cast<std::int32_t>(hr)<0)wsx::fail(hr);
        co_return 0;
    }
    // WsWriteType 的語義：ELEMENT 在已開始的元素中寫屬性與內容，ELEMENT_CONTENT 只寫內容，ATTRIBUTE 寫屬性值，ANY_ELEMENT 寫整個元素。
    Task<int> write_value(std::uint32_t mapping,std::uint32_t type,std::uint64_t desc,std::uint64_t at){
        enter();Leave leave{nesting};
        if(type==wst::t_custom){co_await write_custom(mapping,desc,at);co_return 0;}
        if(mapping==wst::m_attribute){
            if(!text_type(type))wsx::fail(e_invalid_argument);
            co_await check_range(type,desc,at);write_text_value(type,desc,at);co_return 0;
        }
        if(mapping==wst::m_any_element){
            if(type==wst::t_xml_buffer){const auto p=g().ptr(at);if(!p)wsx::fail(e_invalid_argument);write_nodes(ops.buffer_nodes(p));co_return 0;}
            if(type==wst::t_void)co_return 0;
            wsx::fail(e_invalid_argument);
        }
        if(mapping!=wst::m_element && mapping!=wst::m_content)wsx::fail(e_invalid_argument);
        switch(type){
        case wst::t_struct:co_await write_struct(desc,at);break;
        case wst::t_union:co_await write_union(desc,at,false);break;
        case wst::t_endpoint:write_endpoint(desc,at);break;
        case wst::t_fault:write_fault(desc,at);break;
        case wst::t_void:break;
        case wst::t_xml_buffer:{
            if(mapping!=wst::m_element)wsx::fail(e_invalid_argument);
            const auto p=g().ptr(at);if(!p)wsx::fail(e_invalid_argument);write_buffer_inner(p);break;
        }
        default:
            if(!text_type(type))wsx::fail(e_invalid_argument);
            co_await check_range(type,desc,at);write_text_value(type,desc,at);
        }
        co_return 0;
    }
    bool derived_from(std::uint64_t actual,std::uint64_t base){
        for(int i=0;actual && i<64;++i){if(actual==base)return true;actual=struct_desc(g(),actual).parent;}
        return false;
    }
    Task<int> write_struct(std::uint64_t declared,std::uint64_t at){
        auto desc=declared;
        {
            const auto s=struct_desc(g(),declared);
            for(std::uint32_t i=0;i<s.count;++i){
                const auto f=struct_field(g(),s,i);
                if(f.mapping!=wst::f_type_attribute)continue;
                if(const auto chosen=g().ptr(at+f.offset))desc=chosen;
                break;
            }
        }
        const auto s=struct_desc(g(),desc);
        if(desc!=declared && !derived_from(desc,declared))wsx::fail(e_invalid_argument);
        if(s.options&wst::s_abstract)wsx::fail(e_invalid_argument);
        if(desc!=declared){
            if(!s.type_local)wsx::fail(e_invalid_argument);
            auto& w=wr();const auto ns=s.type_ns.value_or(wsx::Name{});
            w.core.start_attribute(nullptr,wsx::Name("type"),wsx::Name(std::string(wst::xsi)),false);
            w.core.qualified_name(nullptr,*s.type_local,&ns);w.core.end_attribute();
        }
        const auto attribute=[](std::uint32_t m){return m==wst::f_attribute || m==wst::f_xml_attribute || m==wst::f_any_attributes;};
        for(int pass=0;pass<2;++pass)
            for(std::uint32_t i=0;i<s.count;++i){
                const auto f=struct_field(g(),s,i);
                if(f.mapping==wst::f_type_attribute || attribute(f.mapping)!=(pass==0))continue;
                co_await write_field(f,at);
            }
        co_return 0;
    }
    // OPTIONAL 欄位的值是否等於預設值（省略）。
    Task<bool> is_default(const FieldDesc& f,std::uint64_t fa){
        if((f.options&wst::o_pointer) || pointer_type(f.type))co_return g().ptr(fa)==0;
        if(f.type==wst::t_char_array || f.type==wst::t_utf8_array || f.type==wst::t_byte_array)co_return g().ptr(fa)==0;
        const auto size=type_size(g(),f.type,f.description);
        if(size>(1U<<28))wsx::fail(e_invalid_argument);
        std::string expected(size,'\0');
        if(f.default_value){
            const auto value=g().ptr(f.default_value);const auto n=g().u32(f.default_value+unit());
            if(value)expected=g().bytes(value,n);
        }
        if(f.type==wst::t_custom && f.description){
            if(const auto callback=g().ptr(f.description+(g().x86?20:32))){
                const auto out=scratch_block(4);ops.memory.store(GuestAddress{out},32,0);
                const auto defaults=f.default_value?g().ptr(f.default_value):0;
                const auto hr=co_await service_callback::call(callback,{g().ptr(f.description+(g().x86?16:24)),fa,defaults,size,out,error});
                if(static_cast<std::int32_t>(hr)<0)wsx::fail(hr);
                co_return g().u32(out)!=0;
            }
        }
        const auto actual=g().bytes(fa,size);
        if(actual.size()!=expected.size())co_return false;
        if(f.type==wst::t_string || f.type==wst::t_bytes || f.type==wst::t_xml_string){
            // 逐成員比較：WS_STRING／WS_BYTES｛length, 指標｝、WS_XML_STRING｛length, bytes, dictionary, id｝；填補位元組不算
            const std::size_t u=unit();
            const auto same_at=[&](std::size_t offset,std::size_t n){return actual.compare(offset,n,expected,offset,n)==0;};
            bool equal=same_at(0,4) && same_at(u,u);
            if(f.type==wst::t_xml_string)equal=equal && same_at(2*u,u) && same_at(3*u,4);
            co_return equal;
        }
        co_return actual==expected;
    }
    // 字串型別的 nil 值（chars／bytes 為 NULL 且長度 0）。
    bool nil_value(std::uint32_t type,std::uint64_t at){
        if(type==wst::t_string || type==wst::t_bytes)return !g().u32(at) && !g().ptr(at+unit());
        if(type==wst::t_xml_string)return !g().u32(at) && !g().ptr(at+unit());
        return false;
    }
    Task<int> write_element_value(const wsx::Name& local,const wsx::Name& ns,std::uint32_t type,std::uint64_t desc,std::uint64_t slot,bool pointer,bool nillable){
        auto at=slot;bool nil=false;
        if(pointer || pointer_type(type)){
            const auto p=g().ptr(slot);
            if(!p)nil=true;else if(!pointer_type(type))at=p;
        }else if(nillable && nil_value(type,slot))nil=true;
        if(nil && !nillable)wsx::fail(e_invalid_argument);
        wr().core.start_element(nullptr,local,ns);
        if(nil)nil_attribute();
        else co_await write_value(wst::m_element,type,desc,at);
        wr().core.end_element();
        co_return 0;
    }
    Task<int> write_field(const FieldDesc& f,std::uint64_t base){
        const auto fa=base+f.offset;const bool pointer=(f.options&wst::o_pointer)!=0;
        if(f.mapping==wst::f_none || f.mapping==wst::f_type_attribute)co_return 0;
        if((f.options&wst::o_optional) && f.mapping!=wst::f_choice && f.mapping!=wst::f_repeating && f.mapping!=wst::f_repeating_choice &&
           f.mapping!=wst::f_repeating_any && co_await is_default(f,fa))co_return 0;
        const auto array_text=[&]()->wsx::Text{
            const auto p=g().ptr(fa);const auto n=g().u32(base+f.count_offset);check_count(g(),f.description,n);
            if(f.type==wst::t_byte_array)return wsx::Text::from_bytes(g().bytes(p,n));
            if(f.type==wst::t_utf8_array){auto s=g().bytes(p,n);if(!wsx::valid_utf8(s))wsx::fail(e_invalid_format);return wsx::Text::from_utf8(std::move(s));}
            return wsx::Text::from_utf8(wsx::utf16le_to_utf8(g().bytes(p,std::uint64_t{n}*2)));};
        const bool array=f.type==wst::t_char_array || f.type==wst::t_utf8_array || f.type==wst::t_byte_array;
        switch(f.mapping){
        case wst::f_attribute:case wst::f_xml_attribute:{
            const auto ns=f.mapping==wst::f_xml_attribute?wsx::Name(std::string(wsx::xml_namespace)):name_or_empty(f.ns);
            const wsx::Name xml("xml");
            auto at=fa;
            if(!array && (pointer && !pointer_type(f.type))){at=g().ptr(fa);if(!at)wsx::fail(e_invalid_argument);}
            wr().core.start_attribute(f.mapping==wst::f_xml_attribute?&xml:nullptr,name_or_empty(f.local),ns,false);
            if(array)wr().core.text(array_text(),wsx::write_value);
            else co_await write_value(wst::m_attribute,f.type,f.description,at);
            wr().core.end_attribute();break;
        }
        case wst::f_text:{
            if(array){wr().core.text(array_text(),wsx::write_value);break;}
            auto at=fa;if(pointer && !pointer_type(f.type)){at=g().ptr(fa);if(!at)wsx::fail(e_invalid_argument);}
            co_await write_value(wst::m_content,f.type,f.description,at);break;
        }
        case wst::f_element:{
            if(array){
                wr().core.start_element(nullptr,name_or_empty(f.local),name_or_empty(f.ns));wr().core.text(array_text(),wsx::write_value);
                wr().core.end_element();break;
            }
            co_await write_element_value(name_or_empty(f.local),name_or_empty(f.ns),f.type,f.description,fa,pointer,(f.options&wst::o_nillable)!=0);
            break;
        }
        case wst::f_choice:co_await write_union(f.description,fa,(f.options&wst::o_optional)!=0);break;
        case wst::f_any_element:{
            if(f.type==wst::t_void)break;
            if(f.type==wst::t_custom){co_await write_custom(wst::m_any_element,f.description,pointer?g().ptr(fa):fa);break;}
            if(f.type!=wst::t_xml_buffer)wsx::fail(e_invalid_argument);
            const auto p=g().ptr(fa);if(!p)wsx::fail(e_invalid_argument);write_nodes(ops.buffer_nodes(p));break;
        }
        case wst::f_any_content:{
            if(f.type==wst::t_void)break;
            if(f.type!=wst::t_xml_buffer)wsx::fail(e_invalid_argument);
            if(const auto p=g().ptr(fa))write_nodes(ops.buffer_nodes(p));
            break;
        }
        case wst::f_any_attributes:{
            if(f.type!=wst::t_any_attributes)break;
            const auto list=g().ptr(fa);const auto count=g().u32(fa+unit());const auto u=unit();
            if(count>65536 || (count && !list))wsx::fail(e_invalid_argument);
            for(std::uint32_t i=0;i<count;++i){
                const auto item=list+std::uint64_t{i}*9*u;
                auto& w=wr();w.core.start_attribute(nullptr,g().required(item),g().name(item+4*u).value_or(wsx::Name{}),false);
                w.core.text(g().text(g().ptr(item+8*u)),wsx::write_text_other);w.core.end_attribute();
            }
            break;
        }
        case wst::f_repeating:case wst::f_repeating_choice:case wst::f_repeating_any:co_await write_repeating(f,base);break;
        default:wsx::fail(e_invalid_argument);
        }
        co_return 0;
    }
    Task<int> write_repeating(const FieldDesc& f,std::uint64_t base){
        const auto fa=base+f.offset;
        const bool pointer=(f.options&wst::o_pointer)!=0 && f.mapping==wst::f_repeating;
        const std::uint64_t item=f.mapping==wst::f_repeating_any?unit():pointer?unit():type_size(g(),f.type,f.description);
        const auto array=g().ptr(fa);const auto count=g().u32(base+f.count_offset);
        if(count && !array)wsx::fail(e_invalid_argument);
        const auto low=f.range?g().u32(f.range):0U,high=f.range?g().u32(f.range+4):0xFFFFFFFFU;
        if(count<low || count>high)wsx::fail(e_invalid_argument);
        if(f.mapping==wst::f_repeating && !f.item_local)wsx::fail(e_invalid_argument);
        if(!count && (f.options&wst::o_optional))co_return 0;
        if(f.local)wr().core.start_element(nullptr,*f.local,name_or_empty(f.ns));
        for(std::uint32_t i=0;i<count;++i){
            const auto slot=array+i*item;
            if(f.mapping==wst::f_repeating_any){
                if(f.type==wst::t_void)continue;
                if(f.type!=wst::t_xml_buffer)wsx::fail(e_invalid_argument);
                const auto p=g().ptr(slot);if(!p)wsx::fail(e_invalid_argument);write_nodes(ops.buffer_nodes(p));
            }else if(f.mapping==wst::f_repeating_choice)co_await write_union(f.description,slot,false);
            else co_await write_element_value(*f.item_local,name_or_empty(f.item_ns),f.type,f.description,slot,pointer,(f.options&wst::o_nillable_item)!=0);
        }
        if(f.local)wr().core.end_element();
        co_return 0;
    }
    // optional：OPTIONAL 的 CHOICE 欄位才可用 noneEnumValue（不寫任何元素）。
    Task<int> write_union(std::uint64_t desc,std::uint64_t at,bool optional){
        enter();Leave leave{nesting};
        const auto u=union_desc(g(),desc);
        const auto value=static_cast<std::int32_t>(g().u32(at+u.enum_offset));
        for(std::uint32_t i=0;i<u.count;++i){
            const auto [v,f]=union_field(g(),u,i);
            if(v==value){co_await write_field(f,at);co_return 0;}
        }
        if(value!=u.none || !optional)wsx::fail(e_invalid_argument);
        co_return 0;
    }
    void simple_element(const wsx::Name& local,const wsx::Name& ns,wsx::Text text,const wsx::Name* lang=nullptr,std::string_view lang_value={}){
        auto& w=wr();w.core.start_element(nullptr,local,ns);
        if(lang){const wsx::Name xml("xml");w.core.start_attribute(&xml,wsx::Name("lang"),*lang,false);
            w.core.text(wsx::Text::from_utf8(std::string(lang_value)),wsx::write_value);w.core.end_attribute();}
        w.core.text(std::move(text),wsx::write_value);w.core.end_element();
    }
    void write_endpoint(std::uint64_t desc,std::uint64_t at){
        if(!desc)wsx::fail(e_invalid_argument);
        const auto version=g().u32(desc);const wsx::Name ns{std::string(addressing_ns(version))};
        if(g().ptr(at+4*unit()))wsx::fail(e_not_supported);
        auto url=wsx::utf16le_to_utf8(utf16_bytes(g().wide(at)));
        if(url.empty())url=anonymous_uri(version);
        simple_element(wsx::Name("Address"),ns,wsx::Text::from_utf8(std::move(url)));
        if(const auto headers=g().ptr(at+2*unit()))write_nodes(ops.buffer_nodes(headers));
        if(const auto extensions=g().ptr(at+3*unit()))write_nodes(ops.buffer_nodes(extensions));
    }
    void write_fault(std::uint64_t desc,std::uint64_t at){
        if(!desc)wsx::fail(e_invalid_argument);
        const auto version=g().u32(desc);const wsx::Name env{std::string(envelope_ns(version))};
        const auto f=load_fault(ops,at);
        if(f.codes.empty() || f.reasons.empty())wsx::fail(e_invalid_argument);
        const wsx::Name xml_ns{std::string(wsx::xml_namespace)};
        const auto wide=[](const std::u16string& s){return wsx::Text::from_utf8(to_utf8(s));};
        const auto qname=[&](const FaultCode& c){
            auto& w=wr();const auto ns=c.ns.bytes.empty()?env:c.ns;w.core.qualified_name(nullptr,c.local,&ns);};
        if(version==2){
            auto& w=wr();w.core.start_element(nullptr,wsx::Name("Code"),env);
            for(std::size_t i=0;i<f.codes.size();++i){
                if(i)wr().core.start_element(nullptr,wsx::Name("Subcode"),env);
                wr().core.start_element(nullptr,wsx::Name("Value"),env);qname(f.codes[i]);wr().core.end_element();
            }
            for(std::size_t i=1;i<f.codes.size();++i)wr().core.end_element();
            wr().core.end_element();
            wr().core.start_element(nullptr,wsx::Name("Reason"),env);
            for(const auto& [text,lang]:f.reasons)simple_element(wsx::Name("Text"),env,wide(text),&xml_ns,to_utf8(lang));
            wr().core.end_element();
            if(!f.node.empty())simple_element(wsx::Name("Node"),env,wide(f.node));
            if(!f.actor.empty())simple_element(wsx::Name("Role"),env,wide(f.actor));
            if(f.detail){wr().core.start_element(nullptr,wsx::Name("Detail"),env);write_inner(*f.detail);wr().core.end_element();}
        }else{
            const wsx::Name none;
            auto code=f.codes.front();
            if(code.ns.bytes.empty() || code.ns.bytes==wst::soap12 || code.ns.bytes==wst::soap11){
                if(code.local.bytes=="Sender")code.local=wsx::Name("Client");else if(code.local.bytes=="Receiver")code.local=wsx::Name("Server");
                code.ns=wsx::Name(std::string(wst::soap11));
            }
            wr().core.start_element(nullptr,wsx::Name("faultcode"),none);qname(code);wr().core.end_element();
            const auto& [text,lang]=f.reasons.front();
            if(lang.empty())simple_element(wsx::Name("faultstring"),none,wide(text));
            else simple_element(wsx::Name("faultstring"),none,wide(text),&xml_ns,to_utf8(lang));
            if(!f.actor.empty())simple_element(wsx::Name("faultactor"),none,wide(f.actor));
            if(f.detail){wr().core.start_element(nullptr,wsx::Name("detail"),none);write_inner(*f.detail);wr().core.end_element();}
        }
    }
    // 第一個元素的屬性與子節點寫到目前（已開始的）元素上：名稱以目前元素為準（XML_BUFFER 的 ELEMENT 對應、fault 的 detail）。
    void write_inner(const std::vector<wsx::Node>& nodes){
        std::size_t i=0;while(i<nodes.size() && nodes[i].type!=wsx::node_element)++i;
        if(i==nodes.size())return;
        auto& w=wr();
        // 兩輪：先處理全部 xmlns 宣告（收集被略過的前置字元），再寫一般屬性，結果與屬性順序無關。
        std::vector<std::string> skipped;
        for(const auto& a:nodes[i].attributes){
            if(!a.xmlns)continue;
            // 根元素名稱已換成目前元素：與它衝突的宣告（同前置字元不同命名空間）不搬；子節點需要時會自行宣告。
            if(!w.core.can_declare(a.prefix.bytes,a.ns)){skipped.push_back(a.prefix.bytes);continue;}
            w.core.xmlns_attribute(&a.prefix,a.ns,a.single_quote);
        }
        for(const auto& a:nodes[i].attributes){
            if(a.xmlns)continue;
            // 使用被略過前置字元的屬性改由寫入器選用或產生前置字元
            const bool reassign=!a.prefix.bytes.empty() && std::find(skipped.begin(),skipped.end(),a.prefix.bytes)!=skipped.end();
            w.core.start_attribute(reassign?nullptr:&a.prefix,a.local,a.ns,a.single_quote);
            w.core.text(a.value,wsx::write_text_other);w.core.end_attribute();
        }
        std::size_t depth=0,end=i+1;
        for(;end<nodes.size();++end){
            if(nodes[end].type==wsx::node_element)++depth;
            else if(nodes[end].type==wsx::node_end_element){if(!depth)break;--depth;}
        }
        write_nodes(std::vector<wsx::Node>(nodes.begin()+static_cast<std::ptrdiff_t>(i)+1,nodes.begin()+static_cast<std::ptrdiff_t>(end)));
    }

    // ======== 入口：讀寫選項 ========
    // WsReadType／WsReadElement／WsReadAttribute／WsGetFaultErrorDetail 共用：value 依 option 存放；present 為 false 表示元素／屬性不存在。
    Task<int> read_top(std::uint32_t mapping,std::uint32_t type,std::uint64_t desc,std::uint32_t option,std::uint64_t value,std::uint32_t size,bool present){
        const auto& G=g();
        if(!value)wsx::fail(e_invalid_argument);
        const bool pointer_option=option==wst::r_pointer || option==wst::r_optional || option==wst::r_nillable_pointer;
        if(option<wst::r_value || option>wst::r_nillable_value)wsx::fail(e_invalid_argument);
        if(type==wst::t_char_array || type==wst::t_utf8_array || type==wst::t_byte_array || type==wst::t_description || type==wst::t_any_attributes)
            wsx::fail(e_invalid_argument);
        if(pointer_option){if(size!=unit())wsx::fail(e_invalid_argument);}
        else{
            if(pointer_type(type))wsx::fail(e_invalid_argument);
            if(option==wst::r_nillable_value && type!=wst::t_string && type!=wst::t_xml_string && type!=wst::t_bytes)wsx::fail(e_invalid_argument);
            if(size!=type_size(G,type,desc))wsx::fail(e_invalid_argument);
        }
        ops.memory.check(GuestAddress{value},size,Access::Write);
        started=true;
        if(!present){
            if(option!=wst::r_optional)wsx::fail(e_invalid_format);
            store_ptr(value,0);co_return 0;
        }
        // xsi:nil
        if(mapping==wst::m_element && here().type==wsx::node_element && is_nil(here())){
            if(option==wst::r_nillable_pointer){skip_subtree();store_ptr(value,0);co_return 0;}
            if(option==wst::r_nillable_value){skip_subtree();zero(value,size);co_return 0;}
            wsx::fail(e_invalid_format);
        }
        if(!pointer_option || pointer_type(type)){co_await read_value(mapping,type,desc,value,size);co_return 0;}
        std::uint64_t need=type_size(G,type,desc);
        if(type==wst::t_struct && mapping==wst::m_element && here().type==wsx::node_element){
            const wsx::Node element=here();need=struct_desc(G,actual_struct(desc,&element)).size;
        }
        const auto block=alloc(need);
        co_await read_value(mapping,type,desc,block,need);
        store_ptr(value,block);
        co_return 0;
    }
    // WsWriteType／WsWriteElement／WsWriteAttribute 共用；element：nil 寫成目前元素的 xsi:nil 屬性。
    // 寫入參數檢查（輸出任何內容之前）：回傳實際值位址與是否寫 nil。
    std::pair<std::uint64_t,bool> check_write(std::uint32_t mapping,std::uint32_t type,std::uint64_t desc,std::uint32_t option,std::uint64_t value,
                                              std::uint32_t size){
        const auto& G=g();
        if(option<wst::w_value || option>wst::w_nillable_pointer)wsx::fail(e_invalid_argument);
        if(type==wst::t_char_array || type==wst::t_utf8_array || type==wst::t_byte_array || type==wst::t_description || type==wst::t_any_attributes)
            wsx::fail(e_invalid_argument);
        if(!value)wsx::fail(e_invalid_argument); // 指標選項時 value 指向指標本身
        std::uint64_t at=value;bool nil=false;
        switch(option){
        case wst::w_value:if(pointer_type(type) || size!=type_size(G,type,desc))wsx::fail(e_invalid_argument);break;
        case wst::w_pointer:case wst::w_nillable_pointer:{
            if(size!=unit())wsx::fail(e_invalid_argument);
            const auto p=G.ptr(value);
            if(!p){if(option==wst::w_pointer)wsx::fail(e_invalid_argument);nil=true;}
            else if(!pointer_type(type))at=p;
            break;
        }
        case wst::w_nillable_value:
            if(type!=wst::t_string && type!=wst::t_xml_string && type!=wst::t_bytes)wsx::fail(e_invalid_argument);
            if(size!=type_size(G,type,desc))wsx::fail(e_invalid_argument);
            nil=nil_value(type,value);break;
        }
        if(nil && mapping!=wst::m_element)wsx::fail(e_invalid_argument);
        return {at,nil};
    }
    Task<int> write_top(std::uint32_t mapping,std::uint32_t type,std::uint64_t desc,std::uint32_t option,std::uint64_t value,std::uint32_t size){
        const auto [at,nil]=check_write(mapping,type,desc,option,value,size);
        started=true;
        if(nil){nil_attribute();co_return 0;}
        co_await write_value(mapping,type,desc,at);
        co_return 0;
    }
};

// ======== 入口 ========
bool type_symbol(std::string_view s){
    return s=="WsReadType" || s=="WsWriteType" || s=="WsReadElement" || s=="WsWriteElement" || s=="WsReadAttribute" ||
           s=="WsWriteAttribute" || s=="WsGetFaultErrorDetail";
}
unsigned type_argument_count(std::string_view s){
    if(s=="WsReadType")return 9;
    if(s=="WsWriteType")return 8;
    if(s=="WsReadElement" || s=="WsReadAttribute")return 7;
    return 6; // WsWriteElement、WsWriteAttribute、WsGetFaultErrorDetail
}
// WS_ELEMENT_DESCRIPTION／WS_ATTRIBUTE_DESCRIPTION｛localName, ns, type, typeDescription｝
struct NamedType {wsx::Name local,ns;std::uint32_t type{};std::uint64_t description{};};
NamedType named_type(const Guest& g,std::uint64_t desc){
    if(!desc)wsx::fail(e_invalid_argument);
    const auto u=g.unit();
    return {g.required(g.ptr(desc)),g.name(g.ptr(desc+u)).value_or(wsx::Name{}),g.u32(desc+2*u),g.ptr(desc+3*u)};
}
// 是否需要協程路徑（描述中有客體回呼）。
bool type_call_async(const Guest& g,std::string_view symbol,const WindowsCall& arg){
    const std::uint64_t mask=g.x86?0xffffffffULL:~0ULL;
    std::set<std::uint64_t> seen;
    if(symbol=="WsReadType" || symbol=="WsWriteType")return needs_callback(g,static_cast<std::uint32_t>(arg(2)),arg(3)&mask,seen);
    auto desc=arg(1)&mask;
    if(symbol=="WsGetFaultErrorDetail"){if(!desc)return false;desc=g.ptr(desc+g.unit());}
    if(!desc)return false;
    const auto t=named_type(g,desc);
    return needs_callback(g,t.type,t.description,seen);
}
// a：呼叫引數。回傳 HRESULT；失敗時讀取器／寫入器進入錯誤狀態（E_INVALIDARG 除外）。暫存區塊放在 c.scratch 由呼叫端釋放。
Task<std::uint32_t> type_call(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> a){
    auto& st=c.ops.st;const auto& G=c.g();const auto mask=c.ops.mask();
    const auto d=[&](std::size_t i){return static_cast<std::uint32_t>(a[i]);};
    const auto p=[&](std::size_t i){return a[i]&mask;};
    std::uint64_t temporary_reader=0,temporary_buffer=0;
    std::uint32_t result=0;
    try{
        if(symbol=="WsGetFaultErrorDetail"){
            // (WS_ERROR*, const WS_FAULT_DETAIL_DESCRIPTION*｛action, detailElementDescription｝, option, heap, value, valueSize)
            const auto found=st.errors.find(p(0));if(found==st.errors.end() || !p(1))wsx::fail(e_invalid_argument);
            const auto action=G.name(G.ptr(p(1)));const auto element=named_type(G,G.ptr(p(1)+G.unit()));
            c.heap=p(3);
            const auto& error=found->second;
            const bool present=error.fault && error.fault->detail && (!action || (error.action && *error.action==action->bytes));
            if(!present)co_await c.read_top(wst::m_element,element.type,element.description,d(2),p(4),d(5),false);
            else{
                const auto [handle,buffer]=c.ops.owned_buffer();temporary_buffer=handle;
                for(const auto& n:*error.fault->detail)buffer->add(buffer->eof(),n);
                temporary_reader=c.ops.allocate(16);if(!temporary_reader)wsx::fail(e_out_of_memory);
                auto& r=st.readers[temporary_reader];r.input=Reader::Input::buffer;r.buffer=handle;r.position=buffer->bof()->id;
                c.reader=temporary_reader;
                if(c.here().type!=wsx::node_element)wsx::fail(e_invalid_format);
                advance(st,c.rd()); // 進入 Detail
                const bool child=c.at_element(element.local,element.ns);
                co_await c.read_top(wst::m_element,element.type,element.description,d(2),p(4),d(5),child);
            }
        }else if(symbol.starts_with("WsRead")){
            c.reader=p(0);if(!st.readers.count(c.reader))wsx::fail(e_invalid_argument);
            (void)c.rd();
            if(symbol=="WsReadType"){
                // (reader, mapping, type, description, option, heap, value, valueSize, error)
                c.heap=p(5);co_await c.read_top(d(1),d(2),p(3),d(4),p(6),d(7),true);
            }else if(symbol=="WsReadElement"){
                // (reader, const WS_ELEMENT_DESCRIPTION*, option, heap, value, valueSize, error)
                const auto t=named_type(G,p(1));c.heap=p(3);
                const bool present=c.at_element(t.local,t.ns);
                co_await c.read_top(wst::m_element,t.type,t.description,d(2),p(4),d(5),present);
            }else{
                // WsReadAttribute(reader, const WS_ATTRIBUTE_DESCRIPTION*, option, heap, value, valueSize, error)：讀取器在元素上。
                const auto t=named_type(G,p(1));c.heap=p(3);
                auto& r=c.rd();if(r.attribute)wsx::fail(e_invalid_operation);
                const auto& n=current(st,r);if(n.type!=wsx::node_element)wsx::fail(e_invalid_operation);
                std::optional<std::uint32_t> index;
                for(std::size_t i=0;i<n.attributes.size() && !index;++i)
                    if(!n.attributes[i].xmlns && n.attributes[i].local.bytes==t.local.bytes && n.attributes[i].ns.bytes==t.ns.bytes)index=static_cast<std::uint32_t>(i);
                if(!index)co_await c.read_top(wst::m_attribute,t.type,t.description,d(2),p(4),d(5),false);
                else if(t.type!=wst::t_custom){
                    c.attribute_value=n.attributes[*index].value;
                    co_await c.read_top(wst::m_attribute,t.type,t.description,d(2),p(4),d(5),true);
                }else{
                    // 自訂型別的回呼以 WsReadChars 等讀取屬性內容：如同 WsReadStartAttribute，結束後（含失敗）回到元素。
                    TypeCodec::AttributeMode mode(c,*index,n.attributes[*index].value,reader_scope(st,c.rd()));
                    co_await c.read_top(wst::m_attribute,t.type,t.description,d(2),p(4),d(5),true);
                }
            }
        }else{
            c.writer=p(0);if(!st.writers.count(c.writer))wsx::fail(e_invalid_argument);
            (void)c.wr();
            if(symbol=="WsWriteType"){
                // (writer, mapping, type, description, option, value, valueSize, error)
                co_await c.write_top(d(1),d(2),p(3),d(4),p(5),d(6));
            }else if(symbol=="WsWriteElement"){
                // (writer, const WS_ELEMENT_DESCRIPTION*, option, value, valueSize, error)
                const auto t=named_type(G,p(1));
                (void)c.check_write(wst::m_element,t.type,t.description,d(2),p(3),d(4));c.started=true;
                c.wr().core.start_element(nullptr,t.local,t.ns);
                co_await c.write_top(wst::m_element,t.type,t.description,d(2),p(3),d(4));
                c.wr().core.end_element();
            }else{
                // WsWriteAttribute(writer, const WS_ATTRIBUTE_DESCRIPTION*, option, value, valueSize, error)
                const auto t=named_type(G,p(1));
                (void)c.check_write(wst::m_attribute,t.type,t.description,d(2),p(3),d(4));c.started=true;
                c.wr().core.start_attribute(nullptr,t.local,t.ns,false);
                co_await c.write_top(wst::m_attribute,t.type,t.description,d(2),p(3),d(4));
                c.wr().core.end_attribute();
            }
            auto& w=c.wr();
            if(w.output==Writer::Output::encoded && w.encoder && w.encoder->out.size()>w.active.max_buffer)wsx::fail(e_quota_exceeded);
        }
    }catch(const MemoryFault&){result=e_invalid_argument;}
    catch(const wsxml::Failure& f){result=f.code;}
    // 參數錯誤（E_INVALIDARG）在開始讀寫之前不改變狀態；開始之後的任何失敗都讓讀取器／寫入器進入錯誤狀態。
    if(result && result!=object_faulted && (result!=e_invalid_argument || c.started)){
        if(const auto r=st.readers.find(c.reader);c.reader && r!=st.readers.end())r->second.faulted=true;
        if(const auto w=st.writers.find(c.writer);c.writer && w!=st.writers.end())w->second.faulted=true;
    }
    if(temporary_reader){
        if(const auto r=st.readers.find(temporary_reader);r!=st.readers.end()){moved(st,r->second);st.readers.erase(r);}
        c.scratch.push_back(temporary_reader);
    }
    if(temporary_buffer){st.buffers.erase(temporary_buffer);c.scratch.push_back(temporary_buffer);}
    co_return result;
}
