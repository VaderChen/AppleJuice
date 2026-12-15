// hlink.dll：超連結物件（IHlink＋IPersistStream）、瀏覽內容（IHlinkBrowseContext：導覽堆疊、物件登錄、視窗資訊）、IEnumHLITEM、
// 延伸服務（IExtensionServices＋IHttpNegotiate＋IAuthenticate）、StdHlink／StdHlinkBrowseContext 的類別工廠，以及網際網路捷徑（.url）、
// 資料物件與附加參數字串的輔助函式。
// - 物件都是宿主狀態，介面指標指向各自的 vtable 位置；moniker、站台與登錄的物件由宿主持有參考。
// - 目標字串的解析與 IHlink::SetStringReference 相同：先 MkParseDisplayName，失敗時「scheme:」形式建 URL moniker，否則建 file moniker；
//   HlinkCreateFromString 沒有另給位置時，'#' 之後是位置。
// - IHlink::Navigate：沒有 moniker 時以站台的 SID_SContainer 服務取得目前文件的 IHlinkTarget 做文件內跳躍；有 moniker 時先查瀏覽內容登錄的物件，
//   再以 IBindCtx 繫結並取得 IHlinkTarget 後 Navigate。目標不是可繫結的超連結目標（一般網頁或文件）時，與 HlinkSimpleNavigateToString 相同交給外殼開啟。
// - 持久格式依 [MS-OSHARED] Hyperlink Object：streamVersion 2、旗標、顯示名稱、目標框架、moniker（OleSaveToStream）或 moniker 字串、位置、GUID、時間。
// - 導覽堆疊以遞增的 HLID 識別（避開 0 與保留值 HLID_STACKTOP…HLID_PREVIOUS），由最舊（HLID_STACKBOTTOM）到最新（HLID_STACKTOP）；
//   往前／往後只移動目前位置，一般導覽截掉目前位置之後的項目。
// - 限制：不支援聚合（CLASS_E_NOAGGREGATION）；非同步繫結（E_PENDING）直接回傳，不在完成時接續 Navigate。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "ansi_codepage.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>

namespace x64arm {
namespace {
using Guid=std::array<std::uint8_t,16>;
constexpr Guid ole_guid(std::uint32_t a){Guid g{};for(unsigned i=0;i<4;++i)g[i]=static_cast<std::uint8_t>(a>>(8*i));g[8]=0xc0;g[15]=0x46;return g;}
// 79EAC9xx-BAF9-11CE-8C82-00AA004BA90B（hlink／urlmon 的介面與類別）。
constexpr Guid hlink_guid(std::uint8_t low){return Guid{low,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};}
constexpr auto iid_unknown=ole_guid(0),iid_class_factory=ole_guid(1),iid_moniker=ole_guid(0xf),iid_persist=ole_guid(0x10c),iid_persist_stream=ole_guid(0x109);
constexpr auto iid_hlink=hlink_guid(0xc3),iid_hlink_target=hlink_guid(0xc4),iid_enum_hlitem=hlink_guid(0xc6),iid_browse_context=hlink_guid(0xc7),
    iid_extension_services=hlink_guid(0xcb),iid_authenticate=hlink_guid(0xd0),iid_http_negotiate=hlink_guid(0xd2),
    clsid_std_hlink=hlink_guid(0xd0),clsid_std_browse_context=hlink_guid(0xd1);
constexpr auto sid_container=iid_hlink_target; // SID_SContainer 與 IID_IHlinkTarget 相同
constexpr std::uint32_t s_ok=0,s_false=1,e_notimpl=0x80004001U,e_nointerface=0x80004002U,e_pointer=0x80004003U,e_fail=0x80004005U,e_unexpected=0x8000ffffU,
    e_pending=0x8000000aU,e_invalidarg=0x80070057U,e_outofmemory=0x8007000eU,class_e_noaggregation=0x80040110U,class_e_classnotavailable=0x80040111U,
    regdb_e_classnotreg=0x80040154U,mk_e_unavailable=0x800401e3U,mk_s_him=0x000401e5U,co_e_alreadyinitialized=0x800401f1U,dv_e_formatetc=0x80040064U,
    stg_e_readfault=0x8003001eU,stg_e_writefault=0x8003001dU,file_not_found=0x80070002U,already_exists=0x800700b7U;
// HLID 保留值。
constexpr std::uint32_t hlid_previous=0xffffffffU,hlid_next=0xfffffffeU,hlid_current=0xfffffffdU,hlid_stackbottom=0xfffffffcU,hlid_stacktop=0xfffffffbU;
// Hyperlink Object 旗標（hlstmf*）。
constexpr std::uint32_t hl_moniker=0x1,hl_absolute=0x2,hl_location=0x8,hl_display=0x10,hl_guid=0x20,hl_time=0x40,hl_frame=0x80,hl_moniker_string=0x100;
constexpr std::array<std::string_view,8> hlink_families{"internal-hlink","internal-hlink-persist","internal-hlink-context","internal-hlink-enum",
    "internal-hlink-extension","internal-hlink-negotiate","internal-hlink-authenticate","internal-hlink-factory"};
bool failed(std::uint64_t hr){return (hr&0x80000000U)!=0;}
std::u16string lower(std::u16string_view text){std::u16string out(text);for(auto& c:out)c=unicode_case_unit(c,false);return out;}
std::optional<std::u16string> nonempty(std::optional<std::u16string> value){if(value && value->empty())value.reset();return value;}
std::u16string decimal(unsigned value){std::u16string out;do{out.insert(out.begin(),static_cast<char16_t>(u'0'+value%10));value/=10;}while(value);return out;}
// 「scheme:」、UNC 或磁碟代號開頭的顯示名稱是絕對位置。
bool absolute_name(std::u16string_view text){
    if(text.starts_with(u"\\\\") || (text.size()>=2 && text[1]==u':'))return true;
    const auto colon=text.find(u':');if(colon==text.npos || colon<2)return false;
    return std::all_of(text.begin(),text.begin()+static_cast<std::ptrdiff_t>(colon),
        [](char16_t c){return (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || (c>=u'0' && c<=u'9') || c==u'+' || c==u'-' || c==u'.';});
}
// 附加參數「<名稱 = "值"> <名稱2 = "值2">」中取出指定名稱的值（名稱不分大小寫，值可不加引號）。
std::optional<std::u16string> parameter_value(std::u16string_view text,std::u16string_view wanted){
    const auto trim=[](std::u16string_view v){
        while(!v.empty() && (v.front()==u' ' || v.front()==u'\t'))v.remove_prefix(1);
        while(!v.empty() && (v.back()==u' ' || v.back()==u'\t'))v.remove_suffix(1);
        return v;};
    const auto key_wanted=lower(trim(wanted));std::size_t at=0;
    while((at=text.find(u'<',at))!=text.npos){
        const auto equal_at=text.find(u'=',at+1),close=text.find(u'>',at+1);
        if(close==text.npos)break;
        if(equal_at==text.npos || equal_at>close){at=close+1;continue;}
        const auto key=trim(text.substr(at+1,equal_at-at-1));
        const auto rest=text.substr(equal_at+1);std::size_t start=0;while(start<rest.size() && (rest[start]==u' ' || rest[start]==u'\t'))++start;
        std::u16string_view value;std::size_t end=0;
        if(start<rest.size() && rest[start]==u'"'){
            const auto quote=rest.find(u'"',start+1);if(quote==rest.npos)break;
            value=rest.substr(start+1,quote-start-1);end=rest.find(u'>',quote+1);
        }else{end=rest.find(u'>',start);if(end==rest.npos)break;value=trim(rest.substr(start,end-start));}
        if(lower(key)==key_wanted)return std::u16string(value);
        if(end==rest.npos)break;at=equal_at+1+end+1;
    }
    return std::nullopt;
}
// 捷徑檔名不能有的字元換成底線，去掉前後空白與結尾句點。
std::u16string file_name_of(std::u16string text){
    for(auto& c:text)if(c<0x20 || c==u'\\' || c==u'/' || c==u':' || c==u'*' || c==u'?' || c==u'"' || c==u'<' || c==u'>' || c==u'|')c=u'_';
    while(!text.empty() && (text.back()==u' ' || text.back()==u'.'))text.pop_back();
    while(!text.empty() && text.front()==u' ')text.erase(text.begin());
    return text;
}
// 沒有檔名時的預設捷徑名稱：目標的最後一個路徑元件（去掉查詢字串與片段）。
std::u16string default_shortcut_name(std::u16string_view target){
    auto view=target;if(const auto cut=view.find_first_of(u"?#");cut!=view.npos)view=view.substr(0,cut);
    while(!view.empty() && (view.back()==u'/' || view.back()==u'\\'))view.remove_suffix(1);
    if(const auto slash=view.find_last_of(u"/\\:");slash!=view.npos)view=view.substr(slash+1);
    return view.empty()?std::u16string(u"Shortcut"):std::u16string(view);
}
// 附加要求標頭：非空且不以換行結尾時補上 CRLF。
std::optional<std::u16string> request_headers(std::optional<std::u16string> value){
    if(value && !value->empty() && value->back()!=u'\n' && value->back()!=u'\r')*value+=u"\r\n";
    return value;
}
void append32(std::vector<std::uint8_t>& out,std::uint32_t v){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
// [MS-OSHARED] HyperlinkString：字元數（含 NUL）＋UTF-16（NUL 結尾）。
void append_hyperlink_string(std::vector<std::uint8_t>& out,std::u16string_view text){
    append32(out,static_cast<std::uint32_t>(text.size()+1));
    for(const auto c:text){out.push_back(static_cast<std::uint8_t>(c));out.push_back(static_cast<std::uint8_t>(c>>8));}
    out.push_back(0);out.push_back(0);
}
}

std::span<const WindowsServiceDescriptor> hlink_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"hlink.dll","HlinkCreateFromMoniker",8,0,0,0x10},{"hlink.dll","HlinkCreateFromString",8,0,0,0x10},{"hlink.dll","HlinkCreateFromData",6,0,0,0x4},
        {"hlink.dll","HlinkQueryCreateFromData",1},{"hlink.dll","HlinkClone",5,0,0,0x8},{"hlink.dll","HlinkCreateBrowseContext",3},
        {"hlink.dll","HlinkNavigateToStringReference",9,0,0,0x28},{"hlink.dll","HlinkNavigate",6,0,0,0x4},{"hlink.dll","HlinkOnNavigate",7,0,0,0x4},
        {"hlink.dll","HlinkUpdateStackItem",6,0,0,0x4},{"hlink.dll","HlinkOnRenameDocument",4,0,0,0x1},
        {"hlink.dll","HlinkResolveMonikerForData",7,0,0,0xa},{"hlink.dll","HlinkResolveStringForData",7,0,0,0xa},
        {"hlink.dll","HlinkParseDisplayName",5,0,0,0x4},{"hlink.dll","HlinkCreateExtensionServices",7},{"hlink.dll","HlinkPreprocessMoniker",3},
        {"hlink.dll","OleSaveToStreamEx",3,0,0,0x4},{"hlink.dll","HlinkSetSpecialReference",2,0,0,0x1},
        {"hlink.dll","HlinkCreateShortcut",6,0,0,0x21},{"hlink.dll","HlinkCreateShortcutFromMoniker",7,0,0,0x41},
        {"hlink.dll","HlinkCreateShortcutFromString",7,0,0,0x41},{"hlink.dll","HlinkResolveShortcut",6,0,0,0x4},
        {"hlink.dll","HlinkResolveShortcutToMoniker",3},{"hlink.dll","HlinkResolveShortcutToString",3},{"hlink.dll","HlinkGetValueFromParams",3},
        {"hlink.dll","DllCanUnloadNow",0},{"hlink.dll","DllGetClassObject",3},{"hlink.dll","DllRegisterServer",0},{"hlink.dll","DllUnregisterServer",0},
        // IHlink（vtable 順序）
        {"internal-hlink","QueryInterface",3},{"internal-hlink","AddRef",1},{"internal-hlink","Release",1},
        {"internal-hlink","SetHlinkSite",3,0,0,0x4},{"internal-hlink","GetHlinkSite",3},{"internal-hlink","SetMonikerReference",4,0,0,0x2},
        {"internal-hlink","GetMonikerReference",4,0,0,0x2},{"internal-hlink","SetStringReference",4,0,0,0x2},{"internal-hlink","GetStringReference",4,0,0,0x2},
        {"internal-hlink","SetFriendlyName",2},{"internal-hlink","GetFriendlyName",3,0,0,0x2},{"internal-hlink","SetTargetFrameName",2},
        {"internal-hlink","GetTargetFrameName",2},{"internal-hlink","GetMiscStatus",2},{"internal-hlink","Navigate",5,0,0,0x2},
        {"internal-hlink","SetAdditionalParams",2},{"internal-hlink","GetAdditionalParams",2},
        // IPersistStream（同一物件的第二個介面）
        {"internal-hlink-persist","QueryInterface",3},{"internal-hlink-persist","AddRef",1},{"internal-hlink-persist","Release",1},
        {"internal-hlink-persist","GetClassID",2},{"internal-hlink-persist","IsDirty",1},{"internal-hlink-persist","Load",2},
        {"internal-hlink-persist","Save",3,0,0,0x4},{"internal-hlink-persist","GetSizeMax",2},
        // IHlinkBrowseContext
        {"internal-hlink-context","QueryInterface",3},{"internal-hlink-context","AddRef",1},{"internal-hlink-context","Release",1},
        {"internal-hlink-context","Register",5,0,0,0x2},{"internal-hlink-context","GetObject",4,0,0,0x4},{"internal-hlink-context","Revoke",2,0,0,0x2},
        {"internal-hlink-context","SetBrowseWindowInfo",2},{"internal-hlink-context","GetBrowseWindowInfo",2},{"internal-hlink-context","SetInitialHlink",4},
        {"internal-hlink-context","OnNavigateHlink",6,0,0,0x2},{"internal-hlink-context","UpdateHlink",5,0,0,0x2},
        {"internal-hlink-context","EnumNavigationStack",4,0,0,0x6},{"internal-hlink-context","QueryHlink",3,0,0,0x6},
        {"internal-hlink-context","GetHlink",3,0,0,0x2},{"internal-hlink-context","SetCurrentHlink",2,0,0,0x2},
        {"internal-hlink-context","Clone",4},{"internal-hlink-context","Close",2,0,0,0x2},
        // IEnumHLITEM
        {"internal-hlink-enum","QueryInterface",3},{"internal-hlink-enum","AddRef",1},{"internal-hlink-enum","Release",1},
        {"internal-hlink-enum","Next",4,0,0,0x2},{"internal-hlink-enum","Skip",2,0,0,0x2},{"internal-hlink-enum","Reset",1},{"internal-hlink-enum","Clone",2},
        // 延伸服務：IExtensionServices、IHttpNegotiate、IAuthenticate（同一物件的三個介面）
        {"internal-hlink-extension","QueryInterface",3},{"internal-hlink-extension","AddRef",1},{"internal-hlink-extension","Release",1},
        {"internal-hlink-extension","SetAdditionalHeaders",2},{"internal-hlink-extension","SetAuthenticateData",4},
        {"internal-hlink-negotiate","QueryInterface",3},{"internal-hlink-negotiate","AddRef",1},{"internal-hlink-negotiate","Release",1},
        {"internal-hlink-negotiate","BeginningTransaction",5,0,0,0x8},{"internal-hlink-negotiate","OnResponse",5,0,0,0x2},
        {"internal-hlink-authenticate","QueryInterface",3},{"internal-hlink-authenticate","AddRef",1},{"internal-hlink-authenticate","Release",1},
        {"internal-hlink-authenticate","Authenticate",4},
        // StdHlink／StdHlinkBrowseContext 的類別工廠
        {"internal-hlink-factory","QueryInterface",3},{"internal-hlink-factory","AddRef",1},{"internal-hlink-factory","Release",1},
        {"internal-hlink-factory","CreateInstance",4},{"internal-hlink-factory","LockServer",2,0,0,0x2}};
    return table;
}

std::uint64_t WindowsServices::hlink_table(GuestMemory& memory,unsigned which){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    auto& table=hlink_vtables_.at(which);if(table)return table;
    std::vector<std::uint64_t> entries;
    for(const auto& d:hlink_service_descriptors())if(d.family==hlink_families.at(which))entries.push_back(resolve(d.family,d.symbol).value);
    const auto at=runtime_allocate(memory,{},entries.size()*unit);
    for(std::size_t i=0;i<entries.size();++i)memory.store(GuestAddress{at+i*unit},bits,entries[i]);
    table=at;return table;
}
// 種類：0 IHlink（IHlink＋IPersistStream）、1 瀏覽內容、2 IEnumHLITEM、3 延伸服務（三個介面）、4 類別工廠。失敗擲 bad_alloc。
std::uint64_t WindowsServices::create_hlink_object(GuestMemory& memory,unsigned kind){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    static constexpr unsigned layout[5][3]{{0,1,8},{2,8,8},{3,8,8},{4,5,6},{7,8,8}}; // 8：沒有該介面
    const auto count=hlinks_.size()+hlink_contexts_.size()+hlink_enums_.size()+hlink_extensions_.size()+hlink_factories_.size();
    if(kind>4 || count>=65536)throw std::bad_alloc{};
    std::array<std::uint64_t,3> tables{};unsigned slots=0;for(const auto which:layout[kind])if(which<8)tables[slots++]=hlink_table(memory,which);
    const auto object=allocate_heap(memory,std::size_t{slots}*unit);if(!object)throw std::bad_alloc{};
    for(unsigned i=0;i<slots;++i)memory.store(GuestAddress{object+std::uint64_t{i}*unit},bits,tables[i]);
    if(kind==0)hlinks_.emplace(object,HlinkState{});
    else if(kind==1)hlink_contexts_.emplace(object,HlinkBrowseState{});
    else if(kind==2)hlink_enums_.emplace(object,HlinkItemEnum{});
    else if(kind==3)hlink_extensions_.emplace(object,HlinkExtension{});
    else hlink_factories_.emplace(object,std::pair<std::uint8_t,std::uint32_t>{0,1});
    return object;
}
// StdHlink（種類 0）或 StdHlinkBrowseContext（種類 1）的新物件；只建立 iid 支援的物件。失敗擲 bad_alloc。
std::uint32_t WindowsServices::create_hlink_instance(GuestMemory& memory,unsigned kind,const std::array<std::uint8_t,16>& iid,std::uint64_t& out){
    const unsigned unit=x86_?4U:8U;out=0;
    if(kind==0){
        const bool persist=iid==iid_persist || iid==iid_persist_stream;if(!persist && iid!=iid_unknown && iid!=iid_hlink)return e_nointerface;
        const auto object=create_hlink_object(memory,0);out=persist?object+unit:object;return s_ok;
    }
    if(iid!=iid_unknown && iid!=iid_browse_context)return e_nointerface;
    out=create_hlink_object(memory,1);return s_ok;
}
// CoCreateInstance／CoGetClassObject 的 CLSID_StdHlink 與 CLSID_StdHlinkBrowseContext（同步完成，與其他內建類別共用分派鏈）。
bool WindowsServices::begin_hlink_com(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);if(!arg(0))return false;
    Guid clsid{};memory.read(GuestAddress{arg(0)},clsid);if(clsid!=clsid_std_hlink && clsid!=clsid_std_browse_context)return false;
    const unsigned kind=clsid==clsid_std_hlink?0U:1U;
    const bool create=service.symbol=="CoCreateInstance";const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto output=arg(4);const auto done=[&](std::uint32_t hr){arg.return_to(state,hr);return true;};
    try{
        if(!output)return done(e_pointer);memory.store(GuestAddress{output},bits,0);if(!arg(3))return done(e_invalidarg);
        if(!(static_cast<std::uint32_t>(arg(create?2:1))&1U))return done(regdb_e_classnotreg); // 只有 in-process 伺服器
        Guid iid{};memory.read(GuestAddress{arg(3)},iid);
        if(!create){
            if(iid!=iid_unknown && iid!=iid_class_factory)return done(e_nointerface);
            const auto factory=create_hlink_object(memory,4);hlink_factories_.at(factory).first=static_cast<std::uint8_t>(kind);
            memory.store(GuestAddress{output},bits,factory);return done(s_ok);
        }
        if(arg(1))return done(class_e_noaggregation);
        std::uint64_t object=0;const auto hr=create_hlink_instance(memory,kind,iid,object);memory.store(GuestAddress{output},bits,object);return done(hr);
    }catch(const MemoryFault&){return done(e_invalidarg);}catch(const std::bad_alloc&){return done(e_outofmemory);}
}

std::optional<std::uint32_t> WindowsServices::invoke_hlink(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    return nested_continuation(state,memory,"hlink",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        using service_callback::Task;using Pair=std::pair<std::uint32_t,std::uint64_t>;
        const WindowsCall call(s,m,service);const auto finish=[&](std::uint64_t value){call.return_to(s,value&0xffffffffU);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto family=service.family;const auto name=service.symbol;
        std::vector<std::uint64_t> blocks;
        struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} cleanup{*this,m,s,blocks};
        const auto scratch=[&](std::size_t size)->std::uint64_t{
            const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};
            m.fill(GuestAddress{block},0,std::max<std::size_t>(size,1));blocks.push_back(block);return block;};
        const auto bytes=[&](std::span<const std::uint8_t> value){const auto block=scratch(value.size());m.write(GuestAddress{block},value);return block;};
        const auto text=[&](std::u16string_view value){return bytes(utf16_bytes(value));};
        const auto api=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->Task<std::uint64_t>{
            co_return co_await service_callback::call_value(resolve(dll,symbol).value,std::move(arguments));};
        const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},bits)+std::uint64_t{index}*unit},bits);};
        const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> arguments)->Task<std::uint64_t>{
            arguments.insert(arguments.begin(),object);co_return co_await service_callback::call_value(method(object,index),std::move(arguments));};
        const auto addref=[&](std::uint64_t p)->Task<std::uint32_t>{if(!p)co_return 0;co_return static_cast<std::uint32_t>(co_await com(p,1,{}));};
        const auto release=[&](std::uint64_t p)->Task<std::uint32_t>{if(!p)co_return 0;co_return static_cast<std::uint32_t>(co_await com(p,2,{}));};
        const auto cell=[&]{return scratch(unit);};
        const auto pointer_at=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};
        const auto put=[&](std::uint64_t at,std::uint64_t value){if(at)m.store(GuestAddress{at},bits,value);};
        const auto string_at=[&](std::uint64_t at)->std::optional<std::u16string>{if(!at)return std::nullopt;return read_utf16(m,GuestAddress{at},32768);};
        const auto guid_at=[&](std::uint64_t at){Guid g{};m.read(GuestAddress{at},g);return g;};
        // CoTaskMemAlloc 配置的字串副本（沒有值時為 NULL）。
        const auto task_string=[&](std::optional<std::u16string> value)->Task<std::uint64_t>{
            if(!value)co_return 0;const auto data=utf16_bytes(*value);const auto copy=co_await api("ole32.dll","CoTaskMemAlloc",{data.size()});
            if(!copy)throw std::bad_alloc{};m.write(GuestAddress{copy},data);co_return copy;};
        // 取回 *at 指向、以 CoTaskMemAlloc 配置的字串並釋放。
        const auto take_string=[&](std::uint64_t at)->Task<std::optional<std::u16string>>{
            if(!at)co_return std::nullopt;const auto p=pointer_at(at);if(!p)co_return std::nullopt;auto value=read_utf16(m,GuestAddress{p},32768);
            (void)co_await api("ole32.dll","CoTaskMemFree",{p});co_return value;};
        const auto display_name=[&](std::uint64_t moniker)->Task<std::optional<std::u16string>>{
            if(!moniker)co_return std::nullopt;const auto context=cell();if(failed(co_await api("ole32.dll","CreateBindCtx",{0,context})))co_return std::nullopt;
            const auto bind=pointer_at(context);const auto out=cell();const auto hr=co_await com(moniker,20,{bind,0,out});(void)co_await release(bind);
            if(failed(hr))co_return std::nullopt;co_return co_await take_string(out);};
        const auto equal=[&](std::uint64_t a,std::uint64_t b)->Task<bool>{
            if(a==b)co_return true;if(!a || !b)co_return false;co_return static_cast<std::uint32_t>(co_await com(a,13,{b}))==s_ok;};
        // 目標字串 → moniker（呼叫者持有）：完整解析的 MkParseDisplayName 優先，否則「scheme:」建 URL moniker、其餘建 file moniker。空字串沒有 moniker。
        const auto parse_target=[&](std::u16string target)->Task<Pair>{
            if(target.empty())co_return Pair{s_ok,0};
            const auto out=cell(),eaten=scratch(4),context=cell();const auto target_at=text(target);
            if(!failed(co_await api("ole32.dll","CreateBindCtx",{0,context}))){
                const auto bind=pointer_at(context);const auto hr=co_await api("ole32.dll","MkParseDisplayName",{bind,target_at,eaten,out});(void)co_await release(bind);
                const auto parsed=failed(hr)?0:pointer_at(out);
                if(parsed && m.load(GuestAddress{eaten},32)==target.size())co_return Pair{s_ok,parsed};
                (void)co_await release(parsed);
            }
            m.store(GuestAddress{out},bits,0);const auto colon=target.find(u':');std::uint32_t hr=0;
            if(colon!=target.npos && colon>1)hr=static_cast<std::uint32_t>(co_await api("urlmon.dll","CreateURLMoniker",{0,target_at,out}));
            else hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateFileMoniker",{target_at,out}));
            co_return Pair{hr,failed(hr)?0:pointer_at(out)};};
        const auto hlink_of=[&](std::uint64_t self)->HlinkState*{const auto found=hlinks_.find(self);return found==hlinks_.end()?nullptr:&found->second;};
        const auto context_of=[&](std::uint64_t self)->HlinkBrowseState*{const auto found=hlink_contexts_.find(self);return found==hlink_contexts_.end()?nullptr:&found->second;};
        // IHlink 的目標 moniker（已 AddRef）：系統 moniker 原樣傳回；要求絕對參考（HLINKGETREF_ABSOLUTE）且有站台時，以站台容器的 moniker
        // 組合相對的 moniker（沒有 moniker 時就是容器本身）。
        const auto reference_moniker=[&](std::uint64_t self,std::uint32_t which)->Task<Pair>{
            const auto* h=hlink_of(self);if(!h)co_return Pair{e_unexpected,0};
            const auto moniker=h->moniker,site=h->site;const auto site_data=h->site_data;
            (void)co_await addref(moniker);(void)co_await addref(site);
            Pair result{s_ok,moniker};
            const auto kind=scratch(4);
            const bool system_moniker=moniker && static_cast<std::uint32_t>(co_await com(moniker,22,{kind}))==s_ok && m.load(GuestAddress{kind},32)!=0;
            if(!system_moniker && which==1 && site){
                const auto out=cell();const auto hr=static_cast<std::uint32_t>(co_await com(site,4,{site_data,2,1,out})); // GetMoniker(OLEGETMONIKER_FORCEASSIGN, OLEWHICHMK_CONTAINER)
                if(failed(hr))result=Pair{hr,0};
                else if(const auto container=pointer_at(out);container && moniker){
                    const auto composed=cell();const auto status=static_cast<std::uint32_t>(co_await com(container,11,{moniker,0,composed}));(void)co_await release(container);
                    result=failed(status)?Pair{status,0}:Pair{s_ok,pointer_at(composed)};
                }else if(container)result=Pair{s_ok,container};
            }
            if(result.second!=moniker)(void)co_await release(moniker);
            (void)co_await release(site);co_return result;};
        // 新的 IHlink，要求的介面放入 *out：owned 表示 init.moniker 的參考轉給新物件；站台另外 AddRef。
        const auto make_hlink=[&](HlinkState init,bool owned,Guid iid,std::uint64_t out)->Task<std::uint32_t>{
            const bool persist=iid==iid_persist || iid==iid_persist_stream;
            if(!persist && iid!=iid_unknown && iid!=iid_hlink){if(owned)(void)co_await release(init.moniker);co_return e_nointerface;}
            std::uint64_t object=0;try{object=create_hlink_object(m,0);}catch(const std::bad_alloc&){}
            if(!object){if(owned)(void)co_await release(init.moniker);co_return e_outofmemory;}
            init.references=1;init.dirty=false;init.location=nonempty(init.location);init.friendly=nonempty(init.friendly);init.frame=nonempty(init.frame);init.params=nonempty(init.params);
            const auto moniker=init.moniker,site=init.site;hlinks_.at(object)=std::move(init);
            if(!owned)(void)co_await addref(moniker);(void)co_await addref(site);
            put(out,persist?object+unit:object);co_return s_ok;};
        // 串流讀寫（ISequentialStream::Read 3、Write 4）。
        const auto stream_write=[&](std::uint64_t stream,std::vector<std::uint8_t> data)->Task<std::uint32_t>{
            if(data.empty())co_return s_ok;const auto buffer=bytes(data),written=scratch(4);
            const auto hr=static_cast<std::uint32_t>(co_await com(stream,4,{buffer,data.size(),written}));
            if(failed(hr))co_return hr;co_return m.load(GuestAddress{written},32)==data.size()?s_ok:stg_e_writefault;};
        const auto stream_read=[&](std::uint64_t stream,std::size_t size)->Task<std::optional<std::vector<std::uint8_t>>>{
            std::vector<std::uint8_t> out(size);if(!size)co_return out;const auto buffer=scratch(size),got=scratch(4);
            const auto hr=co_await com(stream,3,{buffer,size,got});if(failed(hr) || m.load(GuestAddress{got},32)!=size)co_return std::nullopt;
            m.read(GuestAddress{buffer},std::span<std::uint8_t>(out));co_return out;};
        const auto stream_dword=[&](std::uint64_t stream)->Task<std::optional<std::uint32_t>>{
            const auto data=co_await stream_read(stream,4);if(!data)co_return std::nullopt;
            co_return std::uint32_t{(*data)[0]}|(std::uint32_t{(*data)[1]}<<8)|(std::uint32_t{(*data)[2]}<<16)|(std::uint32_t{(*data)[3]}<<24);};
        const auto stream_string=[&](std::uint64_t stream)->Task<std::optional<std::u16string>>{
            const auto count=co_await stream_dword(stream);if(!count || *count>32768)co_return std::nullopt;
            const auto data=co_await stream_read(stream,std::size_t{*count}*2);if(!data)co_return std::nullopt;
            std::u16string out;for(std::size_t i=0;i+1<data->size();i+=2)out.push_back(static_cast<char16_t>((*data)[i]|((*data)[i+1]<<8)));
            while(!out.empty() && out.back()==0)out.pop_back();co_return out;};
        // IPersistStream::Save：Hyperlink Object。pointer moniker 不能持久化，改存顯示名稱（沒有時省略 moniker）。
        const auto save_hlink=[&](std::uint64_t self,std::uint64_t stream,bool clear)->Task<std::uint32_t>{
            const auto* h=hlink_of(self);if(!h)co_return e_unexpected;
            const auto moniker=h->moniker;const auto friendly=h->friendly,frame=h->frame,location=h->location;
            (void)co_await addref(moniker);
            std::uint32_t flags=0;std::optional<std::u16string> moniker_text;
            if(friendly)flags|=hl_display;if(frame)flags|=hl_frame;if(location)flags|=hl_location;
            if(moniker){
                flags|=hl_moniker;const auto display=co_await display_name(moniker);if(display && absolute_name(*display))flags|=hl_absolute;
                const auto kind=scratch(4);
                if(static_cast<std::uint32_t>(co_await com(moniker,22,{kind}))==s_ok && m.load(GuestAddress{kind},32)==5){ // MKSYS_POINTERMONIKER
                    if(display){flags|=hl_moniker_string;moniker_text=display;}else flags&=~(hl_moniker|hl_absolute);}
            }
            std::vector<std::uint8_t> head;append32(head,2);append32(head,flags);
            if(friendly)append_hyperlink_string(head,*friendly);if(frame)append_hyperlink_string(head,*frame);if(moniker_text)append_hyperlink_string(head,*moniker_text);
            auto hr=co_await stream_write(stream,std::move(head));
            if(!failed(hr) && (flags&hl_moniker) && !(flags&hl_moniker_string))hr=static_cast<std::uint32_t>(co_await api("ole32.dll","OleSaveToStream",{moniker,stream}));
            if(!failed(hr) && location){std::vector<std::uint8_t> tail;append_hyperlink_string(tail,*location);hr=co_await stream_write(stream,std::move(tail));}
            (void)co_await release(moniker);
            if(auto* now=hlink_of(self);now && clear && !failed(hr))now->dirty=false;
            co_return hr;};
        // IPersistStream::Load：讀完整個 Hyperlink Object 後才取代目前的內容。
        const auto load_hlink=[&](std::uint64_t self,std::uint64_t stream)->Task<std::uint32_t>{
            const auto version=co_await stream_dword(stream);if(!version)co_return stg_e_readfault;if(*version!=2)co_return e_fail;
            const auto flags_read=co_await stream_dword(stream);if(!flags_read)co_return stg_e_readfault;const auto flags=*flags_read;
            HlinkState loaded;
            if(flags&hl_display){loaded.friendly=co_await stream_string(stream);if(!loaded.friendly)co_return stg_e_readfault;}
            if(flags&hl_frame){loaded.frame=co_await stream_string(stream);if(!loaded.frame)co_return stg_e_readfault;}
            if(flags&hl_moniker){
                if(flags&hl_moniker_string){
                    const auto target=co_await stream_string(stream);if(!target)co_return stg_e_readfault;
                    const auto parsed=co_await parse_target(*target);if(failed(parsed.first))co_return parsed.first;loaded.moniker=parsed.second;
                }else{
                    const auto out=cell();const auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","OleLoadFromStream",{stream,bytes(iid_moniker),out}));
                    if(failed(hr))co_return hr;loaded.moniker=pointer_at(out);
                }
            }
            bool complete=true;
            if(flags&hl_location){loaded.location=co_await stream_string(stream);complete=loaded.location.has_value();}
            if(complete && (flags&hl_guid))complete=(co_await stream_read(stream,16)).has_value();
            if(complete && (flags&hl_time))complete=(co_await stream_read(stream,8)).has_value();
            auto* h=hlink_of(self);
            if(!complete || !h){(void)co_await release(loaded.moniker);co_return complete?e_unexpected:stg_e_readfault;}
            const auto old=h->moniker;h->moniker=loaded.moniker;h->friendly=nonempty(loaded.friendly);h->frame=nonempty(loaded.frame);h->location=nonempty(loaded.location);h->dirty=false;
            (void)co_await release(old);co_return s_ok;};
        // 導覽堆疊位置：保留的 HLID 相對於目前位置，其他值比對項目的 HLID。
        const auto locate=[](const HlinkBrowseState& c,std::uint32_t id)->std::optional<std::size_t>{
            if(c.stack.empty())return std::nullopt;const auto size=c.stack.size(),current=c.current;
            if(id==hlid_previous)return current?std::optional<std::size_t>{current-1}:std::nullopt;
            if(id==hlid_next)return current+1<size?std::optional<std::size_t>{current+1}:std::nullopt;
            if(id==hlid_current)return current;if(id==hlid_stackbottom)return std::size_t{0};if(id==hlid_stacktop)return size-1;
            for(std::size_t i=0;i<size;++i)if(c.stack[i].id==id)return i;
            return std::nullopt;};
        const auto next_id=[](HlinkBrowseState& c){auto id=c.next_id++;if(!id || id>=hlid_stacktop){id=1;c.next_id=2;}return id;};
        const auto release_browse=[&](HlinkBrowseState old)->Task<std::uint32_t>{
            for(const auto& item:old.stack)(void)co_await release(item.moniker);
            for(const auto& entry:old.registered){(void)co_await release(entry.second.first);(void)co_await release(entry.second.second);}
            co_return 0;};
        const auto file_exists=[&](std::u16string path)->Task<bool>{
            co_return static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{text(path)}))!=0xffffffffU;};
        // 網際網路捷徑的 URL（[InternetShortcut] 區段的 URL）。
        const auto shortcut_url=[&](std::u16string path)->Task<std::optional<std::u16string>>{
            const auto buffer=scratch(2*8192);
            const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetPrivateProfileStringW",{text(u"InternetShortcut"),text(u"URL"),text(u""),buffer,8192,text(path)}));
            if(!length)co_return std::nullopt;co_return read_utf16(m,GuestAddress{buffer},8192);};
        // 建立 .url 捷徑：HLSHORTCUTF_DONTACTUALLYCREATE 1 只決定檔名、USEFILENAMEFROMFRIENDLYNAME 2（沒有檔名時用易記名稱）、
        // USEUNIQUEFILENAME 4（檔名已存在時加上「 (n)」）、MAYUSEEXISTINGSHORTCUT 8（已有同目標的捷徑就沿用）。
        const auto write_shortcut=[&](std::uint32_t flags,std::u16string url,std::optional<std::u16string> location,std::optional<std::u16string> directory,
                                      std::optional<std::u16string> file,std::optional<std::u16string> friendly,std::uint64_t out)->Task<std::uint32_t>{
            put(out,0);if(url.empty())co_return e_invalidarg;
            if(location && !location->empty()){if(location->front()!=u'#')url+=u'#';url+=*location;}
            if(!file || file->empty())file=(flags&2U) && friendly && !friendly->empty()?*friendly:default_shortcut_name(url);
            auto leaf=file_name_of(*file);if(leaf.empty())leaf=u"Shortcut";
            if(leaf.size()<4 || lower(std::u16string_view(leaf).substr(leaf.size()-4))!=u".url")leaf+=u".url";
            std::u16string path=leaf;
            if(directory && !directory->empty()){path=*directory;if(path.back()!=u'\\' && path.back()!=u'/')path+=u'\\';path+=leaf;}
            const auto full=scratch(2*32768);
            const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFullPathNameW",{text(path),32768,full,0}));
            if(length && length<32768)path=read_utf16(m,GuestAddress{full},32768);
            bool reuse=false;
            if(co_await file_exists(path)){
                if((flags&8U) && co_await shortcut_url(path)==std::optional<std::u16string>{url})reuse=true;
                else if(flags&4U){
                    const auto stem=path.substr(0,path.size()-4);bool found=false;
                    for(unsigned n=2;n<1000 && !found;++n){auto candidate=stem+u" ("+decimal(n)+u").url";if(!co_await file_exists(candidate)){path=std::move(candidate);found=true;}}
                    if(!found)co_return already_exists;
                }
            }
            if(!reuse && !(flags&1U) &&
               !static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringW",{text(u"InternetShortcut"),text(u"URL"),text(url),text(path)}))){
                const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));co_return error?0x80070000U|(error&0xffffU):e_fail;
            }
            const auto copy=co_await task_string(path);put(out,copy);co_return s_ok;};
        try{
            if(family=="hlink.dll"){
                if(name=="DllCanUnloadNow")co_return finish(s_false); // 內建 DLL 不卸載
                if(name=="DllRegisterServer" || name=="DllUnregisterServer")co_return finish(s_ok); // 類別內建，CoCreateInstance 不依登錄啟用
                if(name=="DllGetClassObject"){
                    if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(0) || !call(1))co_return finish(e_invalidarg);
                    const auto clsid=guid_at(call(0)),iid=guid_at(call(1));
                    if(clsid!=clsid_std_hlink && clsid!=clsid_std_browse_context)co_return finish(class_e_classnotavailable);
                    if(iid!=iid_unknown && iid!=iid_class_factory)co_return finish(e_nointerface);
                    const auto factory=create_hlink_object(m,4);hlink_factories_.at(factory).first=static_cast<std::uint8_t>(clsid==clsid_std_hlink?0:1);
                    m.store(GuestAddress{call(2)},bits,factory);co_return finish(s_ok);
                }
                if(name=="HlinkCreateFromMoniker" || name=="HlinkCreateFromString"){
                    // (目標, 位置, 易記名稱, IHlinkSite*, dwSiteData, pUnkOuter, riid, ppvObj)
                    if(!call(7))co_return finish(e_invalidarg);m.store(GuestAddress{call(7)},bits,0);
                    if(call(5))co_return finish(class_e_noaggregation);if(!call(6))co_return finish(e_invalidarg);
                    HlinkState init;init.location=string_at(call(1));init.friendly=string_at(call(2));init.site=call(3);init.site_data=static_cast<std::uint32_t>(call(4));
                    bool owned=false;
                    if(name=="HlinkCreateFromMoniker")init.moniker=call(0);
                    else{
                        auto target=string_at(call(0));
                        if(target && !init.location){const auto hash=target->find(u'#');if(hash!=std::u16string::npos){init.location=target->substr(hash+1);target->resize(hash);}}
                        const auto parsed=co_await parse_target(target.value_or(u""));if(failed(parsed.first))co_return finish(parsed.first);
                        init.moniker=parsed.second;owned=true;
                    }
                    co_return finish(co_await make_hlink(std::move(init),owned,guid_at(call(6)),call(7)));
                }
                if(name=="HlinkCreateFromData" || name=="HlinkQueryCreateFromData"){
                    // HlinkCreateFromData(IDataObject*, IHlinkSite*, dwSiteData, pUnkOuter, riid, ppvObj)、HlinkQueryCreateFromData(IDataObject*)。
                    // 格式：CF "Hyperlink"（TYMED_ISTREAM，OleSaveToStream 格式）優先，其次網址文字 "UniformResourceLocatorW"／"UniformResourceLocator"（HGLOBAL）。
                    const bool query=name=="HlinkQueryCreateFromData";const auto data_object=call(0);const auto destination=query?0:call(5);
                    if(!query){if(!destination)co_return finish(e_invalidarg);m.store(GuestAddress{destination},bits,0);
                        if(call(3))co_return finish(class_e_noaggregation);if(!call(4))co_return finish(e_invalidarg);}
                    if(!data_object)co_return finish(e_invalidarg);
                    struct Source {std::u16string_view clipboard;std::uint32_t tymed;};
                    static constexpr std::array<Source,3> sources{{{u"Hyperlink",4},{u"UniformResourceLocatorW",1},{u"UniformResourceLocator",1}}};
                    // FORMATETC｛cfFormat, ptd, dwAspect DVASPECT_CONTENT, lindex -1, tymed｝：x86 20、x64 32 位元組。
                    const auto format_of=[&](const Source& source)->Task<std::uint64_t>{
                        const auto id=static_cast<std::uint32_t>(co_await api("user32.dll","RegisterClipboardFormatW",{text(source.clipboard)}))&0xffffU;
                        const auto block=scratch(x86_?20U:32U);m.store(GuestAddress{block},16,id);m.store(GuestAddress{block+2*unit},32,1);
                        m.store(GuestAddress{block+2*unit+4},32,0xffffffffU);m.store(GuestAddress{block+2*unit+8},32,source.tymed);co_return block;};
                    if(query){
                        for(const auto& source:sources){const auto block=co_await format_of(source);if(static_cast<std::uint32_t>(co_await com(data_object,5,{block}))==s_ok)co_return finish(s_ok);}
                        co_return finish(s_false);
                    }
                    const auto medium=scratch(3*unit);std::uint32_t status=dv_e_formatetc;
                    for(std::size_t index=0;index<sources.size();++index){
                        const auto block=co_await format_of(sources[index]);m.fill(GuestAddress{medium},0,3*unit);
                        status=static_cast<std::uint32_t>(co_await com(data_object,3,{block,medium}));if(failed(status))continue;
                        const auto tymed=static_cast<std::uint32_t>(m.load(GuestAddress{medium},32));const auto handle=pointer_at(medium+unit);
                        std::uint32_t result=dv_e_formatetc;
                        if(index==0 && tymed==4 && handle){
                            const auto clsid_at=scratch(16);result=static_cast<std::uint32_t>(co_await api("ole32.dll","ReadClassStm",{handle,clsid_at}));
                            std::uint64_t link=0;
                            if(!failed(result) && guid_at(clsid_at)==clsid_std_hlink){
                                const auto created=cell();result=co_await make_hlink(HlinkState{},false,iid_hlink,created);
                                if(!failed(result)){link=pointer_at(created);result=co_await load_hlink(link,handle);}
                            }else if(!failed(result)){
                                // 其他實作的超連結類別：與 OleLoadFromStream 相同建立物件後以 IPersistStream::Load 讀入。
                                const auto persist=cell();
                                result=static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstance",{clsid_at,0,1,bytes(iid_persist_stream),persist}));
                                if(!failed(result)){
                                    const auto object=pointer_at(persist);result=static_cast<std::uint32_t>(co_await com(object,5,{handle}));
                                    if(!failed(result)){const auto created=cell();result=static_cast<std::uint32_t>(co_await com(object,0,{bytes(iid_hlink),created}));if(!failed(result))link=pointer_at(created);}
                                    (void)co_await release(object);
                                }
                            }
                            if(link && !failed(result)){(void)co_await com(link,3,{call(1),call(2)});result=static_cast<std::uint32_t>(co_await com(link,0,{call(4),destination}));} // SetHlinkSite、QueryInterface
                            (void)co_await release(link);
                        }else if(index>0 && tymed==1 && handle){
                            const auto locked=co_await api("kernel32.dll","GlobalLock",{handle});
                            if(locked){
                                const auto url=index==1?read_utf16(m,GuestAddress{locked},32768):ansi_to_utf16_lossy(read_ansi(m,locked,32768));
                                (void)co_await api("kernel32.dll","GlobalUnlock",{handle});
                                result=static_cast<std::uint32_t>(co_await api("hlink.dll","HlinkCreateFromString",{text(url),0,0,call(1),call(2),0,call(4),destination}));
                            }else result=e_fail;
                        }
                        (void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
                        co_return finish(result);
                    }
                    co_return finish(status);
                }
                if(name=="HlinkClone"){
                    // (IHlink*, riid, IHlinkSite*, dwSiteData, ppvObj)：經 IHlink 介面讀出內容，moniker 以持久化再還原取得獨立複本（不能持久化時共用）。
                    if(!call(4))co_return finish(e_invalidarg);m.store(GuestAddress{call(4)},bits,0);if(!call(0) || !call(1))co_return finish(e_invalidarg);
                    const auto source=call(0);const auto moniker_out=cell(),location_out=cell(),friendly_out=cell(),frame_out=cell(),params_out=cell();
                    const auto hr=static_cast<std::uint32_t>(co_await com(source,6,{0,moniker_out,location_out}));if(failed(hr))co_return finish(hr);
                    HlinkState init;init.moniker=pointer_at(moniker_out);init.location=co_await take_string(location_out);
                    if(!failed(co_await com(source,10,{0,friendly_out})))init.friendly=co_await take_string(friendly_out);
                    if(!failed(co_await com(source,12,{frame_out})))init.frame=co_await take_string(frame_out);
                    if(!failed(co_await com(source,16,{params_out})))init.params=co_await take_string(params_out);
                    if(init.moniker){
                        const auto first=cell();
                        if(!failed(co_await api("ole32.dll","CreateStreamOnHGlobal",{0,1,first}))){
                            const auto writer=pointer_at(first);const auto global=cell(),second=cell();
                            if(!failed(co_await api("ole32.dll","OleSaveToStream",{init.moniker,writer})) && !failed(co_await api("ole32.dll","GetHGlobalFromStream",{writer,global})) &&
                               !failed(co_await api("ole32.dll","CreateStreamOnHGlobal",{pointer_at(global),0,second}))){
                                const auto reader=pointer_at(second);const auto copy=cell();
                                if(!failed(co_await api("ole32.dll","OleLoadFromStream",{reader,bytes(iid_moniker),copy})) && pointer_at(copy)){
                                    (void)co_await release(init.moniker);init.moniker=pointer_at(copy);}
                                (void)co_await release(reader);
                            }
                            (void)co_await release(writer);
                        }
                    }
                    init.site=call(2);init.site_data=static_cast<std::uint32_t>(call(3));
                    co_return finish(co_await make_hlink(std::move(init),true,guid_at(call(1)),call(4)));
                }
                if(name=="HlinkCreateBrowseContext"){
                    // (pUnkOuter, riid, ppvObj)
                    if(!call(2))co_return finish(e_invalidarg);m.store(GuestAddress{call(2)},bits,0);if(call(0))co_return finish(class_e_noaggregation);if(!call(1))co_return finish(e_invalidarg);
                    std::uint64_t object=0;const auto hr=create_hlink_instance(m,1,guid_at(call(1)),object);m.store(GuestAddress{call(2)},bits,object);co_return finish(hr);
                }
                if(name=="HlinkNavigate"){
                    // (IHlink*, IHlinkFrame*, grfHLNF, IBindCtx*, IBindStatusCallback*, IHlinkBrowseContext*)：有框架時交給 IHlinkFrame::Navigate，否則 IHlink::Navigate。
                    if(call(1))co_return finish(co_await com(call(1),5,{call(2),call(3),call(4),call(0)}));
                    if(!call(0))co_return finish(e_invalidarg);
                    co_return finish(co_await com(call(0),14,{call(2),call(3),call(4),call(5)}));
                }
                if(name=="HlinkNavigateToStringReference"){
                    // (目標, 位置, IHlinkSite*, dwSiteData, IHlinkFrame*, grfHLNF, IBindCtx*, IBindStatusCallback*, IHlinkBrowseContext*)
                    const auto out=cell();
                    const auto hr=static_cast<std::uint32_t>(co_await api("hlink.dll","HlinkCreateFromString",{call(0),call(1),0,call(2),call(3),0,bytes(iid_hlink),out}));
                    if(failed(hr))co_return finish(hr);const auto link=pointer_at(out);
                    const auto result=co_await api("hlink.dll","HlinkNavigate",{link,call(4),call(5),call(6),call(7),call(8)});(void)co_await release(link);co_return finish(result);
                }
                if(name=="HlinkOnNavigate"){
                    // (IHlinkFrame*, IHlinkBrowseContext*, grfHLNF, 目標 moniker, 位置, 易記名稱, puHLID)：先更新瀏覽內容，再通知框架。
                    std::uint64_t hr=s_ok;
                    if(call(1)){hr=co_await com(call(1),9,{call(2),call(3),call(4),call(5),call(6)});if(failed(hr))co_return finish(hr);}
                    if(call(0))hr=co_await com(call(0),6,{call(2),call(3),call(4),call(5),0});
                    co_return finish(hr);
                }
                if(name=="HlinkUpdateStackItem"){
                    // (IHlinkFrame*, IHlinkBrowseContext*, uHLID, 目標 moniker, 位置, 易記名稱)
                    if(call(0))co_return finish(co_await com(call(0),7,{call(2),call(3),call(4),call(5)}));
                    if(call(1))co_return finish(co_await com(call(1),10,{call(2),call(3),call(4),call(5)}));
                    co_return finish(e_invalidarg);
                }
                if(name=="HlinkOnRenameDocument"){
                    // (dwReserved, IHlinkBrowseContext*, pimkOld, pimkNew)：導覽堆疊中目標是舊 moniker 的項目改為新 moniker。
                    const auto browse=call(1),old_moniker=call(2),new_moniker=call(3);if(!browse || !old_moniker || !new_moniker)co_return finish(e_invalidarg);
                    if(m.load(GuestAddress{browse},bits)==hlink_vtables_[2] && context_of(browse)){
                        std::vector<std::pair<std::uint32_t,std::uint64_t>> items;for(const auto& item:context_of(browse)->stack)items.emplace_back(item.id,item.moniker);
                        for(const auto& item:items)(void)co_await addref(item.second);
                        std::vector<std::uint32_t> renamed;for(const auto& item:items)if(co_await equal(item.second,old_moniker))renamed.push_back(item.first);
                        for(const auto& item:items)(void)co_await release(item.second);
                        std::vector<std::uint64_t> dropped;
                        if(auto* c=context_of(browse))
                            for(auto& item:c->stack)if(std::find(renamed.begin(),renamed.end(),item.id)!=renamed.end()){dropped.push_back(item.moniker);item.moniker=new_moniker;}
                        for(std::size_t i=0;i<dropped.size();++i)(void)co_await addref(new_moniker);
                        for(const auto p:dropped)(void)co_await release(p);
                        co_return finish(s_ok);
                    }
                    // 其他實作的瀏覽內容：經 EnumNavigationStack、GetHlink 與 UpdateHlink。
                    const auto enum_out=cell();const auto hr=static_cast<std::uint32_t>(co_await com(browse,11,{0,0,enum_out}));if(failed(hr))co_return finish(hr);
                    const auto enumerator=pointer_at(enum_out);const auto item=scratch(2*unit),fetched=scratch(4); // HLITEM｛uHLID, pwzFriendlyName｝
                    std::vector<std::uint32_t> ids;
                    for(unsigned guard=0;guard<4096;++guard){
                        m.fill(GuestAddress{item},0,2*unit);if(static_cast<std::uint32_t>(co_await com(enumerator,3,{1,item,fetched}))!=s_ok)break;
                        ids.push_back(static_cast<std::uint32_t>(m.load(GuestAddress{item},32)));
                        if(const auto label=pointer_at(item+unit))(void)co_await api("ole32.dll","CoTaskMemFree",{label});
                    }
                    (void)co_await release(enumerator);
                    for(const auto id:ids){
                        const auto link_out=cell();if(failed(co_await com(browse,13,{id,link_out})))continue;const auto link=pointer_at(link_out);
                        const auto moniker_out=cell(),location_out=cell(),friendly_out=cell();
                        if(!failed(co_await com(link,6,{0,moniker_out,location_out}))){
                            const auto moniker=pointer_at(moniker_out);const auto location=co_await take_string(location_out);
                            if(co_await equal(moniker,old_moniker)){
                                std::optional<std::u16string> friendly;if(!failed(co_await com(link,10,{1,friendly_out})))friendly=co_await take_string(friendly_out); // HLFNAMEF_TRYCACHE
                                (void)co_await com(browse,10,{id,new_moniker,location?text(*location):0,friendly?text(*friendly):0});
                            }
                            (void)co_await release(moniker);
                        }
                        (void)co_await release(link);
                    }
                    co_return finish(s_ok);
                }
                if(name=="HlinkResolveMonikerForData" || name=="HlinkResolveStringForData"){
                    // (參考, reserved, IBindCtx*, cFmtetc, rgFmtetc, IBindStatusCallback*, pimkBase)：登錄格式列舉與狀態回呼後 BindToStorage（可能非同步完成）。
                    const auto bind=call(2),count=call(3),formats=call(4),callback=call(5),base=call(6);
                    if(!call(0) || !bind || (count && !formats))co_return finish(e_invalidarg);
                    std::uint64_t moniker=call(0);bool owned=false;
                    if(name=="HlinkResolveStringForData"){
                        const auto out=cell();std::uint32_t status=0;
                        if(base)status=static_cast<std::uint32_t>(co_await api("urlmon.dll","CreateURLMoniker",{base,call(0),out}));
                        else status=static_cast<std::uint32_t>(co_await api("hlink.dll","HlinkParseDisplayName",{bind,call(0),0,0,out}));
                        if(failed(status))co_return finish(status);moniker=pointer_at(out);owned=true;
                    }else if(base){
                        const auto out=cell();const auto status=static_cast<std::uint32_t>(co_await com(base,11,{moniker,0,out}));if(failed(status))co_return finish(status);
                        moniker=pointer_at(out);owned=true;
                    }
                    std::uint32_t hr=s_ok;
                    if(count){
                        const auto out=cell();hr=static_cast<std::uint32_t>(co_await api("urlmon.dll","CreateFormatEnumerator",{count,formats,out}));
                        if(!failed(hr)){const auto enumerator=pointer_at(out);hr=static_cast<std::uint32_t>(co_await api("urlmon.dll","RegisterFormatEnumerator",{bind,enumerator,0}));(void)co_await release(enumerator);}
                    }
                    if(!failed(hr) && callback)hr=static_cast<std::uint32_t>(co_await api("urlmon.dll","RegisterBindStatusCallback",{bind,callback,0,0}));
                    if(!failed(hr)){const auto out=cell();hr=static_cast<std::uint32_t>(co_await com(moniker,9,{bind,0,bytes(iid_unknown),out}));if(!failed(hr))(void)co_await release(pointer_at(out));}
                    if(owned)(void)co_await release(moniker);
                    co_return finish(hr);
                }
                if(name=="HlinkParseDisplayName"){
                    // (IBindCtx*, 顯示名稱, fNoForceAbs, pcchEaten, IMoniker**)：file: URL 轉成路徑建 file moniker；其他先 MkParseDisplayName，失敗時建 URL moniker。
                    if(!call(4))co_return finish(e_invalidarg);m.store(GuestAddress{call(4)},bits,0);if(call(3))m.store(GuestAddress{call(3)},32,0);if(!call(1))co_return finish(e_invalidarg);
                    const auto display=read_utf16(m,GuestAddress{call(1)},32768);std::uint32_t hr=e_fail,eaten=0;
                    if(lower(std::u16string_view(display).substr(0,5))==u"file:"){
                        const auto path_at=scratch(2*32768),size_at=scratch(4);m.store(GuestAddress{size_at},32,32768);std::u16string path;
                        if(!failed(co_await api("shlwapi.dll","PathCreateFromUrlW",{call(1),path_at,size_at,0})))path=read_utf16(m,GuestAddress{path_at},32768);
                        else{path=display.substr(5);while(path.starts_with(u"/"))path.erase(0,1);}
                        hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateFileMoniker",{text(path),call(4)}));if(!failed(hr))eaten=static_cast<std::uint32_t>(display.size());
                    }else{
                        std::uint64_t bind=call(0);const auto context=cell();
                        if(!bind && !failed(co_await api("ole32.dll","CreateBindCtx",{0,context})))bind=pointer_at(context);
                        if(bind){
                            const auto count=scratch(4);hr=static_cast<std::uint32_t>(co_await api("ole32.dll","MkParseDisplayName",{bind,call(1),count,call(4)}));
                            eaten=static_cast<std::uint32_t>(m.load(GuestAddress{count},32));if(!call(0))(void)co_await release(bind);
                        }
                        if(failed(hr) || !pointer_at(call(4))){
                            m.store(GuestAddress{call(4)},bits,0);hr=static_cast<std::uint32_t>(co_await api("urlmon.dll","CreateURLMoniker",{0,call(1),call(4)}));
                            eaten=failed(hr)?0:static_cast<std::uint32_t>(display.size());
                        }
                    }
                    if(call(3))m.store(GuestAddress{call(3)},32,eaten);
                    co_return finish(hr);
                }
                if(name=="HlinkCreateExtensionServices"){
                    // (附加標頭, hwnd, 使用者名稱, 密碼, pUnkOuter, riid, ppvObj)
                    if(!call(6))co_return finish(e_invalidarg);m.store(GuestAddress{call(6)},bits,0);if(call(4))co_return finish(class_e_noaggregation);if(!call(5))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(5));unsigned face=3;
                    if(iid==iid_unknown || iid==iid_extension_services)face=0;else if(iid==iid_http_negotiate)face=1;else if(iid==iid_authenticate)face=2;
                    if(face>2)co_return finish(e_nointerface);
                    auto headers=request_headers(nonempty(string_at(call(0))));auto user=string_at(call(2));auto password=string_at(call(3));
                    const auto object=create_hlink_object(m,3);auto& extension=hlink_extensions_.at(object);
                    extension.headers=std::move(headers);extension.window=call(1);extension.user=std::move(user);extension.password=std::move(password);
                    m.store(GuestAddress{call(6)},bits,object+face*unit);co_return finish(s_ok);
                }
                if(name=="HlinkPreprocessMoniker"){
                    // (IBindCtx*, pimkIn, ppimkOut)：沒有需要預先改寫的 moniker 形式（與 HlinkTranslateURL 相同），傳回原 moniker。
                    if(!call(2))co_return finish(e_invalidarg);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    m.store(GuestAddress{call(2)},bits,call(1));(void)co_await addref(call(1));co_return finish(s_ok);
                }
                if(name=="OleSaveToStreamEx"){
                    // (IUnknown*, IStream*, fClearDirty)：與 OleSaveToStream 相同寫入 CLSID 與 IPersistStream::Save，但由呼叫者決定是否清除變更旗標；NULL 物件寫入 CLSID_NULL。
                    if(!call(1))co_return finish(e_invalidarg);
                    if(!call(0))co_return finish(co_await api("ole32.dll","WriteClassStm",{call(1),bytes(Guid{})}));
                    const auto out=cell();auto hr=static_cast<std::uint32_t>(co_await com(call(0),0,{bytes(iid_persist_stream),out}));if(failed(hr))co_return finish(hr);
                    const auto persist=pointer_at(out);const auto clsid=scratch(16);
                    hr=static_cast<std::uint32_t>(co_await com(persist,3,{clsid}));
                    if(!failed(hr))hr=static_cast<std::uint32_t>(co_await api("ole32.dll","WriteClassStm",{call(1),clsid}));
                    if(!failed(hr))hr=static_cast<std::uint32_t>(co_await com(persist,6,{call(1),call(2)?1U:0U}));
                    (void)co_await release(persist);co_return finish(hr);
                }
                if(name=="HlinkSetSpecialReference"){
                    // (uReference, 參考)：HLSR_HOME 0／HLSR_SEARCHPAGE 1 寫入 HKCU\Software\Microsoft\Internet Explorer\Main 的 "Start Page"／"Search Page"
                    // （HlinkGetSpecialReference 讀同一位置）；HLSR_HISTORYFOLDER 2 未提供。
                    const auto reference=static_cast<std::uint32_t>(call(0));if(reference>2)co_return finish(e_invalidarg);if(reference==2)co_return finish(e_notimpl);
                    if(!call(1))co_return finish(e_invalidarg);const auto data=utf16_bytes(read_utf16(m,GuestAddress{call(1)},8192));
                    const std::uint64_t current_user=x86_?0x80000001ULL:0xffffffff80000001ULL;
                    const auto status=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegSetKeyValueW",
                        {current_user,text(u"Software\\Microsoft\\Internet Explorer\\Main"),text(reference?u"Search Page":u"Start Page"),1,bytes(data),data.size()}));
                    co_return finish(status?0x80070000U|(status&0xffffU):s_ok);
                }
                if(name=="HlinkCreateShortcut" || name=="HlinkCreateShortcutFromMoniker" || name=="HlinkCreateShortcutFromString"){
                    const auto flags=static_cast<std::uint32_t>(call(0));std::u16string url;std::optional<std::u16string> location,friendly;unsigned next=3;
                    if(name=="HlinkCreateShortcut"){
                        // (grfHLSHORTCUTF, IHlink*, 目錄, 檔名, ppwzShortcutFile, dwReserved)
                        if(!call(1))co_return finish(e_invalidarg);const auto target_out=cell(),location_out=cell(),friendly_out=cell();
                        const auto hr=static_cast<std::uint32_t>(co_await com(call(1),8,{0,target_out,location_out}));if(failed(hr))co_return finish(hr);
                        url=(co_await take_string(target_out)).value_or(u"");location=co_await take_string(location_out);
                        if(!failed(co_await com(call(1),10,{1,friendly_out})))friendly=co_await take_string(friendly_out);
                        next=2;
                    }else if(name=="HlinkCreateShortcutFromMoniker"){
                        // (grfHLSHORTCUTF, IMoniker*, 位置, 目錄, 檔名, ppwzShortcutFile, dwReserved)
                        if(!call(1))co_return finish(e_invalidarg);url=(co_await display_name(call(1))).value_or(u"");location=string_at(call(2));
                    }else{url=string_at(call(1)).value_or(u"");location=string_at(call(2));} // (grfHLSHORTCUTF, 目標, 位置, 目錄, 檔名, ppwzShortcutFile, dwReserved)
                    co_return finish(co_await write_shortcut(flags,std::move(url),std::move(location),string_at(call(next)),string_at(call(next+1)),std::move(friendly),call(next+2)));
                }
                if(name=="HlinkResolveShortcut" || name=="HlinkResolveShortcutToMoniker" || name=="HlinkResolveShortcutToString"){
                    const bool to_object=name=="HlinkResolveShortcut";
                    if(to_object){if(!call(5))co_return finish(e_invalidarg);m.store(GuestAddress{call(5)},bits,0);}else{put(call(1),0);put(call(2),0);}
                    if(!call(0))co_return finish(e_invalidarg);const auto path=read_utf16(m,GuestAddress{call(0)},32768);
                    if(!co_await file_exists(path))co_return finish(file_not_found);
                    const auto url=co_await shortcut_url(path);if(!url)co_return finish(e_fail);
                    // HlinkResolveShortcut(捷徑檔, IHlinkSite*, dwSiteData, pUnkOuter, riid, ppvObj)：與 HlinkCreateFromString 相同（'#' 之後是位置）。
                    if(to_object)co_return finish(co_await api("hlink.dll","HlinkCreateFromString",{text(*url),0,0,call(1),call(2),call(3),call(4),call(5)}));
                    std::u16string target=*url;std::optional<std::u16string> location;
                    if(const auto hash=target.find(u'#');hash!=target.npos){location=target.substr(hash+1);target.resize(hash);}
                    if(name=="HlinkResolveShortcutToString"){
                        // (捷徑檔, 目標**, 位置**)
                        if(call(1)){const auto copy=co_await task_string(target);m.store(GuestAddress{call(1)},bits,copy);}
                        if(call(2)){const auto copy=co_await task_string(location);m.store(GuestAddress{call(2)},bits,copy);}
                        co_return finish(s_ok);
                    }
                    // HlinkResolveShortcutToMoniker(捷徑檔, IMoniker**, 位置**)
                    if(!call(1))co_return finish(e_invalidarg);
                    const auto parsed=co_await parse_target(target);if(failed(parsed.first))co_return finish(parsed.first);
                    m.store(GuestAddress{call(1)},bits,parsed.second);
                    if(call(2)){const auto copy=co_await task_string(location);m.store(GuestAddress{call(2)},bits,copy);}
                    co_return finish(s_ok);
                }
                if(name=="HlinkGetValueFromParams"){
                    // (參數字串, 名稱, 值**)
                    if(!call(2))co_return finish(e_invalidarg);m.store(GuestAddress{call(2)},bits,0);if(!call(0) || !call(1))co_return finish(e_invalidarg);
                    const auto value=parameter_value(read_utf16(m,GuestAddress{call(0)},32768),read_utf16(m,GuestAddress{call(1)},1024));if(!value)co_return finish(e_fail);
                    const auto copy=co_await task_string(value);m.store(GuestAddress{call(2)},bits,copy);co_return finish(s_ok);
                }
                throw HostCallFault("未知的 hlink 匯出函式");
            }
            if(family=="internal-hlink" || family=="internal-hlink-persist"){
                const bool persist_face=family=="internal-hlink-persist";const auto self=persist_face?call(0)-unit:call(0);
                if(m.load(GuestAddress{call(0)},bits)!=hlink_vtables_[persist_face?1:0] || !hlink_of(self))co_return finish(e_unexpected);
                auto* h=hlink_of(self); // 每次 co_await 之後重新取得
                if(name=="QueryInterface"){
                    if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(1));std::uint64_t face=0;
                    if(iid==iid_unknown || iid==iid_hlink)face=self;else if(iid==iid_persist || iid==iid_persist_stream)face=self+unit;
                    if(!face)co_return finish(e_nointerface);++h->references;m.store(GuestAddress{call(2)},bits,face);co_return finish(s_ok);
                }
                if(name=="AddRef")co_return finish(++h->references);
                if(name=="Release"){
                    const auto left=--h->references;
                    if(!left){const auto old=std::move(*h);hlinks_.erase(self);(void)free_heap(m,self,s);(void)co_await release(old.moniker);(void)co_await release(old.site);}
                    co_return finish(left);
                }
                if(persist_face){
                    if(name=="GetClassID"){if(!call(1))co_return finish(e_invalidarg);m.write(GuestAddress{call(1)},clsid_std_hlink);co_return finish(s_ok);}
                    if(name=="IsDirty")co_return finish(h->dirty?s_ok:s_false);
                    if(name=="Load"){if(!call(1))co_return finish(e_invalidarg);co_return finish(co_await load_hlink(self,call(1)));}
                    if(name=="Save"){if(!call(1))co_return finish(e_invalidarg);co_return finish(co_await save_hlink(self,call(1),call(2)!=0));}
                    // GetSizeMax(ULARGE_INTEGER*)：標頭、各字串與 moniker（CLSID＋它的 GetSizeMax）。
                    if(!call(1))co_return finish(e_invalidarg);
                    std::uint64_t size=8;for(const auto* value:{&h->friendly,&h->frame,&h->location})if(*value)size+=4+2*((*value)->size()+1);
                    const auto moniker=h->moniker;
                    if(moniker){
                        (void)co_await addref(moniker);const auto out=scratch(8);const auto hr=static_cast<std::uint32_t>(co_await com(moniker,7,{out}));(void)co_await release(moniker);
                        if(failed(hr))co_return finish(hr);size+=16+m.load(GuestAddress{out},64);
                    }
                    m.store(GuestAddress{call(1)},64,size);co_return finish(s_ok);
                }
                if(name=="SetHlinkSite"){
                    // (IHlinkSite*, dwSiteData)
                    const auto old=h->site;h->site=call(1);h->site_data=static_cast<std::uint32_t>(call(2));
                    (void)co_await addref(call(1));(void)co_await release(old);co_return finish(s_ok);
                }
                if(name=="GetHlinkSite"){
                    // (IHlinkSite**, pdwSiteData)
                    const auto site=h->site;const auto site_data=h->site_data;
                    if(call(2))m.store(GuestAddress{call(2)},32,site_data);
                    if(call(1)){m.store(GuestAddress{call(1)},bits,site);(void)co_await addref(site);}
                    co_return finish(s_ok);
                }
                if(name=="SetMonikerReference" || name=="SetStringReference"){
                    // (grfHLSETF：HLINKSETF_TARGET 1／HLINKSETF_LOCATION 2, 目標, 位置)
                    const auto flags=static_cast<std::uint32_t>(call(1));if(flags&~3U)co_return finish(e_invalidarg);
                    std::optional<std::u16string> location;if(flags&2U)location=nonempty(string_at(call(3)));
                    std::uint64_t moniker=0;
                    if(flags&1U){
                        if(name=="SetMonikerReference"){moniker=call(2);(void)co_await addref(moniker);}
                        else{const auto parsed=co_await parse_target(string_at(call(2)).value_or(u""));if(failed(parsed.first))co_return finish(parsed.first);moniker=parsed.second;}
                    }
                    auto* now=hlink_of(self);if(!now){(void)co_await release(moniker);co_return finish(e_unexpected);}
                    std::uint64_t old=0;if(flags&1U){old=now->moniker;now->moniker=moniker;}if(flags&2U)now->location=std::move(location);now->dirty=true;
                    (void)co_await release(old);co_return finish(s_ok);
                }
                if(name=="GetMonikerReference" || name=="GetStringReference"){
                    // (dwWhichRef：HLINKGETREF_DEFAULT 0／ABSOLUTE 1／RELATIVE 2, 目標**, 位置**)
                    const auto which=static_cast<std::uint32_t>(call(1));put(call(2),0);put(call(3),0);if(which>2)co_return finish(e_invalidarg);
                    const auto location=h->location;
                    if(call(2)){
                        const auto reference=co_await reference_moniker(self,which);if(failed(reference.first))co_return finish(reference.first);
                        if(name=="GetMonikerReference")m.store(GuestAddress{call(2)},bits,reference.second);
                        else{const auto display=co_await display_name(reference.second);(void)co_await release(reference.second);
                            const auto copy=co_await task_string(display);m.store(GuestAddress{call(2)},bits,copy);}
                    }
                    if(call(3)){const auto copy=co_await task_string(location);m.store(GuestAddress{call(3)},bits,copy);}
                    co_return finish(s_ok);
                }
                if(name=="SetFriendlyName" || name=="SetTargetFrameName" || name=="SetAdditionalParams"){
                    auto value=nonempty(string_at(call(1)));auto& field=name=="SetFriendlyName"?h->friendly:name=="SetTargetFrameName"?h->frame:h->params;
                    field=std::move(value);h->dirty=true;co_return finish(s_ok);
                }
                if(name=="GetFriendlyName"){
                    // (grfHLFNAMEF, 名稱**)：有快取的易記名稱就用它；要求目標名稱（TRYPRETTYTARGET 2／TRYFULLTARGET 4）或沒有快取時，用目標 moniker 的顯示名稱。
                    if(!call(2))co_return finish(e_invalidarg);m.store(GuestAddress{call(2)},bits,0);
                    const auto flags=static_cast<std::uint32_t>(call(1));auto value=h->friendly;
                    if(!value || (flags&6U)){
                        const auto reference=co_await reference_moniker(self,0);
                        if(!failed(reference.first) && reference.second){if(auto display=co_await display_name(reference.second))value=std::move(display);(void)co_await release(reference.second);}
                    }
                    const auto copy=co_await task_string(value);m.store(GuestAddress{call(2)},bits,copy);co_return finish(s_ok);
                }
                if(name=="GetTargetFrameName" || name=="GetAdditionalParams"){
                    if(!call(1))co_return finish(e_invalidarg);m.store(GuestAddress{call(1)},bits,0);
                    const auto value=name=="GetTargetFrameName"?h->frame:h->params;if(!value)co_return finish(s_false);
                    const auto copy=co_await task_string(value);m.store(GuestAddress{call(1)},bits,copy);co_return finish(s_ok);
                }
                if(name=="GetMiscStatus"){
                    // HLINKMISC_RELATIVE 1：目標 moniker 的顯示名稱不是絕對位置。
                    if(!call(1))co_return finish(e_invalidarg);const auto moniker=h->moniker;std::uint32_t status=0;
                    if(moniker){(void)co_await addref(moniker);const auto display=co_await display_name(moniker);(void)co_await release(moniker);if(!display || !absolute_name(*display))status=1;}
                    m.store(GuestAddress{call(1)},32,status);co_return finish(s_ok);
                }
                if(name=="Navigate"){
                    // (grfHLNF, IBindCtx*, IBindStatusCallback*, IHlinkBrowseContext*)
                    const auto flags=call(1),user_context=call(2),callback=call(3),browse=call(4);
                    const auto site=h->site;const auto site_data=h->site_data;const auto location=h->location,frame=h->frame;const bool has_moniker=h->moniker!=0;
                    (void)co_await addref(site);
                    const std::uint64_t location_at=location?text(*location):0,frame_at=frame?text(*frame):0;
                    std::uint32_t hr=e_fail;
                    if(!has_moniker){
                        // 文件內跳躍：站台的 SID_SContainer 服務提供目前文件的 IHlinkTarget。
                        if(site){
                            const auto out=cell();hr=static_cast<std::uint32_t>(co_await com(site,3,{site_data,bytes(sid_container),bytes(iid_hlink_target),out}));
                            if(!failed(hr)){
                                const auto target=pointer_at(out);if(browse)(void)co_await com(target,3,{browse});
                                hr=static_cast<std::uint32_t>(co_await com(target,5,{flags,location_at}));(void)co_await release(target);
                            }
                        }
                    }else{
                        const auto reference=co_await reference_moniker(self,1);hr=reference.first;const auto moniker=reference.second;
                        if(!failed(hr) && moniker){
                            std::uint64_t object=0;
                            if(browse){const auto out=cell();if(static_cast<std::uint32_t>(co_await com(browse,4,{moniker,1,out}))==s_ok)object=pointer_at(out);}
                            if(!object){
                                std::uint64_t bind=user_context;const auto context=cell();
                                if(!bind){hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,context}));bind=failed(hr)?0:pointer_at(context);}
                                if(bind){
                                    bool registered=false;
                                    if(callback)registered=!failed(co_await api("urlmon.dll","RegisterBindStatusCallback",{bind,callback,0,0}));
                                    const auto out=cell();hr=static_cast<std::uint32_t>(co_await com(moniker,8,{bind,0,bytes(iid_unknown),out}));if(!failed(hr))object=pointer_at(out);
                                    if(registered && hr!=e_pending)(void)co_await api("urlmon.dll","RevokeBindStatusCallback",{bind,callback});
                                    if(!user_context)(void)co_await release(bind);
                                }
                            }
                            if(object){
                                const auto out=cell();hr=static_cast<std::uint32_t>(co_await com(object,0,{bytes(iid_hlink_target),out}));(void)co_await release(object);
                                if(!failed(hr)){
                                    const auto target=pointer_at(out);if(browse)(void)co_await com(target,3,{browse});
                                    hr=static_cast<std::uint32_t>(co_await com(target,5,{flags,location_at}));(void)co_await release(target);
                                }
                            }
                            // 目標不是可繫結的超連結目標（一般網頁、文件）：與 HlinkSimpleNavigateToString 相同交給外殼開啟。
                            if(failed(hr) && hr!=e_pending){
                                if(const auto display=co_await display_name(moniker))
                                    hr=static_cast<std::uint32_t>(co_await api("urlmon.dll","HlinkSimpleNavigateToString",{text(*display),location_at,frame_at,0,0,0,flags,0}));
                            }
                            (void)co_await release(moniker);
                        }
                    }
                    if(site)(void)co_await com(site,6,{site_data,0,hr,0}); // OnNavigationComplete
                    (void)co_await release(site);co_return finish(hr);
                }
                throw HostCallFault("未知的 IHlink 方法");
            }
            if(family=="internal-hlink-context"){
                const auto self=call(0);if(m.load(GuestAddress{self},bits)!=hlink_vtables_[2] || !context_of(self))co_return finish(e_unexpected);
                auto* c=context_of(self); // 每次 co_await 之後重新取得
                if(name=="QueryInterface"){
                    if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(1));if(iid!=iid_unknown && iid!=iid_browse_context)co_return finish(e_nointerface);
                    ++c->references;m.store(GuestAddress{call(2)},bits,self);co_return finish(s_ok);
                }
                if(name=="AddRef")co_return finish(++c->references);
                if(name=="Release"){
                    const auto left=--c->references;
                    if(!left){auto old=std::move(*c);hlink_contexts_.erase(self);(void)free_heap(m,self,s);(void)co_await release_browse(std::move(old));}
                    co_return finish(left);
                }
                if(name=="Register"){
                    // (reserved, IUnknown*, IMoniker*, pdwRegister)
                    if(!call(4))co_return finish(e_invalidarg);m.store(GuestAddress{call(4)},32,0);if(!call(2) || !call(3))co_return finish(e_invalidarg);
                    if(c->registered.size()>=4096)co_return finish(e_outofmemory);
                    auto cookie=c->next_cookie++;while(!cookie || c->registered.contains(cookie))cookie=c->next_cookie++;
                    m.store(GuestAddress{call(4)},32,cookie);c->registered.emplace(cookie,std::pair<std::uint64_t,std::uint64_t>{call(2),call(3)});
                    (void)co_await addref(call(2));(void)co_await addref(call(3));co_return finish(s_ok);
                }
                if(name=="GetObject"){
                    // (IMoniker*, fBindIfRootRegistered, IUnknown**)：先找登錄的物件；要求時，登錄的 moniker 是所求 moniker 的前綴就直接繫結。
                    if(!call(3))co_return finish(e_invalidarg);m.store(GuestAddress{call(3)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    std::vector<std::pair<std::uint64_t,std::uint64_t>> entries;for(const auto& entry:c->registered)entries.push_back(entry.second);
                    for(const auto& entry:entries){(void)co_await addref(entry.first);(void)co_await addref(entry.second);}
                    std::uint64_t found=0;bool root=false;
                    for(const auto& entry:entries){
                        if(found)break;
                        if(co_await equal(call(1),entry.second)){found=entry.first;(void)co_await addref(found);}
                        else if(!root && call(2)){
                            const auto prefix=cell();if(static_cast<std::uint32_t>(co_await com(call(1),18,{entry.second,prefix}))==mk_s_him)root=true; // CommonPrefixWith
                            (void)co_await release(pointer_at(prefix));
                        }
                    }
                    for(const auto& entry:entries){(void)co_await release(entry.first);(void)co_await release(entry.second);}
                    if(found){m.store(GuestAddress{call(3)},bits,found);co_return finish(s_ok);}
                    if(!root)co_return finish(mk_e_unavailable);
                    const auto context=cell();auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,context}));if(failed(hr))co_return finish(hr);
                    const auto bind=pointer_at(context);hr=static_cast<std::uint32_t>(co_await com(call(1),8,{bind,0,bytes(iid_unknown),call(3)}));(void)co_await release(bind);
                    co_return finish(hr);
                }
                if(name=="Revoke"){
                    const auto entry=c->registered.find(static_cast<std::uint32_t>(call(1)));if(entry==c->registered.end())co_return finish(e_invalidarg);
                    const auto value=entry->second;c->registered.erase(entry);(void)co_await release(value.first);(void)co_await release(value.second);co_return finish(s_ok);
                }
                // HLBWINFO：cbSize、grfHLBWIF、rcFramePos、rcDocPos、hltbinfo（uDockType＋rcTbPos），共 60 位元組。
                if(name=="SetBrowseWindowInfo"){
                    if(!call(1))co_return finish(e_invalidarg);const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{call(1)},32));if(size<4)co_return finish(e_invalidarg);
                    std::vector<std::uint8_t> info(std::min<std::uint32_t>(size,60));m.read(GuestAddress{call(1)},std::span<std::uint8_t>(info));c->window_info=std::move(info);
                    co_return finish(s_ok);
                }
                if(name=="GetBrowseWindowInfo"){
                    if(!call(1))co_return finish(e_invalidarg);
                    if(c->window_info.empty())m.store(GuestAddress{call(1)},32,0);else m.write(GuestAddress{call(1)},c->window_info);
                    co_return finish(s_ok);
                }
                if(name=="SetInitialHlink"){
                    // (目標 moniker, 位置, 易記名稱)：只能在堆疊還是空的時候設定。
                    if(!c->stack.empty())co_return finish(co_e_alreadyinitialized);
                    HlinkStackItem item;item.moniker=call(1);item.location=nonempty(string_at(call(2)));item.friendly=nonempty(string_at(call(3)));
                    item.id=next_id(*c);c->stack.push_back(std::move(item));c->current=0;
                    (void)co_await addref(call(1));co_return finish(s_ok);
                }
                if(name=="OnNavigateHlink"){
                    // (grfHLNF, 目標 moniker, 位置, 易記名稱, puHLID)：HLNF_NAVIGATINGBACK 4／FORWARD 8 移動目前位置並更新該項目，
                    // NAVIGATINGTOSTACKITEM 0x10 移到目標相同的項目，CREATENOHISTORY 0x20 取代目前項目；其他截掉目前位置之後的項目再加入新項目。
                    const auto flags=static_cast<std::uint32_t>(call(1));const auto moniker=call(2);if(call(5))m.store(GuestAddress{call(5)},32,0);
                    HlinkStackItem item;item.moniker=moniker;item.location=nonempty(string_at(call(3)));item.friendly=nonempty(string_at(call(4)));
                    std::optional<std::size_t> match;
                    if((flags&0x10U) && !c->stack.empty()){
                        std::vector<std::uint64_t> monikers;for(const auto& entry:c->stack)monikers.push_back(entry.moniker);
                        for(const auto p:monikers)(void)co_await addref(p);
                        for(std::size_t i=0;i<monikers.size() && !match;++i)if(co_await equal(monikers[i],moniker))match=i;
                        for(const auto p:monikers)(void)co_await release(p);
                        c=context_of(self);if(!c)co_return finish(e_unexpected);
                        if(match && (*match>=c->stack.size() || c->stack[*match].moniker!=monikers[*match]))match.reset(); // 比對期間堆疊已變動
                    }
                    std::vector<std::uint64_t> dropped;
                    const auto replace_item=[&](HlinkStackItem& entry){dropped.push_back(entry.moniker);entry.moniker=item.moniker;entry.location=item.location;entry.friendly=item.friendly;};
                    if(c->stack.empty()){item.id=next_id(*c);c->stack.push_back(item);c->current=0;}
                    else if((flags&0x4U) && c->current>0)replace_item(c->stack[--c->current]);
                    else if((flags&0x8U) && c->current+1<c->stack.size())replace_item(c->stack[++c->current]);
                    else if(match){c->current=*match;replace_item(c->stack[c->current]);}
                    else if(flags&0x20U)replace_item(c->stack[c->current]);
                    else{
                        for(auto i=c->current+1;i<c->stack.size();++i)dropped.push_back(c->stack[i].moniker);
                        c->stack.resize(c->current+1);item.id=next_id(*c);c->stack.push_back(item);c->current=c->stack.size()-1;
                        while(c->stack.size()>4096){dropped.push_back(c->stack.front().moniker);c->stack.erase(c->stack.begin());--c->current;} // 堆疊上限：丟掉最舊的項目
                    }
                    const auto id=c->stack[c->current].id;if(call(5))m.store(GuestAddress{call(5)},32,id);
                    (void)co_await addref(moniker);for(const auto p:dropped)(void)co_await release(p);
                    co_return finish(s_ok);
                }
                if(name=="UpdateHlink"){
                    // (uHLID, 目標 moniker, 位置, 易記名稱)
                    const auto index=locate(*c,static_cast<std::uint32_t>(call(1)));if(!index)co_return finish(e_invalidarg);
                    auto location=nonempty(string_at(call(3)));auto friendly=nonempty(string_at(call(4)));
                    auto& entry=c->stack[*index];const auto old=entry.moniker;entry.moniker=call(2);entry.location=std::move(location);entry.friendly=std::move(friendly);
                    (void)co_await addref(call(2));(void)co_await release(old);co_return finish(s_ok);
                }
                if(name=="EnumNavigationStack"){
                    // (reserved, grfHLFNAMEF, IEnumHLITEM**)：由最舊到最新列出 HLID 與易記名稱（沒有易記名稱或要求目標名稱時用顯示名稱）。
                    if(!call(3))co_return finish(e_invalidarg);m.store(GuestAddress{call(3)},bits,0);
                    const auto flags=static_cast<std::uint32_t>(call(2));const auto snapshot=c->stack;
                    for(const auto& entry:snapshot)(void)co_await addref(entry.moniker);
                    std::vector<std::pair<std::uint32_t,std::u16string>> items;
                    for(const auto& entry:snapshot){
                        auto label=entry.friendly;if(!label || (flags&6U)){if(auto display=co_await display_name(entry.moniker))label=std::move(display);}
                        items.emplace_back(entry.id,label.value_or(u""));
                    }
                    for(const auto& entry:snapshot)(void)co_await release(entry.moniker);
                    const auto object=create_hlink_object(m,2);hlink_enums_.at(object).items=std::move(items);m.store(GuestAddress{call(3)},bits,object);co_return finish(s_ok);
                }
                if(name=="QueryHlink"){
                    // (grfHLQF：HLQF_ISVALID 1／HLQF_ISCURRENT 2, uHLID)
                    const auto flags=static_cast<std::uint32_t>(call(1));const auto index=locate(*c,static_cast<std::uint32_t>(call(2)));
                    if(flags==1)co_return finish(index?s_ok:s_false);
                    if(flags==2)co_return finish(index && *index==c->current?s_ok:s_false);
                    co_return finish(e_invalidarg);
                }
                if(name=="GetHlink"){
                    if(!call(2))co_return finish(e_invalidarg);m.store(GuestAddress{call(2)},bits,0);
                    const auto index=locate(*c,static_cast<std::uint32_t>(call(1)));if(!index)co_return finish(e_fail);
                    const auto& entry=c->stack[*index];HlinkState init;init.moniker=entry.moniker;init.location=entry.location;init.friendly=entry.friendly;
                    co_return finish(co_await make_hlink(std::move(init),false,iid_hlink,call(2)));
                }
                if(name=="SetCurrentHlink"){
                    const auto index=locate(*c,static_cast<std::uint32_t>(call(1)));if(!index)co_return finish(e_fail);
                    c->current=*index;co_return finish(s_ok);
                }
                if(name=="Clone"){
                    // (pUnkOuter, riid, IUnknown**)：複製導覽堆疊、視窗資訊與登錄的物件（各加一個參考）。
                    if(!call(3))co_return finish(e_invalidarg);m.store(GuestAddress{call(3)},bits,0);if(call(1))co_return finish(class_e_noaggregation);if(!call(2))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(2));if(iid!=iid_unknown && iid!=iid_browse_context)co_return finish(e_nointerface);
                    auto copy=*c;copy.references=1;const auto object=create_hlink_object(m,1);hlink_contexts_.at(object)=copy;
                    for(const auto& entry:copy.stack)(void)co_await addref(entry.moniker);
                    for(const auto& entry:copy.registered){(void)co_await addref(entry.second.first);(void)co_await addref(entry.second.second);}
                    m.store(GuestAddress{call(3)},bits,object);co_return finish(s_ok);
                }
                if(name=="Close"){
                    // 釋放導覽堆疊與登錄的物件；瀏覽內容本身仍由參考數管理。
                    auto old=std::move(*c);c->stack.clear();c->registered.clear();c->window_info.clear();c->current=0;
                    (void)co_await release_browse(std::move(old));co_return finish(s_ok);
                }
                throw HostCallFault("未知的 IHlinkBrowseContext 方法");
            }
            if(family=="internal-hlink-enum"){
                const auto self=call(0);const auto found=hlink_enums_.find(self);
                if(m.load(GuestAddress{self},bits)!=hlink_vtables_[3] || found==hlink_enums_.end())co_return finish(e_unexpected);
                auto& state_of=found->second;
                if(name=="QueryInterface"){
                    if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(1));if(iid!=iid_unknown && iid!=iid_enum_hlitem)co_return finish(e_nointerface);
                    ++state_of.references;m.store(GuestAddress{call(2)},bits,self);co_return finish(s_ok);
                }
                if(name=="AddRef")co_return finish(++state_of.references);
                if(name=="Release"){const auto left=--state_of.references;if(!left){hlink_enums_.erase(found);(void)free_heap(m,self,s);}co_return finish(left);}
                if(name=="Next"){
                    // (celt, HLITEM*, pceltFetched)：易記名稱以 CoTaskMemAlloc 配置。
                    const auto wanted=static_cast<std::uint32_t>(call(1));const auto items=call(2),fetched=call(3);
                    if(fetched)m.store(GuestAddress{fetched},32,0);if(wanted && !items)co_return finish(e_invalidarg);if(wanted>1 && !fetched)co_return finish(e_invalidarg);
                    const auto first=state_of.position,last=std::min<std::size_t>(state_of.items.size(),first+wanted);
                    const std::vector<std::pair<std::uint32_t,std::u16string>> slice(state_of.items.begin()+static_cast<std::ptrdiff_t>(first),state_of.items.begin()+static_cast<std::ptrdiff_t>(last));
                    state_of.position=last;std::uint32_t written=0;
                    for(const auto& entry:slice){
                        const auto at=items+std::uint64_t{written}*2*unit;m.store(GuestAddress{at},32,entry.first);
                        const auto copy=co_await task_string(entry.second);m.store(GuestAddress{at+unit},bits,copy);++written;
                    }
                    if(fetched)m.store(GuestAddress{fetched},32,written);co_return finish(written==wanted?s_ok:s_false);
                }
                if(name=="Skip"){
                    const auto count=static_cast<std::uint32_t>(call(1));const auto step=std::min<std::size_t>(state_of.items.size()-state_of.position,count);
                    state_of.position+=step;co_return finish(step==count?s_ok:s_false);
                }
                if(name=="Reset"){state_of.position=0;co_return finish(s_ok);}
                // Clone(IEnumHLITEM**)：複製目前位置。
                if(!call(1))co_return finish(e_invalidarg);m.store(GuestAddress{call(1)},bits,0);
                auto copy=state_of;copy.references=1;const auto object=create_hlink_object(m,2);hlink_enums_.at(object)=std::move(copy);
                m.store(GuestAddress{call(1)},bits,object);co_return finish(s_ok);
            }
            if(family=="internal-hlink-extension" || family=="internal-hlink-negotiate" || family=="internal-hlink-authenticate"){
                const unsigned face=family=="internal-hlink-extension"?0U:family=="internal-hlink-negotiate"?1U:2U;const auto self=call(0)-std::uint64_t{face}*unit;
                const auto found=hlink_extensions_.find(self);
                if(m.load(GuestAddress{call(0)},bits)!=hlink_vtables_[4+face] || found==hlink_extensions_.end())co_return finish(e_unexpected);
                auto& extension=found->second;
                if(name=="QueryInterface"){
                    if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(1));unsigned wanted=3;
                    if(iid==iid_unknown || iid==iid_extension_services)wanted=0;else if(iid==iid_http_negotiate)wanted=1;else if(iid==iid_authenticate)wanted=2;
                    if(wanted>2)co_return finish(e_nointerface);++extension.references;m.store(GuestAddress{call(2)},bits,self+std::uint64_t{wanted}*unit);co_return finish(s_ok);
                }
                if(name=="AddRef")co_return finish(++extension.references);
                if(name=="Release"){const auto left=--extension.references;if(!left){hlink_extensions_.erase(found);(void)free_heap(m,self,s);}co_return finish(left);}
                if(name=="SetAdditionalHeaders"){extension.headers=request_headers(nonempty(string_at(call(1))));co_return finish(s_ok);}
                if(name=="SetAuthenticateData"){
                    // (hwnd, 使用者名稱, 密碼)
                    auto user=string_at(call(2));auto password=string_at(call(3));extension.window=call(1);extension.user=std::move(user);extension.password=std::move(password);
                    co_return finish(s_ok);
                }
                if(name=="BeginningTransaction"){
                    // (szURL, szHeaders, dwReserved, pszAdditionalHeaders*)：傳回設定的附加標頭（CoTaskMemAlloc；沒有時為 NULL）。
                    if(!call(4))co_return finish(e_invalidarg);m.store(GuestAddress{call(4)},bits,0);
                    const auto headers=extension.headers;const auto copy=co_await task_string(headers);m.store(GuestAddress{call(4)},bits,copy);co_return finish(s_ok);
                }
                if(name=="OnResponse"){put(call(4),0);co_return finish(s_ok);} // (dwResponseCode, 回應標頭, 要求標頭, pszAdditionalRequestHeaders*)：不追加要求標頭
                // Authenticate(HWND*, 使用者名稱*, 密碼*)：傳回 SetAuthenticateData／HlinkCreateExtensionServices 設定的值。
                if(!call(1) || !call(2) || !call(3))co_return finish(e_invalidarg);
                const auto window=extension.window;const auto user=extension.user,password=extension.password;
                m.store(GuestAddress{call(1)},bits,window);m.store(GuestAddress{call(2)},bits,0);m.store(GuestAddress{call(3)},bits,0);
                const auto user_copy=co_await task_string(user);m.store(GuestAddress{call(2)},bits,user_copy);
                const auto password_copy=co_await task_string(password);m.store(GuestAddress{call(3)},bits,password_copy);
                co_return finish(s_ok);
            }
            if(family=="internal-hlink-factory"){
                const auto self=call(0);const auto found=hlink_factories_.find(self);
                if(m.load(GuestAddress{self},bits)!=hlink_vtables_[7] || found==hlink_factories_.end())co_return finish(e_unexpected);
                if(name=="QueryInterface"){
                    if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
                    const auto iid=guid_at(call(1));if(iid!=iid_unknown && iid!=iid_class_factory)co_return finish(e_nointerface);
                    ++found->second.second;m.store(GuestAddress{call(2)},bits,self);co_return finish(s_ok);
                }
                if(name=="AddRef")co_return finish(++found->second.second);
                if(name=="Release"){const auto left=--found->second.second;if(!left){hlink_factories_.erase(found);(void)free_heap(m,self,s);}co_return finish(left);}
                if(name=="LockServer")co_return finish(s_ok);
                // CreateInstance(pUnkOuter, riid, ppvObject)
                if(!call(3))co_return finish(e_pointer);m.store(GuestAddress{call(3)},bits,0);if(call(1))co_return finish(class_e_noaggregation);if(!call(2))co_return finish(e_invalidarg);
                std::uint64_t object=0;const auto hr=create_hlink_instance(m,found->second.first,guid_at(call(2)),object);m.store(GuestAddress{call(3)},bits,object);
                co_return finish(hr);
            }
            throw HostCallFault("未知的 hlink 服務");
        }catch(const MemoryFault&){co_return finish(e_invalidarg);}catch(const std::bad_alloc&){co_return finish(e_outofmemory);}
    });
}
}
