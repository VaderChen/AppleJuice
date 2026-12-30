// 診斷：X64ARM_PC_SAMPLER=<目錄> 時，以專用執行緒定期讀取本程序執行中執行緒的 PC，累計成直方圖。
// 只作用於自己的程序，不需要除錯授權（系統的 sample／Instruments 在除錯授權過期時無法使用）。
// 未設定時不建立執行緒。輸出 pc-<pid>.txt：J＝不屬於任何映像的位址（轉譯碼，配合 X64ARM_AOT_NATIVE_MAP_DIRECTORY 對回客體指令），
// H＝宿主映像內的位址（依符號彙整），A＝宿主位址與名稱對照（供 timeline 使用）。X64ARM_PC_SAMPLER_US 調整間隔（預設 1000 微秒）。
// solo-<pid>.txt 格式相同，只收「當下只有一條執行緒在執行」的取樣，用來找多核工作中無法平行的線段。
// timeline-<pid>.txt 每次取樣一行：經過微秒、執行中執行緒數、其中執行轉譯碼的數量、各執行緒的「編號:PC」，用來算各時段實際用到幾個核心。
// X64ARM_PC_SAMPLER_REGISTERS=1 另寫 registers-<pid>.txt：每次取到轉譯碼時的 PC、LR、SP 與 x0～x28（上限 64 MiB），
// 用來查客體停在不呼叫任何服務的迴圈時正在讀寫哪些位址。
#include "pc_sampler.hpp"

#include <mach-o/dyld.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace x64arm::detail {
namespace {
// 位址名稱只解析一次：dladdr 對主程式要走訪整個符號表，每秒重新解析上萬個位址會讓取樣執行緒自己跟不上。
struct PcName {bool host{};std::string name;};
class PcNames {
public:
    const PcName& operator()(std::uint64_t pc){
        const auto [entry,added]=names_.try_emplace(pc);
        if(!added)return entry->second;
        auto& value=entry->second;
        Dl_info info{};
        if(!dladdr(reinterpret_cast<const void*>(pc),&info) || !info.dli_fname)return value;
        value.host=true;
        const std::string image=info.dli_fname;
        value.name=image.substr(image.rfind('/')+1);
        // 主程式只有匯出符號查得到，最近的匯出符號常是別的函式；改印映像位移，由 hostdiff.py 以完整符號表對照。
        static const auto* main_image=_dyld_get_image_header(0);
        char text[32];
        if(info.dli_fbase==static_cast<const void*>(main_image)){
            std::snprintf(text,sizeof text," @%llx",static_cast<unsigned long long>(pc-reinterpret_cast<std::uint64_t>(info.dli_fbase)));value.name+=text;
        }else if(info.dli_sname)value.name+=std::string(" ")+info.dli_sname;
        else{std::snprintf(text,sizeof text," +0x%llx",static_cast<unsigned long long>((pc-reinterpret_cast<std::uint64_t>(info.dli_fbase))&~UINT64_C(0xff)));value.name+=text;}
        return value;
    }
private:
    std::unordered_map<std::uint64_t,PcName> names_;
};
void write_histogram(const std::string& path,const std::unordered_map<std::uint64_t,std::uint64_t>& counts,std::uint64_t ticks,PcNames& names) {
    const auto temporary=path+".tmp";
    auto* out=std::fopen(temporary.c_str(),"w");
    if(!out)return;
    std::unordered_map<std::string,std::uint64_t> host;
    std::fprintf(out,"T %llu\n",static_cast<unsigned long long>(ticks));
    for(const auto& [pc,count]:counts){
        const auto& name=names(pc);
        if(name.host){
            host[name.name]+=count;
            std::fprintf(out,"A %llx %s\n",static_cast<unsigned long long>(pc),name.name.c_str());
        }else std::fprintf(out,"J %llu %llx\n",static_cast<unsigned long long>(count),static_cast<unsigned long long>(pc));
    }
    for(const auto& [name,count]:host)std::fprintf(out,"H %llu %s\n",static_cast<unsigned long long>(count),name.c_str());
    std::fclose(out);
    std::rename(temporary.c_str(),path.c_str());
}
void sample_loop(std::string path,std::chrono::microseconds interval) {
    pthread_setname_np("x64arm-pc-sampler");
    const auto self=mach_thread_self();
    std::unordered_map<std::uint64_t,std::uint64_t> counts,solo;
    PcNames names;
    const auto slash=path.rfind("/pc-");
    const auto solo_path=path.substr(0,slash)+"/solo-"+path.substr(slash+4);
    std::uint64_t solo_ticks=0;
    auto* timeline=std::fopen((path.substr(0,slash)+"/timeline-"+path.substr(slash+4)).c_str(),"w");
    const auto* want_registers=std::getenv("X64ARM_PC_SAMPLER_REGISTERS");
    auto* registers=want_registers && *want_registers=='1'?std::fopen((path.substr(0,slash)+"/registers-"+path.substr(slash+4)).c_str(),"w"):nullptr;
    std::uint64_t register_bytes=0;
    const auto origin=std::chrono::steady_clock::now();
    std::vector<thread_act_t> threads;
    const auto release=[&] {for(const auto thread:threads)mach_port_deallocate(mach_task_self(),thread);threads.clear();};
    std::uint64_t ticks=0;
    auto refreshed=std::chrono::steady_clock::time_point{},written=std::chrono::steady_clock::now();
    for(;;){
        std::this_thread::sleep_for(interval);
        const auto now=std::chrono::steady_clock::now();
        if(now-refreshed>std::chrono::milliseconds(50)){
            refreshed=now;release();
            thread_act_array_t list{};mach_msg_type_number_t count=0;
            if(task_threads(mach_task_self(),&list,&count)==KERN_SUCCESS){
                threads.assign(list,list+count);
                vm_deallocate(mach_task_self(),reinterpret_cast<vm_address_t>(list),count*sizeof(thread_act_t));
            }
        }
        ++ticks;
        unsigned running=0,translated=0;std::uint64_t last=0;std::string positions;
        for(const auto thread:threads){
            if(thread==self)continue;
            thread_basic_info_data_t basic{};mach_msg_type_number_t size=THREAD_BASIC_INFO_COUNT;
            if(thread_info(thread,THREAD_BASIC_INFO,reinterpret_cast<thread_info_t>(&basic),&size)!=KERN_SUCCESS || basic.run_state!=TH_STATE_RUNNING)continue;
            arm_thread_state64_t state{};size=ARM_THREAD_STATE64_COUNT;
            if(thread_get_state(thread,ARM_THREAD_STATE64,reinterpret_cast<thread_state_t>(&state),&size)==KERN_SUCCESS)
                {last=static_cast<std::uint64_t>(arm_thread_state64_get_pc(state));++counts[last];++running;
                    if(registers && register_bytes<UINT64_C(64)<<20 && !names(last).host){
                        auto written_bytes=std::fprintf(registers,"%llx %llx %llx",static_cast<unsigned long long>(last),
                            static_cast<unsigned long long>(arm_thread_state64_get_lr(state)),static_cast<unsigned long long>(arm_thread_state64_get_sp(state)));
                        for(const auto value:state.__x)written_bytes+=std::fprintf(registers," %llx",static_cast<unsigned long long>(value));
                        written_bytes+=std::fprintf(registers,"\n");if(written_bytes>0)register_bytes+=static_cast<std::uint64_t>(written_bytes);
                    }
                    if(timeline){translated+=!names(last).host;char text[48];std::snprintf(text,sizeof text," %x:%llx",thread,static_cast<unsigned long long>(last));positions+=text;}}
        }
        if(timeline)std::fprintf(timeline,"%lld %u %u%s\n",static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(now-origin).count()),running,translated,positions.c_str());
        if(running==1){++solo[last];++solo_ticks;}
        if(now-written>std::chrono::seconds(5)){written=now;if(timeline)std::fflush(timeline);if(registers)std::fflush(registers);write_histogram(path,counts,ticks,names);write_histogram(solo_path,solo,solo_ticks,names);}
    }
}
}
void start_pc_sampler() {
    static const bool started=[] {
        const auto* directory=std::getenv("X64ARM_PC_SAMPLER");
        if(!directory || !*directory)return false;
        const auto* value=std::getenv("X64ARM_PC_SAMPLER_US");
        const auto parsed=value?std::strtoul(value,nullptr,10):1000UL;
        std::thread(sample_loop,std::string(directory)+"/pc-"+std::to_string(getpid())+".txt",
            std::chrono::microseconds(std::clamp(parsed,100UL,1000000UL))).detach();
        return true;
    }();
    (void)started;
}
}
