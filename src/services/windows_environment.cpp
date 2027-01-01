#include "ansi_codepage.hpp"
#include "guest_environment_request.hpp"
#include "visible_processors.hpp"
#include "shared_policy.hpp"
#include "x64arm/shared_wake.hpp"
#include <chrono>
#include "x64arm/windows_services.hpp"
#include <unicode/uchar.h>
#include "x64arm/cpu_features.hpp"
#include "kernel_processor_layout.h"
#include "ndis_processor_info.hpp"
#include "windows_processor_features.hpp"
#include "concrt_resource.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_cpu_time.hpp"
#include "x64arm/windows_power.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "processor_environment.hpp"
#include "x64arm/registry_store.hpp"
#include "appcontainer_identity.hpp"
#include "registry_text_view.hpp"
#include "x64arm/system_performance.hpp"
#include "windows_native_process_parameters.hpp"
#include "windows_session_identity.hpp"
#include "crt_os_error.hpp"
#include "computer_name_rules.hpp"
#include "primary_domain_policy.hpp"
#include <algorithm>
#include <bit>
#include <functional>
#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#endif
namespace x64arm {
namespace {
// 與虛擬 Windows 的本機帳號／電腦名稱一致；沒有 AD 升級作業。工作群組／主要網域與 LSA 共用（primary_domain_policy.hpp）。
struct VirtualDomainState {
    std::u16string_view computer{guest_computer_name};
    std::uint32_t flags{},upgrade{},operation{};
};
constexpr VirtualDomainState virtual_domain;
std::u16string environment_key(std::u16string value) {
    for (auto& c : value) if (c>=u'a' && c<=u'z') c=static_cast<char16_t>(c-32);
    return value;
}
// 設定檔根目錄共用 ProfileList；不受程序自行 SetEnvironmentVariable 的值影響。
std::u16string profile_directory(const RegistryState& registry,std::u16string sid,unsigned kind,bool current) {
    const auto defaults=guest_default_environment(true);auto variables=defaults;
    variables[u"SYSTEMDRIVE"]={u"SystemDrive",u"C:"};variables[u"PROGRAMDATA"]={u"ProgramData",u"C:\\ProgramData"};
    const auto expand=[&](std::u16string value){
        std::u16string output;
        for(std::size_t at=0;at<value.size();){if(value[at]!=u'%'){output.push_back(value[at++]);continue;}const auto end=value.find(u'%',at+1);if(end==value.npos){output.append(value.substr(at));break;}const auto key=environment_key(value.substr(at+1,end-at-1));const auto found=variables.find(key);output.append(found==variables.end()?value.substr(at,end-at+1):found->second.second);at=end+1;}
        if(output.size()>32767)throw std::length_error("設定檔路徑過長");return output;
    };
    const auto root=std::u16string(1,2)+u"\\software\\microsoft\\windows nt\\currentversion\\profilelist";
    const auto read=[&](const std::u16string& path,const std::u16string& name,std::u16string fallback){
        const auto key=registry.keys.find(path);if(key==registry.keys.end())return fallback;const auto found=key->second.find(name);if(found==key->second.end())return fallback;const auto& value=found->second;
        if((value.type!=1 && value.type!=2) || value.bytes.size()%2)throw std::invalid_argument("設定檔登錄值格式錯誤");
        std::u16string text;for(std::size_t at=0;at+1<value.bytes.size();at+=2){const auto c=static_cast<char16_t>(value.bytes[at]|(static_cast<unsigned>(value.bytes[at+1])<<8));if(!c)break;text.push_back(c);}if(text.size()>32767)throw std::length_error("設定檔路徑過長");return value.type==2?expand(text):text;
    };
    const auto profiles=read(root,u"profilesdirectory",u"C:\\Users");if(kind==0)return profiles;
    if(kind==1){auto value=read(root,u"default",u"Default");if(!value.empty() && value.find(u':')==value.npos && value.front()!=u'\\' && value.front()!=u'/')value=profiles+u"\\"+value;return value;}
    if(kind==2)return read(root,u"programdata",u"C:\\ProgramData");
    for(auto& c:sid)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
    return read(root+u"\\"+sid,u"profileimagepath",current?defaults.at(u"USERPROFILE").second:std::u16string{});
}
// 與 GetSystemInfo 及排程器一致：每個 vCPU 槽位為一核心、共用單一群組；客體可見處理器多於槽位時，
// 核心內有 SMT 執行緒（核心記錄的遮罩含該核心的執行緒位元，多於一個時標示 LTP_PC_SMT，見 visible_processors.hpp）。
// processors 是客體可見的邏輯處理器數，cores 是 vCPU 槽位數（0＝與 processors 相同）。不把宿主的核心或快取資訊當成客體可平行執行的資源。
constexpr unsigned legacy_processor_record_size(bool x86){return x86?24U:32U;}
std::vector<std::uint8_t> processor_relationships(std::uint32_t requested,unsigned processors,bool x86,bool legacy=false,unsigned cores=0) {
    if(!processors)processors=1;
    if(!cores || cores>processors)cores=processors;
    const VisibleProcessors layout{cores,processors};
    std::vector<std::uint8_t> bytes;
    const auto append=[&](std::uint32_t relation,std::uint64_t mask,const VirtualProcessorCache* cache=nullptr,std::uint8_t flags=0) {
        const auto base=bytes.size();const auto size=legacy?legacy_processor_record_size(x86):relation==4?(x86?76U:80U):relation==2?(x86?52U:56U):(x86?44U:48U);bytes.resize(base+size);
        const auto put=[&](std::size_t offset,std::uint64_t value,unsigned count) {
            for(unsigned i=0;i<count;++i)bytes[base+offset+i]=static_cast<std::uint8_t>(value>>(i*8));
        };
        const auto cache_fields=[&](unsigned offset){
            put(offset,cache->level,1);put(offset+1,cache->ways,1);put(offset+2,cache->line_size,2);put(offset+4,cache->size,4);
            put(offset+8,cache->type==3?0:cache->type==2?1:2,4); // Windows 的 Unified／Instruction／Data。
        };
        if(legacy){put(0,mask,x86?4:8);put(x86?4:8,relation,4);if(cache)cache_fields(x86?8:16);else if(relation==0)put(x86?8:16,flags,1);return;}
        put(0,relation,4);put(4,size,4);
        if(cache){cache_fields(8);put(38,1,2);put(40,mask,x86?4:8);}
        else if(relation==4) {
            put(8,1,2);put(10,1,2); // GROUP_RELATIONSHIP 的最大／啟用群組數。
            put(32,processors,1);put(33,processors,1);put(72,mask,x86?4:8);
        } else {if(relation==0)put(8,flags,1);put(30,1,2);put(32,mask,x86?4:8);} // PROCESSOR_RELATIONSHIP.Flags、GroupCount、GROUP_AFFINITY.Mask。
    };
    const auto mask=processors>=64?UINT64_MAX:(UINT64_C(1)<<processors)-1;
    const auto core_mask=[&](unsigned core){return layout.core_mask(core)&mask;};
    const auto relation=[&](std::uint32_t kind){
        if(kind==0)for(unsigned core=0;core<cores;++core)append(0,core_mask(core),nullptr,layout.threads(core)>1?1:0); // LTP_PC_SMT
        else if(kind==2)for(const auto& cache:virtual_processor_caches(processors)){ // L3 容量與 CPUID 葉 4 一致（依邏輯處理器數）
            if(cache.level==3)append(2,mask,&cache);
            else for(unsigned core=0;core<cores;++core)append(2,core_mask(core),&cache);
        }else append(kind,mask);
    };
    if(requested==0xffff){for(const auto kind:{0U,1U,2U,3U})relation(kind);if(!legacy)relation(4);}
    else if(requested==6)relation(1);
    else relation(requested);
    return bytes;
}
}
// NtQuerySystemInformation(SystemLogicalProcessorInformation) 與 GetLogicalProcessorInformation 共用同一份客體拓撲。
std::vector<std::uint8_t> logical_processor_information(unsigned processors,bool x86,unsigned cores){
    return processor_relationships(0xffff,processors,x86,true,cores);
}
unsigned concrt_resource::node_count(unsigned processors){
    // 兩種關係皆由 GetLogicalProcessorInformation 的客體拓撲產生。其舊版記錄長度固定。
    const auto count=[&](unsigned relation){
        return processor_relationships(relation,processors,false,true).size()/legacy_processor_record_size(false);
    };
    return static_cast<unsigned>(std::max(count(1),count(3)));
}
std::span<const WindowsServiceDescriptor> environment_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"ntdll.dll","RtlCreateProcessParameters",10},{"ntdll.dll","RtlCreateProcessParametersEx",11},
        {"ntdll.dll","RtlCreateProcessParametersWithTemplate",12},
        {"ntdll.dll","RtlDestroyProcessParameters",1},{"ntdll.dll","RtlNormalizeProcessParams",1},
        {"ntdll.dll","RtlDeNormalizeProcessParams",1},
        {"userenv.dll","GetProfilesDirectoryA",2},{"userenv.dll","GetProfilesDirectoryW",2},
        {"userenv.dll","GetDefaultUserProfileDirectoryA",2},{"userenv.dll","GetDefaultUserProfileDirectoryW",2},
        {"userenv.dll","GetAllUsersProfileDirectoryA",2},{"userenv.dll","GetAllUsersProfileDirectoryW",2},
        {"userenv.dll","GetUserProfileDirectoryA",3},{"userenv.dll","GetUserProfileDirectoryW",3},{"userenv.dll","GetProfileType",1},
        {"userenv.dll","CreateEnvironmentBlock",3},{"userenv.dll","DestroyEnvironmentBlock",1},
        {"userenv.dll","EnterCriticalPolicySection",1},{"userenv.dll","LeaveCriticalPolicySection",1},
        {"userenv.dll","CreateAppContainerProfile",6},{"userenv.dll","DeleteAppContainerProfile",1},
        {"userenv.dll","DeriveAppContainerSidFromAppContainerName",2},{"userenv.dll","GetAppContainerFolderPath",2},
        {"internal-shell-env","PathUnExpandEnvStringsForUserA",4,0,0,0x8},
        {"internal-shell-env","PathUnExpandEnvStringsForUserW",4,0,0,0x8},
        {"userenv.dll","ExpandEnvironmentStringsForUserA",4},{"userenv.dll","ExpandEnvironmentStringsForUserW",4},
        {"userenv.dll","LoadUserProfileA",2},{"userenv.dll","LoadUserProfileW",2},{"userenv.dll","UnloadUserProfile",2},
        {"userenv.dll","GetAppliedGPOListA",5},{"userenv.dll","GetAppliedGPOListW",5},{"userenv.dll","FreeGPOListA",1},{"userenv.dll","FreeGPOListW",1},
        {"crt","getenv",1},{"crt","_wgetenv",1},{"crt","_putenv",1},{"crt","_wputenv",1},
        {"crt","_dupenv_s",3},{"crt","_wdupenv_s",3},{"crt","getenv_s",4},{"crt","_wgetenv_s",4},
        {"crt","_putenv_s",2},{"crt","_wputenv_s",2},
        {"kernel32.dll","GetEnvironmentVariableA",3},{"kernel32.dll","GetEnvironmentVariableW",3},
        {"kernel32.dll","SetEnvironmentVariableA",2},{"kernel32.dll","SetEnvironmentVariableW",2},
        {"kernel32.dll","NeedCurrentDirectoryForExePathA",1},{"kernel32.dll","NeedCurrentDirectoryForExePathW",1},
        {"ucrtbase.dll","__dcrt_get_wide_environment_from_os",0,0,0,0,true},
        {"kernel32.dll","GetEnvironmentStrings",0},{"kernel32.dll","GetEnvironmentStringsA",0},{"kernel32.dll","GetEnvironmentStringsW",0},
        {"kernel32.dll","FreeEnvironmentStringsA",1},{"kernel32.dll","FreeEnvironmentStringsW",1},
        {"kernel32.dll","SetCurrentDirectoryA",1},{"kernel32.dll","SetCurrentDirectoryW",1},{"crt","_chdir",1},{"ucrtbase.dll","_chdir",1,0,0,0,true},{"crt","_wchdir",1},{"crt","_chdrive",1},
        {"kernel32.dll","GetNumaHighestNodeNumber",1},{"kernel32.dll","GetPhysicallyInstalledSystemMemory",1},
        {"kernel32.dll","GetNumaNodeProcessorMask",2},{"kernel32.dll","GetNumaNodeProcessorMaskEx",2},
        {"kernel32.dll","GetNumaAvailableMemoryNode",2},{"kernel32.dll","GetNumaAvailableMemoryNodeEx",2},
        {"kernel32.dll","GetSystemCpuSetInformation",5},{"kernel32.dll","GetProcessDefaultCpuSets",4},{"kernel32.dll","SetProcessDefaultCpuSets",3},
        {"kernel32.dll","GetThreadSelectedCpuSets",4},{"kernel32.dll","SetThreadSelectedCpuSets",3},{"kernel32.dll","GetLogicalProcessorInformationEx",3},{"kernel32.dll","GetLogicalProcessorInformation",2},
        {"ndis.sys","NdisCurrentGroupAndProcessor",0},{"ndis.sys","NdisProcessorNumberToIndex",1,0,0,1},
        {"ndis.sys","NdisGetProcessorInformation",1},{"ndis.sys","NdisGetProcessorInformationEx",3},
        {"ntoskrnl.exe","KeQueryActiveGroupCount",0},{"ntoskrnl.exe","KeQueryActiveProcessorCountEx",1,0,0,1},
        {"ntoskrnl.exe","KeQueryActiveProcessors",0},{"ntoskrnl.exe","KeQueryActiveProcessorCount",1},
        {"ntoskrnl.exe","KeQueryGroupAffinity",1,0,0,1},{"ntoskrnl.exe","KeQueryMaximumProcessorCount",0},
        {"ntoskrnl.exe","KeGetCurrentProcessorNumber",0},{"ntoskrnl.exe","KeGetCurrentProcessorNumberEx",1},
        {"ntoskrnl.exe","KeGetProcessorIndexFromNumber",1},{"ntoskrnl.exe","KeGetProcessorNumberFromIndex",2,0,0,1},
        {"ntoskrnl.exe","ExIsProcessorFeaturePresent",1,0,0,1},{"ntoskrnl.exe","KeGetRecommendedSharedDataAlignment",0},
        {"kernel32.dll","GetActiveProcessorGroupCount",0},{"kernel32.dll","GetMaximumProcessorGroupCount",0},
        {"kernel32.dll","GetActiveProcessorCount",1},{"kernel32.dll","GetMaximumProcessorCount",1},
        {"kernel32.dll","GetCurrentProcessorNumberEx",1},{"kernel32.dll","GetCurrentProcessorNumber",0},
        {"kernel32.dll","SetThreadGroupAffinity",3},{"kernel32.dll","GetThreadGroupAffinity",2},{"kernel32.dll","GetProcessGroupAffinity",3},
        {"kernel32.dll","SetProcessGroupAffinity",3},{"kernel32.dll","DeriveCapabilitySidsFromName",5},{"kernel32.dll","IsSystemResumeAutomatic",0},
        {"kernel32.dll","SetTermsrvAppInstallMode",1,0,0,0x1},{"kernel32.dll","TermsrvAppInstallMode",0},
        {"kernel32.dll","CreateUmsCompletionList",1},{"kernel32.dll","DeleteUmsCompletionList",1},{"kernel32.dll","DequeueUmsCompletionListItems",3},
        {"kernel32.dll","GetUmsCompletionListEvent",2},{"kernel32.dll","GetNextUmsListItem",1},{"kernel32.dll","CreateUmsThreadContext",1},
        {"kernel32.dll","DeleteUmsThreadContext",1},{"kernel32.dll","QueryUmsThreadInformation",5},{"kernel32.dll","SetUmsThreadInformation",4},
        {"kernel32.dll","EnterUmsSchedulingMode",1},{"kernel32.dll","ExecuteUmsThread",1},{"kernel32.dll","UmsThreadYield",1},
        {"kernel32.dll","GetCurrentUmsThread",0},{"kernel32.dll","GetUmsSystemThreadInformation",2},
        {"kernel32.dll","GetComputerNameA",2},{"kernel32.dll","GetComputerNameW",2},
        {"kernel32.dll","GetComputerNameExA",3},{"kernel32.dll","GetComputerNameExW",3},
        {"kernel32.dll","SetComputerNameA",1},{"kernel32.dll","SetComputerNameW",1},{"kernel32.dll","SetComputerNameExA",2},{"kernel32.dll","SetComputerNameExW",2},
        {"kernel32.dll","DnsHostnameToComputerNameA",3},{"kernel32.dll","DnsHostnameToComputerNameW",3},
        {"kernel32.dll","SetEnvironmentStringsA",1},{"kernel32.dll","SetEnvironmentStringsW",1},
        {"netapi32.dll","DsRoleGetPrimaryDomainInformation",3},{"netapi32.dll","DsRoleFreeMemory",1},
        {"netapi32.dll","NetUserGetInfo",4},{"netapi32.dll","NetGetJoinInformation",3},{"netapi32.dll","NetGetAadJoinInformation",2},{"netapi32.dll","NetFreeAadJoinInformation",1},{"netapi32.dll","NetApiBufferFree",1},{"userenv.dll","RegisterGPNotification",2},{"userenv.dll","UnregisterGPNotification",1},
        {"wtsapi32.dll","WTSRegisterSessionNotification",2},{"wtsapi32.dll","WTSUnRegisterSessionNotification",1},
        {"wtsapi32.dll","WTSQuerySessionInformationA",5},{"wtsapi32.dll","WTSQuerySessionInformationW",5},{"wtsapi32.dll","WTSFreeMemory",1},
        {"kernel32.dll","WTSGetActiveConsoleSessionId",0},
        {"ntdll.dll","NtQuerySystemInformation",4},{"ntdll.dll","NtWow64GetNativeSystemInformation",4},
        {"ntdll.dll","RtlGetNativeSystemInformation",4},{"ntdll.dll","NtWow64IsProcessorFeaturePresent",1},
        {"kernel32.dll","GetSystemPowerStatus",1},
        {"powrprof.dll","PowerDeterminePlatformRole",0},{"powrprof.dll","PowerDeterminePlatformRoleEx",1},{"powrprof.dll","GetPwrCapabilities",1},
        {"powrprof.dll","PowerReadFriendlyName",6},{"powrprof.dll","PowerReadACValue",7},{"powrprof.dll","PowerReadDCValue",7},
        {"powrprof.dll","PowerReadACValueIndex",5},{"powrprof.dll","PowerReadDCValueIndex",5},
        {"powrprof.dll","PowerEnumerate",7},{"powrprof.dll","PowerReadDescription",6},{"powrprof.dll","GetActivePwrScheme",1},{"powrprof.dll","EnumPwrSchemes",2},{"kernel32.dll","GetDevicePowerState",2},
        {"kernel32.dll","SetThreadExecutionState",1,0,0,1},{"kernel32.dll","SetSystemPowerState",2,0,0,3},{"powrprof.dll","SetSuspendState",3},
        {"kernel32.dll","PowerCreateRequest",1},{"kernel32.dll","PowerSetRequest",2},{"kernel32.dll","PowerClearRequest",2},
        {"advapi32.dll","EventRegister",4},{"advapi32.dll","EventUnregister",1,1},
        {"advapi32.dll","EventEnabled",2,1},{"advapi32.dll","EventProviderEnabled",3,5},
        {"advapi32.dll","EventWrite",4,1},{"advapi32.dll","EventWriteTransfer",6,1},{"advapi32.dll","EventWriteEx",8,1},
        {"advapi32.dll","EventSetInformation",4,1},
        {"advapi32.dll","RegisterTraceGuidsA",8},{"advapi32.dll","RegisterTraceGuidsW",8},
        {"advapi32.dll","UnregisterTraceGuids",1,1},
        {"advapi32.dll","GetTraceEnableFlags",1,1},{"advapi32.dll","GetTraceEnableLevel",1,1},
        {"advapi32.dll","GetTraceLoggerHandle",1},{"advapi32.dll","TraceEvent",2,1},{"advapi32.dll","TraceMessage",4,1,0,0,true},{"advapi32.dll","TraceMessageVa",5,1},
        {"shell32.dll","DoEnvironmentSubstA",2,0,0,0x2},{"shell32.dll","DoEnvironmentSubstW",2,0,0,0x2},
        {"kernel32.dll","ExpandEnvironmentStringsA",3},{"kernel32.dll","ExpandEnvironmentStringsW",3}
    };return table;
}
void WindowsServices::import_guest_environment(GuestMemory& memory,const GuestState& state,int descriptor){
#if !defined(_WIN32)
    struct stat info{};if(::fstat(descriptor,&info) || !S_ISREG(info.st_mode) || info.st_size<4 || info.st_size>static_cast<off_t>(output_limit))throw HostCallFault("子程序環境資料無效");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.st_size));std::size_t offset=0;
    while(offset<bytes.size()){const auto count=::pread(descriptor,bytes.data()+offset,bytes.size()-offset,static_cast<off_t>(offset));if(count<0 && errno==EINTR)continue;if(count<=0)throw HostCallFault("子程序環境資料截斷");offset+=static_cast<std::size_t>(count);}
    configure_initial_environment(memory,state,bytes);
#else
    (void)memory;(void)state;(void)descriptor;throw HostCallFault("此平台未支援子程序環境");
#endif
}
void WindowsServices::refresh_processor_environment(GuestMemory& memory,const GuestState& state){
    auto environment=runtime_.environment;
    detail::add_processor_environment(environment,x86_,visible_processors(runtime_.processor_count,x86_).count());
    if(environment!=runtime_.environment)configure_initial_environment(memory,state,encode_guest_environment(environment));
}
void WindowsServices::configure_initial_environment(GuestMemory& memory,const GuestState& state,std::span<const std::uint8_t> bytes){
    // 啟動端指定的環境變數（guest_environment_request.hpp）：父程序交付的環境優先，只補上其中沒有的變數。
    std::vector<std::uint8_t> merged;
    if(auto environment=decode_guest_environment(bytes,true)){
        const bool requested=detail::add_requested_guest_environment(*environment,false);
        const bool processors=detail::adjust_inherited_processor_environment(*environment,x86_,visible_processors(runtime_.processor_count,x86_).count());
        if(requested || processors){merged=encode_guest_environment(*environment);bytes=merged;}
    }
    if(replace_process_environment(memory,state,bytes))throw HostCallFault("子程序環境區塊初始化失敗");
    runtime_.crt_environment=runtime_.environment;rebuild_crt_environment(memory,state);
    // 匯入發生在子程序啟動前；以啟動資料取代建構時的預設快照，之後 _putenv 不再改動初始環境。
    const auto previous_initial=runtime_.initial_environ;
    runtime_.initial_environ=memory.load(GuestAddress{runtime_.environ_cell},x86_?32:64);
    runtime_.initial_wenviron=memory.load(GuestAddress{runtime_.wenviron_cell},x86_?32:64);
    memory.store(GuestAddress{runtime_base_.value+112},x86_?32:64,runtime_.initial_environ);
    memory.store(GuestAddress{runtime_base_.value+120},x86_?32:64,runtime_.initial_wenviron);
    if(runtime_.modules.contains("ucrtbase.dll"))
        memory.store(builtin_constant_address("ucrtbase.dll","__dcrt_initial_narrow_environment"),
                     x86_?32:64,runtime_.initial_environ);
    if(previous_initial && previous_initial!=runtime_.initial_environ)(void)free_heap(memory,previous_initial,state);
}
std::uint32_t WindowsServices::replace_process_environment(GuestMemory& memory,const GuestState& state,
                                                          std::span<const std::uint8_t> bytes,
                                                          std::uint64_t adopted,std::uint64_t* previous){
    std::uint64_t allocation=0;
    try{
        auto environment=decode_guest_environment(bytes,true);
        if(!environment)return 87;
        const auto layout=detail::ProcessParameterLayout::for_x86(x86_);
        const auto bits=static_cast<std::uint8_t>(layout.unit*8);
        const auto parameters=runtime_.image.base?
            memory.load(GuestAddress{peb_base_.value+(x86_?0x10U:0x20U)},bits):0;
        if(!parameters){runtime_.environment=std::move(*environment);if(previous)*previous=0;return 0;}
        const auto field=parameters+layout.environment,size_field=parameters+layout.environment_size;
        memory.check(GuestAddress{field},layout.unit,Access::Write);
        memory.check(GuestAddress{size_field},2*layout.unit,Access::Write);
        const auto old=memory.load(GuestAddress{field},bits);
        const auto version=memory.load(GuestAddress{size_field+layout.unit},bits);
        if(!adopted){
            allocation=allocate_heap(memory,bytes.size());
            if(!allocation)return 8;
            memory.write(GuestAddress{allocation},bytes);
        }
        const auto pointer=adopted?adopted:allocation;
        auto capacity=static_cast<std::uint64_t>(bytes.size());
        if(const auto found=allocations_.find(pointer);found!=allocations_.end())capacity=found->second;
        else if(guest_heap_contains(pointer))capacity=guest_heap_block_size(memory,pointer);
        // 先驗證與準備全部內容，再以同一份區塊發布 PEB 與目前程序的環境表。
        memory.store(GuestAddress{field},bits,pointer);
        memory.store(GuestAddress{size_field},bits,capacity);
        memory.store(GuestAddress{size_field+layout.unit},bits,version+1);
        runtime_.environment=std::move(*environment);
        allocation=0;
        if(previous)*previous=old;
        else if(old && old!=pointer)(void)free_heap(memory,old,state);
        return 0;
    }catch(const MemoryFault&){
        if(allocation)(void)free_heap(memory,allocation,state);
        return 998;
    }catch(const std::bad_alloc&){
        if(allocation)(void)free_heap(memory,allocation,state);
        return 8;
    }
}
void WindowsServices::rebuild_crt_environment(GuestMemory& memory,const GuestState& state) {
    const auto& environment=runtime_.crt_environment;const unsigned unit=x86_?4:8;const auto pointers=(environment.size()+1)*unit;
    std::vector<std::uint8_t> bytes(pointers*2);std::vector<std::pair<std::uint64_t,std::uint64_t>> positions;
    for (const auto& [key,entry] : environment) {
        (void)key;auto text=entry.first+u"="+entry.second;const auto ansi=utf16_to_ansi(text);const auto wide=utf16_bytes(text);
        const auto narrow_offset=bytes.size();bytes.insert(bytes.end(),ansi.begin(),ansi.end());bytes.push_back(0);
        const auto wide_offset=bytes.size();bytes.insert(bytes.end(),wide.begin(),wide.end());positions.emplace_back(narrow_offset,wide_offset);
    }
    const auto base=allocate_heap(memory,bytes.size());if (!base) throw HostCallFault("CRT 環境變數配置失敗");
    for (std::size_t i=0;i<positions.size();++i) for (unsigned byte=0;byte<unit;++byte) {
        bytes[i*unit+byte]=static_cast<std::uint8_t>((base+positions[i].first)>>(byte*8));
        bytes[pointers+i*unit+byte]=static_cast<std::uint8_t>((base+positions[i].second)>>(byte*8));
    }
    decltype(runtime_.crt_environment_slots) slots;
    try{
        std::size_t index=0;
        for (const auto& item : environment) {
            const auto slot=base+unit*index++;
            slots.emplace(item.first,std::pair{slot,slot+pointers});
        }
        memory.write(GuestAddress{base},bytes);
        memory.store(GuestAddress{runtime_.environ_cell},x86_?32:64,base);
        memory.store(GuestAddress{runtime_.wenviron_cell},x86_?32:64,base+pointers);
        if(!runtime_.initial_environ){
            runtime_.initial_environ=base;runtime_.initial_wenviron=base+pointers;
            memory.store(GuestAddress{runtime_base_.value+112},x86_?32:64,base);
            memory.store(GuestAddress{runtime_base_.value+120},x86_?32:64,base+pointers);
        }
    }catch(...){(void)free_heap(memory,base,state);throw;}
    runtime_.crt_environment_slots=std::move(slots);
    if (runtime_.environment_allocation && runtime_.environment_allocation!=runtime_.initial_environ) free_heap(memory,runtime_.environment_allocation,state);
    runtime_.environment_allocation=base;
}
// CLI 啟動、Win32 及 CRT 共用同一份工作目錄；PEB 字串供 resident AOT 查詢使用。
// 緩衝區只在容量不足時成長，避免切換目錄逐次消耗程序 arena。
std::uint32_t WindowsServices::change_current_directory(GuestMemory& memory,std::u16string directory){
    auto published=directory;if(!published.empty() && published.back()!=u'\\')published+=u'\\';
    if(published.size()>32766)return 206;
    const auto bytes=utf16_bytes(published);
    const auto layout=detail::ProcessParameterLayout::for_x86(x86_);const auto bits=static_cast<std::uint8_t>(layout.unit*8);
    const auto parameters=runtime_.image.base?memory.load(GuestAddress{peb_base_.value+(x86_?0x10U:0x20U)},bits):0;
    std::uint64_t field=0,buffer=0,capacity=0;bool normalized=true;
    if(parameters){
        normalized=(memory.load(GuestAddress{parameters+8},32)&1U)!=0;
        field=parameters+layout.strings[0];memory.check(GuestAddress{field},layout.unit*2,Access::Write);
        capacity=memory.load(GuestAddress{field+2},16);buffer=memory.load(GuestAddress{field+layout.unit},bits);
        if(buffer && !normalized)buffer+=parameters;
        if(!buffer || capacity<bytes.size()){
            capacity=std::min<std::size_t>(65534,std::max<std::size_t>({520,bytes.size(),static_cast<std::size_t>(capacity)*2}));
            buffer=runtime_allocate(memory,{},capacity);
        }
        memory.check(GuestAddress{buffer},bytes.size(),Access::Write);
    }
    const auto error=filesystem_.set_current_directory(utf16_to_utf8(directory));if(error)return error;
    if(field){
        memory.write(GuestAddress{buffer},bytes);memory.store(GuestAddress{field},16,bytes.size()-2);
        memory.store(GuestAddress{field+2},16,capacity);memory.store(GuestAddress{field+layout.unit},bits,normalized?buffer:buffer-parameters);
    }
    runtime_.current_directory=std::move(directory);return 0;
}
void WindowsServices::discard_policy_thread(std::uint64_t thread){
    const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    for(auto it=policy_sections_.begin();it!=policy_sections_.end();){
        if(it->second.thread!=thread){++it;continue;}
        try{if(it->second.generation)(void)it->second.policy->release(thread,it->second.generation,now);}catch(...){}
        it=policy_sections_.erase(it);
    }
}
std::uint64_t WindowsServices::crt_environment_value(const GuestMemory& memory,std::u16string name,bool wide) const {
    const unsigned unit=x86_?4:8;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto table=memory.load(GuestAddress{wide?runtime_.wenviron_cell:runtime_.environ_cell},bits);
    if(!table)return 0;
    const auto key=environment_key(std::move(name));
    if(key.empty())return 0;
    // 指標表與項目均可由客體存取；索引僅加速查找，傳回的值永遠來自目前已發布的字串。
    const auto value_at=[&](std::uint64_t entry)->std::uint64_t{
        if(!entry)return 0;
        if(wide){
            const auto pair=read_utf16(memory,GuestAddress{entry},32767);
            const auto end=pair.find(u'=',pair.starts_with(u'=')?1:0);
            if(end!=pair.npos && environment_key(pair.substr(0,end))==key)return entry+(end+1)*2;
        }else{
            const auto pair=read_ansi(memory,entry,32767U*4U);
            const auto end=pair.find('=',pair.starts_with('=')?1:0);
            if(end!=pair.npos && environment_key(ansi_to_utf16_lossy(std::string_view(pair).substr(0,end)))==key)return entry+end+1;
        }
        return 0;
    };
    const auto published=runtime_.environment_allocation+(wide?(runtime_.crt_environment.size()+1)*unit:0);
    if(table==published){
        const auto found=runtime_.crt_environment_slots.find(key);
        if(found!=runtime_.crt_environment_slots.end()){
            const auto slot=wide?found->second.second:found->second.first;
            if(const auto value=value_at(memory.load(GuestAddress{slot},bits)))return value;
        }
    }
    for(std::size_t at=0;at<output_limit;at+=unit){
        const auto entry=memory.load(GuestAddress{table+at},bits);
        if(!entry)return 0;
        if(const auto value=value_at(entry))return value;
    }
    throw HostCallFault("CRT 環境指標表缺少終止項目");
}
std::optional<std::uint32_t> WindowsServices::invoke_environment(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    if(service.symbol.starts_with("Power") || service.symbol=="GetPwrCapabilities" || service.symbol=="SetThreadExecutionState" || service.symbol=="SetSystemPowerState" || service.symbol=="SetSuspendState" || service.symbol=="GetActivePwrScheme" || service.symbol=="EnumPwrSchemes" || service.symbol=="GetDevicePowerState")return invoke_power(state,memory,service);
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
#include "windows_process_parameters.inc"
#include "policy_handlers.inc"
#include "appcontainer_handlers.inc"
    const bool crt_snapshot = symbol == "__dcrt_get_wide_environment_from_os";
    const bool wide=crt_snapshot || symbol.back()=='W' || symbol.starts_with("_w");
    if(symbol=="EventRegister" || symbol=="EventUnregister" || symbol=="EventEnabled" || symbol=="EventProviderEnabled" || symbol=="EventWrite" || symbol=="EventWriteTransfer" || symbol=="EventWriteEx" ||
       symbol=="RegisterTraceGuidsA" || symbol=="RegisterTraceGuidsW" || symbol=="UnregisterTraceGuids" || symbol=="GetTraceEnableFlags" || symbol=="GetTraceEnableLevel" || symbol=="GetTraceLoggerHandle" || symbol=="TraceEvent" || symbol=="TraceMessage" || symbol=="TraceMessageVa")return invoke_etw_provider(state,memory,service);
    const auto text=[&](unsigned i){return wide?read_utf16(memory,GuestAddress{arg(i)}):ansi_to_utf16(read_ansi(memory,arg(i),32767));};
    const auto encode=[&](std::u16string_view value) {
        if (wide) return utf16_bytes(value);
        const auto ansi=utf16_to_ansi(value);std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());bytes.push_back(0);return bytes;
    };
    const auto replace_environment=[&](const GuestEnvironment& environment){
        try{return replace_process_environment(memory,state,encode_guest_environment(environment));}
        catch(const std::bad_alloc&){return 8U;}
        catch(const std::length_error&){return 8U;}
    };
    // 客體可見的邏輯處理器（數量、遮罩、編號）；排程狀態以 vCPU 槽位保存，於此換算（見 visible_processors.hpp）。
    const auto visible=visible_processors(runtime_.processor_count,x86_);
    const auto processor_mask=visible.mask();
    const auto current_processor=visible.number(state.processor_id);
    std::uint64_t result=0;
    if(symbol.starts_with("NeedCurrentDirectoryForExePath")){
        if(!arg(0)){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        result=executable_needs_current_directory(text(0));arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="GetProfileType"){
        // 虛擬使用者是本機設定檔：不是暫時（PT_TEMPORARY=1）、漫遊（PT_ROAMING=2）或強制（PT_MANDATORY=4）設定檔，旗標為 0。
        if(!arg(0)){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        try{memory.store(GuestAddress{arg(0)},32,0);}catch(const MemoryFault&){last_error_=998;arg.return_to(state,0);return std::nullopt;}
        arg.return_to(state,1);return std::nullopt;
    }
    if(symbol.starts_with("GetProfilesDirectory") || symbol.starts_with("GetDefaultUserProfileDirectory") || symbol.starts_with("GetAllUsersProfileDirectory") || symbol.starts_with("GetUserProfileDirectory")){
        const auto finish=[&](bool success,unsigned error=0){if(!success)last_error_=error;arg.return_to(state,success);return std::optional<std::uint32_t>{};};
        initialize_tokens();
        const bool user=symbol.starts_with("GetUserProfileDirectory");const auto buffer=arg(user?1:0),size=arg(user?2:1);std::uint64_t token_id=1;
        if(user){const auto handle=runtime_.token_handles.find(arg(0));if(handle==runtime_.token_handles.end())return finish(false,6);if(!(handle->second&8))return finish(false,5);token_id=runtime_.token_handle_objects.at(arg(0));}
        if(!size)return finish(false,87);
        try{
            const auto capacity=memory.load(GuestAddress{size},32);RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return finish(false,transaction.error);
            const auto kind=user?3U:symbol.starts_with("GetDefault")?1U:symbol.starts_with("GetAll")?2U:0U;
            const auto& token=runtime_.token_objects.at(token_id);
            const auto directory=profile_directory(runtime_.registry,utf8_to_utf16(token_user_sid_string(token_id)),kind,
                token.user.sid==runtime_.token_objects.at(1).user.sid || windows_session::console_user(token));if(directory.empty())return finish(false,2);
            const auto bytes=encode(directory);const auto count=bytes.size()/(wide?2U:1U);memory.store(GuestAddress{size},32,count);
            if(!buffer || capacity<count)return finish(false,122);memory.write(GuestAddress{buffer},bytes);return finish(true);
        }catch(const MemoryFault&){return finish(false,998);}catch(const std::invalid_argument&){return finish(false,13);}catch(const std::length_error&){return finish(false,206);}catch(const std::bad_alloc&){return finish(false,8);}
    }
    else if(symbol.starts_with("LoadUserProfile") || symbol=="UnloadUserProfile"){
        // LoadUserProfile(hToken, lpProfileInfo)：沙箱的使用者設定檔一直載入；PROFILEINFO.hProfile 為權杖使用者的 HKCU 根機碼（KEY_ALL_ACCESS）。
        // 權杖需 TOKEN_QUERY|TOKEN_IMPERSONATE|TOKEN_DUPLICATE；呼叫程序須持有 SeBackupPrivilege 與 SeRestorePrivilege。UnloadUserProfile 關閉該機碼。
        const auto finish=[&](bool success,unsigned error=0){if(!success)last_error_=error;arg.return_to(state,success);return std::optional<std::uint32_t>{};};
        initialize_tokens();
        const auto token=runtime_.token_handles.find(arg(0));if(token==runtime_.token_handles.end())return finish(false,6);
        auto& registry=runtime_.registry;
        if(symbol=="UnloadUserProfile"){
            const auto handle=registry.handles.find(arg(1));
            if(!arg(1) || handle==registry.handles.end())return finish(false,6);
            const auto root=registry_user_root(registry,token_user_sid_string(runtime_.token_handle_objects.at(arg(0))),token_user_sid_string(1));
            if(handle->second.path!=root)return finish(false,87);
            registry.handles.erase(handle);return finish(true);
        }
        if((token->second&0xeU)!=0xeU)return finish(false,5);
        const auto& process=runtime_.token_objects.at(1);if(!process.has_privilege(17) || !process.has_privilege(18))return finish(false,1314);
        const unsigned unit=x86_?4U:8U,size=x86_?32U:56U;const auto info=arg(1);
        try{
            if(!info || memory.load(GuestAddress{info},32)!=size || !memory.load(GuestAddress{info+8},static_cast<std::uint8_t>(unit*8)))return finish(false,87);
            memory.check(GuestAddress{info},size,Access::Write);
            if(registry.handles.size()>=4096)return finish(false,8);
            const auto root=registry_user_root(registry,token_user_sid_string(runtime_.token_handle_objects.at(arg(0))),token_user_sid_string(1));
            const auto handle=registry.next_handle++;registry.handles.emplace(handle,RegistryHandle{root,registry_security_access(root,0xf003fU),RegistryView::Native64,root});
            memory.store(GuestAddress{info+8+unit*5},static_cast<std::uint8_t>(unit*8),handle);return finish(true);
        }catch(const MemoryFault&){return finish(false,998);}
    }
    else if(symbol.starts_with("GetAppliedGPOList") || symbol.starts_with("FreeGPOList")){
        // 沙箱是獨立的虛擬電腦（不屬於網域），本機群組原則也沒有為任何用戶端延伸套用 GPO：GetAppliedGPOList 回傳空清單（*ppGPOList 為 NULL）。
        // pMachineName 必須是 NULL 或本機名稱 X64ARM；dwFlags 只接受 GPO_LIST_FLAG_MACHINE。FreeGPOList 收 NULL 為成功。
        if(symbol.starts_with("FreeGPOList")){
            const auto finish=[&](bool success,unsigned error=0){if(!success)last_error_=error;arg.return_to(state,success);return std::optional<std::uint32_t>{};};
            if(!arg(0))return finish(true);
            return finish(false,87);
        }
        const auto done=[&](std::uint32_t error){arg.return_to(state,error);return std::optional<std::uint32_t>{};};
        if(static_cast<std::uint32_t>(arg(0))&~1U || !arg(3) || !arg(4))return done(87);
        try{
            if(arg(1)){
                auto machine=symbol.ends_with('W')?read_utf16(memory,GuestAddress{arg(1)},260):ansi_to_utf16(read_ansi(memory,arg(1),260));
                if(machine.starts_with(u"\\"))machine.erase(0,2);
                for(auto& c:machine)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
                if(!machine.empty() && machine!=u"X64ARM")return done(53);
            }
            memory.check(GuestAddress{arg(4)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(4)},x86_?32:64,0);return done(0);
        }catch(const MemoryFault&){return done(998);}
    }
    else if(symbol=="CreateEnvironmentBlock" || symbol=="DestroyEnvironmentBlock" || symbol.starts_with("ExpandEnvironmentStringsForUser") || service.family=="internal-shell-env"){
        const auto finish=[&](bool success,unsigned error=0){if(!success)last_error_=error;arg.return_to(state,success);return std::optional<std::uint32_t>{};};
        if(symbol=="DestroyEnvironmentBlock"){const auto found=runtime_.environment_blocks.find(arg(0));if(found==runtime_.environment_blocks.end() || !found->second)return finish(false,87);if(!free_heap(memory,arg(0),state))return finish(false,87);runtime_.environment_blocks.erase(found);return finish(true);}
        const bool creating=symbol=="CreateEnvironmentBlock";const auto handle=arg(creating?1:0);bool user=handle!=0;
        if(creating){if(!arg(0))return finish(false,87);memory.store(GuestAddress{arg(0)},x86_?32:64,0);}
        const bool packing=service.family=="internal-shell-env";
        const auto pack_path=[&](const GuestEnvironment& environment){
            const auto capacity=static_cast<std::int32_t>(arg(3));
            if(!arg(1) || !arg(2) || capacity<=0){
                if(!arg(1) && arg(2) && capacity>0)memory.store(GuestAddress{arg(2)},wide?16:8,0);
                return false;
            }
            const auto path=text(1);
            // 依 Shell 的優先順序選擇第一個能容納的前綴；A 版容量以位元組計算。
            for(const auto variable:{u"APPDATA",u"USERPROFILE",u"ALLUSERSPROFILE",u"ProgramFiles",u"SystemRoot",u"SystemDrive"}){
                const auto entry=environment.find(environment_key(variable));
                if(entry==environment.end())continue;
                const auto& prefix=entry->second.second;
                if(prefix.empty() || prefix.size()>path.size())continue;
                if(!std::equal(prefix.begin(),prefix.end(),path.begin(),[](char16_t a,char16_t b){
                    return unicode_case_unit(a,false)==unicode_case_unit(b,false);
                }))continue;
                const auto prefix_units=wide?prefix.size():utf16_to_ansi(prefix).size();
                if(prefix_units>=260 || prefix_units>=static_cast<unsigned>(capacity))continue;
                const auto packed=encode(u"%"+std::u16string(variable)+u"%"+path.substr(prefix.size()));
                if(packed.size()/(wide?2U:1U)>static_cast<unsigned>(capacity))continue;
                memory.write(GuestAddress{arg(2)},packed);
                return true;
            }
            return false;
        };
        if(packing && (!handle || !arg(1) || !arg(2))){
            try{arg.return_to(state,pack_path(runtime_.environment));return std::nullopt;}
            catch(const std::invalid_argument&){return finish(false,13);}
        }
        std::uint64_t user_token=0;
        if(user){
            const auto access=runtime_.token_handles.find(handle);
            if(access==runtime_.token_handles.end())return finish(false,6);
            user_token=runtime_.token_handle_objects.at(handle);
            const auto& token=runtime_.token_objects.at(user_token);
            const auto& primary=runtime_.token_objects.at(1);
            const auto required=token.type==1?10U:8U;
            if((access->second&required)!=required)return finish(false,5);
            if(token.user.sid!=primary.user.sid &&
               !(windows_session::unrestricted_system_service(primary) && windows_session::console_user(token)))
                return finish(false,50);
        }
        try{
            GuestEnvironment values=creating && static_cast<std::uint32_t>(arg(2))?runtime_.environment:GuestEnvironment{};
            for(const auto& [key,value]:guest_default_environment(user))values[key]=value;
            detail::add_processor_environment(values,x86_,visible_processors(runtime_.processor_count,x86_).count());
            const auto expand=[&](std::u16string_view source,const GuestEnvironment& environment){std::u16string output;for(std::size_t at=0;at<source.size();){if(source[at]!=u'%'){output.push_back(source[at++]);continue;}const auto end=source.find(u'%',at+1);if(end==source.npos){output.append(source.substr(at));break;}const auto found=environment.find(environment_key(std::u16string(source.substr(at+1,end-at-1))));output.append(found==environment.end()?source.substr(at,end-at+1):std::u16string_view(found->second.second));at=end+1;if(output.size()>32767)throw std::length_error("環境變數過長");}return output;};
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return finish(false,transaction.error);
            if(user){
                const auto profile=profile_directory(runtime_.registry,utf8_to_utf16(token_user_sid_string(user_token)),3,true);if(profile.empty())return finish(false,2);
                for(const auto& [key,suffix]:std::array{std::pair{u"USERPROFILE",u""},std::pair{u"APPDATA",u"\\AppData\\Roaming"},std::pair{u"LOCALAPPDATA",u"\\AppData\\Local"},std::pair{u"TEMP",u"\\AppData\\Local\\Temp"},std::pair{u"TMP",u"\\AppData\\Local\\Temp"}})values[key]={key,profile+suffix};
            }
            const auto merge=[&](std::u16string path,bool append_path){
                const auto found=runtime_.registry.keys.find(path);if(found==runtime_.registry.keys.end())return;
                GuestEnvironment expanding;
                for(const auto& [key,value]:found->second){if((value.type!=1 && value.type!=2) || key.empty() || key.find(u'=')!=key.npos || value.bytes.size()%2)continue;std::u16string content;for(std::size_t at=0;at+1<value.bytes.size();at+=2){const auto c=static_cast<char16_t>(value.bytes[at]|(static_cast<unsigned>(value.bytes[at+1])<<8));if(!c)break;content.push_back(c);}if(content.size()>32767)throw std::length_error("環境變數過長");const auto name=value.display_name.empty()?key:value.display_name,canonical=environment_key(name);
                    if(value.type==2){expanding[canonical]={name,std::move(content)};}
                    else {if(append_path && canonical==u"PATH" && values.contains(canonical) && !values[canonical].second.empty() && !content.empty())content=values[canonical].second+u";"+content;values[canonical]={name,std::move(content)};}}
                std::map<std::u16string,std::u16string> resolved;std::set<std::u16string> active;
                std::function<std::u16string(const std::u16string&)> resolve;
                resolve=[&](const std::u16string& key)->std::u16string{
                    if(resolved.contains(key))return resolved.at(key);const auto pending=expanding.find(key);
                    if(pending==expanding.end() || active.contains(key)){const auto existing=values.find(key);return existing==values.end()?u"%"+key+u"%":existing->second.second;}
                    if(active.size()>=32)throw std::length_error("環境展開巢狀過深");active.insert(key);const auto& raw=pending->second.second;std::u16string content;
                    for(std::size_t at=0;at<raw.size();){if(raw[at]!=u'%'){content.push_back(raw[at++]);continue;}const auto end=raw.find(u'%',at+1);if(end==raw.npos){content.append(raw.substr(at));break;}const auto reference=environment_key(raw.substr(at+1,end-at-1));if(!values.contains(reference) && !expanding.contains(reference))content.append(raw.substr(at,end-at+1));else content+=resolve(reference);at=end+1;if(content.size()>32767)throw std::length_error("環境變數過長");}
                    active.erase(key);resolved[key]=content;return content;
                };
                for(const auto& [key,value]:expanding){(void)value;(void)resolve(key);}
                for(const auto& [key,value]:expanding){auto content=resolved.at(key);if(append_path && key==u"PATH" && values.contains(key) && !values[key].second.empty() && !content.empty())content=values[key].second+u";"+content;values[key]={value.first,std::move(content)};}

            };
            merge(std::u16string(1,2)+u"\\system\\currentcontrolset\\control\\session manager\\environment",false);
            if(user){merge(std::u16string(1,1)+u"\\environment",true);merge(std::u16string(1,1)+u"\\volatile environment",false);}
            if(packing){arg.return_to(state,pack_path(values));return std::nullopt;}
            if(!creating){if(!arg(1) || !arg(2))return finish(false,87);const auto source=wide?read_utf16(memory,GuestAddress{arg(1)}):ansi_to_utf16(read_ansi(memory,arg(1),32767));const auto expanded=expand(source,values);const auto bytes=wide?utf16_bytes(expanded):encode(expanded);const auto count=static_cast<std::uint32_t>(arg(3));if(bytes.size()>(wide?static_cast<std::uint64_t>(count)*2:count))return finish(false,122);memory.write(GuestAddress{arg(2)},bytes);return finish(true);}
            if(runtime_.environment_blocks.size()>=4096)return finish(false,8);std::vector<std::uint8_t> bytes;for(const auto& [key,value]:values){(void)key;const auto entry=utf16_bytes(value.first+u"="+value.second);if(entry.size()>output_limit-bytes.size())return finish(false,8);bytes.insert(bytes.end(),entry.begin(),entry.end());}bytes.push_back(0);bytes.push_back(0);if(values.empty()){bytes.push_back(0);bytes.push_back(0);}const auto pointer=allocate_heap(memory,bytes.size());if(!pointer)return finish(false,8);
            try{memory.write(GuestAddress{pointer},bytes);runtime_.environment_blocks.emplace(pointer,true);memory.store(GuestAddress{arg(0)},x86_?32:64,pointer);}catch(...){runtime_.environment_blocks.erase(pointer);(void)free_heap(memory,pointer,state);throw;}return finish(true);
        }catch(const std::bad_alloc&){return finish(false,8);}catch(const std::invalid_argument&){return finish(false,13);}catch(const std::length_error&){return finish(false,203);}
    }
    else if(symbol=="WTSGetActiveConsoleSessionId")result=windows_session::console;
    else if(symbol=="WTSRegisterSessionNotification" || symbol=="WTSUnRegisterSessionNotification"){
        const auto window=gui_.windows.find(arg(0));
        if(window==gui_.windows.end())last_error_=1400;
        else {
            auto& subscription=window->second.session_notification;
            if(symbol=="WTSUnRegisterSessionNotification"){
                if(!subscription)last_error_=1168;
                else {if(!--subscription->second)subscription.reset();result=1;}
            }else if(subscription){
                if(subscription->second==UINT32_MAX)last_error_=8;else {++subscription->second;result=1;}
            }else if(static_cast<std::uint32_t>(arg(1))>1)last_error_=87;
            else {
                // 客體目前只有固定、連線中的本機 console session 1；註冊不合成狀態轉換。
                subscription=std::pair{static_cast<std::uint32_t>(arg(1)),1U};result=1;
            }
        }
    }
    else if(symbol=="WTSFreeMemory"){
        if(arg(0)){if(!runtime_.wts_allocations.contains(arg(0)) || !free_heap(memory,arg(0),state))last_error_=87;else {runtime_.wts_allocations.erase(arg(0));runtime_.wts_allocation_classes.erase(arg(0));}}
    }else if(symbol.starts_with("WTSQuerySessionInformation")){
        if(!arg(3) || !arg(4))last_error_=87;
        else{
            memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
            memory.store(GuestAddress{arg(3)},x86_?32:64,0);memory.store(GuestAddress{arg(4)},32,0);
            initialize_tokens();
            const auto requested=static_cast<std::uint32_t>(arg(1)),info=static_cast<std::uint32_t>(arg(2));
            const auto session=requested==UINT32_MAX?runtime_.token_objects.at(1).session:requested;
            const bool console=session==windows_session::console;
            if(arg(0) && !runtime_.wts_servers.contains(arg(0)))last_error_=6;
            else if(!console && session!=windows_session::services)last_error_=7022;
            else{
                std::vector<std::uint8_t> bytes;
                if(info==4)bytes={static_cast<std::uint8_t>(session),0,0,0};
                else if(info==5 || info==7)bytes=encode(console?(info==5?u"user":u"X64ARM"):u"");
                else if(info==6)bytes=encode(console?u"Console":u"Services");
                else if(info==8)bytes={static_cast<std::uint8_t>(console?0:4),0,0,0};
                else if(info==29)bytes={0,0,0,0}; // 本機 console／服務，沒有 RDP 連線。
                else if(info==16)bytes={0,0};
                else last_error_=info>31?87:50;
                if(!bytes.empty()){
                    const auto buffer=allocate_heap(memory,bytes.size());
                    if(!buffer)last_error_=8;
                    else{memory.write(GuestAddress{buffer},bytes);runtime_.wts_allocations.insert(buffer);
                        memory.store(GuestAddress{arg(3)},x86_?32:64,buffer);memory.store(GuestAddress{arg(4)},32,bytes.size());result=1;}
                }
            }
        }
    }else if(symbol=="RegisterGPNotification" || symbol=="UnregisterGPNotification"){
        const auto event=runtime_.wait_objects.find(arg(0));
        if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)last_error_=6;
        else if(!(event->second.access&2))last_error_=5;
        else last_error_=50; // 此虛擬系統尚無 Group Policy 套用服務，不能假註冊通知。
    }else if(symbol=="GetSystemPowerStatus"){
        if(!arg(0))last_error_=87;
        else {
            if(!runtime_.network.external_io)throw HostCallFault("原生電源狀態不支援 deterministic compare");
            memory.check(GuestAddress{arg(0)},12,Access::Write);
            if(const auto power=native_power_status()){memory.write(GuestAddress{arg(0)},*power);result=1;}else last_error_=50;
        }
    }else if(symbol=="NtQuerySystemInformation" || symbol=="NtWow64GetNativeSystemInformation" || symbol=="RtlGetNativeSystemInformation") {
        // 系統 handle 清單要等其他程序回覆：只停駐呼叫者，到齊後重新執行這個呼叫（windows_process.cpp）。
        const auto kind=static_cast<std::uint32_t>(arg(0));const bool handle_list=(kind==16 || kind==64) && symbol=="NtQuerySystemInformation";
        if(handle_list && park_system_handle_snapshot(state,memory))return std::nullopt;
        // 在取用回覆之前就失敗（權限不足、緩衝區無效或故障）時，到齊的清單不可留給同一執行緒的下一次查詢。
        struct Discard {std::map<std::uint64_t,std::shared_ptr<detail::RemoteSnapshotWait>>* waits;std::uint64_t thread;
            ~Discard(){if(waits)waits->erase(thread);}} discard{handle_list?&remote_snapshot_waits_:nullptr,threads_.current};
        result=query_system_information(memory,static_cast<std::uint32_t>(arg(0)),arg(1),static_cast<std::uint32_t>(arg(2)),arg(3),
                                        x86_ && symbol!="NtQuerySystemInformation");
    } else if(symbol=="RegisterTraceGuidsA" || symbol=="RegisterTraceGuidsW") {
        const auto count=static_cast<std::uint32_t>(arg(3));const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;
        if(!arg(0) || !arg(2) || !arg(7) || (count && !arg(4)) || arg(5) || arg(6) || count>1024)result=87;
        else if(runtime_.event_providers.size()>=1024)result=8;
        else {
            memory.check(GuestAddress{arg(7)},8,Access::Write);
            EventProviderRegistration registration;memory.read(GuestAddress{arg(2)},registration.id);
            registration.classic=true;registration.callback=arg(0);registration.context=arg(1);
            if(count)memory.check(GuestAddress{arg(4)},static_cast<std::size_t>(count)*unit*2,Access::Write);
            for(std::uint32_t i=0;i<count;++i){
                const auto guid=memory.load(GuestAddress{arg(4)+i*unit*2},bits);
                if(!guid){result=87;break;}
                std::array<std::uint8_t,16> id{};memory.read(GuestAddress{guid},id);registration.trace_classes.emplace_back(0,id);
            }
            if(!result){
                const auto handle=runtime_.next_event_provider++;
                for(std::uint32_t i=0;i<count;++i){registration.trace_classes[i].first=runtime_.next_event_provider++;memory.store(GuestAddress{arg(4)+i*unit*2+unit},bits,registration.trace_classes[i].first);}
                runtime_.event_providers.emplace(handle,std::move(registration));
                memory.store(GuestAddress{arg(7)},64,handle);
            }
        }
    } else if(symbol=="GetTraceEnableFlags" || symbol=="GetTraceEnableLevel" || symbol=="GetTraceLoggerHandle" || symbol=="TraceEvent") {
        // 尚無啟用的 classic ETW session；provider registration handle 不是 logger handle。
        if(symbol=="TraceEvent")result=6;
        else {last_error_=6;result=symbol=="GetTraceLoggerHandle"?UINT64_MAX:0;}
    } else if(symbol=="EventRegister") {
        if(!arg(3))result=87;
        else {
            memory.check(GuestAddress{arg(3)},8,Access::Write);
            if(!arg(0))result=87;
            else if(runtime_.event_providers.size()>=1024)result=8;
            else {
                EventProviderRegistration registration;memory.read(GuestAddress{arg(0)},registration.id);
                registration.callback=arg(1);registration.context=arg(2);
                const auto handle=runtime_.next_event_provider++;
                runtime_.event_providers.emplace(handle,std::move(registration));
                memory.store(GuestAddress{arg(3)},64,handle);
            }
            if(result)memory.store(GuestAddress{arg(3)},64,0);
        }
    } else if(symbol=="EventUnregister" || symbol=="UnregisterTraceGuids") {
        const auto found=runtime_.event_providers.find(arg(0));
        if(!arg(0) && symbol=="EventUnregister")result=0;
        else if(found==runtime_.event_providers.end() || found->second.classic!=(symbol=="UnregisterTraceGuids"))result=6;
        else runtime_.event_providers.erase(found);
    } else if(symbol=="EventEnabled" || symbol=="EventProviderEnabled") {
        // 沒有啟用的 ETW session；註冊 provider 不等於開啟事件收集。
        result=0;
    } else if(symbol=="EventWrite" || symbol=="EventWriteTransfer") {
        // Windows 允許零 handle 與未啟用 provider；此時不用解參照 payload。
        if(arg(0) && (!runtime_.event_providers.contains(arg(0)) || runtime_.event_providers.at(arg(0)).classic))result=6;
    } else if(symbol=="EventSetInformation") {
        const auto found=runtime_.event_providers.find(arg(0));
        if(found==runtime_.event_providers.end() || found->second.classic)result=6;
        else if(static_cast<std::uint32_t>(arg(1))==3) {
            if(!arg(2) || static_cast<std::uint32_t>(arg(3))!=1)result=87;
            else found->second.use_descriptor_type=memory.load(GuestAddress{arg(2)},8)!=0;
        } else if(static_cast<std::uint32_t>(arg(1))!=2)result=50;
        else {
            const auto size=static_cast<std::uint32_t>(arg(3));
            if(!arg(2) || size<3 || size>65535 || memory.load(GuestAddress{arg(2)},16)!=size)result=87;
            else {
                std::vector<std::uint8_t> traits(size);memory.read(GuestAddress{arg(2)},traits);
                const auto end=std::find(traits.begin()+2,traits.end(),0);
                if(end==traits.end())result=87;
                else {
                    auto cursor=static_cast<std::size_t>(end-traits.begin())+1;
                    while(cursor<traits.size()) {
                        if(traits.size()-cursor<3){result=87;break;}
                        const auto extent=std::size_t{traits[cursor]}|(std::size_t{traits[cursor+1]}<<8);
                        if(extent<3 || extent>traits.size()-cursor){result=87;break;}cursor+=extent;
                    }
                    if(!result){found->second.traits=std::move(traits);found->second.use_descriptor_type=true;}
                }
            }
        }
    } else if(symbol=="GetProcessGroupAffinity") {
        const auto handle=arg(0);const auto found=runtime_.process_thread_handles.find(handle);
        if(handle!=(x86_?UINT32_MAX:UINT64_MAX) && (found==runtime_.process_thread_handles.end() || found->second.first!=(x86_?UINT32_MAX:UINT64_MAX)))last_error_=6;
        else if(!arg(1))last_error_=87;
        else {const auto capacity=memory.load(GuestAddress{arg(1)},16);memory.check(GuestAddress{arg(1)},2,Access::Write);
            if(!capacity){memory.store(GuestAddress{arg(1)},16,1);last_error_=122;}
            else if(!arg(2))last_error_=87;
            else {memory.store(GuestAddress{arg(2)},16,0);memory.store(GuestAddress{arg(1)},16,1);result=1;}
        }
    } else if(symbol=="SetProcessGroupAffinity") {
        // (hProcess, GROUP_AFFINITY*, PreviousGroupAffinity*)：只有處理器群組 0；保留欄位須為 0、遮罩非空，沿用 SetProcessAffinityMask 的檢查與套用。
        const unsigned unit=x86_?4:8;const std::uint8_t width=x86_?32:64;
        if(!arg(1))last_error_=87;
        else {
            memory.check(GuestAddress{arg(1)},unit+8,Access::Read);const auto mask=memory.load(GuestAddress{arg(1)},width);bool reserved=memory.load(GuestAddress{arg(1)+unit},16)!=0;
            for(unsigned i=0;i<3;++i)if(memory.load(GuestAddress{arg(1)+unit+2+i*2},16))reserved=true;
            if(reserved || !mask)last_error_=87;
            else {
                GuestScratch block(*this,memory,state);const auto masks=block.allocate(unit*2);
                if(!masks)last_error_=8;
                else if(nested_service(state,memory,"kernel32.dll","GetProcessAffinityMask",{arg(0),masks,masks+unit})&UINT32_MAX){
                    const auto previous=memory.load(GuestAddress{masks},width);
                    if(arg(2))memory.check(GuestAddress{arg(2)},unit+8,Access::Write);
                    if(nested_service(state,memory,"kernel32.dll","SetProcessAffinityMask",{arg(0),mask})&UINT32_MAX){
                        if(arg(2)){memory.write(GuestAddress{arg(2)},std::vector<std::uint8_t>(unit+8));memory.store(GuestAddress{arg(2)},width,previous);}
                        result=1;
                    }
                }
            }
        }
    } else if(symbol=="DeriveCapabilitySidsFromName") {
        // (CapName, CapabilityGroupSids**, CapabilityGroupSidCount*, CapabilitySids**, CapabilitySidCount*)：陣列與每個 SID 都以 LocalAlloc 配置，呼叫端以 LocalFree 釋放。
        const unsigned unit=x86_?4:8;const std::uint8_t width=x86_?32:64;
        if(!arg(0) || !arg(1) || !arg(2) || !arg(3) || !arg(4))last_error_=87;
        else {
            const auto sids=appcontainer::capability_sids(read_utf16(memory,GuestAddress{arg(0)},32768));std::vector<std::uint64_t> allocated;
            const auto alloc=[&](std::size_t size){const auto value=nested_service(state,memory,"kernel32.dll","LocalAlloc",{0x40,size});return x86_?value&UINT32_MAX:value;};
            const auto publish=[&](const std::vector<std::vector<std::uint8_t>>& list,std::uint64_t array_out,std::uint64_t count_out){
                const auto array=alloc(list.size()*unit);if(!array)return false;allocated.push_back(array);
                for(std::size_t i=0;i<list.size();++i){const auto sid=alloc(list[i].size());if(!sid)return false;allocated.push_back(sid);memory.write(GuestAddress{sid},list[i]);memory.store(GuestAddress{array+i*unit},width,sid);}
                memory.store(GuestAddress{array_out},width,array);memory.store(GuestAddress{count_out},32,list.size());return true;};
            if(publish(sids.groups,arg(1),arg(2)) && publish(sids.capabilities,arg(3),arg(4)))result=1;
            else {for(const auto block:allocated)(void)nested_service(state,memory,"kernel32.dll","LocalFree",{block});
                for(const auto out:{arg(1),arg(3)})memory.store(GuestAddress{out},width,0);for(const auto out:{arg(2),arg(4)})memory.store(GuestAddress{out},32,0);last_error_=8;}
        }
    } else if(symbol=="IsSystemResumeAutomatic") {
        // 沙箱不會進入睡眠，也就沒有由喚醒計時器自動恢復、尚未有使用者輸入的狀態。
        result=0;
    } else if(symbol=="SetTermsrvAppInstallMode" || symbol=="TermsrvAppInstallMode") {
        // 遠端桌面服務的「安裝模式」：本程序內的旗標，TermsrvAppInstallMode 回傳目前值。
        if(symbol=="SetTermsrvAppInstallMode"){terminal_install_mode_=static_cast<std::uint32_t>(arg(0))!=0;result=1;}else result=terminal_install_mode_?1U:0U;
    } else if(symbol=="SetThreadGroupAffinity" || symbol=="GetThreadGroupAffinity") {
        const bool setting=symbol.starts_with("Set");const auto id=thread_id(arg(0));
        const unsigned unit=x86_?4:8;const std::uint8_t width=x86_?32:64;
        if(!id)last_error_=6;
        else if(!(thread_access(arg(0))&(setting?0x420U:0x840U)))last_error_=5;
        else if(!arg(1))last_error_=87;
        else {
            auto& thread=threads_.items.at(id);const auto previous=visible.expand(thread.affinity&runtime_.process_affinity);auto selected=thread.affinity;bool valid=true;
            if(setting){memory.check(GuestAddress{arg(1)},unit+8,Access::Read);const auto requested=memory.load(GuestAddress{arg(1)},width);
                valid=requested && !(requested&~visible.expand(runtime_.process_affinity)) && memory.load(GuestAddress{arg(1)+unit},64)==0;selected=visible.fold(requested);}
            if(!valid)last_error_=87;
            else {
                const auto output=arg(setting?2:1);
                if(output){memory.write(GuestAddress{output},std::vector<std::uint8_t>(unit+8));memory.store(GuestAddress{output},width,previous);}
                if(setting){thread.affinity=selected;if(id==threads_.current && !(selected&(UINT64_C(1)<<state.processor_id)))state.processor_id=static_cast<std::uint32_t>(std::countr_zero(selected));}
                result=1;
            }
        }
    } else if(symbol.find("Ums")!=std::string_view::npos) {
        // 使用者模式排程（UMS）：Windows 11 起系統不再支援，所有入口保留匯出但以 ERROR_NOT_SUPPORTED 失敗（指標型回傳 NULL）。
        // 並行執行階段（ConcRT）啟動時要求整組入口都能解析，實際排程走一般執行緒；這裡採同樣的「不支援」語義，不建立 UMS 物件。
        last_error_=50;
    } else if(symbol=="NdisGetProcessorInformation" || symbol=="NdisGetProcessorInformationEx"){
        const bool extended=symbol.ends_with("Ex");
        result=ndis_processor::topology(memory,x86_,visible.count(),arg(extended?1:0),extended?arg(2):0,extended,visible.slots);
    } else if(symbol=="NdisCurrentGroupAndProcessor"){
        result=current_processor<<16;
    } else if(symbol=="NdisProcessorNumberToIndex"){
        const auto number=static_cast<std::uint32_t>(arg(0));
        const auto index=(number>>16)&0xffU;
        result=!(number&0xffffU) && index<visible.count()?index:UINT32_MAX;
    } else if(symbol=="KeQueryActiveProcessorCount"){
        if(arg(0))memory.store(GuestAddress{arg(0)},x86_?32:64,processor_mask);
        result=visible.count();
    } else if(symbol=="KeQueryActiveProcessors")result=processor_mask;
    else if(symbol=="KeQueryGroupAffinity")result=static_cast<std::uint16_t>(arg(0))==0 ? processor_mask : 0;
    else if(symbol=="KeQueryMaximumProcessorCount")result=visible.count();
    else if(symbol=="KeGetCurrentProcessorNumberEx"){
        if(arg(0))memory.store(GuestAddress{arg(0)},32,current_processor<<16);
        result=current_processor;
    } else if(symbol=="KeGetProcessorNumberFromIndex"){
        const auto index=static_cast<std::uint32_t>(arg(0));
        if(index>=visible.count())result=0xc000000dU;
        else memory.store(GuestAddress{arg(1)},32,index<<16);
    } else if(symbol=="KeGetProcessorIndexFromNumber"){
        const auto id=memory.load(GuestAddress{arg(0)},32);
        const auto index=(id>>16)&0xffU;
        result=!(id&0xffffU) && index<visible.count() ? index : UINT32_MAX;
    } else if(symbol=="ExIsProcessorFeaturePresent" || symbol=="NtWow64IsProcessorFeaturePresent")
        result=windows_processor_feature(static_cast<std::uint32_t>(arg(0)),x86_);
    else if(symbol=="KeGetRecommendedSharedDataAlignment")result=X64ARM_PROCESSOR_CACHE_ALIGNMENT;
    else if(symbol=="GetActiveProcessorGroupCount" || symbol=="GetMaximumProcessorGroupCount" || symbol=="KeQueryActiveGroupCount")result=1;
    else if(symbol=="GetActiveProcessorCount" || symbol=="GetMaximumProcessorCount" || symbol=="KeQueryActiveProcessorCountEx"){
        const auto group=static_cast<std::uint16_t>(arg(0));if(group==0 || group==65535)result=visible.count();else if(symbol!="KeQueryActiveProcessorCountEx")last_error_=87;
    } else if(symbol=="GetCurrentProcessorNumberEx") {
        memory.store(GuestAddress{arg(0)},32,current_processor<<16);
    } else if(symbol=="GetCurrentProcessorNumber" || symbol=="KeGetCurrentProcessorNumber")result=current_processor;
    else if(symbol=="GetPhysicallyInstalledSystemMemory"){
        if(!arg(0))last_error_=87;else if(!runtime_.network.external_io)last_error_=50;
        else {const auto snapshot=native_system_performance();if(snapshot.error)last_error_=snapshot.error;
            else {memory.store(GuestAddress{arg(0)},64,snapshot.pages[3]*snapshot.pages[9]/1024);result=1;}}
    }
    else if(symbol=="GetNumaHighestNodeNumber") {
        if(!arg(0))last_error_=87;
        else {memory.store(GuestAddress{arg(0)},32,0);result=1;}
    }
    else if(symbol=="GetNumaNodeProcessorMask" || symbol=="GetNumaNodeProcessorMaskEx" ||
            symbol=="GetNumaAvailableMemoryNode" || symbol=="GetNumaAvailableMemoryNodeEx") {
        const auto node=symbol.ends_with("Ex")?static_cast<std::uint16_t>(arg(0)):static_cast<std::uint8_t>(arg(0));
        if(node || !arg(1))last_error_=87;
        else {
            if(symbol=="GetNumaNodeProcessorMaskEx") {
                memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(x86_?12:16));
                memory.store(GuestAddress{arg(1)},x86_?32:64,processor_mask);
                result=1;
            } else if(symbol=="GetNumaNodeProcessorMask"){memory.store(GuestAddress{arg(1)},64,processor_mask);result=1;}
            else if(!runtime_.network.external_io)last_error_=50;
            else {const auto snapshot=native_system_performance();if(snapshot.error)last_error_=snapshot.error;
                else {memory.store(GuestAddress{arg(1)},64,snapshot.pages[4]*snapshot.pages[9]);result=1;}}
        }
    }
    else if(symbol=="GetProcessDefaultCpuSets" || symbol=="SetProcessDefaultCpuSets" || symbol=="GetThreadSelectedCpuSets" || symbol=="SetThreadSelectedCpuSets") {
        const bool for_thread=symbol.find("Thread")!=std::string_view::npos,setting=symbol.starts_with("Set");
        std::vector<std::uint32_t>* selected=nullptr;
        if(for_thread){if(const auto id=thread_id(arg(0)))selected=&thread_cpu_sets_[id];else last_error_=6;}
        else if(current_process_handle(arg(0)))selected=&process_cpu_sets_;else last_error_=6;
        if(selected){
            const auto count=static_cast<std::uint32_t>(arg(2));
            if(setting){
                // 0 個 ID 清除選取；每個 ID 都必須是 GetSystemCpuSetInformation 回報的 CPU set。
                if(count && !arg(1))last_error_=87;
                else if(count>4096)last_error_=87;
                else{
                    std::vector<std::uint32_t> ids(count);bool valid=true;
                    for(unsigned i=0;i<count;++i){ids[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+i*4},32));valid=valid && ids[i]>=0x100 && ids[i]<0x100+visible.count();}
                    if(!valid)last_error_=87;else {*selected=std::move(ids);result=1;}
                }
            }else if(!arg(3))last_error_=87;
            else{
                const auto required=static_cast<std::uint32_t>(selected->size());memory.check(GuestAddress{arg(3)},4,Access::Write);memory.store(GuestAddress{arg(3)},32,required);
                if(count<required || (required && !arg(1)))last_error_=122;
                else{for(unsigned i=0;i<required;++i)memory.store(GuestAddress{arg(1)+i*4},32,(*selected)[i]);result=1;}
            }
        }
    }
    else if(symbol=="GetSystemCpuSetInformation") {
        const auto process=arg(3);const bool self=process==(x86_?UINT32_MAX:UINT64_MAX);
        if(!arg(2) || static_cast<std::uint32_t>(arg(4)))last_error_=87;
        else if(process && !self)last_error_=6;
        else {
            const auto size=visible.count()*32U;memory.store(GuestAddress{arg(2)},32,size);
            if(!arg(0) || static_cast<std::uint32_t>(arg(1))<size)last_error_=122;
            else {
                memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(size));
                // SYSTEM_CPU_SET_INFORMATION：Id 0x100＋b、LogicalProcessorIndex b、CoreIndex 為所屬核心（同核心的 SMT 執行緒相同）。
                for(unsigned cpu=0;cpu<visible.count();++cpu){const auto entry=arg(0)+cpu*32;
                    memory.store(GuestAddress{entry},32,32);memory.store(GuestAddress{entry+8},32,0x100+cpu);
                    memory.store(GuestAddress{entry+14},8,cpu);memory.store(GuestAddress{entry+15},8,visible.slot(cpu));
                }result=1;
            }
        }
    }
    else if (symbol=="GetLogicalProcessorInformationEx" || symbol=="GetLogicalProcessorInformation") {
        const bool legacy=symbol=="GetLogicalProcessorInformation";
        const auto relation=legacy?0xffffU:static_cast<std::uint32_t>(arg(0));
        const auto output=arg(legacy?0:1),length=arg(legacy?1:2);
        if(!length || (relation>7 && relation!=0xffff))last_error_=87;
        else {
            const auto bytes=processor_relationships(relation,visible.count(),x86_,legacy,visible.slots);
            const auto capacity=memory.load(GuestAddress{length},32);
            memory.check(GuestAddress{length},4,Access::Write);
            if(!output || capacity<bytes.size()) {memory.store(GuestAddress{length},32,bytes.size());last_error_=122;}
            else {
                memory.check(GuestAddress{output},bytes.size(),Access::Write);
                memory.write(GuestAddress{output},bytes);memory.store(GuestAddress{length},32,bytes.size());result=1;
            }
        }
    } else if(symbol=="DsRoleGetPrimaryDomainInformation"){
        if(!arg(2))result=87;
        else {
            memory.store(GuestAddress{arg(2)},x86_?32:64,0);
            auto server=arg(0)?environment_key(read_utf16(memory,GuestAddress{arg(0)})):std::u16string{};
            if(server.starts_with(u"\\\\"))server.erase(0,2);
            const auto level=static_cast<std::uint32_t>(arg(1));
            if(!server.empty() && server!=virtual_domain.computer)result=53;
            else if(level<1 || level>3)result=87;
            else {
                // DSROLE_PRIMARY_DOMAIN_INFO_BASIC {MachineRole, Flags, DomainNameFlat, DomainNameDns, DomainForestName, DomainGuid}：工作群組為
                // DsRole_RoleStandaloneWorkstation（0），DomainNameFlat 為工作群組名稱；LSA 主要網域有 SID 時為 DsRole_RoleMemberWorkstation（1），
                // DNS 網域與樹系名稱、網域 GUID 取自 LSA 的 DNS 網域原則（PolicyDnsDomainInformation），沒有設定時為 NULL；GUID 非零時 Flags 含
                // DSROLE_PRIMARY_DOMAIN_GUID_PRESENT（0x01000000）。
                primary_domain::Info domain;
                if(level==1)if(const auto error=primary_domain::read(runtime_.registry,registry_file_,&registry_store_cache_,domain))result=error;
                const auto structure=level==1?(x86_?36U:48U):level==2?8U:4U;const unsigned unit=x86_?4U:8U;
                std::vector<std::pair<unsigned,std::vector<std::uint8_t>>> strings; // (指標欄位位移, UTF-16 內容)
                bool guid_present=false;
                if(level==1){
                    strings.emplace_back(8U,utf16_bytes(domain.name));
                    if(domain.member()){
                        if(!domain.dns_domain.empty())strings.emplace_back(8U+unit,utf16_bytes(domain.dns_domain));
                        if(!domain.dns_forest.empty())strings.emplace_back(8U+2*unit,utf16_bytes(domain.dns_forest));
                        guid_present=domain.guid.size()==16 && std::any_of(domain.guid.begin(),domain.guid.end(),[](auto b){return b!=0;});
                    }
                }
                std::uint32_t size=structure;for(const auto& item:strings)size+=static_cast<std::uint32_t>(item.second.size());
                const auto buffer=result?0:allocate_heap(memory,size);
                if(result){}
                else if(!buffer)result=8;
                else {
                    memory.write(GuestAddress{buffer},std::vector<std::uint8_t>(size));
                    if(level==1){
                        memory.store(GuestAddress{buffer},32,domain.member()?1U:0U);
                        memory.store(GuestAddress{buffer+4},32,virtual_domain.flags|(guid_present?0x01000000U:0U));
                        auto at=buffer+structure;
                        for(const auto& [field,bytes]:strings){memory.store(GuestAddress{buffer+field},x86_?32:64,at);memory.write(GuestAddress{at},bytes);at+=bytes.size();}
                        if(guid_present)memory.write(GuestAddress{buffer+8+3*unit},domain.guid);
                    }else memory.store(GuestAddress{buffer},32,level==2?virtual_domain.upgrade:virtual_domain.operation);
                    memory.store(GuestAddress{arg(2)},x86_?32:64,buffer);
                }
            }
        }
    } else if(symbol=="DsRoleFreeMemory"){
        if(arg(0))(void)free_heap(memory,arg(0),state);
    } else if(symbol=="NetGetAadJoinInformation"){
        // 虛擬系統未加入 Azure AD／Entra ID：依契約回傳 S_OK 並把輸出設為 NULL。
        if(!arg(1))result=0x80070057U;
        else {memory.check(GuestAddress{arg(1)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(1)},x86_?32:64,0);result=0;}
    } else if(symbol=="NetFreeAadJoinInformation"){
        if(arg(0) && allocations_.contains(arg(0)))(void)free_heap(memory,arg(0),state);
    } else if(symbol=="NetGetJoinInformation"){
        auto server=arg(0)?environment_key(read_utf16(memory,GuestAddress{arg(0)})):std::u16string{};if(server.starts_with(u"\\\\"))server.erase(0,2);
        if(!arg(1) || !arg(2))result=87;
        else if(!server.empty() && server!=virtual_domain.computer)result=53;
        else {
            // 工作群組電腦回 NetSetupWorkgroupName（2）與工作群組名稱，LSA 主要網域有 SID 時回 NetSetupDomainName（3）；名稱以 NetApiBufferFree 釋放。
            memory.check(GuestAddress{arg(1)},x86_?4:8,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
            memory.store(GuestAddress{arg(1)},x86_?32:64,0);memory.store(GuestAddress{arg(2)},32,0);
            primary_domain::Info domain;
            if(const auto error=primary_domain::read(runtime_.registry,registry_file_,&registry_store_cache_,domain))result=error;
            else {
                const auto bytes=utf16_bytes(domain.name);const auto buffer=allocate_heap(memory,bytes.size());
                if(!buffer)result=8;
                else {memory.write(GuestAddress{buffer},bytes);memory.store(GuestAddress{arg(1)},x86_?32:64,buffer);memory.store(GuestAddress{arg(2)},32,domain.member()?3U:2U);}
            }
        }
    } else if(symbol=="NetUserGetInfo"){
        // 與 GetUserName／GetUserNameEx／IsUserAnAdmin 共用同一個未提升、本機虛擬帳號。
        // 目前沒有網域帳號資料庫；不從宿主洩漏使用者或管理權限。
        const auto level=static_cast<std::uint32_t>(arg(2));const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
        if(!arg(3) || !arg(1))result=87;
        else {
            memory.check(GuestAddress{arg(3)},unit,Access::Write);memory.store(GuestAddress{arg(3)},bits,0);
            auto server=arg(0)?environment_key(read_utf16(memory,GuestAddress{arg(0)})):std::u16string{};if(server.starts_with(u"\\\\"))server.erase(0,2);
            const auto user=environment_key(read_utf16(memory,GuestAddress{arg(1)}));
            if(!server.empty() && server!=virtual_domain.computer)result=53;
            else if(user!=u"USER")result=2221;
            else if(level!=0 && level!=1 && level!=10)result=(level==2 || level==3 || level==4 || level==11 || level==20 || level==23 || level==24)?50:124;
            else {
                const unsigned structure=level==0?unit:level==10?unit*4:x86_?32:56;
                auto bytes=std::vector<std::uint8_t>(structure);std::vector<std::pair<unsigned,unsigned>> pointers;
                const auto put=[&](unsigned at,std::uint64_t value,unsigned size){for(unsigned j=0;j<size;++j)bytes[at+j]=static_cast<std::uint8_t>(value>>(j*8));};
                const auto field_text=[&](unsigned at,std::u16string_view value){const auto offset=static_cast<unsigned>(bytes.size());const auto string=utf16_bytes(value);bytes.insert(bytes.end(),string.begin(),string.end());pointers.emplace_back(at,offset);};
                field_text(0,u"user");
                if(level==1){put(unit*2+4,1,4);field_text(x86_?16:24,u"");field_text(x86_?20:32,u"");put(x86_?24:40,0x200,4);field_text(x86_?28:48,u"");}
                else if(level==10){field_text(unit,u"");field_text(unit*2,u"");field_text(unit*3,u"");}
                const auto buffer=allocate_heap(memory,bytes.size());if(!buffer)result=8;
                else {try{for(const auto& [field,offset]:pointers)put(field,buffer+offset,unit);memory.write(GuestAddress{buffer},bytes);memory.store(GuestAddress{arg(3)},bits,buffer);result=0;}catch(...){free_heap(memory,buffer,state);throw;}}
            }
        }
    } else if(symbol=="NetApiBufferFree")result=!arg(0) || free_heap(memory,arg(0),state)?0:87;
    else if (symbol.starts_with("GetComputerName")) {
        const bool extended=symbol.starts_with("GetComputerNameEx");
        const auto type=extended?static_cast<std::uint32_t>(arg(0)):0U;
        const auto buffer=arg(extended?1:0),size=arg(extended?2:1);
        if(type>7 || !size)last_error_=87;
        else {
            // 客體目前是獨立的虛擬電腦，沒有設定 DNS 網域或叢集名稱。
            const auto bytes=encode(type==2 || type==6?u"":guest_computer_name);
            const auto required=bytes.size()/(wide?2U:1U);
            const auto capacity=memory.load(GuestAddress{size},32);
            memory.check(GuestAddress{size},4,Access::Write);
            if(!buffer && capacity)last_error_=87;
            else if(capacity<required) {memory.store(GuestAddress{size},32,required);last_error_=extended?234:111;}
            else {memory.write(GuestAddress{buffer},bytes);memory.store(GuestAddress{size},32,required-1);result=1;}
        }
    } else if (symbol.starts_with("SetCurrentDirectory") || symbol=="_chdir" || symbol=="_wchdir" || symbol=="_chdrive") {
        const bool crt=symbol.front()=='_',drive=symbol=="_chdrive";std::uint32_t directory_error=0;
        const auto number=static_cast<std::int32_t>(arg(0));const bool invalid=drive?(number<1 || number>26):!arg(0);
        if(invalid)directory_error=drive?15:87;
        else try {
            const auto input=drive?std::u16string{static_cast<char16_t>(u'A'+number-1),u':'}:
                service.family=="ucrtbase.dll" && symbol=="_chdir" && current_crt_locale(state,memory).categories[2].codepage==65001
                ?utf8_to_utf16_lossy(read_ansi(memory,arg(0),32767)):text(0);
            if(input.empty())directory_error=crt?3U:123U;
            else {
                const auto directory=normalized_windows_path(full_windows_environment_path(input,runtime_.current_directory,runtime_.environment),runtime_.current_directory);
                directory_error=change_current_directory(memory,directory);
                if(!directory_error){
                    result=1;
                    if(crt && !drive && directory.size()>=2 && directory[1]==u':'){
                        const auto key=std::u16string{u'=',windows_path_upper(directory[0]),u':'};
                        auto environment=runtime_.environment;environment[key]={key,directory};
                        directory_error=replace_environment(environment);
                    }
                }
            }
        } catch(const std::invalid_argument&) {directory_error=123;}
          catch(const std::bad_alloc&) {directory_error=8;}
        if(crt){
            result=directory_error?UINT32_MAX:0;
            if(invalid){
                memory.store(GuestAddress{runtime_.errno_cell},32,drive?13U:22U);
                memory.store(GuestAddress{crt_os_error::cell(runtime_.errno_cell)},32,drive?15U:0U);
                if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,result);return std::nullopt;}
                return 0xc0000409U;
            }
            if(directory_error)crt_os_error::store(memory,runtime_.errno_cell,directory_error);
        }else if(directory_error)last_error_=directory_error;
    } else if(symbol=="_dupenv_s" || symbol=="_wdupenv_s" || symbol=="getenv_s" || symbol=="_wgetenv_s"){
        const bool duplicate=symbol.find("dupenv")!=symbol.npos;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto count=arg(duplicate?1:0),destination=duplicate?0:arg(1);const auto name_index=duplicate?2U:3U;
        if(count)memory.store(GuestAddress{count},bits,0);
        if(duplicate && arg(0))memory.store(GuestAddress{arg(0)},bits,0);
        if(!duplicate && destination && arg(2))memory.store(GuestAddress{destination},wide?16:8,0);
        if(!arg(0) || !arg(name_index) || (!duplicate && !destination && arg(2))){
            result=22;memory.store(GuestAddress{runtime_.errno_cell},32,result);
            if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,result);return std::nullopt;}
        }else if(const auto value=crt_environment_value(memory,text(name_index),wide)){
            std::vector<std::uint8_t> bytes;
            if(wide)bytes=utf16_bytes(read_utf16(memory,GuestAddress{value},32767));
            else {const auto string=read_ansi(memory,value,32767U*4U);bytes.assign(string.begin(),string.end());bytes.push_back(0);}
            const auto required=bytes.size()/(wide?2U:1U);
            if(duplicate){
                const auto pointer=allocate_heap(memory,bytes.size());
                if(!pointer)result=12;
                else {memory.write(GuestAddress{pointer},bytes);memory.store(GuestAddress{arg(0)},bits,pointer);if(count)memory.store(GuestAddress{count},bits,required);}
            }else{
                memory.store(GuestAddress{count},bits,required);
                if(destination || arg(2)){if(arg(2)<required)result=34;else memory.write(GuestAddress{destination},bytes);}
            }
            if(result)memory.store(GuestAddress{runtime_.errno_cell},32,result);
        }
    } else if (symbol=="getenv" || symbol=="_wgetenv") {
        if(arg(0))result=crt_environment_value(memory,text(0),wide);
        else{
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto handler=current_invalid_parameter_handler()){start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,0);return std::nullopt;}
        }
    } else if (symbol.starts_with("GetEnvironmentVariable")) {
        const auto found=runtime_.environment.find(environment_key(text(0)));
        if (found==runtime_.environment.end()) last_error_=203;
        else {
            const auto bytes=encode(found->second.second);const auto count=bytes.size()/(wide?2U:1U);result=count;
            if (static_cast<std::uint32_t>(arg(2))>=count) {memory.write(GuestAddress{arg(1)},bytes);--result;}
        }
    } else if (symbol.starts_with("SetEnvironmentVariable") || symbol.find("putenv")!=std::string_view::npos) {
        const bool crt=symbol.front()=='_',secure=symbol.ends_with("_s");auto name=arg(0)?text(0):std::u16string{};std::u16string value;
        bool remove=false,valid=true;
        if (crt && !secure) {
            const auto equal=name.find(u'=');if (equal==std::u16string::npos) valid=false;
            else {value=name.substr(equal+1);name.resize(equal);remove=value.empty();}
        } else {remove=!arg(1);if (!remove) value=text(1);if (crt) {valid=arg(1)!=0;remove=value.empty();}}
        const bool drive_variable=symbol.starts_with("SetEnvironmentVariable") && name.size()==3 && name[0]==u'=' && ((name[1]>=u'A' && name[1]<=u'Z') || (name[1]>=u'a' && name[1]<=u'z')) && name[2]==u':';
        valid=valid && !name.empty() && (name.find(u'=')==std::u16string::npos || drive_variable) && name.size()+value.size()+2<=32767;
        if (!valid) {
            if (crt) {
                memory.store(GuestAddress{runtime_.errno_cell},32,22);result=secure?22:UINT32_MAX;
                if(secure && current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,result);return std::nullopt;}
            }else last_error_=87;
        }
        else {
            const auto key=environment_key(name);
            auto environment=runtime_.environment;
            if(remove)environment.erase(key);else environment[key]={name,value};
            const auto error=replace_environment(environment);
            if(error){
                if(crt){crt_os_error::store(memory,runtime_.errno_cell,error);result=secure?crt_os_error::mapped(error):UINT32_MAX;}
                else last_error_=error;
            }else if (crt) {
                if (remove) runtime_.crt_environment.erase(key);else runtime_.crt_environment[key]={name,value};
                rebuild_crt_environment(memory,state);
            } else result=1;
        }
    } else if (symbol=="SetEnvironmentStringsA" || symbol=="SetEnvironmentStringsW") {
        // 以新的多字串完整取代程序環境；格式與 CreateProcess 的環境區塊相同，CRT 自己的副本不受影響。
        if (!arg(0)) last_error_=87;
        else {
            const unsigned width=wide?2U:1U;std::vector<std::uint8_t> bytes;
            for(std::uint64_t at=arg(0);;at+=width){
                std::array<std::uint8_t,2> unit{};memory.read(GuestAddress{at},std::span(unit).first(width));bytes.insert(bytes.end(),unit.begin(),unit.begin()+width);
                const auto size=bytes.size();if(size>=2*width && std::all_of(bytes.end()-2*width,bytes.end(),[](std::uint8_t b){return b==0;}))break;
                if(size>16U*1024U*1024U)throw HostCallFault("SetEnvironmentStrings 環境區塊超過上限");
            }
            if(const auto parsed=decode_guest_environment(bytes,wide)){
                const auto error=replace_environment(*parsed);
                if(error)last_error_=error;else result=1;
            }else last_error_=87;
        }
    } else if (symbol=="DnsHostnameToComputerNameA" || symbol=="DnsHostnameToComputerNameW") {
        // NetBIOS 名稱取第一個 label，轉大寫並截到 15 字元；緩衝區不足回 ERROR_MORE_DATA 與所需大小。
        if (!arg(0) || !arg(2)) last_error_=87;
        else {
            auto name=text(0);name.resize(std::min(name.find(u'.'),name.size()));if(name.size()>15)name.resize(15);
            for(auto& c:name)c=static_cast<char16_t>(u_toupper(c));
            const auto bytes=encode(name);const auto required=static_cast<std::uint32_t>(bytes.size()/(wide?2U:1U));
            const auto capacity=memory.load(GuestAddress{arg(2)},32);memory.check(GuestAddress{arg(2)},4,Access::Write);
            if(!arg(1) || capacity<required){memory.store(GuestAddress{arg(2)},32,required);last_error_=234;}
            else {memory.write(GuestAddress{arg(1)},bytes);memory.store(GuestAddress{arg(2)},32,required-1);result=1;}
        }
    } else if (symbol.starts_with("SetComputerName")) {
        // 新名稱寫入登錄，重新開機後才生效（與 Windows 相同），GetComputerName 仍回報目前名稱。
        // 經 RegSetKeyValueW 寫入，沿用登錄的 ACL、交易與通知契約；DNS 主機名稱同時更新 NetBIOS 名稱。
        const bool extended=symbol.starts_with("SetComputerNameEx");const auto type=extended?static_cast<std::uint32_t>(arg(0)):4U;const unsigned index=extended?1U:0U;
        // 名稱規則與 NetValidateName、NetSetPrimaryComputerName 等共用（computer_name_rules.hpp）。
        const auto netbios=computer_name::netbios;const auto dns=computer_name::dns;
        if(!arg(index) || (type!=0 && type!=1 && type!=2 && type!=4 && type!=5 && type!=6))last_error_=87;
        else {
            const auto name=text(index);const bool hostname=type==1 || type==5,domain=type==2 || type==6;
            if(!(hostname?dns(name,false):domain?dns(name,true):netbios(name)))last_error_=87;
            else {
                const std::u16string tcpip=u"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters",computer=u"SYSTEM\\CurrentControlSet\\Control\\ComputerName\\ComputerName";
                std::vector<std::array<std::u16string,3>> writes;
                if(hostname){auto converted=name.substr(0,15);for(auto& c:converted)c=static_cast<char16_t>(u_toupper(c));writes.push_back({tcpip,u"NV Hostname",name});writes.push_back({computer,u"ComputerName",converted});}
                else if(domain)writes.push_back({tcpip,u"NV Domain",name});
                else writes.push_back({computer,u"ComputerName",name});
                std::vector<std::uint8_t> storage;std::vector<std::array<std::uint64_t,3>> offsets;
                for(const auto& item:writes){std::array<std::uint64_t,3> at{};for(unsigned k=0;k<3;++k){at[k]=storage.size();const auto bytes=utf16_bytes(item[k]);storage.insert(storage.end(),bytes.begin(),bytes.end());}offsets.push_back(at);}
                const auto buffer=allocate_heap(memory,storage.size());
                if(!buffer)last_error_=8;
                else {
                    try{
                        memory.write(GuestAddress{buffer},storage);std::vector<GuestCallback> callbacks;
                        for(std::size_t i=0;i<writes.size();++i)callbacks.push_back({resolve("advapi32.dll","RegSetKeyValueW").value,
                            {0x80000002U,buffer+offsets[i][0],buffer+offsets[i][1],1,buffer+offsets[i][2],(writes[i][2].size()+1)*2}});
                        start_callbacks(state,memory,std::move(callbacks),Continuation::RegistryBooleanResult,buffer);
                    }catch(...){(void)free_heap(memory,buffer,state);throw;}
                    return std::nullopt;
                }
            }
        }
    } else if (crt_snapshot || symbol.starts_with("GetEnvironmentStrings")) {
        std::vector<std::uint8_t> bytes;
        for (const auto& [key,entry] : runtime_.environment) {(void)key;const auto encoded=encode(entry.first+u"="+entry.second);bytes.insert(bytes.end(),encoded.begin(),encoded.end());}
        const auto terminator=wide?2U:1U;if (bytes.empty()) bytes.resize(terminator);bytes.resize(bytes.size()+terminator);
        result=allocate_heap(memory,bytes.size());
        if (!result) {
            if (crt_snapshot) memory.store(GuestAddress{runtime_.errno_cell},32,12);
            else last_error_=8;
        } else {
            memory.write(GuestAddress{result},bytes);
            // CRT 副本由 free 釋放；Win32 快照則加入 FreeEnvironmentStrings 的所有權表。
            if (!crt_snapshot) runtime_.environment_blocks.emplace(result,wide);
        }
    } else if (symbol.starts_with("FreeEnvironmentStrings")) {
        const auto found=runtime_.environment_blocks.find(arg(0));
        // A／W 的環境快照由同一個程序堆積配置，釋放只需驗證區塊所屬。
        if (found==runtime_.environment_blocks.end() || !free_heap(memory,arg(0),state)) last_error_=87;
        else {runtime_.environment_blocks.erase(found);result=1;}
    } else if (symbol.starts_with("DoEnvironmentSubst")) {
        const auto capacity=static_cast<std::uint32_t>(arg(1));
        result=capacity&0xffffU;
        if(arg(0) && capacity && (!wide || capacity<0x7fffffffU)){
            try{
                const auto bytes=encode(expand_guest_environment(text(0),runtime_.environment));
                const auto used=bytes.size()/(wide?2U:1U);
                // 低位字包括 NUL。參考實作 的 W 版允許剛好填滿，A 版要求再有一個位元組空間。
                if(wide?used<=capacity:used<capacity){
                    memory.write(GuestAddress{arg(0)},bytes);
                    result=0x10000U|(used&0xffffU);
                }
            }catch(const std::bad_alloc&){last_error_=8;}
             catch(const std::length_error&){last_error_=206;}
             catch(const std::invalid_argument&){last_error_=87;}
             catch(const MemoryFault&){last_error_=998;}
        }
    } else if (symbol.starts_with("ExpandEnvironmentStrings")) {
        std::u16string expanded;
        try{expanded=expand_guest_environment(text(0),runtime_.environment);}
        catch(const std::length_error& error){throw HostCallFault(error.what());}
        const auto bytes=encode(expanded);result=bytes.size()/(wide?2U:1U);
        if (static_cast<std::uint32_t>(arg(2))>=result) memory.write(GuestAddress{arg(1)},bytes);
    }
    arg.return_to(state,result,symbol=="GetTraceLoggerHandle");return std::nullopt;
}
}
