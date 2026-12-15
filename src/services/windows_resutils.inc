// resutils.dll（resapi.h）：容錯移轉叢集資源 DLL 的公用程式。
// - 屬性清單（CLUSPROP）、屬性表（RESUTIL_PROPERTY_ITEM）與參數區塊的解析、驗證、互轉及複製是純資料運算，完整實作。
// - ClusWorker 以客體執行緒實作：起始函式收到 (PCLUS_WORKER, lpParameter)，結束時以 WaitForSingleObject 等待。
// - 服務入口沿用 advapi32 的 SCM 服務；啟動／停止的等待在續行中以客體 Sleep 輪詢服務狀態，不佔住服務執行緒。
// - 環境字串、目錄與環境區塊沿用 kernel32／userenv；配置給呼叫者的緩衝區一律經 LocalAlloc，由呼叫者 LocalFree。
// 沙盒沒有叢集服務（clusapi 的 OpenCluster 回 RPC_S_SERVER_UNAVAILABLE），因此叢集資料庫機碼、HRESOURCE、HCLUSTER 都不可能有效：
// 需要讀寫叢集資料庫或資源的入口回 ERROR_INVALID_HANDLE，以名稱開啟本機叢集的入口回 RPC_S_SERVER_UNAVAILABLE。
// 設定類入口先完成屬性清單驗證（錯誤依驗證結果回報），只有實際需要寫入叢集資料庫時才回 ERROR_INVALID_HANDLE；
// 只含 RESUTIL_PROPITEM_IN_MEMORY 屬性的設定不寫入資料庫，照常成功。
namespace resutils {
constexpr std::uint32_t file_not_found=2,invalid_handle=6,not_enough_memory=8,invalid_data=13,invalid_parameter=87,insufficient_buffer=122,
    bad_arguments=160,already_exists=183,more_data=234,noaccess=998,service_already_running=1056,service_disabled=1058,
    service_cannot_accept_control=1061,service_not_active=1062,service_never_started=1077,timeout=1460,server_unavailable=1722;
constexpr std::uint32_t syntax_name=0x00040003U; // CLUSPROP_SYNTAX_NAME
// CLUSPROP_FORMAT_*
constexpr std::uint32_t binary=1,dword=2,sz=3,expand_sz=4,multi_sz=5,ularge=6,long_value=7,expanded_sz=8,large=10,word=11,filetime=12;
// RESUTIL_PROPITEM_*
constexpr std::uint32_t read_only=1,signed_range=4,in_memory=8;
constexpr std::size_t text_limit=16U*1024U*1024U;
constexpr std::uint32_t list_value(std::uint32_t format){return 0x00010000U|format;} // CLUSPROP_TYPE_LIST_VALUE << 16 | 格式
constexpr std::uint64_t padded(std::uint64_t size){return (size+3U)&~std::uint64_t{3};} // ALIGN_CLUSPROP
struct Value {
    std::uint32_t syntax{},length{};std::uint64_t data{};
    std::uint32_t format() const{return syntax&0xffffU;}
    bool list() const{return (syntax>>16)==1;}
};
struct Property {std::u16string name;std::vector<Value> values;};
struct Parsed {std::uint32_t error{};std::vector<Property> properties;};
std::uint32_t load32(const GuestMemory& memory,std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));}
std::u16string folded(std::u16string text){for(auto& c:text)c=unicode_case_unit(c,false);return text;}
// 以位元組計長度的 UTF-16 字串值：長度須為偶數、至少一個碼元且最後一個碼元是 NUL；取到第一個 NUL 為止。
std::optional<std::u16string> string_value(const GuestMemory& memory,const Value& value){
    if(value.length<2 || value.length%2)return std::nullopt;
    auto text=read_utf16_counted(memory,GuestAddress{value.data},value.length/2);
    if(text.back()!=0)return std::nullopt;
    text.resize(text.find(u'\0'));return text;
}
// 屬性清單：DWORD 屬性數，之後每個屬性是 CLUSPROP_SYNTAX_NAME 名稱、一個以上的 LIST_VALUE 值與 ENDMARK（4 位元組 0）；
// 名稱與值資料都補齊到 4 位元組。超出 cb 回 ERROR_INSUFFICIENT_BUFFER，結構不符回 ERROR_INVALID_DATA。
Parsed parse(const GuestMemory& memory,std::uint64_t list,std::uint64_t size){
    Parsed out;
    const auto fail=[&](std::uint32_t error){out.error=error;out.properties.clear();return out;};
    if(!list)return fail(invalid_data);
    std::uint64_t at=0;
    const auto room=[&](std::uint64_t bytes){return at<=size && bytes<=size-at;};
    if(!room(4))return fail(insufficient_buffer);
    const auto count=load32(memory,list);at=4;
    for(std::uint32_t index=0;index<count;++index){
        if(!room(8))return fail(insufficient_buffer);
        const auto syntax=load32(memory,list+at),length=load32(memory,list+at+4);
        if(syntax!=syntax_name || length<2 || length%2)return fail(invalid_data);
        if(!room(8+padded(length)))return fail(insufficient_buffer);
        Property property;
        const auto name=string_value(memory,Value{syntax,length,list+at+8});
        if(!name || name->empty())return fail(invalid_data);
        property.name=*name;at+=8+padded(length);
        for(;;){
            if(!room(4))return fail(insufficient_buffer);
            const auto value_syntax=load32(memory,list+at);
            if(!value_syntax){at+=4;break;}
            if((value_syntax>>16)!=1)return fail(invalid_data); // 屬性清單的值都是 CLUSPROP_TYPE_LIST_VALUE；其他型別表示少了 ENDMARK
            if(!room(8))return fail(insufficient_buffer);
            const auto value_length=load32(memory,list+at+4);
            if(!room(8+padded(value_length)))return fail(insufficient_buffer);
            property.values.push_back({value_syntax,value_length,list+at+8});
            at+=8+padded(value_length);
        }
        if(property.values.empty())return fail(invalid_data);
        out.properties.push_back(std::move(property));
    }
    return out;
}
struct Item {std::u16string name;std::uint32_t format{},minimum{},maximum{},flags{},offset{};std::uint64_t defaults{};};
// RESUTIL_PROPERTY_ITEM 表以 Name 為 NULL 的項目結尾；x64 每項 48 位元組（Name 0、KeyName 8、Format 16、預設值聯集 24、
// Minimum 32、Maximum 36、Flags 40、Offset 44），x86 每項 32 位元組（依序每欄 4 位元組）。
std::vector<Item> table(const GuestMemory& memory,std::uint64_t at,bool x86){
    std::vector<Item> items;if(!at)return items;
    const unsigned unit=x86?4U:8U,stride=x86?32U:48U;const auto bits=static_cast<std::uint8_t>(unit*8);
    for(std::uint64_t p=at;;p+=stride){
        const auto name=memory.load(GuestAddress{p},bits);if(!name)break;
        if(items.size()>=65536)throw std::invalid_argument("屬性表沒有結尾");
        Item item;item.name=read_utf16(memory,GuestAddress{name},32767);
        item.format=load32(memory,p+2*unit);item.defaults=memory.load(GuestAddress{p+(x86?12U:24U)},bits);
        item.minimum=load32(memory,p+(x86?16U:32U));item.maximum=load32(memory,p+(x86?20U:36U));
        item.flags=load32(memory,p+(x86?24U:40U));item.offset=load32(memory,p+(x86?28U:44U));
        items.push_back(std::move(item));
    }
    return items;
}
const Item* find(const std::vector<Item>& items,const std::u16string& name){
    const auto key=folded(name);for(const auto& item:items)if(folded(item.name)==key)return &item;return nullptr;
}
bool pointer_format(std::uint32_t format){return format==sz || format==expand_sz || format==multi_sz || format==binary;}
// 參數區塊中直接存放的值大小；字串類（指標）與不支援的格式為 0。
unsigned scalar_size(std::uint32_t format){return format==dword || format==long_value?4U:format==large || format==ularge || format==filetime?8U:0U;}
// 產生屬性清單（以位元組組裝，最後一次寫回客體）。
struct Builder {
    std::vector<std::uint8_t> bytes=std::vector<std::uint8_t>(4);std::uint32_t count{};
    void word32(std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(8*i)));}
    void value(std::uint32_t syntax,std::span<const std::uint8_t> data){
        if(data.size()>64U*1024U*1024U || bytes.size()>256U*1024U*1024U)throw std::bad_alloc();
        word32(syntax);word32(static_cast<std::uint32_t>(data.size()));bytes.insert(bytes.end(),data.begin(),data.end());bytes.resize(padded(bytes.size()));
    }
    void name(std::u16string_view text){value(syntax_name,utf16_bytes(text));++count;}
    void end(){word32(0);}
    std::vector<std::uint8_t> finish(){for(unsigned i=0;i<4;++i)bytes[i]=static_cast<std::uint8_t>(count>>(8*i));return bytes;}
};
} // namespace resutils

std::optional<std::uint32_t> WindowsServices::invoke_resutils(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    using namespace resutils;
    const auto name=service.symbol;
    if(service_callback::completed(this,threads_.current,name,state))
        return nested_continuation(state,memory,name,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
            throw HostCallFault("resutils 續行不應重新建立");
        });
    const WindowsCall arg(state,memory,service);
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    // 回傳指標／BOOL／void 的入口以 0 表示失敗並設定最後錯誤；其餘入口直接回錯誤碼。
    static constexpr std::string_view handle_results[]{"ClusWorkerCheckTerminate","ClusWorkerTerminate","ResUtilDupString","ResUtilExpandEnvironmentStrings",
        "ResUtilFreeParameterBlock","ResUtilGetEnvironmentWithNetName","ResUtilGetResourceDependency","ResUtilGetResourceDependencyByClass",
        "ResUtilGetResourceDependencyByName","ResUtilGetResourceNameDependency","ResUtilGetSzValue","ResUtilIsPathValid","ResUtilIsResourceClassEqual",
        "ResUtilResourceTypesEqual","ResUtilResourcesEqual"};
    const bool handle_result=std::find(std::begin(handle_results),std::end(handle_results),name)!=std::end(handle_results);
    const auto fail=[&](std::uint32_t error){if(!handle_result)return finish(error);last_error_=error;return finish(0);};
    const auto pointer=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto store32=[&](std::uint64_t at,std::uint32_t value){memory.store(GuestAddress{at},32,value);};
    const auto store_pointer=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto local_alloc=[&](std::uint64_t size)->std::uint64_t{
        if(size>UINT32_MAX){last_error_=not_enough_memory;return 0;}
        return nested_service(state,memory,"kernel32.dll","LocalAlloc",{0x40,std::max<std::uint64_t>(size,1)}); // LPTR
    };
    const auto local_bytes=[&](std::span<const std::uint8_t> data)->std::uint64_t{
        const auto block=local_alloc(data.size());if(block && !data.empty())memory.write(GuestAddress{block},data);return block;};
    const auto local_text=[&](std::u16string_view text){return local_bytes(utf16_bytes(text));};
    const auto local_free=[&](std::uint64_t block){if(block)(void)nested_service(state,memory,"kernel32.dll","LocalFree",{block});};
    const auto guest_bytes=[&](std::uint64_t at,std::uint64_t size){
        if(size>256U*1024U*1024U)throw std::bad_alloc();
        std::vector<std::uint8_t> data(static_cast<std::size_t>(size));if(size)memory.read(GuestAddress{at},data);return data;};
    const auto read_text=[&](std::uint64_t at){return read_utf16(memory,GuestAddress{at},text_limit);};
    // 沿用 kernel32 ExpandEnvironmentStringsW 的展開語義；回傳展開後文字（不含 NUL），失敗時為 nullopt 並保留最後錯誤。
    const auto expand=[&](std::uint64_t source)->std::optional<std::u16string>{
        const auto needed=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","ExpandEnvironmentStringsW",{source,0,0}));
        if(!needed)return std::nullopt;
        GuestScratch scratch(*this,memory,state);const auto buffer=scratch.allocate(std::size_t{needed}*2);
        if(!buffer){last_error_=not_enough_memory;return std::nullopt;}
        const auto written=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","ExpandEnvironmentStringsW",{source,buffer,needed}));
        if(!written || written>needed)return std::nullopt;
        return read_utf16(memory,GuestAddress{buffer},needed);
    };
    const auto error_or=[&](std::uint32_t fallback){return last_error_?static_cast<std::uint32_t>(last_error_):fallback;};
    // 依屬性表項目驗證一個值（格式、長度與範圍）；不符回 ERROR_INVALID_PARAMETER。
    // Minimum 與 Maximum 同為 0 表示不限制範圍；有 RESUTIL_PROPITEM_SIGNED 或 LONG 格式時以有號數比較。
    const auto check=[&](const Item& item,const Value& value)->std::uint32_t{
        if(!value.list())return invalid_parameter;
        const auto format=value.format();
        switch(item.format){
        case dword: case long_value:{
            if(format!=item.format || value.length!=4)return invalid_parameter;
            if(!item.minimum && !item.maximum)return 0;
            const auto v=load32(memory,value.data);
            if(item.format==long_value || (item.flags&signed_range)){
                const auto s=static_cast<std::int32_t>(v);
                return s<static_cast<std::int32_t>(item.minimum) || s>static_cast<std::int32_t>(item.maximum)?invalid_parameter:0U;
            }
            return v<item.minimum || v>item.maximum?invalid_parameter:0U;
        }
        case sz: case expand_sz: return (format==sz || format==expand_sz) && string_value(memory,value)?0U:invalid_parameter;
        case multi_sz: return format==multi_sz && !(value.length%2)?0U:invalid_parameter;
        case binary: return format==binary?0U:invalid_parameter;
        case large: case ularge:{
            if(format!=item.format || value.length!=8)return invalid_parameter;
            if(!item.defaults)return 0;
            // RESUTIL_(U)LARGEINT_DATA：Default、Minimum、Maximum。
            const auto minimum=memory.load(GuestAddress{item.defaults+8},64),maximum=memory.load(GuestAddress{item.defaults+16},64);
            if(!minimum && !maximum)return 0;
            const auto v=memory.load(GuestAddress{value.data},64);
            if(item.format==large)
                return static_cast<std::int64_t>(v)<static_cast<std::int64_t>(minimum) || static_cast<std::int64_t>(v)>static_cast<std::int64_t>(maximum)?invalid_parameter:0U;
            return v<minimum || v>maximum?invalid_parameter:0U;
        }
        case filetime: return format==filetime && value.length==8?0U:invalid_parameter;
        default: return invalid_parameter;
        }
    };
    // 把驗證過的值寫入參數區塊：字串／多字串／二進位以 LocalAlloc 配置新複本；參數區塊的指標歸該區塊擁有（ResUtilFreeParameterBlock 釋放），
    // 值改變時先 LocalFree 舊值再寫入新指標，與舊值相同時沿用舊指標。其餘直接寫入。
    const auto store_value=[&](const Item& item,const Value& value,std::uint64_t block)->std::uint32_t{
        const auto at=block+item.offset;
        if(const auto size=scalar_size(item.format)){
            memory.store(GuestAddress{at},static_cast<std::uint8_t>(size*8),memory.load(GuestAddress{value.data},static_cast<std::uint8_t>(size*8)));return 0;}
        const auto old=pointer(at);
        if(item.format==sz || item.format==expand_sz){
            const auto text=*string_value(memory,value);
            if(old && read_text(old)==text)return 0;
            const auto copy=local_text(text);if(!copy)return not_enough_memory;local_free(old);store_pointer(at,copy);return 0;
        }
        // MULTI_SZ／BINARY：指標之後是 DWORD 大小。
        const auto data=guest_bytes(value.data,value.length);
        const auto old_size=load32(memory,at+unit);
        if(old && old_size==data.size() && guest_bytes(old,old_size)==data)return 0;
        const auto copy=local_bytes(data);if(!copy)return not_enough_memory;local_free(old);store_pointer(at,copy);store32(at+unit,value.length);return 0;
    };
    // bForceWrite 為 FALSE 時判斷是否需要寫入：清單中的值與參數區塊現值相同（字串比較內容、多字串／二進位比較大小與位元組）。
    const auto same_value=[&](const Item& item,const Value& value,std::uint64_t block)->bool{
        const auto at=block+item.offset;
        if(const auto size=scalar_size(item.format))
            return value.length==size && memory.load(GuestAddress{value.data},static_cast<std::uint8_t>(size*8))==memory.load(GuestAddress{at},static_cast<std::uint8_t>(size*8));
        const auto old=pointer(at);if(!old)return false;
        if(item.format==sz || item.format==expand_sz){const auto text=string_value(memory,value);return text && read_text(old)==*text;}
        return load32(memory,at+unit)==value.length && guest_bytes(old,value.length)==guest_bytes(value.data,value.length);
    };
    // 兩個參數區塊的同一項目是否相同（ResUtilSetPropertyParameterBlockEx 的 bForceWrite 為 FALSE 時比較 pInParams 與 pOutParams）。
    const auto same_field=[&](const Item& item,std::uint64_t in,std::uint64_t out)->bool{
        const auto from=in+item.offset,to=out+item.offset;
        if(const auto size=scalar_size(item.format))
            return memory.load(GuestAddress{from},static_cast<std::uint8_t>(size*8))==memory.load(GuestAddress{to},static_cast<std::uint8_t>(size*8));
        if(!pointer_format(item.format))return false;
        const auto a=pointer(from),b=pointer(to);
        if(item.format==sz || item.format==expand_sz){if(!a || !b)return a==b;return a==b || read_text(a)==read_text(b);}
        const auto size=load32(memory,from+unit);if(size!=load32(memory,to+unit))return false;
        if(!a || !b)return a==b;
        return a==b || guest_bytes(a,size)==guest_bytes(b,size);
    };
    // ResUtilVerifyPropertyTable 的規則：依名稱（不分大小寫）對應屬性表；未知屬性只有在允許時略過，唯讀屬性不可設定；
    // 屬性有多個值（例如 EXPAND_SZ 後附 EXPANDED_SZ）時取第一個值。
    const auto verify=[&](const std::vector<Item>& items,bool allow_unknown,const Parsed& parsed,std::uint64_t block)->std::uint32_t{
        for(const auto& property:parsed.properties){
            const auto* item=find(items,property.name);
            if(!item){if(allow_unknown)continue;return invalid_parameter;}
            if(item->flags&read_only)return invalid_parameter;
            if(const auto error=check(*item,property.values.front()))return error;
            if(block)if(const auto error=store_value(*item,property.values.front(),block))return error;
        }
        return 0;
    };
    // 私有屬性清單可寫入的格式與長度。
    const auto check_private=[&](const Parsed& parsed)->std::uint32_t{
        for(const auto& property:parsed.properties){
            const auto& value=property.values.front();
            switch(value.format()){
            case dword: case long_value: if(value.length!=4)return invalid_parameter;break;
            case large: case ularge: case filetime: if(value.length!=8)return invalid_parameter;break;
            case sz: case expand_sz: if(!string_value(memory,value))return invalid_parameter;break;
            case multi_sz: if(value.length%2)return invalid_parameter;break;
            case binary: break;
            default: return invalid_parameter;
            }
        }
        return 0;
    };
    // 依屬性表把參數區塊的一個項目從 in 複製到 out；always 為 false 時，字串類內容與 out 原值相同就沿用原指標，
    // 不同時先 LocalFree out 的舊值（out 擁有其指標）；always 為 true（ResUtilDupParameterBlock）時 out 尚未持有任何指標。
    const auto copy_item=[&](const Item& item,std::uint64_t in,std::uint64_t out,bool always)->std::uint32_t{
        const auto from=in+item.offset,to=out+item.offset;
        if(const auto size=scalar_size(item.format)){
            memory.store(GuestAddress{to},static_cast<std::uint8_t>(size*8),memory.load(GuestAddress{from},static_cast<std::uint8_t>(size*8)));return 0;}
        if(!pointer_format(item.format))return invalid_parameter;
        const auto source=pointer(from);
        if(item.format==sz || item.format==expand_sz){
            const auto old=always?0:pointer(to);
            if(!source){local_free(old);store_pointer(to,0);return 0;}
            const auto text=read_text(source);
            if(old && read_text(old)==text)return 0;
            const auto copy=local_text(text);if(!copy)return not_enough_memory;local_free(old);store_pointer(to,copy);return 0;
        }
        const auto size=load32(memory,from+unit);
        const auto old=always?0:pointer(to);
        if(!source){local_free(old);store_pointer(to,0);store32(to+unit,0);return 0;}
        const auto data=guest_bytes(source,size);
        if(old && load32(memory,to+unit)==size && guest_bytes(old,size)==data)return 0;
        const auto copy=local_bytes(data);if(!copy)return not_enough_memory;local_free(old);store_pointer(to,copy);store32(to+unit,size);return 0;
    };
    // 輸出緩衝區協定：成功時 *pcbBytesReturned＝使用量、*pcbRequired＝0；不足時回 ERROR_MORE_DATA 並以 *pcbRequired 回報需求。
    const auto sized_output=[&](const std::vector<std::uint8_t>& bytes,std::uint64_t out,std::uint32_t capacity,std::uint64_t returned,std::uint64_t required)->std::uint32_t{
        store32(returned,0);store32(required,0);
        if(bytes.size()>UINT32_MAX)return not_enough_memory;
        if(!out || bytes.size()>capacity){store32(required,static_cast<std::uint32_t>(bytes.size()));return more_data;}
        memory.write(GuestAddress{out},bytes);store32(returned,static_cast<std::uint32_t>(bytes.size()));return 0;
    };
    // 服務控制：在續行中以客體呼叫 advapi32 的 SCM 入口（StartServiceW 等可能需要等待服務程序回應）。
    static constexpr std::string_view service_entries[]{"ResUtilStartResourceService","ResUtilStopResourceService","ResUtilStopService",
        "ResUtilVerifyResourceService","ResUtilVerifyService","ResUtilSetResourceServiceStartParameters","ResUtilTerminateServiceProcessFromResDll"};
    if(std::find(std::begin(service_entries),std::end(service_entries),name)!=std::end(service_entries))
        return nested_continuation(state,memory,name,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            using namespace resutils;
            const WindowsCall call(s,m,service);const auto symbol=service.symbol;
            const auto done=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto width=static_cast<std::uint8_t>(x86_?32:64);
            std::vector<std::uint64_t> blocks;
            struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} release{*this,m,s,blocks};
            const auto scratch=[&](std::size_t size)->std::uint64_t{
                const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};
                m.fill(GuestAddress{block},0,std::max<std::size_t>(size,1));blocks.push_back(block);return block;};
            const auto api=[&](std::string_view dll,std::string_view entry,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
                co_return co_await service_callback::call_value(resolve(dll,entry).value,std::move(arguments));};
            const auto last_error=[&]()->service_callback::Task<std::uint32_t>{
                const auto code=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));co_return code?code:invalid_parameter;};
            try{
                if(symbol=="ResUtilTerminateServiceProcessFromResDll"){
                    // (dwServicePid, bOffline, pdwResourceState, pfnLogEvent, hResourceHandle)：以 PROCESS_TERMINATE 開啟並結束服務程序（結束碼 ERROR_PROCESS_ABORTED）；
                    // 成功時資源狀態為 ClusterResourceOffline（bOffline）或 ClusterResourceFailed。不呼叫記錄回呼。以客體呼叫進行：
                    // 目標是本程序時 TerminateProcess 不會返回，程序照常以 1067 結束。
                    const auto process=co_await api("kernel32.dll","OpenProcess",{1,0,static_cast<std::uint32_t>(call(0))});
                    if(!process)co_return done(co_await last_error());
                    const bool terminated=static_cast<std::uint32_t>(co_await api("kernel32.dll","TerminateProcess",{process,1067}))!=0;
                    const auto error=terminated?0U:co_await last_error();
                    (void)co_await api("kernel32.dll","CloseHandle",{process});
                    if(!terminated)co_return done(error);
                    if(call(2))m.store(GuestAddress{call(2)},32,static_cast<std::uint32_t>(call(1))?3U:4U);
                    co_return done(0);
                }
                const auto status=scratch(28); // SERVICE_STATUS：dwCurrentState 在位移 4、dwWin32ExitCode 在 12
                const auto query=[&](std::uint64_t handle)->service_callback::Task<std::optional<std::uint32_t>>{
                    if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","QueryServiceStatus",{handle,status})))co_return std::nullopt;
                    co_return static_cast<std::uint32_t>(m.load(GuestAddress{status+4},32));
                };
                // 送出 SERVICE_CONTROL_STOP 並等到 STOPPED（每 100 ms 查詢、最多 30 秒，逾時回 ERROR_TIMEOUT）；
                // 服務沒有在執行（ERROR_SERVICE_NOT_ACTIVE）視為已停止，已在停止中（ERROR_SERVICE_CANNOT_ACCEPT_CTRL 且狀態為 STOP_PENDING）繼續等待。
                const auto stop=[&](std::uint64_t handle)->service_callback::Task<std::uint32_t>{
                    if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","ControlService",{handle,1,status}))){
                        const auto code=co_await last_error();
                        if(code==service_not_active)co_return 0U;
                        if(code!=service_cannot_accept_control)co_return code;
                        const auto current=co_await query(handle);
                        if(!current)co_return co_await last_error();
                        if(*current!=1 && *current!=3)co_return code;
                    }
                    for(unsigned waited=0;;waited+=100){
                        const auto current=co_await query(handle);
                        if(!current)co_return co_await last_error();
                        if(*current==1)co_return 0U;
                        if(waited>=30000)co_return timeout;
                        (void)co_await api("kernel32.dll","Sleep",{100});
                    }
                };
                const auto close=[&](std::uint64_t handle)->service_callback::Task<std::uint64_t>{co_return handle?co_await api("advapi32.dll","CloseServiceHandle",{handle}):0;};
                if(symbol=="ResUtilStartResourceService"){
                    // (pszServiceName, phServiceHandle)：啟動服務並等到離開啟動中狀態（每 100 ms 查詢、最多 120 秒）；已在執行視為成功。
                    // 服務停止時回服務的 dwWin32ExitCode（沒有時為 ERROR_SERVICE_NEVER_STARTED）；成功且有 phServiceHandle 時交回服務 handle。
                    if(call(1))m.store(GuestAddress{call(1)},width,0);
                    if(!call(0))co_return done(invalid_parameter);
                    const auto manager=co_await api("advapi32.dll","OpenSCManagerW",{0,0,1}); // SC_MANAGER_CONNECT
                    if(!manager)co_return done(co_await last_error());
                    const auto handle=co_await api("advapi32.dll","OpenServiceW",{manager,call(0),0x34}); // SERVICE_START｜SERVICE_STOP｜SERVICE_QUERY_STATUS
                    std::uint32_t result=0;
                    if(!handle)result=co_await last_error();
                    else if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","StartServiceW",{handle,0,0}))){
                        const auto code=co_await last_error();if(code!=service_already_running)result=code;
                    }
                    for(unsigned waited=0;handle && !result;waited+=100){
                        const auto current=co_await query(handle);
                        if(!current){result=co_await last_error();break;}
                        if(*current==4)break; // SERVICE_RUNNING
                        if(*current==1){const auto exit=static_cast<std::uint32_t>(m.load(GuestAddress{status+12},32));result=exit?exit:service_never_started;break;}
                        if(*current==7){result=service_not_active;break;} // SERVICE_PAUSED
                        if(waited>=120000){result=timeout;break;}
                        (void)co_await api("kernel32.dll","Sleep",{100});
                    }
                    if(handle && !result && call(1))m.store(GuestAddress{call(1)},width,handle);
                    else (void)co_await close(handle);
                    (void)co_await close(manager);
                    co_return done(result);
                }
                if(symbol=="ResUtilStopResourceService" || symbol=="ResUtilStopService"){
                    // StopResourceService (pszServiceName)：自行開啟並關閉 handle；StopService (hServiceHandle)：使用呼叫者的 handle，不關閉。
                    if(symbol=="ResUtilStopService")co_return done(co_await stop(call(0)));
                    if(!call(0))co_return done(invalid_parameter);
                    const auto manager=co_await api("advapi32.dll","OpenSCManagerW",{0,0,1});
                    if(!manager)co_return done(co_await last_error());
                    const auto handle=co_await api("advapi32.dll","OpenServiceW",{manager,call(0),0x24}); // SERVICE_STOP｜SERVICE_QUERY_STATUS
                    const auto result=handle?co_await stop(handle):co_await last_error();
                    (void)co_await close(handle);(void)co_await close(manager);
                    co_return done(result);
                }
                if(symbol=="ResUtilVerifyResourceService" || symbol=="ResUtilVerifyService"){
                    // 執行中或啟動中視為存活，其他狀態回 ERROR_SERVICE_NOT_ACTIVE。
                    const bool by_name=symbol=="ResUtilVerifyResourceService";
                    std::uint64_t manager=0,handle=call(0);std::uint32_t result=0;
                    if(by_name){
                        if(!call(0))co_return done(invalid_parameter);
                        manager=co_await api("advapi32.dll","OpenSCManagerW",{0,0,1});
                        if(!manager)co_return done(co_await last_error());
                        handle=co_await api("advapi32.dll","OpenServiceW",{manager,call(0),4}); // SERVICE_QUERY_STATUS
                        if(!handle)result=co_await last_error();
                    }
                    if(!result){
                        const auto current=co_await query(handle);
                        if(!current)result=co_await last_error();
                        else if(*current!=4 && *current!=2)result=service_not_active;
                    }
                    if(by_name){(void)co_await close(handle);(void)co_await close(manager);}
                    co_return done(result);
                }
                // ResUtilSetResourceServiceStartParameters (pszServiceName, schSCMHandle, phService, pfnLogEvent, hResourceHandle)：
                // 由叢集負責啟停服務：停用的服務回 ERROR_SERVICE_DISABLED；其餘改為手動啟動並清除失敗動作，交回服務 handle。
                if(!call(0) || !call(2))co_return done(invalid_parameter);
                m.store(GuestAddress{call(2)},width,0);
                // 固定大小的暫存區先配置，取得服務 handle 之後配置失敗不會丟出例外（catch 中不能以客體呼叫關閉 handle）。
                const auto needed_at=scratch(4),actions=scratch(x86_?20U:40U),empty=scratch(8);
                m.store(GuestAddress{actions+(x86_?16U:32U)},width,empty);
                const auto handle=co_await api("advapi32.dll","OpenServiceW",{call(1),call(0),0x37}); // QUERY_CONFIG｜CHANGE_CONFIG｜QUERY_STATUS｜START｜STOP
                if(!handle)co_return done(co_await last_error());
                std::uint32_t result=0;
                (void)co_await api("advapi32.dll","QueryServiceConfigW",{handle,0,0,needed_at});
                const auto size=std::max<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{needed_at},32)),x86_?36U:64U);
                auto config=allocate_heap(m,size);
                if(config){m.fill(GuestAddress{config},0,size);blocks.push_back(config);}
                if(!config)result=not_enough_memory;
                else if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","QueryServiceConfigW",{handle,config,size,needed_at})))result=co_await last_error();
                else if(m.load(GuestAddress{config+4},32)==4)result=service_disabled; // dwStartType＝SERVICE_DISABLED
                else if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","ChangeServiceConfigW",{handle,0xffffffffU,3,0xffffffffU,0,0,0,0,0,0,0})))
                    result=co_await last_error(); // SERVICE_DEMAND_START，其餘 SERVICE_NO_CHANGE
                else{
                    // SERVICE_FAILURE_ACTIONSW：cActions 為 0 且 lpsaActions 不是 NULL 時刪除失敗動作；這一步失敗不影響結果。
                    (void)co_await api("advapi32.dll","ChangeServiceConfig2W",{handle,2,actions});
                }
                if(result){(void)co_await close(handle);co_return done(result);}
                m.store(GuestAddress{call(2)},width,handle);
                co_return done(0);
            }catch(const MemoryFault&){co_return done(noaccess);}
            catch(const std::bad_alloc&){co_return done(not_enough_memory);}
        });
    try{
        if(name=="ClusWorkerCreate"){
            // (lpWorker, lpStartAddress, lpParameter)：Terminate 清為 FALSE，建立執行 lpStartAddress(lpWorker, lpParameter) 的客體執行緒。
            const auto worker=arg(0),entry=arg(1),parameter=arg(2);
            if(!worker || !entry)return finish(invalid_parameter);
            memory.check(GuestAddress{worker},2*unit,Access::Write);
            store_pointer(worker,0);store32(worker+unit,0);
            const auto handle=create_guest_thread(state,memory,entry,worker,0,0);
            if(!handle)return finish(error_or(not_enough_memory));
            // 新執行緒在本服務返回前不會開始執行；補上第二個參數（x64 RDX；x86 stdcall 堆疊 [返回位址][lpWorker][lpParameter]）。
            auto& child=threads_.items.at(thread_id(handle));
            if(x86_){
                const auto top=child.context.reg(Gpr::Rsp)+8;
                const auto return_site=memory.load(GuestAddress{top-8},32);
                memory.store(GuestAddress{top-12},32,return_site);memory.store(GuestAddress{top-8},32,worker);memory.store(GuestAddress{top-4},32,parameter);
                child.context.reg(Gpr::Rsp)=top-12;
            }else child.context.reg(Gpr::Rdx)=parameter;
            store_pointer(worker,handle);
            return finish(0);
        }
        if(name=="ClusWorkerCheckTerminate")return finish(arg(0)?load32(memory,arg(0)+unit):0U); // (lpWorker)：回傳 Terminate
        if(name=="ClusWorkerTerminate"){
            // (lpWorker)：設定 Terminate 後等待工作執行緒結束、關閉 handle 並清除 hThread；由工作執行緒自己呼叫時不等待自己。
            const auto worker=arg(0);if(!worker)return finish(0);
            const auto handle=pointer(worker);
            if(!handle || handle==(x86_?0xffffffffULL:~0ULL))return finish(0);
            store32(worker+unit,1);
            std::uint64_t id=0;try{id=thread_id(handle);}catch(const std::exception&){}
            if(id && id==threads_.current)return finish(0);
            return nested_continuation(state,memory,name,[this,service,worker,handle](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);
                (void)co_await service_callback::call_value(resolve("kernel32.dll","WaitForSingleObject").value,{handle,0xffffffffU});
                (void)nested_service(s,m,"kernel32.dll","CloseHandle",{handle});
                m.store(GuestAddress{worker},static_cast<std::uint8_t>(x86_?32:64),0);
                call.return_to(s,0);co_return std::optional<std::uint32_t>{};
            });
        }
        if(name.starts_with("ResUtilFind") && name.ends_with("Property") && name!="ResUtilFindDependentDiskResourceDriveLetter"){
            // (pPropertyList, cbPropertyListSize, pszPropertyName, 輸出…)：依名稱（不分大小寫）找屬性並取第一個值；找不到回 ERROR_FILE_NOT_FOUND，
            // 格式不符回 ERROR_INVALID_DATA。字串、多字串與二進位值以 LocalAlloc 複製給呼叫者（輸出指標為 NULL 時只確認存在）。
            if(!arg(2))return finish(invalid_parameter);
            const auto parsed=parse(memory,arg(0),static_cast<std::uint32_t>(arg(1)));if(parsed.error)return finish(parsed.error);
            const auto key=folded(read_text(arg(2)));
            const Property* found=nullptr;for(const auto& property:parsed.properties)if(folded(property.name)==key){found=&property;break;}
            if(!found)return finish(file_not_found);
            const auto& value=found->values.front();const auto format=value.format();
            if(name=="ResUtilFindDwordProperty" || name=="ResUtilFindLongProperty"){
                if(format!=(name=="ResUtilFindDwordProperty"?dword:long_value) || value.length!=4)return finish(invalid_data);
                if(arg(3))store32(arg(3),load32(memory,value.data));
                return finish(0);
            }
            if(name=="ResUtilFindBinaryProperty" || name=="ResUtilFindMultiSzProperty"){
                const bool multi=name=="ResUtilFindMultiSzProperty";
                if(format!=(multi?multi_sz:binary) || (multi && value.length%2))return finish(invalid_data);
                if(arg(3)){const auto copy=local_bytes(guest_bytes(value.data,value.length));if(!copy)return finish(not_enough_memory);store_pointer(arg(3),copy);}
                if(arg(4))store32(arg(4),value.length);
                return finish(0);
            }
            std::u16string text;
            if(name=="ResUtilFindExpandedSzProperty"){
                // 優先取屬性附帶的 EXPANDED_SZ 值；沒有時展開第一個字串值。
                const auto expanded=std::find_if(found->values.begin(),found->values.end(),[](const Value& v){return v.format()==expanded_sz;});
                if(expanded!=found->values.end()){const auto s=string_value(memory,*expanded);if(!s)return finish(invalid_data);text=*s;}
                else{
                    if((format!=sz && format!=expand_sz) || !string_value(memory,value))return finish(invalid_data);
                    const auto s=expand(value.data);if(!s)return finish(error_or(not_enough_memory));text=*s;
                }
            }else{
                const bool expand_only=name=="ResUtilFindExpandSzProperty";
                if(expand_only?format!=expand_sz:(format!=sz && format!=expand_sz && format!=expanded_sz))return finish(invalid_data);
                const auto s=string_value(memory,value);if(!s)return finish(invalid_data);text=*s;
            }
            if(arg(3)){const auto copy=local_text(text);if(!copy)return finish(not_enough_memory);store_pointer(arg(3),copy);}
            return finish(0);
        }
        if(name=="ResUtilGetSzProperty" || name=="ResUtilGetMultiSzProperty" || name=="ResUtilGetBinaryProperty" || name=="ResUtilGetDwordProperty"){
            // Sz (ppszOutValue, pValueStruct, pszOldValue, ppPropertyList, pcbPropertyListSize)；
            // MultiSz／Binary (輸出指標, pcbOutValueSize, pValueStruct, 舊值, cbOldValueSize, ppPropertyList, pcbPropertyListSize)；
            // Dword (pdwOutValue, pValueStruct, dwOldValue, dwMinimum, dwMaximum, ppPropertyList, pcbPropertyListSize)。
            // 驗證 pValueStruct 後取值（字串類與舊值相同時不配置、不改寫輸出），再把清單指標與剩餘大小前移一個值（CLUSPROP_VALUE 加補齊後的資料）。
            const bool is_sz=name=="ResUtilGetSzProperty",is_dword=name=="ResUtilGetDwordProperty";
            const auto value_at=arg(is_sz || is_dword?1:2),list_at=arg(is_sz?3:5),size_at=arg(is_sz?4:6);
            if(!arg(0) || !value_at || !list_at || !size_at)return finish(invalid_parameter);
            const Value value{load32(memory,value_at),load32(memory,value_at+4),value_at+8};
            const auto advance=8+padded(value.length);const auto remaining=load32(memory,size_at);
            if(remaining<advance)return finish(invalid_parameter);
            if(is_dword){
                if(value.syntax!=list_value(dword) || value.length!=4)return finish(invalid_parameter);
                const auto v=load32(memory,value.data);const auto minimum=static_cast<std::uint32_t>(arg(3)),maximum=static_cast<std::uint32_t>(arg(4));
                if((minimum || maximum) && (v<minimum || v>maximum))return finish(invalid_parameter);
                store32(arg(0),v);
            }else if(is_sz){
                if(!value.list() || (value.format()!=sz && value.format()!=expand_sz))return finish(invalid_parameter);
                const auto text=string_value(memory,value);if(!text)return finish(invalid_parameter);
                if(!arg(2) || read_text(arg(2))!=*text){const auto copy=local_text(*text);if(!copy)return finish(not_enough_memory);store_pointer(arg(0),copy);}
            }else{
                const bool multi=name=="ResUtilGetMultiSzProperty";
                if(!value.list() || value.format()!=(multi?multi_sz:binary) || (multi && value.length%2) || !arg(1))return finish(invalid_parameter);
                const auto data=guest_bytes(value.data,value.length);const auto old_size=static_cast<std::uint32_t>(arg(4));
                if(!arg(3) || old_size!=data.size() || guest_bytes(arg(3),old_size)!=data){
                    const auto copy=local_bytes(data);if(!copy)return finish(not_enough_memory);store_pointer(arg(0),copy);store32(arg(1),value.length);
                }
            }
            store_pointer(list_at,pointer(list_at)+advance);store32(size_at,remaining-static_cast<std::uint32_t>(advance));
            return finish(0);
        }
        if(name=="ResUtilEnumProperties"){
            // (pPropertyTable, pszOutProperties, cbOutPropertiesSize, pcbBytesReturned, pcbRequired)：屬性名稱組成的 MULTI_SZ。
            if(!arg(0) || !arg(3) || !arg(4))return finish(bad_arguments);
            std::vector<std::uint8_t> bytes;
            for(const auto& item:table(memory,arg(0),x86_)){const auto text=utf16_bytes(item.name);bytes.insert(bytes.end(),text.begin(),text.end());}
            bytes.push_back(0);bytes.push_back(0);
            return finish(sized_output(bytes,arg(1),static_cast<std::uint32_t>(arg(2)),arg(3),arg(4)));
        }
        if(name=="ResUtilGetPropertyFormats"){
            // (pPropertyTable, pOutPropertyFormatList, cbPropertyFormatListSize, pcbBytesReturned, pcbRequired)：
            // 每個屬性一個名稱與一個 CLUSPROP_WORD 值（CLUSPROP_SYNTAX_LIST_VALUE_WORD，內容是屬性的 CLUSPROP_FORMAT_*）。
            if(!arg(0) || !arg(3) || !arg(4))return finish(bad_arguments);
            Builder list;
            for(const auto& item:table(memory,arg(0),x86_)){
                list.name(item.name);
                const std::array<std::uint8_t,2> format{static_cast<std::uint8_t>(item.format),static_cast<std::uint8_t>(item.format>>8)};
                list.value(list_value(word),format);list.end();
            }
            return finish(sized_output(list.finish(),arg(1),static_cast<std::uint32_t>(arg(2)),arg(3),arg(4)));
        }
        if(name=="ResUtilPropertyListFromParameterBlock"){
            // (pPropertyTable, pOutPropertyList, pcbOutPropertyListSize, pInParams, pcbBytesReturned, pcbRequired)：依屬性表把參數區塊轉成屬性清單；
            // NULL 字串視為空字串，NULL 的多字串／二進位視為長度 0；EXPAND_SZ 之後附上展開結果（CLUSPROP_FORMAT_EXPANDED_SZ）。
            if(!arg(0) || !arg(2) || !arg(3) || !arg(4) || !arg(5))return finish(bad_arguments);
            const auto in=arg(3);Builder list;
            for(const auto& item:table(memory,arg(0),x86_)){
                const auto at=in+item.offset;
                list.name(item.name);
                if(const auto size=scalar_size(item.format))list.value(list_value(item.format),guest_bytes(at,size));
                else if(item.format==sz || item.format==expand_sz){
                    const auto text_at=pointer(at);
                    list.value(list_value(item.format),utf16_bytes(text_at?read_text(text_at):std::u16string{}));
                    if(item.format==expand_sz){
                        std::u16string expanded;
                        if(text_at){const auto value=expand(text_at);if(!value)return finish(error_or(not_enough_memory));expanded=*value;}
                        list.value(list_value(expanded_sz),utf16_bytes(expanded));
                    }
                }else if(item.format==multi_sz || item.format==binary){
                    const auto data_at=pointer(at);
                    list.value(list_value(item.format),data_at?guest_bytes(data_at,load32(memory,at+unit)):std::vector<std::uint8_t>{});
                }else return finish(invalid_parameter);
                list.end();
            }
            return finish(sized_output(list.finish(),arg(1),load32(memory,arg(2)),arg(4),arg(5)));
        }
        if(name=="ResUtilDupParameterBlock"){
            // (pOutParams, pInParams, pPropertyTable)：逐項複製，字串／多字串／二進位配置新複本；失敗時釋放本次已配置的複本。
            const auto out=arg(0),in=arg(1);if(!out || !in)return finish(invalid_parameter);
            const auto items=table(memory,arg(2),x86_);
            // 回收本次已複製項目（index 之前）的 LocalAlloc 複本；錯誤碼與例外（無效指標、過大區塊、字串過長）都走這裡。
            const auto rollback=[&](std::size_t index){
                for(std::size_t done=0;done<index;++done){
                    if(!pointer_format(items[done].format))continue;
                    const auto block=pointer(out+items[done].offset);
                    if(block && block!=pointer(in+items[done].offset)){local_free(block);store_pointer(out+items[done].offset,0);}
                }
            };
            std::size_t index=0;
            try{
                for(;index<items.size();++index)if(const auto error=copy_item(items[index],in,out,true)){rollback(index);return finish(error);}
            }catch(const MemoryFault&){rollback(index);return finish(noaccess);}
            catch(const std::bad_alloc&){rollback(index);return finish(not_enough_memory);}
            catch(const std::invalid_argument&){rollback(index);return finish(invalid_parameter);}
            return finish(0);
        }
        if(name=="ResUtilFreeParameterBlock"){
            // (pOutParams, pInParams, pPropertyTable)：釋放 out 中與 in 不同的字串／多字串／二進位指標。
            const auto out=arg(0),in=arg(1);
            if(out)for(const auto& item:table(memory,arg(2),x86_)){
                if(!pointer_format(item.format))continue;
                const auto block=pointer(out+item.offset);
                if(block && (!in || pointer(in+item.offset)!=block))local_free(block);
            }
            return finish(0);
        }
        if(name=="ResUtilVerifyPropertyTable"){
            // (pPropertyTable, Reserved, bAllowUnknownProperties, pInPropertyList, cbInPropertyListSize, pOutParams)
            const auto parsed=parse(memory,arg(3),static_cast<std::uint32_t>(arg(4)));if(parsed.error)return finish(parsed.error);
            return finish(verify(table(memory,arg(0),x86_),static_cast<std::uint32_t>(arg(2))!=0,parsed,arg(5)));
        }
        if(name=="ResUtilVerifyPrivatePropertyList"){
            // (pInPropertyList, cbInPropertyListSize)
            const auto parsed=parse(memory,arg(0),static_cast<std::uint32_t>(arg(1)));if(parsed.error)return finish(parsed.error);
            return finish(check_private(parsed));
        }
        if(name=="ResUtilSetPrivatePropertyList"){
            // (hkeyClusterKey, pInPropertyList, cbInPropertyListSize)：驗證後寫入；空清單不需寫入。
            const auto parsed=parse(memory,arg(1),static_cast<std::uint32_t>(arg(2)));if(parsed.error)return finish(parsed.error);
            if(const auto error=check_private(parsed))return finish(error);
            return finish(parsed.properties.empty()?0U:invalid_handle);
        }
        if(name=="ResUtilSetUnknownProperties"){
            // (hkeyClusterKey, pPropertyTable, pInPropertyList, cbInPropertyListSize)：只寫入不在屬性表中的屬性。
            const auto parsed=parse(memory,arg(2),static_cast<std::uint32_t>(arg(3)));if(parsed.error)return finish(parsed.error);
            const auto items=table(memory,arg(1),x86_);
            for(const auto& property:parsed.properties)if(!find(items,property.name))return finish(invalid_handle);
            return finish(0);
        }
        if(name=="ResUtilSetPropertyTable" || name=="ResUtilSetPropertyTableEx"){
            // (hkeyClusterKey, pPropertyTable, Reserved, bAllowUnknownProperties, pInPropertyList, cbInPropertyListSize, [bForceWrite,] pOutParams)：
            // 先依 ResUtilVerifyPropertyTable 驗證並填入 pOutParams，再寫入非 IN_MEMORY 屬性與允許的未知屬性。
            // Ex 的 bForceWrite 為 FALSE 且有 pOutParams 時，只有值與 pOutParams 現值不同的屬性需要寫入；沒有 Ex 時一律寫入。
            // 需要寫入時 pOutParams 保持不變。
            const bool ex=name=="ResUtilSetPropertyTableEx";const auto out=arg(ex?7:6);
            const bool force=!ex || static_cast<std::uint32_t>(arg(6))!=0 || !out;
            const auto parsed=parse(memory,arg(4),static_cast<std::uint32_t>(arg(5)));if(parsed.error)return finish(parsed.error);
            const auto items=table(memory,arg(1),x86_);const bool allow_unknown=static_cast<std::uint32_t>(arg(3))!=0;
            if(const auto error=verify(items,allow_unknown,parsed,0))return finish(error);
            for(const auto& property:parsed.properties){
                const auto* item=find(items,property.name);
                if(!item)return finish(invalid_handle); // 允許的未知屬性寫入叢集資料庫
                if(!(item->flags&in_memory) && (force || !same_value(*item,property.values.front(),out)))return finish(invalid_handle);
            }
            return finish(verify(items,allow_unknown,parsed,out));
        }
        if(name=="ResUtilSetPropertyParameterBlock" || name=="ResUtilSetPropertyParameterBlockEx"){
            // (hkeyClusterKey, pPropertyTable, Reserved, pInParams, pInPropertyList, cbInPropertyListSize, [bForceWrite,] pOutParams)：
            // 屬性表中非 IN_MEMORY 的項目與清單中的未知屬性需寫入叢集資料庫；其餘把 pInParams 複製到 pOutParams。
            // Ex 的 bForceWrite 為 FALSE 且有 pOutParams 時，只有與 pOutParams 現值不同的非 IN_MEMORY 項目需要寫入。
            const bool ex=name=="ResUtilSetPropertyParameterBlockEx";
            const auto in=arg(3),out=arg(ex?7:6);if(!in)return finish(invalid_parameter);
            const bool force=!ex || static_cast<std::uint32_t>(arg(6))!=0 || !out;
            const auto items=table(memory,arg(1),x86_);
            for(const auto& item:items)if(!(item.flags&in_memory) && (force || !same_field(item,in,out)))return finish(invalid_handle);
            if(arg(4)){
                const auto parsed=parse(memory,arg(4),static_cast<std::uint32_t>(arg(5)));if(parsed.error)return finish(parsed.error);
                for(const auto& property:parsed.properties)if(!find(items,property.name))return finish(invalid_handle);
            }
            if(out)for(const auto& item:items)if(const auto error=copy_item(item,in,out,false))return finish(error);
            return finish(0);
        }
        if(name=="ResUtilGetPropertiesToParameterBlock"){
            // (hkeyClusterKey, pPropertyTable, pOutParams, bCheckForRequiredProperties, pszNameOfPropInError)：需要讀取叢集資料庫機碼。
            if(arg(4))store_pointer(arg(4),0);
            return finish(invalid_handle);
        }
        // 其餘以叢集資料庫機碼讀寫的入口：機碼不可能有效。
        static constexpr std::string_view key_entries[]{"ResUtilAddUnknownProperties","ResUtilEnumPrivateProperties","ResUtilGetAllProperties",
            "ResUtilGetBinaryValue","ResUtilGetDwordValue","ResUtilGetPrivateProperties","ResUtilGetProperties","ResUtilGetProperty",
            "ResUtilGetPropertySize","ResUtilSetBinaryValue","ResUtilSetDwordValue","ResUtilSetExpandSzValue","ResUtilSetMultiSzValue",
            "ResUtilSetSzValue","ResUtilGetSzValue"};
        if(std::find(std::begin(key_entries),std::end(key_entries),name)!=std::end(key_entries))return fail(invalid_handle);
        // 以 HRESOURCE／HCLUSTER 操作的入口：handle 不可能有效。以 NULL 叢集名稱開啟本機叢集的入口：叢集服務無法連線。
        if(name=="ResUtilEnumResources")return finish(server_unavailable); // (hSelf, lpszResTypeName, pResCallBack, pParameter)
        if(name=="ResUtilGetResourceNameDependency")return fail(server_unavailable); // (lpszResourceName, lpszResourceType)
        if(name=="ResUtilGetCoreClusterResources"){
            // (hCluster, phClusterNameResource, phClusterIPAddressResource, phClusterQuorumResource)
            for(unsigned index=1;index<4;++index)if(arg(index))store_pointer(arg(index),0);
            return finish(invalid_handle);
        }
        static constexpr std::string_view resource_entries[]{"ResUtilEnumResourcesEx","ResUtilFindDependentDiskResourceDriveLetter","ResUtilGetEnvironmentWithNetName",
            "ResUtilGetResourceDependency","ResUtilGetResourceDependencyByClass","ResUtilGetResourceDependencyByName","ResUtilGetResourceDependentIPAddressProps",
            "ResUtilGetResourceName","ResUtilIsResourceClassEqual","ResUtilResourceTypesEqual","ResUtilResourcesEqual","ResUtilSetResourceServiceEnvironment"};
        if(std::find(std::begin(resource_entries),std::end(resource_entries),name)!=std::end(resource_entries))return fail(invalid_handle);
        if(name=="ResUtilDupString"){
            // (pszInString)：LocalAlloc 配置的複本。
            if(!arg(0))return fail(invalid_parameter);
            const auto copy=local_text(read_text(arg(0)));return copy?finish(copy):fail(not_enough_memory);
        }
        if(name=="ResUtilExpandEnvironmentStrings"){
            // (pszSrc)：展開環境變數，結果以 LocalAlloc 配置。
            if(!arg(0))return fail(invalid_parameter);
            const auto text=expand(arg(0));if(!text)return fail(error_or(not_enough_memory));
            const auto copy=local_text(*text);return copy?finish(copy):fail(not_enough_memory);
        }
        if(name=="ResUtilFreeEnvironment"){
            // (lpEnvironment)：環境區塊由 userenv 配置，以 DestroyEnvironmentBlock 釋放。
            if(!nested_service(state,memory,"userenv.dll","DestroyEnvironmentBlock",{arg(0)}))return finish(error_or(invalid_parameter));
            return finish(0);
        }
        if(name=="ResUtilIsPathValid"){
            // (pszPath)：語法檢查（不存取檔案系統）：非空、不含控制字元與 * ? " < > |；冒號只能是磁碟機代號後的分隔符號
            // （\\?\ 與 \\.\ 前置之後同樣適用）。不合法時回 FALSE，不設定最後錯誤。
            if(!arg(0))return finish(0);
            const auto path=read_text(arg(0));
            const std::size_t start=path.starts_with(u"\\\\?\\") || path.starts_with(u"\\\\.\\")?4:0;
            bool valid=path.size()>start;
            for(std::size_t index=start;valid && index<path.size();++index){
                const auto c=path[index];
                if(c<32 || c==u'*' || c==u'?' || c==u'"' || c==u'<' || c==u'>' || c==u'|')valid=false;
                else if(c==u':')valid=index==start+1 && ((path[start]>=u'A' && path[start]<=u'Z') || (path[start]>=u'a' && path[start]<=u'z'));
            }
            return finish(valid?1U:0U);
        }
        if(name=="ResUtilCreateDirectoryTree"){
            // (pszPath)：逐層呼叫 CreateDirectoryW，已存在（ERROR_ALREADY_EXISTS）的層級略過；
            // 磁碟機根目錄、UNC 的 \\伺服器\共用 與 \\?\、\\.\ 前置不建立，連續分隔符號視為同一層。
            if(!arg(0))return finish(invalid_parameter);
            const auto path=read_text(arg(0));
            const auto separator=[](char16_t c){return c==u'\\' || c==u'/';};
            const auto after_components=[&](std::size_t from,unsigned count){
                auto at=from;
                for(unsigned index=0;index<count && at<path.size();++index){while(at<path.size() && !separator(path[at]))++at;if(at<path.size())++at;}
                return at;
            };
            std::size_t root=0;
            const bool device=path.starts_with(u"\\\\?\\") || path.starts_with(u"\\\\.\\");
            const std::size_t prefix=device?4:0;
            if(device && path.size()>=8 && folded(path.substr(4,4))==u"unc\\")root=after_components(8,2);
            else if(!device && path.size()>=2 && separator(path[0]) && separator(path[1]))root=after_components(2,2);
            else if(path.size()>=prefix+2 && path[prefix+1]==u':')root=prefix+2+(path.size()>prefix+2 && separator(path[prefix+2])?1:0);
            else if(device)root=after_components(4,1);
            else if(!path.empty() && separator(path[0]))root=1;
            GuestScratch scratch(*this,memory,state);
            const auto buffer=scratch.allocate((path.size()+1)*2);if(!buffer)return finish(not_enough_memory);
            for(std::size_t index=root;index<=path.size();++index){
                if(index<path.size() && !separator(path[index]))continue;
                if(index==root || separator(path[index-1]))continue;
                memory.write(GuestAddress{buffer},utf16_bytes(std::u16string_view(path).substr(0,index)));
                if(!nested_service(state,memory,"kernel32.dll","CreateDirectoryW",{buffer,0}) && last_error_!=already_exists)return finish(error_or(invalid_parameter));
            }
            return finish(0);
        }
    }catch(const MemoryFault&){return fail(noaccess);}
    catch(const std::bad_alloc&){return fail(not_enough_memory);}
    catch(const std::invalid_argument&){return fail(invalid_parameter);}
    throw HostCallFault("尚未實作 resutils 服務："+std::string(name));
}
