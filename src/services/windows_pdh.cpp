#include "ansi_codepage.hpp"
#include "visible_processors.hpp"
#include "pdh_path_parse.h"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/processor_information.hpp"
#include "x64arm/system_performance.hpp"
#include "x64arm/windows_power.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include "x64arm/x87_fp.hpp"
extern "C" {
#include "softfloat.h"
}

namespace x64arm {
// PDH 即時計數器：Processor／Processor Information／Memory 物件以虛擬 vCPU 為實例，
// 取樣來源與 GetSystemTimes、CallNtPowerInformation、GetPerformanceInfo 相同。
namespace pdh {
constexpr std::uint32_t no_machine=0x800007D0U,more_data=0x800007D2U,no_data=0x800007D5U,no_instance=0x800007D1U;
constexpr std::uint32_t no_object=0xC0000BB8U,no_counter=0xC0000BB9U,invalid_cstatus=0xC0000BBAU,memory_failure=0xC0000BBBU;
constexpr std::uint32_t invalid_handle=0xC0000BBCU,invalid_argument=0xC0000BBDU,bad_name=0xC0000BC0U,invalid_data=0xC0000BC6U,not_implemented=0xC0000BD3U;
enum class Object {Processor,ProcessorInformation,Memory};
enum class Counter {ProcessorTime,IdleTime,UserTime,PrivilegedTime,Frequency,Performance,Utility,MaximumFrequency,
    AvailableBytes,AvailableKBytes,AvailableMBytes,CommittedBytes,CommitLimit,CommittedInUse};
struct CounterName {Object object;std::u16string_view name;Counter counter;std::uint32_t type;bool rate,percent;};
constexpr std::uint32_t timer=0x20510500U,timer_inverse=0x21510500U,raw=0x00010000U,large_raw=0x00010100U,bulk=0x40020500U,fraction=0x20020400U;
constexpr CounterName counter_names[]{
    {Object::Processor,u"% processor time",Counter::ProcessorTime,timer_inverse,true,true},
    {Object::Processor,u"% idle time",Counter::IdleTime,timer,true,true},
    {Object::Processor,u"% user time",Counter::UserTime,timer,true,true},
    {Object::Processor,u"% privileged time",Counter::PrivilegedTime,timer,true,true},
    {Object::ProcessorInformation,u"% processor time",Counter::ProcessorTime,timer_inverse,true,true},
    {Object::ProcessorInformation,u"% idle time",Counter::IdleTime,timer,true,true},
    {Object::ProcessorInformation,u"% user time",Counter::UserTime,timer,true,true},
    {Object::ProcessorInformation,u"% privileged time",Counter::PrivilegedTime,timer,true,true},
    {Object::ProcessorInformation,u"processor frequency",Counter::Frequency,raw,false,false},
    {Object::ProcessorInformation,u"% processor performance",Counter::Performance,bulk,true,false},
    {Object::ProcessorInformation,u"% processor utility",Counter::Utility,bulk,true,true},
    {Object::ProcessorInformation,u"% of maximum frequency",Counter::MaximumFrequency,raw,false,true},
    {Object::Memory,u"available bytes",Counter::AvailableBytes,large_raw,false,false},
    {Object::Memory,u"available kbytes",Counter::AvailableKBytes,large_raw,false,false},
    {Object::Memory,u"available mbytes",Counter::AvailableMBytes,large_raw,false,false},
    {Object::Memory,u"committed bytes",Counter::CommittedBytes,large_raw,false,false},
    {Object::Memory,u"commit limit",Counter::CommitLimit,large_raw,false,false},
    {Object::Memory,u"% committed bytes in use",Counter::CommittedInUse,fraction,false,true},
};
struct Snapshot {
    std::uint64_t timestamp{};
    std::vector<SystemCpuTime> cpus;SystemCpuTime total;
    std::vector<std::array<std::uint32_t,6>> power;std::uint32_t nominal_mhz{};
    SystemPerformance memory;
};
struct Path {Object object{};const CounterName* counter{};std::u16string instance;bool wildcard{},has_instance{};};
struct CounterState {std::uint64_t query{},user{};Path path;std::shared_ptr<const Snapshot> previous,current;std::int32_t scale{};};
struct Query {std::uint64_t user{};std::vector<std::uint64_t> counters;std::uint64_t registration{};};
std::u16string fold(std::u16string_view text){std::u16string result(text);for(auto& c:result)c=unicode_case_unit(c,false);return result;}
std::uint32_t parse(std::u16string_view text,Path& out){
    if(text.starts_with(u"\\\\")){
        const auto end=text.find(u'\\',2);if(end==text.npos)return bad_name;
        const auto machine=fold(text.substr(2,end-2));
        if(machine!=u"." && machine!=u"localhost" && machine!=u"x64arm")return no_machine;
        text.remove_prefix(end);
    }
    if(!text.starts_with(u"\\"))return bad_name;text.remove_prefix(1);
    const auto separator=text.rfind(u'\\');if(separator==text.npos || separator+1==text.size())return bad_name;
    auto object=text.substr(0,separator);const auto counter=fold(text.substr(separator+1));
    if(const auto open=object.find(u'(');open!=object.npos){
        if(!object.ends_with(u')'))return bad_name;
        out.instance=std::u16string(object.substr(open+1,object.size()-open-2));out.has_instance=true;object=object.substr(0,open);
        if(out.instance.empty())return bad_name;
        if(const auto index=out.instance.find(u'#');index!=out.instance.npos){
            // 同名實例索引：本實例集合沒有重名，#0 等同無索引。
            if(out.instance.substr(index+1)!=u"0")out.instance=u"\x01";else out.instance.resize(index);
        }
        out.wildcard=out.instance==u"*";
    }
    const auto name=fold(object);
    if(name==u"processor")out.object=Object::Processor;
    else if(name==u"processor information")out.object=Object::ProcessorInformation;
    else if(name==u"memory")out.object=Object::Memory;
    else return no_object;
    if(out.object==Object::Memory && out.has_instance)return bad_name;
    if(out.object!=Object::Memory && !out.has_instance)return bad_name;
    for(const auto& item:counter_names)if(item.object==out.object && item.name==counter){out.counter=&item;return 0;}
    return no_counter;
}
// 英文顯示名稱與 Perflib\009 的標準索引（0 表示該名稱沒有固定索引）。
struct DisplayName {Object object;Counter counter;std::u16string_view name;std::uint32_t index;};
constexpr std::u16string_view object_names[]{u"Processor",u"Processor Information",u"Memory"};
constexpr DisplayName display_names[]{
    {Object::Processor,Counter::ProcessorTime,u"% Processor Time",6},{Object::Processor,Counter::IdleTime,u"% Idle Time",0},
    {Object::Processor,Counter::UserTime,u"% User Time",142},{Object::Processor,Counter::PrivilegedTime,u"% Privileged Time",144},
    {Object::ProcessorInformation,Counter::ProcessorTime,u"% Processor Time",6},{Object::ProcessorInformation,Counter::IdleTime,u"% Idle Time",0},
    {Object::ProcessorInformation,Counter::UserTime,u"% User Time",142},{Object::ProcessorInformation,Counter::PrivilegedTime,u"% Privileged Time",144},
    {Object::ProcessorInformation,Counter::Frequency,u"Processor Frequency",0},{Object::ProcessorInformation,Counter::Performance,u"% Processor Performance",0},
    {Object::ProcessorInformation,Counter::Utility,u"% Processor Utility",0},{Object::ProcessorInformation,Counter::MaximumFrequency,u"% of Maximum Frequency",0},
    {Object::Memory,Counter::AvailableBytes,u"Available Bytes",24},{Object::Memory,Counter::AvailableKBytes,u"Available KBytes",0},
    {Object::Memory,Counter::AvailableMBytes,u"Available MBytes",0},{Object::Memory,Counter::CommittedBytes,u"Committed Bytes",26},
    {Object::Memory,Counter::CommitLimit,u"Commit Limit",30},{Object::Memory,Counter::CommittedInUse,u"% Committed Bytes In Use",0}};
// 經查證的 Windows 標準索引；System 物件本身沒有提供計數器，但名稱查詢與 Windows 一致。
constexpr std::pair<std::uint32_t,std::u16string_view> standard_indexes[]{{2,u"System"},{4,u"Memory"},{6,u"% Processor Time"},{24,u"Available Bytes"},{26,u"Committed Bytes"},
    {30,u"Commit Limit"},{142,u"% User Time"},{144,u"% Privileged Time"},{238,u"Processor"}};
std::vector<std::u16string> instances(Object object,unsigned count){
    std::vector<std::u16string> result;
    if(object==Object::Memory){result.emplace_back();return result;}
    for(unsigned i=0;i<count;++i)result.push_back((object==Object::ProcessorInformation?u"0,":u"")+utf8_to_utf16(std::to_string(i)));
    if(object==Object::ProcessorInformation)result.push_back(u"0,_Total");
    result.push_back(u"_Total");return result;
}
// 回傳 std::nullopt 代表此實例沒有可用資料；error 指出應回報的 CStatus。
std::optional<double> value(const CounterState& counter,std::size_t index,unsigned count,std::uint32_t& error){
    const auto& current=*counter.current;const auto cpu=std::min<std::size_t>(index,count);
    const auto times=[&](const Snapshot& snapshot){return cpu<count?snapshot.cpus.at(cpu):snapshot.total;};
    const auto megahertz=[&](const Snapshot& snapshot,unsigned field)->double{
        if(snapshot.power.empty())return -1;
        if(cpu<count)return snapshot.power.at(cpu)[field];
        double sum=0;for(const auto& item:snapshot.power)sum+=item[field];return sum/static_cast<double>(snapshot.power.size());
    };
    const auto& name=*counter.path.counter;error=invalid_cstatus;
    if(name.object==Object::Memory){
        if(current.memory.error)return std::nullopt;const auto& pages=current.memory.pages;
        switch(name.counter){
        case Counter::AvailableBytes:return static_cast<double>(pages[4])*4096;
        case Counter::AvailableKBytes:return static_cast<double>(pages[4])*4;
        case Counter::AvailableMBytes:return std::floor(static_cast<double>(pages[4])*4096/1048576);
        case Counter::CommittedBytes:return static_cast<double>(pages[0])*4096;
        case Counter::CommitLimit:return static_cast<double>(pages[1])*4096;
        default:return pages[1]?100.0*static_cast<double>(pages[0])/static_cast<double>(pages[1]):0.0;
        }
    }
    if(name.counter==Counter::Frequency || name.counter==Counter::MaximumFrequency){
        const auto now=megahertz(current,2),maximum=megahertz(current,1);if(now<0)return std::nullopt;
        if(name.counter==Counter::Frequency)return now;return maximum>0?100.0*now/maximum:0.0;
    }
    if(!counter.previous)return std::nullopt;
    const auto before=times(*counter.previous),after=times(current);
    const auto delta=[](std::uint64_t a,std::uint64_t b){return b>=a?static_cast<double>(b-a):0.0;};
    const auto total=delta(before.kernel+before.user,after.kernel+after.user),idle=delta(before.idle,after.idle);
    const auto busy=total>idle?total-idle:0.0;
    const auto performance=[&]()->double{
        const auto now=megahertz(current,2);if(now<0)return -1;
        const double base=current.nominal_mhz?current.nominal_mhz:megahertz(current,1);return base>0?100.0*now/base:-1;
    };
    switch(name.counter){
    case Counter::ProcessorTime:return total>0?100.0*busy/total:0.0;
    case Counter::IdleTime:return total>0?100.0*std::min(idle,total)/total:0.0;
    case Counter::UserTime:return total>0?100.0*delta(before.user,after.user)/total:0.0;
    case Counter::PrivilegedTime:{const auto kernel=delta(before.kernel,after.kernel);return total>0?100.0*(kernel>idle?kernel-idle:0.0)/total:0.0;}
    case Counter::Performance:{const auto p=performance();if(p<0)return std::nullopt;return p;}
    default:{const auto p=performance();if(p<0)return std::nullopt;return total>0?busy/total*p:0.0;}
    }
}
// 不分大小寫的萬用字元比對（* 為任意長度）。
bool glob(std::u16string_view pattern,std::u16string_view text){
    const auto p=fold(pattern),t=fold(text);std::size_t pi=0,ti=0,star=std::u16string::npos,mark=0;
    while(ti<t.size()){
        if(pi<p.size() && p[pi]==t[ti]){++pi;++ti;}
        else if(pi<p.size() && p[pi]==u'*'){star=pi++;mark=ti;}
        else if(star!=std::u16string::npos){pi=star+1;ti=++mark;}
        else return false;
    }
    while(pi<p.size() && p[pi]==u'*')++pi;return pi==p.size();
}
// PdhExpandWildCardPath：物件、實例與計數器欄位的萬用字元展開成完整路徑；PDH_NOEXPANDCOUNTERS（1）／PDH_NOEXPANDINSTANCES（2）保留 *。
std::uint32_t expand(std::u16string_view text,std::uint32_t flags,unsigned count,std::vector<std::u16string>& out){
    std::u16string prefix;
    if(text.starts_with(u"\\\\")){
        const auto end=text.find(u'\\',2);if(end==text.npos)return bad_name;const auto machine=fold(text.substr(2,end-2));
        if(machine!=u"." && machine!=u"localhost" && machine!=u"x64arm")return no_machine;prefix=std::u16string(text.substr(0,end));text.remove_prefix(end);
    }
    if(!text.starts_with(u"\\"))return bad_name;text.remove_prefix(1);
    const auto separator=text.rfind(u'\\');if(separator==text.npos || separator+1==text.size())return bad_name;
    auto object=text.substr(0,separator);const auto counter=text.substr(separator+1);std::optional<std::u16string_view> instance;
    if(const auto open=object.find(u'(');open!=object.npos){if(!object.ends_with(u')'))return bad_name;instance=object.substr(open+1,object.size()-open-2);object=object.substr(0,open);if(instance->empty())return bad_name;}
    bool object_found=false,instance_found=false;
    for(std::size_t o=0;o<std::size(object_names);++o){
        if(!glob(object,object_names[o]))continue;object_found=true;const auto kind=static_cast<Object>(o);const bool instanced=kind!=Object::Memory;
        if(instanced!=instance.has_value())continue;
        std::vector<std::u16string> names;
        if(!instanced)names.emplace_back();
        else if((flags&2U) && *instance==u"*")names.emplace_back(u"*");
        else for(const auto& name:instances(kind,count))if(glob(*instance,name))names.push_back(name);
        if(names.empty())continue;instance_found=true;
        std::vector<std::u16string_view> counters;
        if((flags&1U) && counter==u"*")counters.emplace_back(u"*");else for(const auto& item:display_names)if(item.object==kind && glob(counter,item.name))counters.push_back(item.name);
        for(const auto& name:names)for(const auto item:counters)out.push_back(prefix+u"\\"+std::u16string(object_names[o])+(instanced?u"("+name+u")":std::u16string{})+u"\\"+std::u16string(item));
    }
    if(!out.empty())return 0;
    return !object_found?no_object:instance.has_value() && !instance_found?no_instance:no_counter;
}
// PDH_COUNTER_INFO 的 szExplainText（本專案撰寫的英文說明）。
std::u16string_view explain(Counter counter){
    switch(counter){
    case Counter::ProcessorTime:return u"Percentage of elapsed time the processor spent executing non-idle threads.";
    case Counter::IdleTime:return u"Percentage of elapsed time the processor was idle.";
    case Counter::UserTime:return u"Percentage of elapsed time the processor spent in user mode.";
    case Counter::PrivilegedTime:return u"Percentage of elapsed time the processor spent in privileged mode, excluding idle time.";
    case Counter::Frequency:return u"Current processor frequency in megahertz.";
    case Counter::Performance:return u"Processor performance relative to the nominal frequency, in percent.";
    case Counter::Utility:return u"Processor utilization scaled by performance relative to the nominal frequency, in percent.";
    case Counter::MaximumFrequency:return u"Current processor frequency as a percentage of the maximum frequency.";
    case Counter::AvailableBytes:return u"Physical memory immediately available to processes, in bytes.";
    case Counter::AvailableKBytes:return u"Physical memory immediately available to processes, in kilobytes.";
    case Counter::AvailableMBytes:return u"Physical memory immediately available to processes, in megabytes.";
    case Counter::CommittedBytes:return u"Committed virtual memory, in bytes.";
    case Counter::CommitLimit:return u"Virtual memory that can be committed without extending the paging file, in bytes.";
    case Counter::CommittedInUse:return u"Committed bytes as a percentage of the commit limit.";
    }
    return {};
}
}
struct PdhState {std::map<std::uint64_t,pdh::Query> queries;std::map<std::uint64_t,pdh::CounterState> counters;std::uint32_t data_source{1};};
std::uint32_t WindowsServices::collect_pdh_query(std::uint64_t handle,std::uint64_t* timestamp){
    const auto query=pdh_->queries.find(handle);if(query==pdh_->queries.end())return pdh::invalid_handle;
    if(query->second.counters.empty())return pdh::no_data;
    const unsigned count=visible_processors(runtime_.processor_count,x86_).count();
    auto snapshot=std::make_shared<pdh::Snapshot>();snapshot->timestamp=runtime_.system_time_state().filetime;
    if(runtime_.host_clock){
        const auto host=native_processor_cpu_times();snapshot->cpus.assign(count,{});
        // 與同步採樣相同：宿主核心依序分配到客體 vCPU。
        if(host.size()>=count)for(std::size_t i=0;i<host.size();++i){auto& target=snapshot->cpus[i*count/host.size()];target.idle+=host[i].idle;target.kernel+=host[i].kernel;target.user+=host[i].user;}
        else if(!host.empty())for(unsigned i=0;i<count;++i)snapshot->cpus[i]=host[i%host.size()];
    }else {
        std::uint64_t user=0;for(const auto& [id,thread]:threads_.items){(void)id;user+=thread.cycles;}
        const auto elapsed=runtime_.clock_ticks*count;user=std::min(user,elapsed);
        for(unsigned i=0;i<count;++i){const auto share=user/count,idle=(elapsed-user)/count;snapshot->cpus.push_back({idle,idle,share,0});}
    }
    for(const auto& cpu:snapshot->cpus){snapshot->total.idle+=cpu.idle;snapshot->total.kernel+=cpu.kernel;snapshot->total.user+=cpu.user;}
    if(runtime_.network.external_io){
        if(const auto power=native_processor_power_information(count);power && power->size()==count)snapshot->power=*power;
        snapshot->nominal_mhz=native_processor_information().nominal_mhz;snapshot->memory=native_system_performance();
    }else snapshot->memory.error=50;
    bool available=false;
    for(const auto counter_handle:query->second.counters){
        auto& counter=pdh_->counters.at(counter_handle);counter.previous=std::move(counter.current);counter.current=snapshot;
        const auto names=pdh::instances(counter.path.object,count);
        available=available || counter.path.wildcard || counter.path.object==pdh::Object::Memory ||
            std::any_of(names.begin(),names.end(),[&](const auto& name){return pdh::fold(name)==pdh::fold(counter.path.instance);});
    }
    if(!available)return pdh::no_data;
    if(timestamp)*timestamp=snapshot->timestamp;return 0;
}
std::optional<std::uint32_t> WindowsServices::advance_pdh(GuestState& state,GuestMemory& memory,std::uint64_t handle){
    auto& wait=registered_waits_.at(wait_workers_.at(threads_.current));
    const auto query=pdh_->queries.find(handle);
    if(query==pdh_->queries.end())wait.closing=true;
    else {
        // 此工作在共用服務排程邊界內完成，採樣與通知之間沒有客體回呼；
        // CloseQuery／重新啟動可直接撤銷尚未執行的工作，不留下舊通知。
        try{(void)collect_pdh_query(handle);}catch(const std::bad_alloc&){wait.closing=true;}
        const auto event=runtime_.wait_objects.find(wait.parameter);
        if(!wait.closing && event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event && (event->second.access&2U))
            runtime_.wait_state(event->second).set_signal(true);
        else wait.closing=true;
        if(wait.closing)query->second.registration=0;
    }
    return resume_registered_wait(state,memory);
}
std::span<const WindowsServiceDescriptor> pdh_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"pdh.dll","PdhOpenQueryA",3},{"pdh.dll","PdhOpenQueryW",3},{"pdh.dll","PdhOpenQuery",3},
        {"pdh.dll","PdhAddCounterA",4},{"pdh.dll","PdhAddCounterW",4},{"pdh.dll","PdhAddEnglishCounterA",4},{"pdh.dll","PdhAddEnglishCounterW",4},
        {"pdh.dll","PdhRemoveCounter",1},{"pdh.dll","PdhCollectQueryData",1},{"pdh.dll","PdhCloseQuery",1},
        {"pdh.dll","PdhCollectQueryDataEx",3,0,0,0x2},{"pdh.dll","PdhCollectQueryDataWithTime",2},
        {"pdh.dll","PdhGetFormattedCounterValue",4},{"pdh.dll","PdhGetFormattedCounterArrayA",5},{"pdh.dll","PdhGetFormattedCounterArrayW",5},
        {"pdh.dll","PdhValidatePathA",1},{"pdh.dll","PdhValidatePathW",1},
        {"pdh.dll","PdhEnumObjectsA",6},{"pdh.dll","PdhEnumObjectsW",6},{"pdh.dll","PdhEnumObjectItemsA",9},{"pdh.dll","PdhEnumObjectItemsW",9},
        {"pdh.dll","PdhConnectMachineA",1},{"pdh.dll","PdhConnectMachineW",1},{"pdh.dll","PdhEnumMachinesA",3},{"pdh.dll","PdhEnumMachinesW",3},
        {"pdh.dll","PdhLookupPerfNameByIndexA",4},{"pdh.dll","PdhLookupPerfNameByIndexW",4},{"pdh.dll","PdhLookupPerfIndexByNameA",3},{"pdh.dll","PdhLookupPerfIndexByNameW",3},
        {"pdh.dll","PdhGetRawCounterValue",3},
        {"pdh.dll","PdhParseCounterPathA",4,0,0,0x8},{"pdh.dll","PdhParseCounterPathW",4,0,0,0x8},
        {"pdh.dll","PdhParseInstanceNameA",6},{"pdh.dll","PdhParseInstanceNameW",6},
        {"pdh.dll","PdhMakeCounterPathA",4},{"pdh.dll","PdhMakeCounterPathW",4},{"pdh.dll","PdhExpandWildCardPathA",5},{"pdh.dll","PdhExpandWildCardPathW",5},
        {"pdh.dll","PdhExpandCounterPathA",3},{"pdh.dll","PdhExpandCounterPathW",3},{"pdh.dll","PdhValidatePathExA",2},{"pdh.dll","PdhValidatePathExW",2},
        {"pdh.dll","PdhGetCounterInfoA",4,0,0,0x2},{"pdh.dll","PdhGetCounterInfoW",4,0,0,0x2},{"pdh.dll","PdhSetCounterScaleFactor",2},{"pdh.dll","PdhGetCounterTimeBase",2},
        {"pdh.dll","PdhGetRawCounterArrayA",4},{"pdh.dll","PdhGetRawCounterArrayW",4},{"pdh.dll","PdhCalculateCounterFromRawValue",5},
        {"pdh.dll","PdhGetDllVersion",1},{"pdh.dll","PdhSetDefaultRealTimeDataSource",1},{"pdh.dll","PdhVbAddCounter",3},{"pdh.dll","PdhVbGetDoubleCounterValue",2},
        {"pdh.dll","PdhOpenQueryH",3},{"pdh.dll","PdhIsRealTimeQuery",1},{"pdh.dll","PdhSetQueryTimeRange",2},{"pdh.dll","PdhGetDataSourceTimeRangeA",4},{"pdh.dll","PdhGetDataSourceTimeRangeW",4},{"pdh.dll","PdhGetDataSourceTimeRangeH",4},{"pdh.dll","PdhAdd009CounterA",4},{"pdh.dll","PdhAdd009CounterW",4},{"pdh.dll","PdhEnumMachinesHA",3},{"pdh.dll","PdhEnumMachinesHW",3},{"pdh.dll","PdhEnumObjectsHA",6},{"pdh.dll","PdhEnumObjectsHW",6},{"pdh.dll","PdhEnumObjectItemsHA",9},{"pdh.dll","PdhEnumObjectItemsHW",9},{"pdh.dll","PdhExpandWildCardPathHA",5},{"pdh.dll","PdhExpandWildCardPathHW",5},{"pdh.dll","PdhGetDefaultPerfObjectA",4},{"pdh.dll","PdhGetDefaultPerfObjectW",4},{"pdh.dll","PdhGetDefaultPerfObjectHA",4},{"pdh.dll","PdhGetDefaultPerfObjectHW",4},{"pdh.dll","PdhGetDefaultPerfCounterA",5},{"pdh.dll","PdhGetDefaultPerfCounterW",5},{"pdh.dll","PdhGetDefaultPerfCounterHA",5},{"pdh.dll","PdhGetDefaultPerfCounterHW",5},{"pdh.dll","PdhTranslate009CounterA",3},{"pdh.dll","PdhTranslate009CounterW",3},{"pdh.dll","PdhTranslateLocaleCounterA",3},{"pdh.dll","PdhTranslateLocaleCounterW",3},{"pdh.dll","PdhVbIsGoodStatus",1},{"pdh.dll","PdhVbOpenQuery",1},{"pdh.dll","PdhBrowseCountersA",1},{"pdh.dll","PdhBrowseCountersW",1},{"pdh.dll","PdhBrowseCountersHA",1},{"pdh.dll","PdhBrowseCountersHW",1},{"pdh.dll","PdhSelectDataSourceA",4},{"pdh.dll","PdhSelectDataSourceW",4},{"pdh.dll","PdhOpenLogA",7},{"pdh.dll","PdhOpenLogW",7},{"pdh.dll","PdhUpdateLogA",2},{"pdh.dll","PdhUpdateLogW",2},{"pdh.dll","PdhUpdateLogFileCatalog",1},{"pdh.dll","PdhCloseLog",2},{"pdh.dll","PdhGetLogFileSize",2},{"pdh.dll","PdhGetLogSetGUID",3},{"pdh.dll","PdhSetLogSetRunID",2},{"pdh.dll","PdhEnumLogSetNamesA",3},{"pdh.dll","PdhEnumLogSetNamesW",3},{"pdh.dll","PdhListLogFileHeaderA",3},{"pdh.dll","PdhListLogFileHeaderW",3},{"pdh.dll","PdhReadRawLogRecord",4,0x2},{"pdh.dll","PdhVerifySQLDBA",1},{"pdh.dll","PdhVerifySQLDBW",1},
        {"pdh.dll","PdhCreateSQLTablesA",1},{"pdh.dll","PdhCreateSQLTablesW",1},{"pdh.dll","PdhFormatFromRawValue",6},{"pdh.dll","PdhComputeCounterStatistics",6}
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_pdh(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    const auto finish=[&](std::uint32_t status){arg.return_to(state,status);return std::optional<std::uint32_t>{};};
    if(!pdh_)pdh_=std::make_shared<PdhState>();auto& pdh_state=*pdh_;const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    const unsigned count=visible_processors(runtime_.processor_count,x86_).count();
    const bool wide=symbol.ends_with('W');
    const auto text=[&](unsigned i){return wide?read_utf16(memory,GuestAddress{arg(i)},1024):ansi_to_utf16_lossy(read_ansi(memory,arg(i),2048));};
    const auto text_at=[&](std::uint64_t pointer){return wide?read_utf16(memory,GuestAddress{pointer},1024):ansi_to_utf16_lossy(read_ansi(memory,pointer,2048));};
    try{
        if (symbol.starts_with("PdhParse")) {
            const PdhPathMemory io{
                &memory, unit, wide ? 2u : 1u,
                [](void *m, uintptr_t at, unsigned bytes) -> uintptr_t {
                    return static_cast<GuestMemory *>(m)->load(GuestAddress{at}, static_cast<uint8_t>(bytes * 8));
                },
                [](void *m, uintptr_t at, unsigned bytes, uintptr_t value) {
                    static_cast<GuestMemory *>(m)->store(GuestAddress{at}, static_cast<uint8_t>(bytes * 8), value);
                },
                [](void *m, uintptr_t to, uintptr_t from, size_t bytes) {
                    static_cast<GuestMemory *>(m)->move(GuestAddress{to}, GuestAddress{from}, bytes);
                },
                [](unsigned ch) -> int { return ansi_lead_byte(static_cast<uint8_t>(ch)); }
            };
            if (symbol.starts_with("PdhParseCounterPath"))
                return finish(pdh_parse_counter_path(io, arg(0), arg(1), arg(2), static_cast<uint32_t>(arg(3))));
            return finish(pdh_parse_instance_name(io, arg(0), arg(1), arg(2), arg(3), arg(4), arg(5)));
        }
        if(symbol.starts_with("PdhOpenQuery")){
            if(!arg(2))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(2)},unit,Access::Write);
            if(arg(0))return finish(pdh::not_implemented); // 記錄檔資料來源尚未提供，只支援即時資料。
            if(pdh_state.queries.size()>=4096)return finish(pdh::memory_failure);
            const auto handle=runtime_.allocate_wait_handle();pdh_state.queries.emplace(handle,pdh::Query{arg(1),{}});
            memory.store(GuestAddress{arg(2)},bits,handle);return finish(0);
        }
        if(symbol.starts_with("PdhValidatePathEx")){
            // (hDataSource, path)：只有即時資料（NULL）；記錄檔資料來源控制代碼不存在。
            if(arg(0))return finish(pdh::invalid_handle);if(!arg(1))return finish(pdh::invalid_argument);pdh::Path path;return finish(pdh::parse(text(1),path));
        }
        if(symbol=="PdhGetDllVersion"){if(!arg(0))return finish(pdh::invalid_argument);memory.store(GuestAddress{arg(0)},32,0x503);return finish(0);}
        if(symbol=="PdhSetDefaultRealTimeDataSource"){
            // DATA_SOURCE_REGISTRY（1）或 DATA_SOURCE_WBEM（4）；兩者都由同一取樣來源提供數值。
            const auto source=static_cast<std::uint32_t>(arg(0));if(source!=1 && source!=4)return finish(pdh::invalid_argument);pdh_state.data_source=source;return finish(0);
        }
        if(symbol=="PdhVbAddCounter"){
            // (query, ANSI 路徑, counter*)：PdhAddCounterA 且 dwUserData 為 0。
            const auto query=pdh_state.queries.find(arg(0));if(query==pdh_state.queries.end())return finish(pdh::invalid_handle);
            if(!arg(1) || !arg(2))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(2)},unit,Access::Write);
            pdh::Path path;if(const auto error=pdh::parse(text(1),path))return finish(error);if(pdh_state.counters.size()>=65536)return finish(pdh::memory_failure);
            const auto handle=runtime_.allocate_wait_handle();pdh_state.counters.emplace(handle,pdh::CounterState{arg(0),0,std::move(path),{},{},0});
            query->second.counters.push_back(handle);memory.store(GuestAddress{arg(2)},bits,handle);return finish(0);
        }
        if(symbol.starts_with("PdhValidatePath")){
            if(!arg(0))return finish(pdh::invalid_argument);pdh::Path path;return finish(pdh::parse(text(0),path));
        }
        if(symbol.starts_with("PdhAdd")){
            const auto query=pdh_state.queries.find(arg(0));if(query==pdh_state.queries.end())return finish(pdh::invalid_handle);
            if(!arg(1) || !arg(3))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(3)},unit,Access::Write);
            pdh::Path path;if(const auto error=pdh::parse(text(1),path))return finish(error);
            if(pdh_state.counters.size()>=65536)return finish(pdh::memory_failure);
            const auto handle=runtime_.allocate_wait_handle();pdh_state.counters.emplace(handle,pdh::CounterState{arg(0),arg(2),std::move(path),{},{},0});
            query->second.counters.push_back(handle);memory.store(GuestAddress{arg(3)},bits,handle);return finish(0);
        }
        if(symbol=="PdhRemoveCounter"){
            const auto counter=pdh_state.counters.find(arg(0));if(counter==pdh_state.counters.end())return finish(pdh::invalid_handle);
            auto& owners=pdh_state.queries.at(counter->second.query).counters;std::erase(owners,arg(0));pdh_state.counters.erase(counter);return finish(0);
        }
        if(symbol=="PdhCloseQuery"){
            const auto query=pdh_state.queries.find(arg(0));if(query==pdh_state.queries.end())return finish(pdh::invalid_handle);
            if(query->second.registration)release_registered_wait(query->second.registration);
            for(const auto handle:query->second.counters)pdh_state.counters.erase(handle);pdh_state.queries.erase(query);return finish(0);
        }
        if(symbol=="PdhCollectQueryDataEx"){
            const auto query=pdh_state.queries.find(arg(0));if(query==pdh_state.queries.end())return finish(pdh::invalid_handle);
            if(query->second.counters.empty())return finish(pdh::no_data);
            if(query->second.registration){release_registered_wait(query->second.registration);query->second.registration=0;}
            if(registered_waits_.size()>=64)return finish(pdh::memory_failure);
            const auto saved_error=last_error_;
            const auto worker=acquire_wait_worker(state,memory,std::max(UINT64_C(65536),runtime_.image.stack_size));
            last_error_=saved_error;if(!worker)return finish(pdh::memory_failure);
            RegisteredWait wait;wait.pdh_query=arg(0);wait.parameter=arg(2);wait.worker=worker;
            wait.interval_ticks=std::uint64_t{static_cast<std::uint32_t>(arg(1))}*10000000;
            wait.deadline=runtime_.clock_ticks+std::min(wait.interval_ticks,UINT64_MAX-runtime_.clock_ticks);
            const auto registration=next_registered_wait_++;registered_waits_.emplace(registration,wait);wait_workers_[worker]=registration;
            query->second.registration=registration;
            auto& thread=threads_.items.at(worker);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::RegisteredWait;thread.wait.deadline=wait.deadline;
            return finish(0);
        }
        if(symbol=="PdhCollectQueryData" || symbol=="PdhCollectQueryDataWithTime"){
            const bool with_time=symbol=="PdhCollectQueryDataWithTime";
            if(with_time){if(!arg(1))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(1)},8,Access::Write);}
            std::uint64_t timestamp=0;const auto status=collect_pdh_query(arg(0),&timestamp);
            if(!status && with_time)memory.store(GuestAddress{arg(1)},64,timestamp);
            return finish(status);
        }
        // 多字串輸出：A 版以 ANSI（UTF-8 子集）編碼，W 版 UTF-16；長度單位為字元。
        const auto multi=[&](const std::vector<std::u16string>& items){std::u16string list;for(const auto& item:items){list+=item;list.push_back(0);}list.push_back(0);return list;};
        const auto store_list=[&](std::uint64_t buffer,std::uint64_t length_at,const std::u16string& list)->bool{
            const auto encoded=utf16_to_utf8(list);const auto length=wide?list.size():encoded.size();const auto capacity=memory.load(GuestAddress{length_at},32);
            memory.store(GuestAddress{length_at},32,length);if(!buffer || capacity<length)return false;
            if(wide)memory.write(GuestAddress{buffer},utf16_bytes(list));else memory.write(GuestAddress{buffer},std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()));return true;
        };
        const auto local_machine=[&](std::uint64_t pointer){if(!pointer)return true;auto name=pdh::fold(text_at(pointer));if(name.starts_with(u"\\\\"))name.erase(0,2);return name.empty() || name==u"." || name==u"localhost" || name==u"x64arm";};
        if(symbol.starts_with("PdhConnectMachine"))return finish(local_machine(arg(0))?0:pdh::no_machine);
        if(symbol.starts_with("PdhEnumMachines")){if(arg(0))return finish(pdh::not_implemented);if(!arg(2))return finish(pdh::invalid_argument);return finish(store_list(arg(1),arg(2),multi({u"\\\\X64ARM"}))?0:pdh::more_data);}
        if(symbol.starts_with("PdhEnumObjects") && !symbol.starts_with("PdhEnumObjectItems")){
            if(arg(0))return finish(pdh::not_implemented);if(!local_machine(arg(1)))return finish(pdh::no_machine);if(!arg(3))return finish(pdh::invalid_argument);
            std::vector<std::u16string> names(std::begin(pdh::object_names),std::end(pdh::object_names));return finish(store_list(arg(2),arg(3),multi(names))?0:pdh::more_data);
        }
        if(symbol.starts_with("PdhEnumObjectItems")){
            if(arg(0))return finish(pdh::not_implemented);if(!local_machine(arg(1)))return finish(pdh::no_machine);if(!arg(2) || !arg(4) || !arg(6))return finish(pdh::invalid_argument);
            const auto object=pdh::fold(text_at(arg(2)));std::size_t found=std::size(pdh::object_names);
            for(std::size_t i=0;i<std::size(pdh::object_names);++i)if(pdh::fold(pdh::object_names[i])==object)found=i;
            if(found==std::size(pdh::object_names))return finish(pdh::no_object);const auto kind_object=static_cast<pdh::Object>(found);
            std::vector<std::u16string> counters;for(const auto& item:pdh::display_names)if(item.object==kind_object)counters.emplace_back(item.name);
            std::vector<std::u16string> objects;if(kind_object!=pdh::Object::Memory)objects=pdh::instances(kind_object,count);
            const bool a=store_list(arg(3),arg(4),multi(counters));const bool b=kind_object==pdh::Object::Memory?(memory.store(GuestAddress{arg(6)},32,0),true):store_list(arg(5),arg(6),multi(objects));
            return finish(a && b?0:pdh::more_data);
        }
        if(symbol.starts_with("PdhLookupPerfNameByIndex")){
            if(!local_machine(arg(0)))return finish(pdh::no_machine);if(!arg(3))return finish(pdh::invalid_argument);
            const auto index=static_cast<std::uint32_t>(arg(1));const auto found=std::find_if(std::begin(pdh::standard_indexes),std::end(pdh::standard_indexes),[&](const auto& item){return item.first==index;});
            if(found==std::end(pdh::standard_indexes))return finish(pdh::invalid_argument);
            std::u16string name(found->second);const auto encoded=utf16_to_utf8(name);const auto length=(wide?name.size():encoded.size())+1;const auto capacity=memory.load(GuestAddress{arg(3)},32);
            memory.store(GuestAddress{arg(3)},32,length);if(!arg(2) || capacity<length)return finish(pdh::more_data);
            if(wide)memory.write(GuestAddress{arg(2)},utf16_bytes(name));else{memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()));memory.store(GuestAddress{arg(2)+encoded.size()},8,0);}
            return finish(0);
        }
        if(symbol.starts_with("PdhLookupPerfIndexByName")){
            if(!local_machine(arg(0)))return finish(pdh::no_machine);if(!arg(1) || !arg(2))return finish(pdh::invalid_argument);const auto name=pdh::fold(text_at(arg(1)));
            const auto found=std::find_if(std::begin(pdh::standard_indexes),std::end(pdh::standard_indexes),[&](const auto& item){return pdh::fold(item.second)==name;});
            if(found==std::end(pdh::standard_indexes))return finish(pdh::invalid_argument);memory.store(GuestAddress{arg(2)},32,found->first);return finish(0);
        }
        if(symbol.starts_with("PdhMakeCounterPath")){
            // PDH_COUNTER_PATH_ELEMENTS：Machine、Object、Instance、ParentInstance、InstanceIndex、Counter；組成 \\Machine\Object(Parent/Instance#Index)\Counter。
            // dwFlags 的 WMI 路徑轉換（PDH_PATH_WBEM_RESULT／INPUT）尚未支援。
            if(!arg(0) || !arg(2))return finish(pdh::invalid_argument);if(static_cast<std::uint32_t>(arg(3)))return finish(pdh::invalid_argument);
            const auto field=[&](unsigned slot){const auto pointer=memory.load(GuestAddress{arg(0)+slot*unit},bits);return pointer?text_at(pointer):std::u16string{};};
            const auto machine=field(0),object=field(1),instance=field(2),parent=field(3),counter_name=field(5);const auto index=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4*unit},32));
            if(object.empty() || counter_name.empty())return finish(pdh::invalid_argument);
            std::u16string path;if(!machine.empty())path=(machine.starts_with(u"\\\\")?u"":u"\\\\")+machine;path+=u"\\"+object;
            if(!instance.empty()){path+=u"(";if(!parent.empty())path+=parent+u"/";path+=instance;if(index && index!=UINT32_MAX)path+=u"#"+utf8_to_utf16(std::to_string(index));path+=u")";}
            path+=u"\\"+counter_name;
            const auto encoded=utf16_to_ansi(path);const auto length=(wide?path.size():encoded.size())+1;const auto capacity=memory.load(GuestAddress{arg(2)},32);
            memory.store(GuestAddress{arg(2)},32,length);if(!arg(1) || capacity<length)return finish(pdh::more_data);
            if(wide)memory.write(GuestAddress{arg(1)},utf16_bytes(path));else{memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()));memory.store(GuestAddress{arg(1)+encoded.size()},8,0);}
            return finish(0);
        }
        if(symbol.starts_with("PdhExpandWildCardPath") || symbol.starts_with("PdhExpandCounterPath")){
            // ExpandCounterPath(path, list, length)＝ExpandWildCardPath(NULL, path, list, length, 0)；只支援即時資料來源。
            const bool extended=symbol.starts_with("PdhExpandWildCardPath");const unsigned shift=extended?1U:0U;
            if(extended && arg(0))return finish(pdh::not_implemented);if(!arg(shift) || !arg(2+shift))return finish(pdh::invalid_argument);
            std::vector<std::u16string> paths;if(const auto status=pdh::expand(text_at(arg(shift)),extended?static_cast<std::uint32_t>(arg(4)):0U,count,paths))return finish(status);
            return finish(store_list(arg(1+shift),arg(2+shift),multi(paths))?0:pdh::more_data);
        }
        // 單一字串輸出：長度含結尾 NUL，單位為字元。
        const auto store_text=[&](std::uint64_t buffer,std::uint64_t length_at,const std::u16string& value)->std::uint32_t{
            if(!length_at)return pdh::invalid_argument;
            const auto encoded=utf16_to_ansi(value);const auto length=(wide?value.size():encoded.size())+1;const auto capacity=memory.load(GuestAddress{length_at},32);
            memory.store(GuestAddress{length_at},32,length);if(!buffer || capacity<length)return pdh::more_data;
            if(wide)memory.write(GuestAddress{buffer},utf16_bytes(value));
            else{memory.write(GuestAddress{buffer},std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()));memory.store(GuestAddress{buffer+encoded.size()},8,0);}
            return 0;
        };
        constexpr std::uint32_t real_time_source=0xC0000BCFU,dialog_cancelled=0x800007D9U; // PDH_DATA_SOURCE_IS_REAL_TIME、PDH_DIALOG_CANCELLED
        if(symbol=="PdhIsRealTimeQuery")return finish(pdh_state.queries.contains(arg(0))?1U:0U); // 只有即時查詢
        if(symbol=="PdhSetQueryTimeRange")return finish(!pdh_state.queries.contains(arg(0))?pdh::invalid_handle:arg(1)?real_time_source:pdh::invalid_argument);
        if(symbol.starts_with("PdhGetDataSourceTimeRange")){ // (資料來源, DWORD* 筆數, PDH_TIME_INFO*, DWORD* 位元組)：即時資料沒有時間範圍
            if(arg(0))return finish(pdh::not_implemented);return finish(arg(1) && arg(2) && arg(3)?real_time_source:pdh::invalid_argument);
        }
        if(symbol.starts_with("PdhGetDefaultPerfObject")){ // (資料來源, 電腦, 緩衝區, DWORD* 長度)
            if(arg(0))return finish(pdh::not_implemented);if(!local_machine(arg(1)))return finish(pdh::no_machine);
            return finish(store_text(arg(2),arg(3),std::u16string(pdh::object_names[0])));
        }
        if(symbol.starts_with("PdhGetDefaultPerfCounter")){ // (資料來源, 電腦, 物件, 緩衝區, DWORD* 長度)：取該物件計數器表的第一項
            if(arg(0))return finish(pdh::not_implemented);if(!local_machine(arg(1)))return finish(pdh::no_machine);if(!arg(2))return finish(pdh::invalid_argument);
            const auto object=pdh::fold(text_at(arg(2)));
            for(std::size_t i=0;i<std::size(pdh::object_names);++i){
                if(pdh::fold(pdh::object_names[i])!=object)continue;
                for(const auto& item:pdh::display_names)if(item.object==static_cast<pdh::Object>(i))return finish(store_text(arg(3),arg(4),std::u16string(item.name)));
            }
            return finish(pdh::no_object);
        }
        if(symbol.starts_with("PdhTranslate009Counter") || symbol.starts_with("PdhTranslateLocaleCounter")){
            // (路徑, 輸出, DWORD* 長度)：計數器名稱只有英文一種，兩個方向都是原樣複製（先確認路徑可解析）。
            if(!arg(0))return finish(pdh::invalid_argument);const auto source=text_at(arg(0));pdh::Path path;if(const auto error=pdh::parse(source,path))return finish(error);
            return finish(store_text(arg(1),arg(2),source));
        }
        if(symbol=="PdhVbIsGoodStatus")return finish((static_cast<std::uint32_t>(arg(0))>>30)<2U?1U:0U); // 成功或資訊等級
        if(symbol=="PdhVbOpenQuery"){ // (query*)：即時資料來源、使用者資料為 0
            if(!arg(0))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(0)},unit,Access::Write);
            if(pdh_state.queries.size()>=4096)return finish(pdh::memory_failure);
            const auto handle=runtime_.allocate_wait_handle();pdh_state.queries.emplace(handle,pdh::Query{0,{}});memory.store(GuestAddress{arg(0)},bits,handle);return finish(0);
        }
        // 計數器瀏覽與資料來源選擇對話方塊尚未實作：以使用者取消返回。
        if(symbol.starts_with("PdhBrowseCounters"))return finish(arg(0)?dialog_cancelled:pdh::invalid_argument);
        if(symbol.starts_with("PdhSelectDataSource"))return finish(arg(2) && arg(3)?dialog_cancelled:pdh::invalid_argument);
        // 記錄檔：尚未提供寫入或讀取（與 PdhOpenQuery 的記錄檔資料來源一致）。沒有任何記錄檔控制代碼存在，針對控制代碼的呼叫都是無效控制代碼。
        if(symbol.starts_with("PdhOpenLog")){ // (檔名, 存取, DWORD* 類型, query, 上限, 標題, log*)
            if(!arg(0) || !arg(2) || !arg(6))return finish(pdh::invalid_argument);memory.store(GuestAddress{arg(6)},bits,0);return finish(pdh::not_implemented);
        }
        if(symbol.starts_with("PdhEnumLogSetNames") || symbol.starts_with("PdhListLogFileHeader"))return finish(arg(0) && arg(2)?pdh::not_implemented:pdh::invalid_argument);
        // PdhReadRawLogRecord(hLog, FILETIME ftRecord（傳值）, PPDH_RAW_LOG_RECORD, LPDWORD)：同樣需要記錄檔控制代碼。
        // PdhVerifySQLDB／PdhCreateSQLTables(szDataSource＝"SQL:DSN!記錄集")：SQL 記錄資料來源與檔案記錄檔一樣尚未提供。
        if(symbol.starts_with("PdhVerifySQLDB") || symbol.starts_with("PdhCreateSQLTables"))return finish(arg(0)?pdh::not_implemented:pdh::invalid_argument);
        if(symbol=="PdhReadRawLogRecord")return finish(pdh::invalid_handle);
        if(symbol.starts_with("PdhUpdateLog") || symbol=="PdhCloseLog" || symbol=="PdhGetLogFileSize" || symbol=="PdhGetLogSetGUID" || symbol=="PdhSetLogSetRunID")return finish(pdh::invalid_handle);
        if(symbol=="PdhFormatFromRawValue"){
            // (計數器類型, 格式, LONGLONG* 時基, 較新原始值, 較舊原始值, 輸出)：不需計數器控制代碼。
            // 支援引擎提供的類型：計時（含反向）、原始值、原始分數；其他類型回 PDH_NOT_IMPLEMENTED。
            const auto type=static_cast<std::uint32_t>(arg(0)),format=static_cast<std::uint32_t>(arg(1));const auto kind_bits=format&0x700U;
            if(!arg(3) || !arg(5) || (kind_bits!=0x100U && kind_bits!=0x200U && kind_bits!=0x400U))return finish(pdh::invalid_argument);
            memory.check(GuestAddress{arg(5)},16,Access::Write);
            const auto first_of=[&](std::uint64_t at){return static_cast<std::int64_t>(memory.load(GuestAddress{at+16},64));};
            const auto second_of=[&](std::uint64_t at){return static_cast<std::int64_t>(memory.load(GuestAddress{at+24},64));};
            if(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32))>1U)return finish(pdh::invalid_data);
            double result=0;bool percent=false;
            if(type==pdh::raw || type==pdh::large_raw)result=static_cast<double>(first_of(arg(3)));
            else if(type==pdh::fraction){const auto base=second_of(arg(3));result=base?100.0*static_cast<double>(first_of(arg(3)))/static_cast<double>(base):0.0;percent=true;}
            else if(type==pdh::timer || type==pdh::timer_inverse){
                if(!arg(4))return finish(pdh::invalid_argument);if(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32))>1U)return finish(pdh::invalid_data);
                const auto total=static_cast<double>(second_of(arg(3))-second_of(arg(4))),part=static_cast<double>(first_of(arg(3))-first_of(arg(4)));
                const auto share=total>0?100.0*part/total:0.0;result=type==pdh::timer_inverse?100.0-share:share;percent=true;
            }else return finish(pdh::not_implemented);
            if(percent && !(format&0x8000U))result=std::clamp(result,0.0,100.0);
            if(format&0x2000U)result*=1000;
            std::uint64_t encoded=0;
            if(kind_bits==0x200U)encoded=std::bit_cast<std::uint64_t>(result);
            else if(kind_bits==0x400U)encoded=static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(std::clamp(result,-9.2e18,9.2e18))));
            else encoded=static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(std::clamp(result,-2147483648.0,2147483647.0))));
            memory.fill(GuestAddress{arg(5)},0,16);memory.store(GuestAddress{arg(5)+8},64,encoded);return finish(0);
        }
        const auto counter=pdh_state.counters.find(arg(0));if(counter==pdh_state.counters.end())return finish(pdh::invalid_handle);
        const auto names=pdh::instances(counter->second.path.object,count);
        // 原始值：計時型以 100 ns CPU 時間（FirstValue＝該狀態時間、SecondValue＝總時間），其他以計算後的值為 FirstValue。
        const auto raw_of=[&](std::size_t index,std::int64_t& first,std::int64_t& second)->std::uint32_t{
            const auto& counter_name=*counter->second.path.counter;const auto& current=*counter->second.current;first=second=0;
            if(counter_name.rate){const auto cpu=std::min<std::size_t>(index,count);const auto& times=cpu<count?current.cpus.at(cpu):current.total;
                second=static_cast<std::int64_t>(times.kernel+times.user);
                switch(counter_name.counter){case pdh::Counter::ProcessorTime:case pdh::Counter::IdleTime:first=static_cast<std::int64_t>(times.idle);break;
                    case pdh::Counter::UserTime:first=static_cast<std::int64_t>(times.user);break;case pdh::Counter::PrivilegedTime:first=static_cast<std::int64_t>(times.kernel>times.idle?times.kernel-times.idle:0);break;
                    default:{std::uint32_t status=0;const auto number=pdh::value(counter->second,index,count,status);first=number?static_cast<std::int64_t>(*number):0;second=100;break;}}
                return 0;
            }
            std::uint32_t status=0;const auto number=pdh::value(counter->second,index,count,status);if(!number)return status;first=static_cast<std::int64_t>(*number);return 0;
        };
        const auto write_raw=[&](std::uint64_t at,std::uint32_t status,std::int64_t first,std::int64_t second){
            memory.fill(GuestAddress{at},0,40);memory.store(GuestAddress{at},32,status);if(status)return;const auto now=counter->second.current->timestamp;
            memory.store(GuestAddress{at+4},32,static_cast<std::uint32_t>(now));memory.store(GuestAddress{at+8},32,static_cast<std::uint32_t>(now>>32));
            memory.store(GuestAddress{at+16},64,static_cast<std::uint64_t>(first));memory.store(GuestAddress{at+24},64,static_cast<std::uint64_t>(second));memory.store(GuestAddress{at+32},32,1);};
        std::vector<std::size_t> matching;
        for(std::size_t i=0;i<names.size();++i)if(counter->second.path.object==pdh::Object::Memory || counter->second.path.wildcard || pdh::fold(names[i])==pdh::fold(counter->second.path.instance))matching.push_back(i);
        // PDH_FMT_COUNTERVALUE（CStatus＋8 bytes union）：百分比計數器預設上限 100、縮放因數（PDH_FMT_NOSCALE 不套用）、PDH_FMT_1000。
        const auto format_value=[&](double result,std::uint32_t format,std::array<std::uint8_t,16>& bytes){
            bytes.fill(0);const auto kind_bits=format&0x700U;const auto& counter_name=*counter->second.path.counter;
            if(counter_name.percent && !(format&0x8000U))result=std::clamp(result,0.0,100.0);
            if(!(format&0x1000U) && counter->second.scale)result*=std::pow(10.0,counter->second.scale);
            if(format&0x2000U)result*=1000;
            std::uint64_t raw=0;
            if(kind_bits==0x200U)raw=std::bit_cast<std::uint64_t>(result);
            else if(kind_bits==0x400U)raw=static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(std::clamp(result,-9.2e18,9.2e18))));
            else raw=static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(std::clamp(result,-2147483648.0,2147483647.0))));
            for(unsigned b=0;b<8;++b)bytes[8+b]=static_cast<std::uint8_t>(raw>>(b*8));
        };
        if(symbol=="PdhSetCounterScaleFactor"){const auto factor=static_cast<std::int32_t>(arg(1));if(factor<-7 || factor>7)return finish(pdh::invalid_argument);counter->second.scale=factor;return finish(0);}
        if(symbol=="PdhGetCounterTimeBase"){if(!arg(1))return finish(pdh::invalid_argument);memory.store(GuestAddress{arg(1)},64,10000000);return finish(0);}
        if(symbol.starts_with("PdhGetCounterInfo")){
            // PDH_COUNTER_INFO：固定欄位、路徑元素與說明文字指標，字串依序放在 DataBuffer 之後；長度不足回 PDH_MORE_DATA 與所需位元組數。
            if(!arg(2))return finish(pdh::invalid_argument);
            const auto& counter_name=*counter->second.path.counter;const auto object_index=static_cast<std::size_t>(counter->second.path.object);
            std::u16string counter_display;for(const auto& item:pdh::display_names)if(item.object==counter->second.path.object && item.counter==counter_name.counter)counter_display=item.name;
            const std::u16string machine=u"\\\\X64ARM",object(pdh::object_names[object_index]);const auto& instance=counter->second.path.instance;
            const auto full=machine+u"\\"+object+(counter->second.path.has_instance?u"("+instance+u")":std::u16string{})+u"\\"+counter_display;
            std::vector<std::u16string> strings{full,machine,object,counter_display};if(counter->second.path.has_instance)strings.push_back(instance);const bool explain=(arg(1)&0xffU)!=0;if(explain)strings.emplace_back(pdh::explain(counter_name.counter));
            // 聯合大小取最大成員：x86 為 PDH_DATA_ITEM_PATH_ELEMENTS（含 GUID，28 bytes），x64 為 PDH_COUNTER_PATH_ELEMENTS（48 bytes）。
            const unsigned union_size=x86_?28U:48U,explain_at=24+3*unit+union_size,header=explain_at+unit;std::size_t required=header;
            const auto encode_text=[&](const std::u16string& value){if(wide)return utf16_bytes(value);auto encoded=utf16_to_utf8(value);std::vector<std::uint8_t> out(encoded.begin(),encoded.end());out.push_back(0);return out;};
            std::vector<std::vector<std::uint8_t>> encoded;for(const auto& value:strings){encoded.push_back(encode_text(value));required+=encoded.back().size();}
            required=(required+7)&~std::size_t{7};const auto capacity=memory.load(GuestAddress{arg(2)},32);memory.store(GuestAddress{arg(2)},32,required);
            if(!arg(3) || capacity<required)return finish(pdh::more_data);
            memory.check(GuestAddress{arg(3)},required,Access::Write);memory.fill(GuestAddress{arg(3)},0,required);
            std::vector<std::uint64_t> pointers;auto at=arg(3)+header;for(const auto& bytes:encoded){pointers.push_back(at);memory.write(GuestAddress{at},bytes);at+=bytes.size();}
            const auto base=arg(3);const auto query_user=pdh_state.queries.contains(counter->second.query)?pdh_state.queries.at(counter->second.query).user:0;
            memory.store(GuestAddress{base},32,required);memory.store(GuestAddress{base+4},32,counter_name.type);memory.store(GuestAddress{base+8},32,0x503);memory.store(GuestAddress{base+12},32,0);
            memory.store(GuestAddress{base+16},32,static_cast<std::uint32_t>(counter->second.scale));memory.store(GuestAddress{base+20},32,0);
            memory.store(GuestAddress{base+24},bits,counter->second.user);memory.store(GuestAddress{base+24+unit},bits,query_user);
            const auto path_at=base+24+2*unit;memory.store(GuestAddress{path_at},bits,pointers[0]);
            // CounterPath：Machine、Object、Instance、ParentInstance（無）、InstanceIndex（0）、Counter。
            const auto elements=path_at+unit;memory.store(GuestAddress{elements},bits,pointers[1]);memory.store(GuestAddress{elements+unit},bits,pointers[2]);
            if(counter->second.path.has_instance)memory.store(GuestAddress{elements+2*unit},bits,pointers[4]);
            memory.store(GuestAddress{elements+5*unit},bits,pointers[3]);
            if(explain)memory.store(GuestAddress{base+explain_at},bits,pointers.back());
            return finish(0);
        }
        if(symbol.starts_with("PdhGetRawCounterArray")){
            // PDH_RAW_COUNTER_ITEM（名稱指標＋8 位元組對齊的 PDH_RAW_COUNTER，共 48 bytes）陣列後接實例名稱。
            if(!arg(1) || !arg(2))return finish(pdh::invalid_argument);if(!counter->second.current)return finish(pdh::invalid_data);
            std::vector<std::vector<std::uint8_t>> encoded;std::size_t required=matching.size()*48;
            for(const auto index:matching){auto bytes=wide?utf16_bytes(names[index]):[&]{auto value=utf16_to_utf8(names[index]);std::vector<std::uint8_t> out(value.begin(),value.end());out.push_back(0);return out;}();required+=bytes.size();encoded.push_back(std::move(bytes));}
            required=(required+7)&~std::size_t{7};const auto capacity=memory.load(GuestAddress{arg(1)},32);memory.store(GuestAddress{arg(2)},32,matching.size());
            if(!arg(3) || capacity<required){memory.store(GuestAddress{arg(1)},32,required);return finish(pdh::more_data);}
            memory.check(GuestAddress{arg(3)},required,Access::Write);auto strings=arg(3)+matching.size()*48;
            for(std::size_t i=0;i<matching.size();++i){
                const auto at=arg(3)+i*48;memory.store(GuestAddress{at},bits,strings);if(x86_)memory.store(GuestAddress{at+4},32,0);
                std::int64_t first=0,second=0;const auto status=raw_of(matching[i],first,second);write_raw(at+8,status,first,second);
                memory.write(GuestAddress{strings},encoded[i]);strings+=encoded[i].size();
            }
            memory.store(GuestAddress{arg(1)},32,required);return finish(0);
        }
        if(symbol=="PdhCalculateCounterFromRawValue"){
            // (counter, format, 較新的原始值, 較舊的原始值, 輸出)：計時型以兩筆原始值的差計算，其餘取較新值的 FirstValue。
            const auto format=static_cast<std::uint32_t>(arg(1));const auto kind_bits=format&0x700U;
            if(!arg(2) || !arg(4) || (kind_bits!=0x100U && kind_bits!=0x200U && kind_bits!=0x400U))return finish(pdh::invalid_argument);
            memory.check(GuestAddress{arg(4)},16,Access::Write);
            const auto read_raw=[&](std::uint64_t at,std::int64_t& first,std::int64_t& second){first=static_cast<std::int64_t>(memory.load(GuestAddress{at+16},64));second=static_cast<std::int64_t>(memory.load(GuestAddress{at+24},64));return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
            std::int64_t first=0,second=0,old_first=0,old_second=0;const auto status=read_raw(arg(2),first,second);
            std::array<std::uint8_t,16> bytes{};
            const auto fail=[&](std::uint32_t code){bytes.fill(0);for(unsigned b=0;b<4;++b)bytes[b]=static_cast<std::uint8_t>(code>>(b*8));memory.write(GuestAddress{arg(4)},bytes);return finish(pdh::invalid_data);};
            if(status>1)return fail(status);
            const auto& counter_name=*counter->second.path.counter;double result=static_cast<double>(first);
            const bool timer=counter_name.counter==pdh::Counter::ProcessorTime || counter_name.counter==pdh::Counter::IdleTime || counter_name.counter==pdh::Counter::UserTime || counter_name.counter==pdh::Counter::PrivilegedTime;
            if(timer){
                if(!arg(3))return fail(pdh::invalid_cstatus);if(const auto old_status=read_raw(arg(3),old_first,old_second);old_status>1)return fail(old_status);
                const auto total=static_cast<double>(second-old_second),part=static_cast<double>(first-old_first);
                const auto share=total>0?100.0*part/total:0.0;result=counter_name.counter==pdh::Counter::ProcessorTime?100.0-share:share;
            }
            format_value(result,format,bytes);memory.write(GuestAddress{arg(4)},bytes);return finish(0);
        }
        if(symbol=="PdhComputeCounterStatistics"){
            // (counter, format, 第一筆索引, 筆數, PDH_RAW_COUNTER 環狀陣列, PDH_STATISTICS*)：依時間順序走訪環狀陣列，
            // 計時型以相鄰兩筆的差計算（n 筆得 n-1 個值），其餘每筆取 FirstValue；輸出筆數、最小、最大與平均。
            const auto format=static_cast<std::uint32_t>(arg(1));const auto kind_bits=format&0x700U;const auto first=static_cast<std::uint32_t>(arg(2)),total=static_cast<std::uint32_t>(arg(3));
            if(!arg(4) || !arg(5) || !total || total>1048576U || first>=total || (kind_bits!=0x100U && kind_bits!=0x200U && kind_bits!=0x400U))return finish(pdh::invalid_argument);
            memory.check(GuestAddress{arg(5)},56,Access::Write);
            const auto& counter_name=*counter->second.path.counter;
            const bool timer=counter_name.counter==pdh::Counter::ProcessorTime || counter_name.counter==pdh::Counter::IdleTime || counter_name.counter==pdh::Counter::UserTime || counter_name.counter==pdh::Counter::PrivilegedTime;
            double minimum=0,maximum=0,sum=0;std::uint32_t values=0;bool have_previous=false;std::int64_t previous_first=0,previous_second=0;
            for(std::uint32_t i=0;i<total;++i){
                const auto at=arg(4)+static_cast<std::uint64_t>((first+i)%total)*40U;
                if(static_cast<std::uint32_t>(memory.load(GuestAddress{at},32))>1U){have_previous=false;continue;}
                const auto current_first=static_cast<std::int64_t>(memory.load(GuestAddress{at+16},64)),current_second=static_cast<std::int64_t>(memory.load(GuestAddress{at+24},64));
                double result=static_cast<double>(current_first);bool usable=true;
                if(timer){
                    usable=have_previous;
                    if(usable){
                        const auto span_total=static_cast<double>(current_second-previous_second),part=static_cast<double>(current_first-previous_first);
                        const auto share=span_total>0?100.0*part/span_total:0.0;result=counter_name.counter==pdh::Counter::ProcessorTime?100.0-share:share;
                    }
                    previous_first=current_first;previous_second=current_second;have_previous=true;
                }
                if(!usable)continue;
                if(!values){minimum=maximum=result;}else{minimum=std::min(minimum,result);maximum=std::max(maximum,result);}
                sum+=result;++values;
            }
            memory.fill(GuestAddress{arg(5)},0,56);memory.store(GuestAddress{arg(5)},32,format);memory.store(GuestAddress{arg(5)+4},32,values);
            if(!values){for(unsigned slot=0;slot<3;++slot)memory.store(GuestAddress{arg(5)+8+slot*16U},32,pdh::invalid_cstatus);return finish(0);}
            const double results[3]{minimum,maximum,sum/values};
            for(unsigned slot=0;slot<3;++slot){std::array<std::uint8_t,16> bytes{};format_value(results[slot],format,bytes);memory.write(GuestAddress{arg(5)+8+slot*16U},bytes);}
            return finish(0);
        }
        if(symbol=="PdhVbGetDoubleCounterValue"){
            // 以 PDH_FMT_DOUBLE 取第一個符合的實例；CStatus 寫入 pdwCounterStatus，回傳值為 double（x86 ST0、x64 XMM0）。
            double result=0;std::uint32_t status=pdh::no_instance;
            if(counter->second.current && !matching.empty()){if(const auto number=pdh::value(counter->second,matching.front(),count,status)){std::array<std::uint8_t,16> bytes{};format_value(*number,0x200U,bytes);std::memcpy(&result,bytes.data()+8,8);status=0;}}
            else if(!counter->second.current)status=pdh::invalid_cstatus;
            if(arg(1))memory.store(GuestAddress{arg(1)},32,status);
            const auto raw=std::bit_cast<std::uint64_t>(result);
            if(x86_){const auto top=((state.x87_status>>11)+7U)&7U;const auto out=f64_to_extF80({raw});state.x87[top]={out.signif,out.signExp};state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(top<<11));state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(top*2)))|(x87_tag(state.x87[top])<<(top*2)));}
            else for(unsigned i=0;i<8;++i)state.xmm[0][i]=static_cast<std::uint8_t>(raw>>(i*8));
            return finish(status);
        }
        if(symbol=="PdhGetRawCounterValue"){
            // PDH_RAW_COUNTER：CStatus、TimeStamp(FILETIME)、FirstValue、SecondValue、MultiCount。計時型計數器以 100 ns CPU 時間為值與時基。
            if(!arg(2))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(2)},40,Access::Write);memory.fill(GuestAddress{arg(2)},0,40);
            const auto& counter_name=*counter->second.path.counter;if(arg(1))memory.store(GuestAddress{arg(1)},32,counter_name.type);
            if(!counter->second.current){memory.store(GuestAddress{arg(2)},32,pdh::invalid_cstatus);return finish(pdh::invalid_data);}
            std::size_t index=0;
            if(counter->second.path.object!=pdh::Object::Memory){index=names.size();for(std::size_t i=0;i<names.size();++i)if(pdh::fold(names[i])==pdh::fold(counter->second.path.instance)){index=i;break;}}
            if(index==names.size()){memory.store(GuestAddress{arg(2)},32,pdh::no_instance);return finish(pdh::invalid_data);}
            std::int64_t first=0,second=0;const auto status=raw_of(index,first,second);write_raw(arg(2),status,first,second);return finish(status?pdh::invalid_data:0);
        }
        const auto format=static_cast<std::uint32_t>(arg(1));const auto kind=format&0x700U;
        if(kind!=0x100U && kind!=0x200U && kind!=0x400U)return finish(pdh::invalid_argument);
        const auto& name=*counter->second.path.counter;
        std::vector<std::size_t> selected=matching;
        // 依格式寫入 PDH_FMT_COUNTERVALUE：CStatus、對齊空間與 8 bytes union。
        const auto encode=[&](std::size_t index,std::array<std::uint8_t,16>& bytes){
            bytes.fill(0);std::uint32_t status=pdh::invalid_cstatus;std::optional<double> number;
            if(counter->second.current)number=pdh::value(counter->second,index,count,status);
            if(!number){for(unsigned b=0;b<4;++b)bytes[b]=static_cast<std::uint8_t>(status>>(b*8));return false;}
            auto result=*number;if(name.percent && !(format&0x8000U))result=std::clamp(result,0.0,100.0);
            if(!(format&0x1000U) && counter->second.scale)result*=std::pow(10.0,counter->second.scale);
            if(format&0x2000U)result*=1000;
            std::uint64_t raw=0;
            if(kind==0x200U)raw=std::bit_cast<std::uint64_t>(result);
            else if(kind==0x400U)raw=static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(std::clamp(result,-9.2e18,9.2e18))));
            else raw=static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(std::clamp(result,-2147483648.0,2147483647.0))));
            for(unsigned b=0;b<8;++b)bytes[8+b]=static_cast<std::uint8_t>(raw>>(b*8));return true;
        };
        if(symbol=="PdhGetFormattedCounterValue"){
            if(!arg(3))return finish(pdh::invalid_argument);memory.check(GuestAddress{arg(3)},16,Access::Write);
            if(arg(2)){memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,name.type);}
            std::array<std::uint8_t,16> bytes{};
            if(selected.empty()){bytes.fill(0);for(unsigned b=0;b<4;++b)bytes[b]=static_cast<std::uint8_t>(pdh::no_instance>>(b*8));memory.write(GuestAddress{arg(3)},bytes);return finish(pdh::invalid_data);}
            const auto valid=encode(selected.front(),bytes);memory.write(GuestAddress{arg(3)},bytes);return finish(valid?0:pdh::invalid_data);
        }
        // PdhGetFormattedCounterArray：項目陣列後接實例名稱字串。
        if(!arg(2) || !arg(3))return finish(pdh::invalid_argument);
        memory.check(GuestAddress{arg(2)},4,Access::Write);memory.check(GuestAddress{arg(3)},4,Access::Write);
        if(!counter->second.current)return finish(pdh::invalid_data);
        const std::size_t item=24;std::size_t required=selected.size()*item;
        std::vector<std::vector<std::uint8_t>> encoded;
        for(const auto index:selected){auto bytes=wide?utf16_bytes(names[index]):[&]{auto value=utf16_to_utf8(names[index]);std::vector<std::uint8_t> out(value.begin(),value.end());out.push_back(0);return out;}();
            required+=bytes.size();encoded.push_back(std::move(bytes));}
        required=(required+7)&~std::size_t{7};
        const auto capacity=memory.load(GuestAddress{arg(2)},32);
        memory.store(GuestAddress{arg(3)},32,selected.size());
        if(!arg(4) || capacity<required){memory.store(GuestAddress{arg(2)},32,required);return finish(pdh::more_data);}
        memory.check(GuestAddress{arg(4)},required,Access::Write);
        auto strings=arg(4)+selected.size()*item;bool any=false;
        for(std::size_t i=0;i<selected.size();++i){
            std::array<std::uint8_t,16> bytes{};any=encode(selected[i],bytes) || any;
            const auto at=arg(4)+i*item;memory.store(GuestAddress{at},bits,strings);if(x86_)memory.store(GuestAddress{at+4},32,0);
            memory.write(GuestAddress{at+8},bytes);memory.write(GuestAddress{strings},encoded[i]);strings+=encoded[i].size();
        }
        memory.store(GuestAddress{arg(2)},32,required);
        return finish(any || selected.empty()?0:pdh::invalid_data);
    }catch(const MemoryFault&){return finish(pdh::invalid_argument);}catch(const std::bad_alloc&){return finish(pdh::memory_failure);}
}
}
