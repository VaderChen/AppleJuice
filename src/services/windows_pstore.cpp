// pstorec.dll：Protected Storage（PStoreCreateInstance、PStoreEnumProviders 與 IPStore／IEnumPStoreTypes／IEnumPStoreItems／IEnumPStoreProviders）。
// - 只有「System Protected Storage」基本提供者（MS_BASE_PSTPROVIDER_ID）。資料存於 sandbox Windows 磁碟的 private_key_store
//   （類型 0x10021，自訂）：PST_KEY_CURRENT_USER 依虛擬使用者 SID 隔離，PST_KEY_LOCAL_MACHINE 為 machine 範圍；不使用宿主鑰匙圈。
//   每個範圍是一筆資料庫記錄（名稱「pstore」，上限 16 MiB），內含類型、子類型、存取規則與項目；修改一律以
//   private_key_store_modify 在同一把鎖內讀取、修改、寫回，跨程序的建立、刪除與父子關係檢查因此是原子的。
//   PST_UNRESTRICTED_ITEMDATA 的項目與一般項目是不同的命名空間；項目名稱區分大小寫。
// - 存取規則（PST_ACCESSRULESET）完整保存並由 ReadAccessRuleset 傳回，但不檢驗 Authenticode／二進位檢查／安全性描述元子句；
//   PST_PROMPTINFO 只檢查結構，不顯示確認對話框（沒有密碼保護的項目）。
// - 傳回給呼叫端的結構、字串與資料以 CoTaskMemAlloc 配置（呼叫端以 CoTaskMemFree 釋放；結構與字串在同一區塊）。
// - IEnumPStoreProviders 的 IID 沒有公開，該列舉器的 QueryInterface 只接受 IID_IUnknown。提供者能力（Capabilities）回報 0。
// - GetProvParam 沒有可查詢的參數（PST_E_NYI）；SetProvParam 只接受 PST_PP_FLUSH_PW_CACHE（沒有密碼快取，直接成功）。
#include "x64arm/windows_services.hpp"
#include "x64arm/private_key_store.hpp"
#include "x64arm/readonly_files.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_runtime.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <cstdio>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Bytes=std::vector<std::uint8_t>;
using Guid=std::array<std::uint8_t,16>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}

constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,s_false=1U;
constexpr std::uint32_t pst_e_prov_dll_not_found=0x800C0002U,pst_e_type_exists=0x800C0004U,pst_e_type_no_exists=0x800C0005U,
    pst_e_invalid_ruleset=0x800C0006U,pst_e_storage_error=0x800C0008U,pst_e_bad_flags=0x800C000EU,pst_e_item_exists=0x800C000FU,
    pst_e_item_no_exists=0x800C0010U,pst_e_notempty=0x800C0012U,pst_e_invalid_string=0x800C0013U,pst_e_not_open=0x800C0015U,
    pst_e_already_open=0x800C0016U,pst_e_nyi=0x800C0F00U;
constexpr std::uint32_t pst_e_no_permissions=0x800C0007U;
constexpr std::uint32_t store_type=0x10021U,store_missing=0x80090016U,store_exists=0x8009000FU;
constexpr std::size_t database_limit=16U<<20;   // private_key_store 單筆記錄上限
constexpr char database_name[]="pstore";
// PST_NO_OVERWRITE｜PST_UNRESTRICTED_ITEMDATA｜PST_PROMPT_QUERY｜PST_NO_UI_MIGRATION。
constexpr std::uint32_t no_overwrite=0x2U,unrestricted=0x4U,item_flags=0x1EU;
constexpr std::size_t item_limit=4U<<20;
// 介面 IID（位元組順序同記憶體中的 GUID）。
constexpr Guid iid_unknown{0,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
constexpr Guid iid_pstore{0xC0,0x1E,0x6F,0x5A,0xB1,0x2D,0xD0,0x11,0x8C,0x39,0x00,0xC0,0x4F,0xD9,0x12,0x6B};
constexpr Guid iid_enum_items{0xC1,0x1E,0x6F,0x5A,0xB1,0x2D,0xD0,0x11,0x8C,0x39,0x00,0xC0,0x4F,0xD9,0x12,0x6B};
constexpr Guid iid_enum_types{0xBF,0x1C,0x9C,0x78,0xEE,0x31,0xD0,0x11,0x8C,0x39,0x00,0xC0,0x4F,0xD9,0x12,0x6B};
constexpr Guid base_provider{0x30,0x8C,0x07,0x8A,0x55,0x37,0xD0,0x11,0xA0,0xBD,0x00,0xAA,0x00,0x61,0x42,0x6A};
constexpr char16_t provider_name[]=u"System Protected Storage";

bool missing(std::uint32_t status){return status==store_missing || status==2 || status==3;}
std::string guid_text(const Guid& g){
    char buffer[40];
    std::snprintf(buffer,sizeof buffer,"{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        g[3],g[2],g[1],g[0],g[5],g[4],g[7],g[6],g[8],g[9],g[10],g[11],g[12],g[13],g[14],g[15]);
    return buffer;
}
// 資料庫（小端）："PST1"、類型數；每個類型：GUID、名稱、子類型數；每個子類型：GUID、名稱、規則、項目數；
// 每個項目：旗標（位元 0＝不受限資料）、名稱、資料。名稱（UTF-16LE）、規則與資料都是 32 位元長度＋內容。
struct Item {std::u16string name;bool free_data{};Bytes data;};
struct Subtype {Guid id{};std::u16string name;Bytes rules;std::vector<Item> items;};
struct Type {Guid id{};std::u16string name;std::vector<Subtype> subtypes;};
struct Database {std::vector<Type> types;};
struct Writer {
    Bytes out;
    void u32(std::uint32_t v){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
    void bytes(std::span<const std::uint8_t> b){need(b.size()<=database_limit,pst_e_storage_error);u32(static_cast<std::uint32_t>(b.size()));out.insert(out.end(),b.begin(),b.end());}
    void text(std::u16string_view t){
        need(t.size()<=database_limit/2,pst_e_storage_error);u32(static_cast<std::uint32_t>(t.size()*2));
        for(const char16_t c:t){out.push_back(static_cast<std::uint8_t>(c));out.push_back(static_cast<std::uint8_t>(c>>8));}
    }
    void guid(const Guid& g){out.insert(out.end(),g.begin(),g.end());}
};
struct Reader {
    const Bytes& raw;std::size_t at{};
    std::uint32_t u32(){need(raw.size()-at>=4,pst_e_storage_error);std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t{raw[at+i]}<<(8*i);at+=4;return v;}
    Bytes bytes(){const auto n=u32();need(n<=raw.size()-at,pst_e_storage_error);Bytes b(raw.begin()+static_cast<std::ptrdiff_t>(at),raw.begin()+static_cast<std::ptrdiff_t>(at+n));at+=n;return b;}
    std::u16string text(){
        const auto b=bytes();need(b.size()%2==0,pst_e_storage_error);std::u16string t;
        for(std::size_t i=0;i<b.size();i+=2)t.push_back(static_cast<char16_t>(b[i]|(b[i+1]<<8)));
        return t;
    }
    Guid guid(){need(raw.size()-at>=16,pst_e_storage_error);Guid g{};std::copy_n(raw.begin()+static_cast<std::ptrdiff_t>(at),16,g.begin());at+=16;return g;}
};
Bytes serialize(const Database& db){
    Writer w;w.out={'P','S','T','1'};w.u32(static_cast<std::uint32_t>(db.types.size()));
    for(const auto& t:db.types){
        w.guid(t.id);w.text(t.name);w.u32(static_cast<std::uint32_t>(t.subtypes.size()));
        for(const auto& st:t.subtypes){
            w.guid(st.id);w.text(st.name);w.bytes(st.rules);w.u32(static_cast<std::uint32_t>(st.items.size()));
            for(const auto& item:st.items){w.u32(item.free_data?1U:0U);w.text(item.name);w.bytes(item.data);}
        }
    }
    return std::move(w.out);
}
Database parse(const Bytes& raw){
    need(raw.size()>=8 && std::equal(raw.begin(),raw.begin()+4,"PST1"),pst_e_storage_error);
    Reader r{raw,4};Database db;
    for(auto types=r.u32();types;--types){
        Type t;t.id=r.guid();t.name=r.text();
        for(auto subtypes=r.u32();subtypes;--subtypes){
            Subtype st;st.id=r.guid();st.name=r.text();st.rules=r.bytes();
            for(auto items=r.u32();items;--items){Item item;item.free_data=(r.u32()&1U)!=0;item.name=r.text();item.data=r.bytes();st.items.push_back(std::move(item));}
            t.subtypes.push_back(std::move(st));
        }
        db.types.push_back(std::move(t));
    }
    need(r.at==raw.size(),pst_e_storage_error);
    return db;
}
template<class D> auto* find_type(D& db,const Guid& id){
    auto f=std::find_if(db.types.begin(),db.types.end(),[&](const auto& t){return t.id==id;});return f==db.types.end()?nullptr:&*f;
}
template<class T> auto* find_subtype(T* type,const Guid& id){
    need(type!=nullptr,pst_e_type_no_exists);
    auto f=std::find_if(type->subtypes.begin(),type->subtypes.end(),[&](const auto& st){return st.id==id;});return f==type->subtypes.end()?nullptr:&*f;
}
// 存取規則的保存格式（與架構無關）：規則數，每條規則的存取模式、子句數，每個子句的類型、資料長度與資料。
struct Clause {std::uint32_t type{};Bytes data;};
struct Rule {std::uint32_t access{};std::vector<Clause> clauses;};
Bytes rules_bytes(const std::vector<Rule>& rules){
    Bytes out;const auto put=[&](std::uint32_t v){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(v>>(8*i)));};
    put(static_cast<std::uint32_t>(rules.size()));
    for(const auto& r:rules){
        put(r.access);put(static_cast<std::uint32_t>(r.clauses.size()));
        for(const auto& c:r.clauses){put(c.type);put(static_cast<std::uint32_t>(c.data.size()));out.insert(out.end(),c.data.begin(),c.data.end());}
    }
    return out;
}
std::vector<Rule> rules_of(const Bytes& raw){
    std::size_t at=0;
    const auto get=[&]{need(raw.size()-at>=4,pst_e_storage_error);std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t{raw[at+i]}<<(8*i);at+=4;return v;};
    std::vector<Rule> rules;if(raw.empty())return rules;
    const auto count=get();need(count<=64,pst_e_storage_error);
    for(std::uint32_t i=0;i<count;++i){
        Rule r;r.access=get();const auto clauses=get();need(clauses<=64,pst_e_storage_error);
        for(std::uint32_t k=0;k<clauses;++k){
            Clause c;c.type=get();const auto n=get();need(n<=raw.size()-at,pst_e_storage_error);
            c.data.assign(raw.begin()+static_cast<std::ptrdiff_t>(at),raw.begin()+static_cast<std::ptrdiff_t>(at+n));at+=n;r.clauses.push_back(std::move(c));
        }
        rules.push_back(std::move(r));
    }
    return rules;
}

enum class Kind {Store,Types,Items,Providers};
struct Object {
    Kind kind{};std::uint32_t refs{1};
    std::set<std::string> open;          // IPStore：OpenItem 開啟中的項目（記錄名稱）
    std::vector<Guid> guids;             // IEnumPStoreTypes 的快照
    std::vector<std::u16string> names;   // IEnumPStoreItems 的快照
    std::size_t count{},position{};
};
Object make(Kind k){Object o;o.kind=k;return o;}
std::string_view family_of(Kind k){
    switch(k){case Kind::Store:return "internal-pstore";case Kind::Types:return "internal-pstore-types";
        case Kind::Items:return "internal-pstore-items";default:return "internal-pstore-providers";}
}
}

struct PStoreState {std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;};

std::span<const WindowsServiceDescriptor> pstore_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"pstorec.dll","PStoreCreateInstance",4,0,0,0x8},{"pstorec.dll","PStoreEnumProviders",2,0,0,0x1},
        // IPStore（依 vtable 順序）
        {"internal-pstore","QueryInterface",3},{"internal-pstore","AddRef",1},{"internal-pstore","Release",1},
        {"internal-pstore","GetInfo",2},{"internal-pstore","GetProvParam",5,0,0,0x12},{"internal-pstore","SetProvParam",5,0,0,0x16},
        {"internal-pstore","CreateType",5,0,0,0x12},{"internal-pstore","GetTypeInfo",5,0,0,0x12},{"internal-pstore","DeleteType",4,0,0,0xa},
        {"internal-pstore","CreateSubtype",7,0,0,0x42},{"internal-pstore","GetSubtypeInfo",6,0,0,0x22},{"internal-pstore","DeleteSubtype",5,0,0,0x12},
        {"internal-pstore","ReadAccessRuleset",6,0,0,0x22},{"internal-pstore","WriteAccessRuleset",6,0,0,0x22},
        {"internal-pstore","EnumTypes",4,0,0,0x6},{"internal-pstore","EnumSubtypes",5,0,0,0xa},
        {"internal-pstore","DeleteItem",7,0,0,0x42},{"internal-pstore","ReadItem",9,0,0,0x102},{"internal-pstore","WriteItem",10,0,0,0x322},
        {"internal-pstore","OpenItem",8,0,0,0xa2},{"internal-pstore","CloseItem",6,0,0,0x22},{"internal-pstore","EnumItems",6,0,0,0x12},
        // IEnumPStoreTypes／IEnumPStoreItems／IEnumPStoreProviders
        {"internal-pstore-types","QueryInterface",3},{"internal-pstore-types","AddRef",1},{"internal-pstore-types","Release",1},
        {"internal-pstore-types","Next",4,0,0,0x2},{"internal-pstore-types","Skip",2,0,0,0x2},{"internal-pstore-types","Reset",1},{"internal-pstore-types","Clone",2},
        {"internal-pstore-items","QueryInterface",3},{"internal-pstore-items","AddRef",1},{"internal-pstore-items","Release",1},
        {"internal-pstore-items","Next",4,0,0,0x2},{"internal-pstore-items","Skip",2,0,0,0x2},{"internal-pstore-items","Reset",1},{"internal-pstore-items","Clone",2},
        {"internal-pstore-providers","QueryInterface",3},{"internal-pstore-providers","AddRef",1},{"internal-pstore-providers","Release",1},
        {"internal-pstore-providers","Next",4,0,0,0x2},{"internal-pstore-providers","Skip",2,0,0,0x2},{"internal-pstore-providers","Reset",1},
        {"internal-pstore-providers","Clone",2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_pstore(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!pstore_)pstore_=std::make_shared<PStoreState>();
    auto& s=*pstore_;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){memory.store(GuestAddress{p},32,v);};
    const auto load_pointer=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits);};
    const auto writable=[&](std::uint64_t p,std::size_t n){need(p!=0,e_pointer);memory.check(GuestAddress{p},n,Access::Write);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto read_guid=[&](std::uint64_t p){need(p!=0,e_invalidarg);Guid g{};memory.read(GuestAddress{p},g);return g;};
    const auto co_alloc=[&](std::uint64_t size){
        const auto p=nested_service(state,memory,"ole32.dll","CoTaskMemAlloc",{std::max<std::uint64_t>(size,1)})&mask;need(p!=0,e_outofmemory);return p;
    };
    const auto co_free=[&](std::uint64_t p){if(p)(void)nested_service(state,memory,"ole32.dll","CoTaskMemFree",{p});};
    // 介面的 vtable 依描述子順序建立一次，之後共用。
    const auto vtable=[&](Kind kind)->std::uint64_t{
        const auto f=family_of(kind);
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:pstore_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(memory,Bytes(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    // 物件是只含 vtable 指標的客體區塊；宿主依位址保存狀態。
    const auto create=[&](Object o)->std::uint64_t{
        const auto table=vtable(o.kind);need(s.objects.size()<65536,e_outofmemory);
        const auto block=allocate_heap(memory,unit);need(block!=0,e_outofmemory);
        memory.store(GuestAddress{block},bits,table);s.objects.emplace(block,std::move(o));return block;
    };
    const auto context=private_key_context();
    const auto storage_failure=[](std::uint32_t status)->std::uint32_t{return status==5?pst_e_no_permissions:pst_e_storage_error;};
    const auto load=[&](bool machine){
        Bytes raw;const auto status=private_key_store_read(context,store_type,database_name,machine,raw);
        if(missing(status))return Database{};if(status)fail(storage_failure(status));return parse(raw);
    };
    // 修改：資料庫不存在時先建立空資料庫（已存在則沿用），再於 private_key_store 的同一把鎖內讀取、修改與寫回。
    const auto update=[&](bool machine,const std::function<void(Database&)>& change){
        auto status=private_key_store_write(context,store_type,database_name,machine,serialize(Database{}),true);
        if(status && status!=store_exists)fail(storage_failure(status));
        std::uint32_t failure=0;
        status=private_key_store_modify(context,store_type,database_name,machine,[&](Bytes& raw)->std::uint32_t{
            try{
                auto db=parse(raw);change(db);auto next=serialize(db);
                if(next.size()>database_limit){failure=pst_e_storage_error;return failure;}
                raw=std::move(next);return 0;
            }catch(const Failure& f){failure=f.code;return failure;}
        });
        if(failure)fail(failure);if(status)fail(storage_failure(status));
    };
    // 提供者資訊與類型資訊：結構與字串在同一個 CoTaskMemAlloc 區塊。
    const auto provider_block=[&]{
        const auto text=utf16_bytes(provider_name);const std::uint64_t header=x86_?28U:32U;
        const auto p=co_alloc(header+text.size());Bytes b(header,0);
        b[0]=static_cast<std::uint8_t>(header);std::copy(base_provider.begin(),base_provider.end(),b.begin()+4);
        memory.write(GuestAddress{p},b);put_pointer(p+24,p+header);memory.write(GuestAddress{p+header},text);
        return p;
    };
    const auto type_info_block=[&](std::u16string_view display){
        const auto text=utf16_bytes(display);const std::uint64_t header=x86_?8U:16U;
        const auto p=co_alloc(header+text.size());store32(p,static_cast<std::uint32_t>(header));store32(p+4,0);
        put_pointer(p+unit,p+header);memory.write(GuestAddress{p+header},text);
        return p;
    };
    const auto scope=[&](unsigned i){const auto key=u32(i);need(key<=1,e_invalidarg);return key==1;};
    const auto no_flags=[&](unsigned i){need(u32(i)==0,pst_e_bad_flags);};
    const auto display_name=[&](std::uint64_t info){
        need(info!=0,e_invalidarg);need(load32(info)>=(x86_?8U:16U),e_invalidarg);
        const auto p=load_pointer(info+unit);need(p!=0,e_invalidarg);
        const auto text=read_utf16(memory,GuestAddress{p},1024);need(!text.empty(),pst_e_invalid_string);return text;
    };
    const auto prompt=[&](std::uint64_t p){if(p)need(load32(p)>=(x86_?16U:24U),e_invalidarg);};
    const auto item_name=[&](std::uint64_t p){
        need(p!=0,e_invalidarg);const auto text=read_utf16(memory,GuestAddress{p},1024);need(!text.empty(),pst_e_invalid_string);
        try{(void)utf16_to_utf8(text);}catch(const std::invalid_argument&){fail(pst_e_invalid_string);}
        return text;
    };
    // 存取規則集：x64 的 PST_ACCESSRULESET 16、PST_ACCESSRULE 24、PST_ACCESSCLAUSE 24 位元組，x86 為 12／16／16。
    const auto read_rules=[&](std::uint64_t p){
        std::vector<Rule> rules;if(!p)return rules;
        const std::uint32_t set_size=x86_?12U:16U,rule_size=x86_?16U:24U,clause_size=x86_?16U:24U;
        need(load32(p)>=set_size,pst_e_invalid_ruleset);const auto count=load32(p+4);need(count<=64,pst_e_invalid_ruleset);
        const auto array=load_pointer(p+8);need(count==0 || array!=0,pst_e_invalid_ruleset);
        for(std::uint32_t i=0;i<count;++i){
            const auto r=array+std::uint64_t{rule_size}*i;need(load32(r)>=rule_size,pst_e_invalid_ruleset);
            Rule rule;rule.access=load32(r+4);need(rule.access && !(rule.access&~3U),pst_e_invalid_ruleset);
            const auto clauses=load32(r+8);need(clauses<=64,pst_e_invalid_ruleset);
            const auto clause_array=load_pointer(r+(x86_?12U:16U));need(clauses==0 || clause_array!=0,pst_e_invalid_ruleset);
            for(std::uint32_t k=0;k<clauses;++k){
                const auto c=clause_array+std::uint64_t{clause_size}*k;need(load32(c)>=clause_size,pst_e_invalid_ruleset);
                Clause clause;clause.type=load32(c+4);const auto kind=clause.type&0x7FFFFFFFU;
                need(kind==1 || kind==2 || kind==4,pst_e_invalid_ruleset);
                const auto n=load32(c+8);need(n<=65536,pst_e_invalid_ruleset);const auto data=load_pointer(c+(x86_?12U:16U));need(n==0 || data!=0,pst_e_invalid_ruleset);
                clause.data.resize(n);if(n)memory.read(GuestAddress{data},clause.data);rule.clauses.push_back(std::move(clause));
            }
            rules.push_back(std::move(rule));
        }
        return rules;
    };
    const auto rules_block=[&](const std::vector<Rule>& rules){
        const std::uint64_t set_size=x86_?12U:16U,rule_size=x86_?16U:24U,clause_size=x86_?16U:24U;
        std::uint64_t clauses=0,data=0;for(const auto& r:rules){clauses+=r.clauses.size();for(const auto& c:r.clauses)data+=c.data.size();}
        const auto p=co_alloc(set_size+rule_size*rules.size()+clause_size*clauses+data);
        memory.write(GuestAddress{p},Bytes(static_cast<std::size_t>(set_size+rule_size*rules.size()+clause_size*clauses),0));
        std::uint64_t rule_at=p+set_size,clause_at=rule_at+rule_size*rules.size(),data_at=clause_at+clause_size*clauses;
        store32(p,static_cast<std::uint32_t>(set_size));store32(p+4,static_cast<std::uint32_t>(rules.size()));put_pointer(p+8,rules.empty()?0:rule_at);
        for(const auto& r:rules){
            store32(rule_at,static_cast<std::uint32_t>(rule_size));store32(rule_at+4,r.access);store32(rule_at+8,static_cast<std::uint32_t>(r.clauses.size()));
            put_pointer(rule_at+(x86_?12U:16U),r.clauses.empty()?0:clause_at);
            for(const auto& c:r.clauses){
                store32(clause_at,static_cast<std::uint32_t>(clause_size));store32(clause_at+4,c.type);store32(clause_at+8,static_cast<std::uint32_t>(c.data.size()));
                put_pointer(clause_at+(x86_?12U:16U),c.data.empty()?0:data_at);
                if(!c.data.empty())memory.write(GuestAddress{data_at},c.data);
                data_at+=c.data.size();clause_at+=clause_size;
            }
            rule_at+=rule_size;
        }
        return p;
    };
    const auto self=[&](Kind kind)->Object&{
        const auto f=s.objects.find(arg(0));need(f!=s.objects.end() && f->second.kind==kind,e_invalidarg);return f->second;
    };
    // 讀取用：類型與子類型必須存在。
    const auto subtype_of=[&](Database& db,const Guid& type,const Guid& subtype)->Subtype&{
        auto* st=find_subtype(find_type(db,type),subtype);need(st!=nullptr,pst_e_type_no_exists);return *st;
    };
    const auto item_of=[](Subtype& st,std::u16string_view item,bool free_data){
        const auto f=std::find_if(st.items.begin(),st.items.end(),[&](const Item& i){return i.free_data==free_data && i.name==item;});
        return f;
    };
    const auto open_key=[](bool machine,const Guid& type,const Guid& subtype,bool free_data,std::u16string_view item){
        return std::string(machine?"M":"U")+guid_text(type)+guid_text(subtype)+(free_data?"u":"i")+utf16_to_utf8(item);
    };
    try{
        // ==== 匯出 ====
        if(family=="pstorec.dll"){
            if(name=="PStoreCreateInstance"){
                writable(arg(0),unit);need(arg(2)==0 && u32(3)==0,e_invalidarg);
                if(arg(1))need(read_guid(arg(1))==base_provider,pst_e_prov_dll_not_found);
                put_pointer(arg(0),create(make(Kind::Store)));return done(0);
            }
            need(u32(0)==0,e_invalidarg);writable(arg(1),unit);
            Object o=make(Kind::Providers);o.count=1;put_pointer(arg(1),create(std::move(o)));return done(0);
        }
        // ==== IUnknown（四種介面共用） ====
        const Kind kind=family=="internal-pstore"?Kind::Store:family=="internal-pstore-types"?Kind::Types:
            family=="internal-pstore-items"?Kind::Items:Kind::Providers;
        if(name=="AddRef" || name=="Release"){
            const auto f=s.objects.find(arg(0));if(f==s.objects.end() || f->second.kind!=kind)return done(0);
            if(name=="AddRef")return done(++f->second.refs);
            const auto left=--f->second.refs;if(!left){s.objects.erase(f);(void)free_heap(memory,arg(0),state);}
            return done(left);
        }
        if(name=="QueryInterface"){
            (void)self(kind);writable(arg(2),unit);put_pointer(arg(2),0);const auto iid=read_guid(arg(1));
            const bool match=iid==iid_unknown || (kind==Kind::Store && iid==iid_pstore) || (kind==Kind::Types && iid==iid_enum_types) ||
                (kind==Kind::Items && iid==iid_enum_items);
            if(!match)return done(e_nointerface);
            ++self(kind).refs;put_pointer(arg(2),arg(0));return done(0);
        }
        // ==== 列舉器 ====
        if(kind!=Kind::Store){
            auto& o=self(kind);const std::size_t size=kind==Kind::Types?o.guids.size():kind==Kind::Items?o.names.size():o.count;
            if(name=="Reset"){o.position=0;return done(0);}
            if(name=="Skip"){const auto n=std::min<std::size_t>(u32(1),size-std::min(o.position,size));o.position+=n;return done(n==u32(1)?0U:s_false);}
            if(name=="Clone"){
                writable(arg(1),unit);Object copy=o;copy.refs=1;put_pointer(arg(1),create(std::move(copy)));return done(0);
            }
            // Next：celt 不為 1 時 pceltFetched 必須提供；全部取得為 S_OK，否則 S_FALSE。
            const auto celt=u32(1);need(celt==1 || arg(3)!=0,e_pointer);need(celt==0 || arg(2)!=0,e_pointer);
            const std::size_t available=size-std::min(o.position,size);const auto n=static_cast<std::uint32_t>(std::min<std::size_t>(celt,available));
            const std::uint64_t stride=kind==Kind::Types?16U:unit;
            if(n)memory.check(GuestAddress{arg(2)},std::size_t{stride}*n,Access::Write);
            if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
            // 先配置全部字串與結構；任何一個失敗就全部釋放，輸出陣列清成 NULL、取得數為 0，不交出半成品。
            std::vector<std::uint64_t> blocks;
            if(kind!=Kind::Types){
                try{
                    for(std::uint32_t i=0;i<n;++i){
                        if(kind==Kind::Items){
                            const auto text=utf16_bytes(self(kind).names[o.position+i]);const auto p=co_alloc(text.size());
                            blocks.push_back(p);memory.write(GuestAddress{p},text);
                        }else blocks.push_back(provider_block());
                    }
                }catch(...){
                    for(const auto b:blocks)co_free(b);
                    for(std::uint32_t i=0;i<n;++i)put_pointer(arg(2)+stride*i,0);
                    if(arg(3))store32(arg(3),0);
                    throw;
                }
            }
            auto& current=self(kind);
            for(std::uint32_t i=0;i<n;++i){
                const auto at=arg(2)+stride*i;
                if(kind==Kind::Types)memory.write(GuestAddress{at},current.guids[current.position+i]);else put_pointer(at,blocks[i]);
            }
            current.position+=n;if(arg(3))store32(arg(3),n);
            return done(n==celt?0U:s_false);
        }
        // ==== IPStore ====
        auto& store=self(Kind::Store);
        if(name=="GetInfo"){writable(arg(1),unit);put_pointer(arg(1),provider_block());return done(0);}
        if(name=="GetProvParam"){writable(arg(2),4);writable(arg(3),unit);return done(pst_e_nyi);}
        if(name=="SetProvParam"){need(u32(4)==0,pst_e_bad_flags);return done(u32(1)==1U?0U:pst_e_nyi);}
        if(name=="CreateType"){
            no_flags(4);const bool machine=scope(1);const auto type=read_guid(arg(2));const auto display=display_name(arg(3));
            update(machine,[&](Database& db){
                need(find_type(db,type)==nullptr,pst_e_type_exists);
                Type t;t.id=type;t.name=display;db.types.push_back(std::move(t));
            });
            return done(0);
        }
        if(name=="GetTypeInfo"){
            no_flags(4);const bool machine=scope(1);const auto type=read_guid(arg(2));writable(arg(3),unit);
            auto db=load(machine);const auto* t=find_type(db,type);need(t!=nullptr,pst_e_type_no_exists);
            put_pointer(arg(3),type_info_block(t->name));return done(0);
        }
        if(name=="DeleteType"){
            no_flags(3);const bool machine=scope(1);const auto type=read_guid(arg(2));
            update(machine,[&](Database& db){
                const auto f=std::find_if(db.types.begin(),db.types.end(),[&](const Type& t){return t.id==type;});
                need(f!=db.types.end(),pst_e_type_no_exists);need(f->subtypes.empty(),pst_e_notempty);db.types.erase(f);
            });
            return done(0);
        }
        if(name=="CreateSubtype"){
            no_flags(6);const bool machine=scope(1);const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));
            const auto display=display_name(arg(4));const auto rules=rules_bytes(read_rules(arg(5)));
            update(machine,[&](Database& db){
                auto* t=find_type(db,type);need(find_subtype(t,subtype)==nullptr,pst_e_type_exists);
                Subtype st;st.id=subtype;st.name=display;st.rules=rules;t->subtypes.push_back(std::move(st));
            });
            return done(0);
        }
        if(name=="GetSubtypeInfo"){
            no_flags(5);const bool machine=scope(1);const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));writable(arg(4),unit);
            auto db=load(machine);put_pointer(arg(4),type_info_block(subtype_of(db,type,subtype).name));return done(0);
        }
        if(name=="DeleteSubtype"){
            no_flags(4);const bool machine=scope(1);const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));
            update(machine,[&](Database& db){
                auto* t=find_type(db,type);need(t!=nullptr,pst_e_type_no_exists);
                const auto f=std::find_if(t->subtypes.begin(),t->subtypes.end(),[&](const Subtype& st){return st.id==subtype;});
                need(f!=t->subtypes.end(),pst_e_type_no_exists);need(f->items.empty(),pst_e_notempty);t->subtypes.erase(f);
            });
            return done(0);
        }
        if(name=="ReadAccessRuleset"){
            no_flags(5);const bool machine=scope(1);const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));writable(arg(4),unit);
            auto db=load(machine);put_pointer(arg(4),rules_block(rules_of(subtype_of(db,type,subtype).rules)));return done(0);
        }
        if(name=="WriteAccessRuleset"){
            no_flags(5);const bool machine=scope(1);const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));need(arg(4)!=0,e_invalidarg);
            const auto rules=rules_bytes(read_rules(arg(4)));
            update(machine,[&](Database& db){subtype_of(db,type,subtype).rules=rules;});
            return done(0);
        }
        if(name=="EnumTypes" || name=="EnumSubtypes"){
            const bool types=name=="EnumTypes";no_flags(types?2:3);const bool machine=scope(1);writable(arg(types?3:4),unit);
            auto db=load(machine);Object o=make(Kind::Types);
            if(types)for(const auto& t:db.types)o.guids.push_back(t.id);
            else{
                const auto* t=find_type(db,read_guid(arg(2)));need(t!=nullptr,pst_e_type_no_exists);
                for(const auto& st:t->subtypes)o.guids.push_back(st.id);
            }
            put_pointer(arg(types?3:4),create(std::move(o)));return done(0);
        }
        if(name=="EnumItems"){
            const auto flags=u32(4);need(!(flags&~item_flags),pst_e_bad_flags);const bool machine=scope(1);
            const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));writable(arg(5),unit);
            auto db=load(machine);Object o=make(Kind::Items);
            for(const auto& item:subtype_of(db,type,subtype).items)if(item.free_data==((flags&unrestricted)!=0))o.names.push_back(item.name);
            put_pointer(arg(5),create(std::move(o)));return done(0);
        }
        // 項目
        const bool machine=scope(1);const auto type=read_guid(arg(2)),subtype=read_guid(arg(3));const auto item=item_name(arg(4));
        if(name=="CloseItem"){
            const auto flags=u32(5);need(!(flags&~item_flags),pst_e_bad_flags);
            need(store.open.erase(open_key(machine,type,subtype,(flags&unrestricted)!=0,item))!=0,pst_e_not_open);return done(0);
        }
        if(name=="DeleteItem"){
            const auto flags=u32(6);need(!(flags&~item_flags),pst_e_bad_flags);prompt(arg(5));const bool free_data=(flags&unrestricted)!=0;
            update(machine,[&](Database& db){
                auto& st=subtype_of(db,type,subtype);const auto f=item_of(st,item,free_data);need(f!=st.items.end(),pst_e_item_no_exists);st.items.erase(f);
            });
            self(Kind::Store).open.erase(open_key(machine,type,subtype,free_data,item));return done(0);
        }
        if(name=="ReadItem"){
            const auto flags=u32(8);need(!(flags&~item_flags),pst_e_bad_flags);prompt(arg(7));writable(arg(5),4);writable(arg(6),unit);
            auto db=load(machine);auto& st=subtype_of(db,type,subtype);const auto f=item_of(st,item,(flags&unrestricted)!=0);
            need(f!=st.items.end(),pst_e_item_no_exists);const auto& data=f->data;
            const auto p=co_alloc(data.size());if(!data.empty())memory.write(GuestAddress{p},data);
            store32(arg(5),static_cast<std::uint32_t>(data.size()));put_pointer(arg(6),p);return done(0);
        }
        if(name=="WriteItem"){
            const auto flags=u32(9);need(!(flags&~item_flags),pst_e_bad_flags);prompt(arg(7));need(u32(8)<=1,e_invalidarg);
            const auto n=u32(5);need(n<=item_limit,e_invalidarg);need(n==0 || arg(6)!=0,e_invalidarg);
            Bytes data(n);if(n)memory.read(GuestAddress{arg(6)},data);const bool free_data=(flags&unrestricted)!=0;
            update(machine,[&](Database& db){
                auto& st=subtype_of(db,type,subtype);const auto f=item_of(st,item,free_data);
                if(f!=st.items.end()){need(!(flags&no_overwrite),pst_e_item_exists);f->data=data;return;}
                Item entry;entry.name=item;entry.free_data=free_data;entry.data=data;st.items.push_back(std::move(entry));
            });
            return done(0);
        }
        if(name=="OpenItem"){
            const auto mode=u32(5),flags=u32(7);need(mode && !(mode&~3U),e_invalidarg);need(!(flags&~item_flags),pst_e_bad_flags);prompt(arg(6));
            const bool free_data=(flags&unrestricted)!=0;
            auto db=load(machine);auto& st=subtype_of(db,type,subtype);need(item_of(st,item,free_data)!=st.items.end(),pst_e_item_no_exists);
            need(self(Kind::Store).open.insert(open_key(machine,type,subtype,free_data,item)).second,pst_e_already_open);return done(0);
        }
        return done(pst_e_nyi);
    }
    catch(const Failure& f){return done(f.code);}
    catch(const MemoryFault&){return done(e_invalidarg);}
    catch(const std::invalid_argument&){return done(e_invalidarg);}
    catch(const std::bad_alloc&){return done(e_outofmemory);}
}

}
