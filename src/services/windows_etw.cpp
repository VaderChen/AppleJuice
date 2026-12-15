#include "x64arm/windows_services.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/security_access.hpp"
#include "x64arm/unicode.hpp"
#include "windows_etw_support.hpp"
#include "windows_sddl.hpp"
#include <algorithm>

namespace x64arm {
namespace {
// EventAccessControl 的權限存於 HKLM\SYSTEM\CurrentControlSet\Control\WMI\Security：值名稱是小寫、無大括號的 GUID 文字，內容為自我相對安全描述元（REG_BINARY）。
std::u16string etw_security_key(){return std::u16string(1,u'\2')+u"\\system\\currentcontrolset\\control\\wmi\\security";}
std::u16string etw_security_name(const etw::Guid& id){return utf8_to_utf16(sddl_guid_text(id));}
// 沒有登錄權限時的預設值（EventAccessControl 文件）：Everyone 可註冊提供者與加入群組；SYSTEM、LocalService、NetworkService、Administrators 完整權限；
// Performance Log Users 可查詢、建立工作階段、啟用提供者、記錄與即時消費。擁有者 Administrators、群組 SYSTEM。
const security::Bytes& etw_default_security(){
    static const security::Bytes value=sddl_descriptor("O:BAG:SYD:(A;;0x1800;;;WD)(A;;0x120fff;;;SY)(A;;0x120fff;;;LS)(A;;0x120fff;;;NS)(A;;0x120fff;;;BA)(A;;0xee5;;;LU)");return value;}
// WMIGUID 的 generic 對應：讀取＝READ_CONTROL｜QUERY｜NOTIFICATION｜READ_DESCRIPTION、寫入＝STANDARD_RIGHTS_WRITE｜SET、執行＝STANDARD_RIGHTS_EXECUTE｜EXECUTE、全部＝WMIGUID_ALL_ACCESS。
constexpr security::AccessMapping wmiguid_mapping{0x2000dU,0x20002U,0x20010U,0x121fffU};
// 呼叫端已持有登錄交易；值不存在或內容損壞時沒有登錄權限。
std::optional<security::SecurityDescriptor> etw_stored_security(const RegistryState& registry,const etw::Guid& id){
    const auto key=registry.keys.find(etw_security_key());if(key==registry.keys.end())return std::nullopt;
    const auto value=key->second.find(etw_security_name(id));if(value==key->second.end() || value->second.type!=3)return std::nullopt;
    try{return security::parse_relative_descriptor(value->second.bytes);}catch(const SddlError&){return std::nullopt;}
}
}
std::span<const WindowsServiceDescriptor> etw_service_descriptors(){
    static constexpr WindowsServiceDescriptor entries[]{
        {"advapi32.dll","StartTraceW",3},{"advapi32.dll","StartTraceA",3},
        {"advapi32.dll","StopTraceW",3,1},{"advapi32.dll","StopTraceA",3,1},
        {"advapi32.dll","QueryTraceW",3,1},{"advapi32.dll","QueryTraceA",3,1},
        {"advapi32.dll","FlushTraceW",3,1},{"advapi32.dll","FlushTraceA",3,1},{"advapi32.dll","UpdateTraceW",3,1},{"advapi32.dll","UpdateTraceA",3,1},
        {"advapi32.dll","ControlTraceW",4,1},{"advapi32.dll","ControlTraceA",4,1},
        {"advapi32.dll","OpenTraceW",1},{"advapi32.dll","OpenTraceA",1},
        {"advapi32.dll","ProcessTrace",4},{"advapi32.dll","CloseTrace",1,1},
        {"advapi32.dll","CreateTraceInstanceId",2},{"advapi32.dll","TraceEventInstance",4,1},{"ntdll.dll","NtTraceEvent",4,0,0,0x6},
        {"advapi32.dll","SetTraceCallback",2},{"advapi32.dll","RemoveTraceCallback",1},
        {"sechost.dll","SetTraceCallback",2},{"sechost.dll","RemoveTraceCallback",1},
        {"advapi32.dll","EnableTrace",5,0x10},{"advapi32.dll","EnableTraceEx",9,0x64},
        {"advapi32.dll","EnableTraceEx2",8,0x31},{"advapi32.dll","EventActivityIdControl",2},
        {"advapi32.dll","EventWriteString",4,5},
        {"advapi32.dll","QueryAllTracesW",3,0,0,2},{"advapi32.dll","QueryAllTracesA",3,0,0,2},{"advapi32.dll","EnumerateTraceGuids",3,0,0,2},
        {"advapi32.dll","WmiOpenBlock",3,0,0,2},{"advapi32.dll","WmiCloseBlock",1},{"advapi32.dll","WmiQueryAllDataA",3},{"advapi32.dll","WmiQueryAllDataW",3},
        {"advapi32.dll","WmiQuerySingleInstanceA",4},{"advapi32.dll","WmiQuerySingleInstanceW",4},{"advapi32.dll","WmiSetSingleInstanceA",5,0,0,0xc},{"advapi32.dll","WmiSetSingleInstanceW",5,0,0,0xc},
        {"advapi32.dll","WmiSetSingleItemA",6,0,0,0x1c},{"advapi32.dll","WmiSetSingleItemW",6,0,0,0x1c},{"advapi32.dll","WmiExecuteMethodA",7,0,0,0xc},{"advapi32.dll","WmiExecuteMethodW",7,0,0,0xc},
        {"advapi32.dll","WmiFreeBuffer",1},{"advapi32.dll","WmiMofEnumerateResourcesA",3},{"advapi32.dll","WmiMofEnumerateResourcesW",3},
        {"advapi32.dll","WmiNotificationRegistrationA",5,0,0,0x12},{"advapi32.dll","WmiNotificationRegistrationW",5,0,0,0x12},{"advapi32.dll","WmiQueryGuidInformation",2},
        {"advapi32.dll","EnumerateTraceGuidsEx",6,0,0,0x15},{"advapi32.dll","TraceSetInformation",4,1,0,0xa},
        {"advapi32.dll","TraceQueryInformation",5,1,0,0xa},{"advapi32.dll","QueryTraceProcessingHandle",7,1,0,0x2a},
        {"advapi32.dll","EventAccessControl",5,0,0,0x1a},{"advapi32.dll","EventAccessQuery",3},{"advapi32.dll","EventAccessRemove",1}
    };return entries;
}
std::optional<std::uint32_t> WindowsServices::invoke_etw(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;
#include "wmi_data_blocks.inc"
    if(name.starts_with("EventAccess")){
        // EventAccessControl(Guid, Operation, Sid, Rights, AllowOrDeny)、EventAccessQuery(Guid, Buffer, BufferSize)、EventAccessRemove(Guid)：回傳 Win32 錯誤碼。
        // Operation：EventSecuritySetDACL 0／SetSACL 1 以單一 ACE 取代 DACL／SACL，AddDACL 2／AddSACL 3 加入 ACE（拒絕 ACE 排在允許 ACE 之前）；
        // SACL 的稽核 ACE 同時稽核成功與失敗，AllowOrDeny 不使用。沒有登錄權限時以預設權限為基礎。
        // 查詢不足時寫回所需大小並回報 ERROR_MORE_DATA；SACL 只在持有並啟用 SeSecurityPrivilege 時輸出。
        // 變更需要系統管理員、描述元擁有者或該 GUID 的 WRITE_DAC；變更 SACL 另需 SeSecurityPrivilege。移除後恢復預設權限。
        const WindowsCall arg(state,memory,service);const auto finish=[&](std::uint32_t code){arg.return_to(state,code);return std::optional<std::uint32_t>{};};
        try{
            if(!arg(0))return finish(87);
            etw::Guid id{};memory.read(GuestAddress{arg(0)},id);
            initialize_tokens();const auto& token=runtime_.token_objects.at(effective_token_id());const bool security_privilege=token.has_privilege(8,true);
            if(name=="EventAccessQuery"){
                if(!arg(2))return finish(87);
                std::optional<security::SecurityDescriptor> stored;
                {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return finish(transaction.error);stored=etw_stored_security(runtime_.registry,id);}
                const auto current=stored?*stored:security::parse_relative_descriptor(etw_default_security());
                const auto bytes=security::relative_descriptor(security::select_descriptor(current,security_privilege?0xfU:0x7U));
                const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));memory.store(GuestAddress{arg(2)},32,bytes.size());
                if(capacity<bytes.size())return finish(234);
                if(!arg(1))return finish(87);
                memory.write(GuestAddress{arg(1)},bytes);return finish(0);
            }
            const bool control=name=="EventAccessControl";
            const auto operation=control?static_cast<std::uint32_t>(arg(1)):0U,rights=control?static_cast<std::uint32_t>(arg(3)):0U;
            const bool sacl=control && (operation==1 || operation==3),allow=control && (arg(4)&0xffU)!=0;
            security::Bytes sid;
            if(control){if(operation>3 || !arg(2))return finish(87);sid=security::read_sid(memory,arg(2));if(sacl && !security_privilege)return finish(1314);}
            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,false);if(transaction.error)return finish(transaction.error);
            const auto stored=etw_stored_security(runtime_.registry,id);auto current=stored?*stored:security::parse_relative_descriptor(etw_default_security());
            const bool admin=security::token_sid_matches(token,sddl_sid("BA"),false),owner=!current.data[0].empty() && security::token_sid_matches(token,current.data[0],false);
            if(!admin && !owner && !(security::token_acl_access(token,current,0x40000U,wmiguid_mapping)&0x40000U)){transaction.unchanged();return finish(5);}
            const auto key=etw_security_key();const auto value_name=etw_security_name(id);
            // 與其他登錄寫入端相同：維護值數與位元組計數、上限（4096 機碼／4096 值／16 MiB）、最後寫入時間與變更通知。
            // 權限檢查依上方的 WRITE_DAC 判定（由系統服務代為寫入），不套用 HKLM 機碼本身的 ACL。
            auto& registry=runtime_.registry;const auto before=registry;bool created=false;
            try{
                const auto now=runtime_.system_filetime();
                if(!control){
                    const auto found=registry.keys.find(key);
                    if(found==registry.keys.end()){transaction.unchanged();return finish(0);}
                    const auto value=found->second.find(value_name);
                    if(value==found->second.end()){transaction.unchanged();return finish(0);}
                    registry.bytes-=value->second.bytes.size();--registry.values;found->second.erase(value);
                }else{
                    security::ExplicitAce ace;ace.type=static_cast<std::uint8_t>(sacl?2U:allow?0U:1U);ace.flags=static_cast<std::uint8_t>(sacl?0xc0U:0U);ace.mask=rights;ace.sid=sid;
                    const auto part=sacl?2U:3U;std::vector<security::Bytes> entries;
                    if(operation>=2 && !current.data[part].empty())entries=security::acl_entries(current.data[part]);
                    auto encoded=security::encode_ace(ace);
                    if(!sacl && !allow)entries.insert(std::find_if(entries.begin(),entries.end(),[](const security::Bytes& entry){return security::ace_base_kind(entry[0])!=1;}),std::move(encoded));
                    else entries.push_back(std::move(encoded));
                    current.data[part]=security::encode_acl(entries,security::acl_revision(entries));current.control=static_cast<std::uint16_t>(current.control|(sacl?16U:4U));
                    static const std::map<std::u16string,std::u16string> displays{{u"system",u"SYSTEM"},{u"currentcontrolset",u"CurrentControlSet"},{u"control",u"Control"},{u"wmi",u"WMI"},{u"security",u"Security"}};
                    const auto introduce=[&](const std::u16string& level){
                        if(registry.keys.contains(level))return;
                        const auto parent=level.substr(0,level.rfind(u'\\'));
                        auto descriptor=registry_creation_descriptor(registry_security_descriptor(parent),{});
                        registry.keys.try_emplace(level);created=true;registry.modified_times[level]=now;registry.modified_times[parent]=now;
                        registry.security_descriptors[level]=std::move(descriptor);
                        if(const auto display=displays.find(level.substr(level.rfind(u'\\')+1));display!=displays.end())registry.display_names[level]=display->second;
                    };
                    for(auto at=key.find(u'\\',2);at!=std::u16string::npos;at=key.find(u'\\',at+1))introduce(key.substr(0,at));
                    introduce(key);
                    auto& values=registry.keys[key];const auto old=values.find(value_name);
                    if(old!=values.end())registry.bytes-=old->second.bytes.size();else ++registry.values;
                    auto bytes=security::relative_descriptor(current);registry.bytes+=bytes.size();
                    values[value_name]=RegistryValue{3,std::move(bytes),value_name};
                }
                registry.modified_times[key]=now;
                if(registry.keys.size()>4096 || registry.values>4096 || registry.bytes>16*1024*1024){registry=before;transaction.unchanged();return finish(8);}
                if(const auto error=transaction.commit()){registry=before;return finish(error);}
            }catch(...){registry=before;throw;}
            if(created)poll_registry_notifications(false,key.substr(0,key.rfind(u'\\')),1);
            poll_registry_notifications(false,key,4);
            return finish(0);
        }catch(const SddlError& error){return finish(error.code==1337?87U:error.code);}
        catch(const MemoryFault&){return finish(998);}catch(const std::bad_alloc&){return finish(8);}
    }
    if(name.starts_with("StartTrace") || name.starts_with("ControlTrace") || name.starts_with("StopTrace") || name.starts_with("QueryTrace") || name.starts_with("FlushTrace") || name.starts_with("UpdateTrace") || name.starts_with("EnableTrace") ||
       name.starts_with("QueryAllTraces") || name.starts_with("EnumerateTraceGuids") || name=="TraceSetInformation" || name=="TraceQueryInformation")return invoke_etw_controller(state,memory,service);
    if(name.starts_with("OpenTrace") || name=="CloseTrace" || name=="ProcessTrace" || name=="SetTraceCallback" || name=="RemoveTraceCallback" || name=="QueryTraceProcessingHandle")return invoke_etw_consumer(state,memory,service);
    return invoke_etw_provider(state,memory,service);
}
bool WindowsServices::etw_guid_access(const etw::Guid& id,std::uint32_t rights){
    initialize_tokens();const auto& token=runtime_.token_objects.at(effective_token_id());std::optional<security::SecurityDescriptor> stored;
    if(id!=etw::Guid{}){RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(!transaction.error)stored=etw_stored_security(runtime_.registry,id);}
    const auto current=stored?*stored:security::parse_relative_descriptor(etw_default_security());
    return (security::token_acl_access(token,current,rights,wmiguid_mapping)&rights)==rights;
}
bool WindowsServices::etw_session_access(const EtwSessionInfo& session,std::uint32_t rights){
    initialize_tokens();const auto& token=runtime_.token_objects.at(effective_token_id());
    if(session.private_logger && token_user_sid_string(effective_token_id())==session.owner)return true;
    // EventAccessControl 為工作階段 GUID 設定的權限取代下列預設權限：需要的 rights 全部被授與才可存取。
    if(rights && session.id!=etw::Guid{}){
        std::optional<security::SecurityDescriptor> stored;
        {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(!transaction.error)stored=etw_stored_security(runtime_.registry,session.id);}
        if(stored)return (security::token_acl_access(token,*stored,rights,wmiguid_mapping)&rights)==rights;
    }
    for(auto name:{"SYSTEM","LOCAL SERVICE","NETWORK SERVICE"})if(const auto account=security::find_account(name);account && token.user.sid==security::account_sid(*account))return true;
    for(const auto& group:token.groups){if(!(group.attributes&4U) || (group.attributes&16U))continue;
        if(const auto account=security::find_account("Administrators");account && group.sid==security::account_sid(*account))return true;
        // Performance Log Users，S-1-5-32-559；沿用同一 token 的啟用／deny-only 屬性。
        const std::vector<std::uint8_t> perf{1,2,0,0,0,0,0,5,32,0,0,0,0x2f,2,0,0};if(group.sid==perf)return true;
    }return false;
}
std::uint64_t WindowsServices::etw_timestamp(std::uint32_t clock,const GuestState& state)const{
    (void)state;if(clock==1)return runtime_.clock_ticks;
    const auto value=clock==2?static_cast<unsigned __int128>(runtime_.filetime_base)+runtime_.clock_ticks:static_cast<unsigned __int128>(runtime_.clock_ticks)*240;
    if(value>UINT64_MAX)throw etw::guest::Fault{534};return static_cast<std::uint64_t>(value);
}
std::uint32_t WindowsServices::flush_etw_file(std::uint64_t handle){
    const auto found=etw_sessions_.find(handle);if(found==etw_sessions_.end() || !found->second.file)return 0;
    try{const auto bytes=runtime_.traces.file_bytes(handle);std::size_t at=0;std::uint32_t error=0;
        while(at<bytes.size()){const auto result=found->second.file->write(std::span(bytes).subspan(at),at);if(result.error || !result.bytes){error=result.error?result.error:29U;break;}at+=static_cast<std::size_t>(result.bytes);}
        if(!error)error=found->second.file->truncate(bytes.size());if(!error)error=found->second.file->flush();
        if(error && found->second.file_errors!=UINT32_MAX)++found->second.file_errors;return error;
    }catch(const etw::Error& error){return error.failure==etw::Failure::TooLarge?1502U:13U;}
}
std::uint64_t WindowsServices::etw_next_deadline()const{std::uint64_t next=UINT64_MAX;for(const auto& [id,session]:etw_sessions_){const auto core=runtime_.traces.session(id);if(core && core->active && !core->pending.empty())next=std::min(next,session.deadline);}return next;}
void WindowsServices::poll_etw(GuestMemory& memory){
    for(auto& [id,session]:etw_sessions_){const auto core=runtime_.traces.session(id);if(!core || !core->active || session.deadline>runtime_.clock_ticks)continue;
        (void)runtime_.traces.flush(id);(void)flush_etw_file(id);
        const auto seconds=session.flush_timer?session.flush_timer:session.mode&0x100U?1U:0U;
        session.deadline=seconds && runtime_.clock_ticks<=UINT64_MAX-std::uint64_t{seconds}*10000000?runtime_.clock_ticks+std::uint64_t{seconds}*10000000:UINT64_MAX;
    }
    if(runtime_.traces.notification_count()){
        auto current=threads_.items.at(threads_.current).context;(void)dispatch_etw_notifications(current,memory);
    }
}
bool WindowsServices::dispatch_etw_notifications(GuestState& state,GuestMemory& memory,bool late,std::uint64_t only_registration){
    while(late || registered_waits_.size()<64){
        auto notification=runtime_.traces.take_notification(only_registration);if(!notification)return false;
        const auto found=runtime_.event_providers.find(notification->registration);
        if(found==runtime_.event_providers.end() || !found->second.callback){(void)runtime_.traces.complete_notification(notification->id);continue;}
        const auto registration=found->second;const auto filter=std::find_if(notification->enable.filters.begin(),notification->enable.filters.end(),[](const auto& item){return item.type==0 || item.type==0x80000000U;});
        const auto extent=notification->classic?64U:48U+(filter==notification->enable.filters.end()?0U:filter->data.size());
        const auto allocation=allocate_heap(memory,extent);if(!allocation){(void)runtime_.traces.complete_notification(notification->id);throw etw::guest::Fault{8};}
        EtwCallbackOperation operation{*notification,allocation,0,threads_.current,late};std::vector<GuestCallback> calls;
        try{
            memory.write(GuestAddress{allocation},etw::Bytes(extent));
            if(notification->classic){memory.store(GuestAddress{allocation},32,48);memory.store(GuestAddress{allocation+8},64,notification->logger);
                memory.write(GuestAddress{allocation+24},registration.id);memory.store(GuestAddress{allocation+44},32,0x20000);
                calls.push_back({registration.callback,{notification->code==0?5U:4U,registration.context,0,allocation}});
            }else{memory.write(GuestAddress{allocation},notification->source);std::uint64_t descriptor=0;
                if(filter!=notification->enable.filters.end()){descriptor=allocation+16;memory.store(GuestAddress{descriptor},64,allocation+48);
                    memory.store(GuestAddress{descriptor+8},32,filter->data.size());memory.store(GuestAddress{descriptor+12},32,filter->type);memory.write(GuestAddress{allocation+48},filter->data);}
                calls.push_back({registration.callback,{allocation,notification->code,notification->aggregate.level,notification->aggregate.any,notification->aggregate.all,descriptor,registration.context},false,false,0x18});
            }
            if(late){etw_callbacks_.emplace(notification->id,operation);start_callbacks(state,memory,std::move(calls),Continuation::EtwCallback,notification->id);return true;}
            const auto worker=acquire_wait_worker(state,memory,std::max(UINT64_C(65536),runtime_.image.stack_size));if(!worker)throw etw::guest::Fault{last_error_?last_error_:8};
            operation.worker=worker;operation.owner=worker;const auto wait_handle=next_registered_wait_++;RegisteredWait wait;wait.worker=worker;wait.callback_batch=std::move(calls);
            wait.armed=false;wait.ready=true;wait.closing=true;wait.work_item=true;wait.etw_operation=notification->id;
            etw_callbacks_.emplace(notification->id,std::move(operation));registered_waits_.emplace(wait_handle,std::move(wait));wait_workers_[worker]=wait_handle;
            auto& thread=threads_.items.at(worker);thread.status=ThreadStatus::Runnable;thread.wait={};
        }catch(...){etw_callbacks_.erase(notification->id);(void)free_heap(memory,allocation,state);(void)runtime_.traces.complete_notification(notification->id);throw;}
    }return false;
}
void WindowsServices::discard_etw_callback(GuestState& state,GuestMemory& memory,std::uint64_t id){const auto found=etw_callbacks_.find(id);if(found==etw_callbacks_.end())return;
    const auto allocation=found->second.allocation;etw_callbacks_.erase(found);(void)runtime_.traces.complete_notification(id);(void)free_heap(memory,allocation,state);
}
std::optional<std::uint32_t> WindowsServices::resume_etw_callback(GuestState& state,GuestMemory& memory,std::uint64_t id,std::uint64_t result){
    const auto found=etw_callbacks_.find(id);if(found==etw_callbacks_.end())throw HostCallFault("ETW callback 沒有 operation");
    const bool worker=found->second.worker!=0,classic=found->second.notification.classic;discard_etw_callback(state,memory,id);
    if(worker)return resume_registered_wait(state,memory);complete_call(state,memory,classic?static_cast<std::uint32_t>(result):0);return {};
}
void WindowsServices::cleanup_etw_thread(GuestState& state,GuestMemory& memory,std::uint64_t thread){
    if(etw_processes_.contains(thread))discard_etw_process(state,memory,thread);etw_enable_waits_.erase(thread);
    std::vector<std::uint64_t> callbacks;for(const auto& [id,operation]:etw_callbacks_)if(operation.worker==thread)callbacks.push_back(id);
    for(auto id:callbacks)discard_etw_callback(state,memory,id);
}
}
