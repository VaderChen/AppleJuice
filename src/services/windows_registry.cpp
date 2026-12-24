#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <thread>
#include <random>
#include "x64arm/shared_wake.hpp"
#include "x64arm/interpreter.hpp"
#include "x64arm/registry_store.hpp"
#include "processor_registry.hpp"
#include "vc_runtime_registry.hpp"
#include "directx_registry.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/network_registry.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "registry_hive.hpp"
#include "registry_native_status.hpp"
#include "registry_ktm.hpp"
#include "registry_text_view.hpp"
#include "cng_config_notify.hpp"
#include "guest_registry_batch.h"
#include "legacy_crypto_catalog.hpp"
#include "apphelp_cache_store.hpp"
#include "apphelp_environment.hpp"
#include "apphelp_sdb.hpp"
#include "x64arm/file_security.hpp"
#include "x64arm/windows_system_paths.hpp"
#include "x64arm/security_access.hpp"
#include "windows_sddl.hpp"
#include "x64arm/windows_paths.hpp"
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "component_category_defaults.hpp"
#include "platform_query_trace.hpp"
#include "system_registry_defaults.hpp"
namespace x64arm {
#include "windows_registry_io.inc"
namespace {
// 平台查詢追蹤（X64ARM_TRACE_PLATFORM_QUERIES=1）：依 API 家族讀出子鍵／值名稱，連同已解析的機碼路徑與結果碼輸出一行。只讀取，讀不到就留空。
void trace_registry_query(GuestMemory& memory,std::string_view symbol,const RegistryHandle* key,const std::function<std::uint64_t(unsigned)>& argument,std::uint32_t status){
    if(symbol=="RegCloseKey")return;
    const bool wide=symbol.ends_with("W");
    const auto text=[&](std::uint64_t pointer)->std::string{
        if(pointer<0x10000)return {};
        try{return wide?utf16_to_utf8(read_utf16(memory,GuestAddress{pointer},520)):read_ansi(memory,pointer,520);}catch(const std::exception&){return "?";}
    };
    // 第二個引數是字串的家族：開啟／建立／刪除子鍵、查詢／設定／刪除值；下列 paired 家族的第三個引數是值名稱。
    const bool paired=symbol.starts_with("RegGetValue") || symbol.starts_with("RegSetKeyValue") || symbol.starts_with("RegDeleteKeyValue");
    const bool named=paired || symbol.starts_with("RegOpenKey") || symbol.starts_with("RegCreateKey") || symbol.starts_with("RegDeleteKey") || symbol.starts_with("RegDeleteValue") ||
        symbol.starts_with("RegQueryValue") || symbol.starts_with("RegSetValue") || symbol.starts_with("RegDeleteTree");
    std::string path;
    if(key && !key->path.empty()){
        // 路徑第一個字元可能是根鍵代碼（HKEY 低 8 位元）。
        const auto first=key->path.front();
        path=first<0x20?"<"+std::to_string(static_cast<unsigned>(first))+">"+utf16_to_utf8(std::u16string_view(key->path).substr(1)):utf16_to_utf8(key->path);
    }
    auto names=named?text(argument(1)):std::string{};
    if(paired)names+=" | "+text(argument(2));
    detail::platform_query("registry",symbol,path,names,status);
}
}
void WindowsServices::set_registry_file(std::filesystem::path path) {
    registry_file_=std::move(path);
    if(registry_file_.empty() || !runtime_.network.external_io) return;
    initialize_registry_session();
    // 初始化與其他程序的讀寫共用 RegistryTransaction 的鎖及原子提交。
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);
    if(transaction.error) return; // API 呼叫仍以同一後端回報實際 I/O 錯誤。
    initialize_machine_time_zone();
    const bool install_components=!builtin_components_provisioned(runtime_.registry);
    const bool install_network=!network_registry_present(runtime_.registry);
    // 系統預設值（安裝位置、系統版本、機器識別碼）：既有沙箱的登錄檔缺少時在同一個交易內補上。
    // 安裝紀錄（system components\system-defaults）只由這裡寫入：全新登錄檔時記憶體內已有預設值、沒有東西要補，
    // 仍要提交一次，隨機產生的機器識別碼才會留在登錄檔內、之後每個程序讀到同一個。
    const bool system_recorded=component_provisioned(runtime_.registry,u"system-defaults");
    const bool install_system=!system_recorded || provision_system_registry(runtime_.registry,0,false);
    if(!install_components && !install_network && !install_system) return;
    const auto before=runtime_.registry;
    try {
        if(install_components)provision_builtin_components(runtime_.registry);
        const bool network_changed=install_network && initialize_network_registry(runtime_.registry,*runtime_.network.configuration);
        bool system_changed=install_system && provision_system_registry(runtime_.registry);
        if(!system_recorded){registry_direct::put_value(runtime_.registry,std::u16string(system_components_key),u"system-defaults",4,{1,0,0,0},0);system_changed=true;}
        if(install_components || network_changed || system_changed)
            if(transaction.commit()) runtime_.registry=before;
    } catch(...) {runtime_.registry=before;throw;}
}
std::span<const WindowsServiceDescriptor> registry_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"applejuice-registry.dll","ApplyRegistryChanges",3,0,0,0x6},
        {"rpcrt4.dll","NdrDllRegisterProxy",3},{"rpcrt4.dll","NdrDllUnregisterProxy",3},
        {"quartz.dll","DllRegisterServer",0},{"quartz.dll","DllUnregisterServer",0},
        {"qasf.dll","DllRegisterServer",0},{"qasf.dll","DllUnregisterServer",0},
        {"ddraw.dll","DllRegisterServer",0},{"ddraw.dll","DllUnregisterServer",0},
        {"ddrawex.dll","DllRegisterServer",0},{"ddrawex.dll","DllUnregisterServer",0},
        {"d3dxof.dll","DllRegisterServer",0},{"d3dxof.dll","DllUnregisterServer",0},
        {"oleacc.dll","DllRegisterServer",0},{"oleacc.dll","DllUnregisterServer",0},
        {"rsaenh.dll","DllRegisterServer",0},{"rsaenh.dll","DllUnregisterServer",0},
        {"rsabase.dll","DllRegisterServer",0},{"rsabase.dll","DllUnregisterServer",0},
        {"advapi32.dll","GetCurrentHwProfileA",1},{"advapi32.dll","GetCurrentHwProfileW",1},
        {"advapi32.dll","RegDisablePredefinedCache",0},{"advapi32.dll","RegDisablePredefinedCacheEx",0},{"kernel32.dll","DisablePredefinedHandleTableInternal",1},{"kernel32.dll","RemapPredefinedHandleInternal",2},{"advapi32.dll","RegOpenCurrentUser",2,0,0,0x1},
        {"advapi32.dll","RegGetKeySecurity",4,0,0,0x2},{"advapi32.dll","RegSetKeySecurity",3,0,0,0x2},
        {"advapi32.dll","RegOpenKeyExA",5,0,0,0xc},{"advapi32.dll","RegOpenKeyExW",5,0,0,0xc},
        {"advapi32.dll","RegOpenKeyTransactedA",7},{"advapi32.dll","RegOpenKeyTransactedW",7},
        {"advapi32.dll","RegOpenKeyA",3},{"advapi32.dll","RegOpenKeyW",3},
        {"advapi32.dll","RegCreateKeyExA",9,0,0,0x34},{"advapi32.dll","RegCreateKeyExW",9,0,0,0x34},
        {"advapi32.dll","RegCreateKeyTransactedA",11},{"advapi32.dll","RegCreateKeyTransactedW",11},
        {"advapi32.dll","RegCreateKeyA",3},{"advapi32.dll","RegCreateKeyW",3},
        {"advapi32.dll","RegGetValueA",7,0,0,0x8},{"advapi32.dll","RegGetValueW",7,0,0,0x8},{"advapi32.dll","RegQueryValueA",4},{"advapi32.dll","RegQueryValueW",4},
        {"advapi32.dll","RegQueryInfoKeyA",12},{"advapi32.dll","RegQueryInfoKeyW",12},{"advapi32.dll","RegQueryValueExA",6},{"advapi32.dll","RegQueryValueExW",6},
        {"advapi32.dll","RegQueryMultipleValuesA",5,0,0,0x4},{"advapi32.dll","RegQueryMultipleValuesW",5,0,0,0x4},
        {"advapi32.dll","RegSetValueExA",6,0,0,0x2c},{"advapi32.dll","RegSetValueExW",6,0,0,0x2c},
        {"advapi32.dll","RegSetValueA",5,0,0,0x14},{"advapi32.dll","RegSetValueW",5,0,0,0x14},
        {"advapi32.dll","RegSetKeyValueA",6,0,0,0x28},{"advapi32.dll","RegSetKeyValueW",6,0,0,0x28},
        {"advapi32.dll","RegDeleteKeyValueA",3},{"advapi32.dll","RegDeleteKeyValueW",3},
        {"advapi32.dll","RegDeleteValueA",2},{"advapi32.dll","RegDeleteValueW",2},
        {"advapi32.dll","RegEnumValueA",8,0,0,0x2},{"advapi32.dll","RegEnumValueW",8,0,0,0x2},
        {"advapi32.dll","RegEnumKeyA",4,0,0,0xa},{"advapi32.dll","RegEnumKeyW",4,0,0,0xa},
        {"advapi32.dll","RegEnumKeyExA",8,0,0,0x2},{"advapi32.dll","RegEnumKeyExW",8,0,0,0x2},
        {"advapi32.dll","RegDeleteKeyA",2},{"advapi32.dll","RegDeleteKeyW",2},
        {"advapi32.dll","RegDeleteKeyExA",4,0,0,0xc},{"advapi32.dll","RegDeleteKeyExW",4,0,0,0xc},
        {"advapi32.dll","RegDeleteKeyTransactedA",6},{"advapi32.dll","RegDeleteKeyTransactedW",6},
        {"advapi32.dll","RegDeleteTreeA",2},{"advapi32.dll","RegDeleteTreeW",2},
        {"advapi32.dll","RegRenameKey",3},{"advapi32.dll","RegLoadAppKeyA",5,0,0,0x1c},{"advapi32.dll","RegLoadAppKeyW",5,0,0,0x1c},{"advapi32.dll","RegOpenUserClassesRoot",4,0,0,0x6},{"advapi32.dll","RegOverridePredefKey",2},
        {"internal-shell-registry","SHGetValueGoodBootA",6},{"internal-shell-registry","SHGetValueGoodBootW",6},
        {"shlwapi.dll","SHRegGetValueA",7,0,0,0x8},{"shlwapi.dll","SHRegGetValueW",7,0,0,0x8},
        {"shlwapi.dll","SHRegGetValueFromHKCUHKLM",6,0,0,0x4},
        {"shlwapi.dll","SHRegGetBoolValueFromHKCUHKLM",3,0,0,0x4},
        {"internal-shell-registry","SHRegSetValue",7,0,0,0x58},
        {"shell32.dll","#723",2,0,0,0x1},
        {"shlwapi.dll","SHGetValueA",6},{"shlwapi.dll","SHGetValueW",6},{"shlwapi.dll","SHRegGetUSValueA",8},{"shlwapi.dll","SHRegGetUSValueW",8},
        {"shlwapi.dll","SHDeleteKeyA",2},{"shlwapi.dll","SHDeleteKeyW",2},
        {"advapi32.dll","RegNotifyChangeKeyValue",5,0,0,0x16},{"advapi32.dll","RegCloseKey",1},
        {"advapi32.dll","RegFlushKey",1},
        {"advapi32.dll","RegSaveKeyA",3},{"advapi32.dll","RegSaveKeyW",3},
        {"advapi32.dll","RegSaveKeyExA",4,0,0,8},{"advapi32.dll","RegSaveKeyExW",4,0,0,8},
        {"advapi32.dll","RegLoadKeyA",3},{"advapi32.dll","RegLoadKeyW",3},
        {"advapi32.dll","RegRestoreKeyA",3,0,0,4},{"advapi32.dll","RegRestoreKeyW",3,0,0,4},
        {"advapi32.dll","RegReplaceKeyA",4},{"advapi32.dll","RegReplaceKeyW",4},
        {"advapi32.dll","RegUnLoadKeyA",2},{"advapi32.dll","RegUnLoadKeyW",2},
        {"advapi32.dll","RegConnectRegistryA",3},{"advapi32.dll","RegConnectRegistryW",3},
        {"advapi32.dll","RegDisableReflectionKey",1},{"advapi32.dll","RegEnableReflectionKey",1},{"advapi32.dll","RegQueryReflectionKey",2},
        {"ntdll.dll","NtOpenKey",3,0,0,0x2},{"ntdll.dll","NtOpenKeyEx",4,0,0,0xa},{"ntdll.dll","NtCreateKey",7,0,0,0x2a},
        {"ntdll.dll","NtCreateKeyTransacted",8},{"ntdll.dll","NtOpenKeyTransacted",4},{"ntdll.dll","NtOpenKeyTransactedEx",5},
        {"ntdll.dll","NtQueryKey",5,0,0,0xa},{"ntdll.dll","NtEnumerateKey",6,0,0,0x16},
        {"ntdll.dll","NtQueryValueKey",6,0,0,0x14},{"ntdll.dll","NtEnumerateValueKey",6,0,0,0x16},{"ntdll.dll","NtSetValueKey",6,0,0,0x2c},
        {"ntdll.dll","NtQueryMultipleValueKey",6,0,0,0x4},{"ntdll.dll","NtSetInformationKey",4,0,0,0xa},
        {"ntdll.dll","NtNotifyChangeKey",10,0,0,0x360},
        {"ntdll.dll","NtLoadKey",2},{"ntdll.dll","NtLoadKey2",3,0,0,4},{"ntdll.dll","NtUnloadKey",1},
        {"ntdll.dll","NtSaveKey",2},{"ntdll.dll","NtRestoreKey",3,0,0,4},{"ntdll.dll","NtReplaceKey",3},
        {"ntdll.dll","NtDeleteValueKey",2},{"ntdll.dll","NtDeleteKey",1},{"ntdll.dll","NtRenameKey",2},{"ntdll.dll","NtFlushKey",1},{"ntdll.dll","NtClose",1},
        {"ntdll.dll","NtApphelpCacheControl",2,0,0,1},{"ntdll.dll","ZwApphelpCacheControl",2,0,0,1}
    };return table;
}
#include "windows_registry_hive.inc"
#include "windows_registry_app_hive.inc"
#include "windows_registry_values.inc"
void WindowsServices::poll_registry_notifications(bool reload,std::u16string_view mutation,std::uint32_t filter,GuestMemory* memory) {
    poll_printer_form_notifications(reload);
    if(registry_notifications_.empty())return;
    auto& registry=runtime_.registry;
    bool compare_snapshots=!registry_io_busy_ && (!reload || registry_file_.empty());
    if(!registry_io_busy_ && reload && !registry_file_.empty()) {
        const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        if(now>=registry_poll_time_+100){RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return;restore_app_hives(registry);registry_poll_time_=now;
            // 重載後的內容與上次比對快照時是同一份登錄檔（已解析快取的檔案戳記相同）就不重比：比對要對每個監看走訪全部的鍵
            //（有監看的程序每次輪詢都付這筆成本）。登錄檔只以原子取代更新，戳記相同即內容相同；本程序自己的變更由
            // API 內的通知（mutation／filter）立即比對，不靠這裡。快取停用或不屬於這份狀態時照舊每次比對。
            // X64ARM_REGISTRY_NOTIFY_STAMP=0 恢復每次比對。
            static const bool stamp_check=[] {const auto* value=std::getenv("X64ARM_REGISTRY_NOTIFY_STAMP");return !value || std::string_view(value)!="0";}();
            static thread_local const RegistryState* compared_registry{};
            static thread_local std::array<std::uint64_t,7> compared_stamp{};
            const auto& cache=registry_store_cache_;
            const bool cached=cache.valid && cache.owner==&registry;
            if(!stamp_check || !cached || compared_registry!=&registry || cache.stamp!=compared_stamp){
                compare_snapshots=true;compared_registry=cached?&registry:nullptr;compared_stamp=cache.stamp;
            }
        }
    }
    // 交易重載／變更與 API 內明確通知仍完整比對。只有背景輪詢、同一份狀態且世代未變時，
    // 才沿用上次確認的鍵存在性；關閉 handle、路徑替換、執行緒退出及待發布 IOSB 每次都檢查。
    static thread_local const RegistryState* checked_registry{};
    static thread_local std::uint64_t checked_generation{};
    static const bool content_cache=[] {const auto* value=std::getenv("X64ARM_REGISTRY_NOTIFY_CONTENT_CACHE");
        return !value || std::string_view(value)!="0";}();
    const auto generation=registry_activity_generation();
    const bool content_checked=content_cache && reload && mutation.empty() && !filter && !compare_snapshots &&
        generation!=UINT64_MAX && checked_registry==&registry && checked_generation==generation;
    std::optional<decltype(RegistryNotification::snapshot)> cng_snapshot;
    for(auto it=registry_notifications_.begin();it!=registry_notifications_.end();) {
        auto& watch=it->second;
        if(watch.filter==cng_notify::persistent){
            const auto event=runtime_.wait_objects.find(watch.event);
            if(event==runtime_.wait_objects.end()){it=registry_notifications_.erase(it);continue;}
            if(!registry_io_busy_ && ((filter && cng_notify::relevant(mutation)) || (reload && compare_snapshots && !registry_file_.empty()))){
                if(!cng_snapshot)cng_snapshot=cng_notify::snapshot<decltype(watch.snapshot)>(registry);
                const auto stamp=cng_notify::revision(registry);
                if(watch.context!=stamp || watch.snapshot!=*cng_snapshot){
                    watch.snapshot=*cng_snapshot;watch.context=stamp;runtime_.wait_state(event->second).set_signal(true);
                }
            }
            ++it;continue;
        }
        const auto thread=threads_.items.find(watch.thread);
        const bool root=watch.key>=0x80000000U && watch.key<=0x80000006U;
        const auto watched_handle=root?registry.handles.end():registry.handles.find(watch.key);
        const bool closed=!root && watched_handle==registry.handles.end();
        const bool replaced=!root && !closed && (watched_handle->second.path.size()!=watch.path.size() ||
            std::memcmp(watched_handle->second.path.data(),watch.path.data(),watch.path.size()*sizeof(char16_t))!=0);
        const bool removed=!registry_io_busy_ && ((!content_checked && !registry.keys.contains(watch.path)) || replaced);
        const bool exited=thread==threads_.items.end() || thread->second.status==ThreadStatus::Exited;
        bool changed=watch.completion_status!=0x103U || closed || removed ||
            (!(watch.filter&0x10000000U) && exited);
        // 背景排程每個時間片都會輪詢；只有比對變更路徑或快照時才需要組出子鍵前綴。
        if(!changed && !registry_io_busy_ && ((filter&watch.filter) || compare_snapshots)) {
            const auto prefix=watch.path+u"\\";
            const auto within=[&](std::u16string_view path){return path==watch.path || (watch.subtree && path.starts_with(prefix));};
            // Native LAST_SET 以值內容判定；寫入交易本身可能仍更新時間戳，不能冒充內容變更。
            if((filter&watch.filter&(watch.native_iosb?~4U:UINT32_MAX)) && within(mutation))changed=true;
            const auto relevant=[&](std::u16string_view path){return within(path) || ((watch.filter&1) && path.starts_with(prefix) && path.find(u'\\',prefix.size())==std::u16string_view::npos);};
            // API 內的交易／變更立即比對；宿主登錄檔尚未重載時不重掃相同快照。
            // 關閉 handle 與執行緒退出仍在每次輪詢檢查。
            if(!changed && compare_snapshots) {
                for(const auto& [path,values]:registry.keys)if(relevant(path)) {
                    const auto before=watch.snapshot.find(path);
                    if(((watch.filter&1) && before==watch.snapshot.end()) || ((watch.filter&4) && within(path) && before!=watch.snapshot.end() && values!=before->second.values)){changed=true;break;}
                    if((watch.filter&2) && within(path) && before!=watch.snapshot.end()){
                        const auto now=registry.modified_times.find(path);
                        if((now==registry.modified_times.end()?runtime_.filetime_base:now->second)!=before->second.modified){changed=true;break;}
                    }
                }
                if(watch.filter&1)for(const auto& [path,values]:watch.snapshot){(void)values;if(!registry.keys.contains(path)){changed=true;break;}}
                // 描述元可由繼承規則惰性建立；其他程序提交後重載會清空本地快取。
                // 比對有效描述元，不能將「尚未放入快取」誤認為安全性變更。
                if(watch.filter&8)for(const auto& [path,descriptor]:watch.security_snapshot)
                    if(!registry.keys.contains(path) || registry_security_descriptor(path)!=descriptor){changed=true;break;}
            }
        }
        if(!changed){++it;continue;}
        if(watch.native_iosb){
            if(watch.completion_status==0x103U)watch.completion_status=closed?0x10bU:removed?0xc000017cU:exited?0xc0000120U:0;
            // 沒有客體記憶體的內部寫入者只標記完成；排程入口發布 IOSB 後才通知。
            if(!memory){++it;continue;}
            try{const auto unit=x86_?4U:8U;memory->check(GuestAddress{watch.native_iosb},2*unit,Access::Write);
                memory->store(GuestAddress{watch.native_iosb},static_cast<std::uint8_t>(unit*8),watch.completion_status);
                memory->store(GuestAddress{watch.native_iosb+unit},static_cast<std::uint8_t>(unit*8),0);
            }catch(const MemoryFault&){watch.completion_status=0xc0000005U;}
            if(!watch.event)if(const auto key=registry.handles.find(watch.key);key!=registry.handles.end())key->second.notify_signaled=true;
            if(!exited){
                auto& target=thread->second;
                if(watch.routine && !target.terminating){target.apcs.push_back({watch.routine,{watch.context,watch.native_iosb,0}});threads_.yield=true;}
                if(target.wait.kind==ThreadWaitKind::RegistryNotify && !target.wait.handles.empty() && target.wait.handles[0]==it->first){
                    target.wait.handles.resize(2);target.wait.handles[1]=watch.completion_status;
                }
            }
        }
        if(watch.event){const auto event=runtime_.wait_objects.find(watch.event);if(event!=runtime_.wait_objects.end())event->second.set_signal(true);}
        it=registry_notifications_.erase(it);
    }
    // I/O 讓出期間沒有核對內容，不能把「略過」登錄成有效快取。
    if(!registry_io_busy_){checked_registry=&registry;checked_generation=generation;}
}
#include "windows_registry_notify.inc"
std::u16string WindowsServices::registry_current_user_path(bool cached){
    initialize_tokens();
    const bool cache=cached && !runtime_.registry_cache_disabled && !runtime_.registry_user_cache_disabled;
    if(cache)if(const auto found=runtime_.registry_predefined_cache.find(0x80000001U);found!=runtime_.registry_predefined_cache.end())return found->second;
    std::u16string path(1,1);
    if(runtime_.token_objects.at(effective_token_id()).user.sid!=runtime_.token_objects.at(1).user.sid){
        auto sid=utf8_to_utf16(token_user_sid_string(effective_token_id()));
        for(auto& c:sid)c=unicode_case_unit(c,false);
        path=std::u16string(1,3)+u"\\"+sid;
        if(!runtime_.registry.keys.contains(path))path=std::u16string(1,3)+u"\\.default";
    }
    runtime_.registry.keys.try_emplace(path);
    if(cache)runtime_.registry_predefined_cache[0x80000001U]=path;
    return path;
}
// 機碼改名：同一父機碼下換成新名稱（不可含反斜線、不超過 255 字元）；hive 根、HKLM／HKU 下一層（各自是 hive）、WOW64 重導向根與含掛載 hive 的子樹不可改名，
// 目的名稱已存在時為 STATUS_CANNOT_DELETE。子樹的鍵、顯示名稱、安全性描述元、時間、類別與揮發標記一併移到新路徑，
// 本程序指向子樹的 handle（含 RegOverridePredefKey 的對應）改指新路徑；其他程序已開啟的 handle 之後回報機碼已刪除。
std::uint32_t WindowsServices::rename_registry_key(const RegistryHandle& key,std::u16string_view requested,std::vector<std::pair<std::u16string,std::uint32_t>>& mutations){
    auto& registry=runtime_.registry;const auto& old_path=key.path;
    if((key.access&0x20006U)!=0x20006U)return 0xc0000022U;
    if(requested.empty() || requested.size()>255 || requested.find(u'\\')!=requested.npos || requested.find(u'\0')!=requested.npos)return 0xc000000dU;
    const auto slash=old_path.find_last_of(u'\\');if(old_path.size()==1 || slash==old_path.npos)return 0xc0000022U;
    const auto parent=old_path.substr(0,slash);if(parent.size()==1 && (parent[0]==2 || parent[0]==3))return 0xc0000022U;
    // 32 位元檢視的重導向根（WOW6432Node）承載整個 WOW64 檢視，不可改名。
    if(old_path.substr(slash+1)==u"wow6432node")return 0xc0000022U;
    const auto prefix=old_path+u"\\";
    for(const auto& [mount,info]:registry.hives){(void)info;if(mount==old_path || mount.starts_with(prefix))return 0xc0000022U;}
    std::u16string leaf(requested);for(auto& c:leaf)c=unicode_case_unit(c,false);
    const auto new_path=parent+u"\\"+leaf;const auto old_leaf=old_path.substr(slash+1);
    if(new_path!=old_path && registry.keys.contains(new_path))return 0xc0000121U;
    if(new_path!=old_path){
        const auto moved=[&](const std::u16string& path)->std::optional<std::u16string>{if(path==old_path)return new_path;if(path.starts_with(prefix))return new_path+path.substr(old_path.size());return std::nullopt;};
        const auto move_map=[&](auto& map){
            std::vector<std::u16string> names;for(auto it=map.lower_bound(old_path);it!=map.end() && (it->first==old_path || it->first.starts_with(prefix));++it)names.push_back(it->first);
            for(const auto& name:names){auto node=map.extract(name);node.key()=*moved(name);map.insert(std::move(node));}
        };
        move_map(registry.keys);move_map(registry.display_names);move_map(registry.modified_times);move_map(registry.security_descriptors);move_map(registry.classes);
        for(auto* set:{&registry.volatile_keys,&registry.generated_keys}){
            std::vector<std::u16string> names;for(auto it=set->lower_bound(old_path);it!=set->end() && (*it==old_path || it->starts_with(prefix));++it)names.push_back(*it);
            for(const auto& name:names){set->erase(name);set->insert(*moved(name));}
        }
        // handle 的實體路徑改指新位置；邏輯路徑（WOW64 檢視前）的同一層名稱一併替換。
        const auto retarget=[&](RegistryHandle& handle){
            const auto target=moved(handle.path);if(!target)return;const auto rest=handle.path.substr(old_path.size());handle.path=*target;
            auto& logical=handle.logical_path;const auto tail=old_leaf+rest;
            if(logical.size()>tail.size() && logical.ends_with(tail) && logical[logical.size()-tail.size()-1]==u'\\')logical=logical.substr(0,logical.size()-tail.size())+leaf+rest;
        };
        for(auto& [id,handle]:registry.handles){(void)id;retarget(handle);}
        for(auto& [root,handle]:runtime_.registry_predefined_overrides){(void)root;retarget(handle);}
    }
    registry.display_names[new_path]=std::u16string(requested);
    const auto now=runtime_.system_filetime();registry.modified_times[new_path]=now;registry.modified_times[parent]=now;
    mutations.emplace_back(parent,1U);mutations.emplace_back(new_path,1U);return 0;
}
static std::uint32_t registry_type_status(std::uint32_t accepted,std::uint32_t type,std::size_t bytes){
    const auto bit=type<=4?1U<<type:type==7?32U:type==11?64U:0U;
    if(accepted && accepted!=0xffffU && !(accepted&bit))return 1630; // ERROR_UNSUPPORTED_TYPE
    if((accepted==0x18U && bytes!=4) || (accepted==0x48U && bytes!=8))return 13;
    return 0;
}
std::optional<std::uint32_t> WindowsServices::invoke_registry(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
#include "windows_shell_typed_registry.inc"
    if(service.symbol=="DisablePredefinedHandleTableInternal"){
        // (HKEY) → NTSTATUS：kernelbase 內部，停用指定預先定義機碼的快取（RegDisablePredefinedCache 只針對 HKCU、Ex 版針對全部）。
        // HKCU 之後每次依目前的模擬身分重新解析；其他預先定義機碼的路徑固定，清除快取項目即可。不是預先定義機碼時回 STATUS_INVALID_HANDLE。
        const WindowsCall arg(state,memory,service);const auto root=static_cast<std::uint32_t>(arg(0));
        const bool encoded=arg(0)==root || arg(0)==(UINT64_C(0xffffffff00000000)|root);
        if(!encoded || root<0x80000000U || root>0x80000006U || root==0x80000004U){arg.return_to(state,0xc0000008U);return std::nullopt;}
        if(root==0x80000001U)runtime_.registry_user_cache_disabled=true;
        runtime_.registry_predefined_cache.erase(root);arg.return_to(state,0);return std::nullopt;
    }
    if(service.family=="shell32.dll" && service.symbol=="#723"){
        const WindowsCall arg(state,memory,service);
        const auto access=static_cast<std::uint32_t>(arg(0));
        const auto output=arg(1);
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        memory.store(GuestAddress{output},bits,0);
        const auto open_session=[&]() -> std::uint32_t {
            if(!access)return 5;
            constexpr std::uint32_t current_user=0x80000001U;
            constexpr std::u16string_view base=u"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SessionInfo";
            GuestScratch scratch(*this,memory,state);
            const auto slot=scratch.allocate(8);
            if(!slot)return 8;
            if(!nested_service(state,memory,"kernel32.dll","ProcessIdToSessionId",{process_id(),slot}))
                return last_error();
            const auto session=utf8_to_utf16(std::to_string(memory.load(GuestAddress{slot},32)));
            const auto full=scratch.text(std::u16string(base)+u"\\"+session);
            if(!full)return 8;
            auto error=nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{current_user,full,0,access,output});
            if(error!=2 && error!=3)return static_cast<std::uint32_t>(error);

            // 客體首次使用時建立 SessionInfo。只有目前工作階段的子機碼隨工作階段清除。
            const auto parent_name=scratch.text(base);
            const auto child_name=scratch.text(session);
            if(!parent_name || !child_name)return 8;
            error=nested_service(state,memory,"advapi32.dll","RegCreateKeyExW",
                {current_user,parent_name,0,0,0,4U|(access&0x300U),0,slot,0});
            if(error)return static_cast<std::uint32_t>(error);
            const auto parent=memory.load(GuestAddress{slot},bits);
            error=nested_service(state,memory,"advapi32.dll","RegCreateKeyExW",{parent,child_name,0,0,1,access,0,output,0});
            (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{parent});
            return static_cast<std::uint32_t>(error);
        };
        const auto error=open_session();
        arg.return_to(state,error?0x80070000U|(error&0xffffU):0U);
        return std::nullopt;
    }
    // SHGetValue（hkey, subkey, value, type*, data, size*）：開啟子機碼後交給 SHQueryValueEx，與 Windows 相同地把 REG_EXPAND_SZ 展開成 REG_SZ。
    const bool good_boot=service.symbol=="SHGetValueGoodBootA" || service.symbol=="SHGetValueGoodBootW";
    if(good_boot || service.symbol=="SHGetValueA" || service.symbol=="SHGetValueW"){
        const bool wide=service.symbol.ends_with('W');const WindowsCall arg(state,memory,service);const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        if(good_boot && system_metric(memory,67)){ // SM_CLEANBOOT：安全模式下不讀寫查詢參數。
            arg.return_to(state,1); // ERROR_INVALID_FUNCTION
            return std::nullopt;
        }
        std::uint64_t key=arg(0);bool opened=false;std::uint32_t result=0;
        {
            GuestScratch scratch(*this,memory,state);
            if(arg(1)){const auto slot=scratch.allocate(8);memory.store(GuestAddress{slot},bits,0);
                result=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll",wide?"RegOpenKeyExW":"RegOpenKeyExA",{arg(0),arg(1),0,1,slot}));
                if(!result){key=memory.load(GuestAddress{slot},bits);opened=true;}}
            if(!result)result=static_cast<std::uint32_t>(nested_service(state,memory,"shlwapi.dll",wide?"SHQueryValueExW":"SHQueryValueExA",{key,arg(2),0,arg(3),arg(4),arg(5)}));
            if(opened)(void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
        }
        arg.return_to(state,result);return std::nullopt;
    }
    // SHRegGetUSValue：先查 HKCU（除非要求略過）、再查 HKLM，都沒有才用預設資料；查詢沿用 SHGetValue 的完整語義。
    // 參數放進呼叫框架（x64 的第 5、6 個與 Win32 的堆疊槽都屬於被呼叫端），在狀態副本上執行，不影響真正的返回。
    if(service.symbol=="SHRegGetUSValueA" || service.symbol=="SHRegGetUSValueW"){
        static constexpr WindowsServiceDescriptor shell_a{"shlwapi.dll","SHGetValueA",6},shell_w{"shlwapi.dll","SHGetValueW",6};
        const WindowsCall arg(state,memory,service);
        const auto subkey=arg(0),value=arg(1),type=arg(2),data=arg(3),size=arg(4),fallback=arg(6);
        const bool ignore_user=static_cast<std::uint32_t>(arg(5))!=0;const auto fallback_size=static_cast<std::uint32_t>(arg(7));
        std::uint32_t capacity=0;
        if(size){memory.check(GuestAddress{size},4,Access::Write);capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{size},32));}
        const auto query=[&](std::uint32_t root){
            if(size)memory.store(GuestAddress{size},32,capacity);
            GuestState probe=state;const auto sp=state.reg(Gpr::Rsp);
            if(x86_){const std::array<std::uint64_t,6> values{root,subkey,value,type,data,size};for(unsigned i=0;i<6;++i)memory.store(GuestAddress{sp+4+i*4},32,values[i]);}
            else{probe.reg(Gpr::Rcx)=UINT64_C(0xffffffff00000000)|root;probe.reg(Gpr::Rdx)=subkey;probe.reg(Gpr::R8)=value;probe.reg(Gpr::R9)=type;memory.store(GuestAddress{sp+0x28},64,data);memory.store(GuestAddress{sp+0x30},64,size);}
            if(invoke_registry(probe,memory,service.symbol.ends_with("W")?shell_w:shell_a))throw std::logic_error("SHGetValue 意外終止客體");
            return static_cast<std::uint32_t>(probe.reg(Gpr::Rax));
        };
        auto result=ignore_user?2U:query(0x80000001U);
        if(result==2)result=query(0x80000002U);
        if(result==2 && fallback && fallback_size && size){
            const auto count=std::min(capacity,fallback_size);std::vector<std::uint8_t> bytes(count);
            memory.read(GuestAddress{fallback},bytes);if(count){memory.check(GuestAddress{data},count,Access::Write);memory.write(GuestAddress{data},bytes);}
            memory.store(GuestAddress{size},32,count);result=0;
        }
        arg.return_to(state,result);return std::nullopt;
    }
    // 僅登錄 API 家族保留原生堆疊讓出 I/O；其他 consumer 在共同入口等待 store 門閂。
    RegistryIoScope io([&](const auto& work){await_registry_io(state,memory,work);});
    if(service.symbol=="GetCurrentHwProfileA" || service.symbol=="GetCurrentHwProfileW" ||
       service.symbol.starts_with("CM_Get_Hardware_Profile_Info") || service.symbol.starts_with("SetupDiGetHwProfile")){
#include "windows_hardware_profile.inc"
    }
    if(service.symbol=="NtApphelpCacheControl" || service.symbol=="ZwApphelpCacheControl"){
#include "windows_apphelp_cache.inc"
    }
    if(service.symbol=="RegNotifyChangeKeyValue" || service.symbol=="NtNotifyChangeKey")return invoke_registry_notify(state,memory,service);
    if(service.symbol.starts_with("RegSaveKey") || service.symbol.starts_with("RegLoadKey") || service.symbol.starts_with("RegUnLoadKey") || service.symbol.starts_with("RegConnectRegistry") || service.symbol.starts_with("RegRestoreKey") || service.symbol.starts_with("RegReplaceKey") || service.symbol=="NtLoadKey" || service.symbol=="NtLoadKey2" || service.symbol=="NtUnloadKey" || service.symbol=="NtSaveKey" || service.symbol=="NtRestoreKey" || service.symbol=="NtReplaceKey")return invoke_registry_hive(state,memory,service);
    if(service.symbol=="RegGetKeySecurity" || service.symbol=="RegSetKeySecurity")return invoke_registry_security(state,memory,service);
    if(service.family=="ntdll.dll")return invoke_nt_registry(state,memory,service);
    // RemapPredefinedHandleInternal(hkey, override) 是 RegOverridePredefKey 的 kernelbase 內部實作：引數與語義相同，結果以 NTSTATUS 回報。
    const bool native_remap=service.symbol=="RemapPredefinedHandleInternal";
    const WindowsCall arg(state,memory,service);const auto symbol=native_remap?decltype(service.symbol){"RegOverridePredefKey"}:service.symbol;auto& registry=runtime_.registry;
    const bool rsa_registration=service.family=="rsaenh.dll" || service.family=="rsabase.dll";
    using Classes=std::span<const com_registry::ClassEntry>;
    const auto inproc_registration=[&]() -> std::pair<Classes,std::u16string(*)()>{
        if(service.family=="quartz.dll")return {quartz::classes,quartz::server_path};
        if(service.family=="qasf.dll")return {qasf::classes,qasf::server_path};
        if(service.family=="ddraw.dll")return {ddraw::classes,ddraw::server_path};
        if(service.family=="ddrawex.dll")return {ddraw::extended_classes,ddraw::extended_server_path};
        if(service.family=="d3dxof.dll")return {dxfile::classes,dxfile::server_path};
        if(service.family=="oleacc.dll")return {oleacc::classes,oleacc::server_path};
        return {};
    }();
    const bool proxy_registration=service.family=="rpcrt4.dll";
    const bool self_registration=rsa_registration || inproc_registration.second || proxy_registration;
    bool retained_registration=false;
    const bool batch=self_registration || (service.family=="applejuice-registry.dll" && symbol=="ApplyRegistryChanges");
    const auto return_status=[&](std::uint32_t code){
        if(native_remap)code=registry_native_status(code);
        if(self_registration && code && !(code&0x80000000U))code=0x80070000U|(code&0xffffU);
        else if(!code && retained_registration)code=1; // DllUnregisterServer 的 S_FALSE 仍提交已移除的值。
        arg.return_to(state,code);
    };
    auto operation_name=symbol;
    std::optional<std::uint64_t> transaction_handle;
    const bool create_transacted=symbol.starts_with("RegCreateKeyTransacted");
    const bool open_transacted=symbol.starts_with("RegOpenKeyTransacted");
    const bool delete_transacted=symbol.starts_with("RegDeleteKeyTransacted");
    if(create_transacted || open_transacted || delete_transacted){
        const unsigned handle_index=create_transacted?9U:open_transacted?5U:4U;
        if(arg(handle_index+1) || (delete_transacted && !arg(1))){
            return_status(87);return std::nullopt;
        }
        transaction_handle=arg(handle_index);
        if(create_transacted)operation_name=symbol.ends_with('W')?"RegCreateKeyExW":"RegCreateKeyExA";
        else if(open_transacted)operation_name=symbol.ends_with('W')?"RegOpenKeyExW":"RegOpenKeyExA";
        else operation_name=symbol.ends_with('W')?"RegDeleteKeyExW":"RegDeleteKeyExA";
    }
    const bool ordinary_child=symbol.starts_with("RegOpenKey") || symbol.starts_with("RegCreateKey") ||
        (symbol.starts_with("RegDeleteKey") && !symbol.starts_with("RegDeleteKeyValue"));
    const bool atomic_write=batch || symbol=="RegSetValueA" || symbol=="RegSetValueW" ||
                            symbol.starts_with("RegSetKeyValue") || symbol.starts_with("RegDeleteKeyValue");
    try {
    RegistryKtmAccess ktm;
    if(transaction_handle || (symbol.starts_with("Reg") && symbol!="RegCloseKey" && !ordinary_child))
        ktm=open_registry_ktm(arg(0),transaction_handle);
    if(ktm.error){return_status(ktm.error);return std::nullopt;}
    if(ktm.working && (symbol=="RegRenameKey" || symbol=="RegOverridePredefKey" ||
                       symbol.starts_with("RegLoad") || symbol.starts_with("RegConnect"))){
        return_status(50);return std::nullopt;
    }
    RegistryKtmView ktm_view(registry,ktm.working);
    const bool get_value=symbol.starts_with("RegGetValue"),legacy_query=symbol=="RegQueryValueA" || symbol=="RegQueryValueW";
    const auto query_flags=get_value?static_cast<std::uint32_t>(arg(3)):0U;
    const auto zero_capacity=get_value && (query_flags&0x20000000U) && arg(5) && arg(6)?memory.load(GuestAddress{arg(6)},32):0;
    const auto zero_failure=[&](std::uint32_t result){if(result && zero_capacity){if(zero_capacity>memory.limit())throw HostCallFault("登錄值輸出超過記憶體上限");memory.write(GuestAddress{arg(5)},std::vector<std::uint8_t>(static_cast<std::size_t>(zero_capacity)));}};
    if(symbol=="RegDisablePredefinedCache" || symbol=="RegDisablePredefinedCacheEx"){
        runtime_.registry_user_cache_disabled=true;runtime_.registry_predefined_cache.erase(0x80000001U);
        if(symbol.ends_with("Ex")){runtime_.registry_cache_disabled=true;runtime_.registry_predefined_cache.clear();}
        arg.return_to(state,0);return std::nullopt;
    }
    if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
    const bool readonly=symbol.starts_with("RegOpen") || symbol.starts_with("RegQuery") || symbol.starts_with("RegGet") ||
        symbol.starts_with("RegEnum") || symbol=="RegCloseKey" || symbol=="RegNotifyChangeKeyValue";
    const auto physical_store=ktm.working?std::filesystem::path{}:registry_file_;
    auto transaction=std::make_unique<RegistryTransaction>(registry,physical_store,ktm.working?nullptr:&registry_store_cache_,readonly);
    if(transaction->error){zero_failure(transaction->error);return_status(transaction->error);return std::nullopt;}
    if(!ktm.working){
        restore_app_hives(registry);
        refresh_processor_registry(registry,memory.processor_count(),guest_processor_information(memory));
        refresh_vc_runtime_registry(registry);
        refresh_directx_registry(registry,gpu_memory_budget(true).budget);
        poll_registry_notifications(false,{},0,&memory);
    }
    initialize_registry_views(registry);
    std::vector<std::pair<std::u16string,std::uint32_t>> mutations;
    bool changed=false;
    const bool reversible=atomic_write || ktm.working;
    auto before_transaction=(!reversible && registry_file_.empty()) || readonly?RegistryState{}:registry;
    struct KeyValueRollback {
        RegistryState& target;RegistryState& before;bool& changed;bool enabled;bool batch;bool accepted{};
        ~KeyValueRollback(){if(enabled && (batch || changed) && !accepted)target=std::move(before);}
    } rollback{registry,before_transaction,changed,reversible && !readonly,batch || ktm.working};
    const auto done=[&](std::uint32_t result)->std::optional<std::uint32_t>{
        if(!ktm.working){
            if(!result && changed){result=commit_registry_transaction(*transaction);if(result && !registry_file_.empty())registry=before_transaction;if(!result && !app_hives_.empty())result=persist_app_hives();}
            if(!result){for(const auto& [path,filter]:mutations)poll_registry_notifications(false,path,filter,&memory);poll_registry_notifications(false,{},0,&memory);}
        }
        rollback.accepted=!result;zero_failure(result);return_status(result);return std::nullopt;
    };
    if(get_value){
        if((query_flags&~0x3003ffffU) || (query_flags&0x30000U)==0x30000U || ((query_flags&0xffffU)!=0xffffU && (query_flags&0xff80U)))return done(87);
        if((query_flags&0xffffU)!=0xffffU && (query_flags&4U) && !(query_flags&0x10000000U))return done(87);
    }
    initialize_tokens();
    const auto user_hive=[&](std::uint64_t id){auto sid=utf8_to_utf16(token_user_sid_string(id));if(!sid.empty())sid[0]=u's';return std::u16string(1,3)+u"\\"+sid;};
    const auto primary_hive=user_hive(1);
    // 保留既有 HKCU 的儲存路徑，HKEY_USERS\SID 透過同一解析器對應，避免搬動使用者資料。
    const auto canonical=[&](const std::u16string& path){return path==primary_hive || path.starts_with(primary_hive+u"\\")?std::u16string(1,1)+path.substr(primary_hive.size()):path;};
    registry.keys.try_emplace(std::u16string(1,1));registry.keys.try_emplace(std::u16string(1,3));registry.keys.try_emplace(primary_hive);
    registry.display_names[primary_hive]=utf8_to_utf16(token_user_sid_string(1));
    if(symbol=="RegOpenCurrentUser"){
        const auto access=static_cast<std::uint32_t>(arg(0));
        if(!arg(1) || (access&0x300U)==0x300U)return done(87);
        if(access&~0xf30f033fU)return done(50);
        if(registry.handles.size()>=4096)return done(8);
        memory.check(GuestAddress{arg(1)},x86_?4:8,Access::Write);const auto token=registry.next_handle++;
        const auto path=registry_current_user_path();const auto granted=registry_security_access(path,access);
        registry.handles.emplace(token,RegistryHandle{path,granted,registry_view(access,x86_),path});memory.store(GuestAddress{arg(1)},x86_?32:64,token);return done(0);
    }
    if(symbol.starts_with("RegLoadAppKey")){
        // (lpFile, phkResult, samDesired, dwOptions, Reserved)：不需備份／還原權限；檔案不存在時建立空 hive。dwOptions 只接受 REG_PROCESS_APPKEY。
        const auto access=static_cast<std::uint32_t>(arg(2)),options=static_cast<std::uint32_t>(arg(3));
        if(!arg(0) || !arg(1) || static_cast<std::uint32_t>(arg(4)) || (options&~1U) || (access&0x300U)==0x300U)return done(87);
        if(access&~0xf30f033fU)return done(50);
        const auto source=symbol.ends_with("W")?read_utf16(memory,GuestAddress{arg(0)},32768):ansi_to_utf16(read_ansi(memory,arg(0),32768));if(source.empty())return done(87);
        if(registry.handles.size()>=4096)return done(8);memory.check(GuestAddress{arg(1)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(1)},x86_?32:64,0);
        std::u16string root;std::uint32_t status=0;
        try{status=load_app_hive(source,(options&1U)!=0,root);}catch(const registry_hive::Error& error){status=error.code;}
        if(status)return done(status);
        std::uint32_t granted=0;try{granted=registry_security_access(root,access);}catch(...){release_app_hives();throw;}
        const auto handle=registry.next_handle++;registry.handles.emplace(handle,RegistryHandle{root,granted,RegistryView::Native64,root});memory.store(GuestAddress{arg(1)},x86_?32:64,handle);return done(0);
    }
    if(symbol=="RegOpenUserClassesRoot"){
        // (hToken, dwOptions, samDesired, phkResult)：權杖使用者的 HKCU\Software\Classes（HKCR 合併檢視的使用者部分）；權杖需 TOKEN_QUERY。
        const auto access=static_cast<std::uint32_t>(arg(2));
        if(!arg(3) || static_cast<std::uint32_t>(arg(1)) || (access&0x300U)==0x300U)return done(87);
        if(access&~0xf30f033fU)return done(50);
        const auto token_access=runtime_.token_handles.find(arg(0));if(token_access==runtime_.token_handles.end())return done(6);if(!(token_access->second&8U))return done(5);
        if(registry.handles.size()>=4096)return done(8);memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);
        const auto path=registry_user_root(registry,token_user_sid_string(runtime_.token_handle_objects.at(arg(0))),token_user_sid_string(1))+u"\\software\\classes";
        if(!registry.keys.contains(path))return done(2);
        const auto granted=registry_security_access(path,access);const auto handle=registry.next_handle++;
        registry.handles.emplace(handle,RegistryHandle{path,granted,registry_view(access,x86_),path});memory.store(GuestAddress{arg(3)},x86_?32:64,handle);return done(0);
    }
    const auto& caller=arg;
    const auto& finish_transaction=done;
    const auto operation=[&](std::string_view symbol,std::span<const std::uint64_t> supplied)->std::optional<std::uint32_t>{
    const auto arg=[&](unsigned i){return supplied.empty()?caller(i):supplied[i];};
    const RegistryHandle* traced_key=nullptr; // 平台查詢追蹤用：已解析的機碼。
    const auto done=[&](std::uint32_t status){
        if(detail::platform_query_trace())trace_registry_query(memory,symbol,traced_key,[&](unsigned i){return arg(i);},status);
        return batch?std::optional{status}:finish_transaction(status);};
    const bool legacy_set=symbol=="RegSetValueA" || symbol=="RegSetValueW";
    const bool set_key_value=legacy_set || symbol.starts_with("RegSetKeyValue"),delete_key_value=symbol.starts_with("RegDeleteKeyValue");
    const bool key_value=set_key_value || delete_key_value;
    const auto root=static_cast<std::uint32_t>(arg(0));
    const bool root_encoding=arg(0)==root || arg(0)==(UINT64_C(0xffffffff00000000)|root);
    const bool predefined=root_encoding && root>=0x80000000U && root<=0x80000006U && root!=0x80000004U;
    if(symbol=="RegOverridePredefKey"){
        // (hKey, hNewHKey)：本程序之後對該預先定義機碼的存取改用 hNewHKey 所指的機碼（複製路徑與存取權，呼叫端可關閉原 handle）；NULL 恢復預設。
        if(!predefined)return done(6);
        if(!arg(1)){runtime_.registry_predefined_overrides.erase(root);return done(0);}
        const auto target_transaction=open_registry_ktm(arg(1),{});
        if(target_transaction.owner || target_transaction.error)return done(87);
        const auto target_root=static_cast<std::uint32_t>(arg(1));
        if((arg(1)==target_root || arg(1)==(UINT64_C(0xffffffff00000000)|target_root)) && target_root>=0x80000000U && target_root<=0x80000006U)return done(87);
        const auto target=registry.handles.find(arg(1));if(target==registry.handles.end())return done(6);if(!registry.keys.contains(target->second.path))return done(1018);
        runtime_.registry_predefined_overrides.insert_or_assign(root,target->second);return done(0);
    }
    RegistryHandle handle;
    if(const auto overridden=predefined?runtime_.registry_predefined_overrides.find(root):runtime_.registry_predefined_overrides.end();overridden!=runtime_.registry_predefined_overrides.end())handle=overridden->second;
    else if(predefined) {
        const bool cache=!runtime_.registry_cache_disabled && !(root==0x80000001U && runtime_.registry_user_cache_disabled);
        const auto found=runtime_.registry_predefined_cache.find(root);
        handle.path=cache && found!=runtime_.registry_predefined_cache.end()?found->second:root==0x80000001U?registry_current_user_path(true):std::u16string(1,static_cast<char16_t>(root&255));
        if(cache)runtime_.registry_predefined_cache[root]=handle.path;handle.access=0xf003f;handle.view=registry_view(0,x86_);handle.logical_path=handle.path;registry.keys.try_emplace(handle.path);
    }
    else {
        const auto found=registry.handles.find(arg(0));if(found==registry.handles.end())return done(6);handle=found->second;
    }
    traced_key=&handle;
    if(symbol=="RegCloseKey"){
        if(!predefined){
            close_registry_ktm(arg(0));
            registry.handles.erase(arg(0));runtime_.handle_flags.erase(arg(0));
            if(!app_hives_.empty())release_app_hives();
            // 批次內用來查詢既有值的 handle 不對外公開。提交前不能把部分變更通知觀察者。
            if(!batch)poll_registry_notifications(false,{},0,&memory);
        }
        return done(0);
    }
    if(!registry.keys.contains(handle.path))return done(1018);
    // Windows 7 起使用共享鍵及 WOW64 重導向，不再對任何鍵進行 reflection。
    // 仍驗證 handle／存活鍵及輸出記憶體；啟用或停用不改變共享鍵語義。
    if(symbol=="RegDisableReflectionKey" || symbol=="RegEnableReflectionKey" || symbol=="RegQueryReflectionKey"){
        if(symbol=="RegQueryReflectionKey"){if(!arg(1))return done(87);memory.store(GuestAddress{arg(1)},32,1);}
        return done(0);
    }
    const auto modified=[&](const std::u16string& path){changed=true;registry.modified_times[path]=runtime_.system_filetime();};
    const bool wide=symbol.ends_with("W");
    const auto name=[&](std::uint64_t pointer) {
        auto value=pointer?(wide?read_utf16(memory,GuestAddress{pointer}):ansi_to_utf16(read_ansi(memory,pointer,32768))):std::u16string{};
        for(auto& c:value)c=unicode_case_unit(c,false);
        return value;
    };
    // 相對開啟及刪除檢查目標鍵；不可先要求 hive 根具有 MAXIMUM_ALLOWED。
    // 僅直接操作 predefined 鍵時，才解析目前身分對該鍵持有的能力。
    const bool relative_open=symbol.starts_with("RegOpenKey") || symbol.starts_with("RegCreateKey") || (symbol.starts_with("RegDeleteKey") && !delete_key_value) || (set_key_value && !name(arg(1)).empty());
    const bool relative_query=(symbol.starts_with("SHGetValue") || get_value || legacy_query || delete_key_value) && !name(arg(1)).empty();
    if(predefined && !relative_open && !relative_query)handle.access=registry_security_access(handle.path,0x02000000U);
    if(symbol.starts_with("RegQueryMultipleValues"))return done(query_registry_multiple_values(memory,caller,handle,false,wide));
    if(symbol=="RegFlushKey"){if(!(handle.access&1U))return done(5);if(ktm.working)return done(0);if(const auto error=flush_registry_hives())return done(error);return done(transaction->flush());}
    if(key_value && !predefined && !(handle.access&2))return done(5);
    std::vector<std::uint8_t> legacy_data;
    if(legacy_set){
        // 舊 API 的 cbData 不參與長度計算；在建立子鍵前驗證完整 REG_SZ。
        if(static_cast<std::uint32_t>(arg(2))!=1 || !arg(3))return done(87);
        if(wide)legacy_data=utf16_bytes(read_utf16(memory,GuestAddress{arg(3)},output_limit/2));
        else {const auto text=read_ansi(memory,arg(3),output_limit);legacy_data.assign(text.begin(),text.end());legacy_data.push_back(0);}
        if(legacy_data.size()>output_limit)return done(8);
    }else if(set_key_value){const auto size=static_cast<std::uint32_t>(arg(5));if(size>output_limit)return done(8);if(size && !arg(4))return done(87);if(size)memory.check(GuestAddress{arg(4)},size,Access::Read);}
    if(symbol.starts_with("RegQueryInfoKey")){
        if(!(handle.access&1))return done(5);
        if(arg(3) || (arg(1) && !arg(2)))return done(87);
        const auto capacity=arg(2)?memory.load(GuestAddress{arg(2)},32):0;
        const auto class_item=registry.classes.find(handle.path);const auto class_name=class_item==registry.classes.end()?std::u16string{}:class_item->second;
        const auto class_text=wide?std::string{}:utf16_to_ansi(class_name);const auto class_length=wide?class_name.size():class_text.size();
        std::uint64_t subkeys=0,maxkey=0,maxclass=0,maxname=0,maxdata=0;
        for(const auto& path:registry_subkeys(registry,handle)){
            ++subkeys;const auto display=registry.display_names.contains(path)?registry.display_names.at(path):path.substr(path.find_last_of(u'\\')+1);maxkey=std::max<std::uint64_t>(maxkey,wide?display.size():utf16_to_ansi(display).size());
            if(const auto item=registry.classes.find(path);item!=registry.classes.end())maxclass=std::max<std::uint64_t>(maxclass,wide?item->second.size():utf16_to_ansi(item->second).size());
        }
        const auto& values=registry.keys.at(handle.path);
        for(const auto& [entry,value]:values){maxname=std::max<std::uint64_t>(maxname,wide?entry.size():utf16_to_ansi(entry).size());std::uint64_t size=value.bytes.size();if(!wide && (value.type==1 || value.type==2 || value.type==7) && !(size%2)){std::u16string text;for(std::size_t i=0;i<value.bytes.size();i+=2)text.push_back(static_cast<char16_t>(value.bytes[i]|(static_cast<unsigned>(value.bytes[i+1])<<8)));size=utf16_to_ansi(text).size();}maxdata=std::max(maxdata,size);}
        for(unsigned i:{2U,4U,5U,6U,7U,8U,9U,10U})if(arg(i))memory.check(GuestAddress{arg(i)},4,Access::Write);
        if(arg(11))memory.check(GuestAddress{arg(11)},8,Access::Write);
        if(arg(1) && capacity)memory.check(GuestAddress{arg(1)},wide?2:1,Access::Write);
        const std::array<std::pair<unsigned,std::uint64_t>,8> outputs{{{2,class_length},{4,subkeys},{5,maxkey},{6,maxclass},{7,values.size()},{8,maxname},{9,maxdata},{10,registry_security_descriptor(handle.path).size()}}};
        for(const auto& [index,value]:outputs)if(arg(index))memory.store(GuestAddress{arg(index)},32,value);
        if(arg(11))memory.store(GuestAddress{arg(11)},64,registry.modified_times.contains(handle.path)?registry.modified_times.at(handle.path):runtime_.filetime_base);
        if(arg(1)){if(capacity<=class_length)return done(234);if(wide)memory.write(GuestAddress{arg(1)},utf16_bytes(class_name));else{std::vector<std::uint8_t> bytes(class_text.begin(),class_text.end());bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}}
        return done(0);
    }
    if(symbol.starts_with("RegEnumValue")){
        if(!(handle.access&1))return done(5);
        if(!arg(2) || !arg(3) || arg(4) || (arg(6) && !arg(7)))return done(87);
        const auto& values=registry.keys.at(handle.path);const auto index=static_cast<std::uint32_t>(arg(1));if(index>=values.size())return done(259);
        const auto item=std::next(values.begin(),index);const auto& value=item->second;const auto& display=value.display_name.empty()?item->first:value.display_name;
        const auto text=utf16_to_ansi(display);const auto length=wide?display.size():text.size();const auto capacity=memory.load(GuestAddress{arg(3)},32),data_capacity=arg(7)?memory.load(GuestAddress{arg(7)},32):0;
        auto data=value.bytes;
        if(!wide && (value.type==1 || value.type==2 || value.type==7)){
            if(data.size()%2)return done(13);std::u16string chars;for(std::size_t i=0;i<data.size();i+=2)chars.push_back(static_cast<char16_t>(data[i]|(static_cast<unsigned>(data[i+1])<<8)));
            const auto converted=utf16_to_ansi(chars);data.assign(converted.begin(),converted.end());
        }
        memory.check(GuestAddress{arg(3)},4,Access::Write);if(arg(5))memory.check(GuestAddress{arg(5)},4,Access::Write);if(arg(7))memory.check(GuestAddress{arg(7)},4,Access::Write);
        const bool name_fits=capacity>length,data_fits=!arg(6) || data_capacity>=data.size();
        if(name_fits)memory.check(GuestAddress{arg(2)},(length+1)*(wide?2:1),Access::Write);
        if(name_fits && data_fits && arg(6))memory.check(GuestAddress{arg(6)},data.size(),Access::Write);
        if(arg(5))memory.store(GuestAddress{arg(5)},32,value.type);if(arg(7))memory.store(GuestAddress{arg(7)},32,data.size());
        if(!name_fits)return done(234);
        if(wide)memory.write(GuestAddress{arg(2)},utf16_bytes(display));else{std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{arg(2)},bytes);}
        memory.store(GuestAddress{arg(3)},32,length);if(!data_fits)return done(234);if(arg(6))memory.write(GuestAddress{arg(6)},data);return done(0);
    }
    if(symbol.starts_with("RegEnumKey")){
        const bool extended=symbol.starts_with("RegEnumKeyEx");
        if(extended && (!arg(3) || arg(4) || (arg(5) && !arg(6))))return done(87);
        if(!(handle.access&8))return done(5);std::vector<std::u16string> children;const auto physical_children=registry_subkeys(registry,handle);
        for(const auto& path:physical_children)children.push_back(registry.display_names.contains(path)?registry.display_names.at(path):path.substr(path.find_last_of(u'\\')+1));
        const auto index=static_cast<std::uint32_t>(arg(1));if(index>=children.size())return done(259);
        const auto text=utf16_to_ansi(children[index]);const auto size=wide?children[index].size():text.size();const auto capacity=extended?memory.load(GuestAddress{arg(3)},32):arg(3);if(capacity<=size)return done(234);
        if(extended && arg(5) && !memory.load(GuestAddress{arg(6)},32))return done(234);
        if(!arg(2))return done(87);
        memory.check(GuestAddress{arg(2)},(size+1)*(wide?2:1),Access::Write);
        if(extended){memory.check(GuestAddress{arg(3)},4,Access::Write);if(arg(6))memory.check(GuestAddress{arg(6)},4,Access::Write);if(arg(7))memory.check(GuestAddress{arg(7)},8,Access::Write);if(arg(5))memory.check(GuestAddress{arg(5)},wide?2:1,Access::Write);}
        if(wide)memory.write(GuestAddress{arg(2)},utf16_bytes(children[index]));else {std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{arg(2)},bytes);}
        if(extended){memory.store(GuestAddress{arg(3)},32,size);if(arg(6))memory.store(GuestAddress{arg(6)},32,0);if(arg(5))memory.store(GuestAddress{arg(5)},wide?16:8,0);
            if(arg(7)){const auto& path=physical_children[index];memory.store(GuestAddress{arg(7)},64,registry.modified_times.contains(path)?registry.modified_times.at(path):runtime_.filetime_base);}}
        return done(0);
    }
    const bool shell_query=symbol.starts_with("SHGetValue");
    if(shell_query || get_value || legacy_query || delete_key_value){
        const auto subkey=name(arg(1));
        if(!subkey.empty()){
            const auto logical=canonical(registry_logical_path(handle)+u"\\"+subkey);
            const auto view=delete_key_value?handle.view:get_value?registry_view(query_flags>>8,x86_):registry_view(0,x86_);
            handle.path=registry_view_path(logical,view);handle.view=view;handle.logical_path=logical;
            if(registry.keys.contains(handle.path))handle.access=registry_security_access(handle.path,delete_key_value?2U:1U);
        }
        if(!registry.keys.contains(handle.path))return done(2);
    }
    if(symbol=="RegRenameKey"){
        // (hKey, lpSubKeyName, lpNewKeyName)：只有 Unicode 版本；子機碼以 KEY_WRITE 開啟後改名，與 NtRenameKey 共用實作。
        if(!arg(2))return done(87);
        const auto wide_text=[&](std::uint64_t pointer){return pointer?read_utf16(memory,GuestAddress{pointer},32768):std::u16string{};};
        auto subkey=wide_text(arg(1));for(auto& c:subkey)c=unicode_case_unit(c,false);const auto new_name=wide_text(arg(2));
        RegistryHandle target=handle;
        if(!subkey.empty()){
            const auto logical=canonical(registry_logical_path(handle)+u"\\"+subkey);target.path=registry_view_path(logical,handle.view);target.logical_path=logical;
            if(!registry.keys.contains(target.path))return done(2);target.access=registry_security_access(target.path,0x20006U);
        }else if(predefined)target.access=registry_security_access(target.path,0x20006U);
        const auto status=rename_registry_key(target,new_name,mutations);
        if(status)return done(status==0xc000000dU?87U:status==0xc0000034U?2U:status==0xc000017cU?1018U:5U);
        changed=true;return done(0);
    }
    const auto key_name=legacy_query?std::u16string{}:name(arg(shell_query || get_value || delete_key_value?2:1));
    if(symbol.starts_with("RegDeleteTree") || symbol.starts_with("SHDeleteKey")){
        constexpr std::uint32_t required=0x10009U; // DELETE、KEY_ENUMERATE_SUB_KEYS、KEY_QUERY_VALUE。
        const bool child=!key_name.empty();
        // 指定子機碼時以相對路徑重新開啟子機碼，只看各機碼本身的安全性，不需要父控制代碼的權限；
        // 未指定時就地清空 hKey，需要它的 DELETE、列舉與查詢權限。
        if(!child && (handle.access&required)!=required)return done(5);
        const auto path=child?registry_view_path(canonical(registry_logical_path(handle)+u"\\"+key_name),handle.view):handle.path;
        const auto target=registry.keys.find(path);if(target==registry.keys.end())return done(2);
        const auto prefix=path+u"\\";
        for(const auto& [mount,info]:registry.hives){(void)info;if((child && mount==path) || mount.starts_with(prefix))return done(5);}
        // 刪除的機碼連同其值一起移除；只有就地清空 hKey 本身的值需要 KEY_SET_VALUE。先檢查整棵樹，不能刪到一半才發現權限不足。
        if(!child && !target->second.empty() && !(handle.access&2))return done(5);
        if(child)(void)registry_security_access(path,required);
        for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);++item)(void)registry_security_access(item->first,required);
        mutations.emplace_back(handle.path,child?1U:5U);modified(handle.path);
        const auto remove_values=[&](auto& values){for(const auto& [value_name,value]:values){(void)value_name;registry.bytes-=value.bytes.size();--registry.values;}};
        auto item=registry.keys.lower_bound(prefix);
        while(item!=registry.keys.end() && item->first.starts_with(prefix)){
            remove_values(item->second);registry.security_descriptors.erase(item->first);registry.display_names.erase(item->first);registry.modified_times.erase(item->first);registry.classes.erase(item->first);registry.volatile_keys.erase(item->first);item=registry.keys.erase(item);
        }
        remove_values(target->second);
        if(child){registry.security_descriptors.erase(path);registry.display_names.erase(path);registry.modified_times.erase(path);registry.classes.erase(path);registry.volatile_keys.erase(path);registry.keys.erase(target);}else target->second.clear();
        return done(0);
    }
    if(symbol.starts_with("RegDeleteKey") && !delete_key_value){
        const auto flags=symbol.starts_with("RegDeleteKeyEx")?static_cast<std::uint32_t>(arg(2)):0U;
        if(symbol.starts_with("RegDeleteKeyEx") && (arg(3) || (flags&~0x300U) || flags==0x300))return done(87);
        const auto path=registry_view_path(canonical(registry_logical_path(handle)+u"\\"+key_name),registry_view(flags,x86_));const auto found=registry.keys.find(path);if(found==registry.keys.end())return done(2);
        if(registry.hives.contains(path))return done(5);
        (void)registry_security_access(path,0x10000U);
        for(const auto& [p,v]:registry.keys){(void)v;if(p.starts_with(path+u"\\"))return done(5);}
        for(const auto& [n,v]:found->second){(void)n;registry.bytes-=v.bytes.size();--registry.values;}registry.keys.erase(found);registry.security_descriptors.erase(path);registry.display_names.erase(path);registry.modified_times.erase(path);registry.classes.erase(path);registry.volatile_keys.erase(path);modified(handle.path);mutations.emplace_back(handle.path,symbol.starts_with("RegDeleteKey")?1U:4U);return done(0);
    }
    if(symbol.starts_with("RegOpenKey") || symbol.starts_with("RegCreateKey") || (set_key_value && !key_name.empty())) {
        const bool create=symbol.starts_with("RegCreate") || set_key_value;
        const bool legacy=symbol=="RegOpenKeyA" || symbol=="RegOpenKeyW" || symbol=="RegCreateKeyA" || symbol=="RegCreateKeyW";
        const auto access=set_key_value?2U:legacy?0x02000000U:static_cast<std::uint32_t>(arg(create?5:3));
        const auto output=set_key_value?0:arg(legacy?2:create?7:4),disposition=create && !legacy && !set_key_value?arg(8):0;
        std::u16string requested_class;
        if(create && !legacy && !set_key_value && arg(3)){requested_class=wide?read_utf16(memory,GuestAddress{arg(3)},32768):ansi_to_utf16(read_ansi(memory,arg(3),32768));if(requested_class.size()>32767)return done(87);}
        if((!legacy && !set_key_value && static_cast<std::uint32_t>(arg(2))) || (!output && !set_key_value) || (access&0x300)==0x300)return done(87);
        if((access&~0xf30f033fU) || (create && !legacy && !set_key_value && static_cast<std::uint32_t>(arg(4))>1))return done(50);
        if(output)memory.check(GuestAddress{output},x86_?4:8,Access::Write);if(disposition)memory.check(GuestAddress{disposition},4,Access::Write);
        bool inherit=false;security::SecurityDescriptor explicit_descriptor;
        if(create && !legacy && !set_key_value && arg(6)){const auto sa=arg(6);const auto size=x86_?12U:24U;memory.check(GuestAddress{sa},size,Access::Read);if(memory.load(GuestAddress{sa},32)!=size)return done(87);inherit=memory.load(GuestAddress{sa+(x86_?8:16)},32)!=0;const auto sd=memory.load(GuestAddress{sa+(x86_?4:8)},x86_?32:64);if(sd)explicit_descriptor=security::read_descriptor(memory,sd,x86_,true);}
        if(create && legacy && predefined && key_name.empty()){(void)registry_security_access(handle.path,access);memory.store(GuestAddress{output},x86_?32:64,arg(0));return done(0);}
        if(key_name.empty() && (predefined || legacy) && !create) {(void)registry_security_access(handle.path,access);memory.store(GuestAddress{output},x86_?32:64,arg(0));return done(0);}
        std::vector<std::u16string> paths;auto logical=registry_logical_path(handle);std::size_t start=0;
        while(start<key_name.size()) {
            const auto end=key_name.find(u'\\',start),count=(end==std::u16string::npos?key_name.size():end)-start;
            if(!count || count>255 || paths.size()>=128)return done(87);
            logical+=u'\\';logical.append(key_name,start,count);logical=canonical(logical);paths.push_back(logical);
            if(end==std::u16string::npos)break;start=end+1;
        }
        const auto view=set_key_value?handle.view:registry_view(access,x86_);const auto path=registry_view_path(logical,view);
        paths.clear();for(std::size_t pos=2;pos<=path.size();){const auto end=path.find(u'\\',pos),stop=end==path.npos?path.size():end;paths.push_back(path.substr(0,stop));if(end==path.npos)break;pos=end+1;}
        const bool existed=registry.keys.contains(path);
        const bool volatile_key=create && !legacy && !set_key_value && arg(4)!=0;
        if(create && !existed && !volatile_key)for(const auto& parent:registry.volatile_keys)if(path.starts_with(parent+u"\\"))return done(1021);
        if(!existed && !create)return done(2);
        if((!set_key_value && registry.handles.size()>=4096) || (create && registry.keys.size()+paths.size()>4096))return done(8);
        std::map<std::u16string,std::vector<std::uint8_t>> created_descriptors;
        if(create && !existed)for(const auto& created:paths)if(!registry.keys.contains(created)){
            const auto parent=created.substr(0,created.find_last_of(u'\\'));
            const auto& parent_descriptor=created_descriptors.contains(parent)?created_descriptors.at(parent):registry_security_descriptor(parent);
            (void)object_security_access(parent_descriptor,4U,{0x20019U,0x20006U,0x20019U,0xf003fU});
            created_descriptors.emplace(created,registry_creation_descriptor(parent_descriptor,created==path?explicit_descriptor:security::SecurityDescriptor{}));
        }
        const auto granted=created_descriptors.contains(path)?object_security_access(created_descriptors.at(path),access&~0x300U,{0x20019U,0x20006U,0x20019U,0xf003fU}):registry_security_access(path,access);
        if(create){const auto requested=arg(1)?(wide?read_utf16(memory,GuestAddress{arg(1)}):ansi_to_utf16(read_ansi(memory,arg(1)))):std::u16string{};const auto original=registry_view_path(registry_logical_path(handle)+(requested.empty()?std::u16string{}:u"\\"+requested),view);for(const auto& parent:paths){const auto inserted=registry.keys.try_emplace(parent).second;if(inserted)mutations.emplace_back(parent.substr(0,parent.find_last_of(u'\\')),1);const auto pos=parent.find_last_of(u'\\')+1;registry.display_names.try_emplace(parent,original.substr(pos,parent.size()-pos));}}
        if(create && !existed){for(const auto& created:paths)if(!registry.modified_times.contains(created))modified(created);modified(handle.path);}
        if(create && !existed){if(volatile_key)for(const auto& created:paths)if(created_descriptors.contains(created))registry.volatile_keys.insert(created);
            if(!requested_class.empty())registry.classes[path]=std::move(requested_class);}
        for(auto& [created,descriptor]:created_descriptors)registry.security_descriptors[created]=std::move(descriptor);
        if(set_key_value){handle=RegistryHandle{path,granted,view,logical};}
        else {
        const auto token=registry.next_handle++;
        registry.handles.emplace(token,RegistryHandle{path,granted,view,logical});
        if(ktm.owner)bind_registry_ktm(token,ktm.owner);
        else if(inherit)runtime_.handle_flags[token]=1;
        memory.store(GuestAddress{output},x86_?32:64,token);if(disposition)memory.store(GuestAddress{disposition},32,existed?2:1);return done(0);
        }
    }
    auto& values=registry.keys.at(handle.path);
    const auto value_name=legacy_set?std::u16string{}:set_key_value?name(arg(2)):key_name;
    if(symbol.starts_with("RegDeleteValue") || delete_key_value) {
        if(!(handle.access&2))return done(5);
        const auto found=values.find(value_name);if(found==values.end())return done(2);
        registry.bytes-=found->second.bytes.size();--registry.values;values.erase(found);modified(handle.path);mutations.emplace_back(handle.path,4U);return done(0);
    }
    if(!shell_query && !get_value && !legacy_query && !key_value && arg(2))return done(87);
    if(symbol.starts_with("RegSetValueEx") || set_key_value) {
        if(!(handle.access&2))return done(5);
        const auto type=static_cast<std::uint32_t>(arg(legacy_set?2:3));
        const auto size=legacy_set?static_cast<std::uint32_t>(legacy_data.size()):static_cast<std::uint32_t>(arg(5));
        if(size>output_limit)return done(8);if(!legacy_set && size && !arg(4))return done(87);
        std::vector<std::uint8_t> data=legacy_set?std::move(legacy_data):std::vector<std::uint8_t>(size);
        if(!legacy_set && size)memory.read(GuestAddress{arg(4)},data);
        if(!wide && (type==1 || type==2 || type==7)) {
            const auto converted=ansi_to_utf16(std::string(data.begin(),data.end()));data.clear();
            for(const auto c:converted){data.push_back(static_cast<std::uint8_t>(c));data.push_back(static_cast<std::uint8_t>(c>>8));}
        }
        const auto found=values.find(value_name);const auto previous=found==values.end()?0:found->second.bytes.size();
        if(registry.bytes-previous+data.size()>output_limit || (found==values.end() && registry.values>=4096))return done(8);
        registry.bytes=registry.bytes-previous+data.size();if(found==values.end())++registry.values;
        const auto pointer=legacy_set?0:arg(set_key_value?2:1);const auto original=pointer?(wide?read_utf16(memory,GuestAddress{pointer}):ansi_to_utf16(read_ansi(memory,pointer))):std::u16string{};
        const auto display=found==values.end()?(original==value_name?std::u16string{}:original):found->second.display_name;
        values[value_name]={type,std::move(data),display};modified(handle.path);mutations.emplace_back(handle.path,4U);return done(0);
    }
    if(!(handle.access&1))return done(5);
    const auto type_out=legacy_query?0:arg(get_value?4:3),data_out=arg(legacy_query?2:get_value?5:4),size_out=arg(legacy_query?3:get_value?6:5);
    if(data_out && !size_out)return done(87);
    const auto found=values.find(key_name);if(found==values.end() && !legacy_query)return done(2);
    auto data=found==values.end()?std::vector<std::uint8_t>{0,0}:found->second.bytes;
    auto type=found==values.end()?1U:found->second.type;
    if(legacy_query && type!=1)return done(13);
    if(get_value && (type==1 || type==2 || type==7)){
        if(data.size()%2)return done(13);
        std::u16string text;for(std::size_t i=0;i<data.size();i+=2)text.push_back(static_cast<char16_t>(data[i]|(static_cast<unsigned>(data[i+1])<<8)));
        if(type==2 && !(query_flags&0x10000000U)){
            std::u16string expanded;
            for(std::size_t i=0;i<text.size() && text[i];){
                if(text[i]!=u'%'){expanded+=text[i++];continue;}
                const auto end=text.find(u'%',i+1);if(end==text.npos){expanded+=text.substr(i);break;}
                auto key=text.substr(i+1,end-i-1);for(auto& c:key)if(c>=u'a' && c<=u'z')c-=32;
                const auto env=runtime_.environment.find(key);expanded+=env==runtime_.environment.end()?text.substr(i,end-i+1):env->second.second;i=end+1;
                if(expanded.size()>output_limit/2)return done(8);
            }
            text=std::move(expanded);type=1;
        }
        if(text.empty() || text.back())text.push_back(0);
        if(type==7 && (text.size()<2 || text[text.size()-2]))text.push_back(0);
        data=utf16_bytes(text);data.resize(text.size()*2);
    }
    if(get_value){
        if(const auto error=registry_type_status(query_flags&0xffffU,type,data.size()))return done(error);
    }
    if(!wide && (type==1 || type==2 || type==7)) {
        if(data.size()%2)return done(13);std::u16string text;
        for(std::size_t i=0;i<data.size();i+=2)text.push_back(static_cast<char16_t>(data[i]|(static_cast<unsigned>(data[i+1])<<8)));
        const auto converted=utf16_to_ansi(text);data.assign(converted.begin(),converted.end());
    }
    const auto capacity=size_out?memory.load(GuestAddress{size_out},32):0;
    if(type_out)memory.check(GuestAddress{type_out},4,Access::Write);if(size_out)memory.check(GuestAddress{size_out},4,Access::Write);
    if(data_out && capacity>=data.size())memory.check(GuestAddress{data_out},data.size(),Access::Write);
    if(type_out)memory.store(GuestAddress{type_out},32,type);if(size_out)memory.store(GuestAddress{size_out},32,data.size());
    if(data_out){if(capacity<data.size())return done(234);memory.write(GuestAddress{data_out},data);}
    return done(0);
    };
#include "windows_registry_self_registration.inc"
    if(!batch)return operation(operation_name,{});
    // 一批變更共用同一筆已鎖定的交易及 ACL、WOW64、容量與通知規則。只在整批成功後提交。
    const auto address=arg(0),count=arg(1),require_match=arg(2);
    const auto unit=x86_?4U:8U;
    const std::uint8_t bits=x86_?32:64;
    const auto size=count*AjRegChangeFields*unit;
    if(!count || require_match>1 || !address || size>memory.limit())return done(87);
    memory.check(GuestAddress{address},static_cast<std::size_t>(size),Access::Read);
    bool matched=false;
    for(std::uint64_t i=0;i<count;++i){
        const auto row=address+i*AjRegChangeFields*unit;
        const auto field=[&](unsigned index){return memory.load(GuestAddress{row+index*unit},bits);};
        const auto kind=field(0);
        if(kind!=AjRegSetValue && kind!=AjRegDeleteValue && kind!=AjRegDeleteTree)return done(87);
        const auto name=kind==AjRegSetValue?"RegSetKeyValueW":kind==AjRegDeleteValue?"RegDeleteKeyValueW":"RegDeleteTreeW";
        std::array<std::uint64_t,AjRegChangeFields-1> inputs{};
        for(unsigned j=0;j<inputs.size();++j)inputs[j]=field(1+j);
        const auto result=*operation(name,inputs);
        if(!result)matched=true;
        else if(kind==AjRegSetValue || (result!=2 && result!=3))return done(result);
    }
    return done(require_match && !matched?2U:0U);
    }catch(const SecurityDescriptorError& error){return_status(error.code);return std::nullopt;}
    catch(const MemoryFault&){return_status(998);return std::nullopt;}
    catch(const std::bad_alloc&){return_status(8);return std::nullopt;}
}
}
