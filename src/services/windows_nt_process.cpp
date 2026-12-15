#include "callback_return_sites.hpp"
#include "visible_processors.hpp"
#include "gpu_budget_request.hpp"
#include "kmt_device_removal.hpp"
#include "windows_display_identity.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/unicode.hpp"
#include "windows_thread_segments.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace x64arm {
namespace {
// 診斷：X64ARM_TRACE_PROCESS_INFO=1 依「查詢／設定 × 資訊類別」累計 Nt*InformationProcess／Thread 的服務耗時，每 512 次印一行 [procinfo]。
struct ProcessInfoTimer {
    std::uint32_t key;std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    explicit ProcessInfoTimer(std::uint32_t value):key(value){}
    ProcessInfoTimer(const ProcessInfoTimer&)=delete;ProcessInfoTimer& operator=(const ProcessInfoTimer&)=delete;
    ~ProcessInfoTimer(){
        static std::mutex lock;static std::map<std::uint32_t,std::pair<std::uint64_t,std::uint64_t>> table;static std::uint64_t calls=0;
        const auto ns=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());
        const std::lock_guard guard(lock);auto& entry=table[key];++entry.first;entry.second+=ns;
        if(++calls%512)return;
        std::fprintf(stderr,"[procinfo] calls=%llu",static_cast<unsigned long long>(calls));
        for(const auto& [k,item]:table)std::fprintf(stderr," %s%s%u=%llu/%.1fms",k&0x20000U?"set":"q",k&0x10000U?"P":"T",k&0xffffU,
            static_cast<unsigned long long>(item.first),static_cast<double>(item.second)/1e6);
        std::fprintf(stderr,"\n");
    }
};
template<class Files,class Accepts,class Sockets> bool pending_io(std::uint64_t thread,const Files& files,const Accepts& accepts,const Sockets& sockets){
    const auto pending=[&](const auto& items){return std::any_of(items.begin(),items.end(),[&](const auto& item){return item.thread==thread && !item.done;});};
    return pending(files) || pending(accepts) || pending(sockets);
}
std::uint32_t native_status(std::uint32_t error){
    switch(error){case 0:return 0;case 5:return 0xc0000022U;case 6:return 0xc0000008U;case 8:return 0xc0000017U;case 50:return 0xc00000bbU;case 998:return 0xc0000005U;case 121:return 0x102U;default:return 0xc000000dU;}
}

std::uint64_t segment_descriptor(std::uint32_t base,std::uint32_t limit,std::uint8_t access,bool pages){
    const std::uint64_t flags=pages?0xc0:0x40; // D/B、G 與限值高四位元共用一個 byte。
    return (limit & 0xffffU) | ((std::uint64_t{base} & 0xffffffU)<<16) |
           (std::uint64_t{access}<<40) | ((flags | (limit>>16))<<48) | (std::uint64_t{base>>24}<<56);
}
}
std::span<const WindowsServiceDescriptor> nt_process_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"ntdll.dll","NtQueryInformationProcess",5,0,0,0xa}, {"ntdll.dll","ZwQueryInformationProcess",5,0,0,0xa},
        {"ntdll.dll","NtWow64QueryInformationProcess64",5,0,0,0xa}, {"ntdll.dll","ZwWow64QueryInformationProcess64",5,0,0,0xa},
        {"ntdll.dll","NtSuspendProcess",1}, {"ntdll.dll","ZwSuspendProcess",1},
        {"ntdll.dll","NtResumeProcess",1}, {"ntdll.dll","ZwResumeProcess",1},
        {"ntdll.dll","NtQueryInformationThread",5,0,0,0xa}, {"ntdll.dll","ZwQueryInformationThread",5,0,0,0xa},
        {"ntdll.dll","NtSetInformationThread",4,0,0,0xa}, {"ntdll.dll","ZwSetInformationThread",4,0,0,0xa},
        {"ntdll.dll","RtlWow64GetThreadSelectorEntry",4,0,0,0x4},
        {"kernel32.dll","GetThreadSelectorEntry",3,0,0,0x2}, {"kernel32.dll","Wow64GetThreadSelectorEntry",3,0,0,0x2}
    };return table;
}
std::uint32_t WindowsServices::local_process_information(std::uint32_t operation,std::array<std::uint64_t,5>& values,std::uint32_t& bits,int descriptor){
    bits=x86_?32U:64U;
    if(operation==kmt_device_removal::query_operation){
        if(values[0]!=display_identity::adapter_luid)return 87;
        const std::lock_guard lock(graphics_mutex());
        // 目前各 KMT 配接器 handle 均指向同一塊虛擬顯示配接器。
        values[0]=std::all_of(gui_.kmt_devices.begin(),gui_.kmt_devices.end(),[&](const auto& item){
            return kmt_device_removal::declared(dxcore_,item.first);
        });
        return 0;
    }
    if(operation==gpu_budget_request::offer_info || operation==gpu_budget_request::trim)
        return kmt_process_offers(operation==gpu_budget_request::trim,values);
    if(operation==gpu_budget_request::query || operation==gpu_budget_request::change){
        if(values[0]>1)return 87;
        const bool local=values[0]==0;
        if(operation==gpu_budget_request::change)return set_gpu_memory_reservation(local,values[1])?0U:87U;
        const auto budget=gpu_memory_budget(local);
        values={budget.budget,budget.usage,budget.reservation,budget.available,0};
        return 0;
    }
    if(operation==15){
        // 來源已核對 PROCESS_SET_INFORMATION 與程序出生身分；不同指標寬度不能截斷入口。
        if(values[1]!=bits)return 50;
        runtime_.instrumentation_callback=values[0];return 0;
    }
    if(operation==10 || operation==11){
        // 與 SuspendThread 共用逐執行緒計數；不以程序布林值抹去 CREATE_SUSPENDED 或巢狀暫停。
        // 程序操作逐一處理存活執行緒；已終止或計數達上限者不再增加。
        bool live=false;
        for(auto& [id,thread]:threads_.items){
            (void)id;if(thread.status==ThreadStatus::Exited || thread.terminating)continue;
            live=true;
            // BYPASS_PROCESS_FREEZE 只排除整個程序的暫停／恢復；明確的
            // SuspendThread、CREATE_SUSPENDED 與偵錯事件仍各自保留原語義。
            if(thread.bypass_process_freeze)continue;
            if(operation==10){if(thread.suspended<127)++thread.suspended;}
            else if(thread.suspended)--thread.suspended;
        }
        if(!live)return 87;
        threads_.remaining=0;threads_.yield=true;notify_concurrency_changed();return 0;
    }
    const auto base=runtime_.process_background || runtime_.process_priority_class==0x40?4:
        runtime_.process_priority_class==0x4000?6:runtime_.process_priority_class==0x8000?10:runtime_.process_priority_class==0x80?13:8;
    if(operation==0){
        values={259,peb_base_.value,visible_processors(runtime_.processor_count,x86_).expand(runtime_.process_affinity),static_cast<std::uint64_t>(base),process_parent_id()};return 0;
    }
    if(operation==6 || operation==8){
#if !defined(_WIN32)
        auto path=runtime_.image.path;
        if(operation==6){if(path.size()<3 || path[1]!=u':')return 50;path=windows_device_name(path[0])+path.substr(2);}
        else {const auto slash=path.find_last_of(u"\\/");if(slash!=path.npos)path.erase(0,slash+1);path.resize(std::min<std::size_t>(259,path.size()));}
        const auto bytes=utf16_bytes(path);
        if(bytes.size()>65534)return 8;
        std::size_t done=0;while(done<bytes.size()){const auto count=::pwrite(descriptor,bytes.data()+done,bytes.size()-done,static_cast<off_t>(done));if(count<0 && errno==EINTR)continue;if(count<=0)return 8;done+=static_cast<std::size_t>(count);}
        values[0]=bytes.size();if(operation==8){values[1]=process_parent_id();values[2]=active_thread_count();values[3]=static_cast<std::uint64_t>(base);}return 0;
#else
        (void)descriptor;return 50;
#endif
    }
    if(operation==7){
#if !defined(_WIN32)
        const auto handles=local_process_handles();
        if(handles.size()>65534/4)return 8;
        std::vector<std::uint32_t> items;items.reserve(handles.size());
        for(const auto handle:handles){if(handle>UINT32_MAX)return 50;items.push_back(static_cast<std::uint32_t>(handle));}
        const auto size=items.size()*4;std::size_t done=0;
        while(done<size){const auto count=::pwrite(descriptor,reinterpret_cast<const std::uint8_t*>(items.data())+done,size-done,static_cast<off_t>(done));if(count<0 && errno==EINTR)continue;if(count<=0)return 8;done+=static_cast<std::size_t>(count);}
        values[0]=size;return 0;
#else
        (void)descriptor;return 50;
#endif
    }
    if(operation==12){
#if !defined(_WIN32)
        const auto threads=local_thread_snapshot();if(threads.size()>4096)return 8;
        std::vector<std::uint8_t> bytes;bytes.reserve(threads.size()*12);
        for(const auto& thread:threads)for(const auto value:{thread.id,thread.owner,thread.priority})
            for(unsigned shift=0;shift<32;shift+=8)bytes.push_back(static_cast<std::uint8_t>(value>>shift));
        std::size_t done=0;while(done<bytes.size()){
            const auto count=::pwrite(descriptor,bytes.data()+done,bytes.size()-done,static_cast<off_t>(done));
            if(count<0 && errno==EINTR)continue;if(count<=0)return 8;done+=static_cast<std::size_t>(count);
        }
        values[0]=bytes.size();return 0;
#else
        (void)descriptor;return 50;
#endif
    }
    if(operation==14){
#if !defined(_WIN32)
        std::vector<SystemHandleRecord> handles;if(const auto error=local_system_handles(handles))return error;
        if(handles.size()>1024*1024)return 8;
        std::vector<std::uint8_t> bytes;bytes.reserve(handles.size()*32);
        const auto put=[&](std::uint64_t value,unsigned size){for(unsigned n=0;n<size;++n)bytes.push_back(static_cast<std::uint8_t>(value>>(n*8)));};
        for(const auto& item:handles){put(item.handle,8);put(item.object,8);put(item.pid,4);put(item.access,4);put(item.type,2);put(item.flags,2);put(0,4);}
        std::size_t done=0;while(done<bytes.size()){
            const auto count=::pwrite(descriptor,bytes.data()+done,bytes.size()-done,static_cast<off_t>(done));
            if(count<0 && errno==EINTR)continue;if(count<=0)return 8;done+=static_cast<std::size_t>(count);
        }
        values[0]=bytes.size();return 0;
#else
        (void)descriptor;return 50;
#endif
    }
    if(operation==13){
#if !defined(_WIN32)
        // 有界、與客體指標寬度無關的 IPC 格式；不傳遞宿主指標。
        std::vector<std::uint8_t> bytes;
        const auto put=[&](std::uint64_t value,unsigned size){for(unsigned n=0;n<size;++n)bytes.push_back(static_cast<std::uint8_t>(value>>(n*8)));};
        for(const auto& module:local_kernel_modules()){
            if(module.path.size()>32767 || bytes.size()+24+module.path.size()*2>4*1024*1024)return 8;
            put(module.base,8);put(module.size,8);put(module.references,4);put(module.path.size()*2,4);
            for(auto ch:module.path)put(ch,2);
        }
        std::size_t done=0;while(done<bytes.size()){
            const auto count=::pwrite(descriptor,bytes.data()+done,bytes.size()-done,static_cast<off_t>(done));
            if(count<0 && errno==EINTR)continue;if(count<=0)return 8;done+=static_cast<std::size_t>(count);
        }
        values[0]=bytes.size();return 0;
#else
        (void)descriptor;return 50;
#endif
    }
    const auto id=values[4]?values[4]:1U;
    if(id>UINT32_MAX)return 87;
    const auto found=threads_.items.find(id);if(found==threads_.items.end())return 6;auto& thread=found->second;
    const auto priority=thread.priority==-15?1:thread.priority==15?15:std::clamp(base+thread.priority,1,15);
    if(operation==1){values={thread.status==ThreadStatus::Exited?thread.exit_code:259U,thread.teb,visible_processors(runtime_.processor_count,x86_).expand(thread.affinity),static_cast<std::uint64_t>(std::min(priority+static_cast<int>(thread.dynamic_priority_boost),15)),static_cast<std::uint64_t>(priority)};return 0;}
    if(operation==2){values[0]=callback_return_sites::reported_entry(x86_,handles(GuestAddress{thread.entry}),thread.entry);return 0;}
    if(operation==3){values[0]=pending_io(id,pending_file_io_,runtime_.network.pending_accepts,runtime_.network.pending_socket_io);return 0;}
    if(operation==4){values[0]=thread.hidden_from_debugger?1U:0U;return 0;}
    if(operation==5){if(thread.status==ThreadStatus::Exited)return 87;thread.hidden_from_debugger=true;return 0;}
    return 87;
}
std::optional<std::uint32_t> WindowsServices::invoke_nt_process(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall call(state,memory,service);const auto saved_error=last_error_;
    const auto service_name=service.symbol;
    const bool selector_win32=service_name=="GetThreadSelectorEntry" || service_name=="Wow64GetThreadSelectorEntry";
    const auto finish=[&](std::uint32_t status){
        last_error_=saved_error;
        if(selector_win32 && status){
            last_error_=static_cast<std::uint32_t>(nested_service(state,memory,"ntdll.dll","RtlNtStatusToDosError",{status}));
            threads_.items.at(threads_.current).last_native_status=status;
        }
        call.return_to(state,selector_win32?(status==0):status);
        return std::optional<std::uint32_t>{};
    };
    try{
        const bool selector_rtl=service_name=="RtlWow64GetThreadSelectorEntry";
        constexpr std::uint32_t descriptor_class=6; // ThreadDescriptorTableEntry
        const bool selector_nt=(service_name=="NtQueryInformationThread" || service_name=="ZwQueryInformationThread") &&
                               static_cast<std::uint32_t>(call(1))==descriptor_class;
        if(selector_win32 || selector_rtl || selector_nt){
            constexpr std::uint32_t failed=0xc0000001U, no_ldt=0xc0000117U, terminating=0xc000004bU;
            const bool compat=selector_rtl || service_name=="Wow64GetThreadSelectorEntry";
            if(compat && x86_)return finish(0xc00000bbU);
            constexpr unsigned entry_size=8, info_size=4+entry_size;
            const GuestAddress buffer{call(selector_rtl?1:2)};
            std::uint64_t return_length=0;
            if(!selector_win32){
                if(static_cast<std::uint32_t>(call(selector_rtl?2:3))!=info_size)return finish(0xc0000004U);
                return_length=call(selector_rtl?3:4);
            }
            const auto selector=static_cast<std::uint32_t>(selector_win32?call(1):memory.load(buffer,32));

            // 與 ThreadBasicInformation 共用身分與 TEB。讀取描述元只需查詢權，執行緒可以繼續執行。
            const auto handle=call(0);
            const auto local_id=thread_id(handle);
            std::uint32_t pid=process_id(), rights=thread_access(handle), tid=0, bits=0;
            std::uint64_t birth=0;
            if(!local_id){
                // 跨程序執行緒要向宿主查詢對方程序並經 IPC 取值：協調者本地完成時交回完整路徑。
                if(local_plain_service_)throw LocalServiceRefused{};
                const auto error=process_thread_target(handle,pid,rights,&birth,&tid);
                if(error==6)return finish(object_type(handle).empty()?0xc0000008U:0xc0000024U);
                if(error)return finish(error==87?terminating:native_status(error));
            }
            if(!(rights&0x40U))return finish(0xc0000022U);
            if(local_id){
                const auto& thread=threads_.items.at(local_id);
                if(thread.status==ThreadStatus::Exited || thread.terminating)return finish(terminating);
            }
            if(selector>UINT16_MAX)return finish(failed);
            if(selector&4U)return finish(no_ldt);
            if(!compat && !x86_)return finish(failed);

            std::array<std::uint64_t,5> values{0,0,0,0,local_id?local_id:tid};
            const auto error=local_id?local_process_information(1,values,bits,-1):
                                        remote_process_request(memory,pid,birth,14,1,values,bits);
            if(error)return finish(error==121?0xc00000b5U:native_status(error));
            if(values[0]!=259)return finish(terminating);

            // 每個客體程序使用固定的 GDT 版面，FS 描述元的基底才隨執行緒變化。
            // 64 位元客體的查詢包裝可要求相容模式的 GDT 檢視。
            if(!compat && bits!=32)return finish(failed);
            const auto& selectors=bits==32?thread_segments::x86:thread_segments::x64;
            const auto code=bits==32?selectors[thread_segments::code]:thread_segments::compatibility_code;
            const auto slot=selector|3U; // RPL 不影響描述元索引。
            std::uint64_t entry=0;
            if(slot==code)entry=segment_descriptor(0,0xfffff,0xfb,true);
            else if(slot==selectors[thread_segments::stack])entry=segment_descriptor(0,0xfffff,0xf3,true);
            else if(slot==selectors[thread_segments::teb]){
                const auto base=bits==32?static_cast<std::uint32_t>(values[1]):0;
                entry=segment_descriptor(base,GuestMemory::guest_page_size-1,0xf3,false);
            }else if(slot!=3)return finish(failed);

            const auto destination=GuestAddress{buffer.value+(selector_win32?0:4)};
            memory.check(destination,entry_size,Access::Write);
            if(return_length)memory.check(GuestAddress{return_length},4,Access::Write);
            memory.store(destination,64,entry);
            if(return_length)memory.store(GuestAddress{return_length},32,entry_size);
            return finish(0);
        }
        const bool suspending=service.symbol=="NtSuspendProcess" || service.symbol=="ZwSuspendProcess";
        if(suspending || service.symbol=="NtResumeProcess" || service.symbol=="ZwResumeProcess"){
            std::uint32_t pid{},bits{};std::uint64_t birth{};std::array<std::uint64_t,5> values{};
            auto error=process_memory_target(memory,call(0),0x800U,pid,birth);
            if(error==6 && !object_type(call(0)).empty())return finish(0xc0000024U);
            const auto operation=suspending?10U:11U;
            if(!error)error=pid==process_id()?local_process_information(operation,values,bits,-1):
                remote_process_request(memory,pid,birth,14,operation,values,bits);
            // 只透過有出生身分核對的客體 IPC；宿主程序持續處理恢復請求。
            const auto status=error==87?0xc000010aU:error==121?0xc00000b5U:native_status(error);
            auto result=finish(status);
            if(!error && suspending && pid==process_id())schedule(state,memory);
            return result;
        }
        const bool query64=service.symbol.ends_with("Wow64QueryInformationProcess64");
        const auto cls=static_cast<std::uint32_t>(call(1));const bool process=query64 || service.symbol.ends_with("Process"),setting=service.symbol.find("SetInformation")!=service.symbol.npos;
        static const bool trace_process_info=std::getenv("X64ARM_TRACE_PROCESS_INFO")!=nullptr;
        std::optional<ProcessInfoTimer> process_info_timer;
        if(trace_process_info)process_info_timer.emplace((cls&0xffffU)|(process?0x10000U:0U)|(setting?0x20000U:0U));
        const bool narrow=x86_ && !query64;const auto unit=narrow?4U:8U;
        const auto length=static_cast<std::uint32_t>(call(3));const auto output=call(2);
        if(!setting && call(4))memory.check(GuestAddress{call(4)},4,Access::Write);
        // 協調者本地完成（見 plain_local_service 的 NtQueryInformationProcess）：本程序的查詢只讀程序狀態並寫回參數緩衝區。
        // 其他程序要經 IPC 往返，只有已快取的映像名稱（類別 27，存取權與存活仍照常核對）可留在本地，其餘在取值前交回。
        if(local_plain_service_ && process && !current_process_handle(call(0))){
            const auto target=process_handle_pid(call(0),0);
            if(cls!=27 || !target || !remote_process_available(target))throw LocalServiceRefused{};
        }
        if(query64 && cls!=0 && cls!=20 && cls!=26 && cls!=27 && cls!=58)return finish(0xc0000003U);
        if(query64 && cls==0 && length<48){if(call(4))memory.store(GuestAddress{call(4)},32,48);return finish(0xc0000004U);}
#ifdef X64ARM_HOST_SERVICES_MEMORY_WATCH
        if(process && !setting && (cls==15 || cls==42)){
            std::uint32_t returned{};const auto error=process_working_set_watch(memory,call(0),false,cls==42,output,length,returned,true);
            if(call(4) && (!error || error==122))memory.store(GuestAddress{call(4)},32,returned);
            return finish(error==6 && !object_type(call(0)).empty()?0xc0000024U:working_set_watch_status(error));
        }
#endif
        if(process && (cls==7 || cls==30)){
            // 與 CheckRemoteDebuggerPresent 共用宿主／客體偵錯連線、存取權及 PID 出生身分。
            // 不先要求客體資訊 IPC：已附加宿主偵錯器的程序可能處於原生停止狀態。
            bool present=false;const auto error=query_process_debug_state(memory,call(0),present);
            if(error)return finish(error==6 && !object_type(call(0)).empty()?0xc0000024U:native_status(error));
            if(call(4))memory.store(GuestAddress{call(4)},32,unit);
            if(length!=unit)return finish(0xc0000004U);
            memory.check(GuestAddress{output},unit,Access::Write);
            // 由本程序的 debug object 偵錯時回傳該物件的新 handle；由其他程序或宿主偵錯器附加時
            // 無法取得對方的物件，明確回報未支援，不捏造 handle，也不把 attached 狀態回報為沒有偵錯物件。
            if(cls==30 && present){
                const auto handle=open_process_debug_object(process_handle_pid(call(0),0));
                if(!handle)return finish(0xc00000bbU);
                memory.store(GuestAddress{output},static_cast<std::uint8_t>(unit*8),handle);return finish(0);
            }
            memory.store(GuestAddress{output},static_cast<std::uint8_t>(unit*8),cls==7 && present?UINT64_MAX:0);
            return finish(cls==30?0xc0000353U:0U);
        }
        if(process && cls==31){
            // ProcessDebugFlags：回報 NoDebugInherit 的反值（ULONG），未被偵錯時為 1。與 ProcessDebugPort 共用偵錯狀態查詢。
            bool present=false;const auto error=query_process_debug_state(memory,call(0),present);
            if(error)return finish(error==6 && !object_type(call(0)).empty()?0xc0000024U:native_status(error));
            if(call(4))memory.store(GuestAddress{call(4)},32,4);
            if(length!=4)return finish(0xc0000004U);
            memory.check(GuestAddress{output},4,Access::Write);
            memory.store(GuestAddress{output},32,present?0U:1U);return finish(0);
        }
        std::array<std::uint64_t,5> values{};std::uint32_t pid{},bits{};std::uint64_t tid{},birth{};std::uint32_t error=0;
#if !defined(_WIN32)
        if(process && cls!=0 && cls!=26 && !current_process_handle(call(0),0x400) && !current_process_handle(call(0),0x1000)){
            // 只需 PID 的類別（映像名稱、handle 數、handle 清單、常數類別）不做 op 0 的跨程序往返：存取權與 handle 種類照
            // process_basic_information 核對，對方的實際存取由各類別自己的 process_memory_target 或 IPC 驗證。
            // 《Forza Horizon 6》的保護層掃描對其他程序反覆查類別 27，快取命中時仍每次付出約 1.9 ms 的 op 0 往返。
            if(current_process_handle(call(0)))error=5;
            else if(const auto target=process_handle_pid(call(0),0x400U)?process_handle_pid(call(0),0x400U):process_handle_pid(call(0),0x1000U))pid=target;
            else error=process_handle_pid(call(0),0)?5U:6U;
            if(error)return finish(error==6 && !object_type(call(0)).empty()?0xc0000024U:native_status(error));
        }else
#endif
        if(process){error=process_basic_information(memory,call(0),values,pid,bits);if(error)return finish(error==6 && !object_type(call(0)).empty()?0xc0000024U:native_status(error));}
        else {
            tid=thread_id(call(0));
            if(tid){
                if(setting?!(thread_access(call(0))&0x20U):!(thread_access(call(0))&0x840U))return finish(0xc0000022U);
                auto& thread=threads_.items.at(tid);
                const auto base=runtime_.process_background || runtime_.process_priority_class==0x40?4:runtime_.process_priority_class==0x4000?6:runtime_.process_priority_class==0x8000?10:runtime_.process_priority_class==0x80?13:8;
                const auto priority=thread.priority==-15?1:thread.priority==15?15:std::clamp(base+thread.priority,1,15);
                values={thread.status==ThreadStatus::Exited?thread.exit_code:259U,thread.teb,visible_processors(runtime_.processor_count,x86_).expand(thread.affinity),static_cast<std::uint64_t>(std::min(priority+static_cast<int>(thread.dynamic_priority_boost),15)),static_cast<std::uint64_t>(priority)};pid=process_id();bits=x86_?32U:64U;
            }else {
                // 跨程序執行緒（向宿主查詢對方程序、經 IPC 取值）不在協調者本地完成，交回完整路徑。
                if(local_plain_service_)throw LocalServiceRefused{};
                std::uint32_t rights{},internal{};
                error=process_thread_target(call(0),pid,rights,&birth,&internal);
                if(error)return finish(error==6 && !object_type(call(0)).empty()?0xc0000024U:native_status(error));
                if(setting?!(rights&0x20U):!(rights&0x840U))return finish(0xc0000022U);
                tid=internal;
            }
            if(setting){
                if(cls!=17)return finish(0xc0000003U);
                if(length)return finish(0xc0000004U);
                if(pid==process_id()){auto& thread=threads_.items.at(tid);if(thread.status==ThreadStatus::Exited)return finish(0xc000004bU);thread.hidden_from_debugger=true;}
                else {values[4]=tid;error=remote_process_request(memory,pid,birth,14,5,values,bits);if(error)return finish(native_status(error));}
                return finish(0);
            }
            if(cls!=0 && cls!=9 && cls!=16 && cls!=17)return finish(0xc0000003U);
            if(pid!=process_id()){values[4]=tid;error=remote_process_request(memory,pid,birth,14,cls==0?1U:cls==9?2U:cls==16?3U:4U,values,bits);if(error)return finish(native_status(error));}
            else if(cls==9)values[0]=callback_return_sites::reported_entry(x86_,handles(GuestAddress{threads_.items.at(tid).entry}),threads_.items.at(tid).entry);
            else if(cls==16)values[0]=pending_io(tid,pending_file_io_,runtime_.network.pending_accepts,runtime_.network.pending_socket_io);
            else if(cls==17)values[0]=threads_.items.at(tid).hidden_from_debugger?1U:0U;
        }
        std::vector<std::uint8_t> bytes;
        const auto put=[&](unsigned offset,unsigned width,std::uint64_t value){for(unsigned n=0;n<width;++n)bytes.at(offset+n)=static_cast<std::uint8_t>(value>>(n*8));};
        if(cls==0){
            // 32 位元程序目前沒有原生 64 位元 PEB；不得把 PEB32 位址包成 PEB64。
            if(query64 && bits==32)return finish(0xc00000bbU);
            bytes.resize(process?unit*6U:narrow?28U:48U);put(0,4,values[0]);
            if(narrow && (values[1]>UINT32_MAX || values[2]>UINT32_MAX))return finish(0xc00000bbU);
            put(unit,unit,values[1]);
            if(process){put(unit*2,unit,values[2]);put(unit*3,4,values[3]);put(unit*4,unit,pid);put(unit*5,unit,values[4]);}
            else {put(unit*2,unit,pid);put(unit*3,unit,pid==process_id()?thread_identifier(tid):remote_thread_identifier(pid,birth,static_cast<std::uint32_t>(tid)));put(unit*4,unit,values[2]);put(unit*5,4,values[3]);put(unit*5+4,4,values[4]);}
        }else if(process && cls==26){
            bytes.resize(unit);put(0,unit,bits==32?values[1]:0);
        }else if(process && cls==20){
            std::uint32_t count{};error=query_process_handle_count(memory,pid,count);if(error)return finish(native_status(error));bytes.resize(4);put(0,4,count);
        }else if(process && cls==58){
            std::uint32_t target_pid{};error=process_memory_target(memory,call(0),0x400U,target_pid,birth);if(error)return finish(native_status(error));
            if(pid==process_id()){
                const auto handles=local_process_handles();bytes.resize(handles.size()*4);
                for(std::size_t n=0;n<handles.size();++n){if(handles[n]>UINT32_MAX)return finish(0xc00000bbU);put(static_cast<unsigned>(n*4),4,handles[n]);}
            }else{
#if !defined(_WIN32)
                auto name=(std::filesystem::temp_directory_path()/"x64arm-handles-XXXXXX").string();std::vector<char> pattern(name.begin(),name.end());pattern.push_back(0);
                const auto fd=::mkstemp(pattern.data());if(fd<0)return finish(0xc0000017U);struct Close{int fd;~Close(){::close(fd);}} cleanup{fd};(void)::unlink(pattern.data());(void)::fcntl(fd,F_SETFD,FD_CLOEXEC);
                if(::ftruncate(fd,65534))return finish(0xc0000017U);
                error=remote_process_request(memory,pid,birth,14,7,values,bits,fd);if(error)return finish(native_status(error));if(values[0]>65534 || values[0]%4)return finish(0xc000000dU);
                bytes.resize(values[0]);std::size_t done=0;while(done<bytes.size()){const auto count=::pread(fd,bytes.data()+done,bytes.size()-done,static_cast<off_t>(done));if(count<0 && errno==EINTR)continue;if(count<=0)return finish(0xc000000dU);done+=static_cast<std::size_t>(count);}
#else
                return finish(0xc00000bbU);
#endif
            }
        }else if(process && cls==75){bytes.resize(4);put(0,4,1);}
        else if(process && cls==61){bytes.resize(1);}
        else if(process && cls==27){
#if !defined(_WIN32)
            // 映像路徑在程序生命期內不變：依（PID, 出生身分）快取 UTF-16 名稱，存取權每次照常核對。保護層的掃描迴圈對同一批
            // 程序反覆查詢（《Forza Horizon 6》開機到標題約 2100 次、每次建暫存檔＋跨程序往返約 5 ms、全在協調者上）。
            // 本程序以 UINT64_MAX 作出生身分。X64ARM_PROCESS_IMAGE_CACHE=0 關閉。
            static const bool image_cache_enabled=[]{const auto* value=std::getenv("X64ARM_PROCESS_IMAGE_CACHE");return !value || std::string_view(value)!="0";}();
            static std::mutex image_cache_lock;static std::map<std::pair<std::uint32_t,std::uint64_t>,std::vector<std::uint8_t>> image_cache;
            std::uint64_t image_birth=UINT64_MAX;
            if(pid!=process_id()){
                std::uint32_t target_pid{};error=process_memory_target(memory,call(0),0x400U,target_pid,birth);
                if(error==5)error=process_memory_target(memory,call(0),0x1000U,target_pid,birth);
                if(error)return finish(native_status(error));
                image_birth=birth;
            }
            std::vector<std::uint8_t> image_name;
            if(image_cache_enabled){
                const std::lock_guard guard(image_cache_lock);
                if(const auto found=image_cache.find({pid,image_birth});found!=image_cache.end())image_name=found->second;
            }
            if(image_name.empty()){
                if(local_plain_service_ && pid!=process_id())throw LocalServiceRefused{};
                auto name=(std::filesystem::temp_directory_path()/"x64arm-image-XXXXXX").string();std::vector<char> pattern(name.begin(),name.end());pattern.push_back(0);
                const auto fd=::mkstemp(pattern.data());if(fd<0)return finish(0xc0000017U);
                struct Close{int fd;~Close(){::close(fd);}} cleanup{fd};(void)::unlink(pattern.data());(void)::fcntl(fd,F_SETFD,FD_CLOEXEC);
                if(::ftruncate(fd,65534))return finish(0xc0000017U);
                error=pid==process_id()?local_process_information(6,values,bits,fd):remote_process_request(memory,pid,birth,14,6,values,bits,fd);
                if(error)return finish(native_status(error));if(values[0]<2 || values[0]>65534 || values[0]%2)return finish(0xc000000dU);
                image_name.resize(static_cast<std::size_t>(values[0]));
                std::size_t done=0;while(done<image_name.size()){const auto count=::pread(fd,image_name.data()+done,image_name.size()-done,static_cast<off_t>(done));if(count<0 && errno==EINTR)continue;if(count<=0)return finish(0xc000000dU);done+=static_cast<std::size_t>(count);}
                if(image_cache_enabled){
                    const std::lock_guard guard(image_cache_lock);
                    if(image_cache.size()>=256)image_cache.clear();
                    image_cache.insert_or_assign({pid,image_birth},image_name);
                }
            }
            const auto header=narrow?8U:16U;bytes.resize(header+image_name.size());
            std::copy(image_name.begin(),image_name.end(),bytes.begin()+header);
            put(0,2,image_name.size()-2);put(2,2,image_name.size());put(narrow?4U:8U,unit,output+header);
#else
            return finish(0xc00000bbU);
#endif
        }else if(!process){bytes.resize(cls==9?unit:cls==17?1U:4U);put(0,static_cast<unsigned>(bytes.size()),values[0]);}
        else return finish(0xc0000003U);
        if(call(4))memory.store(GuestAddress{call(4)},32,bytes.size());
        // Win32StartAddress／IsIoPending／HideFromDebugger 要求長度完全相同，較大也回 STATUS_INFO_LENGTH_MISMATCH。
        if(length<bytes.size() || (!process && cls!=0 && length!=bytes.size()))return finish(0xc0000004U);
        memory.write(GuestAddress{output},bytes);return finish(0);
    }catch(const MemoryFault&){return finish(0xc0000005U);}catch(const std::bad_alloc&){return finish(0xc0000017U);}
}
}
