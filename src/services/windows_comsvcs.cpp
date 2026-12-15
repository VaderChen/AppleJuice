// comsvcs.dll 的「不需元件的 COM+ 服務」與 mtxdm.dll 的 MTS 資源分配器管理員。
// - CServiceConfig（CoCreateInstance／CoGetClassObject 可建立）：繼承、執行緒集區與繫結、交易（含 BYOT）、同步、IIS／COMTI 內建物件、
//   追蹤器、分割區與並存組件設定介面。設定值在 CoEnterServiceDomain／CoCreateActivity 時取用。
// - 服務網域與內容：CoEnterServiceDomain 在呼叫執行緒推入一個 COM+ 內容，CoLeaveServiceDomain 取出並把交易結果交給 ITransactionStatus。
//   內容提供 IObjectContext、IObjectContextInfo／2、IContextState、IObjectContextActivity；GetObjectContext 與 ole32 的
//   CoGetObjectContext（要求 COM+ 介面時）都取得目前執行緒最上層的內容。
// - 活動：CoCreateActivity（IServiceActivity）與 MTSCreateActivity（IMTSActivity）。同步呼叫在呼叫執行緒上執行；非同步呼叫依序交給
//   活動自己的工作執行緒（依執行緒集區設定初始化 STA 或 MTA）。設定同步時，同一活動的呼叫以客體臨界區段序列化（同一執行緒可重入）。
//   每次呼叫都在依設定建立的內容中執行，呼叫結束時結束內容（交易依表決提交或中止）。
// - 交易只在本程序內：沙盒沒有 MSDTC（DtcGetTransactionManager 回 XACT_E_TMNOTAVAILABLE），沒有資源管理員登記，
//   提交即依內容的一致性位元決定結果；指定 TIP URL 的 BYOT 回 XACT_E_TMNOTAVAILABLE。ConfigureBYOT／ConfigureBYOTSysTxn 的交易物件
//   由呼叫端負責提交。內容取得的 ITransaction 只能中止（提交由內容結束時決定，Commit 回 XACT_E_NOTSUPPORTED）。
// - 沒有角色型安全性：IsSecurityEnabled 為 FALSE、IsCallerInRole 一律 TRUE（與未啟用安全性的 COM+ 相同）。沒有 COM+ 伺服器應用程式
//   （dllhost 代理程序），RecycleSurrogate 回 CONTEXT_E_NOCONTEXT；GetManagedExtensions 回 0（沒有 .NET Framework）。
// - mtxdm：GetDispenserManager 取得程序唯一的 IDispenserManager；RegisterDispenser 為每個資源分配器建立 IHolder，
//   依 IDispenserDriver 建立、評分、登記交易、重設與銷毀資源，閒置資源在 CreateResource 指定的秒數後於下次配置／釋放時銷毀。
//   UntrackResource／UntrackResourceS 只停止追蹤，不呼叫銷毀（資源交回資源分配器）。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "comsvcs_interfaces.hpp"
#include "service_callback_task.hpp"
#include <openssl/rand.h>
#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using namespace comsvcs;
using Task=service_callback::Task<std::uint64_t>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
bool failed(std::uint64_t hr){return (hr&0x80000000ULL)!=0;}

constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,
    e_notimpl=0x80004001U,e_fail=0x80004005U,e_unexpected=0x8000FFFFU,s_false=1;
constexpr std::uint32_t context_e_aborted=0x8004E002U,context_e_nocontext=0x8004E004U,context_e_notransaction=0x8004E027U,
    xact_e_notsupported=0x8004D00FU,xact_e_notransaction=0x8004D00EU,xact_e_tmnotavailable=0x8004D01BU,xact_e_cantretain=0x8004D001U,
    class_e_noaggregation=0x80040110U,regdb_e_classnotreg=0x80040154U,co_e_threadpool_config=0x80004031U;

enum class Kind {Config,Context,Activity,Transaction,Manager,Holder,Factory};
// 每種物件的介面槽（介面指標＝區塊＋槽×指標大小）；第 0 槽是 IUnknown 識別。
constexpr std::string_view config_families[]{"internal-comsvcs-config","internal-comsvcs-config-pool","internal-comsvcs-config-transaction",
    "internal-comsvcs-config-sync","internal-comsvcs-config-iis","internal-comsvcs-config-comti","internal-comsvcs-config-tracker",
    "internal-comsvcs-config-partition","internal-comsvcs-config-sxs"};
constexpr std::string_view context_families[]{"internal-comsvcs-context","internal-comsvcs-context-info","internal-comsvcs-context-state",
    "internal-comsvcs-context-activity"};
constexpr std::string_view activity_families[]{"internal-comsvcs-activity","internal-comsvcs-activity-mts"};
std::span<const std::string_view> families_of(Kind k){
    static constexpr std::string_view transaction[]{"internal-comsvcs-transaction"},manager[]{"internal-mtxdm-manager"},
        holder[]{"internal-mtxdm-holder"},factory[]{"internal-comsvcs-factory"};
    switch(k){
    case Kind::Config:return config_families;
    case Kind::Context:return context_families;
    case Kind::Activity:return activity_families;
    case Kind::Transaction:return transaction;
    case Kind::Manager:return manager;
    case Kind::Holder:return holder;
    default:return factory;
    }
}
// QueryInterface 對應到的介面槽。
std::optional<unsigned> slot_for(Kind k,const Guid& iid){
    if(iid==iid_unknown)return 0U;
    switch(k){
    case Kind::Config:
        if(iid==iid_inheritance)return 0U;
        if(iid==iid_thread_pool)return 1U;
        if(iid==iid_transaction_base || iid==iid_transaction || iid==iid_sys_transaction)return 2U;
        if(iid==iid_synchronization)return 3U;
        if(iid==iid_iis)return 4U;
        if(iid==iid_comti)return 5U;
        if(iid==iid_tracker)return 6U;
        if(iid==iid_partition)return 7U;
        if(iid==iid_sxs)return 8U;
        return std::nullopt;
    case Kind::Context:
        if(iid==iid_object_context)return 0U;
        if(iid==iid_object_context_info || iid==iid_object_context_info2)return 1U;
        if(iid==iid_context_state)return 2U;
        if(iid==iid_object_context_activity)return 3U;
        return std::nullopt;
    case Kind::Activity:
        if(iid==iid_service_activity)return 0U;
        if(iid==iid_mts_activity)return 1U;
        return std::nullopt;
    case Kind::Transaction:return iid==iid_itransaction?std::optional<unsigned>{0U}:std::nullopt;
    case Kind::Manager:return iid==iid_dispenser_manager?std::optional<unsigned>{0U}:std::nullopt;
    case Kind::Holder:return iid==iid_holder?std::optional<unsigned>{0U}:std::nullopt;
    default:return iid==iid_class_factory?std::optional<unsigned>{0U}:std::nullopt;
    }
}
struct Settings {
    std::uint32_t inherit{},pool{},binding{},transaction{},isolation{4},timeout{},sync{},iis{},comti{},tracker{},partition{},sxs{};
    std::u16string tip,description,tracker_app,tracker_context,sxs_name,sxs_directory;
    std::uint64_t byot{}; // 呼叫端的 ITransaction／ITransactionProxy（持有參考）
    bool byot_proxy{};    // byot 是 ITransactionProxy（ConfigureBYOTSysTxn）
    bool pool_set{};      // 呼叫過 SelectThreadPool
    Guid partition_id{};
};
struct Context {
    Guid id{},activity{},partition{};
    std::uint64_t transaction{},external{};bool root{};
    bool external_proxy{};     // external 是 ITransactionProxy
    std::uint64_t promoted{};  // ITransactionProxy 取得的 ITransaction（持有參考）
    bool pinned{};             // 仍在執行緒內容堆疊上：堆疊的參考與客體參考分開，客體多 Release 也不銷毀
    bool done{},consistent{true};
};
struct Transaction {Guid uow{};std::uint32_t isolation{};std::uint32_t state{};bool doomed{};}; // state：0 進行中、1 已提交、2 已中止
struct Activity {
    Settings settings;Guid id{};std::uint64_t section{},event{};bool worker{},closing{},bound{};
    std::deque<std::pair<std::uint64_t,bool>> queue; // 呼叫物件、是否為 IMTSCall
};
// enlisted：上次配出時已以 EnlistResource 登記到交易（TransId 非 0）。uow：該交易的識別（不會重用，避免交易物件位址重用時誤判為同一交易；
// 外部交易取不到識別時為全 0，此時一律視為不同交易）；uow_external 表示外部交易（無法得知何時結束）。
struct Resource {std::uint64_t type{};bool idle{},destroy{},text{},uow_external{},enlisted{};std::int32_t timeout{};Guid uow{};std::chrono::steady_clock::time_point expire{};};
struct Holder {std::uint64_t driver{};std::u16string name;bool closed{};std::map<std::uint64_t,Resource> resources;};
struct Object {
    Kind kind{};std::uint32_t refs{1};
    Settings config;Context context;Activity activity;Transaction transaction;Holder holder;
};
Guid random_guid(){
    Guid g{};if(RAND_bytes(g.data(),static_cast<int>(g.size()))!=1)throw std::bad_alloc();
    g[7]=static_cast<std::uint8_t>((g[7]&0x0f)|0x40);g[8]=static_cast<std::uint8_t>((g[8]&0x3f)|0x80);return g;
}
std::uint32_t iso_level(std::uint32_t option){
    switch(option){case 1:return 0x100;case 2:return 0x1000;case 3:return 0x10000;default:return 0x100000;}
}
}

struct ComSvcsState {
    std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::map<std::uint64_t,std::vector<std::uint64_t>> stacks; // 客體執行緒 → 內容堆疊
    std::uint64_t manager{};
};

std::span<const WindowsServiceDescriptor> comsvcs_service_descriptors(){
    static const std::vector<WindowsServiceDescriptor> rows=[]{
        std::vector<WindowsServiceDescriptor> r{
            {"comsvcs.dll","CoCreateActivity",3},{"comsvcs.dll","CoEnterServiceDomain",1},{"comsvcs.dll","CoLeaveServiceDomain",1},
            {"comsvcs.dll","GetManagedExtensions",1},{"comsvcs.dll","GetObjectContext",1,0,0,0,true},{"comsvcs.dll","MTSCreateActivity",2},
            {"comsvcs.dll","RecycleSurrogate",1,0,0,1,true},{"comsvcs.dll","SafeRef",2,0,0,0,true},
            {"mtxdm.dll","GetDispenserManager",1,0,0,0,true},
        };
        const auto unknown=[&](std::string_view f){r.push_back({f,"QueryInterface",3});r.push_back({f,"AddRef",1});r.push_back({f,"Release",1});};
        // CServiceConfig
        unknown(config_families[0]);r.push_back({config_families[0],"ContainingContextTreatment",2,0,0,2});
        unknown(config_families[1]);r.push_back({config_families[1],"SelectThreadPool",2,0,0,2});r.push_back({config_families[1],"SetBindingInfo",2,0,0,2});
        unknown(config_families[2]);
        for(const auto m:{"ConfigureTransaction","IsolationLevel","TransactionTimeout"})r.push_back({config_families[2],m,2,0,0,2});
        for(const auto m:{"BringYourOwnTransaction","NewTransactionDescription","ConfigureBYOT","ConfigureBYOTSysTxn"})r.push_back({config_families[2],m,2});
        unknown(config_families[3]);r.push_back({config_families[3],"ConfigureSynchronization",2,0,0,2});
        unknown(config_families[4]);r.push_back({config_families[4],"IISIntrinsicsConfig",2,0,0,2});
        unknown(config_families[5]);r.push_back({config_families[5],"ComTIIntrinsicsConfig",2,0,0,2});
        unknown(config_families[6]);r.push_back({config_families[6],"TrackerConfig",4,0,0,2});
        unknown(config_families[7]);r.push_back({config_families[7],"PartitionConfig",2,0,0,2});r.push_back({config_families[7],"PartitionID",2});
        unknown(config_families[8]);r.push_back({config_families[8],"SxsConfig",2,0,0,2});r.push_back({config_families[8],"SxsName",2});r.push_back({config_families[8],"SxsDirectory",2});
        // 內容
        unknown(context_families[0]);
        r.push_back({context_families[0],"CreateInstance",4});
        for(const auto m:{"SetComplete","SetAbort","EnableCommit","DisableCommit","IsInTransaction","IsSecurityEnabled"})r.push_back({context_families[0],m,1});
        r.push_back({context_families[0],"IsCallerInRole",3});
        unknown(context_families[1]);r.push_back({context_families[1],"IsInTransaction",1});
        for(const auto m:{"GetTransaction","GetTransactionId","GetActivityId","GetContextId","GetPartitionId","GetApplicationId","GetApplicationInstanceId"})
            r.push_back({context_families[1],m,2});
        unknown(context_families[2]);
        r.push_back({context_families[2],"SetDeactivateOnReturn",2,0,0,2});r.push_back({context_families[2],"GetDeactivateOnReturn",2});
        r.push_back({context_families[2],"SetMyTransactionVote",2,0,0,2});r.push_back({context_families[2],"GetMyTransactionVote",2});
        unknown(context_families[3]);r.push_back({context_families[3],"GetActivityId",2});
        // 活動
        unknown(activity_families[0]);
        r.push_back({activity_families[0],"SynchronousCall",2});r.push_back({activity_families[0],"AsynchronousCall",2});
        r.push_back({activity_families[0],"BindToCurrentThread",1});r.push_back({activity_families[0],"UnbindFromThread",1});
        unknown(activity_families[1]);
        r.push_back({activity_families[1],"SynchronousCall",2});r.push_back({activity_families[1],"AsyncCall",2});r.push_back({activity_families[1],"Reserved1",1});
        r.push_back({activity_families[1],"BindToCurrentThread",1});r.push_back({activity_families[1],"UnbindFromThread",1});
        r.push_back({"internal-comsvcs-worker","ThreadProc",1});
        // 交易
        unknown("internal-comsvcs-transaction");
        r.push_back({"internal-comsvcs-transaction","Commit",4,0,0,0xe});r.push_back({"internal-comsvcs-transaction","Abort",4,0,0,0xc});
        r.push_back({"internal-comsvcs-transaction","GetTransactionInfo",2});
        // 資源分配器
        unknown("internal-mtxdm-manager");r.push_back({"internal-mtxdm-manager","RegisterDispenser",4});r.push_back({"internal-mtxdm-manager","GetContext",3});
        unknown("internal-mtxdm-holder");
        r.push_back({"internal-mtxdm-holder","AllocResource",3});r.push_back({"internal-mtxdm-holder","FreeResource",2});
        r.push_back({"internal-mtxdm-holder","TrackResource",2});r.push_back({"internal-mtxdm-holder","TrackResourceS",2});
        r.push_back({"internal-mtxdm-holder","UntrackResource",3,0,0,4});r.push_back({"internal-mtxdm-holder","UntrackResourceS",3,0,0,4});
        r.push_back({"internal-mtxdm-holder","Close",1});r.push_back({"internal-mtxdm-holder","RequestDestroyResource",2});
        // CServiceConfig 的類別工廠
        unknown("internal-comsvcs-factory");r.push_back({"internal-comsvcs-factory","CreateInstance",4});r.push_back({"internal-comsvcs-factory","LockServer",2,0,0,2});
        return r;
    }();
    return rows;
}

// ole32 CoGetObjectContext 要求 COM+ 內容介面時，取得目前執行緒最上層的服務網域內容（已 AddRef）；沒有時回 0。
std::uint64_t WindowsServices::comsvcs_context_interface(const std::array<std::uint8_t,16>& iid){
    if(!comsvcs_ || !is_context_iid(iid))return 0;
    auto& s=*comsvcs_;
    const auto stack=s.stacks.find(threads_.current);
    if(stack==s.stacks.end() || stack->second.empty())return 0;
    const auto block=stack->second.back();
    const auto found=s.objects.find(block);
    if(found==s.objects.end())return 0;
    const auto k=slot_for(Kind::Context,iid);if(!k)return 0;
    ++found->second.refs;
    return block+std::uint64_t{*k}*(x86_?4U:8U);
}

std::optional<std::uint32_t> WindowsServices::invoke_comsvcs(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!comsvcs_)comsvcs_=std::make_shared<ComSvcsState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const std::string_view family=service.family,name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto holder_state=comsvcs_;auto& s=*holder_state;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){m.store(GuestAddress{p},32,v);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);};
    const auto get_pointer=[&](std::uint64_t p){return m.load(GuestAddress{p},bits)&mask;};
    const auto read_guid=[&](std::uint64_t p){need(p!=0,e_pointer);Guid g{};m.read(GuestAddress{p},g);return g;};
    const auto write_guid=[&](std::uint64_t p,const Guid& g){need(p!=0,e_pointer);m.write(GuestAddress{p},g);};
    const auto out=[&](std::uint64_t p){need(p!=0,e_pointer);put_pointer(p,0);};
    const auto text=[&](std::uint64_t p){return p?read_utf16(m,GuestAddress{p},32767):std::u16string{};};

    const auto vtable=[&](std::string_view f)->std::uint64_t{
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:comsvcs_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(m,std::vector<std::uint8_t>(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](Object o)->std::uint64_t{
        const auto families=families_of(o.kind);need(s.objects.size()<65536,e_outofmemory);
        std::vector<std::uint64_t> tables;for(const auto f:families)tables.push_back(vtable(f));
        const auto block=allocate_heap(m,tables.size()*unit);need(block!=0,e_outofmemory);
        for(std::size_t i=0;i<tables.size();++i)m.store(GuestAddress{block+i*unit},bits,tables[i]);
        s.objects.emplace(block,std::move(o));return block;
    };
    const auto find=[&](std::uint64_t block,Kind kind)->Object*{
        const auto f=s.objects.find(block);return f!=s.objects.end() && f->second.kind==kind?&f->second:nullptr;
    };
    // 介面指標 → 物件區塊（設定物件可由任一介面傳入）。
    const auto owner_of=[&](std::uint64_t pointer,Kind kind)->std::uint64_t{
        for(unsigned k=0;k<families_of(kind).size();++k){
            if(pointer<std::uint64_t{k}*unit)break;
            const auto block=pointer-std::uint64_t{k}*unit;
            if(find(block,kind))return block;
        }
        return 0;
    };
    const auto hold=[&](std::uint64_t block){if(const auto f=s.objects.find(block);f!=s.objects.end())++f->second.refs;};
    const auto thread_stack=[&]()->std::vector<std::uint64_t>&{return s.stacks[threads_.current];};
    const auto top_context=[&]()->std::uint64_t{
        const auto f=s.stacks.find(threads_.current);return f==s.stacks.end() || f->second.empty()?0:f->second.back();
    };

    const auto code_of=[&](auto&& body)->std::uint32_t{
        try{body();return 0;}
        catch(const Failure& f){return f.code;}
        catch(const MemoryFault&){return e_pointer;}
        catch(const std::bad_alloc&){return e_outofmemory;}
        catch(const std::length_error&){return e_outofmemory;}
        catch(const std::invalid_argument&){return e_invalidarg;}
        catch(const std::exception&){return e_fail;}
    };
    // 客體暫存槽：介面輸出、GUID、32 位元輸出、RESID 輸出、XACTTRANSINFO（40 位元組）。
    constexpr std::uint64_t at_out=0,at_guid=8,at_u32=24,at_resid=32,at_info=40,scratch_size=80;
    std::uint64_t scratch=0;
    struct ScratchGuard {std::function<void()> release;~ScratchGuard(){release();}} guard{[&]{if(scratch)(void)free_heap(m,scratch,gs);}};
    const auto ensure=[&]{if(!scratch){scratch=allocate_heap(m,scratch_size);need(scratch!=0,e_outofmemory);m.fill(GuestAddress{scratch},0,scratch_size);}};
    const auto slot=[&](std::uint64_t offset){return scratch+offset;};

    const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args)->Task{
        if(!object)co_return std::uint64_t{e_pointer};
        std::uint64_t fn=0;
        if(const auto error=code_of([&]{const auto table=get_pointer(object);fn=table?get_pointer(table+std::uint64_t{index}*unit):0;}))co_return std::uint64_t{error};
        if(!fn)co_return std::uint64_t{e_pointer};
        args.insert(args.begin(),object);
        GuestCallback spec{};spec.target=fn;spec.arguments=std::move(args);
        co_return (co_await service_callback::call_native(std::move(spec)))&0xffffffffULL;
    };
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> args)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(args));
    };
    const auto release=[&](std::uint64_t object)->Task{if(!object)co_return std::uint64_t{0};co_return co_await com(object,2,{});};
    const auto query=[&](std::uint64_t object,const Guid& iid,std::uint64_t& result)->Task{
        result=0;
        if(!object)co_return std::uint64_t{e_pointer};
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},iid);put_pointer(slot(at_out),0);}))co_return std::uint64_t{error};
        const auto hr=co_await com(object,0,{slot(at_guid),slot(at_out)});
        if(const auto error=code_of([&]{result=get_pointer(slot(at_out));}))co_return std::uint64_t{error};
        if(failed(hr) && result){(void)co_await release(result);result=0;}
        co_return hr;
    };

    // ---- 物件生命週期 ----
    std::function<Task(std::uint64_t)> drop;
    const auto destroy_activity=[&](std::uint64_t block)->Task{
        auto* o=find(block,Kind::Activity);if(!o)co_return std::uint64_t{0};
        auto activity=std::move(o->activity);o->activity=Activity{};
        for(const auto& [callback,mts]:activity.queue)(void)co_await release(callback);
        if(activity.settings.byot)(void)co_await release(activity.settings.byot);
        if(activity.section){(void)co_await api("kernel32.dll","DeleteCriticalSection",{activity.section});(void)free_heap(m,activity.section,gs);}
        if(activity.event)(void)co_await api("kernel32.dll","CloseHandle",{activity.event});
        s.objects.erase(block);(void)free_heap(m,block,gs);
        co_return std::uint64_t{0};
    };
    const auto close_holder=[&](std::uint64_t block)->Task{
        auto* o=find(block,Kind::Holder);
        if(!o || o->holder.closed)co_return std::uint64_t{0};
        o->holder.closed=true;
        const auto driver=std::exchange(o->holder.driver,0);
        std::vector<std::pair<std::uint64_t,bool>> idle;
        for(const auto& [id,r]:o->holder.resources)if(r.idle)idle.emplace_back(id,r.text);
        o->holder.resources.clear();
        for(const auto& [id,is_text]:idle)(void)co_await com(driver,is_text?8U:7U,{id});
        (void)co_await release(driver);
        co_return std::uint64_t{0};
    };
    drop=[&](std::uint64_t block)->Task{
        auto it=s.objects.find(block);
        if(it==s.objects.end())co_return std::uint64_t{0};
        if(it->second.refs>1){--it->second.refs;co_return std::uint64_t{0};}
        it->second.refs=0;
        if(it->second.kind==Kind::Context && it->second.context.pinned)co_return std::uint64_t{0};
        switch(it->second.kind){
        case Kind::Activity:{
            auto& activity=it->second.activity;
            if(activity.worker){
                // 工作執行緒處理完佇列後結束並釋放活動。
                activity.closing=true;const auto event=activity.event;
                if(event)(void)co_await api("kernel32.dll","SetEvent",{event});
                co_return std::uint64_t{0};
            }
            co_return co_await destroy_activity(block);
        }
        case Kind::Config:{
            const auto byot=std::exchange(it->second.config.byot,0);
            (void)co_await release(byot);
            break;
        }
        case Kind::Context:{
            const auto transaction=std::exchange(it->second.context.transaction,0),external=std::exchange(it->second.context.external,0),
                promoted=std::exchange(it->second.context.promoted,0);
            (void)co_await drop(transaction);(void)co_await release(external);(void)co_await release(promoted);
            break;
        }
        case Kind::Holder:(void)co_await close_holder(block);break;
        case Kind::Manager:if(s.manager==block)s.manager=0;break;
        default:break;
        }
        it=s.objects.find(block);
        if(it!=s.objects.end() && it->second.refs==0){s.objects.erase(it);(void)free_heap(m,block,gs);}
        co_return std::uint64_t{0};
    };
    // 依 riid 回傳物件的介面（已 AddRef）。
    const auto give=[&](std::uint64_t block,Kind kind,std::uint64_t iid_at,std::uint64_t out_at){
        put_pointer(out_at,0);
        const auto k=slot_for(kind,read_guid(iid_at));need(k.has_value(),e_nointerface);
        hold(block);put_pointer(out_at,block+std::uint64_t{*k}*unit);
    };

    // ---- 內容 ----
    // 依設定建立新內容並推入目前執行緒的堆疊（堆疊持有一個參考）。
    const auto enter=[&](const Settings& settings,std::optional<Guid> activity_id,std::uint64_t& block)->Task{
        block=0;
        if(!settings.tip.empty())co_return std::uint64_t{xact_e_tmnotavailable};
        const auto parent=settings.inherit==0?top_context():0;
        const Context* up=nullptr;
        if(parent){
            const auto* po=find(parent,Kind::Context);
            if(!po)co_return std::uint64_t{context_e_nocontext};
            up=&po->context;
        }
        Context c;
        if(const auto error=code_of([&]{c.id=random_guid();}))co_return std::uint64_t{error};
        if(activity_id)c.activity=*activity_id;
        else if(settings.sync==3 || (settings.sync==2 && !(up && up->activity!=Guid{}))){
            if(const auto error=code_of([&]{c.activity=random_guid();}))co_return std::uint64_t{error};
        }else if(settings.sync!=0 && up)c.activity=up->activity;
        if(settings.partition==2)c.partition=settings.partition_id;
        else if(settings.partition==1 && up)c.partition=up->partition;
        std::uint64_t shared=0,external=0;bool create_new=false,proxy=false;
        const auto inherit_external=[&]{if(!shared){external=up->external;proxy=up->external_proxy;}};
        if(settings.byot){external=settings.byot;proxy=settings.byot_proxy;}
        else switch(settings.transaction){
            case 1:if(up){shared=up->transaction;inherit_external();}break;
            case 2:if(up && (up->transaction || up->external)){shared=up->transaction;inherit_external();}else create_new=true;break;
            case 3:create_new=true;break;
            default:break;
        }
        if(external)(void)co_await com(external,1,{});
        std::uint64_t transaction=shared;
        if(const auto error=code_of([&]{
            if(create_new){
                Object t;t.kind=Kind::Transaction;t.transaction.uow=random_guid();t.transaction.isolation=iso_level(settings.isolation);
                transaction=create(std::move(t));
            }else if(shared)hold(shared);
            c.transaction=transaction;c.external=external;c.external_proxy=external!=0 && proxy;c.root=create_new;c.pinned=true;
            Object o;o.kind=Kind::Context;o.refs=0;o.context=c;
            block=create(std::move(o));
            thread_stack().push_back(block);
        })){
            if(create_new && transaction)(void)co_await drop(transaction);
            else if(shared)(void)co_await drop(shared);
            (void)co_await release(external);
            block=0;co_return std::uint64_t{error};
        }
        co_return std::uint64_t{0};
    };
    // 結束最上層內容：根交易依表決提交或中止；回傳 S_OK 或 CONTEXT_E_ABORTED。
    const auto leave=[&](std::uint64_t& outcome)->Task{
        outcome=0;
        auto& stack=thread_stack();
        if(stack.empty())co_return std::uint64_t{0};
        const auto block=stack.back();stack.pop_back();
        if(stack.empty())s.stacks.erase(threads_.current);
        if(auto* o=find(block,Kind::Context)){
            const auto& c=o->context;
            if(auto* t=c.transaction?find(c.transaction,Kind::Transaction):nullptr){
                if(!c.consistent)t->transaction.doomed=true;
                if(c.root){
                    if(t->transaction.state==0 && !t->transaction.doomed)t->transaction.state=1;
                    else t->transaction.state=2;
                    outcome=t->transaction.state==1?0U:context_e_aborted;
                }
            }
        }
        if(auto* o=find(block,Kind::Context)){
            o->context.pinned=false;
            if(o->refs==0)(void)co_await drop(block);
        }
        co_return std::uint64_t{0};
    };
    const auto context_transaction=[&](const Context& c){return c.transaction?c.transaction:c.external;};

    // ITransactionProxy 版面：QI、AddRef、Release、Commit、Abort、Promote(5)、CreateVoter、GetIsolationLevel(7)、GetIdentifier(8)、IsReusable。
    // 回傳內容的 ITransaction（不另 AddRef；內容持有）；ITransactionProxy 先 QI IID_ITransaction，失敗才 Promote，結果快取在內容。
    const auto itransaction_of=[&](std::uint64_t block,std::uint64_t& out_transaction)->Task{
        out_transaction=0;
        auto* o=find(block,Kind::Context);if(!o)co_return std::uint64_t{context_e_nocontext};
        if(o->context.transaction){out_transaction=o->context.transaction;co_return std::uint64_t{0};}
        if(!o->context.external)co_return std::uint64_t{0};
        if(!o->context.external_proxy){out_transaction=o->context.external;co_return std::uint64_t{0};}
        if(o->context.promoted){out_transaction=o->context.promoted;co_return std::uint64_t{0};}
        const auto proxy=o->context.external;
        (void)co_await com(proxy,1,{});
        std::uint64_t promoted=0;
        auto hr=co_await query(proxy,iid_itransaction,promoted);
        if(failed(hr) || !promoted){
            promoted=0;
            if(const auto error=code_of([&]{ensure();put_pointer(slot(at_out),0);})){(void)co_await release(proxy);co_return std::uint64_t{error};}
            hr=co_await com(proxy,5,{slot(at_out)});
            if(const auto error=code_of([&]{promoted=get_pointer(slot(at_out));})){(void)co_await release(proxy);co_return std::uint64_t{error};}
            if(failed(hr) && promoted){(void)co_await release(promoted);promoted=0;}
        }
        (void)co_await release(proxy);
        if(failed(hr) || !promoted)co_return failed(hr)?hr:std::uint64_t{e_unexpected};
        auto* x=find(block,Kind::Context);
        if(!x || x->context.promoted || x->context.external!=proxy){
            // 等候期間內容已銷毀或其他呼叫已完成提升：沿用既有結果。
            (void)co_await release(promoted);
            if(!x)co_return std::uint64_t{context_e_nocontext};
            out_transaction=x->context.promoted?x->context.promoted:0;
            co_return std::uint64_t{0};
        }
        x->context.promoted=promoted;out_transaction=promoted;
        co_return std::uint64_t{0};
    };

    // ---- 活動 ----
    const auto run_call=[&](std::uint64_t block,std::uint64_t target,bool mts)->Task{
        auto* o=find(block,Kind::Activity);if(!o)co_return std::uint64_t{e_unexpected};
        const auto settings=o->activity.settings;const auto id=o->activity.id;const auto section=o->activity.section;
        const bool serialize=settings.sync!=0 && section;
        if(settings.byot)(void)co_await com(settings.byot,1,{});
        hold(block);
        if(serialize)(void)co_await api("kernel32.dll","EnterCriticalSection",{section});
        std::uint64_t context=0;
        auto hr=co_await enter(settings,id,context);
        if(!failed(hr)){
            hr=co_await com(target,3,{});
            std::uint64_t outcome=0;(void)co_await leave(outcome);
        }
        if(serialize)(void)co_await api("kernel32.dll","LeaveCriticalSection",{section});
        if(settings.byot)(void)co_await release(settings.byot);
        (void)co_await drop(block);
        (void)mts;
        co_return hr;
    };
    const auto settings_of=[&](std::uint64_t config,Settings& result)->Task{
        const auto block=owner_of(config,Kind::Config);
        if(!block)co_return std::uint64_t{e_invalidarg};
        result=find(block,Kind::Config)->config;
        if(result.byot)(void)co_await com(result.byot,1,{});
        co_return std::uint64_t{0};
    };
    const auto make_activity=[&](Settings settings,std::uint64_t iid_at,std::uint64_t out_at)->Task{
        std::uint64_t section=0,event=0,block=0;
        auto error=code_of([&]{section=allocate_heap(m,x86_?24U:40U);need(section!=0,e_outofmemory);m.fill(GuestAddress{section},0,x86_?24U:40U);});
        if(!error){
            (void)co_await api("kernel32.dll","InitializeCriticalSection",{section});
            event=(co_await api("kernel32.dll","CreateEventW",{0,0,0,0}))&mask;
            if(!event)error=e_outofmemory;
        }
        if(!error)error=code_of([&]{
            Object o;o.kind=Kind::Activity;o.activity.settings=settings;o.activity.id=random_guid();o.activity.section=section;o.activity.event=event;
            block=create(std::move(o));
            settings.byot=0; // 參考已移交給活動
        });
        if(error){
            if(section){(void)co_await api("kernel32.dll","DeleteCriticalSection",{section});(void)free_heap(m,section,gs);}
            if(event)(void)co_await api("kernel32.dll","CloseHandle",{event});
            (void)co_await release(settings.byot);
            co_return std::uint64_t{error};
        }
        error=code_of([&]{give(block,Kind::Activity,iid_at,out_at);});
        (void)co_await drop(block);
        co_return std::uint64_t{error};
    };

    // ---- 資源分配器 ----
    const auto expire=[&](std::uint64_t block)->Task{
        auto* o=find(block,Kind::Holder);if(!o)co_return std::uint64_t{0};
        const auto now=std::chrono::steady_clock::now();const auto driver=o->holder.driver;
        std::vector<std::pair<std::uint64_t,bool>> gone;
        for(auto it=o->holder.resources.begin();it!=o->holder.resources.end();){
            if(it->second.idle && it->second.expire<=now){gone.emplace_back(it->first,it->second.text);it=o->holder.resources.erase(it);}else ++it;
        }
        for(const auto& [id,is_text]:gone)(void)co_await com(driver,is_text?8U:7U,{id});
        co_return std::uint64_t{0};
    };
    // 內容所在交易的識別：內部交易的 UOW；外部交易以 ITransaction::GetTransactionInfo（第 5 槽，uow 在開頭）
    // 或 ITransactionProxy::GetIdentifier（第 8 槽）取得。沒有交易時為全 0。
    const auto context_uow=[&](std::uint64_t block,Guid& id,bool& external)->Task{
        id=Guid{};external=false;
        auto* o=find(block,Kind::Context);if(!o)co_return std::uint64_t{0};
        if(auto* t=o->context.transaction?find(o->context.transaction,Kind::Transaction):nullptr){id=t->transaction.uow;co_return std::uint64_t{0};}
        if(!o->context.external)co_return std::uint64_t{0};
        const auto source=o->context.external;const bool proxy=o->context.external_proxy;external=true;
        if(const auto error=code_of([&]{ensure();m.fill(GuestAddress{slot(at_info)},0,40);}))co_return std::uint64_t{error};
        (void)co_await com(source,1,{});
        if(!failed(co_await com(source,proxy?8U:5U,{slot(at_info)})))m.read(GuestAddress{slot(at_info)},id);
        (void)co_await release(source);
        co_return std::uint64_t{0};
    };
    // 內部交易是否仍在進行中（外部交易無從得知，一律視為進行中）。
    const auto transaction_active=[&](const Guid& id,bool external){
        if(external)return true;
        for(const auto& [block,object]:s.objects)if(object.kind==Kind::Transaction && object.transaction.uow==id && object.transaction.state==0)return true;
        return false;
    };
    const auto current_transaction=[&](std::uint64_t& transaction)->Task{
        transaction=0;
        const auto top=top_context();if(!top)co_return std::uint64_t{0};
        (void)co_await itransaction_of(top,transaction);
        co_return std::uint64_t{0};
    };

    std::uint64_t result=0;
    try{
        if(name=="CoCreateInstance" || name=="CoGetClassObject"){
            // CServiceConfig 的啟用（由 ole32 的內建類別分派進入）。
            const bool instance=name=="CoCreateInstance";
            const auto out_at=arg(4),iid_at=arg(3);out(out_at);
            if(instance && arg(1))fail(class_e_noaggregation);
            if(!(u32(instance?2:1)&0x17U))fail(regdb_e_classnotreg);
            Object o;o.kind=instance?Kind::Config:Kind::Factory;
            const auto block=create(std::move(o));
            const auto error=code_of([&]{give(block,instance?Kind::Config:Kind::Factory,iid_at,out_at);});
            (void)co_await drop(block);
            if(error)fail(error);
        }else if(name=="CoCreateActivity" || name=="MTSCreateActivity"){
            const bool mts=name=="MTSCreateActivity";
            const auto iid_at=arg(mts?0:1),out_at=arg(mts?1:2);out(out_at);(void)read_guid(iid_at);
            Settings settings;
            if(mts){settings.sync=3;settings.pool=2;} // MTSCreateActivity：單執行緒套間
            else{
                need(arg(0)!=0,e_invalidarg);const auto hr=co_await settings_of(arg(0),settings);if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                if(settings.pool_set && settings.pool==0){(void)co_await release(settings.byot);fail(co_e_threadpool_config);}
                if(!settings.pool_set || settings.pool==1){
                    // CSC_ThreadPoolInherit（未選擇時亦同）：沿用呼叫端套間；STA／主 STA 用 STA，其餘（MTA、NA、未初始化）用 MTA。
                    std::uint64_t type=0;
                    if(!code_of([&]{ensure();store32(slot(at_u32),1);store32(slot(at_u32)+4,0);})){
                        const auto hr2=co_await api("ole32.dll","CoGetApartmentType",{slot(at_u32),slot(at_u32)+4});
                        type=failed(hr2)?1U:m.load(GuestAddress{slot(at_u32)},32);
                    }
                    settings.pool=type==0 || type==3?2U:3U;
                }
            }
            const auto hr=co_await make_activity(std::move(settings),iid_at,out_at);
            if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        }else if(name=="CoEnterServiceDomain"){
            need(arg(0)!=0,e_invalidarg);
            Settings settings;auto hr=co_await settings_of(arg(0),settings);
            if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            std::uint64_t block=0;hr=co_await enter(settings,std::nullopt,block);
            (void)co_await release(settings.byot);
            if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        }else if(name=="CoLeaveServiceDomain"){
            std::uint64_t outcome=0;(void)co_await leave(outcome);
            if(arg(0)){
                std::uint64_t status=0;
                if(!failed(co_await query(arg(0),iid_transaction_status,status)) && status)(void)co_await com(status,3,{outcome});
                (void)co_await release(status);
            }
        }else if(name=="GetObjectContext"){
            out(arg(0));const auto top=top_context();need(top!=0 && find(top,Kind::Context)!=nullptr,context_e_nocontext);
            hold(top);put_pointer(arg(0),top);
        }else if(name=="SafeRef"){
            // 沒有跨內容包裝：安全參考就是物件本身的 riid 介面（已 AddRef）；失敗回 NULL。
            Guid iid{};std::uint64_t pointer=0;
            if(arg(1) && !code_of([&]{iid=read_guid(arg(0));}))(void)co_await query(arg(1),iid,pointer);
            result=pointer;
        }else if(name=="GetManagedExtensions"){need(arg(0)!=0,e_pointer);store32(arg(0),0);}
        else if(name=="RecycleSurrogate")result=context_e_nocontext;
        else if(name=="GetDispenserManager"){
            out(arg(0));
            if(!s.manager){Object o;o.kind=Kind::Manager;s.manager=create(std::move(o));}
            else hold(s.manager);
            put_pointer(arg(0),s.manager);
        }else if(name=="ThreadProc"){
            // 活動的工作執行緒：依序執行非同步呼叫，活動釋放後結束。
            const auto block=arg(0);
            auto* o=find(block,Kind::Activity);
            if(o){
                const auto pool=o->activity.settings.pool;
                const auto initialized=co_await api("ole32.dll","CoInitializeEx",{0,pool==2?2U:0U});
                for(;;){
                    o=find(block,Kind::Activity);if(!o)break;
                    if(!o->activity.queue.empty()){
                        const auto [target,mts]=o->activity.queue.front();o->activity.queue.pop_front();
                        (void)co_await run_call(block,target,mts);
                        (void)co_await release(target);
                        continue;
                    }
                    if(o->activity.closing)break;
                    const auto event=o->activity.event;
                    (void)co_await api("kernel32.dll","WaitForSingleObject",{event,0xFFFFFFFFULL});
                }
                if(!failed(initialized))(void)co_await api("ole32.dll","CoUninitialize",{});
                if(auto* x=find(block,Kind::Activity)){x->activity.worker=false;if(x->refs==0)(void)co_await destroy_activity(block);}
            }
            result=0;
        }else{
            // ---- COM 方法 ----
            Kind kind=Kind::Factory;unsigned k=0;bool known=false;
            for(const auto candidate:{Kind::Config,Kind::Context,Kind::Activity,Kind::Transaction,Kind::Manager,Kind::Holder,Kind::Factory}){
                const auto list=families_of(candidate);
                for(unsigned i=0;i<list.size();++i)if(list[i]==family){kind=candidate;k=i;known=true;}
            }
            need(known,e_notimpl);
            const auto self=arg(0)-std::uint64_t{k}*unit;
            auto* o=find(self,kind);need(o!=nullptr,e_pointer);
            if(name=="QueryInterface"){give(self,kind,arg(1),arg(2));}
            else if(name=="AddRef")result=++o->refs;
            else if(name=="Release"){result=o->refs>1?o->refs-1:0;(void)co_await drop(self);}
            else if(kind==Kind::Config){
                auto& c=o->config;
                const auto choose=[&](std::uint32_t& field,std::uint32_t limit){need(u32(1)<=limit,e_invalidarg);field=u32(1);};
                if(name=="ContainingContextTreatment")choose(c.inherit,1);
                else if(name=="SelectThreadPool"){choose(c.pool,3);c.pool_set=true;}
                else if(name=="SetBindingInfo")choose(c.binding,1);
                else if(name=="ConfigureTransaction")choose(c.transaction,3);
                else if(name=="IsolationLevel")choose(c.isolation,4);
                else if(name=="TransactionTimeout")c.timeout=u32(1);
                else if(name=="BringYourOwnTransaction")c.tip=text(arg(1));
                else if(name=="NewTransactionDescription")c.description=text(arg(1));
                else if(name=="ConfigureBYOT" || name=="ConfigureBYOTSysTxn"){
                    if(arg(1))(void)co_await com(arg(1),1,{});
                    std::uint64_t old=0;
                    if(auto* x=find(self,Kind::Config)){old=std::exchange(x->config.byot,arg(1));x->config.byot_proxy=arg(1)!=0 && name=="ConfigureBYOTSysTxn";}
                    (void)co_await release(old);
                }else if(name=="ConfigureSynchronization")choose(c.sync,3);
                else if(name=="IISIntrinsicsConfig")choose(c.iis,1);
                else if(name=="ComTIIntrinsicsConfig")choose(c.comti,1);
                else if(name=="TrackerConfig"){need(u32(1)<=1,e_invalidarg);c.tracker=u32(1);c.tracker_app=text(arg(2));c.tracker_context=text(arg(3));}
                else if(name=="PartitionConfig")choose(c.partition,2);
                else if(name=="PartitionID")c.partition_id=read_guid(arg(1));
                else if(name=="SxsConfig")choose(c.sxs,2);
                else if(name=="SxsName")c.sxs_name=text(arg(1));
                else if(name=="SxsDirectory")c.sxs_directory=text(arg(1));
                else result=e_notimpl;
            }else if(kind==Kind::Context){
                auto& c=o->context;
                const bool in_transaction=context_transaction(c)!=0;
                if(name=="CreateInstance"){
                    out(arg(3));
                    result=(co_await api("ole32.dll","CoCreateInstance",{arg(1),0,0x17,arg(2),arg(3)}))&0xffffffffULL;
                }else if(name=="SetComplete"){c.done=true;c.consistent=true;}
                else if(name=="SetAbort"){c.done=true;c.consistent=false;}
                else if(name=="EnableCommit"){c.done=false;c.consistent=true;}
                else if(name=="DisableCommit"){c.done=false;c.consistent=false;}
                else if(name=="IsInTransaction")result=in_transaction?1U:0U;
                else if(name=="IsSecurityEnabled")result=0;
                else if(name=="IsCallerInRole"){need(arg(2)!=0,e_pointer);store32(arg(2),1);}
                else if(name=="GetTransaction"){
                    out(arg(1));
                    if(c.transaction){hold(c.transaction);put_pointer(arg(1),c.transaction);}
                    else if(c.external){
                        std::uint64_t transaction=0;const auto hr=co_await itransaction_of(self,transaction);
                        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                        need(transaction!=0,e_unexpected);
                        (void)co_await com(transaction,1,{});put_pointer(arg(1),transaction);
                    }else result=s_false;
                }else if(name=="GetTransactionId"){
                    need(arg(1)!=0,e_pointer);Guid id{};bool external=false;
                    (void)co_await context_uow(self,id,external);
                    write_guid(arg(1),id);
                }else if(name=="GetActivityId")write_guid(arg(1),c.activity);
                else if(name=="GetContextId")write_guid(arg(1),c.id);
                else if(name=="GetPartitionId")write_guid(arg(1),c.partition);
                else if(name=="GetApplicationId")write_guid(arg(1),Guid{});
                else if(name=="GetApplicationInstanceId")write_guid(arg(1),Guid{});
                else if(name=="SetDeactivateOnReturn")c.done=static_cast<std::uint16_t>(arg(1))!=0; // VARIANT_BOOL
                else if(name=="GetDeactivateOnReturn"){need(arg(1)!=0,e_pointer);m.store(GuestAddress{arg(1)},16,c.done?0xFFFFU:0U);}
                else if(name=="SetMyTransactionVote"){need(u32(1)<=1,e_invalidarg);need(in_transaction,context_e_notransaction);c.consistent=u32(1)==0;}
                else if(name=="GetMyTransactionVote"){need(arg(1)!=0,e_pointer);need(in_transaction,context_e_notransaction);store32(arg(1),c.consistent?0U:1U);}
                else result=e_notimpl;
            }else if(kind==Kind::Activity){
                auto& act=o->activity;
                if(name=="SynchronousCall"){
                    need(arg(1)!=0,e_pointer);
                    result=co_await run_call(self,arg(1),k==1);
                }else if(name=="AsynchronousCall" || name=="AsyncCall"){
                    need(arg(1)!=0,e_pointer);
                    (void)co_await com(arg(1),1,{});
                    auto* x=find(self,Kind::Activity);
                    if(!x){(void)co_await release(arg(1));fail(e_unexpected);}
                    x->activity.queue.emplace_back(arg(1),k==1);
                    if(!x->activity.worker){
                        x->activity.worker=true;
                        const auto thread=(co_await api("kernel32.dll","CreateThread",{0,0,resolve("internal-comsvcs-worker","ThreadProc").value,self,0,0}))&mask;
                        if(!thread){
                            bool orphan=false;
                            if(auto* y=find(self,Kind::Activity)){
                                // 只移除本次的呼叫；等候期間其他執行緒排入的呼叫留給下一次 AsynchronousCall 建立的工作執行緒。
                                y->activity.worker=false;
                                auto& queue=y->activity.queue;
                                if(const auto at=std::find_if(queue.begin(),queue.end(),[&](const auto& entry){return entry.first==arg(1);});at!=queue.end())queue.erase(at);
                                orphan=y->refs==0;
                            }
                            (void)co_await release(arg(1));
                            if(orphan)(void)co_await destroy_activity(self); // 等候期間最後參考已釋放
                            fail(e_outofmemory);
                        }
                        (void)co_await api("kernel32.dll","CloseHandle",{thread});
                    }
                    if(auto* y=find(self,Kind::Activity))(void)co_await api("kernel32.dll","SetEvent",{y->activity.event});
                }else if(name=="BindToCurrentThread")act.bound=true;
                else if(name=="UnbindFromThread")act.bound=false;
                else result=e_notimpl; // IMTSActivity::Reserved1
            }else if(kind==Kind::Transaction){
                auto& t=o->transaction;
                if(name=="Commit")result=t.state==0?xact_e_notsupported:xact_e_notransaction;
                else if(name=="Abort"){
                    need(t.state==0,xact_e_notransaction);need(u32(2)==0,xact_e_cantretain);
                    t.doomed=true;
                }else if(name=="GetTransactionInfo"){
                    need(arg(1)!=0,e_pointer);m.fill(GuestAddress{arg(1)},0,40);
                    m.write(GuestAddress{arg(1)},t.uow);store32(arg(1)+16,t.isolation);store32(arg(1)+24,2); // grfTCSupported＝XACTTC_SYNC
                }else result=e_notimpl;
            }else if(kind==Kind::Manager){
                if(name=="RegisterDispenser"){
                    out(arg(3));need(arg(1)!=0,e_pointer);
                    const auto label=text(arg(2));
                    (void)co_await com(arg(1),1,{});
                    std::uint64_t block=0;
                    const auto error=code_of([&]{Object h;h.kind=Kind::Holder;h.holder.driver=arg(1);h.holder.name=label;block=create(std::move(h));});
                    if(error){(void)co_await release(arg(1));fail(error);}
                    put_pointer(arg(3),block);
                }else if(name=="GetContext"){
                    need(arg(1)!=0 && arg(2)!=0,e_pointer);
                    const auto top=top_context();
                    std::uint64_t transaction=0;(void)co_await current_transaction(transaction);
                    put_pointer(arg(1),top);put_pointer(arg(2),transaction);
                }else result=e_notimpl;
            }else if(kind==Kind::Holder){
                need(!o->holder.closed,e_unexpected);
                if(name=="AllocResource"){
                    need(arg(2)!=0,e_pointer);put_pointer(arg(2),0);
                    const auto type=arg(1)&mask;
                    (void)co_await expire(self);
                    std::uint64_t transaction=0;(void)co_await current_transaction(transaction);
                    Guid uow{};bool uow_external=false;
                    if(const auto top=top_context())(void)co_await context_uow(top,uow,uow_external);
                    ensure();
                    // 候選：未登記或已登記在目前交易的閒置資源；登記在其他交易者，須等該交易結束才可改登記重用
                    // （交易完成前只供同一交易重用）。needs＝須以 EnlistResource 改登記或解除登記。
                    std::vector<std::pair<std::uint64_t,bool>> candidates;
                    if(auto* h=find(self,Kind::Holder))for(const auto& [id,r]:h->holder.resources){
                        if(!r.idle || r.text || r.type!=type)continue;
                        const bool enlisted=transaction!=0;
                        const bool same=r.enlisted==enlisted && (!enlisted || (uow!=Guid{} && r.uow==uow));
                        if(!same && r.enlisted && transaction_active(r.uow,r.uow_external))continue;
                        candidates.emplace_back(id,!same);
                    }
                    std::uint64_t chosen=0;bool enlist=false;std::uint32_t best=0;
                    for(const auto& [id,needs]:candidates){
                        auto* h=find(self,Kind::Holder);if(!h || h->holder.closed)fail(e_unexpected);
                        const auto driver=h->holder.driver;
                        store32(slot(at_u32),0);
                        if(failed(co_await com(driver,4,{type,id,needs?1U:0U,slot(at_u32)})))continue;
                        const auto rating=static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32));
                        if(rating>best){best=rating;chosen=id;enlist=needs;}
                        if(best>=100)break;
                    }
                    // 閒置資源保留上次登記的交易：與目前交易不同（含目前沒有交易而資源仍有登記）時，
                    // 以 EnlistResource(id, 目前交易) 改登記或解除登記（TransId＝0）。
                    auto* h=find(self,Kind::Holder);if(!h || h->holder.closed)fail(e_unexpected);
                    const auto driver=h->holder.driver;
                    if(chosen){
                        // 評分期間其他執行緒可能已配出、銷毀或要求銷毀：重新確認仍可配出才標為使用中。
                        const auto f=h->holder.resources.find(chosen);
                        if(f==h->holder.resources.end() || !f->second.idle || f->second.destroy || f->second.text || f->second.type!=type){chosen=0;enlist=false;}
                        else f->second.idle=false;
                    }
                    if(chosen){
                        if(enlist && failed(co_await com(driver,5,{chosen,transaction}))){
                            if(auto* x=find(self,Kind::Holder))x->holder.resources.erase(chosen);
                            (void)co_await com(driver,7,{chosen});chosen=0;
                        }
                    }
                    if(!chosen){
                        put_pointer(slot(at_resid),0);store32(slot(at_u32),0);
                        const auto hr=co_await com(driver,3,{type,slot(at_resid),slot(at_u32)});
                        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                        chosen=get_pointer(slot(at_resid));
                        const auto timeout=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32)},32));
                        if(auto* x=find(self,Kind::Holder);x && !x->holder.closed){Resource r;r.type=type;r.timeout=timeout;x->holder.resources[chosen]=r;}
                        if(transaction && failed(co_await com(driver,5,{chosen,transaction}))){
                            if(auto* x=find(self,Kind::Holder))x->holder.resources.erase(chosen);
                            (void)co_await com(driver,7,{chosen});
                            fail(context_e_aborted);
                        }
                    }
                    if(auto* x=find(self,Kind::Holder))if(const auto f=x->holder.resources.find(chosen);f!=x->holder.resources.end()){
                        f->second.uow=uow;f->second.uow_external=uow_external;f->second.enlisted=transaction!=0;
                    }
                    put_pointer(arg(2),chosen);
                }else if(name=="FreeResource"){
                    const auto id=arg(1)&mask;
                    auto f=o->holder.resources.find(id);need(f!=o->holder.resources.end() && !f->second.idle && !f->second.text,e_invalidarg);
                    const auto driver=o->holder.driver;const bool destroy=f->second.destroy || f->second.timeout<=0;const auto timeout=f->second.timeout;
                    bool keep=false;
                    if(!destroy)keep=!failed(co_await com(driver,6,{id}));
                    auto* x=find(self,Kind::Holder);
                    if(x && !x->holder.closed){
                        // ResetResource 期間資源可能已被移除或要求銷毀：依目前狀態決定。
                        const auto current=x->holder.resources.find(id);
                        if(current==x->holder.resources.end())keep=false;
                        else if(keep && !current->second.destroy){
                            auto& r=current->second;r.idle=true; // 保留 r.uow：重用時依此判斷是否須改登記
                            r.expire=std::chrono::steady_clock::now()+std::chrono::seconds(timeout);
                        }else{keep=false;x->holder.resources.erase(current);}
                    }else keep=false;
                    if(!keep)(void)co_await com(driver,7,{id});
                    (void)co_await expire(self);
                }else if(name=="TrackResource" || name=="TrackResourceS"){
                    const auto id=arg(1)&mask;need(id!=0 || name=="TrackResource",e_invalidarg);
                    need(!o->holder.resources.contains(id),e_invalidarg);
                    Resource r;r.text=name=="TrackResourceS";o->holder.resources[id]=r;
                }else if(name=="UntrackResource" || name=="UntrackResourceS"){
                    const auto f=o->holder.resources.find(arg(1)&mask);need(f!=o->holder.resources.end(),e_invalidarg);
                    o->holder.resources.erase(f);
                }else if(name=="Close")(void)co_await close_holder(self);
                else if(name=="RequestDestroyResource"){
                    const auto id=arg(1)&mask;
                    auto f=o->holder.resources.find(id);need(f!=o->holder.resources.end(),e_invalidarg);
                    if(f->second.idle){
                        const bool is_text=f->second.text;const auto driver=o->holder.driver;o->holder.resources.erase(f);
                        (void)co_await com(driver,is_text?8U:7U,{id});
                    }else f->second.destroy=true;
                }else result=e_notimpl;
            }else{
                // 類別工廠
                if(name=="CreateInstance"){
                    out(arg(3));need(arg(1)==0,class_e_noaggregation);
                    Object c;c.kind=Kind::Config;const auto block=create(std::move(c));
                    const auto error=code_of([&]{give(block,Kind::Config,arg(2),arg(3));});
                    (void)co_await drop(block);
                    if(error)fail(error);
                }else if(name=="LockServer")result=0;
                else result=e_notimpl;
            }
        }
    }
    catch(const Failure& f){result=f.code;}
    catch(const MemoryFault&){result=e_pointer;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    catch(const std::length_error&){result=e_outofmemory;}
    catch(const std::invalid_argument&){result=e_invalidarg;}
    catch(const std::exception&){result=e_fail;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
